#!/usr/bin/env python3
"""Build private ForwardPBR classification resources with the normal Metal packer."""
import argparse
from pathlib import Path
import shutil

from metal_shaders import produce


STAGES = (
    "geometric basis", "authored basis", "tangent frame", "mapped normal",
    "base GGX", "anisotropy", "thin film", "clearcoat",
    "sheen", "diffuse transmission", "indirect", "output",
)
FLAGS = ("nan", "positive infinity", "negative infinity", "negative radiance", "over half range", "undefined basis")

GLSL = """
// Four stages per float channel, six bits per stage. All integers fit in FP32.
uvec3 rawStageFlags;
uint rawScalar(float value, bool radiance)
{
    uint bits = floatBitsToUint(value);
    uint magnitude = bits & 0x7fffffffu;
    if (magnitude > 0x7f800000u) return 1u;
    if (magnitude == 0x7f800000u) return (bits >> 31u) == 0u ? 2u : 4u;
    return (radiance && value < 0 ? 8u : 0u) | (magnitude > 0x477fe000u ? 16u : 0u);
}
void rawRecord(int stage, vec3 value, bool radiance, bool undefinedBasis)
{
    uint flags = rawScalar(value.x, radiance) | rawScalar(value.y, radiance) | rawScalar(value.z, radiance);
    rawStageFlags[stage / 4] |= (flags | (undefinedBasis ? 32u : 0u)) << (6 * (stage % 4));
}
bool rawInvalidDirection(vec3 value)
{
    uint invalid = rawScalar(value.x, false) | rawScalar(value.y, false) | rawScalar(value.z, false);
    return (invalid & 7u) != 0u || !(dot(value,value) > 1e-24);
}
"""


def instrument(source, mode):
    def inject(anchor, addition, before=False):
        nonlocal source
        if source.count(anchor) != 1:
            raise ValueError(f"Expected one ForwardPBR anchor: {anchor}")
        source = source.replace(anchor, addition + "\n" + anchor if before else anchor + "\n" + addition, 1)

    if mode == "triangles":
        inject("    o_Color=vec4(result,blendCoverage?base.a:1);o_Entity=u_Identity.x;",
               "    o_Color.a = float(gl_PrimitiveID + 1);")
        return source

    if mode == "canary":
        source = instrument(source, "flags")
        return source.replace(
            "    o_Color = vec4(vec3(rawStageFlags), 1);",
            """    uint column = uint(gl_FragCoord.x) % 6u;
    const uint canaryBits[6] = uint[6](0x7fc00000u, 0x7f800000u, 0xff800000u, 0xbe000000u, 0x47800000u, 0u);
    rawRecord(11, vec3(uintBitsToFloat(canaryBits[column])), true, column == 5u);
    o_Color = vec4(vec3(rawStageFlags), 1);""", 1)

    inject("float ggxGeometry(", GLSL, before=True)
    inject("    int diagnostic=int(u_ToCamera.w);", "    rawStageFlags = uvec3(0);")
    inject("    // Capture gradients before alpha discard.", """
    rawRecord(0, geometricNormal, false, rawInvalidDirection(cross(positionDx,positionDy)));""", before=True)
    inject("    vec3 baseNormal=N;", """
    rawRecord(1, N, false, !(dot(v_Normal,v_Normal) > 1e-12));""")
    inject("    mat3 baseFrame=tangentFrame;", """
    vec3 rawProjectedTangent = v_Tangent.xyz - N * dot(v_Tangent.xyz,N);
    rawRecord(2, tangentFrame[0], false, !(dot(rawProjectedTangent,rawProjectedTangent) > 1e-12));
    rawRecord(2, tangentFrame[1], false, abs(v_Tangent.w) < 1e-6);""")
    inject("        // Direct lighting follows the authored smooth surface.", """
        rawRecord(3, N, false, rawInvalidDirection(N));""", before=True)
    inject("    vec3 single=geometry*filmFresnel(film,f0,f90,metal,clamp(dot(V,H),0,1));", """
    rawRecord(4, vec3(geometry), true, false);
    if (hzIridescence && film.weight > 0)
        rawRecord(6, filmFresnel(film,f0,f90,metal,clamp(dot(V,H),0,1)), true, false);""")
    inject("            indirectLobe = anisotropicFrame(N,axis,axis90,r,strength);", """
            rawRecord(5, directLobe.tangent, false, rawInvalidDirection(directLobe.tangent));
            rawRecord(5, indirectLobe.tangent, false, rawInvalidDirection(indirectLobe.tangent));""")
    inject("            emissionTransmission=indirectCoat.viewTransmission;", """
            rawRecord(7, vec3(directCoat.viewTransmission, emissionTransmission, coatWeight), true, false);
            rawRecord(7, mappedCoatNormal, false, rawInvalidDirection(mappedCoatNormal));""")
    for direction in ("directTerm", "contribution"):
        indent = "            "
        anchor = f"{indent}    {direction}=layerSheenDirect("
        start = source.index(anchor)
        end = source.index(";", start) + 1
        statement = source[start:end]
        source = source[:start] + indent + "{\n" + statement + (
            f"\n{indent}    rawRecord(8, {direction}, true, false);\n{indent}}}"
        ) + source[end:]
    inject("            if(optical) opticalDiffuse=directTerm;", """
            rawRecord(9, directTerm, true, false);""")
    inject("                if(optical) opticalDiffuse+=back;", """
                rawRecord(9, back, true, false);""")
    inject("        result=directTerm+diffuseTerm+specularTerm+emission;", """
        rawRecord(4, directTerm, true, false);
        rawRecord(10, diffuseTerm, true, false);
        rawRecord(10, specularTerm, true, false);
        rawRecord(11, result, true, false);""")
    write = "    o_Color = vec4(vec3(rawStageFlags), 1);"
    if mode == "tangent":
        write = "    o_Color = vec4(rawProjectedTangent, 1);"
    if mode == "normal":
        write = "    o_Color = vec4(v_Normal, 1);"
    # Preserve the ordinary shader and all stages outside this private resources tree.
    inject("    o_Color=vec4(result,blendCoverage?base.a:1);o_Entity=u_Identity.x;", write)
    return source


def instrument_boundaries(shaders, mode):
    """Propagate signed fault codes through the ordinary optical attachments."""
    def edit(name, substitutions):
        file = shaders / name
        source = file.read_text()
        for anchor, replacement in substitutions:
            if source.count(anchor) != 1:
                raise ValueError(f"Missing or ambiguous boundary in {name}: {anchor}")
            source = source.replace(anchor, replacement)
        file.write_text(source)

    local = "            vec4 positionRange=u_LocalLights[index*3]"
    store = "        o_ReflectionFallback=vec4(replaceable,opticalThroughput);"
    invalid = "bool badValue(vec4 x){return any(isnan(x)) || any(isinf(x));}\n"
    edit("ForwardPBR.glsl", [
        ("float ggxGeometry(", invalid + "float ggxGeometry("),
        (local, ("            index=320;\n" if mode == "index-canary" else "") +
         """            if (index<0 || index>=localCount || index>=320) {
                o_Color=vec4(-41,-41,-41,1);o_Entity=u_Identity.x;return;
            }
""" + local),
        (store, store + """
        if (badValue(o_Color) || badValue(o_ReflectionFallback) ||
            any(lessThan(o_Color.rgb,vec3(0))) || any(lessThan(replaceable,vec3(0))) ||
            opticalThroughput<0 || opticalThroughput>1.00001)
            o_Color.rgb=vec3(-42);
        if (badValue(o_ReflectionNormals) || abs(dot(N,N)-1)>.005 || rough<0 || rough>1)
            o_Color.rgb=vec3(-43);
""" + ("        o_Color.rgb=vec3(-42);" if mode == "boundary-canary" else ""))])
    resolve = "    o_Color=vec4(reflected+mix(diffuse.rgb,transmitted,amount),1);"
    depth = "    // The forward and resolve vertex stages are identical."
    edit("TransmissionResolve.glsl", [
        ("void addTap(", invalid + "void addTap("),
        (depth, """    if (!(interfaceDepth>=0 && interfaceDepth<=1)) {
        o_Color=vec4(-44,-44,-44,1);o_Entity=u_Identity.x;return;
    }
""" + depth),
        (resolve, resolve + """
    if (badValue(o_Color) || any(lessThan(o_Color.rgb,vec3(0)))) o_Color.rgb=vec3(-45);
    if (badValue(diffuse) || any(lessThan(diffuse,vec4(0))) || diffuse.a>1.001 ||
        badValue(surface) || abs(dot(surface.xyz,surface.xyz)-1)>.01 || surface.a<0 || surface.a>1)
        o_Color.rgb=vec3(-46);
    if (any(lessThan(reflected,vec3(0)))) o_Color.rgb=reflected;
""")])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("resources", type=Path, help="Canonical Resources input")
    parser.add_argument("output", type=Path, help="New private Resources tree")
    parser.add_argument("--mode", choices=("flags", "tangent", "normal", "canary", "triangles", "history",
                                           "boundaries", "boundary-canary", "index-canary"), default="flags")
    parser.add_argument("--config", choices=("Debug", "Release"), default="Release")
    args = parser.parse_args()
    if args.output.resolve().is_relative_to(args.resources.resolve()):
        parser.error("Choose an output outside the canonical Resources tree")
    shutil.copytree(args.resources, args.output)
    source = args.output / "shaders" / "ForwardPBR.glsl"
    if args.mode in ("boundaries", "boundary-canary", "index-canary"):
        instrument_boundaries(source.parent, args.mode)
    elif args.mode == "history":
        # Observe the ordinary resolve. History and output ID/depth writes are preserved.
        # The two existing inspection slots expose pre-clip and post-clip history.
        for filename, substitutions in {
            "WorldPresentation.glsl": [
                ("o_Color = vec4(display, source.a);",
                 "o_Color = texelFetch(u_World, ivec2(gl_FragCoord.xy), 0);")],
            "TemporalAA.metal": [
                ("float contribution=0;", "float contribution=0; float3 prior=0, limited=0;"),
                ("resolved=mix(now,clipped,contribution);",
                 "prior=past; limited=clipped; resolved=mix(now,clipped,contribution);"),
                ("if(c.options.y==2)debug=float3(c.extentJitter.zw+.5f,0);",
                 "if(c.options.y==2)debug=limited;"),
                ("if(c.options.y==5)debug=min(resolved,1.f);", "if(c.options.y==5)debug=prior;")],
        }.items():
            file = source.parent / filename
            text = file.read_text()
            for old, new in substitutions:
                if old not in text:
                    raise ValueError(f"Missing history observation point in {filename}: {old}")
                text = text.replace(old, new, 1)
            file.write_text(text)
    else:
        source.write_text(instrument(source.read_text(), args.mode))
    print(produce(args.config, source.parent / "metal", source.parent))


if __name__ == "__main__":
    main()
