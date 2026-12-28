#pragma once
#include "Authoring/EditorActions.h"
#include "Authoring/EditorDocuments.h"
namespace Hazel
{
static void EditorDocumentChecks()
{
    std::vector<DocumentInfo> docs = {{EditorDocument::Scene, 10, "Scene", true, {}},
                                      {EditorDocument::Prefab, 20, "Prefab", true, {}},
                                      {EditorDocument::Sheet, 30, "Sheet", true, {}}};
    Check(EditorDocuments::Affects(OperationIntent::OpenFontFamily,EditorDocument::FontFamily) &&
          !EditorDocuments::Affects(OperationIntent::OpenFontFamily,EditorDocument::Scene) &&
          EditorDocuments::Affects(OperationIntent::Play,EditorDocument::FontFamily) &&
          EditorDocuments::Affects(OperationIntent::CloseEditor,EditorDocument::FontFamily),
          "Family document replacement/Play/close isolation contract missing");
    EditorDocuments guard;
    auto inspect = [&] { return docs; };
    int operations = 0, saves = 0;
    auto action = [&]
    {
        ++operations;
        return true;
    };
    auto save = [&](const DocumentInfo &doc)
    {
        ++saves;
        for (auto &current : docs)
            if (current.Kind == doc.Kind)
                current.Dirty = false;
        return DocumentSaveResult{doc, SaveOutcome::Saved, "Saved"};
    };
    guard.Request(OperationIntent::Play, inspect, action);
    Check(guard.Affected().size() == 2 && guard.Affected()[0].Kind != EditorDocument::Scene,
          "Play guard included scene draft");
    Check(!guard.Resolve(GuardChoice::Discard, save) && !operations,
          "Play allowed destructive discard");
    Check(guard.Resolve(GuardChoice::UseSaved, save) && operations == 1 && !saves &&
              docs[0].Dirty && docs[1].Dirty && docs[2].Dirty,
          "Use Saved altered drafts or invoked saves");
    guard.Request(OperationIntent::Export, inspect, action);
    Check(guard.Resolve(GuardChoice::UseSaved, save) && operations == 2 && !saves,
          "Export saved files saved/discarded drafts");
    guard.Request(OperationIntent::OpenScene, inspect, action);
    Check(guard.Affected().size() == 1 && guard.Affected()[0].Kind == EditorDocument::Scene,
          "Open Scene guarded independent asset drafts");
    Check(!guard.Resolve(GuardChoice::Cancel, save) && !guard.Pending() && operations == 2,
          "Cancel executed action");
    guard.Request(OperationIntent::OpenProject, inspect, [] { return false; });
    Check(!guard.Resolve(GuardChoice::Discard, save) && guard.Pending() && docs[0].Dirty &&
              docs[1].Dirty && docs[2].Dirty,
          "Rejected Open discarded drafts or completed guard");
    guard.Resolve(GuardChoice::Cancel, save);
    guard.Request(OperationIntent::SaveAll, inspect, action);
    auto partial = [&](const DocumentInfo &doc)
    {
        ++saves;
        const auto success = doc.Kind == EditorDocument::Scene;
        if (success)
            docs[0].Dirty = false;
        return DocumentSaveResult{doc,
                                  success                              ? SaveOutcome::Saved
                                  : doc.Kind == EditorDocument::Prefab ? SaveOutcome::Failed
                                                                       : SaveOutcome::Cancelled,
                                  success ? "Saved" : "Draft retained"};
    };
    Check(!guard.Resolve(GuardChoice::SaveAndContinue, partial) && guard.Pending() &&
              operations == 2 && guard.Results().size() == 3 && !docs[0].Dirty && docs[1].Dirty &&
              docs[2].Dirty,
          "Partial Save All lost drafts or ran action");
    Check(guard.Results()[1].Outcome == SaveOutcome::Failed &&
              guard.Results()[2].Outcome == SaveOutcome::Cancelled,
          "Failure and cancelled saves conflated");
    saves = 0;
    Check(guard.Resolve(GuardChoice::SaveAndContinue, save) && saves == 2 && operations == 3,
          "Retry rewrote already-saved document or missed pending saves");
    docs[0].Dirty = true;
    guard.Request(OperationIntent::OpenScene, inspect, action);
    docs[0].Identity = 11;
    Check(!guard.Resolve(GuardChoice::Discard, save) && operations == 3 && !guard.Error().empty(),
          "Guard ignored changed document identity");
    guard.Resolve(GuardChoice::Cancel, save);
    docs[2].Dirty = true;
    guard.Request(OperationIntent::CloseSheet, inspect,
                  [&]
                  {
                      docs.erase(docs.begin() + 2);
                      return true;
                  });
    Check(guard.Resolve(GuardChoice::Discard, save) && docs.size() == 2,
          "Close discard retained the closed sheet draft");
    guard.Request(OperationIntent::OpenScene, inspect, action);
    Check(!guard.Resolve(GuardChoice::SaveAndContinue,
                         [](const DocumentInfo &) -> DocumentSaveResult
                         { throw std::runtime_error("Controlled save exception"); }) &&
              guard.Pending() && guard.Results().size() == 1 &&
              guard.Results()[0].Outcome == SaveOutcome::Failed && operations == 3,
          "Thrown save lost draft, escaped guard, or continued operation");
    guard.Resolve(GuardChoice::Cancel, save);
    for (auto choice : {GuardChoice::SaveAndContinue, GuardChoice::Discard})
    {
        docs[0].Dirty = false;
        docs[1].Dirty = true;
        guard.Request(OperationIntent::CloseEditor, inspect, action);
        docs[0].Dirty = true;
        const int before = saves;
        Check(!guard.Resolve(choice, save) && guard.Pending() && guard.Affected().size() == 2 &&
              operations == 3 && saves == before, "Unlisted scene was saved or discarded without review");
        guard.Resolve(GuardChoice::Cancel);
    }
    docs[0].Dirty = false;
    guard.Request(OperationIntent::SaveAll, inspect, action);
    Check(!guard.Resolve(GuardChoice::SaveAndContinue, [&](const auto &doc) {
              ++docs[0].Identity;
              return save(doc);
          }) && guard.Pending() && !guard.Error().empty() && operations == 3,
          "Replaced clean sibling allowed continuation");
    guard.Resolve(GuardChoice::Cancel);
    for (auto intent : {OperationIntent::Play, OperationIntent::Simulate, OperationIntent::ClosePrefab})
    {
        docs[0].Dirty = false;
        docs[1].Dirty = true;
        const int before = operations;
        guard.Request(intent, inspect, action);
        Check(guard.Resolve(GuardChoice::SaveAndContinue, [&](const auto &doc) {
                  docs[0].Dirty = true;
                  return save(doc);
              }) && docs[0].Dirty && !docs[1].Dirty && operations == before + 1,
              "Unrelated scene draft blocked asset-only operation or was saved");
    }
    std::cout << "PASS unlisted Save/Discard, sibling identity, Play, Simulate and Close Prefab exclusions\n";
    int attempts = 0;
    const int beforeReview = saves;
    guard.Request(OperationIntent::Export, inspect, [&] { return ++attempts == 2; });
    Check(!guard.Resolve(GuardChoice::SaveAndContinue, save) && guard.Pending() && !docs[0].Dirty &&
          guard.Resolve(GuardChoice::SaveAndContinue, save) && saves == beforeReview + 1 &&
          attempts == 2 && guard.Results().size() == 1 && guard.Results().front().Outcome == SaveOutcome::Saved,
          "Retry lost the export review signal or saved a clean scene again");
    std::cout << "PASS failed continuation retry preserved export review without rewriting the scene\n";
    const SceneTarget target{90, 123};
    Check(target.Matches(90, 123) && !target.Matches(91, 123) && !target.Matches(90, 124) &&
              !SceneTarget{}.Matches(0, 0),
          "Assignment target ignored scene/entity identity");
    EditorActionState state{EditorMode::Edit, false, true, true};
    for (auto actionType :
         {EditorAction::EditScene, EditorAction::EditAsset, EditorAction::SaveScene,
          EditorAction::SaveAsset, EditorAction::StartTool, EditorAction::Play, EditorAction::Simulate})
        Check(bool(EditorActionAvailability(state, actionType)), "Edit action unexpectedly unavailable");
    state.ToolBusy = true;
    for (auto actionType :
         {EditorAction::EditScene, EditorAction::EditAsset, EditorAction::SaveScene,
          EditorAction::SaveAsset, EditorAction::StartTool, EditorAction::CreateProject,
          EditorAction::ReplaceProject, EditorAction::ReplaceScene, EditorAction::ReloadScripts,
          EditorAction::Play, EditorAction::Simulate})
        Check(!EditorActionAvailability(state, actionType),
              "Tool job left mutation/lifecycle action available");
    for (auto actionType : {EditorAction::Browse, EditorAction::Preview, EditorAction::OpenAsset})
        Check(bool(EditorActionAvailability(state, actionType)),
              "Tool job blocked safe browsing/preview");
    state.ToolBusy = false;
    for (auto mode : {EditorMode::Play, EditorMode::Simulate})
    {
        state.Mode = mode;
        for (auto actionType : {EditorAction::EditScene, EditorAction::EditAsset,
                                EditorAction::SaveAsset, EditorAction::StartTool})
            Check(!EditorActionAvailability(state, actionType),
                  "Runtime left authored mutations available");
        Check(bool(EditorActionAvailability(state, EditorAction::SaveScene)) &&
                  bool(EditorActionAvailability(state, EditorAction::RuntimeControl)),
              "Runtime blocked retained scene save/Stop");
    }
    state.Mode = EditorMode::Edit;
    state.GuardPending = true;
    Check(!EditorActionAvailability(state, EditorAction::EditScene) &&
              !EditorActionAvailability(state, EditorAction::EditAsset),
          "Pending guard allowed draft mutations");
    std::cout
        << "PASS: document scopes, Use Saved retention, cancel/rejected Open, partial/failed/cancelled "
           "Save All, retries, identity checks, close discard and shared action availability\n";
}
} // namespace Hazel
