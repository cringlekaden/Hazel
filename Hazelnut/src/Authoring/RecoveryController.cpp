#include "Hazel/Core/FileDocument.h"
#include "AuthoringPanel.h"
#include "EditorLayer.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Utils/PlatformUtils.h"
#include "UI/PropertyUI.h"
#include <imgui.h>
#include <algorithm>

namespace Hazel
{
namespace
{
uint64_t TargetVersion(const Scene& scene, const DocumentProblem& problem)
{
    if (problem.Property=="Mesh asset")
        return scene.GetAuthoringComponentVersion(problem.Entity,typeid(MeshRendererComponent));
    if (problem.Property=="Script class" || problem.Property.rfind("Script field ",0)==0)
        return scene.GetAuthoringComponentVersion(problem.Entity,typeid(ScriptComponent));
    if (problem.Property=="Sprite source")
        return scene.GetAuthoringComponentVersion(problem.Entity,typeid(SpriteRendererComponent));
    return 0;
}
std::string SectionFor(const DocumentProblem& problem)
{
    if (problem.Property=="Mesh asset") return "Mesh Renderer";
    if (problem.Property=="Script class" || problem.Property.rfind("Script field ",0)==0) return "Script";
    if (problem.Property=="Sprite source") return "Sprite Renderer";
    return {};
}
std::string Diagnostic(const std::filesystem::path& path, const DocumentLoadReport& report, size_t limit=SIZE_MAX)
{
    std::string text=path.generic_u8string()+"\n"+report.Error;
    for (const auto& problem:report.Problems) {
        if (text.size()>limit) break;
        text+="\n"+problem.Property+" ("+std::to_string(problem.Entity)+"): "+problem.Message;
        if (!problem.Path.empty()) text+="\n"+problem.Path.generic_u8string();
    }
    if (text.size()>limit) {
        while (limit && (static_cast<unsigned char>(text[limit])&0xc0)==0x80) --limit;
        text.resize(limit);
        text+="\n… Earlier report truncated";
    }
    return text;
}
}
void AuthoringPanel::ReportOpen(const std::filesystem::path& path,const DocumentLoadReport& report)
{
    const auto& scene=m_Editor.m_EditorScene;
    OpenRecord record;
    record.Operation=++m_OpenSequence;
    record.Project=m_ProjectGeneration;
    record.Scene=scene ? scene->GetIdentity() : 0;
    record.Path=m_Editor.m_OpenPath;
    record.IsProject=m_Editor.m_OpenIsProject;
    record.Report=report;
    if (m_OpenHistory.size()==8) m_OpenHistory.pop_front();
    m_OpenHistory.push_back(Diagnostic(record.Path,report,64*1024));
    if (report.State==DocumentLoadState::Rejected || report.State==DocumentLoadState::NeedsDecision) {
        m_RejectedOpen=std::move(record);
        return; // ActionFailed records rejection. Keep the admitted document's separate findings.
    }
    record.Targets.reserve(report.Problems.size());
    for (const auto& problem:report.Problems) {
        OpenRecord::Target target;
        if (problem.Entity && scene && scene->IsEntityValid(problem.Entity)) {
            target.Lifetime=scene->GetAuthoringLifetime(problem.Entity);
            target.Component=TargetVersion(*scene,problem);
        }
        record.Targets.push_back(target);
    }
    m_AdmittedOpen=std::move(record);
    m_RejectedOpen={};
    Notify("Opened "+path.generic_u8string()+
           (report.Problems.empty()?"":" with editable problems; authored references retained"));
    if(report.Migration)Notify("Known legacy/default encoding loaded in memory. Save explicitly to write the supported format; the original will be preserved first.",spdlog::level::warn);
    for(const auto& problem:report.Problems)
        Notify(problem.Property+": "+problem.Message,spdlog::level::warn);
}
const AuthoringPanel::OpenRecord* AuthoringPanel::CurrentOpen(uint64_t operation) const
{
    if (!operation) return nullptr;
    const auto& scene=m_Editor.m_EditorScene;
    for (const auto* record:{&m_AdmittedOpen,&m_RejectedOpen})
        if (record->Operation==operation && record->Project==m_ProjectGeneration &&
            record->Scene==(scene ? scene->GetIdentity() : 0)) return record;
    return nullptr;
}
void AuthoringPanel::ResolveScriptFindings(const std::filesystem::path& module)
{
    auto& record=m_AdmittedOpen;
    if (!CurrentOpen(record.Operation) || !ScriptEngine::IsInitialized()) return;
    const auto& scene=m_Editor.m_EditorScene;
    // Keep indices stable for guarded navigation. The original diagnostic
    // stays intact in Open history, even when individual findings retire.
    for (size_t i=0; i<record.Targets.size(); ++i) {
        auto& target=record.Targets[i];
        const auto& finding=record.Report.Problems[i];
        if (target.Resolved) continue;
        if (finding.Property=="Script class") {
            if (!CurrentTarget(record.Operation,i)) continue;
            auto entity=scene->GetEntityByUUID(finding.Entity);
            if (!entity.HasComponent<ScriptComponent>() ||
                !ScriptEngine::EntityClassExists(entity.GetComponent<ScriptComponent>().ClassName)) continue;
        } else if (finding.Property!="Scripts" || finding.Path!=module) continue;
        target.Resolved=true;
        ++record.Resolved;
    }
}
bool AuthoringPanel::HasOpenProblems() const
{
    return CurrentOpen(m_RejectedOpen.Operation) ||
        (m_AdmittedOpen.Pending() && CurrentOpen(m_AdmittedOpen.Operation));
}
bool AuthoringPanel::CurrentTarget(uint64_t operation, size_t index) const
{
    const auto* record=CurrentOpen(operation);
    if (record!=&m_AdmittedOpen || index>=record->Targets.size()) return false;
    const auto& problem=record->Report.Problems[index];
    const auto& target=record->Targets[index];
    const auto& scene=m_Editor.m_EditorScene;
    if (target.Resolved || !target.Lifetime || !scene || scene->GetAuthoringLifetime(problem.Entity)!=target.Lifetime ||
        TargetVersion(*scene,problem)!=target.Component) return false;
    if (problem.Property=="Mesh asset" && Project::GetActive()) {
        auto entity=scene->GetEntityByUUID(problem.Entity);
        return entity.HasComponent<MeshRendererComponent>() &&
            Project::GetAssetDirectory()/entity.GetComponent<MeshRendererComponent>().Mesh==problem.Path;
    }
    return true;
}
bool AuthoringPanel::LocateOpen(uint64_t operation, size_t index)
{
    if (!CurrentTarget(operation,index)) return false;
    const auto& problem=m_AdmittedOpen.Report.Problems[index];
    return FocusProperties(problem.Entity,SectionFor(problem));
}
void AuthoringPanel::OpenHistory()
{
    if (m_OpenHistory.empty() || !ImGui::BeginMenu("Open history")) return;
    ImGui::TextDisabled("Copy a report · newest first");
    int index=0;
    for (auto it=m_OpenHistory.rbegin();it!=m_OpenHistory.rend();++it) {
        ImGui::PushID(++index);
        const auto path=it->substr(0,it->find('\n'));
        if (ImGui::MenuItem(std::filesystem::u8path(path).filename().generic_u8string().c_str()))
            ImGui::SetClipboardText(it->c_str());
        PropertyUI::Help(path.c_str());
        ImGui::PopID();
    }
    ImGui::EndMenu();
}
void AuthoringPanel::RecoveryControls(bool problems)
{
    const bool backup=m_Editor.m_SceneFile.NeedsBackup() || m_Editor.m_ProjectFile.NeedsBackup() ||
        m_PrefabFile.NeedsBackup() || (m_Sprites.File() && m_Sprites.File()->NeedsBackup());
    const bool findings=m_AdmittedOpen.Pending() || m_RejectedOpen.Operation;
    const FileDocument* files[]={&m_Editor.m_SceneFile,&m_Editor.m_ProjectFile,&m_PrefabFile,m_Sprites.File()};
    bool preserved=false;
    for (const auto* file:files) if (file && !file->Backup().empty()) preserved=true;
    if (!problems && ((!findings && !backup && !preserved) ||
        !ImGui::CollapsingHeader("Open and recovery"))) return;
    if (problems && !HasOpenProblems()) return;
    ImGui::PushID("document-problems");
    if (m_RejectedOpen.Operation && (!problems || CurrentOpen(m_RejectedOpen.Operation))) OpenControls(m_RejectedOpen);
    if (m_AdmittedOpen.Pending() && (!problems || CurrentOpen(m_AdmittedOpen.Operation))) OpenControls(m_AdmittedOpen);
    if (!problems) {
        if (backup) ImGui::TextWrapped("First overwrite preserves original bytes in the recovery folder.");
        for (const auto* file:files)
            if (file && !file->Backup().empty()) {
                ImGui::TextWrapped("Original: %s",file->Backup().generic_u8string().c_str());
                ImGui::PushID(file);
                if (ImGui::SmallButton("Open recovery folder")) FileDialogs::OpenPath(file->Backup().parent_path().generic_u8string());
                ImGui::PopID();
            }
    }
    ImGui::PopID();
}
void AuthoringPanel::OpenControls(const OpenRecord& record)
{
    const auto& report=record.Report;
    const auto operation=record.Operation;
    const bool project=record.IsProject;
    const bool current=CurrentOpen(operation)!=nullptr;
    const bool accepted=&record==&m_AdmittedOpen;
    ImGui::PushID(std::to_string(operation).c_str());
    if (!current)
        ImGui::TextWrapped("History · scene changed. Use File > Open to reopen the original document.");
    else if (!accepted)
        ImGui::TextWrapped("Open failed · current scene unchanged");
    if (!accepted) ImGui::TextWrapped("%s",report.Error.c_str());
    for (size_t index=0; index<report.Problems.size(); ++index) {
        if (accepted && record.Targets[index].Resolved) continue;
        const auto& problem=report.Problems[index];
        ImGui::PushID(static_cast<int>(index));
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored({1,.61f,.46f,1}, "%s", problem.Property.c_str());
        auto summary = problem.Message;
        const auto full = problem.Path.generic_u8string();
        const auto pos = full.empty() ? std::string::npos : summary.find(full);
        if (pos != std::string::npos)
            summary.replace(pos, full.size(), problem.Path.filename().generic_u8string());
        ImGui::TextUnformatted(summary.c_str());
        ImGui::PopTextWrapPos();
        if (!problem.Path.empty()) {
            const auto name = problem.Path.filename().generic_u8string();
            const bool named = !name.empty() && summary.find(name) == std::string::npos;
            if (ImGui::TreeNode("Resource path", "%s", named ? name.c_str() : "Resource path")) {
                ImGui::TextWrapped("%s", problem.Path.generic_u8string().c_str());
                if (ImGui::SmallButton("Copy resource path"))
                    ImGui::SetClipboardText(problem.Path.generic_u8string().c_str());
                ImGui::TreePop();
            }
        }
        const bool target=!problem.Entity || CurrentTarget(operation,index);
        if (problem.Entity && accepted) {
            const auto available=Availability(EditorAction::EditScene);
            ImGui::BeginDisabled(!target || !available);
            const auto section=SectionFor(problem);
            if (ImGui::Button(section.empty() ? "Select affected entity" : ("Show "+section).c_str()))
                LocateOpen(operation,index);
            ImGui::EndDisabled();
            if (!target) ImGui::TextWrapped("Scene or target changed. Reopen to recheck.");
            else PropertyUI::Help(available.Reason);
            if (problem.Path.is_absolute()) PropertyUI::WrapButton("Reveal resource");
        }
        if (problem.Path.is_absolute()) {
            ImGui::BeginDisabled(!current || !target);
            if (ImGui::Button("Reveal resource") && CurrentOpen(operation) &&
                (!problem.Entity || CurrentTarget(operation,index))) {
                const auto folder=problem.Path.parent_path();
                std::error_code error;
                if (!std::filesystem::is_directory(folder,error) || !FileDialogs::OpenPath(folder.generic_u8string()))
                    m_Editor.ActionFailed("Resource folder is unavailable: "+folder.generic_u8string());
            }
            ImGui::EndDisabled();
        }
        ImGui::PopID();
    }
    const auto available=Availability(project?EditorAction::ReplaceProject:EditorAction::ReplaceScene);
    ImGui::BeginDisabled(!current || !available);
    if (ImGui::Button("Retry Open") && CurrentOpen(operation)) {
        Guard(project?OperationIntent::OpenProject:OperationIntent::OpenScene,[this,operation]{
            const auto* active=CurrentOpen(operation);
            if (!active) return m_Editor.ActionFailed("The document changed. Open the file again.");
            const auto path=active->Path;
            return active->IsProject ? m_Editor.OpenProject(path) : m_Editor.OpenScene(path);
        });
    }
    ImGui::EndDisabled(); PropertyUI::Help(available.Reason);
    if(current && report.State==DocumentLoadState::NeedsDecision && project) {
        ImGui::TextWrapped("No candidate has replaced the current session. Choose an explicit location or open an empty workspace; the descriptor changes only on Save Project.");
        // Choosing a recovery action explicitly cancels the unsuccessful pending request;
        // the replacement below receives a fresh, normal dirty-document decision.
        const bool failedOpenPending=m_Documents.Pending() && m_Documents.Intent()==OperationIntent::OpenProject && !m_Documents.Error().empty();
        const auto choose=[this,failedOpenPending,operation](EditorLayer::ProjectOpenOptions options) {
            if (!CurrentOpen(operation)) return;
            if(m_Documents.Pending()) { if(!failedOpenPending)return; m_Documents.Resolve(GuardChoice::Cancel); }
            Guard(OperationIntent::OpenProject,[this,operation,options]{
                const auto* active=CurrentOpen(operation);
                if (!active) return m_Editor.ActionFailed("The project changed. Open the descriptor again.");
                const auto path=active->Path;
                return m_Editor.OpenProject(path,options);
            });
        };
        const auto canChoose=EditorActionAvailability({static_cast<EditorMode>(m_Editor.m_SceneState),m_Tools.Busy(),bool(Project::GetActive()),bool(m_Editor.m_EditorScene),m_Documents.Pending() && !failedOpenPending},EditorAction::ReplaceProject);
        ImGui::BeginDisabled(!canChoose);
        if(ImGui::Button("Locate Assets")) {
            const auto path=FileDialogs::SelectFolder();
            if(!path.empty()){EditorLayer::ProjectOpenOptions options;options.Assets=std::filesystem::u8path(path);choose(options);}
        }
        PropertyUI::WrapButton("Locate startup scene");
        if(ImGui::Button("Locate startup scene")) {
            const auto path=FileDialogs::OpenFile("Hazel scene\0*.hazel\0");
            if(!path.empty()){EditorLayer::ProjectOpenOptions options;options.Scene=std::filesystem::u8path(path);choose(options);}
        }
        PropertyUI::WrapButton("Open workspace without scene");
        if(ImGui::Button("Open workspace without scene")){EditorLayer::ProjectOpenOptions options;options.WithoutScene=true;choose(options);}
        ImGui::EndDisabled();PropertyUI::Help(canChoose.Reason);
    }
    const auto file = record.Path.filename().generic_u8string();
    if (ImGui::TreeNode("Report", "Open report · %s", file.c_str())) {
        ImGui::TextWrapped("%s", record.Path.generic_u8string().c_str());
        if (current) {
            if (ImGui::Button("Open original file") && !FileDialogs::OpenPath(record.Path.generic_u8string()))
                m_Editor.ActionFailed("Cannot open original file: "+record.Path.generic_u8string());
            PropertyUI::WrapButton("Open containing folder");
            if (ImGui::Button("Open containing folder") && !FileDialogs::OpenPath(record.Path.parent_path().generic_u8string()))
                m_Editor.ActionFailed("Original folder is unavailable: "+record.Path.parent_path().generic_u8string());
            PropertyUI::WrapButton("Copy path");
        }
        if (ImGui::Button("Copy path")) ImGui::SetClipboardText(record.Path.generic_u8string().c_str());
        PropertyUI::WrapButton("Copy diagnostic");
        if (ImGui::Button("Copy diagnostic")) ImGui::SetClipboardText(Diagnostic(record.Path,report).c_str());
        ImGui::TreePop();
    }
    ImGui::Separator();
    ImGui::PopID();
}
void AuthoringPanel::SaveConflictCopy(const std::filesystem::path& target)
{
    std::string text;
    if(m_ConflictDocument==EditorDocument::Scene)text=SceneSerializer(m_Editor.m_EditorScene).SerializeText();
    else if(m_ConflictDocument==EditorDocument::Prefab)text=Prefab::Serialize(Project::GetAssetDirectory(),m_PrefabScene,Prefab::GetEntity(m_PrefabScene),true);
    else if(m_ConflictDocument==EditorDocument::Environment)text=m_Environments.CopyDraftText();
    else if(m_ConflictDocument==EditorDocument::Material)text=m_Materials.CopyDraftText();
    else if(m_ConflictDocument==EditorDocument::UIStyle)text=m_Styles.CopyDraftText();
    else if(m_ConflictDocument==EditorDocument::FontFamily)text=m_Fonts.CopyDraftText();
    else if(m_ConflictDocument==EditorDocument::SkeletalGraph)
        throw std::runtime_error("Choose the unsaved animation file to copy.");
    else if(m_ConflictDocument==EditorDocument::SpriteGraph)text=m_SpriteGraph.CopyDraftText();
    else text=m_Sprites.CopyDraftText();
    if(!Require(m_ConflictDocument==EditorDocument::Scene?EditorAction::SaveScene:EditorAction::SaveAsset))throw std::runtime_error("Save unavailable; draft retained");
    FileDocument::Admit(text.size()); // Typed encoders enforce their own tighter limits.
    FileSystem::WriteFileAtomically(target,[&](auto& out){out<<text;},WriteMode::CreateNew);
    Notify("Saved copy: "+target.generic_u8string()+"; original draft retained");
    m_ShowSaveConflict=false;
}
void AuthoringPanel::SceneSaveConflict(bool differentTarget, const std::string& diagnostic)
{
    m_ShowSaveConflict = true;
    m_ConflictDocument = EditorDocument::Scene;
    m_ConflictIdentity = m_Editor.m_EditorScene->GetIdentity();
    m_DifferentSceneTarget = differentTarget;
    m_SceneSaveDiagnostic = diagnostic;
    if (differentTarget)
        m_SceneSaveDiagnostic += m_Editor.m_EditorScenePath.empty() ?
            " The scene is still untitled." : " Save still targets " + m_Editor.m_EditorScenePath.generic_u8string() + ".";
}
void AuthoringPanel::ShowAnimationConflict(const PublicationError& error)
{
    m_ShowSaveConflict = true;
    m_ConflictDocument = EditorDocument::SkeletalGraph;
    m_ConflictIdentity = m_SkeletalGraph.Identity();
    m_AnimationConflict = error.what();
    m_AnimationCopyStatus.clear();
    m_Editor.ActionFailed(error.what());
}

void AuthoringPanel::SaveAnimationCopy(SkeletalGraphPanel::Member member, const std::filesystem::path& target)
{
    if (!m_ShowSaveConflict || m_ConflictDocument != EditorDocument::SkeletalGraph ||
        m_SkeletalGraph.Identity() != m_ConflictIdentity || !Require(EditorAction::SaveAsset))
        throw std::runtime_error("The animation document or save availability changed. Review the open draft.");
    m_SkeletalGraph.SaveCopy(member, target);
    m_AnimationCopyStatus = std::string("Copied ") + SkeletalGraphPanel::MemberName(member) +
        " only to " + target.generic_u8string() + ". The original draft is still open.";
    Notify(m_AnimationCopyStatus);
}

void AuthoringPanel::AnimationCopyControls()
{
    using Member = SkeletalGraphPanel::Member;
    ImGui::TextWrapped("Choose a new file for each edit you want to keep. Copies leave all drafts open and unsaved.");
    auto choice = [&](Member member, const char* label, const char* filter) {
        if (!m_SkeletalGraph.Dirty(member)) return;
        try
        {
            const auto source = m_SkeletalGraph.MemberPath(member);
            ImGui::TextWrapped("%s", source.generic_u8string().c_str());
            if (ImGui::Button(label))
            {
                const auto path = FileDialogs::SaveFile(filter);
                if (!path.empty()) SaveAnimationCopy(member, std::filesystem::u8path(path));
            }
        }
        catch (const std::exception& error)
        {
            m_AnimationCopyStatus = error.what();
            m_Editor.ActionFailed(error.what());
        }
    };
    choice(Member::Graph, "Save graph copy", "Animation graph\0*.hskgraph\0");
    choice(Member::Layout, "Save layout copy", "Graph layout\0*.layout\0");
    choice(Member::Markers, "Save markers copy", "Clip markers\0*.hmarkers\0");
    if (m_SkeletalGraph.Dirty(Member::Layout) || m_SkeletalGraph.Dirty(Member::Markers))
        ImGui::TextWrapped("Keep a layout with its matching graph and markers with their source clip library. "
                           "Compare files before restoring a copy at the path shown above.");
    if (!m_AnimationCopyStatus.empty()) ImGui::TextWrapped("%s", m_AnimationCopyStatus.c_str());
    ImGui::TextWrapped("Cancel to keep editing. Reopen asks what to do with unsaved edits before loading from disk.");
}

void AuthoringPanel::SaveConflictControls()
{
    if(!m_ShowSaveConflict)return;
    const bool scene = m_ConflictDocument == EditorDocument::Scene;
    const bool animation = m_ConflictDocument == EditorDocument::SkeletalGraph;
    const auto room = ImGui::GetMainViewport()->WorkSize;
    ImGui::SetNextWindowSize({std::min(540.f, room.x - 24.f), 0}, animation ? ImGuiCond_Always : ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints({0,0}, {room.x - 24.f, room.y - 24.f});
    const char* title = scene ? "Review save conflict" : "Document changed externally";
    ImGui::OpenPopup(title);
    if (!ImGui::BeginPopupModal(title, nullptr, animation ? ImGuiWindowFlags_AlwaysAutoResize : 0)) return;
    const auto& reason = scene ? m_SceneSaveDiagnostic : animation ? m_AnimationConflict : m_Editor.m_ActionError;
    ImGui::TextWrapped("%s", reason.c_str());
    const auto docs=Documents();
    const auto current = std::find_if(docs.begin(), docs.end(), [this](const auto& doc) {
        return doc.Kind == m_ConflictDocument && doc.Identity == m_ConflictIdentity;
    });
    const bool same = current != docs.end();
    const auto available=Availability(m_ConflictDocument==EditorDocument::Scene?EditorAction::SaveScene:EditorAction::SaveAsset);
    ImGui::BeginDisabled(!same || !available);
    if (animation)
    {
        if (same) AnimationCopyControls();
        else ImGui::TextWrapped("The open graph changed. Cancel and review the current draft.");
    }
    else
    {
        ImGui::TextWrapped("Your draft is still open. Use Save Copy with a new name before comparing versions.");
        if (ImGui::Button("Save Copy"))
        {
            const auto path = FileDialogs::SaveFile("Hazel document\0*\0");
            if (!path.empty()) try
            {
                SaveConflictCopy(std::filesystem::u8path(path));
                ImGui::CloseCurrentPopup();
            }
            catch (const std::exception& error) { m_Editor.ActionFailed(error.what()); }
        }
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(scene && m_DifferentSceneTarget);
    if (ImGui::Button("Reopen") && same)
    {
        const auto path = scene ? m_Editor.m_EditorScenePath :
            m_ConflictDocument == EditorDocument::Prefab ? m_PrefabFile.Path() :
            Project::GetAssetDirectory() / std::filesystem::u8path(current->Name);
        m_ShowSaveConflict = false;
        ImGui::CloseCurrentPopup();
        if (m_Documents.Pending()) m_Documents.Resolve(GuardChoice::Cancel);
        if (scene) Guard(OperationIntent::OpenScene, [this, path] { return m_Editor.OpenScene(path); });
        else if (animation) OpenSkeletalGraph(path);
        else SelectAsset(path);
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();PropertyUI::Help(!same?"The document identity changed; cancel this outdated conflict":available.Reason);
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || (animation && ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
    {
        m_ShowSaveConflict = false;
        if (animation && same) m_DocumentFocus = m_ActiveDocument = EditorDocument::SkeletalGraph;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
}
