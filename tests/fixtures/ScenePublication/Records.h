#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

// Qualification-only projection of the resolved scene. No device handles in records.
namespace Publication {
struct alignas(16) Binding { uint32_t geometry, material, generation, primitive; };
struct alignas(16) Material { uint32_t generation, payload, revision, reserved; };
struct Input { Binding bindings[4]; Material materials[2]; };
using Row = std::array<uint32_t, 4>;
using Results = std::array<Row, 4>;
static_assert(sizeof(Binding) == 16 && sizeof(Material) == 16 && sizeof(Input) == 96);
static_assert(sizeof(Results) == 64);

inline Input Records(uint32_t revision)
{
    // Two valid overrides, one stale slot and one invalid index.
    return {{{7, 1, 9, 41}, {7, 0, 3, 41}, {7, 1, 8, 41}, {7, 2, 1, 41}},
            {{3, 0, 5, 0}, {9, 1, revision, 0}}};
}

inline void Verify(const void* data, uint32_t revision)
{
    const Results expected{{{7, 41, revision, 1000 + revision}, {7, 41, 5, 123}, {}, {}}};
    Results actual{};
    std::memcpy(&actual, data, sizeof(actual));
    for (size_t i = 0; i < actual.size(); ++i)
        if (actual[i] != expected[i])
            throw std::runtime_error("Unexpected publication revision " + std::to_string(revision)
                + " at binding " + std::to_string(i));
}
}
