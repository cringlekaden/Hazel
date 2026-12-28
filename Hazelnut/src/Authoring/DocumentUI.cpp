#include "AuthoringPanel.h"
#include "EditorLayer.h"
#include "UI/PropertyUI.h"
#include <algorithm>
#include <imgui.h>
#include <imgui_internal.h>
namespace Hazel
{
void AuthoringPanel::DocumentGuard()
{
    if (m_Documents.Pending())
        ImGui::OpenPopup("Unsaved changes");
    auto *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, {.5f, .5f});
    ImGui::SetNextWindowSize({std::min(640.f, viewport->WorkSize.x - 24.f), 0}, ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    if (!m_Documents.Pending())
    {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const auto intent = m_Documents.Intent();
    ImGui::TextWrapped("%s", EditorDocuments::Description(intent));
    ImGui::Separator();
    const auto current = Documents();
    for (const auto &doc : m_Documents.Affected())
    {
        const auto found =
            std::find_if(current.begin(), current.end(), [&](const auto &now)
                         { return now.Kind == doc.Kind && now.Identity == doc.Identity; });
        ImGui::BulletText("%s%s", doc.Name.c_str(),
                          found != current.end() && !found->Dirty ? " (saved)" : " *");
        if (found != current.end() && !found->SaveUnavailable.empty())
            ImGui::TextWrapped("Save unavailable: %s", found->SaveUnavailable.c_str());
    }
    const bool closingDuringJob = intent == OperationIntent::CloseEditor && m_Editor.m_Studio.Busy();
    if (closingDuringJob)
        ImGui::TextWrapped("Save and Continue stops the render or export. To discard changes, stop the job first.");
    else if (intent == OperationIntent::Play || intent == OperationIntent::Simulate)
        ImGui::TextWrapped("Use saved assets to keep editing your unsaved changes after Stop.");
    else if (intent == OperationIntent::Export)
        ImGui::TextWrapped("Export saved files to keep drafts open. Saving drafts first will refresh the review before export.");
    else if (EditorDocuments::AllowsDiscard(intent))
        ImGui::TextDisabled("Changes are discarded only if the operation succeeds.");
    else
        ImGui::TextWrapped("If a save fails, earlier saves are kept.");
    PropertyUI::Validation(m_Documents.Error().c_str());
    for (const auto &result : m_Documents.Results())
    {
        const auto &doc = result.Document;
        const bool edited = result.Outcome == SaveOutcome::Saved &&
            std::any_of(current.begin(), current.end(), [&](const auto &now)
                        { return now.Kind == doc.Kind && now.Identity == doc.Identity && now.Dirty; });
        ImGui::TextWrapped("%s: %s", doc.Name.c_str(), edited ? "Earlier revision saved. New edits pending."
                                                             : result.Message.c_str());
    }
    auto resolve = [this](GuardChoice choice)
    {
        if (m_QueuedDocumentAction)
            return;
        m_QueuedDocumentAction = [this, choice, generation = m_ProjectGeneration]
        {
            if (generation != m_ProjectGeneration || !m_Documents.Pending())
                return;
            m_ResolvingDocumentAction = true;
            m_Documents.Resolve(choice, [this](const auto &doc) { return SaveDocument(doc); });
            m_ResolvingDocumentAction = false;
            if (choice == GuardChoice::Cancel)
                m_DocumentFocus = m_ActiveDocument = m_GuardFocus;
        };
    };
    const char *saveLabel = intent == OperationIntent::SaveAll    ? "Save Listed Documents"
                            : intent == OperationIntent::Export   ? "Save All and Review"
                            : intent == OperationIntent::Play     ? "Save Assets and Play"
                            : intent == OperationIntent::Simulate ? "Save Assets and Simulate"
                                                                  : "Save and Continue";
    ImGui::Spacing();
    if (PropertyUI::PrimaryButton(saveLabel))
        resolve(GuardChoice::SaveAndContinue);
    if (EditorDocuments::AllowsSaved(intent))
    {
        const char* label = intent == OperationIntent::Export ? "Export Saved Files" : "Use Saved Assets";
        PropertyUI::WrapButton(label);
        if (ImGui::Button(label))
            resolve(GuardChoice::UseSaved);
    }
    if (closingDuringJob)
    {
        const bool stopping = m_Editor.m_Studio.Cancelling();
        const char *label = stopping ? "Stopping..." : "Stop Render Studio Job";
        PropertyUI::WrapButton(label);
        ImGui::BeginDisabled(stopping);
        if (ImGui::Button(label))
            m_Editor.m_Studio.Cancel();
        ImGui::EndDisabled();
    }
    else if (EditorDocuments::AllowsDiscard(intent))
    {
        PropertyUI::WrapButton("Discard");
        if (ImGui::Button("Discard"))
            resolve(GuardChoice::Discard);
    }
    PropertyUI::WrapButton("Cancel");
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))
        resolve(GuardChoice::Cancel);
    ImGui::EndPopup();
}
void AuthoringPanel::ApplyDocumentFocus()
{
    if (!m_DocumentFocus || m_Documents.Pending())
        return;
    const char *name = "Viewport";
    switch (*m_DocumentFocus)
    {
    case EditorDocument::Scene: break;
    case EditorDocument::Prefab: name = "Prefab Inspector"; break;
    case EditorDocument::SpriteGraph: name = "###Sprite Graph"; break;
    case EditorDocument::SkeletalGraph: name = "Animation Graph"; break;
    case EditorDocument::Sheet: name = "###Sprite Sheet"; break;
    case EditorDocument::FontFamily: name = "Font Family"; break;
    case EditorDocument::UIStyle: name = "UI Style"; break;
    case EditorDocument::Material: name = "###Material"; break;
    case EditorDocument::Environment: name = "###Environment"; break;
    }
    if (auto *window = ImGui::FindWindowByName(name); window && window->Active)
        ImGui::SetWindowFocus(name);
    m_DocumentFocus.reset();
}
} // namespace Hazel
