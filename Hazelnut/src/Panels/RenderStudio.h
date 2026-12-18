#pragma once
#include "Hazel/Renderer/Scene/StillJob.h"
#include <map>
#include <vector>

namespace Hazel {
class EditorLayer;
class Texture2D;

class RenderStudio {
public:
    bool Visible=false;
    void Open();
    void Draw(EditorLayer&);
    void Tick(const Ref<Scene>& scene);
    bool Busy() const;
    void Cancel();
private:
    friend class EditorWorkflowSmoke;
    struct Region {
        glm::uvec2 Origin, Size;
        Ref<Texture2D> Texture, Previous;
        unsigned Reduction=0;
        float Stops=0;
    };
    struct Image {
        std::unique_ptr<StillJob> Job;
        StillSettings Settings;
        std::string Camera, ReplayHint;
        std::string Command() const;
        std::vector<Region> Regions;
        float Stops=0, DisplayedStops=0;
        uint64_t SceneID=0;
        void DropTextures();
        void Upload(Region&,unsigned reduction);
    };
    struct CameraChoice {
        uint64_t ID;
        std::string Name;
    };
    std::vector<CameraChoice> Cameras(Scene&);
    StillSettings Capture(EditorLayer&);
    void Start(EditorLayer&);
    void Export();
    void Setup(EditorLayer&);
    struct Preset {
        uint32_t Width, Height, Samples, Depth, Seed;
        void Validate() const;
    };
    enum class PresetEdit { Save, Update, Delete };
    void LoadPresets(const std::filesystem::path& file);
    void EditPreset(PresetEdit action);
    void ApplyPreset(const std::string& name);
    void Presets();
    std::map<std::string,Preset> m_Presets;
    std::filesystem::path m_PresetFile;
    std::string m_PresetBytes, m_Preset, m_NewPreset, m_PresetError;
    bool m_ConfirmDelete=false;
    void Footer(EditorLayer&,float actionWidth);
    void Inspect();
    void Viewer(Image&,glm::vec2 area);
    void Status();
    void Close();
    void Zoom(float scale,glm::vec2 offset={});
    void Fit();

    Image m_Render, m_Result;
    StillSettings m_Draft;
    uint64_t m_Scene=0,m_Camera=0,m_AccelerationScene=0;
    int m_Resolution=0,m_Quality=0,m_Format=0;
    std::string m_Width="1920",m_Height="1080",m_Samples="16",m_Seed="1";
    std::string m_Name="Still",m_Folder,m_Error,m_Message,m_DisplayError,m_Issue;
    std::filesystem::path m_Destination;
    bool m_FollowActive=false,m_ViewPrevious=false;
    bool m_Focus=false,m_Inspect=false,m_Cancelling=false,m_UseView=false,m_Controls=true;
    float m_Zoom=0,m_Scale=1;
    glm::vec2 m_Pan{};
};
}
