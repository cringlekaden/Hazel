-- The runtime is part of Hazel. The offline builder is part of HazelImport.
local root = _MAIN_SCRIPT_DIR
local ozz = root .. "/Hazel/vendor/ozz-animation"
project "Hazel"
    externalincludedirs { ozz .. "/include" }
    includedirs { ozz .. "/src" }
    files { ozz .. "/src/base/**.cc", ozz .. "/src/animation/runtime/**.cc" }
    filter "files:**/ozz-animation/**.cc"
        enablepch "Off"
    filter {}
project "HazelImport"
    externalincludedirs { ozz .. "/include" }
    includedirs { ozz .. "/src" }
    files { ozz .. "/src/animation/offline/**.cc" }
    filter {}
