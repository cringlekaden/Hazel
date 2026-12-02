#pragma once

#include "ImportedSceneData.h"
#include "ImportFixture.h"
#include "meshoptimizer.h"

#include <array>
#include <sstream>
#include <stdexcept>

inline void GLBMeshoptChecks()
{
    using namespace Hazel;
    using namespace Hazel::Import;
    const std::array<glm::vec3, 4> positions = {{
        {-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}
    }};
    const unsigned int indices[] = {0, 1, 2, 0, 2, 3};
    std::string raw;
    for (const auto &position : positions)
        for (const auto value : {position.x, position.y, position.z})
        {
            uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            ImportU32(raw, bits);
        }
    for (auto i : indices)
    {
        raw += char(i);
        raw += '\0';
    }
    const auto source = [&](const std::string &extension, int version, bool sequence,
                            bool required, bool corrupt, bool badCount) {
        std::string bin = raw;
        std::ostringstream views;
        if (!extension.empty())
        {
            std::vector<uint8_t> attribute(meshopt_encodeVertexBufferBound(positions.size(), 12));
            const auto encoded = meshopt_encodeVertexBufferLevel(attribute.data(), attribute.size(),
                raw.data(), positions.size(), 12, 2, version);
            Check(encoded, "meshopt failed to generate matched attribute fixture");
            if (corrupt) attribute[0] = 0;
            const auto attributeOffset = bin.size();
            bin.append(reinterpret_cast<const char *>(attribute.data()), encoded);
            std::vector<uint8_t> index(meshopt_encodeIndexBufferBound(6, positions.size()));
            const auto indexSize = sequence ?
                meshopt_encodeIndexSequence(index.data(), index.size(), indices, 6) :
                meshopt_encodeIndexBuffer(index.data(), index.size(), indices, 6);
            Check(indexSize, "meshopt failed to generate matched index fixture");
            const auto indexOffset = bin.size();
            bin.append(reinterpret_cast<const char *>(index.data()), indexSize);
            const auto view = [&](unsigned offset, unsigned length, size_t stride, unsigned count,
                                  const char *mode, size_t encodedOffset, size_t encodedSize, int target) {
                views << "{\"buffer\":" << (required ? 1 : 0)
                      << ",\"byteOffset\":" << offset << ",\"byteLength\":" << length
                      << ",\"target\":" << target
                      << ",\"extensions\":{\"" << extension << "\":{\"buffer\":0,\"byteOffset\":"
                      << encodedOffset << ",\"byteLength\":" << encodedSize
                      << ",\"byteStride\":" << stride << ",\"count\":" << count
                      << ",\"mode\":\"" << mode << "\"}}}";
            };
            view(0, 48, 12, badCount ? 5 : 4, "ATTRIBUTES", attributeOffset, encoded, 34962);
            views << ',';
            view(48, 12, 2, 6, sequence ? "INDICES" : "TRIANGLES", indexOffset, indexSize, 34963);
        }
        else
            views << R"({"buffer":0,"byteLength":48,"target":34962},
                         {"buffer":0,"byteOffset":48,"byteLength":12,"target":34963})";
        std::ostringstream json;
        json << R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":)" << bin.size() << '}';
        if (required)
            json << ",{\"byteLength\":60,\"extensions\":{\"" << extension
                 << "\":{\"fallback\":true}}}";
        json << "],\"bufferViews\":[" << views.str() << ']';
        if (!extension.empty())
            json << ",\"extensionsUsed\":[\"" << extension << "\"]";
        if (required)
            json << ",\"extensionsRequired\":[\"" << extension << "\"]";
        json << R"(,"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
                                {"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"}],
                   "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
                   "nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
        return ImportGLB(json.str(), bin);
    };
    const auto cook = [](const std::string &bytes) {
        const auto imported = ReadGLB(bytes, -1);
        return EncodeGeometry(CookMesh(imported.Meshes.front(), imported.Materials, 91, {92}));
    };
    const auto plain = cook(source("", 0, false, false, false, false));
    for (const auto &extension : {std::string("EXT_meshopt_compression"), std::string("KHR_meshopt_compression")})
    {
        const bool khr = extension[0] == 'K';
        for (const bool sequence : {false, true})
            Check(cook(source(extension, int(khr), sequence, true, false, false)) == plain,
                  "meshopt changed cooked vertices, topology, slots or bounds");
        Check(cook(source(extension, 0, false, false, true, false)) == plain,
              "optional malformed meshopt stream lost the core fallback");
        for (const auto badCount : {false, true})
        {
            bool rejected = false;
            try { cook(source(extension, 0, false, true, !badCount, badCount)); }
            catch (const std::runtime_error &) { rejected = true; }
            Check(rejected, "required malformed meshopt stream or layout was accepted");
        }
    }
    std::cout << "PASS: EXT/KHR meshopt matched native geometry, both index modes and malformed input\n";
}
