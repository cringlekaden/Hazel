#pragma once

#include <stdexcept>

namespace Hazel {
    // Raised only after returning from managed construction or initial OnCreate.
    class ScriptInitializationError final : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };
}
