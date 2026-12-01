#pragma once
#include "ImportedSceneData.h"
#include <cstring>
#include <initializer_list>
#include <string_view>
#include "ImportFixture.h"
inline void ImportCookingChecks()
{
    using namespace Hazel;
    using namespace Hazel::Import;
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
    for (const auto &change : std::vector<std::pair<std::string, std::string>>{
             {"\"translation\":[2,0,0]", "\"translation\":[2,0]"},
             {"\"metallicFactor\":0", "\"metallicFactor\":0,\"metallicFactor\":1"},
             {"\"name\":\"Unlit\"", "\"name\":\"Unlit\",\"alphaMode\":\"BLEND\""},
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
    ImportedMeshData mirrored{"mirrored", "Mirrored corners", {primitive}};
    auto split = CookMesh(mirrored, data.Materials, 71, {72});
    bool positive = false, negative = false;
    for (auto &vertex : split.Vertices)
    {
        positive |= vertex.Tangent.w == 1;
        negative |= vertex.Tangent.w == -1;
    }
    Check(split.Vertices.size() == 6 && positive && negative,
          "Mikk per-corner mirror split/reindex failed");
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
