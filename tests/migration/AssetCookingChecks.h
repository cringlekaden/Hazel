#pragma once
#include "Hazel/Assets/ImportedAsset.h"
#include "Hazel/Assets/CookedTexture.h"
#include <sstream>
inline void AssetCookingChecks()
{
    using namespace Hazel;
    Check(AssetHash("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "SHA256 empty vector");
    Check(AssetHash("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "SHA256 abc vector");
    Check(AssetHash(std::string(1000000, 'a')) ==
              "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
          "SHA256 multiblock vector");
    Check(AssetSHA256(nullptr,0)==AssetSHA256("",0),"SHA256 empty input");
    bool invalidDigest=false;
    try { (void)AssetSHA256(nullptr,1); }
    catch (const std::runtime_error&) { invalidDigest=true; }
    Check(invalidDigest,"SHA256 null payload accepted");
    GeometryData data;
    data.Mesh = 17;
    data.Vertices.resize(3);
    data.Vertices[1].Position = {1, 0, 0};
    data.Vertices[2].Position = {0, 1, 0};
    data.Vertices[1].Normal = {0, 1, 0};
    data.Vertices[1].Tangent = {0, 0, -1, -1};
    data.Vertices[1].Color = {.13f, .25f, .77f, .83f};
    data.Vertices[1].UV = {-.25f, 2.f};
    data.Indices = {2, 0, 1};
    data.Primitives.push_back({42, 0, 3, 0, {}});
    data.UpdateBounds();
    auto bytes = EncodeGeometry(data);
    auto decoded = DecodeGeometry(bytes);
    Check(EncodeGeometry(decoded) == bytes && decoded.Primitives[0].Slot == 42,
          "Portable geometry byte-stable decoding failed");
    auto secondary = decoded;
    secondary.Primitives[0].Attributes = MeshUV1 | MeshTangentUV1;
    secondary.Vertices[2].UV1 = {.3f, .8f};
    const auto expanded = EncodeGeometry(secondary);
    Check(expanded[8] == 2 && expanded.size() == bytes.size() + 24 &&
              DecodeGeometry(expanded).Vertices[2].UV1 == secondary.Vertices[2].UV1 &&
              EncodeGeometry(DecodeGeometry(expanded)) == expanded,
          "Secondary UV geometry artifact violates the versioned stream contract");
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
        Check(rejected, "Malformed native asset accepted");
    };
    CookedTexture texture;
    texture.Info.Width = 8;
    texture.Info.Height = 4;
    texture.Info.SRGB = true;
    texture.Info.HasBC7 = true;
    texture.Info.ChannelMask = 15;
    texture.Info.Source = CookedTextureSource::UASTCZstandard;
    texture.RGBA8 = {std::vector<uint8_t>(128, 11), std::vector<uint8_t>(32, 31)};
    texture.BC7 = {std::vector<uint8_t>(32, 17), std::vector<uint8_t>(16, 37)};
    const auto encodedTexture = EncodeCookedTexture(texture);
    std::istringstream stream(encodedTexture);
    const auto textureInfo = ReadCookedTextureInfo(stream);
    Check(textureInfo.SRGB && textureInfo.Levels.size() == 2 &&
              textureInfo.Levels[1].Width == 4 && textureInfo.Levels[1].Height == 2 &&
              textureInfo.PayloadBytes(CookedTextureFormat::BC7) == 48 &&
              ReadCookedTextureLevel(stream, textureInfo.Levels[1].RGBA8) == texture.RGBA8[1] &&
              ReadCookedTextureLevel(stream, textureInfo.Levels[1].BC7) == texture.BC7[1],
          "Cooked texture lost authored partial mips or compressed block rounding");
    for (size_t size = 0; size < encodedTexture.size(); ++size)
        rejects([&] {
            std::istringstream truncated(encodedTexture.substr(0, size));
            ReadCookedTextureInfo(truncated);
        });
    for (const size_t index : {0u, 11u, 16u, 28u, 32u, 40u, 48u, 56u})
        rejects([&] {
            auto malformed = encodedTexture;
            malformed[index] = char(255);
            std::istringstream corruptStream(malformed);
            ReadCookedTextureInfo(corruptStream);
        });
    ValidateCookedMaterialTexture(MaterialTexture::BaseColor, "Color.htex", textureInfo);
    rejects([&] { ValidateCookedMaterialTexture(MaterialTexture::Normal, "Color.htex", textureInfo); });
    auto twoChannel = textureInfo;
    twoChannel.SRGB = false;
    twoChannel.ChannelMask = 3;
    ValidateCookedMaterialTexture(MaterialTexture::ClearcoatRoughness, "Coat.htex", twoChannel);
    rejects([&] { ValidateCookedMaterialTexture(MaterialTexture::MetallicRoughness, "Coat.htex", twoChannel); });
    rejects([&] { ValidateCookedMaterialTexture(MaterialTexture::BaseColor, "Coat.htex", twoChannel); });
    std::cout << "PASS: portable cooked texture schema, partial mip ranges, block rounding and malformed input\n";
    AssetNotice("Original attribution\nwith lines\tand tabs");
    rejects([&] { AssetNotice(std::string(65537, 'x')); });
    rejects([&] { AssetNotice(std::string("bad\0notice", 10)); });
    for (size_t size = 0; size < bytes.size(); ++size)
        rejects([&] { DecodeGeometry(std::string_view(bytes).substr(0, size)); });
    auto corrupt = bytes;
    corrupt.back() = 1;
    rejects([&] { DecodeGeometry(corrupt); });
    corrupt = bytes;
    corrupt[16] = 0;
    rejects([&] { DecodeGeometry(corrupt); });
    // Exercise semantic validation behind a *valid* file checksum, including
    // an unaligned input and the last word of the fixed-width index block.
    const std::string unaligned = "x" + expanded;
    Check(EncodeGeometry(DecodeGeometry(std::string_view(unaligned).substr(1))) == expanded,
          "Geometry decode depended on address alignment");
    for (unsigned index : {0u, 3u}) {
        auto invalid = bytes;
        invalid[128 + 3 * 64 + 2 * 4] = char(index);
        auto digest = AssetSHA256(invalid.data() + 128, invalid.size() - 128);
        std::copy(digest.begin(), digest.end(), invalid.begin() + 72);
        rejects([&] { DecodeGeometry(invalid); });
    }
    data.Indices[2] = 0;
    rejects([&] { EncodeGeometry(data); });
    data.Indices[2] = 1;
    data.Vertices[0].Normal.x = 1;
    rejects([&] { EncodeGeometry(data); });
    MaterialDefinition material;
    material.Name = "Canonical café";
    material.BaseColor = {.21404114f, .5f, 1, .3f};
    material.Textures[0].Image = "Colors.tga";
    material.Textures[2].Image = "Colors.tga";
    Check(ReadMaterialText(WriteMaterialText(material)) == material,
          "Typed material exact round trip failed");
    Check(MaterialTextureEncoding(MaterialTexture::BaseColor) == TextureEncoding::SRGB &&
              MaterialTextureEncoding(MaterialTexture::Normal) == TextureEncoding::Linear,
          "Shared image interpretation was aliased");
    auto remapped = material;
    auto &uv = remapped.Textures[0].Coordinates;
    uv = {1, {.5f, .75f}, {2, -3}, 1.57079632679f};
    auto coordinate = uv.Offset + uv.LinearTransform() * glm::vec2(.2f, .3f);
    Check(glm::length(coordinate - glm::vec2(-.4f, .35f)) < 1e-6f &&
              ReadMaterialText(WriteMaterialText(remapped)) == remapped &&
              WriteMaterialText(remapped).find("Version: 3") != std::string::npos,
          "Texture coordinate affine transform or material schema differs");
    auto texturedSpecular = remapped;
    auto& specularTint = texturedSpecular.Textures[unsigned(MaterialTexture::SpecularColor)];
    specularTint.Image = "Colors.tga";
    specularTint.Coordinates = uv;
    const auto specularText = WriteMaterialText(texturedSpecular);
    Check(specularText.find("Version: 5") != std::string::npos &&
              ReadMaterialText(specularText) == texturedSpecular &&
              MaterialTextureEncoding(MaterialTexture::SpecularColor) == TextureEncoding::SRGB &&
              MaterialTextureEncoding(MaterialTexture::SpecularWeight) == TextureEncoding::Linear,
          "Specular alpha/color texture roles or serialization changed");
    auto clearcoat = texturedSpecular;
    clearcoat.ClearcoatFactor = .6f;
    clearcoat.ClearcoatRoughness = .25f;
    const auto coatText = WriteMaterialText(clearcoat);
    Check(coatText.find("Version: 6") != std::string::npos &&
              ReadMaterialText(coatText) == clearcoat,
          "Clearcoat factors did not coexist with specular bindings in the native material");
    clearcoat.ClearcoatNormalScale = -.75f;
    for (const auto role : {MaterialTexture::ClearcoatWeight, MaterialTexture::ClearcoatRoughness,
                            MaterialTexture::ClearcoatNormal})
    {
        clearcoat.Textures[unsigned(role)] = specularTint;
        Check(MaterialTextureEncoding(role) == TextureEncoding::Linear, "Clearcoat maps require linear data");
    }
    const auto mappedCoat = WriteMaterialText(clearcoat);
    Check(mappedCoat.find("Version: 7") != std::string::npos &&
              ReadMaterialText(mappedCoat) == clearcoat,
          "Clearcoat maps, sampling or normal scale changed during material round trip");
    auto olderCoat = mappedCoat;
    olderCoat[olderCoat.find("Version: 7") + 9] = '6';
    rejects([&] { ReadMaterialText(olderCoat); });
    auto optical = clearcoat;
    optical.TransmissionFactor = .65f;
    optical.Textures[unsigned(MaterialTexture::Transmission)] = specularTint;
    const auto opticalText = WriteMaterialText(optical);
    Check(opticalText.find("Version: 8") != std::string::npos && ReadMaterialText(opticalText) == optical &&
              MaterialTextureEncoding(MaterialTexture::Transmission) == TextureEncoding::Linear,
          "Transmission factor or linear red texture binding changed during material round trip");
    auto olderOptical = opticalText;
    olderOptical[olderOptical.find("Version: 8") + 9] = '7';
    rejects([&] { ReadMaterialText(olderOptical); });
    auto volume = optical;
    volume.ThicknessFactor = .8f;
    volume.AttenuationDistance = 2.5f;
    volume.AttenuationColor = glm::vec3(.25f,.5f,.75f);
    volume.Textures[unsigned(MaterialTexture::Thickness)] = specularTint;
    const auto volumeText=WriteMaterialText(volume);
    Check(volumeText.find("Version: 9")!=std::string::npos && ReadMaterialText(volumeText)==volume &&
          MaterialTextureEncoding(MaterialTexture::Thickness)==TextureEncoding::Linear,
          "Volume parameters or thickness texture changed during material round trip");
    volume.Dispersion=.7f;
    const auto spectralText=WriteMaterialText(volume);
    Check(spectralText.find("Version: 11")!=std::string::npos && ReadMaterialText(spectralText)==volume,
          "Dispersion did not round-trip");
    auto brushed = volume;
    brushed.AnisotropyStrength = .82f;
    brushed.AnisotropyRotation = -1.3f;
    brushed.Textures[unsigned(MaterialTexture::Anisotropy)] = specularTint;
    const auto brushedText = WriteMaterialText(brushed);
    Check(brushedText.find("Version: 12") != std::string::npos &&
              ReadMaterialText(brushedText) == brushed &&
              MaterialTextureEncoding(MaterialTexture::Anisotropy) == TextureEncoding::Linear,
          "Anisotropy did not retain direction, strength, linear map and sampler");
    auto olderBrushed = brushedText;
    olderBrushed.replace(olderBrushed.find("Version: 12"), 11, "Version: 11");
    rejects([&] { ReadMaterialText(olderBrushed); });
    auto transmitting = brushed;
    transmitting.DiffuseTransmissionFactor = .625f;
    transmitting.DiffuseTransmissionColor = {.4f, .2f, .7f};
    transmitting.Textures[unsigned(MaterialTexture::DiffuseTransmissionWeight)] = specularTint;
    transmitting.Textures[unsigned(MaterialTexture::DiffuseTransmissionColor)] = specularTint;
    const auto diffuseText = WriteMaterialText(transmitting);
    Check(diffuseText.find("Version: 13") != std::string::npos &&
              ReadMaterialText(diffuseText) == transmitting &&
              MaterialTextureEncoding(MaterialTexture::DiffuseTransmissionWeight) == TextureEncoding::Linear &&
              MaterialTextureEncoding(MaterialTexture::DiffuseTransmissionColor) == TextureEncoding::SRGB,
          "Diffuse transmission lost authored factors, weight/color encodings or UV transform");
    auto sheen = transmitting;
    sheen.SheenColor = {.23f, .81f, .13f};
    sheen.SheenRoughness = .67f;
    sheen.Textures[unsigned(MaterialTexture::SheenColor)] = material.Textures[0];
    sheen.Textures[unsigned(MaterialTexture::SheenRoughness)] = remapped.Textures[0];
    const auto sheenText = WriteMaterialText(sheen);
    Check(sheenText.find("Version: 14") != std::string::npos && ReadMaterialText(sheenText) == sheen &&
              MaterialTextureEncoding(MaterialTexture::SheenColor) == TextureEncoding::SRGB &&
              MaterialTextureEncoding(MaterialTexture::SheenRoughness) == TextureEncoding::Linear,
          "Sheen lost native values, independent texture encodings or transformed UVs");
    auto olderSheen = sheenText;
    olderSheen.replace(olderSheen.find("Version: 14"), 11, "Version: 13");
    rejects([&] { ReadMaterialText(olderSheen); });
    auto film = sheen;
    film.IridescenceFactor = .78f;
    film.IridescenceIOR = 1.32f;
    film.IridescenceThicknessMinimum = 365;
    film.IridescenceThicknessMaximum = 42;
    film.Textures[unsigned(MaterialTexture::IridescenceWeight)] = remapped.Textures[0];
    film.Textures[unsigned(MaterialTexture::IridescenceThickness)] = specularTint;
    const auto filmText = WriteMaterialText(film);
    Check(filmText.find("Version: 15") != std::string::npos && ReadMaterialText(filmText) == film &&
              MaterialTextureEncoding(MaterialTexture::IridescenceWeight) == TextureEncoding::Linear &&
              MaterialTextureEncoding(MaterialTexture::IridescenceThickness) == TextureEncoding::Linear,
          "Iridescence lost native film values, descending endpoints or data texture bindings");
    auto olderFilm = filmText;
    olderFilm.replace(olderFilm.find("Version: 15"), 11, "Version: 14");
    rejects([&] { ReadMaterialText(olderFilm); });
    volume.AttenuationDistance=0;
    rejects([&] { WriteMaterialText(volume); });
    auto colorSpec = MaterialTextureSpecification(MaterialTexture::BaseColor, material.Textures[0]);
    auto dataSpec = MaterialTextureSpecification(MaterialTexture::Normal, material.Textures[2]);
    Check(colorSpec.Format == ImageFormat::RGBA8 && dataSpec.Format == ImageFormat::RGBA8 &&
              colorSpec.Encoding == TextureEncoding::SRGB &&
              dataSpec.Encoding == TextureEncoding::Linear,
          "Material file interpretation does not specify canonical color/data realizations");
    auto future = YAML::Load(WriteMaterialText(material));
    future["Material"]["Version"] = 16;
    YAML::Emitter out;
    out << future;
    rejects([&] { ReadMaterialText(out.c_str()); });
    future["Material"]["Version"] = 2;
    YAML::Emitter missingIOR;
    missingIOR << future;
    rejects([&] { ReadMaterialText(missingIOR.c_str()); });
    auto blend=material;
    blend.Alpha=MaterialAlpha::Blend;
    const auto blendText=WriteMaterialText(blend);
    Check(blendText.find("Version: 10")!=std::string::npos && ReadMaterialText(blendText)==blend,
          "Native alpha blending did not round-trip");
    blend.TransmissionFactor=.5f;
    rejects([&] { WriteMaterialText(blend); });
    MeshDefinition mesh{
        17, "Triangle", "Triangle/Import.himport", {{42, "Surface", "Triangle/Surface.hmat"}}};
    Check(WriteMeshText(ReadMeshText(WriteMeshText(mesh))) == WriteMeshText(mesh),
          "Mesh document identity/slot round trip failed");
    std::cout << "PASS: NIST SHA256 vectors; portable geometry/checksum/count/range/degenerate "
                 "validation; strict typed material/mesh round trips and usage-derived color/data "
                 "interpretation\n";
}
