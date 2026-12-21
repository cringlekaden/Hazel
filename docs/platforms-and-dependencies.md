# Platforms, dependencies and licensing

## Platform status

Alpha v2 targets local builds from source on Apple Silicon. Native rendering uses Metal 4. OpenGL support has ended. [Alpha v1](https://github.com/cringlekaden/Hazel/releases/tag/v0.1.0-alpha) remains available with its original Windows and Linux downloads.

| Target | Requirements and limits |
| --- | --- |
| Apple Silicon | Native arm64, macOS 27 or newer and Metal 4. Local packages use ad-hoc signatures. No Developer ID or notarized downloads. |
| Windows x64 | CPU and managed development with Visual Studio 2022 or Build Tools. No v2 graphics or game export. |
| Linux x86-64 | CPU and managed development on Ubuntu 24.04 with the [listed development packages](getting-started.md#windows-and-linux-development). No v2 graphics or game export. |

Intel Macs, Rosetta, native Wayland and cross-platform export are unsupported. Vulkan is future work. Development checks used one 16 GB M4 Mac mini with a single display, macOS 27.4 arm64, Xcode 27.3, the macOS 27.3 SDK and Python 3.15.2. The deployment target is macOS 27.0. Performance varies with the GPU, content and settings. High resolutions, high refresh rates, long-session stability and thermal behavior remain unqualified. Some hosted checks run without graphics hardware.

## Dependencies

[Set up the checkout](getting-started.md#prepare-the-source-build) with Git, Python and pip. On Mac use full Xcode with the macOS 27 SDK and Metal toolchain. [Locally packaged tools](packaging.md#if-tools-are-missing) include the SDK for building scripts but require a separate Python interpreter. A standalone game includes its runtime and compiled shaders.

| Input | Source and role |
| --- | --- |
| GLFW, GLM, ImGui, ImGuizmo, spdlog, YAML, Box2D, metal-cpp and font libraries | [Git submodules](../.gitmodules) pinned by the checkout, including nested msdfgen, FreeType and dlg |
| Premake and PyYAML | [Toolchain pins](../scripts/internal/toolchain.json). Setup prepares Premake and PyYAML 6.0.3 under `build/tools`. |
| Slang 2026.24 | [Release checksums](../scripts/dependencies/slang.json) and [license](https://github.com/shader-slang/slang/blob/v2026.24/LICENSE). The first Mac shader build downloads the compiler into `build/dependencies/slang`. For offline shader builds prepopulate that directory with the pinned archive. Separate SPIR-V checks use Vulkan SDK 1.4.341.0 command-line tools. |
| shaderc, glslang, SPIR-V Headers, Tools and Cross | [Pinned sources](../scripts/dependencies/shader-tools.json) built locally through Premake |
| C# | [Coral](https://github.com/StudioCherno/Coral/tree/31a0a1b1b4673e678cd09371901f9b66629f14d2) and the [pinned .NET 10 SDK 10.0.405 and runtime 10.0.16](../scripts/internal/toolchain.json). Keep the licenses and third-party notices with the files they cover. |
| Asset import | [TinyGLTF notices](../Hazel/vendor/tinygltf3/NOTICE.md) and [MikkTSpace notice](../Hazel/vendor/mikktspace/NOTICE.txt) |
| Audio | [miniaudio 0.11.22 source and license record](../Hazel/vendor/miniaudio/PROVENANCE.json) |
| Typography | [HarfBuzz 12.3.2, libunibreak 8.0, SheenBidi 3.0.0 and Unicode 17 notices](../scripts/dependencies/licenses/typography/NOTICE.md) |
| Physics and animation | [Jolt](../Hazel/vendor/JoltPhysics/LICENSE), [Box2D](../.gitmodules) and [ozz-animation](../Hazel/vendor/ozz-animation/LICENSE.md) |

## Licensing and provenance

Hazel retains the upstream [Apache-2.0 license](../LICENSE). This is an independent fork of [TheCherno’s public Hazel repository](https://github.com/TheCherno/Hazel/tree/1feb70572fa87fa1c4ba784a2cfeada5b4a500db). No affiliation with or endorsement by the commercial Hazel product is implied.

| Material | Notice or credit |
| --- | --- |
| Editor | [ImGui Metal 4 backport](../Hazel/src/Hazel/ImGui/Backends/README.md), [Lucide icon atlas](../Hazelnut/Resources/Icons/Lucide-LICENSE.txt) and [node editor](../Hazelnut/vendor/imgui-node-editor/LICENSE) |
| Shadow reconstruction | Research reference for temporal visibility filtering and rejection of old samples · [AMD FidelityFX Denoiser](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/denoiser/) |
| Ambient occlusion | [Intel XeGTAO](../Hazel/Resources/shaders/XeGTAO/LICENSE) |
| Typography | [Open Sans](../Hazel/Resources/fonts/opensans/LICENSE.txt), [dependency notices](../scripts/dependencies/licenses/typography/NOTICE.md) and [Unicode License V3](../scripts/dependencies/licenses/typography/LICENSE-Unicode.txt) |
| Examples | [Platformer artwork, audio and type](../examples/Platformer/Assets/Credits.txt) and [Endless Runner character, sound and font credits](../examples/EndlessRunner/Assets/Credits.txt) |

The engine license does not settle rights to third-party content, names or artwork. Keep the packaged licenses, font notices, game credits and runtime third-party notices with the files they cover. Review the terms of your own assets before [export](packaging.md). Check the SDK and embedded package notices separately if you intend to redistribute the authoring tools.
