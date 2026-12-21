"""Offline comparison using Vulkan SDK 1.4.341.0 and the isolated Slang release."""
import hashlib
import json
import re
from pathlib import Path
import statistics
import shutil
import subprocess
import sys
import time

here = Path(__file__).resolve().parent
root = here.parents[2]
out = root/"build/v24"
slang = out/"slang/bin/slangc"
stages = [("drawVS", "vert", "vs"), ("drawFS", "frag", "ps"),
          ("consumeCS", "comp", "cs"), ("traceCS", "comp", "cs")]


def run(*args):
    return subprocess.check_output(list(map(str, args)), cwd=here, text=True)


def check(info, stride=96):
    bindings = {(v["set"], v["binding"]): (group, v.get("array", [1])[0])
                for group in ("ssbos", "separate_images", "separate_samplers")
                for v in info[group]}
    for key, expected in {(0, 0): ("separate_images", 2), (0, 2): ("separate_samplers", 2),
                          (1, 1): ("ssbos", 1), (1, 2): ("ssbos", 1),
                          (1, 4): ("separate_images", 1), (1, 5): ("separate_images", 1)}.items():
        if bindings.get(key) != expected:
            raise ValueError(f"consumeCS set/binding {key} requires {expected}, got {bindings.get(key)}")
    block = next(b for b in info["ssbos"] if b["binding"] == 1)
    rows = info["types"][block["type"]]["members"][0]
    if rows["array_stride"] != stride:
        raise ValueError(f"consumeCS Record stride host {stride}, shader {rows['array_stride']}")
    fields = info["types"][rows["type"]]["members"]
    if [(f["offset"], f["type"]) for f in fields] != [(i*16, "vec4" if i < 5 else "ivec4") for i in range(6)]:
        raise ValueError(f"consumeCS Record wrong offsets/types {fields}")


def build(route):
    base = out/"artifacts"/route
    base.mkdir(exist_ok=True, parents=True)
    for entry, stage, model in stages:
        spv, msl = base/(entry+".spv"), base/(entry+".metal")
        if route == "glsl" and entry == "traceCS":
            msl = here/"Trace.metal"
        else:
            if route == "glsl":
                run(out/"control", entry, spv, msl)
            elif route == "dxc":
                run("dxc", "-spirv", "-fspv-target-env=vulkan1.2", "-O3", "-WX", "-T", model+"_6_5",
                    "-E", entry, "Surface.hlsl", "-Fo", spv)
            else:
                common = [slang, "-lang", "slang", "Surface.hlsl", "-O3", "-entry", entry,
                          "-stage", dict(vert="vertex", frag="fragment", comp="compute")[stage]]
                run(*common, "-target", "spirv", "-profile", "sm_6_6+spirv_1_5", "-o", spv)
                run(*common, "-target", "metal", "-DDIRECT_METAL", "-o", msl,
                    "-reflection-json", base/(entry+".json"), "-depfile", base/(entry+".d"))
                if "Coordinates.slang" not in (base/(entry+".d")).read_text():
                    raise ValueError("Slang omitted UV module dependency")
            run("spirv-val", "--target-env", "vulkan1.2", spv)
            asm = run("spirv-dis", spv)
            (base/(entry+".asm")).write_text(asm)
            if entry != "drawVS":
                decorated = set(re.findall(r"OpDecorate (%.+?) NonUniform", asm))
                sampled = set(re.findall(r"OpImageSample\w+ %\S+ (%\S+)", asm))
                if ("OpCapability SampledImageArrayNonUniformIndexing" not in asm or
                        not sampled or not sampled.issubset(decorated)):
                    raise ValueError(f"{entry} missing NonUniform on final sample operand {sampled-decorated}")
            if entry == "traceCS" and "OpCapability RayQueryKHR" not in asm:
                raise ValueError("missing ray query")
            info = json.loads(run("spirv-cross", spv, "--reflect"))
            (base/(entry+".layout")).write_text(json.dumps(info, indent=2))
            if entry == "consumeCS":
                check(info)
            if route == "dxc":
                run("spirv-cross", spv, "--msl", "--msl-version", "30000", "--msl-argument-buffers",
                    "--msl-discrete-descriptor-set", 1, "--msl-decoration-binding", "--output", msl)
        air = base/(entry+".air")
        run("xcrun", "metal", "-std=metal4.0", "-mmacosx-version-min=27.0", "-Werror",
            "-fno-fast-math", "-c", msl, "-o", air)
        run("xcrun", "metallib", air, "-o", base/(entry+".metallib"))
    if route == "slang":
        info = json.loads((base/"consumeCS.json").read_text())
        params = {p["name"]: p for p in info["parameters"]}
        maps = params["maps"]["type"]["elementType"]
        rows = params["rows"]["type"]["resultType"]
        for item, size, offsets in [(maps, 32, [0, 16]), (rows, 96, list(range(0, 96, 16)))]:
            if item["sizes"][0]["value"] != size or [f["binding"]["offset"] for f in item["fields"]] != offsets:
                raise ValueError("Slang Metal reflected offsets or size changed")
    return base


def measure(route, count):
    timings = []
    for i in range(count):
        start = time.perf_counter()
        base = build(route)
        timings.append((time.perf_counter()-start)*1000)
        files = [base/(e+suffix) for e, _, _ in stages for suffix in [".metallib", ".spv"]
                 if not (route == "glsl" and e == "traceCS" and suffix == ".spv")]
        digests = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in files}
        if i and digests != previous:
            raise RuntimeError(f"{route} unstable files {[k for k in digests if previous[k]!=digests[k]]}")
        previous = digests.copy()
    info = json.loads((base/"consumeCS.layout").read_text())
    for case in ("stride", "sampler"):
        if case == "sampler":
            info["separate_samplers"].clear()
        try:
            check(info, 80 if case == "stride" else 96)
        except ValueError as e:
            print("EXPECTED", e)
        else:
            raise RuntimeError("bad manifest passed")
    shutil.copyfile(out/"pagesCS.metallib", base/"pagesCS.metallib")
    digests["pagesCS.metallib"] = hashlib.sha256((base/"pagesCS.metallib").read_bytes()).hexdigest()
    (base/"hashes.json").write_text(json.dumps(digests, indent=2))
    cached = []
    for _ in range(101):
        start = time.perf_counter()
        for name, digest in json.loads((base/"hashes.json").read_text()).items():
            if hashlib.sha256((base/name).read_bytes()).hexdigest() != digest:
                raise RuntimeError(name+" stale")
        cached.append((time.perf_counter()-start)*1e6)
    print(route, "build_ms", [round(t, 2) for t in timings], "verified_read_us median/p95",
          round(statistics.median(cached), 1), round(sorted(cached)[95], 1),
          {ext: sum(p.stat().st_size for p in files if p.suffix == ext) for ext in [".spv", ".metallib"]}, flush=True)


def comparison_control():
    sdk = root/"build/dependencies/install/Release-macos-arm64"
    digest = hashlib.sha256((root/"scripts/dependencies/shader-tools.json").read_bytes()).hexdigest()
    if digest not in (sdk/"include/hazel_shader_toolchain.h").read_text():
        raise RuntimeError("Stale Release shader toolchain")
    run("c++", "-O2", "-DNDEBUG", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", sdk/"include",
        "Control.cpp", *[sdk/"lib"/("lib"+lib+".a") for lib in
                         ("shaderc_combined", "spirv-cross-msl", "spirv-cross-glsl", "spirv-cross-core")],
        "-o", out/"control")


def probes():
    for name in ["Pages", "Tile"]:
        run("xcrun", "metal", "-std=metal4.0", "-Werror", "-fno-fast-math", "-c", name+".metal", "-o", out/(name+".air"))
    run("xcrun", "metallib", out/"Pages.air", "-o", out/"pagesCS.metallib")
    flags = out/"flags.metal"
    run(slang, "FirstHit.slang", "-O3", "-stage", "compute", "-entry", "flagsCS", "-target", "metal", "-o", flags)
    run("xcrun", "metal", "-std=metal4.0", "-Werror", "-c", flags, "-o", out/"flags.air")
    code = flags.read_text()
    if "params((6U))" not in code or "accept_any_intersection" in code or "abort()" in code:
        raise RuntimeError("Reinspect accept-first lowering before changing the explicit visibility path")
    print("EXPECTED no native accept-first lowering in static flag probe")
    for mode in ["FETCH", "PER_SAMPLE", "EXPLICIT"]:
        args = [slang, "Fetch.slang", "-D"+mode, "-stage", "fragment", "-entry", "probe"]
        spv, msl = out/(mode+".spv"), out/(mode+".metal")
        run(*args, "-target", "spirv", "-profile", "sm_6_6+spirv_1_5", "-o", spv)
        run("spirv-val", "--target-env", "vulkan1.2", spv)
        message = subprocess.check_output([*args, "-target", "metal", "-o", msl], cwd=here,
                                          text=True, stderr=subprocess.STDOUT)
        if mode == "PER_SAMPLE" and "E56107" in message:
            print("EXPECTED", message.splitlines()[0])
        elif message or mode == "PER_SAMPLE":
            raise RuntimeError(f"Reinspect {mode} sample lowering: {message}")
        run("xcrun", "metal", "-std=metal4.0", "-Werror", "-c", msl, "-o", out/(mode+".air"))


if __name__ == "__main__":
    for tool, flag, version in [(slang, "-version", "2026.24"),
                                ("dxc", "--version", "e3554182"), ("spirv-cross", "--revision", "a0fba56c"),
                                ("spirv-val", "--version", "fbe4f3ad")]:
        if version not in subprocess.check_output([tool, flag], stderr=subprocess.STDOUT, text=True):
            raise RuntimeError(f"expected {tool} {version}")
    if "32023.925.10" not in subprocess.check_output(["xcrun", "metal", "-v"], stderr=subprocess.STDOUT, text=True):
        raise RuntimeError("Expected Xcode 27.3 Metal toolchain")
    comparison_control()
    probes()
    for candidate in ["glsl", "slang", "dxc"]:
        measure(candidate, int(sys.argv[1]) if len(sys.argv) > 1 else 7)
