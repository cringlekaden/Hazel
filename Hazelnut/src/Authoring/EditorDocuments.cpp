#include "EditorDocuments.h"
#include <algorithm>
#include <exception>

namespace Hazel
{
bool EditorDocuments::Affects(OperationIntent intent, EditorDocument kind)
{
    switch (intent)
    {
    case OperationIntent::OpenScene:
    case OperationIntent::NewScene:
        return kind == EditorDocument::Scene;
    case OperationIntent::OpenPrefab:
    case OperationIntent::ClosePrefab:
        return kind == EditorDocument::Prefab;
    case OperationIntent::OpenSheet:
    case OperationIntent::CloseSheet:
        return kind == EditorDocument::Sheet;
    case OperationIntent::OpenSpriteGraph:
    case OperationIntent::CloseSpriteGraph:
        return kind == EditorDocument::SpriteGraph;
    case OperationIntent::OpenSkeletalGraph:
    case OperationIntent::CloseSkeletalGraph:
        return kind == EditorDocument::SkeletalGraph;
    case OperationIntent::OpenEnvironment:
    case OperationIntent::CloseEnvironment:
        return kind==EditorDocument::Environment;
    case OperationIntent::OpenMaterial:
    case OperationIntent::CloseMaterial:
        return kind==EditorDocument::Material;
    case OperationIntent::OpenUIStyle:
    case OperationIntent::CloseUIStyle:
        return kind == EditorDocument::UIStyle;
    case OperationIntent::OpenFontFamily:
    case OperationIntent::CloseFontFamily:
        return kind == EditorDocument::FontFamily;
    case OperationIntent::Play:
    case OperationIntent::Simulate:
        return kind != EditorDocument::Scene;
    default:
        return true;
    }
}
bool EditorDocuments::AllowsSaved(OperationIntent intent)
{
    return intent == OperationIntent::Play || intent == OperationIntent::Simulate ||
           intent == OperationIntent::Export;
}
bool EditorDocuments::AllowsDiscard(OperationIntent intent)
{
    return intent != OperationIntent::SaveAll && intent != OperationIntent::RelocateAsset && !AllowsSaved(intent);
}
const char *EditorDocuments::Description(OperationIntent intent)
{
    switch (intent)
    {
    case OperationIntent::SaveAll:
        return "Save All";
    case OperationIntent::RelocateAsset:
        return "Move or rename asset";
    case OperationIntent::OpenProject:
        return "Open / replace project";
    case OperationIntent::OpenScene:
        return "Open / replace scene";
    case OperationIntent::NewScene:
        return "Create new scene";
    case OperationIntent::OpenPrefab:
        return "Open / replace prefab draft";
    case OperationIntent::OpenSheet:
        return "Open / replace sheet draft";
    case OperationIntent::ClosePrefab:
        return "Close prefab document";
    case OperationIntent::CloseSheet:
        return "Close sheet document";
    case OperationIntent::OpenSpriteGraph:
        return "Open / replace sprite graph";
    case OperationIntent::CloseSpriteGraph:
        return "Close sprite graph";
    case OperationIntent::OpenSkeletalGraph: return "Open skeletal graph";
    case OperationIntent::CloseSkeletalGraph: return "Close skeletal graph";
    case OperationIntent::OpenEnvironment:
        return "Open / replace environment draft";
    case OperationIntent::CloseEnvironment:
        return "Close environment document";
    case OperationIntent::OpenMaterial:
        return "Open / replace material draft";
    case OperationIntent::CloseMaterial:
        return "Close material document";
    case OperationIntent::OpenUIStyle:
        return "Open / replace UI-style draft";
    case OperationIntent::CloseUIStyle:
        return "Close UI-style document";
    case OperationIntent::OpenFontFamily:
        return "Open / replace font-family draft";
    case OperationIntent::CloseFontFamily:
        return "Close font-family document";
    case OperationIntent::CloseEditor:
        return "Close editor";
    case OperationIntent::Play:
        return "Play current scene draft using saved assets";
    case OperationIntent::Simulate:
        return "Simulate current scene draft using saved assets";
    case OperationIntent::Export:
        return "Export saved project files";
    }
    return "";
}
EditorDocuments::Identities EditorDocuments::IdentitiesFor(
    OperationIntent intent, const std::vector<DocumentInfo> &documents)
{
    Identities result;
    for (const auto &doc : documents)
        if (Affects(intent, doc.Kind))
            result.emplace_back(doc.Kind, doc.Identity);
    return result;
}

static std::vector<DocumentInfo> DirtyDocuments(OperationIntent intent, std::vector<DocumentInfo> documents)
{
    auto excluded = [intent](const auto &doc) { return !doc.Dirty || !EditorDocuments::Affects(intent, doc.Kind); };
    documents.erase(std::remove_if(documents.begin(), documents.end(), excluded), documents.end());
    return documents;
}

bool EditorDocuments::Request(OperationIntent intent, Inspect inspect, Action action)
{
    if (Pending())
        return false;
    auto documents = inspect();
    m_Intent = intent;
    m_Results.clear();
    m_Error.clear();
    m_Expected = IdentitiesFor(intent, documents);
    m_Affected = DirtyDocuments(intent, std::move(documents));
    if (m_Affected.empty())
        return action();
    m_Inspect = std::move(inspect);
    m_Action = std::move(action);
    return false;
}

bool EditorDocuments::Refresh(GuardChoice choice)
{
    auto current = m_Inspect();
    if (IdentitiesFor(m_Intent, current) != m_Expected)
    {
        m_Error = "A document changed identity. Cancel and retry the operation.";
        return false;
    }
    // Keep the offered list in document order, including drafts that were clean at Request.
    auto previous = std::move(m_Affected);
    m_Affected = DirtyDocuments(m_Intent, std::move(current));
    if (choice == GuardChoice::UseSaved)
        return true;
    for (const auto &doc : m_Affected)
    {
        const auto listed = [&](const auto &old) { return old.Kind == doc.Kind; };
        if (std::none_of(previous.begin(), previous.end(), listed))
        {
            m_Error = "More documents have unsaved changes. Review the updated list before continuing.";
            return false;
        }
    }
    return true;
}

bool EditorDocuments::SaveListed(const Save &save)
{
    m_Results.clear();
    bool success = true;
    for (const auto &doc : m_Affected)
    {
        try
        {
            m_Results.push_back(save(doc));
        }
        catch (const std::exception &error)
        {
            m_Results.push_back({doc, SaveOutcome::Failed, error.what()});
        }
        success &= m_Results.back().Outcome == SaveOutcome::Saved;
    }
    return success;
}

bool EditorDocuments::Resolve(GuardChoice choice, const Save &save)
{
    if (!Pending())
        return false;
    if (choice == GuardChoice::Cancel)
    {
        m_Action = {};
        m_Inspect = {};
        m_Affected.clear();
        m_Results.clear();
        m_Error.clear();
        return false;
    }
    if (choice == GuardChoice::UseSaved && !AllowsSaved(m_Intent))
        return false;
    if (choice == GuardChoice::Discard && !AllowsDiscard(m_Intent))
        return false;
    try
    {
        if (!Refresh(choice))
            return false;
        // If only the continuation failed, keep the previous save results.
        // Export uses them to request a fresh review even on an action-only retry.
        if (choice == GuardChoice::SaveAndContinue && !m_Affected.empty())
        {
            const bool saved = SaveListed(save);
            // Even the last publication can dirty an earlier or originally clean document.
            if (!Refresh(choice))
                return false;
            if (!saved || !m_Affected.empty())
            {
                m_Error = saved ? "Later edits remain unsaved. Save again or cancel to keep editing."
                                : "Some saves did not complete. Review the results and retry or cancel.";
                return false;
            }
        }
        if (!m_Action())
        {
            m_Error = "Operation did not complete. The previous valid session and "
                      "remaining drafts are retained.";
            return false;
        }
    }
    catch (const std::exception &error)
    {
        m_Error = error.what();
        return false;
    }
    m_Action = {};
    m_Inspect = {};
    m_Affected.clear();
    m_Error.clear();
    return true;
}
} // namespace Hazel
