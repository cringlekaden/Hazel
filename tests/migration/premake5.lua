local repoRoot = _MAIN_SCRIPT_DIR

for _, test in ipairs { "GameUIModelSmoke", "GameUIIntegrationSmoke", "RendererSmoke", "CoreSmoke", "RendererFeaturesSmoke", "SceneFoundationSmoke", "FontSmoke", "Renderer2DSmoke", "ProjectPhysicsSmoke", "CoralSmoke", "SceneSmoke", "SceneGPUSmoke", "EditorSmoke", "RuntimeSessionSmoke", "ExampleGamesSmoke", "SpriteSmoke" } do
project ("Migration" .. test)
    location (repoRoot .. "/build/Migration" .. test)
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++17"
    warnings "Extra"
    staticruntime "Off"
    targetdir (repoRoot .. "/bin/" .. outputdir .. "/%{prj.name}")
    objdir (repoRoot .. "/bin-int/" .. outputdir .. "/%{prj.name}")
    files { test == "ExampleGamesSmoke" and (repoRoot .. "/tests/examples/RuntimeSmoke.cpp") or (repoRoot .. "/tests/migration/" .. test .. ".cpp") }
    includedirs { repoRoot .. "/Hazel/src" }
    if test == "SceneFoundationSmoke" then
        files { repoRoot .. "/Hazelnut/src/Authoring/EditorDocuments.cpp",repoRoot .. "/Hazelnut/src/Authoring/EditorState.cpp",repoRoot .. "/Hazelnut/src/Authoring/EditorPreferences.cpp", repoRoot .. "/Hazelnut/src/Authoring/RendererLaunch.cpp" }
        includedirs { repoRoot .. "/Hazelnut/src" }
    end
    externalincludedirs
    {
        repoRoot .. "/Hazel/vendor/spdlog/include",
        repoRoot .. "/Hazel/vendor/imgui",
        repoRoot .. "/Hazel/vendor/glm",
        repoRoot .. "/Hazel/vendor/Glad/include",
        repoRoot .. "/Hazel/vendor/GLFW/include"
    }
    defines { "GLFW_INCLUDE_NONE" }
    if test == "SceneFoundationSmoke" then
        links {"HazelImport", "TinyGLTF3", "MikkTSpace"}
        externalincludedirs { repoRoot .. "/Hazel/vendor/meshoptimizer" }
    end
    links { "Hazel", "ImGui", "GLFW", "Glad" }

    filter "system:linux"
        defines { "HZ_PLATFORM_LINUX" }
        toolset "gcc"
        links (MigrationLinuxLinks)
        links { "GL", "X11", "Xrandr", "Xi", "Xcursor", "Xinerama", "pthread", "dl", "m" }
    filter "system:windows"
        defines { "HZ_PLATFORM_WINDOWS" }
        systemversion "latest"
        links { "opengl32", "Comdlg32", "Shell32", "Ole32", "Advapi32" }
    filter { "system:windows", "action:vs*" }
        buildoptions { "/utf-8" }
        -- These test hosts include multiple integration checks in one translation unit.
        -- Their Debug MSVC objects exceed the ordinary COFF section limit.
        if test == "EditorSmoke" or test == "Renderer2DSmoke" then
            buildoptions { "/bigobj" }
        end
    filter "configurations:Debug"
        defines { "HZ_DEBUG" }
        runtime "Debug"
        symbols "On"
    filter "configurations:Release"
        defines { "HZ_RELEASE" }
        runtime "Release"
        optimize "On"
    filter "configurations:Dist"
        defines { "HZ_DIST" }
        runtime "Release"
        optimize "On"
    filter {}

end

project "MigrationTypographySmoke"
    location (repoRoot .. "/build/MigrationTypographySmoke")
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++17"
    staticruntime "Off"
    warnings "Extra"
    targetdir (repoRoot .. "/bin/" .. outputdir .. "/%{prj.name}")
    objdir (repoRoot .. "/bin-int/" .. outputdir .. "/%{prj.name}")
    files { repoRoot .. "/tests/migration/TypographySmoke.cpp" }
    includedirs { repoRoot .. "/Hazel/src" }
    externalincludedirs { repoRoot .. "/Hazel/vendor/spdlog/include", repoRoot .. "/Hazel/vendor/glm",
        repoRoot .. "/Hazel/vendor/harfbuzz/src",
        repoRoot .. "/Hazel/vendor/libunibreak/src", repoRoot .. "/Hazel/vendor/SheenBidi/Headers" }
    links { "Hazel" }
    filter "system:linux"
        defines { "HZ_PLATFORM_LINUX" }
        links { "pthread" }
    filter "system:windows"
        defines { "HZ_PLATFORM_WINDOWS" }
        systemversion "latest"
    filter { "system:windows", "action:vs*" }
        buildoptions { "/utf-8" }
    filter "configurations:Debug"
        defines { "HZ_DEBUG" }
        runtime "Debug"
        symbols "On"
    filter { "configurations:Release or Dist" }
        runtime "Release"
        optimize "On"
    filter {}
