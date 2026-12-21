// Modified in this fork from TheCherno/Hazel 1feb705.
#pragma once

#include "Hazel/Renderer/Resources/Texture.h"

#include "Authoring/EditorActions.h"
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace Hazel
{

class ContentBrowserPanel
{
    friend class EditorWorkflowSmoke;
  public:
    ContentBrowserPanel();
    explicit ContentBrowserPanel(const std::filesystem::path &assetRoot);

    void OnImGuiRender();
    bool Visible=true;
    std::filesystem::path Folder() const {return m_CurrentDirectory.lexically_relative(m_BaseDirectory);}
    const std::string& Search() const {return m_Search;}
    int TypeFilter() const {return m_Type;}
    bool ListView() const {return m_List;}
    float Thumbnail() const {return m_ThumbnailSize;}
    bool Restore(const std::filesystem::path& folder, const std::string& search, int type, float thumbnail, bool list = false);
    void Refresh();
    void ReportRelocationError(const std::string& error) { m_Error = error; }
    std::function<void(const std::filesystem::path&, const std::filesystem::path&)> RequestRelocation;
    void SetImportStatus(const std::filesystem::path& path, const std::string& status)
    {
        const auto key = std::filesystem::weakly_canonical(path);
        if (status.empty()) m_ImportStatus.erase(key);
        else m_ImportStatus[key] = status;
    }
    std::map<std::string,std::string> ImportFailures() const;
    void RestoreFailures(const std::map<std::string,std::string>& failures);
    void Reveal(const std::filesystem::path &path, bool refresh = true);
    std::function<ActionAvailability(EditorAction)> Availability;
    std::function<void(const std::filesystem::path &)> SelectAsset;
    std::function<void(const std::filesystem::path &)> CreateSpriteSheet;
    std::function<void(bool)> ImportTexture;
    std::function<void(const std::filesystem::path&)> ReimportTexture;
    std::function<void(const std::filesystem::path&)> CreateFontFamily,CreateSpriteGraph,CreateSkeletalGraph,CreateUIStyle,CreateMaterial,CreateEnvironment,ImportEnvironment,ImportGLB;

  private:
    struct Entry
    {
        std::filesystem::path Path;
        std::string Relative, Name, Type;
        bool Directory = false;
        bool NeedsImport = false;
        bool NeedsLighting = false;
        std::filesystem::path Manifest{};
        std::filesystem::path ImportOwner{};
        std::filesystem::path MissingSource{};
    };
    struct Result
    {
        size_t Index;
        std::string Parent;
    };
    void UpdateResults();
    void DrawToolbar(bool canImport);
    void DropInto(const std::filesystem::path& folder);
    void DrawRelocationDialog();
    std::filesystem::path m_RelocateFrom;
    std::string m_RelocateInput;
    bool m_RequestDialog = false, m_Rename = false;
    void DrawBreadcrumbs(float width, bool compact);
    void DrawResults(const std::vector<Result>& results, bool reveal, bool canImport,
                     std::filesystem::path& openPath);
    bool Navigate(const std::filesystem::path &path);
    bool Allowed(EditorAction action) const;
    std::filesystem::path m_BaseDirectory;
    std::filesystem::path m_CurrentDirectory;
    std::filesystem::path m_Selected;
    std::vector<Entry> m_Entries;
    std::vector<Result> m_Results;
    std::filesystem::path m_ResultFolder;
    std::string m_ResultSearch;
    int m_ResultType = -1;
    std::string m_Search, m_Error;
    int m_Type = 0;
    std::map<std::filesystem::path,std::string> m_ImportStatus;
    bool m_List = false, m_Reveal = false, m_FocusResults = false;
    float m_PreviousScroll = 0;
    int m_ScrollFrame = -4;
    float m_ThumbnailSize = 80;
    float m_LastTileWidth = 0, m_LastRowHeight = 0;
    int m_LastColumns = 0;

    Ref<Texture2D> m_DirectoryIcon;
    Ref<Texture2D> m_FileIcon;
};

} // namespace Hazel
