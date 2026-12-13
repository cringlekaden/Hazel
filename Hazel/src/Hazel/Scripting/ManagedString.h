#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace Hazel::ManagedStrings {
    enum class NulPolicy { Reject, Preserve };

    // Input is pinned by the managed caller for the duration of the call.
    struct Input {
        const char16_t* Data;
        size_t Length;
    };

    // Output is freed by the managed caller through this module's ReleaseBuffer.
    // Length counts bytes, including when used for a blittable array.
    struct Output {
        void* Data;
        size_t Length;
    };

    Output AllocateOutput(size_t bytes);
    Output CopyOutput(std::string_view value);
    void ReleaseBuffer(void* data);

    // Full Windows extended paths fit this boundary; native asset ownership,
    // format and OS limits still apply. Never infer a shorter path from NUL.
    constexpr size_t PathUnits = 32768, PathBytes = 4 * PathUnits;

    // Null retains the scripting API's empty-string convention. Validate/count
    // the complete UTF-16 before allocating UTF-8.
    std::string Read(Input value, size_t maxUnits, size_t maxBytes,
                     const char* subject, NulPolicy nul = NulPolicy::Reject);
}
