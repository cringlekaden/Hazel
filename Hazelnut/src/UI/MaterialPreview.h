#pragma once
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/Resources/EditorTexture.h"

namespace Hazel::MaterialPreview
{
inline constexpr unsigned Resolution = 160;

struct Result
{
    EditorTexture Image;
    std::string Status;
    unsigned Width=Resolution, Height=Resolution;
};
void Bind(const Ref<ProjectAssets>& assets);
void RenderNext();
size_t ResidentImageBytes();
Result Cached(const Ref<ProjectAssets>& assets,const std::filesystem::path& path);
void ForgetDraft(const Ref<ProjectAssets>& assets,const std::filesystem::path& path);
Result Request(const Ref<ProjectAssets>& assets, const std::filesystem::path& path,
               int priority, const MaterialDefinition* draft = nullptr, SpriteID region = 0);
void Panorama(const Ref<ProjectAssets>& assets,const std::filesystem::path& path);
void SourceReview(const Ref<ProjectAssets>& assets,const std::filesystem::path& chosenFile);
void Tile(const Ref<ProjectAssets>& assets, const std::filesystem::path& path,
          float size, int priority, const MaterialDefinition* draft = nullptr, SpriteID region = 0);
}
