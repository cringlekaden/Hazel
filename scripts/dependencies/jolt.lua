-- Vendored Jolt 5.5.0. Link its objects into Hazel like the ozz runtime.
local source = _MAIN_SCRIPT_DIR .. "/Hazel/vendor/JoltPhysics"
project "Hazel"
    defines { "JPH_DOUBLE_PRECISION" }
    externalincludedirs { source }
    files { source .. "/Jolt/**.cpp" }
    -- Hazel's Release does not define NDEBUG. Keep Jolt assertions enabled in Debug only.
    filter "configurations:Release or Dist"
        defines { "JPH_NO_DEBUG" }
    filter {}
    filter "files:**/JoltPhysics/Jolt/**.cpp"
        enablepch "Off"
        warnings "Off"
    filter {}
