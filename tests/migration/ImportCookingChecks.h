#pragma once
#include "ImportedSceneData.h"
#include <cstring>
#include <initializer_list>
#include <string_view>
#include "ImportFixture.h"
#include "GLBMeshoptChecks.h"
#include "Hazel/Core/OperationProgress.h"
inline void ImportCookingChecks()
{
    using namespace Hazel;
    using namespace Hazel::Import;
    GLBMeshoptChecks();
    const auto fixture = ImportFixture();
    const auto &json = fixture.first;
    const auto &bin = fixture.second;
    auto bytes = ImportGLB(json, bin);
    auto data = ReadGLB(bytes, -1);
    Check(data.SourceNotice == "Original diagnostic fixture (Apache-2.0)\nHazel maintainers",
          "GLB copyright did not cross the owned adapter boundary");
    Check(data.Meshes.size() == 1 && data.Meshes[0].Primitives.size() == 2 &&
              data.Nodes.size() == 2 && data.Nodes[0].Mesh == data.Nodes[1].Mesh &&
              data.Nodes[1].Scale.x == -1,
          "GLB lost primitives/shared mesh/signed node-local transform");
    Check(data.Materials[0].Values.Metallic == 0 && data.Materials[0].Values.Roughness == 1 &&
              data.Materials[1].Values.Model == MaterialModel::Unlit,
          "GLB material defaults/explicit unlit semantics lost");
    auto geometry = CookMesh(data.Meshes[0], data.Materials, 51, {61, 62});
    Check(geometry.Primitives[0].Slot == 61 && geometry.Primitives[1].Slot == 62 &&
              geometry.Vertices[1].Normal.z == 1,
          "Common mesh cook lost stable slots/generated flat normals");
    auto degenerate = data.Meshes[0];
    auto &indicesWithBridge = degenerate.Primitives.front().Indices;
    indicesWithBridge.insert(indicesWithBridge.begin(), {0, 0, 1});
    Check(EncodeGeometry(CookMesh(degenerate, data.Materials, 51, {61, 62})) == EncodeGeometry(geometry),
          "Zero-area triangle changed visible geometry or material slots");
    Check(data.Meshes[0].Primitives[0].Vertices[1].UV.x == 1,
          "Normalized unsigned UV accessor was not decoded");
    auto secondSet = json;
    secondSet.insert(secondSet.find("\"TEXCOORD_0\":1"), "\"TEXCOORD_1\":1,");
    const auto extended = ReadGLB(ImportGLB(secondSet, bin), -1);
    const auto withUV = CookMesh(extended.Meshes[0], extended.Materials, 51, {61, 62});
    Check(extended.Meshes[0].Primitives[0].Vertices[1].UV1.x == 1 &&
              (withUV.Primitives[0].Attributes & MeshUV1) && !(withUV.Primitives[1].Attributes & MeshUV1),
          "Secondary UV accessor or per-primitive capability was lost");
    auto numericJSON = json;
    auto numericAt = numericJSON.find("\"count\":3");
    numericJSON.replace(numericAt, std::strlen("\"count\":3"), "\"count\":3.0");
    Check(ReadGLB(ImportGLB(numericJSON, bin), -1).Meshes.size() == 1,
          "Integral JSON real spelling was rejected");
    auto emptyName = json;
    auto nameAt = emptyName.find("Dielectric");
    emptyName.replace(nameAt, std::strlen("Dielectric"), "");
    Check(ReadGLB(ImportGLB(emptyName, bin), -1).Materials[0].Values.Name == "Material 1",
          "Empty optional glTF name did not receive a native display fallback");
    auto rejects = [](auto f) {
        bool rejected = false;
        try
        {
            f();
        }
        catch (const std::exception &)
        {
            rejected = true;
        }
        Check(rejected, "Unsupported/malformed GLB was accepted");
    };
    const auto appendChunk = [](std::string container, uint32_t type) {
        std::string size;
        ImportU32(size, uint32_t(container.size() + 12));
        container.replace(8, 4, size);
        ImportU32(container, 4);
        ImportU32(container, type);
        container += "test";
        return container;
    };
    Check(ReadGLB(appendChunk(bytes, 0x00545354), -1).Nodes.size() == 2,
          "An unknown trailing GLB chunk changed the core scene");
    for (auto type : {0x4e4f534au, 0x004e4942u})
        rejects([&] { ReadGLB(appendChunk(bytes, type), -1); });
    auto multipleScenes = json;
    multipleScenes.replace(multipleScenes.find(R"("scenes":[{"nodes":[0,1]}])"),
                           std::strlen(R"("scenes":[{"nodes":[0,1]}])"),
                           R"("scenes":[{"nodes":[0,1]},{"nodes":[1]}])");
    Check(ReadGLB(ImportGLB(multipleScenes, bin), -1).Nodes.size() == 2 &&
              ReadGLB(ImportGLB(multipleScenes, bin), 1).Nodes.front().SourceKey == "node:1",
          "Explicit scene selection changed shared root or source identity");
    auto repeatedRoot = multipleScenes;
    repeatedRoot.replace(repeatedRoot.find(R"({"nodes":[1]})"), std::strlen(R"({"nodes":[1]})"),
                         R"({"nodes":[1,1]})");
    rejects([&] { ReadGLB(ImportGLB(repeatedRoot, bin), -1); });
    auto orphanCycle = json;
    orphanCycle.insert(orphanCycle.find(R"(],"scenes")"), R"(,{"children":[3]},{"children":[2]})");
    rejects([&] { ReadGLB(ImportGLB(orphanCycle, bin), -1); });
    const auto diagnostic = [&](const std::string &document, const char *expected) {
        try
        {
            ReadGLB(ImportGLB(document, bin), -1);
        }
        catch (const std::runtime_error &error)
        {
            Check(std::string_view(error.what()).find(expected) != std::string_view::npos,
                  "glTF rejection omitted capability or resource context");
            return;
        }
        Check(false, "Unsupported glTF capability was accepted");
    };
    diagnostic(R"({"skins":[{}],)" + json.substr(1), "skin deformation");
    auto morph = json;
    morph.insert(morph.find(R"("attributes")"), R"("targets":[{"POSITION":0}],)");
    diagnostic(morph, "morph target deformation");
    auto requiredExtension = json;
    requiredExtension.insert(requiredExtension.find(R"("extensionsUsed")"),
                             R"("extensionsRequired":["VENDOR_z"],)");
    requiredExtension.insert(requiredExtension.rfind(']'), R"(,"VENDOR_z")");
    diagnostic(requiredExtension, "unsupported required extension 'VENDOR_z'");
    auto optionalExtension = json;
    optionalExtension.insert(optionalExtension.rfind(']'), R"(,"VENDOR_z")");
    diagnostic(optionalExtension, "unsupported optional extension 'VENDOR_z'");
    auto animated = R"({"animations":[{"samplers":[{"input":3,"output":0}],"channels":[{"sampler":0,"target":{"node":1,"path":"translation"}}]}],)" + json.substr(1);
    animated.replace(animated.find("\"byteLength\":45"), std::strlen("\"byteLength\":45"), "\"byteLength\":60");
    animated.insert(animated.find(R"(],"accessors")"), R"(,{"buffer":0,"byteOffset":48,"byteLength":12})");
    animated.insert(animated.find(R"(],"materials")"), R"(,{"bufferView":3,"componentType":5126,"count":3,"type":"SCALAR","min":[0],"max":[2]})");
    auto animationBytes = bin;
    animationBytes.resize(48);
    for (const auto bits : {0u, 0x3f800000u, 0x40000000u})
        ImportU32(animationBytes, bits);
    bool animationReported = false;
    {
        OperationProgress::Scope progress([&](const auto &label, size_t, size_t) {
            animationReported |= label.find("Animation playback is deferred") != std::string::npos;
        });
        const auto staticPose = ReadGLB(ImportGLB(animated, animationBytes), -1);
        Check(staticPose.Nodes[1].Translation == data.Nodes[1].Translation && animationReported,
              "Import applied an animation to authored transforms or omitted the diagnostic");
    }
    auto variants = R"({"extensions":{"KHR_materials_variants":{"variants":[{"name":"Alternate"}]}},)" + json.substr(1);
    variants.insert(variants.rfind(']'), R"(,"KHR_materials_variants")");
    variants.insert(variants.find(R"("attributes")"),
                    R"("extensions":{"KHR_materials_variants":{"mappings":[{"material":1,"variants":[0]}]}},)");
    bool variantsReported = false;
    {
        OperationProgress::Scope progress([&](const auto &label, size_t, size_t) {
            variantsReported |= label.find("using source default materials") != std::string::npos;
        });
        const auto defaults = ReadGLB(ImportGLB(variants, bin), -1);
        Check(defaults.Meshes[0].Primitives[0].Material == 0 && variantsReported,
              "An optional variant changed the default material or omitted the diagnostic");
    }
    variants.insert(1, R"("extensionsRequired":["KHR_materials_variants"],)");
    diagnostic(variants, "unsupported required extension 'KHR_materials_variants'");
    std::cout << "PASS: GLB chunk handling, source scene selection, graph and capability admission\n";
    Check(data.Materials[0].Values.EmissiveStrength == 1,
          "Core emissive factor changed its default gain");
    auto emission = [&](const std::string &fields) {
        auto source = json;
        const auto declarations = source.find("\"extensionsUsed\"");
        source.insert(declarations,
                      "\"extensionsRequired\":[\"KHR_materials_emissive_strength\"],");
        source.insert(source.rfind(']'), ",\"KHR_materials_emissive_strength\"");
        source.insert(source.find("\"pbrMetallicRoughness\""),
                      "\"emissiveFactor\":[0.1,0.5,0.9],\"extensions\":{"
                      "\"KHR_materials_emissive_strength\":{" + fields + "}},");
        return ImportGLB(source, bin);
    };
    for (const auto &test : std::vector<std::pair<std::string, float>>{
             {"", 1}, {"\"emissiveStrength\":0", 0}, {"\"emissiveStrength\":16", 16},
             {"\"emissiveStrength\":1.25", 1.25f}, {"\"emissiveStrength\":1000", 1000}})
    {
        const auto imported = ReadGLB(emission(test.first), -1).Materials.front().Values;
        Check(imported.Emissive == glm::vec3(.1f, .5f, .9f) &&
                  imported.EmissiveStrength == test.second &&
                  ReadMaterialText(WriteMaterialText(imported)) == imported,
              "Required emissive strength changed source factor or failed native round-trip");
    }
    for (const char *value : {"-1", "1000.00001", "true", "\"16\"", "null", "1e300"})
        rejects([&] { ReadGLB(emission(std::string("\"emissiveStrength\":") + value), -1); });
    auto anisotropy = [&](const std::string& fields) {
        auto source = json;
        const std::string extension = "\"KHR_materials_anisotropy\"";
        source.insert(source.rfind(']'), "," + extension);
        source.insert(source.find("\"extensionsUsed\""), "\"extensionsRequired\":[" + extension + "],");
        source.insert(source.find("\"pbrMetallicRoughness\""),
                      "\"extensions\":{" + extension + ":{" + fields + "}},");
        return ReadGLB(ImportGLB(source, bin), -1);
    };
    const auto brushed = anisotropy("\"anisotropyStrength\":0.625,\"anisotropyRotation\":-2.25");
    Check(brushed.Materials[0].Values.AnisotropyStrength == .625f &&
              brushed.Materials[0].Values.AnisotropyRotation == -2.25f,
          "Required glTF anisotropy changed scalar parameters");
    rejects([&] { CookMesh(brushed.Meshes[0], brushed.Materials, 51, {61, 62}); });
    rejects([&] { anisotropy("\"anisotropyStrength\":1.01"); });
    rejects([&] { anisotropy("\"anisotropyRotation\":1e50"); });
    auto dielectric = [&](std::string_view value) {
        auto source = json;
        const std::string decl = "\"KHR_materials_ior\"";
        source.insert(source.rfind(']'), "," + decl);
        source.insert(source.find("\"extensionsUsed\""), "\"extensionsRequired\":[" + decl + "],");
        source.insert(source.find("\"pbrMetallicRoughness\""),
                      "\"extensions\":{" + decl + ":{\"ior\":" + std::string(value) + "}},");
        return ReadGLB(ImportGLB(source, bin), -1).Materials.front().Values;
    };
    for (const auto &test : std::initializer_list<std::pair<const char *, double>>{
             {"0", 1}, {"1", 0}, {"1.5", .04}, {"2", 1.0 / 9}, {"3", .25}})
    {
        const auto material = dielectric(test.first);
        const auto native = WriteMaterialText(material);
        Check(std::abs(material.DielectricReflectance() - test.second) < 2e-8 &&
                  ReadMaterialText(native) == material &&
                  native.find(material.IndexOfRefraction == MaterialDefinition::DefaultIOR
                                  ? "Version: 1" : "Version: 2") != std::string::npos,
              "GLB dielectric F0 or native material version differs from reference");
    }
    for (const char *value : {"-1", "0.9999999999", "1000001", "true", "null"})
        rejects([&] { dielectric(value); });
    auto specular = [&](const std::string &fields) {
        auto source = json;
        constexpr auto extension = "\"KHR_materials_specular\"";
        source.insert(source.rfind(']'), std::string(",") + extension);
        source.insert(source.find("\"extensionsUsed\""),
                      std::string("\"extensionsRequired\":[") + extension + "],");
        source.insert(source.find("\"pbrMetallicRoughness\""),
                      std::string("\"extensions\":{") + extension + ":{" + fields + "}},");
        return ReadGLB(ImportGLB(source, bin), -1).Materials.front().Values;
    };
    const auto authoredSpecular = specular("\"specularFactor\":0.375,\"specularColorFactor\":[0.125,2,25]");
    const auto serializedSpecular = WriteMaterialText(authoredSpecular);
    Check(authoredSpecular.SpecularFactor == .375f &&
              authoredSpecular.SpecularColorFactor == glm::vec3(.125f, 2, 25) &&
              serializedSpecular.find("Version: 4") != std::string::npos &&
              ReadMaterialText(serializedSpecular) == authoredSpecular &&
              !specular("").HasSpecularFactors(),
          "Required glTF specular factors lost precision, range, defaults or native material version");
    for (const char *fields : {"\"specularFactor\":1.1", "\"specularFactor\":-0.1",
                               "\"specularColorFactor\":[1,2,-1]", "\"specularColorFactor\":[1,1]",
                               "\"specularTexture\":{\"index\":4096}", "\"specularColorTexture\":{\"index\":-1}"})
        rejects([&] { specular(fields); });
    auto transmission = [&](const std::string& fields) {
        auto source=json;
        constexpr auto extension="\"KHR_materials_transmission\"";
        source.insert(source.rfind(']'),std::string(",")+extension);
        source.insert(source.find("\"extensionsUsed\""),std::string("\"extensionsRequired\":[")+extension+"],");
        source.insert(source.find("\"pbrMetallicRoughness\""),std::string("\"extensions\":{")+extension+":{"+fields+"}},");
        return ReadGLB(ImportGLB(source,bin),-1).Materials.front().Values;
    };
    const auto optical=transmission("\"transmissionFactor\":0.375");
    Check(optical.TransmissionFactor==.375f && ReadMaterialText(WriteMaterialText(optical))==optical &&
          transmission("").TransmissionFactor==0,"Required thin transmission lost its authored value or default");
    for (const char* value : {"\"transmissionFactor\":-0.1", "\"transmissionFactor\":1.1",
                              "\"transmissionTexture\":{\"index\":4096}"})
        rejects([&] { transmission(value); });
    const auto diffuse = [&](const std::string& fields) {
        auto source = json;
        const std::string extension = "\"KHR_materials_diffuse_transmission\"";
        source.insert(source.rfind(']'), "," + extension);
        source.insert(source.find("\"extensionsUsed\""), "\"extensionsRequired\":[" + extension + "],");
        source.insert(source.find("\"pbrMetallicRoughness\""),
                      "\"extensions\":{" + extension + ":{" + fields + "}},");
        return ReadGLB(ImportGLB(source, bin), -1).Materials.front().Values;
    };
    const auto backlit = diffuse("\"diffuseTransmissionFactor\":0.625,"
                                "\"diffuseTransmissionColorFactor\":[0.75,0.5,0.125]");
    const auto defaults = diffuse("");
    Check(backlit.DiffuseTransmissionFactor == .625f &&
              backlit.DiffuseTransmissionColor == glm::vec3(.75f, .5f, .125f) &&
              defaults.DiffuseTransmissionFactor == 0 &&
              defaults.DiffuseTransmissionColor == glm::vec3(1),
          "Required diffuse transmission lost authored or default factors");
    for (const char* fields : {"\"diffuseTransmissionFactor\":1.25",
                               "\"diffuseTransmissionColorFactor\":[1,-0.25,0]",
                               "\"diffuseTransmissionTexture\":{\"index\":4096}"})
        rejects([&] { diffuse(fields); });
    auto volume = [&](const std::string& fields, bool transmissive) {
        auto source=json;
        const std::string volumeName="\"KHR_materials_volume\"";
        const std::string transmissionName="\"KHR_materials_transmission\"";
        source.insert(source.rfind(']'),","+volumeName+(transmissive?","+transmissionName:""));
        source.insert(source.find("\"pbrMetallicRoughness\""),"\"extensions\":{"+volumeName+":{"+fields+"}"+
                      (transmissive?","+transmissionName+":{\"transmissionFactor\":1}":"")+"},");
        return ReadGLB(ImportGLB(source,bin),-1).Materials.front().Values;
    };
    const auto absorption=volume("\"thicknessFactor\":0.75,\"attenuationDistance\":1.25,"
                                 "\"attenuationColor\":[0.125,0.5,1]",true);
    Check(absorption.ThicknessFactor==.75f && absorption.AttenuationDistance==1.25f &&
          absorption.AttenuationColor==glm::vec3(.125f,.5f,1.f) &&
          !volume("",true).HasVolumeProperties(),"Volume GLB values or defaults changed");
    rejects([&] { volume("",false); });
    for (const char* value : {"\"thicknessFactor\":-1", "\"attenuationDistance\":0",
                              "\"attenuationDistance\":1e-99", "\"attenuationColor\":[0,1,1.1]"})
        rejects([&] { volume(value,true); });
    // Four interleaved quantized vertices, followed by distinct strip and fan
    // index streams. The signed minimum must decode to exactly -1.
    const std::string quantizedJSON = R"({
        "asset":{"version":"2.0"},
        "extensionsUsed":["KHR_mesh_quantization"],
        "extensionsRequired":["KHR_mesh_quantization"],
        "buffers":[{"byteLength":88}],
        "bufferViews":[{"buffer":0,"byteLength":80,"byteStride":20,"target":34962},
            {"buffer":0,"byteOffset":80,"byteLength":8,"target":34963}],
        "accessors":[
            {"bufferView":0,"componentType":5123,"count":4,"type":"VEC3","min":[0,0,0],"max":[100,100,0]},
            {"bufferView":0,"byteOffset":8,"componentType":5120,"normalized":true,"count":4,"type":"VEC3"},
            {"bufferView":0,"byteOffset":12,"componentType":5120,"normalized":true,"count":4,"type":"VEC4"},
            {"bufferView":0,"byteOffset":16,"componentType":5120,"normalized":true,"count":4,"type":"VEC2"},
            {"bufferView":1,"componentType":5121,"count":4,"type":"SCALAR"},
            {"bufferView":1,"byteOffset":4,"componentType":5121,"count":4,"type":"SCALAR"}],
        "meshes":[{"primitives":[
            {"attributes":{"POSITION":0,"NORMAL":1,"TANGENT":2,"TEXCOORD_0":3},"indices":4,"mode":5},
            {"attributes":{"POSITION":0,"NORMAL":1,"TANGENT":2,"TEXCOORD_0":3},"indices":5,"mode":6},
            {"attributes":{"POSITION":0,"NORMAL":1,"TANGENT":2,"TEXCOORD_0":3},"mode":5}]}],
        "nodes":[{"mesh":0,"scale":[0.01,0.01,0.01]}],"scenes":[{"nodes":[0]}],"scene":0
    })";
    std::string quantizedBIN;
    for (unsigned index = 0; index < 4; ++index)
    {
        ImportU32(quantizedBIN, (index & 1 ? 100u : 0u) | (index & 2 ? 100u << 16 : 0u));
        ImportU32(quantizedBIN, 0);
        ImportU32(quantizedBIN, 0x007f0001);
        ImportU32(quantizedBIN, 0x80010080);
        ImportU32(quantizedBIN, (index & 1 ? 127u : 128u) | (index & 2 ? 127u << 8 : 0u));
    }
    ImportU32(quantizedBIN, 0x03020100);
    ImportU32(quantizedBIN, 0x02030100);
    const auto quantized = ReadGLB(ImportGLB(quantizedJSON, quantizedBIN), -1);
    const auto &mesh = quantized.Meshes.front();
    Check(mesh.Primitives[0].Indices == std::vector<uint32_t>{0,1,2,2,1,3} &&
              mesh.Primitives[1].Indices == std::vector<uint32_t>{0,1,3,0,3,2} &&
              mesh.Primitives[2].Indices == mesh.Primitives[0].Indices,
          "Triangle strip/fan conversion changed winding or implicit indices");
    const auto &q = mesh.Primitives.front().Vertices;
    Check(q[0].UV.x == -1 && q[3].UV == glm::vec2(1) && q[3].Position == glm::vec3(100,100,0) &&
              std::abs(q[0].Normal.x - 1.f/127) < 1e-8f && q[0].Tangent.w == -1 &&
              std::abs(glm::dot(glm::vec3(q[0].Tangent), q[0].Normal)) < 1e-7f &&
              quantized.Nodes.front().Scale == glm::vec3(.01f),
          "Quantized attributes, tangent handedness or node dequantization semantics changed");
    const auto cookedQuantized = CookMesh(mesh, quantized.Materials, 101, {102, 103, 104});
    Check(cookedQuantized.Primitives.size() == 3 && cookedQuantized.Indices.size() == 18 &&
              DecodeGeometry(EncodeGeometry(cookedQuantized)).Bounds.Max == glm::vec3(100,100,0),
          "Quantized topology did not produce ordinary portable triangle geometry");
    auto optionalQuantization = quantizedJSON;
    const std::string requiredQuantization = "\"extensionsRequired\":[\"KHR_mesh_quantization\"],";
    optionalQuantization.erase(optionalQuantization.find(requiredQuantization), requiredQuantization.size());
    rejects([&] { ReadGLB(ImportGLB(optionalQuantization, quantizedBIN), -1); });
    auto badStrip = quantizedBIN;
    badStrip[82] = char(4);
    rejects([&] { ReadGLB(ImportGLB(quantizedJSON, badStrip), -1); });
    std::cout << "PASS: interleaved quantized static attributes and bounded triangle strip/fan conversion\n";
    const std::string sparseJSON = R"({
        "asset":{"version":"2.0"},"buffers":[{"byteLength":68}],
        "bufferViews":[{"buffer":0,"byteLength":2},{"buffer":0,"byteOffset":4,"byteLength":24},
            {"buffer":0,"byteOffset":28,"byteLength":24},{"buffer":0,"byteOffset":52,"byteLength":16}],
        "accessors":[
            {"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0],
             "sparse":{"count":2,"indices":{"bufferView":0,"componentType":5121},"values":{"bufferView":1}}},
            {"bufferView":2,"componentType":5126,"count":3,"type":"VEC2",
             "sparse":{"count":2,"indices":{"bufferView":0,"componentType":5121},"values":{"bufferView":3}}}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1}}]}],
        "nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0
    })";
    std::string sparseBIN;
    ImportU32(sparseBIN, 0x00000201); // Sparse indices 1 and 2, then alignment padding.
    for (float value : {
             1.f,0.f,0.f, 0.f,1.f,0.f, // position overrides
             .25f,.5f, .25f,.5f, .25f,.5f, // dense UVs
             .75f,.5f, .25f,.875f}) // UV overrides
    {
        uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        ImportU32(sparseBIN, bits);
    }
    const auto sparse = ReadGLB(ImportGLB(sparseJSON, sparseBIN), -1);
    const auto &s = sparse.Meshes.front().Primitives.front().Vertices;
    Check(s.size() == 3 && s[0].Position == glm::vec3(0) && s[1].Position == glm::vec3(1,0,0) &&
              s[2].Position == glm::vec3(0,1,0) && s[0].UV == glm::vec2(.25f,.5f) &&
              s[1].UV == glm::vec2(.75f,.5f) && s[2].UV == glm::vec2(.25f,.875f),
          "Sparse substitutions changed zero-initialized positions or dense base UVs");
    const auto sparseGeometry = CookMesh(sparse.Meshes.front(), sparse.Materials, 111, {112});
    Check(sparseGeometry.Vertices.size() == 3 && sparseGeometry.Bounds.Max == glm::vec3(1,1,0),
          "Sparse substitutions did not reach native bounds and geometry");
    for (char secondIndex : {char(0), char(1), char(3)})
    {
        auto malformed = sparseBIN;
        malformed[1] = secondIndex;
        rejects([&] { ReadGLB(ImportGLB(sparseJSON, malformed), -1); });
    }
    auto shortOverrides = sparseJSON;
    shortOverrides.replace(shortOverrides.find("\"byteLength\":16"), 15, "\"byteLength\":15");
    rejects([&] { ReadGLB(ImportGLB(shortOverrides, sparseBIN), -1); });
    std::cout << "PASS: sparse zero and dense bases, checked override order, bounds and storage\n";
    auto blend=json;
    blend.insert(blend.find("\"name\":\"Unlit\""),"\"alphaMode\":\"BLEND\",");
    const auto blended=ReadGLB(ImportGLB(blend,bin),-1);
    Check(blended.Materials[1].Values.Alpha==MaterialAlpha::Blend,"Unlit glTF BLEND lost coverage");
    for (const auto &change : std::vector<std::pair<std::string, std::string>>{
             {"\"translation\":[2,0,0]", "\"translation\":[2,0]"},
             {"\"metallicFactor\":0", "\"metallicFactor\":0,\"metallicFactor\":1"},
             {"\"name\":\"Unlit\"", "\"name\":\"Unlit\",\"alphaMode\":\"UNSUPPORTED\""},
             {"\"POSITION\":0", "\"POSITION\":0,\"TEXCOORD_2\":1"},
             {"KHR_materials_unlit", "KHR_materials_transmission"}})
    {
        auto changed = json;
        auto where = changed.find(change.first);
        Check(where != std::string::npos, "Malformed test recipe missing");
        changed.replace(where, change.first.size(), change.second);
        rejects([&] { ReadGLB(ImportGLB(changed, bin), -1); });
    }
    auto corrupt = bin;
    corrupt[44] = char(255);
    rejects([&] { ReadGLB(ImportGLB(json, corrupt), -1); });
    rejects([&] { ReadGLB(bytes, -1, [] { return true; }); });
    auto primitive = data.Meshes[0].Primitives[0];
    auto repeated = primitive.Vertices;
    primitive.Vertices.insert(primitive.Vertices.end(), repeated.begin(), repeated.end());
    primitive.Vertices[4].UV.x = -1;
    primitive.Indices = {0, 1, 2, 3, 4, 5};
    ImportedMeshData mirrored{"mirrored", "Mirrored corners", {primitive}, {}};
    auto split = CookMesh(mirrored, data.Materials, 71, {72});
    bool positive = false, negative = false;
    for (auto &vertex : split.Vertices)
    {
        positive |= vertex.Tangent.w == 1;
        negative |= vertex.Tangent.w == -1;
    }
    Check(split.Vertices.size() == 6 && positive && negative,
          "Mikk per-corner mirror split/reindex failed");
    auto collapsed=data.Meshes[0].Primitives[0];
    collapsed.Normals=true;
    collapsed.Tangents=false;
    for (auto& vertex : collapsed.Vertices)
    {
        vertex.Position=glm::vec3(vertex.Position.z,vertex.Position.y,-vertex.Position.x);
        vertex.Normal={1,0,0};
        vertex.UV={0,0};
    }
    const auto fallback=CookMesh({"collapsed", "Collapsed UV chart", {collapsed}, {}},data.Materials,73,{74});
    for (const auto& vertex : fallback.Vertices)
        Check(std::abs(glm::dot(vertex.Normal,glm::vec3(vertex.Tangent)))<=.0001f,
              "Unmapped degenerate UVs did not receive a valid tangent frame");
    auto mapped = data.Materials;
    mapped.at(size_t(collapsed.Material)).Images[unsigned(MaterialTexture::Normal)] = 0;
    rejects([&] { CookMesh({"collapsed", "Collapsed normal chart", {collapsed}, {}}, mapped, 73, {74}); });
    collapsed.Tangents = true;
    for (auto& vertex : collapsed.Vertices)
        vertex.Tangent = {0, 1, 0, -1};
    const auto authored = CookMesh({"collapsed", "Authored normal chart", {collapsed}, {}}, mapped, 73, {74});
    for (const auto& vertex : authored.Vertices)
        Check(vertex.Tangent == glm::vec4(0, 1, 0, -1),
              "Cooking changed the authored frame at a collapsed UV chart");
    ImportedImageData image{
        "exact", "Diagnostic", {2, 1, ImageFormat::RGBA8, {255, 0, 0, 63, 0, 255, 0, 192}}};
    auto tga = CookImage(image);
    auto pixels = Texture2D::ReadImageBytes(reinterpret_cast<const uint8_t *>(tga.data()),
                                            tga.size(), ImageFormat::RGBA8, 2);
    Check(pixels.Pixels == image.Pixels.Pixels,
          "Image cooking changed top-left rows/encoded color/data/alpha bytes");
    std::cout << "PASS: private GLB conversion, normalized accessors, shared instances/signed TRS, "
                 "strict malformed/unsupported/cancel rejection, format-independent Mikk "
                 "per-corner splitting and unchanged encoded image bytes\n";
}
