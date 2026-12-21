#include "RenderStudio.h"
#include "EditorLayer.h"
#include "Authoring/AuthoringPanel.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Authoring/EditorBrand.h"
#include "UI/EditorIcons.h"
#include "Hazel/Core/DocumentSchema.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/FileLease.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/Renderer/Scene/StillExport.h"
#include "Hazel/Utils/PlatformUtils.h"
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <iterator>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace Hazel {
namespace {
namespace fs=std::filesystem;
constexpr glm::uvec2 Sizes[]={{1920,1080},{2560,1440},{3840,2160},{7680,4320}};
constexpr unsigned Samples[]={16,64,256,1024};
uint32_t Number(const std::string& value,const char* field) {
    uint32_t n{};
    auto end=value.data()+value.size();
    auto parsed=std::from_chars(value.data(),end,n);
    if (parsed.ec!=std::errc{} || parsed.ptr!=end)
        throw std::invalid_argument(std::string(field)+" must be an unsigned 32-bit integer.");
    return n;
}
std::string Duration(double seconds) {
    const auto total=static_cast<unsigned long long>(seconds);
    char text[48];
    if (total>=3600) std::snprintf(text,sizeof text,"%lluh %llum",total/3600,total/60%60);
    else std::snprintf(text,sizeof text,"%llu:%02llu",total/60,total%60);
    return text;
}
void Label(const char* title) {
    ImGui::Spacing();
    ImGui::TextDisabled("%s",title);
    ImGui::SetNextItemWidth(-1);
}
void Field(const char* id,std::string& value,float width=-1) {
    ImGui::SetNextItemWidth(width);
    ImGui::InputText(id,&value,ImGuiInputTextFlags_CharsDecimal|ImGuiInputTextFlags_AutoSelectAll);
}
void LensSummary(const StillSettings& cfg) {
    const auto& camera=cfg.Camera;
    if (cfg.ThinLens && camera.Physical) {
        const auto& lens=*camera.Physical;
        ImGui::TextWrapped("%.4g mm · f/%.3g · %.5g m",lens.FocalLengthMM,lens.Aperture,lens.FocusDistance);
        ImGui::TextWrapped("%.5g s · ISO %.5g · %s compensation %+.2f EV",lens.ShutterSeconds,lens.ISO,
                           camera.ExposureOverride ? "camera" : "scene",camera.CompensationStops);
    } else ImGui::TextDisabled("Pinhole");
}
ImVec2 Point(glm::vec2 p) { return {p.x,p.y}; }
}

void RenderStudio::Open() { Visible=m_Focus=true; }

std::vector<RenderStudio::CameraChoice> RenderStudio::Cameras(Scene& scene) {
    std::vector<CameraChoice> list{{0,"Current viewport"}};
    auto primary=scene.GetPrimaryCameraEntity();
    if (primary) list.push_back({primary.GetUUID(),"Primary · "+primary.GetName()});
    for (auto handle:scene.GetAllEntitiesWith<CameraComponent>()) {
        Entity camera{handle,&scene};
        if (camera!=primary && scene.IsEntityValid(camera.GetUUID()))
            list.push_back({camera.GetUUID(),camera.GetName()});
    }
    // Authored view bookmarks borrow the primary lens, just like CLI pose IDs.
    if (primary) for (auto id:scene.GetChildrenView(UUID(0))) {
        auto group=scene.GetEntityByUUID(id);
        if (!group || group.GetName()!="Views") continue;
        for (auto child:scene.GetChildrenView(id)) {
            auto pose=scene.GetEntityByUUID(child);
            if (pose && !pose.HasComponent<CameraComponent>() && scene.IsEntityValid(child))
                list.push_back({child,pose.GetName()+" · Marker (primary lens)"});
        }
    }
    return list;
}

StillSettings RenderStudio::Capture(EditorLayer& editor) {
    if (!editor.m_ActiveScene || editor.m_ProjectPath.empty())
        throw std::invalid_argument("Open a project and a scene first.");
    auto& scene=*editor.m_ActiveScene;
    if (!scene.Presentation().SceneReferred)
        throw std::invalid_argument("Choose scene-referred presentation in Scene Settings.");
    auto cfg=m_Draft;
    if (cfg.ThinLens && (!m_Camera || m_FollowActive))
        throw std::invalid_argument("Choose Primary or a named perspective camera with Frame using lens and manual focus.");
    cfg.Route=StillRoute::Studio;
    cfg.Project=fs::absolute(editor.m_ProjectPath);
    cfg.Extent={Number(m_Width,"Width"),Number(m_Height,"Height")};
    if (!cfg.Extent.x || !cfg.Extent.y || uint64_t(cfg.Extent.x)*cfg.Extent.y>UINT32_MAX)
        throw std::invalid_argument("Use positive dimensions with at most 4,294,967,295 pixels.");
    cfg.Samples=Number(m_Samples,"Samples");
    cfg.Seed=Number(m_Seed,"Seed");
    if (m_FollowActive && editor.m_SceneState==EditorLayer::SceneState::Play) {
        cfg.Camera=StillCamera::Capture(scene,cfg.Extent);
        if (auto* inspection=editor.m_RuntimeSession.GetInspectionCamera()) {
            cfg.Camera.View=inspection->GetViewMatrix();
            auto active=scene.GetActiveCameraEntity();
            const auto& optics=active.GetComponent<CameraComponent>().Camera.GetPhysicalCamera();
            if (!optics || !optics->LensProjection) {
                auto copy=*inspection;
                copy.SetViewportSize(float(cfg.Extent.x),float(cfg.Extent.y));
                cfg.Camera.Projection=copy.GetProjection();
            }
            cfg.Camera.Identity=0;
        }
    } else if (m_Camera) {
        auto choices=Cameras(scene);
        if (std::none_of(choices.begin(),choices.end(),[&](auto& c){return c.ID==m_Camera;}))
            throw std::invalid_argument("Camera unavailable. Select another view.");
        cfg.Camera=StillCamera::Capture(scene,cfg.Extent,m_Camera);
    } else {
        if (editor.m_PreviewID) {
            cfg.Camera=StillCamera::Capture(scene,cfg.Extent,editor.m_PreviewID);
            if (editor.m_BeforePilot) {
                cfg.Camera.View=editor.m_NavigationCamera.GetViewMatrix();
                cfg.Camera.Identity=0; // Transient pose, still using the preview camera's lens.
            }
            return cfg;
        }
        auto camera=editor.m_NavigationCamera;
        if (camera.Navigation()!=EditorNavigation::Orbit)
            throw std::invalid_argument("Use perspective navigation or choose a scene camera.");
        camera.SetViewportSize(float(cfg.Extent.x),float(cfg.Extent.y));
        cfg.Camera={camera.GetViewMatrix(),camera.GetProjection(),
                    scene.Presentation().Exposure.CompensationStops+camera.ExposurePreviewStops,0};
    }
    return cfg;
}

std::string RenderStudio::Image::Command() const {
    if (!Job || !ReplayHint.empty() || !Job->Settings().Camera.Identity) return {};
    const auto& settings=Job->Settings();
    // POSIX shell. Run beside the matching saved project with Nutella on PATH.
    std::string project="./";
    for (char ch:settings.Project.filename().generic_u8string()) {
        if (ch=='\'') project+="'\\''";
        else project+=ch;
    }
    return "Nutella --render-still --project '"+project+"' --camera "+std::to_string(settings.Camera.Identity)+
        " --size "+std::to_string(settings.Extent.x)+"x"+std::to_string(settings.Extent.y)+
        " --spp "+std::to_string(settings.Samples)+" --depth "+std::to_string(settings.Depth)+
        " --seed "+std::to_string(settings.Seed)+(settings.ThinLens ? " --lens thin" : "")+" --format both --output Still-replay";
}

void RenderStudio::Start(EditorLayer& editor) {
    if (Busy()) return;
    try {
        Image image;
        auto settings=Capture(editor);
        auto& api=RenderCommand::Backend();
        StillJob::Validate(api,settings);
        auto& scene=*editor.m_ActiveScene;
        for (auto& c:Cameras(scene)) if (c.ID==m_Camera) image.Camera=c.Name;
        if (!m_Camera && editor.m_PreviewID)
            image.Camera=editor.m_BeforePilot ? "Viewport · Pilot" : "Viewport · Camera preview";
        if (m_FollowActive && editor.m_SceneState==EditorLayer::SceneState::Play)
            image.Camera=editor.m_RuntimeSession.IsCameraInspectionEnabled() ? "Inspection" : "Active camera";
        const auto& camera=settings.Camera;
        if (editor.m_SceneState!=EditorLayer::SceneState::Edit)
            image.ReplayHint="Live pose. Save a static start scene and render it in Edit for CLI replay.";
        else if (scene.Presentation().Daylight.Linked &&
                 (scene.SolarTime()!=scene.Presentation().Daylight.Time || scene.DaylightHaze()!=scene.Presentation().Daylight.Haze))
            image.ReplayHint="Daylight preview. Apply the time, save the scene and render again for CLI replay.";
        else if (!m_Camera)
            image.ReplayHint="Save this view to a scene camera, save the start scene and render that camera for CLI replay.";
        else if (!Project::GetActive() || editor.m_EditorScenePath.empty() ||
                 editor.m_EditorScenePath!=Project::GetAssetFileSystemPath(Project::GetActive()->GetConfig().StartScene))
            image.ReplayHint="Set this scene as the saved start scene and render again for CLI replay.";
        else if (editor.m_Authoring->SceneHistory().Dirty(SceneSerializer(editor.m_EditorScene).CaptureAuthoredState()))
            image.ReplayHint="Unsaved scene. Save and render again for CLI replay.";
        if (camera.Identity) image.Camera+=" #"+std::to_string(camera.Identity);
        if (camera.LensID && camera.Identity!=camera.LensID)
            image.Camera+=" · lens #"+std::to_string(camera.LensID);
        image.DisplayedStops=image.Stops=camera.ExposureStops;
        std::string errors;
        auto root=scene.SealRenderScene(&errors);
        if (!errors.empty()) throw std::runtime_error(errors);
        image.Job=std::make_unique<StillJob>(api,std::move(root),std::move(settings),StillJob::Execution::Background);
        if (!image.Job->Status().Busy()) throw std::runtime_error(image.Job->Status().Error);
        m_AccelerationScene=image.Job->SceneIdentity();
        m_Render=std::move(image);
        m_Result.DropTextures();
        m_Error.clear();
        m_Message.clear();
        m_DisplayError.clear();
        Fit();
    } catch (const std::exception& ex) { m_Error=ex.what(); }
}

bool RenderStudio::Busy() const {
    return m_Render.Job || (m_Result.Job && m_Result.Job->Status().Busy());
}
void RenderStudio::Cancel() {
    if (!Busy()) return;
    m_Cancelling=true;
    (m_Render.Job ? m_Render : m_Result).Job->Cancel();
}
void RenderStudio::Close() {
    Visible=false;
    Cancel();
    m_Render.DropTextures();
    m_Result.DropTextures();
}
void RenderStudio::Tick(const Ref<Scene>& scene) {
    // StillJob captures the sealed render epoch. Replacing a document can
    // invalidate that epoch even when the authoring Scene object survives.
    // A submitted job pins its own readers until feedback. Drop the reusable
    // cache only on a scene transition and after the last transport poll.
    auto releasePrevious=[&] {
        if (m_AccelerationScene && (!scene || scene->RenderEpoch()!=m_AccelerationScene)) {
            RenderCommand::Backend().ReleaseAcceleration();
            m_AccelerationScene=0;
        }
    };
    if (!m_Render.Job) releasePrevious();
    if (!Busy()) return;
    auto& image=m_Render.Job ? m_Render : m_Result;
    auto& job=*image.Job;
    const auto& p=job.Status();
    job.Poll();
    // Any number of tiles may have completed since the last editor update.
    // Conversion stays visibility-limited in Viewer.
    while (m_Render.Job && job.Preview() && image.Regions.size()<p.Tiles) {
        glm::uvec2 origin,extent;
        job.CompletedTile(image.Regions.size(),origin,extent);
        image.Regions.push_back({origin,extent,{},{}});
    }
    if (p.Busy()) return;
    m_Cancelling=false;
    if (m_ViewPrevious) {
        m_ViewPrevious=false;
        m_DisplayError.clear();
        Fit();
    }
    if (p.Phase==StillPhase::Completed) {
        m_Result=std::move(m_Render);
        m_Inspect=true;
        m_UseView=false;
    } else if (p.Phase==StillPhase::Published) {
        m_Message="Exported  ·  "+m_Destination.filename().generic_u8string();
    } else {
        const std::string action=m_Render.Job ? "Render" : "Export";
        if (p.Phase==StillPhase::Cancelled) m_Message=action+" cancelled";
        else m_Error=action+" failed. "+p.Error+
            (m_Render.Job ? " Check the shot and retry." : " Choose a new writable folder and retry.");
        if (m_Render.Job) { Fit(); m_DisplayError.clear(); }
    }
    m_Render={};
    releasePrevious();
}

void RenderStudio::Export() {
    if (Busy() || !m_Result.Job) return;
    m_Error.clear();
    m_Message.clear();
    try {
        const auto folder=fs::u8path(m_Folder),name=fs::u8path(m_Name);
        if (folder.empty() || !fs::is_directory(folder))
            throw std::invalid_argument("Choose an existing output folder.");
        if (name.empty() || name!=name.filename() || name=="." || name=="..")
            throw std::invalid_argument("Give the new folder a name without slashes.");
        const auto destination=folder/name;
        if (fs::exists(fs::symlink_status(destination)))
            throw std::invalid_argument("That name is taken. Choose a new folder name.");
        const auto format=m_Format==0 ? StillFormat::PNG : m_Format==1 ? StillFormat::PFM : StillFormat::Both;
        m_Destination=destination;
        m_Result.Job->Export(destination,format,m_UseView && format!=StillFormat::PFM ?
                             std::optional<float>(m_Result.Stops) : std::nullopt);
        if (!Busy()) m_Error=m_Result.Job->Status().Error;
    } catch (const std::exception& ex) { m_Error=ex.what(); }
}

namespace {
constexpr size_t MaxPresets=64;
void CheckPresetName(const std::string& name) {
    if (name.empty() || name.size()>64 || name.front()==' ' || name.back()==' ' ||
        name.find("##")!=std::string::npos ||
        std::any_of(name.begin(),name.end(),[](unsigned char c){return c<32 || c==127;}))
        throw std::invalid_argument("Choose a short name without outer spaces, control characters or ##.");
}
}

void RenderStudio::Preset::Validate() const {
    if (!Width || !Height || uint64_t(Width)*Height>UINT32_MAX ||
        !Samples || Samples>(1u<<24) || Depth>16)
        throw std::invalid_argument("Check the resolution, sample count and depth.");
}

void RenderStudio::LoadPresets(const fs::path& file) {
    m_Preset.clear();
    m_PresetBytes.clear();
    m_Presets.clear();
    m_PresetFile.clear();
    m_PresetError.clear();
    try {
        if (fs::exists(file)) {
            if (!fs::is_regular_file(fs::symlink_status(file)) || fs::file_size(file)>65536)
                throw std::runtime_error("Invalid preset file.");
            auto bytes=FileDocument::Read(file);
            const auto documents=YAML::LoadAll(bytes);
            if (documents.size()!=1) throw std::runtime_error("Expected one preset document.");
            const auto& root=documents.front();
            DocumentSchema::Structure(root);
            DocumentSchema::Keys(root,{"Version","Presets"},"Render presets");
            const auto entries=root["Presets"];
            if (root["Version"].as<int>()!=1 || !entries.IsSequence() || entries.size()>MaxPresets)
                throw std::runtime_error("Unsupported render presets.");
            std::map<std::string,Preset> parsed;
            for (const auto& item:entries) {
                DocumentSchema::Keys(item,{"Name","Width","Height","Samples","Depth","Seed"},"Render preset");
                if (!item["Name"].IsScalar()) throw std::runtime_error("Missing preset name.");
                const auto name=item["Name"].as<std::string>();
                CheckPresetName(name);
                auto read=[&](const char* field){ return Number(item[field].as<std::string>(),field); };
                Preset p{read("Width"),read("Height"),read("Samples"),read("Depth"),read("Seed")};
                p.Validate();
                if (!parsed.emplace(name,p).second) throw std::runtime_error("Duplicate preset name.");
            }
            m_Presets=std::move(parsed);
            m_PresetBytes=std::move(bytes);
        }
        m_PresetFile=file;
    } catch (const std::exception& ex) {
        m_PresetError="Check studio-presets.yaml, then reload. "+std::string(ex.what());
    }
}

void RenderStudio::EditPreset(PresetEdit action) {
    if (m_PresetFile.empty()) throw std::runtime_error("Reload presets first.");
    auto next=m_Presets;
    const auto& name=action==PresetEdit::Save ? m_NewPreset : m_Preset;
    CheckPresetName(name);
    if (action==PresetEdit::Save) {
        if (next.count(name)) throw std::invalid_argument("Name taken. Choose another or update the selected preset.");
        if (next.size()>=MaxPresets) throw std::invalid_argument("Delete a preset to make room.");
    } else if (!next.count(name)) throw std::invalid_argument("Select a saved preset first.");
    if (action==PresetEdit::Delete) next.erase(name);
    else {
        Preset p{Number(m_Width,"Width"),Number(m_Height,"Height"),Number(m_Samples,"Samples"),
                 m_Draft.Depth,Number(m_Seed,"Seed")};
        p.Validate();
        next[name]=p;
    }
    YAML::Node document;
    document["Version"]=1;
    YAML::Node entries(YAML::NodeType::Sequence);
    for (const auto& [label,p]:next) {
        YAML::Node item;
        item["Name"]=label;
        item["Width"]=p.Width;
        item["Height"]=p.Height;
        item["Samples"]=p.Samples;
        item["Depth"]=p.Depth;
        item["Seed"]=p.Seed;
        entries.push_back(item);
    }
    document["Presets"]=entries;
    YAML::Emitter encoded;
    encoded << document;
    if (!encoded.good()) throw std::runtime_error(encoded.GetLastError());
    std::string bytes=encoded.c_str();
    FileDocument::Admit(bytes.size(), 65536);
    fs::create_directories(m_PresetFile.parent_path());
    auto lease=FileLease::Try(m_PresetFile.parent_path()/"studio-presets.lock");
    if (!lease) throw std::runtime_error("Another editor is saving presets. Retry shortly.");
    if (m_PresetBytes.empty())
        FileSystem::WriteFileAtomically(m_PresetFile,[&](auto& out){out<<bytes;},WriteMode::CreateNew);
    else {
        FileDocument saved;
        if (!fs::is_regular_file(fs::symlink_status(m_PresetFile)))
            throw std::runtime_error("Missing or changed preset file. Reload first.");
        saved.Open(m_PresetFile);
        if (saved.Original()!=m_PresetBytes) throw std::runtime_error("Presets changed elsewhere. Reload first.");
        saved.Save(bytes);
    }
    m_PresetBytes=std::move(bytes);
    m_Presets=std::move(next);
    if (action==PresetEdit::Delete) m_Preset.clear();
    else if (action==PresetEdit::Save) m_Preset=m_NewPreset;
}

void RenderStudio::ApplyPreset(const std::string& name) {
    const auto& p=m_Presets.at(name);
    m_Width=std::to_string(p.Width);
    m_Height=std::to_string(p.Height);
    m_Samples=std::to_string(p.Samples);
    m_Seed=std::to_string(p.Seed);
    m_Draft.Depth=p.Depth;
    // Index after the fixed options is Custom in both menus.
    m_Resolution=int(std::find(std::begin(Sizes),std::end(Sizes),glm::uvec2(p.Width,p.Height))-Sizes);
    m_Quality=int(std::find(std::begin(Samples),std::end(Samples),p.Samples)-Samples);
    m_Preset=name;
}

void RenderStudio::Presets() {
    using namespace ImGui;
    auto reload=[&]{ LoadPresets(Resources::Get().UserData/"studio-presets.yaml"); };
    if (m_PresetFile.empty() && m_PresetError.empty()) reload();
    if (m_PresetFile.empty()) {
        PropertyUI::Validation(m_PresetError.c_str());
        if (Button("Reload presets")) reload();
        return;
    }
    Label("Render preset");
    auto title=m_Preset.empty() ? std::string("Manual") : m_Preset;
    if (!m_Preset.empty()) {
        const auto& p=m_Presets.at(m_Preset);
        if (m_Width!=std::to_string(p.Width) || m_Height!=std::to_string(p.Height) ||
            m_Samples!=std::to_string(p.Samples) || m_Seed!=std::to_string(p.Seed) || m_Draft.Depth!=p.Depth)
            title="* "+title;
    }
    SetNextItemWidth(-CalcTextSize("Save...").x-GetStyle().FramePadding.x*2-GetStyle().ItemSpacing.x);
    BeginDisabled(m_Presets.empty());
    if (BeginCombo("##preset",title.c_str())) {
        for (const auto& entry:m_Presets)
            if (Selectable(entry.first.c_str(),m_Preset==entry.first)) ApplyPreset(entry.first);
        EndCombo();
    }
    EndDisabled();
    PropertyUI::Help("Apply resolution, samples, depth and seed. * means edited.");
    SameLine();
    if (Button("Save...")) {
        m_NewPreset.clear();
        m_PresetError.clear();
        m_ConfirmDelete=false;
        OpenPopup("Render presets");
    }
    if (BeginPopup("Render presets")) {
        auto edit=[&](PresetEdit action) {
            try { EditPreset(action); CloseCurrentPopup(); }
            catch (const std::exception& ex) { m_PresetError=ex.what(); }
        };
        TextDisabled("Resolution, samples, depth and seed");
        SetNextItemWidth(-1);
        InputTextWithHint("##new-preset","New preset name",&m_NewPreset);
        if (Button("Save new")) edit(PresetEdit::Save);
        SameLine();
        if (Button("Reload")) { reload(); CloseCurrentPopup(); }
        if (!m_Preset.empty()) {
            Separator();
            TextUnformatted(m_Preset.c_str());
            if (Button("Update")) edit(PresetEdit::Update);
            SameLine();
            if (Button(m_ConfirmDelete ? "Confirm delete" : "Delete...")) {
                if (m_ConfirmDelete) edit(PresetEdit::Delete);
                else m_ConfirmDelete=true;
            }
        }
        PropertyUI::Validation(m_PresetError.c_str());
        EndPopup();
    }
}

void RenderStudio::Setup(EditorLayer& editor) {
    auto scene=editor.m_ActiveScene;
    if (!scene) { m_Issue="Open a scene first."; return; }
    if (m_Scene!=scene->GetIdentity()) {
        m_Scene=scene->GetIdentity();
        m_Camera=0;
        m_FollowActive=editor.m_SceneState==EditorLayer::SceneState::Play;
        if (m_FollowActive)
            if (auto camera=scene->GetActiveCameraEntity()) m_Camera=camera.GetUUID();
    }
    auto choices=Cameras(*scene);
    if (editor.m_SceneState==EditorLayer::SceneState::Play) choices.front().Name="Editor camera";
    const char* selected="Missing camera";
    for (auto& c:choices) if (c.ID==m_Camera) selected=c.Name.c_str();
    const char* live=editor.m_RuntimeSession.IsCameraInspectionEnabled() ? "Live inspection" : "Active camera";
    if (m_FollowActive) selected=live;
    Label("Camera");
    if (ImGui::BeginCombo("##camera",selected)) {
        if (editor.m_SceneState==EditorLayer::SceneState::Play && ImGui::Selectable(live,m_FollowActive))
            m_FollowActive=true;
        for (auto& c:choices) {
            ImGui::PushID(int(&c-choices.data()));
            if (ImGui::Selectable(c.Name.c_str(),!m_FollowActive && c.ID==m_Camera)) {
                m_FollowActive=false;
                m_Camera=c.ID;
            }
            if (c.ID && ImGui::IsItemHovered()) ImGui::SetTooltip("Entity %llu",(unsigned long long)c.ID);
            if (!m_FollowActive && c.ID==m_Camera) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    Label("Still lens");
    int mode=m_Draft.ThinLens ? 1 : 0;
    if (ImGui::Combo("##still-lens",&mode,"Pinhole\0Thin lens\0")) m_Draft.ThinLens=mode==1;
    PropertyUI::Help("Thin lens samples a circular pupil. Set Frame using lens and manual focus on the camera. Quality presets leave this choice alone.");
    m_Issue.clear();
    try {
        auto cfg=Capture(editor);
        StillJob::Validate(RenderCommand::Backend(),cfg);
        ImGui::TextDisabled("%.3f:1   ·   %+.2f EV",double(cfg.Extent.x)/cfg.Extent.y,cfg.Camera.ExposureStops);
        PropertyUI::Help("Full output aspect. Raster lens effects and motion blur are omitted.");
        if (cfg.ThinLens) {
            ImGui::TextDisabled("Linked camera");
            LensSummary(cfg);
        }
        if (cfg.Camera.Identity && cfg.Camera.LensID!=cfg.Camera.Identity)
            ImGui::TextWrapped("Pose #%llu uses lens #%llu",(unsigned long long)cfg.Camera.Identity,
                               (unsigned long long)cfg.Camera.LensID);
    } catch (const std::exception& ex) { m_Issue=ex.what(); }
    PropertyUI::Validation(m_Issue.c_str());
    Presets();
    Label("Resolution");
    if (ImGui::Combo("##size",&m_Resolution,"1080p    1920 × 1080\0" "1440p    2560 × 1440\0" "4K          3840 × 2160\0" "8K          7680 × 4320\0Custom\0") && m_Resolution<4) {
        m_Width=std::to_string(Sizes[m_Resolution].x);
        m_Height=std::to_string(Sizes[m_Resolution].y);
    }
    if (m_Resolution==4) {
        Field("##width",m_Width,(ImGui::GetContentRegionAvail().x-ImGui::CalcTextSize("×").x)*.5f-ImGui::GetStyle().ItemSpacing.x);
        ImGui::SameLine();
        ImGui::TextDisabled("×");
        ImGui::SameLine();
        Field("##height",m_Height);
    }
    Label("Quality");
    if (ImGui::Combo("##quality",&m_Quality,"Draft       16 spp\0Preview   64 spp\0High        256 spp\0Ultra       1,024 spp\0Custom\0") && m_Quality<4)
        m_Samples=std::to_string(Samples[m_Quality]);
    PropertyUI::Help("More samples per pixel reduce noise and take longer.");
    if (m_Quality==4) {
        Label("Samples per pixel");
        Field("##samples",m_Samples);
    }
    ImGui::Spacing();
    if (ImGui::TreeNodeEx("Advanced",ImGuiTreeNodeFlags_SpanAvailWidth)) {
        Label("Scattering depth");
        int depth=int(m_Draft.Depth);
        if (ImGui::SliderInt("##depth",&depth,0,16,"%d",ImGuiSliderFlags_AlwaysClamp)) m_Draft.Depth=unsigned(depth);
        Label("Seed");
        Field("##seed",m_Seed);
        ImGui::TreePop();
    }
}

void RenderStudio::Inspect() {
    auto& image=m_Result;
    const float captured=image.Job->Settings().Camera.ExposureStops;
    ImGui::TextDisabled("Captured  %+.2f EV",captured);
    Label("Display exposure");
    ImGui::SetNextItemWidth(-Icons::ButtonSize()-ImGui::GetStyle().ItemSpacing.x);
    ImGui::DragFloat("##exposure",&image.Stops,.04f,-16,16,"%+.2f EV",ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    if (Icons::Button("##reset",Icons::Reset,"Reset to captured exposure")) image.Stops=captured;
    ImGui::Spacing();
    ImGui::SeparatorText("Export");
    ImGui::SetNextItemWidth(-1);
    ImGui::Combo("##format",&m_Format,"PNG · Display\0PFM · Linear float\0PNG + PFM\0");
    if (m_Format!=1) {
        Label("PNG exposure");
        if (ImGui::RadioButton("Captured",!m_UseView)) m_UseView=false;
        ImGui::SameLine();
        ImGui::Text("%+.2f EV",captured);
        if (ImGui::RadioButton("Display",m_UseView)) m_UseView=true;
        ImGui::SameLine();
        ImGui::Text("%+.2f EV",image.Stops);
    }
    Label("Location");
    if (ImGui::Button(m_Folder.empty() ? "Choose folder..." : "Change folder...",{-1,0})) {
        auto folder=FileDialogs::SelectFolder();
        if (!folder.empty()) m_Folder=folder;
    }
    if (!m_Folder.empty()) {
        ImGui::TextDisabled("%s",fs::u8path(m_Folder).filename().generic_u8string().c_str());
        PropertyUI::Help(m_Folder.c_str());
        Label("New folder name");
        ImGui::InputText("##name",&m_Name);
    }
    if (m_Format!=0) ImGui::TextDisabled("PFM stays scene-linear.");
    ImGui::SeparatorText("Captured shot");
    const auto& cfg=image.Job->Settings();
    if (cfg.ThinLens) ImGui::TextDisabled("Thin lens");
    LensSummary(cfg);
    ImGui::TextWrapped("%s · %u × %u · %u spp",image.Camera.c_str(),cfg.Extent.x,cfg.Extent.y,cfg.Samples);
    ImGui::TextWrapped("Depth %u   ·   Seed %u",cfg.Depth,cfg.Seed);
    if (!image.ReplayHint.empty()) ImGui::TextWrapped("%s",image.ReplayHint.c_str());
    else {
        if (ImGui::Button("Copy CLI command")) {
            ImGui::SetClipboardText(image.Command().c_str());
            m_Message="Copied command for captured EV";
        }
        ImGui::TextWrapped("Linear PFM and PNG at captured EV. Run beside the same saved project with unchanged assets and Nutella on PATH.");
    }
}

// Each completed rectangle has at most one visible display version. Offscreen
// versions are discarded. ImGuiLayer pins drawn versions through GPU feedback.
void RenderStudio::Image::DropTextures() {
    for (auto& r:Regions) { r.Texture.reset(); r.Previous.reset(); }
}
void RenderStudio::Image::Upload(Region& r,unsigned reduction) {
    TextureSpecification spec;
    spec.Width=(r.Size.x+reduction-1)/reduction;
    spec.Height=(r.Size.y+reduction-1)/reduction;
    spec.MinFilter=TextureFilter::Linear;
    spec.MagFilter=TextureFilter::Nearest;
    spec.WrapS=spec.WrapT=TextureWrap::ClampToEdge;
    spec.GenerateMips=false;
    const auto& settings=Job->Settings();
    const auto* raw=Job->Preview()+size_t(r.Origin.y)*settings.Extent.x+r.Origin.x;
    std::vector<glm::u8vec4> data(size_t(spec.Width)*spec.Height);
    const float gain=std::exp2(Stops);
    for (unsigned y=0;y<spec.Height;++y) for (unsigned x=0;x<spec.Width;++x) {
        glm::vec3 rgb{};
        unsigned count=0;
        for (unsigned v=y*reduction;v<std::min((y+1)*reduction,r.Size.y);++v)
            for (unsigned u=x*reduction;u<std::min((x+1)*reduction,r.Size.x);++u) {
                rgb+=raw[size_t(v)*settings.Extent.x+u];
                ++count;
            }
        data[y*spec.Width+x]={StillOutput::Display(rgb/float(count),gain),255};
    }
    auto texture=Texture2D::Create(spec);
    texture->SetData(data.data(),uint32_t(data.size()*sizeof(data[0])));
    // Keep the visible exposure coherent while the next one is being converted.
    if (r.Texture && r.Stops==DisplayedStops && Stops!=DisplayedStops)
        r.Previous=std::move(r.Texture);
    r.Texture=std::move(texture);
    r.Reduction=reduction;
    r.Stops=Stops;
}
void RenderStudio::Zoom(float scale,glm::vec2 offset) {
    m_Zoom=scale;
    m_Pan=offset+(m_Pan-offset)*(scale/m_Scale);
}
void RenderStudio::Fit() { m_Zoom=0; m_Pan={}; }

void RenderStudio::Viewer(Image& image,glm::vec2 area) {
    using namespace ImGui;
    const auto pos=GetCursorScreenPos();
    const glm::vec2 at{pos.x,pos.y},center=at+area*.5f;
    const auto unit=GetFontSize();
    auto* draw=GetWindowDrawList();
    InvisibleButton("##canvas",Point(area));
    if (image.Job && IsItemHovered()) {
        SetMouseCursor(IsMouseDragging(0) ? ImGuiMouseCursor_ResizeAll : ImGuiMouseCursor_Hand);
        if (!image.Job->HasImage() || m_Scale<1)
            PropertyUI::Help("Scroll to zoom around the pointer. Drag to pan.");
    }
    draw->AddRectFilled(pos,Point(at+area),IM_COL32(14,17,19,255),6);
    PushClipRect(pos,Point(at+area),true);
    auto centered=[&](const char* label,float dy,ImU32 color) {
        auto size=CalcTextSize(label);
        draw->AddText({center.x-size.x*.5f,center.y+unit*dy},color,label);
    };
    if (!image.Job) {
        Icons::Draw(Icons::Image,Point(center-glm::vec2(0,unit*1.4f)),unit*2.3f,GetColorU32(PropertyUI::Emerald));
        centered("Ready to render",.45f,GetColorU32(ImGuiCol_Text));
        centered("Choose a view and image quality",2,GetColorU32(ImGuiCol_TextDisabled));
        PopClipRect();
        return;
    }
    const auto dpi=Application::Get().GetImGuiLayer()->CurrentWindowFramebufferScale().first;
    const auto size=glm::vec2(image.Job->Settings().Extent);
    const float fit=std::min(area.x/size.x,area.y/size.y)*dpi;
    const auto& io=GetIO();
    m_Scale=m_Zoom ? m_Zoom : fit;
    if (IsItemHovered() && io.MouseWheel!=0) {
        const float scale=std::clamp(m_Scale*std::pow(1.2f,io.MouseWheel),std::min(fit,1.f)*.5f,std::max(fit,32.f));
        Zoom(scale,glm::vec2(io.MousePos.x,io.MousePos.y)-center);
        m_Scale=scale;
    }
    if (IsItemActive() && IsMouseDragging(0)) m_Pan+=glm::vec2(io.MouseDelta.x,io.MouseDelta.y);
    const float scale=m_Scale/dpi;
    const auto limit=glm::max((size*scale-area)*.5f,glm::vec2(0));
    m_Pan=glm::clamp(m_Pan,-limit,limit);
    const auto origin=glm::round((center+m_Pan-size*(scale*.5f))*dpi)/dpi;
    const auto bottom=origin+size*scale;
    const auto lo=glm::max(at,origin),hi=glm::min(at+area,bottom);
    draw->AddRectFilled(Point(lo),Point(hi),IM_COL32(44,53,57,255));
    PushClipRect(Point(lo),Point(hi),true);
    // Slate hatching is never radiance, even for a completely black still.
    for (float x=lo.x-area.y;x<hi.x;x+=12)
        draw->AddLine({x,lo.y},{x+area.y,lo.y+area.y},IM_COL32(56,67,70,255));
    unsigned reduction=1;
    while (reduction<256 && float(reduction*2)*m_Scale<=1) reduction*=2;
    const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(4);
    bool updating=false;
    for (auto& r:image.Regions) {
        const auto a=origin+glm::vec2(r.Origin)*scale,b=origin+glm::vec2(r.Origin+r.Size)*scale;
        if (a.x>=hi.x || a.y>=hi.y || b.x<=lo.x || b.y<=lo.y) {
            r.Texture.reset();
            r.Previous.reset();
            continue;
        }
        if (!r.Texture || r.Stops!=image.Stops || r.Reduction!=reduction) {
            if (m_DisplayError.empty() && std::chrono::steady_clock::now()<until) {
                try { image.Upload(r,reduction); }
                catch (const std::exception& ex) { m_DisplayError=ex.what(); }
            } else updating=true;
        }
    }
    if (!updating && m_DisplayError.empty()) image.DisplayedStops=image.Stops;
    for (auto& r:image.Regions) {
        // A reset can return to the displayed exposure mid-conversion. Keep
        // that tile until its replacement actually has the displayed gain.
        if (r.Stops==image.DisplayedStops) r.Previous.reset();
        const auto& texture=r.Stops==image.DisplayedStops ? r.Texture : r.Previous;
        if (!texture) continue;
        const auto a=origin+glm::vec2(r.Origin)*scale,b=origin+glm::vec2(r.Origin+r.Size)*scale;
        draw->AddImage(ImGuiLayer::Texture(texture->GetEditorTexture()),Point(a),Point(b));
    }
    PopClipRect();
    if (image.Job->HasImage() && m_Scale>=1 && IsItemHovered() && io.KeyAlt) {
        auto pixel=(glm::vec2(io.MousePos.x,io.MousePos.y)-origin)/scale;
        if (pixel.x>=0 && pixel.y>=0 && pixel.x<size.x && pixel.y<size.y) {
            const auto x=uint32_t(pixel.x),y=uint32_t(pixel.y);
            // Releasing Option after inspection must not hand the canvas to menu navigation.
            SetItemKeyOwner(ImGuiMod_Alt);
            const auto rgb=image.Job->Preview()[size_t(y)*image.Job->Settings().Extent.x+x];
            SetTooltip("%u, %u   ·   Linear RGB\n%.5g   %.5g   %.5g",x,y,rgb.r,rgb.g,rgb.b);
        }
    }
    if (image.Regions.empty()) centered(m_Cancelling ? "Cancelling..." : "Waiting for first pixels",-.5f,GetColorU32(ImGuiCol_Text));
    else if (updating) draw->AddText({pos.x+8,pos.y+8},GetColorU32(PropertyUI::Emerald),"Updating preview");
    PopClipRect();
}

void RenderStudio::Status() {
    using namespace ImGui;
    auto& image=m_Render.Job ? m_Render : m_Result;
    if (!image.Job) {
        TextDisabled("Scene-linear RGB");
        return;
    }
    const auto& p=image.Job->Status();
    const bool exporting=p.Phase==StillPhase::Exporting;
    if (Busy()) {
        if (!m_Cancelling) {
            if (Button(exporting ? "Cancel export" : "Cancel render")) Cancel();
            SameLine();
        }
    }
    const char* phase=m_Cancelling ? "Cancelling..." : exporting ? "Saving" : p.Phase==StillPhase::Preparing ? "Preparing" :
                      p.Phase==StillPhase::Rendering ? "Rendering" : "Complete";
    TextColored(PropertyUI::Emerald,"%s",phase);
    SameLine();
    TextUnformatted(Duration(exporting ? p.Export : p.Preparation+p.Rendering).c_str());
    if (p.Phase==StillPhase::Rendering) {
        const double fraction=double(p.PixelSamples)/double(p.TotalSamples);
        SameLine();
        ImGui::Text("%.1f%%",std::min(99.9,fraction*100));
        if (IsItemHovered()) SetTooltip("%llu of %llu pixel samples completed",
            (unsigned long long)p.PixelSamples,(unsigned long long)p.TotalSamples);
        if (!m_Cancelling && p.TotalTiles>2 && GetContentRegionAvail().x>GetFontSize()*9) {
            SameLine();
            if (p.Remaining<0) TextDisabled("Estimating...");
            else TextDisabled("~%s left",Duration(std::ceil(p.Remaining)).c_str());
        }
        auto pos=GetCursorScreenPos();
        GetWindowDrawList()->AddRectFilled(pos,{pos.x+GetContentRegionAvail().x*float(fraction),pos.y+3},GetColorU32(PropertyUI::Emerald),2);
    }
}

void RenderStudio::Footer(EditorLayer& editor,float actionWidth) {
    using namespace ImGui;
    if (Busy()) {
        if (IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !GetIO().WantTextInput &&
            !IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId) && IsKeyPressed(ImGuiKey_Escape,false)) Cancel();
        Status();
        return;
    }
    const auto& issue=!m_Error.empty() ? m_Error : m_Issue;
    const float room=GetContentRegionAvail().x-actionWidth-GetStyle().ItemSpacing.x;
    if (room>GetFontSize()*6) {
        BeginChild("Feedback",{room,GetFrameHeight()+2},false,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        AlignTextToFramePadding();
        if (!issue.empty()) {
            TextColored({1,.64f,.36f,1},"%s",issue.c_str());
            if (IsItemHovered()) SetTooltip("%s",issue.c_str());
        } else if (!m_Message.empty()) {
            if (m_Result.Job && m_Result.Job->Status().Phase==StillPhase::Published) {
                if (Button("Show in Finder")) FileDialogs::RevealFile(m_Destination.generic_u8string());
                SameLine();
            }
            TextColored(PropertyUI::Emerald,"%s",m_Message.c_str());
        } else Status();
        EndChild();
        SameLine();
    }
    if (!actionWidth) return;
    bool inspect=m_Result.Job && m_Inspect;
    BeginDisabled(inspect ? m_Folder.empty() || m_Name.empty() : !m_Issue.empty());
    char exportLabel[80]="Export PFM###export";
    if (inspect && m_Format!=1) {
        const float stops=m_UseView ? m_Result.Stops : m_Result.Job->Settings().Camera.ExposureStops;
        std::snprintf(exportLabel,sizeof(exportLabel),"Export %s  %+.2f EV###export",m_Format==0 ? "PNG" : "Both",stops);
    }
    if (EditorBrand::Action(inspect ? exportLabel : "Render still",{-1,GetFrameHeight()+2})) {
        if (inspect) Export();
        else if (editor.m_ActiveScene && SceneHierarchyPanel::PrimaryIDs(*editor.m_ActiveScene).size() > 1)
            OpenPopup("Capture camera");
        else Start(editor);
    }
    EndDisabled();
    if (BeginPopup("Capture camera")) {
        TextWrapped("Multiple primary cameras. Play may use a different shot. Your chosen view will be used.");
        if (Button("Render chosen view")) {
            CloseCurrentPopup();
            Start(editor);
        }
        EndPopup();
    }
    if (inspect) PropertyUI::Help("Creates a new folder with the image and render.txt. Existing files are preserved.");
}

void RenderStudio::Draw(EditorLayer& editor) {
    using namespace ImGui;
    if (!Visible) return;
    if (auto* view=FindWindowByName("Viewport");view && view->DockId)
        SetNextWindowDockID(view->DockId,ImGuiCond_FirstUseEver);
    if (m_Focus) { SetNextWindowFocus(); m_Focus=false; }
    SetNextWindowSize({940,590},ImGuiCond_FirstUseEver);
    if (Begin("Render Studio",&Visible,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse)) {
        const auto avail=GetContentRegionAvail();
        if (m_Render.Job && m_Result.Job) {
            if (Checkbox("Last result",&m_ViewPrevious)) {
                // Keep only the visible image's texture cache. The CPU result
                // and its captured settings survive until successful replacement.
                (m_ViewPrevious ? m_Render : m_Result).DropTextures();
                m_DisplayError.clear();
                Fit();
            }
            PropertyUI::Help("Inspect the last completed still while the new shot renders. Export after stopping the render.");
            SameLine();
        }
        auto& image=m_Render.Job && !m_ViewPrevious ? m_Render : m_Result;
        const float unit=GetFontSize();
        const float gap=GetStyle().ItemSpacing.x;
        const bool narrow=avail.x<unit*32;
        if (!image.Job) m_Controls=true;
        if (!Busy() && image.Job) {
            if (Icons::Button("##controls",Icons::Settings,"Show or hide settings",m_Controls)) m_Controls=!m_Controls;
            SameLine();
        }
        if (image.Job) {
            if (Button("Fit")) Fit();
            SameLine();
            if (Button("1:1")) Zoom(1);
            PropertyUI::Help("Actual pixels. Hold Option over the image to inspect linear RGB.");
            if (avail.x>unit*16) { SameLine(); TextDisabled("%.0f%%",m_Scale*100); }
            if (avail.x>unit*30) {
                SameLine(0,unit);
                const auto& cfg=image.Job->Settings();
                ImGui::Text("%u × %u   ·   %u spp",cfg.Extent.x,cfg.Extent.y,cfg.Samples);
                SameLine(0,unit);
                const bool previous=!editor.m_ActiveScene || editor.m_ActiveScene->RenderEpoch()!=image.Job->SceneIdentity();
                TextDisabled("%s%s",previous ? "Previous scene  ·  " : "",image.Camera.c_str());
                if (IsItemHovered()) SetTooltip("%s\n%s   ·   %+.2f EV   ·   Depth %u   ·   Seed %u",
                    cfg.Project.filename().generic_u8string().c_str(),image.Camera.c_str(),image.Stops,cfg.Depth,cfg.Seed);
            }
        } else {
            auto p=GetCursorScreenPos();
            Icons::Draw(Icons::Camera,{p.x+unit*.6f,p.y+GetFrameHeight()*.5f},unit,GetColorU32(PropertyUI::Emerald));
            Dummy({unit*1.2f,GetFrameHeight()});
            SameLine();
            AlignTextToFramePadding();
            TextUnformatted("Still image");
        }
        const bool panel=m_Controls && !Busy();
        const float footer=GetFrameHeightWithSpacing()+GetStyle().ItemSpacing.y+6;
        const float height=std::max(1.f,GetContentRegionAvail().y-footer);
        const float rail=std::min(unit*14,avail.x*.39f);
        if (!panel || !narrow) Viewer(image,{std::max(1.f,avail.x-(panel ? rail+gap : 0)),height});
        m_Issue.clear();
        if (panel) {
            if (!narrow) SameLine();
            BeginChild("Controls",{0,height});
            if (m_Result.Job) {
                const float left=(GetContentRegionAvail().x-gap)*.39f;
                auto tab=[&](const char* label,bool inspect,float width) {
                    const bool selected=m_Inspect==inspect;
                    if (selected) PushStyleColor(ImGuiCol_Button,PropertyUI::Selected);
                    if (Button(label,{width,0})) {
                        m_Inspect=inspect;
                        m_Message.clear();
                        m_Error.clear();
                    }
                    if (selected) PopStyleColor();
                };
                tab("Render",false,left);
                SameLine();
                tab("Inspect & export",true,-1);
                Spacing();
            }
            if (m_Inspect && m_Result.Job) Inspect();
            else Setup(editor);
            PropertyUI::Validation(m_Error.c_str());
            if (!m_DisplayError.empty()) {
                PropertyUI::Validation(m_DisplayError.c_str());
                if (Button("Retry preview")) m_DisplayError.clear();
            }
            EndChild();
        }
        Footer(editor,panel ? rail : 0);
    }
    End();
    if (!Visible) Close();
}
}
