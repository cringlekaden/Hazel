#pragma once
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/Resources/EditorTexture.h"

namespace Hazel::MaterialPreview
{
inline constexpr unsigned Resolution = 160;
inline constexpr size_t PayloadBudget = 10u * 1024 * 1024;
inline constexpr size_t ImageBytes = size_t(Resolution) * Resolution * 4;
inline constexpr size_t Capacity = PayloadBudget / ImageBytes < 256 ? PayloadBudget / ImageBytes : 256;
inline constexpr const char* OnSelection = "Preview on selection";

struct Result
{
    EditorTexture Image;
    std::string Status;
    unsigned Width=Resolution, Height=Resolution;
    bool DirectLights = false;
};
void Bind(const Ref<ProjectAssets>& assets);
void RenderNext();
size_t ResidentImageBytes();
Result Cached(const Ref<ProjectAssets>& assets,const std::filesystem::path& path);
void ForgetDraft(const Ref<ProjectAssets>& assets,const std::filesystem::path& path);
Result Request(const Ref<ProjectAssets>& assets, const std::filesystem::path& path,
               int priority, const MaterialDefinition* draft = nullptr, SpriteID region = 0);
void Panorama(const Ref<ProjectAssets>& assets,const std::filesystem::path& path);
// Call once on explicit selection. External files have no project revision.
void SelectSource(const Ref<ProjectAssets>& assets,const std::filesystem::path& chosenFile);
void SourceReview(const Ref<ProjectAssets>& assets, const std::filesystem::path& chosenFile,
                  const std::string& expectedHash = {});
void Tile(const Ref<ProjectAssets>& assets, const std::filesystem::path& path,
          float size, int priority, const MaterialDefinition* draft = nullptr, SpriteID region = 0);
}
