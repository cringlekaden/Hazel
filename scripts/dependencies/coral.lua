-- Coral is acquired and patched by the dispatcher before native generation.
local root = _MAIN_SCRIPT_DIR
local pins = json.decode(io.readfile(root .. "/scripts/internal/toolchain.json")).dotnet
local system = os.target() == "macosx" and "macos" or os.target()
local rid = pins.artifacts[system].rid
local native = root .. "/build/dependencies/coral/Coral.Native"
local host = root .. "/build/dependencies/dotnet/packs/Microsoft.NETCore.App.Host." .. rid
    .. "/" .. pins.runtime .. "/runtimes/" .. rid .. "/native"
local python = assert(os.getenv("HAZEL_PYTHON"), "Generate through scripts/hazel.py")
assert(os.isfile(host .. "/nethost.h"), "Prepare the pinned .NET SDK through scripts/hazel.py")

local managed = { "Coral.Managed", "Hazel-ScriptCore", "PackageAudit" }
if _OPTIONS["migration-tests"] then table.insert(managed, "MigrationManagedFixture") end
for _, name in ipairs(managed) do
    project (name)
        kind "Utility"
        language "C++"
        location (root .. "/build/" .. name)
        targetdir (root .. "/bin/" .. outputdir .. "/" .. name)
        objdir (root .. "/bin-int/" .. outputdir .. "/" .. name)
        local command = '"' .. python .. '" "' .. root .. '/scripts/internal/build_managed.py" %{cfg.buildcfg} ' .. name
        filter "action:gmake"
            -- The pinned gmake Utility generator leaves TARGET unset.
            kind "Makefile"
            buildcommands { command }
        filter "action:not gmake"
            prebuildcommands { command }
        filter {}
end
if _OPTIONS["migration-tests"] then
    project "MigrationManagedFixture"
        dependson { "Hazel-ScriptCore" }
end

project "Coral.Native"
    location (root .. "/build/Coral.Native")
    kind "StaticLib"
    language "C++"
    cppdialect "C++17"
    staticruntime "Off"
    targetdir (root .. "/bin/" .. outputdir .. "/%{prj.name}")
    objdir (root .. "/bin-int/" .. outputdir .. "/%{prj.name}")
    files { native .. "/Source/Coral/**.cpp", native .. "/Source/**.hpp", native .. "/Include/Coral/**.hpp" }
    includedirs { native .. "/Source", native .. "/Include" }
    externalincludedirs { host }
    filter "system:not macosx"
        forceincludes { "CoralPCH.hpp" }
    filter "system:macosx"
        defines { 'CORAL_DOTNET_RUNTIME_VERSION="' .. pins.runtime .. '"' }
        xcodebuildsettings { ["GCC_PREFIX_HEADER"] = native .. "/Source/CoralPCH.hpp" }
    filter { "system:macosx", "configurations:Release" }
        -- Keep the two Coral diagnostics using __FILE__ portable in the player.
        buildoptions { '-ffile-prefix-map="' .. root .. '/=Hazel/"' }
    filter "system:linux"
        defines { "NETHOST_USE_AS_STATIC" }
    filter "system:windows"
        systemversion "latest"
        buildoptions { "/utf-8" }
    filter "configurations:Debug"
        symbols "On"
        runtime "Debug"
    filter "configurations:Release or Dist"
        optimize "On"
        runtime "Release"
    filter {}

project "Hazel"
    externalincludedirs { native .. "/Include" }
    dependson { "Coral.Native" }

local apps = { "Hazelnut", "Nutella", "HazelProject", "SpriteAssetAudit" }
local consumers = table.join(apps)
for _, name in ipairs(apps) do
    project (name)
        dependson { "Hazel-ScriptCore", "Coral.Managed" }
end
if system == "macos" then
    table.insert(consumers, "MetalShaderTools")
end
if _OPTIONS["migration-tests"] then
    for _, name in ipairs {
        "CoralSmoke", "SceneSmoke", "SceneGPUSmoke", "RuntimeSessionSmoke", "SpriteSmoke", "EditorSmoke"
    } do
        project ("Migration" .. name)
            dependson { "MigrationManagedFixture", "Coral.Managed" }
    end
    project "MigrationExampleGamesSmoke"
        dependson { "Hazel-ScriptCore", "Coral.Managed" }
        filter "system:windows"
            links { "Dbghelp" }
        filter {}
    local tests = json.decode(io.readfile(root .. "/scripts/internal/testing/native-tests.json"))
    for _, test in ipairs(tests) do
        if test.name ~= "ImportDependencySmoke" and test.name ~= "ShaderToolsSmoke" then
            table.insert(consumers, "Migration" .. test.name)
        end
    end
    table.insert(consumers, "MigrationExampleGamesSmoke")
    if system == "macos" then
        for _, name in ipairs { "MacOSSDKIntegration", "MacOSPlatformServices", "MetalM1Smoke",
            "MetalM2ASmoke", "MetalShaderSmoke", "MetalRenderer2DQuadSmoke" } do
            table.insert(consumers, name)
        end
    end
end
for _, name in ipairs(consumers) do
    project (name)
        externalincludedirs { native .. "/Include" }
        links { "Coral.Native" }
        filter "system:linux"
            libdirs { host }
            links { ":libnethost.a" }
            runpathdirs { "$$ORIGIN/lib" }
            linkoptions { "-Wl,--disable-new-dtags" }
        filter "system:windows"
            links { host .. "/nethost.lib" }
            postbuildcommands { '{COPYFILE} "' .. host .. '/nethost.dll" "%{cfg.targetdir}/nethost.dll"' }
        filter {}
end
