--
-- Hazel
-- Cross-platform Premake configuration
--
-- Supported:
--   Windows x86_64 - Visual Studio / MSVC
--   Linux   x86_64 - GNU Make / GCC
--   macOS  arm64  - Xcode / Apple Clang
--
-- Projects:
--   GLFW, Glad, ImGui - static dependencies
--   Hazel             - static engine library
--   Nutella           - standalone project runtime
--

local workspaceRoot = path.getabsolute(".")
local imguiDir = workspaceRoot .. "/Hazel/vendor/imgui"
local glfwDir = workspaceRoot .. "/Hazel/vendor/GLFW"
local toolchain = json.decode(io.readfile(workspaceRoot .. "/scripts/internal/toolchain.json"))
local targetName, target
for name, value in pairs(toolchain.targets) do
    if value.premake_system == os.target() then targetName, target = name, value end
end
assert(target, "Unsupported Hazel target: " .. os.target())

-- Native Linux dialogs are implemented only in Platform/Linux.
local gtkIncludes = {}
local gtkLinks = {}
if os.target() == "linux" then
    for item in os.outputof("pkg-config --cflags-only-I gtk+-3.0"):gmatch("%-I([^%s]+)") do table.insert(gtkIncludes, item) end
    for item in os.outputof("pkg-config --libs-only-l gtk+-3.0"):gmatch("%-l([^%s]+)") do table.insert(gtkLinks, item) end
end

newoption
{
    trigger = "migration-tests",
    description = "Build focused migration verification executables"
}


newoption
{
    trigger = "shader-tools",
    description = "Build the pinned shader toolchain verification target"
}

workspace "Hazel"
    defines { "GLM_ENABLE_EXPERIMENTAL" }
    architecture (target.premake_architecture)
    defines { 'HZ_TARGET_SYSTEM="' .. targetName .. '"', 'HZ_TARGET_ARCHITECTURE="' .. target.architecture .. '"',
        'HZ_TARGET_EXECUTABLE_SUFFIX="' .. target.executable_suffix .. '"', 'HZ_BUILD_CONFIGURATION="%{cfg.buildcfg}"',
        'HZ_TARGET_EXPORT_SUPPORTED=' .. (target.export_supported and "1" or "0") }
    filter "system:macosx"
        systemversion (toolchain.targets.macos.deployment_target)
        -- This pinned Xcode generator otherwise selects NATIVE_ARCH_ACTUAL
        -- from its platform map, ignoring architecture(). The target contract,
        -- rather than the machine running Xcode, owns the product architecture.
        xcodebuildsettings {
            ["ARCHS"] = target.architecture,
            ["SDKROOT"] = "macosx",
            -- Restore Xcode's configuration identity: this pinned generator
            -- otherwise puts Debug and Release objects in the same directory.
            ["CONFIGURATION_TEMP_DIR"] = "$(PROJECT_TEMP_DIR)/$(CONFIGURATION)",
            ["ONLY_ACTIVE_ARCH"] = "YES",
            ["CODE_SIGNING_ALLOWED"] = "NO",
            ["HEADER_SEARCH_PATHS"] = "$(inherited) $(USER_HEADER_SEARCH_PATHS)"
        }
    filter {}
    -- Native asset cohorts have nested owned stages and immutable generations.
    -- Merge only long-path awareness; GLFW retains its existing DPI contract.
    filter { "system:windows", "kind:ConsoleApp or WindowedApp", "language:C or C++" }
        files { workspaceRoot .. "/Hazel/src/Platform/Windows/NativeAssets.manifest" }
    filter {}
    startproject "Hazelnut"

    configurations
    {
        "Debug",
        "Release",
        "Dist"
    }


--
-- Examples:
--
-- Debug-windows-x86_64
-- Debug-linux-x86_64
--
outputdir = "%{cfg.buildcfg}-" .. targetName .. "-" .. target.architecture


--
-- Absolute output locations.
--
-- These prevent generated project files inside Hazel/ and Nutella/
-- from incorrectly rebasing paths through ../ or ../../.
--
local binRoot    = workspaceRoot .. "/bin/" .. outputdir
local binIntRoot = workspaceRoot .. "/bin-int/" .. outputdir



--
-- Compatibility for older vendor Premake scripts.
--
-- Current Premake removed the legacy flags() API in favor of
-- dedicated settings. TheCherno's GLFW Premake file still uses
-- NoRuntimeChecks and NoIncrementalLink for its Debug-AS config.
--
if flags == nil then
    function flags(values)
        for _, value in ipairs(values) do
            if value == "NoRuntimeChecks" then
                runtimechecks "Off"

            elseif value == "NoIncrementalLink" then
                incrementallink "Off"

            else
                error(
                    "Unsupported legacy Premake flag in vendor script: "
                    .. tostring(value)
                )
            end
        end
    end
end



-- ================================================================
-- Dependencies
-- ================================================================

group "Dependencies"
    include "Hazel/vendor/GLFW"
    include "Hazel/vendor/Glad"
group ""



--
-- Extend the vendor ImGui project with needed backends.
--
project "ImGui"

    location "build/ImGui"

    kind "StaticLib"
    language "C++"
    cppdialect "C++17"

    targetdir (binRoot .. "/%{prj.name}")
    objdir (binIntRoot .. "/%{prj.name}")

    files
    {
        imguiDir .. "/imconfig.h",
        imguiDir .. "/imgui.h",
        imguiDir .. "/imgui.cpp",
        imguiDir .. "/imgui_draw.cpp",
        imguiDir .. "/imgui_tables.cpp",
        imguiDir .. "/imgui_widgets.cpp",
        imguiDir .. "/imgui_demo.cpp",
        imguiDir .. "/misc/cpp/imgui_stdlib.cpp",
        imguiDir .. "/misc/cpp/imgui_stdlib.h",

        imguiDir .. "/backends/imgui_impl_glfw.h",
        imguiDir .. "/backends/imgui_impl_glfw.cpp",

        imguiDir .. "/backends/imgui_impl_opengl3.h",
        imguiDir .. "/backends/imgui_impl_opengl3.cpp",
        imguiDir .. "/backends/imgui_impl_opengl3_loader.h"
    }

    includedirs
    {
        imguiDir,
        imguiDir .. "/backends",
        glfwDir .. "/include"
    }

    defines
    {
        "GLFW_INCLUDE_NONE"
    }

    filter "system:windows"
        systemversion "latest"
        staticruntime "Off"


    filter { "system:windows", "configurations:Debug" }
        runtime "Debug"

    filter { "system:windows", "configurations:Release" }
        runtime "Release"

    filter { "system:windows", "configurations:Dist" }
        runtime "Release"

    filter "system:linux"

    filter "configurations:Debug"
        symbols "On"

    filter "configurations:Release"
        optimize "On"

    filter "configurations:Dist"
        optimize "On"

    filter {}



--
-- Ensure GLFW uses the same Windows CRT as Hazel and Nutella.
--
-- staticruntime "Off":
--     Debug   -> /MDd
--     Release -> /MD
--     Dist    -> /MD
--
-- TheCherno's current GLFW Premake script already uses the dynamic
-- runtime, but keeping this explicit makes our intended configuration
-- clear and prevents CRT mismatches.
--

project "GLFW"

    filter "system:windows"
        staticruntime "Off"

    filter { "system:windows", "configurations:Debug" }
        runtime "Debug"

    filter { "system:windows", "configurations:Release" }
        runtime "Release"

    filter { "system:windows", "configurations:Dist" }
        runtime "Release"

    filter {}



-- ================================================================
-- Hazel
-- ================================================================

project "Hazel"

    location "Hazel"

    kind "StaticLib"
    language "C++"
    cppdialect "C++17"
    warnings "Extra"

    pchheader "hzpch.h"
    pchsource "Hazel/src/hzpch.cpp"

    targetdir (binRoot .. "/%{prj.name}")
    objdir    (binIntRoot .. "/%{prj.name}")


    files
    {
        "Hazel/src/**.h",
        "Hazel/src/**.cpp",
        "Hazel/src/**.mm",
        "Hazel/vendor/stb_image/**.h"
        -- ImageDecoder.cpp owns allocation hooks; vendor bytes stay pristine.
    }


    includedirs
    {
        "Hazel/src"
    }

    externalincludedirs
    {
        "Hazel/vendor/spdlog/include",
        "Hazel/vendor/GLFW/include",
        "Hazel/vendor/Glad/include",
        "Hazel/vendor/imgui",
        "Hazel/vendor/imgui/backends",
        "Hazel/vendor/glm",
        "Hazel/vendor/stb_image"
    }

    -- stb_image is third-party code. Keep Hazel's warnings enabled.
    filter "files:Hazel/src/Hazel/Renderer/Resources/ImageDecoder.cpp"
        warnings "Off"
        -- GCC 16 Debug mishandles SSE immediate intrinsics imported through PCH.
        -- Compile the clean vendor wrapper normally; retain SIMD and engine PCH.
        enablepch "Off"
    filter {}


    defines
    {
        "GLFW_INCLUDE_NONE"
    }



    -- ============================================================
    -- Windows
    -- ============================================================

    filter { "system:windows", "action:vs*" }
        -- fmt/spdlog requires UTF-8 source and execution character sets
        -- when compiled with MSVC.
        buildoptions { "/utf-8" }

    filter "system:windows"

        systemversion "latest"

        --
        -- Use Microsoft's dynamic CRT.
        --
        -- Combined with runtime "Debug"/"Release" below:
        --
        -- Debug   -> /MDd
        -- Release -> /MD
        -- Dist    -> /MD
        --
        staticruntime "Off"

        defines
        {
            "HZ_PLATFORM_WINDOWS"
        }

        --
        -- Do not compile Linux platform implementation files.
        --
        removefiles
        {
            "Hazel/src/Platform/Linux/**.cpp",
            "Hazel/src/Platform/macOS/**"
        }


    --
    -- Windows Debug CRT -> /MDd
    --
    filter { "system:windows", "configurations:Debug" }
        runtime "Debug"


    --
    -- Windows Release CRT -> /MD
    --
    filter { "system:windows", "configurations:Release" }
        runtime "Release"


    --
    -- Windows Distribution CRT -> /MD
    --
    filter { "system:windows", "configurations:Dist" }
        runtime "Release"



    -- ============================================================
    -- Linux
    -- ============================================================

    filter "system:linux"

        externalincludedirs (gtkIncludes)
        links (gtkLinks)
        toolset "gcc"

        defines
        {
            "HZ_PLATFORM_LINUX"
        }

        --
        -- Do not compile Windows platform implementation files.
        --
        removefiles
        {
            "Hazel/src/Platform/Windows/**.cpp",
            "Hazel/src/Platform/macOS/**"
        }

        
        --
        -- Keep libHazel.a in Hazel's output directory.
        --
        targetdir (binRoot .. "/Hazel")



    -- ============================================================
    -- Configurations
    -- ============================================================

    filter "configurations:Debug"

        defines
        {
            "HZ_DEBUG"
        }

        symbols "On"


    filter "configurations:Release"

        defines
        {
            "HZ_RELEASE"
        }

        optimize "On"


    filter "configurations:Dist"

        defines
        {
            "HZ_DIST"
        }

        optimize "On"


    filter {}



-- ================================================================
-- Nutella
-- ================================================================

project "Nutella"

    location "Nutella"

    kind "ConsoleApp"
    language "C++"
    cppdialect "C++17"
    warnings "Extra"

    targetdir (binRoot .. "/%{prj.name}")
    objdir    (binIntRoot .. "/%{prj.name}")
    debugdir  (workspaceRoot)


    files
    {
        "Nutella/src/**.h",
        "Nutella/src/**.cpp"
    }


    includedirs
    {
        "Hazel/src"
    }

    externalincludedirs
    {
        "Hazel/vendor/spdlog/include",
        "Hazel/vendor/glm",
        "Hazel/vendor/imgui"
    }


    links
    {
        "Hazel",
        "ImGui",
        "GLFW",
        "Glad"
    }


    -- ============================================================
    -- Windows
    -- ============================================================

    filter { "system:windows", "action:vs*" }
        -- Hazel's public headers include spdlog/fmt.
        buildoptions { "/utf-8" }

    filter "system:windows"

        systemversion "latest"

        files { _MAIN_SCRIPT_DIR .. "/Hazel/Hazel.rc" }
        resincludedirs { _MAIN_SCRIPT_DIR .. "/Hazel" }

        -- Nutella must use the same CRT as Hazel and GLFW.
        staticruntime "Off"

        defines
        {
            "HZ_PLATFORM_WINDOWS"
        }

        links
        {
            "opengl32"
        }

    --
    -- Windows Debug CRT -> /MDd
    --
    filter { "system:windows", "configurations:Debug" }
        runtime "Debug"


    --
    -- Windows Release CRT -> /MD
    --
    filter { "system:windows", "configurations:Release" }
        runtime "Release"


    --
    -- Windows Distribution CRT -> /MD
    --
    filter { "system:windows", "configurations:Dist" }
        runtime "Release"



    -- ============================================================
    -- Linux
    -- ============================================================

    filter "system:linux"

        toolset "gcc"

        defines
        {
            "HZ_PLATFORM_LINUX"
        }


        links
        {
            "GL",
            "X11",
            "Xrandr",
            "Xi",
            "Xcursor",
            "Xinerama",
            "pthread",
            "dl",
            "m"
        }


    -- ============================================================
    -- Configurations
    -- ============================================================

    filter "configurations:Debug"

        defines
        {
            "HZ_DEBUG"
        }

        symbols "On"


    filter "configurations:Release"

        defines
        {
            "HZ_RELEASE"
        }

        optimize "On"


    filter "configurations:Dist"

        defines
        {
            "HZ_DIST"
        }

        optimize "On"


    filter {}

HazelGTKIncludes = gtkIncludes
MigrationLinuxLinks = gtkLinks
include "Hazelnut"
include "tools/SpriteAssetAudit"
include "tools/HazelProject"

-- Opt-in GPU verification; requires a real desktop context when executed.
if _OPTIONS["migration-tests"] then
    MigrationLinuxLinks = gtkLinks
    include "tests/migration"
end

include "scripts/dependencies"
include "scripts/dependencies/scene-foundation.lua"
include "scripts/dependencies/fonts.lua"

include "scripts/dependencies/physics.lua"
include "scripts/dependencies/jolt.lua"

include "scripts/dependencies/importers.lua"
include "scripts/dependencies/animation.lua"

include "scripts/dependencies/editor.lua"
include "scripts/dependencies/typography.lua"
if os.target() == "macosx" then include "scripts/dependencies/macos.lua" end
include "scripts/dependencies/coral.lua"

project "Hazel"
    filter "system:not macosx"
        removefiles { "Hazel/src/Hazel/ImGui/Backends/**.mm" }
    filter {}
