// Modified in this fork from TheCherno/Hazel 1feb705.
#pragma once

#include <Coral/Assembly.hpp>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <type_traits>

namespace Hazel {

    class ScriptGlue
    {
    public:
        static void RegisterFunctions(Coral::ManagedAssembly& core);

    private:
        static void RegisterHierarchyFunctions(Coral::ManagedAssembly& core);
    };

    namespace ScriptBindings {
        struct Error {
            const char* Message;
            size_t Length;
            const char* Parameter;
        };

        class ArgumentError : public std::runtime_error {
        public:
            ArgumentError(const char* parameter, const char* message)
                : std::runtime_error(message), Parameter(parameter) {}

            const char* const Parameter;
        };

        void SetError(Error& error, const char* message, const char* parameter = nullptr) noexcept;

        template<typename T>
        using Wire = std::conditional_t<std::is_same_v<T, bool>, uint8_t, T>;

        template<auto Function>
        struct Binding;

        template<typename R, typename... Args, R (*Function)(Args...)>
        struct Binding<Function> {
            // Keep C++ exceptions on this side of the unmanaged call.
            static Wire<R> Invoke(Wire<Args>... args, Error* error) noexcept
            {
                try {
                    if constexpr (std::is_void_v<R>)
                        Function(static_cast<Args>(args)...);
                    else
                        return static_cast<Wire<R>>(Function(static_cast<Args>(args)...));
                } catch (const ArgumentError& e) {
                    SetError(*error, e.what(), e.Parameter);
                } catch (const std::exception& e) {
                    SetError(*error, e.what());
                } catch (...) {
                    SetError(*error, "Unknown native scripting error");
                }

                if constexpr (!std::is_void_v<R>)
                    return {};
            }
        };

        template<auto Function>
        void Register(Coral::ManagedAssembly& core, const char* name)
        {
            core.AddInternalCall("Hazel.InternalCalls", name, reinterpret_cast<void*>(Binding<Function>::Invoke));
        }
    }
}
