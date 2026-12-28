#include "AuthoringPanel.h"
#include "EditorLayer.h"
#include "Hazel/Core/Application.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Core/Resources.h"
#include <algorithm>
#include <stdexcept>
namespace Hazel
{
std::vector<DocumentInfo> AuthoringPanel::Documents() const
{
    std::vector<DocumentInfo> docs;
    if (m_Editor.m_EditorScene)
    {
        const auto canSave = Availability(EditorAction::SaveScene);
        docs.push_back({EditorDocument::Scene, m_Editor.m_EditorScene->GetIdentity(),
                        m_Editor.m_EditorScenePath.empty()
                            ? "Untitled scene"
                            : m_Editor.m_EditorScenePath.filename().u8string(),
                        m_SceneHistory.Dirty(SceneText()), canSave ? "" : canSave.Reason});
    }
    const auto canSaveAsset = Availability(EditorAction::SaveAsset);
    if (m_PrefabScene)
        docs.push_back({EditorDocument::Prefab, m_PrefabScene->GetIdentity(), m_PrefabReference,
                        m_PrefabHistory.Dirty(SceneSerializer(m_PrefabScene).CaptureAuthoredState()),
                        canSaveAsset ? "" : canSaveAsset.Reason});
    if (m_Sprites.HasDocument())
        docs.push_back({EditorDocument::Sheet, m_Sprites.Identity(), m_Sprites.Name(), m_Sprites.Dirty(),
                        canSaveAsset ? "" : canSaveAsset.Reason});
    if (m_SpriteGraph.HasDocument())
        docs.push_back({EditorDocument::SpriteGraph, m_SpriteGraph.Identity(), m_SpriteGraph.Name(), m_SpriteGraph.Dirty(),
                        canSaveAsset ? m_SpriteGraph.ReadOnlyReason() : canSaveAsset.Reason});
    if (m_SkeletalGraph.HasDocument())
        docs.push_back({EditorDocument::SkeletalGraph, m_SkeletalGraph.Identity(),
            m_SkeletalGraph.Name(), m_SkeletalGraph.Dirty(), canSaveAsset ? "" : canSaveAsset.Reason});
    if(m_Environments.HasDocument())docs.push_back({EditorDocument::Environment,m_Environments.Identity(),m_Environments.Name(),m_Environments.Dirty(),canSaveAsset?"":canSaveAsset.Reason});
    if(m_Materials.HasDocument())docs.push_back({EditorDocument::Material,m_Materials.Identity(),m_Materials.Name(),m_Materials.Dirty(),canSaveAsset?"":canSaveAsset.Reason});
    if(m_Styles.HasDocument())docs.push_back({EditorDocument::UIStyle,m_Styles.Identity(),m_Styles.Name(),m_Styles.Dirty(),canSaveAsset?"":canSaveAsset.Reason});
    if(m_Fonts.HasDocument())docs.push_back({EditorDocument::FontFamily,m_Fonts.Identity(),m_Fonts.Name(),m_Fonts.Dirty(),canSaveAsset?"":canSaveAsset.Reason});
    return docs;
}
DocumentSaveResult AuthoringPanel::SaveDocument(const DocumentInfo &document)
{
    auto docs = Documents();
    auto found =
        std::find_if(docs.begin(), docs.end(), [&](const auto &doc)
                     { return doc.Kind == document.Kind && doc.Identity == document.Identity; });
    if (found == docs.end())
        return {document, SaveOutcome::Failed, "Document changed identity; retry from its panel"};
    if (!found->SaveUnavailable.empty())
        return {document, SaveOutcome::Unavailable, found->SaveUnavailable};
    try
    {
        PrepareSave();
        bool saved = false;
        std::string message = "Saved";
        switch (document.Kind)
        {
        case EditorDocument::Scene:
            if (!Require(EditorAction::SaveScene))
                return {document, SaveOutcome::Unavailable, m_Editor.m_ActionError};
            saved = m_Editor.SaveScene();
            break;
        case EditorDocument::Sheet:
            saved = m_Sprites.Save();
            break;
        case EditorDocument::SpriteGraph:
            m_SpriteGraph.Save();
            saved = true;
            break;
        case EditorDocument::SkeletalGraph:
        {
            auto target = m_Editor.m_SceneHierarchyPanel.GetSelectedEntity();
            if (const auto pin = m_SkeletalGraph.PinnedActor(); pin && m_Editor.m_EditorScene->IsEntityValid(pin))
                target = m_Editor.m_EditorScene->GetEntityByUUID(pin);
            const auto mesh = target && target.HasComponent<MeshRendererComponent>() ?
                Project::GetActive()->GetAssets()->Mesh(target.GetComponent<MeshRendererComponent>().Mesh).Accepted : m_SkeletalGraph.IsolatedRig();
            message = m_SkeletalGraph.Save(mesh);
            saved = true;
            break;
        }
        case EditorDocument::Environment:
            saved=m_Environments.Save();
            break;
        case EditorDocument::Material:
            saved=m_Materials.Save();
            break;
        case EditorDocument::UIStyle:
            saved=m_Styles.Save();
            break;
        case EditorDocument::FontFamily:
            saved=m_Fonts.Save();
            break;
        case EditorDocument::Prefab:
        {
            if (!Require(EditorAction::SaveAsset))
                return {document, SaveOutcome::Unavailable, m_Editor.m_ActionError};
            // Progress callbacks can edit the live prefab during publication.
            const auto revision = m_PrefabHistory.Revision();
            auto authored = SceneSerializer(m_PrefabScene).CaptureAuthoredState();
            const auto bytes = Prefab::Serialize(Project::GetAssetDirectory(), m_PrefabScene,
                                                 Prefab::GetEntity(m_PrefabScene), true);
            m_PrefabFile.Save(bytes, Resources::Get().UserData / "recovery");
            m_PrefabHistory.MarkSaved(std::move(authored), revision);
            saved = true;
            break;
        }
        }
        if (saved)
        {
            m_Editor.m_ActionError.clear();
            Notify(document.Kind == EditorDocument::SkeletalGraph ? document.Name + " — " + message : "Saved " + document.Name);
            return {document, SaveOutcome::Saved, message};
        }
        if (document.Kind == EditorDocument::Scene && m_Editor.m_ActionError.empty())
            return {document, SaveOutcome::Cancelled, "Save As was cancelled; draft retained"};
        // Scene publication reports its typed outcome directly, including Save As.
        if(document.Kind != EditorDocument::Scene && m_Editor.m_ActionError.find("changed on disk")!=std::string::npos)
        {m_ShowSaveConflict=true;m_ConflictDocument=document.Kind;m_ConflictIdentity=document.Identity;}
        return {document, SaveOutcome::Failed,
                m_Editor.m_ActionError.empty() ? "Save failed; draft retained" : m_Editor.m_ActionError};
    }
    catch (const PublicationError& error)
    {
        if (document.Kind == EditorDocument::SkeletalGraph)
        {
            ShowAnimationConflict(error);
            return {document, SaveOutcome::Failed, error.what()};
        }
        m_ShowSaveConflict = true;
        m_ConflictDocument = document.Kind;
        m_ConflictIdentity = document.Identity;
        m_Editor.ActionFailed(error.what());
        return {document, SaveOutcome::Failed, error.what()};
    }
    catch (const std::exception &error)
    {
        m_Editor.ActionFailed(error.what());
        return {document, SaveOutcome::Failed, error.what()};
    }
}
void AuthoringPanel::Guard(OperationIntent intent, std::function<bool()> action)
{
    // A new operation supersedes a deferred quit, even if it finishes before the
    // next Studio poll. This includes another Close Editor followed by Cancel.
    m_Editor.m_RetryCloseAfterStill = false;
    EditorAction needed = EditorAction::OpenAsset;
    switch (intent)
    {
    case OperationIntent::RelocateAsset:
        needed = EditorAction::EditAsset;
        break;
    case OperationIntent::OpenProject:
        needed = EditorAction::ReplaceProject;
        break;
    case OperationIntent::OpenScene:
    case OperationIntent::NewScene:
        needed = EditorAction::ReplaceScene;
        break;
    case OperationIntent::Play:
        needed = EditorAction::Play;
        break;
    case OperationIntent::Simulate:
        needed = EditorAction::Simulate;
        break;
    case OperationIntent::Export:
        needed = EditorAction::StartTool;
        break;
    case OperationIntent::CloseEditor:
        needed = EditorAction::ReplaceProject;
        break;
    case OperationIntent::SaveAll:
        needed = EditorAction::Browse;
        break;
    default:
        break;
    }
    if (!Require(needed))
        return;
    try
    {
        const auto focus = m_ActiveDocument;
        auto inspect = [this, generation = m_ProjectGeneration] {
            if (generation != m_ProjectGeneration)
                throw std::runtime_error("The workspace changed. Cancel and retry the operation.");
            return Documents();
        };
        const auto expected = EditorDocuments::IdentitiesFor(intent, inspect());
        auto request = [this, intent, needed, focus, inspect, expected, action = std::move(action)] {
            try
            {
                if (expected != EditorDocuments::IdentitiesFor(intent, inspect()))
                {
                    m_Editor.ActionFailed("The workspace or document changed. Retry the operation.");
                    return;
                }
                if (!Require(needed))
                    return;
                m_Materials.Finish(false);
                m_Environments.Finish(false);
                m_SkeletalGraph.PrepareSave();
                CancelEdits();
                m_GuardFocus = focus;
                m_Documents.Request(intent, inspect, [this, intent, needed, action] {
                    const auto previous = m_ActiveDocument;
                    if (!Require(needed))
                        return false;
                    if (!action())
                        return false;
                    if (needed == EditorAction::OpenAsset &&
                        (previous != m_ActiveDocument || EditorDocuments::Affects(intent, m_ActiveDocument)))
                        m_DocumentFocus = m_ActiveDocument;
                    return true;
                });
            }
            catch (const std::exception &error)
            {
                m_Editor.ActionFailed(error.what());
            }
        };
        if (Application::Get().IsRenderingUI())
        {
            if (!m_QueuedDocumentAction)
                m_QueuedDocumentAction = std::move(request);
        }
        else
            request();
    }
    catch (const std::exception &error)
    {
        m_Editor.ActionFailed(error.what());
    }
}
void AuthoringPanel::GuardPlay(bool simulate)
{
    auto scene = m_Editor.m_EditorScene;
    if (!simulate && scene && SceneHierarchyPanel::PrimaryIDs(*scene).size() > 1) {
        m_PlayConflict = scene->GetIdentity();
        return;
    }
    ContinuePlay(simulate);
}
void AuthoringPanel::ContinuePlay(bool simulate)
{
    Guard(simulate ? OperationIntent::Simulate : OperationIntent::Play, [this, simulate]
          { return simulate ? m_Editor.OnSceneSimulate(true) : m_Editor.OnScenePlay(true); });
}
void AuthoringPanel::SaveAll()
{
    Guard(OperationIntent::SaveAll,
          [this]
          {
              Notify("Save All completed; all listed eligible dirty documents saved.");
              return true;
          });
}
std::string AuthoringPanel::ActiveName() const
{
    for (const auto &doc : Documents())
        if (doc.Kind == m_ActiveDocument)
            return doc.Name + (doc.Dirty ? " *" : "");
    return "No active document";
}
bool AuthoringPanel::SaveActive(bool saveAs)
{
    auto docs = Documents();
    auto found = std::find_if(docs.begin(), docs.end(),
                              [&](const auto &doc) { return doc.Kind == m_ActiveDocument; });
    if (found == docs.end())
        return m_Editor.ActionFailed("Focus an authored scene or asset document first");
    if (saveAs)
    {
        if (m_ActiveDocument != EditorDocument::Scene)
            return m_Editor.ActionFailed("Save As is supported for scenes. Prefab/sheet copies need an "
                                         "explicit new asset identity; save this document in place.");
        return Require(EditorAction::SaveScene) && m_Editor.SaveSceneAs();
    }
    return SaveDocument(*found).Outcome == SaveOutcome::Saved;
}
void AuthoringPanel::ObserveSceneFocus()
{
    if (m_Editor.m_ViewportFocused || m_Editor.m_SceneHierarchyPanel.Focused()) {
        if(m_ActiveDocument!=EditorDocument::Scene)m_PrefabInspector.FinishUIEdit();
        m_ActiveDocument = EditorDocument::Scene;
    }
}
SceneTarget AuthoringPanel::AssignmentTarget() const
{
    auto entity = m_Editor.m_SceneHierarchyPanel.GetSelectedEntity();
    if (!entity || !entity.BelongsTo(m_Editor.m_EditorScene.get()))
        return {};
    return {m_Editor.m_EditorScene->GetIdentity(), entity.GetUUID(),
            m_Editor.m_EditorScene->GetAuthoringLifetime(entity.GetUUID())};
}
Entity AuthoringPanel::ResolveTarget(SceneTarget target)
{
    if (!Require(EditorAction::EditScene))
        return {};
    if (!m_Editor.m_EditorScene || target.Scene != m_Editor.m_EditorScene->GetIdentity())
    {
        m_Editor.ActionFailed("The assignment scene changed; select an entity and retry");
        return {};
    }
    auto entity = m_Editor.m_EditorScene->GetEntityByUUID(target.Entity);
    if (!entity || !target.Lifetime ||
        m_Editor.m_EditorScene->GetAuthoringLifetime(target.Entity) != target.Lifetime)
    {
        m_Editor.ActionFailed("The assignment entity was retired or replaced; select the entity again and retry");
        return {};
    }
    return entity;
}
void AuthoringPanel::ClosePrefab()
{
    m_ShowPrefab = false;
    m_PrefabFocused = false;
    m_PrefabInspector.SetContext(nullptr);
    m_PrefabScene.reset();
    m_PrefabPreview.reset();
    m_PrefabOutput.reset();
    m_PrefabHistory.Bind(0);
    if (m_ActiveDocument == EditorDocument::Prefab)
        m_ActiveDocument = EditorDocument::Scene;
}
} // namespace Hazel
