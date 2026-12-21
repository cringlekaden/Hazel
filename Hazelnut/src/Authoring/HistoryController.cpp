#include "AuthoringPanel.h"
#include "EditorLayer.h"
#include "Hazel/Scene/SceneSerializer.h"
#include <imgui.h>
namespace Hazel
{
void AuthoringPanel::CancelEdits()
{
    m_Environments.Finish(true);
    m_Materials.Finish(true);
    m_Sprites.CancelGesture();
    m_SpriteGraph.CancelGesture();
    m_SkeletalGraph.CancelGesture();
    m_Editor.m_UIEdit.Finish(true);
    m_Editor.CancelLightGrip();
    if(m_Editor.m_EditorScene)m_Editor.m_GizmoEdit.Finish(*m_Editor.m_EditorScene,&m_SceneHistory,true);
    m_Editor.m_SceneHierarchyPanel.FinishUIEdit();
    m_PrefabInspector.FinishUIEdit();
    if (m_Editor.m_EditorScene && m_SceneHistory.Active())
        m_SceneHistory.Cancel(*m_Editor.m_EditorScene);
    if (m_PrefabScene && m_PrefabHistory.Active())
        m_PrefabHistory.Cancel(*m_PrefabScene);
}
void AuthoringPanel::PrepareSave()
{
    m_Environments.Finish(false);
    m_Materials.Finish(false);
    m_Sprites.CancelGesture();
    m_SpriteGraph.CancelGesture();
    if (m_SkeletalGraph.PointerGesture()) m_SkeletalGraph.CancelGesture();
    // Save accepts completed Inspector values; a pointer gesture must be
    // released explicitly and is cancelled before a save/transition boundary.
    m_Editor.m_UIEdit.Finish(true);
    m_Editor.CancelLightGrip();
    if(m_Editor.m_EditorScene)m_Editor.m_GizmoEdit.Finish(*m_Editor.m_EditorScene,&m_SceneHistory,true);
    m_Editor.m_SceneHierarchyPanel.FinishUIEdit(false);
    m_PrefabInspector.FinishUIEdit(false);
    if (m_Editor.m_EditorScene && m_SceneHistory.Active())
        if (!m_SceneHistory.Commit(*m_Editor.m_EditorScene))
            m_SceneHistory.Cancel(*m_Editor.m_EditorScene);
    if (m_PrefabScene && m_PrefabHistory.Active())
        if (!m_PrefabHistory.Commit(*m_PrefabScene))
            m_PrefabHistory.Cancel(*m_PrefabScene);
}
DocumentHistory *AuthoringPanel::ActiveHistory()
{
    return m_ActiveDocument == EditorDocument::Scene                     ? &m_SceneHistory
           : m_ActiveDocument == EditorDocument::Prefab && m_PrefabScene ? &m_PrefabHistory
                                                                         : nullptr;
}
Ref<Scene> AuthoringPanel::ActiveHistoryScene() const
{
    return m_ActiveDocument == EditorDocument::Scene    ? m_Editor.m_EditorScene
           : m_ActiveDocument == EditorDocument::Prefab ? m_PrefabScene
                                                        : nullptr;
}
void AuthoringPanel::HistoryFeedback(DocumentHistory &history)
{
    auto message = history.TakeDiagnostic();
    if (!message.empty())
        Notify(message, spdlog::level::warn);
}
bool AuthoringPanel::UndoRedo(bool redo)
{
    if(m_ActiveDocument==EditorDocument::Environment){if(!Require(EditorAction::EditAsset))return false;return m_Environments.UndoRedo(redo);}
    if(m_ActiveDocument==EditorDocument::Material){if(!Require(EditorAction::EditAsset))return false;return m_Materials.UndoRedo(redo);}
    if (m_ActiveDocument == EditorDocument::SkeletalGraph)
        return Require(EditorAction::EditAsset) && m_SkeletalGraph.UndoRedo(redo);
    if (m_ActiveDocument == EditorDocument::SpriteGraph)
        return Require(EditorAction::EditAsset) && m_SpriteGraph.UndoRedo(redo);
    if (m_ActiveDocument == EditorDocument::Sheet)
        return Require(EditorAction::EditAsset) && m_Sprites.UndoRedo(redo);
    auto history = ActiveHistory();
    auto scene = ActiveHistoryScene();
    if (!Require(m_ActiveDocument == EditorDocument::Scene ? EditorAction::EditScene
                                                           : EditorAction::EditAsset))
        return false;
    if (!history || !scene)
        return m_Editor.ActionFailed("Select a scene or prefab document for authoring history");
    if (history->Active() || m_Editor.m_UIEdit.Active())
        return m_Editor.ActionFailed("Finish or cancel the active edit before Undo / Redo");
    m_Editor.m_HoveredEntity={};
    const bool applied = redo ? history->Redo(*scene) : history->Undo(*scene);
    if (!applied)
        return m_Editor.ActionFailed(history->Diagnostic());
    auto& panel=m_ActiveDocument==EditorDocument::Scene?m_Editor.m_SceneHierarchyPanel:m_PrefabInspector;
    if(auto selected=history->Selection())panel.RestoreHistorySelection(*selected);
    else {auto e=panel.GetSelectedEntity();if(!e)panel.RestoreHistorySelection(0);}
    m_Editor.m_ActionError.clear();
    return true;
}
AuthoringPanel::HistoryRoute AuthoringPanel::CurrentHistory()
{
    HistoryRoute route;
    const auto edit=Availability(m_ActiveDocument==EditorDocument::Scene ? EditorAction::EditScene : EditorAction::EditAsset);
    if (!edit) route.Reason=edit.Reason;
    const auto asset=[&](const auto& panel, const char* name) {
        if (!panel.HasDocument()) { route.Reason="Focus an open document first."; return; }
        route.Identity=panel.Identity();
        route.Undo+=name;
        route.Redo+=name;
        route.CanUndo=panel.CanUndo();
        route.CanRedo=panel.CanRedo();
    };
    switch (m_ActiveDocument) {
    case EditorDocument::Environment: asset(m_Environments," environment edit"); break;
    case EditorDocument::Material: asset(m_Materials," material edit"); break;
    case EditorDocument::SpriteGraph: asset(m_SpriteGraph," graph edit"); break;
    case EditorDocument::SkeletalGraph: asset(m_SkeletalGraph," graph edit"); break;
    case EditorDocument::Sheet: asset(m_Sprites," sheet edit"); break;
    case EditorDocument::UIStyle: route.Reason="UI Style has no undo history."; break;
    case EditorDocument::FontFamily: route.Reason="Font Family has no undo history."; break;
    case EditorDocument::Scene:
    case EditorDocument::Prefab: {
        auto history=ActiveHistory();
        auto scene=ActiveHistoryScene();
        if (!history || !scene || history->Identity()!=scene->GetIdentity()) {
            route.Reason="Focus an open document first.";
            break;
        }
        route.Identity=history->Identity();
        if (history->Active() || m_Editor.m_UIEdit.Active()) route.Reason="Finish or cancel the active edit first.";
        if (!history->UndoName().empty()) route.Undo+=" "+history->UndoName();
        if (!history->RedoName().empty()) route.Redo+=" "+history->RedoName();
        route.CanUndo=history->CanUndo();
        route.CanRedo=history->CanRedo();
        break;
    }
    }
    return route;
}

void AuthoringPanel::HistoryMenu()
{
    SyncHistoryFocus();
    const auto route=CurrentHistory();
    const bool allowed=!route.Reason && !ImGui::GetIO().WantTextInput && !m_Editor.m_Navigation.Active();
    ImGui::PushID(int(m_ActiveDocument));
    ImGui::PushID(std::to_string(route.Identity).c_str());
    if (ImGui::MenuItem(route.Undo.c_str(),"Ctrl+Z",false,allowed && route.CanUndo)) UndoRedo(false);
    if (ImGui::MenuItem(route.Redo.c_str(),"Ctrl+Shift+Z / Ctrl+Y",false,allowed && route.CanRedo)) UndoRedo(true);
    if (route.Reason) ImGui::TextDisabled("%s",route.Reason);
    if (auto history=ActiveHistory()) {
        PropertyUI::Help("History is kept while this document stays open.");
        if (!history->SavePointRetained())
            ImGui::TextDisabled("The last save is outside undo history.");
        if (ImGui::MenuItem("Clear this document's history", nullptr, false, allowed && history->Operations()))
            history->Clear();
    }
    ImGui::PopID();
    ImGui::PopID();
    ImGui::Separator();
}
} // namespace Hazel
