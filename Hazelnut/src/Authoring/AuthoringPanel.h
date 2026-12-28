#pragma once
#include "EditorDocuments.h"
#include "Hazel/Project/Project.h"
#include "UI/AssetPicker.h"
#include "UI/UIBindingEditor.h"
#include "EditorPreferences.h"
#include "HazelSDK.h"
#include "Panels/SceneHierarchyPanel.h"
#include "Panels/SpriteSheetPanel.h"
#include "Panels/SpriteGraphPanel.h"
#include "Panels/SkeletalGraphPanel.h"
#include "Panels/FontFamilyPanel.h"
#include "Panels/UIStylePanel.h"
#include "Panels/MaterialPanel.h"
#include "Panels/EnvironmentPanel.h"
#include "ProjectTools.h"
#include "Panels/ConsolePanel.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/DocumentLoadReport.h"
#include "EditorState.h"
#include <deque>
#include <map>
#include <functional>
#include <optional>
#include <string_view>
#include <unordered_map>
namespace Hazel
{
class ReflectionProbeCapture;
class EditorLayer;
class Framebuffer;
class AuthoringPanel
{
    friend class EditorWorkflowSmoke;

  public:
    explicit AuthoringPanel(EditorLayer &editor);
    ~AuthoringPanel();
    void Menus();
    void Shortcuts();
    void RequestClose();
    void FileMenu();
    void ProjectLauncher();
    void Render();
    void DrawAnimationOverlay(glm::vec2 origin,glm::vec2 size);
    void Tick(double timestep = 0);
    void PollTools(); // Main thread, including minimized frames.
    enum class Issue { Daylight, Play, Simulation, Reload, Build, Export, SaveSelection, ExportPackage, Import };
    void Report(Issue issue, std::string title, std::string reason, uint64_t entity = 0,
                const std::string& component = {}, uint64_t operation = 0,
                const std::filesystem::path& import = {});
    void ResolveScriptFindings(const std::filesystem::path& module);
    void Resolve(Issue issue) { m_Problems.erase(issue); }
    void ShowConsole() { m_Console.Show(); }
    bool CapturingUIBinding() const {return m_UIBindings.Capturing();}
    void BindProject(const ProjectWorkspace* relocatedWorkspace = nullptr);
    void RequestAssetRelocation(const std::filesystem::path& from, const std::filesystem::path& to);
    void RememberProject();
    void ImportDroppedSource(const std::filesystem::path& source);
    void SelectAsset(const std::filesystem::path &path);
    void CreatePrefab(Entity entity);
    void InstantiatePrefab(const std::filesystem::path &path, bool useInspectorTransform = false);
    void OpenScript(const std::filesystem::path &path);
    void Guard(OperationIntent intent, std::function<bool()> operation);
    bool SaveActive(bool saveAs = false);
    void SaveAll();
    void ObserveSceneFocus();
    void Toolbar();
    void ViewportRendering();
    const char* EffectiveReconstruction() const;
    void Status();
    void Caption();
    enum class RuntimeAction { Play, Simulate, Stop, TogglePause, Step };
    ActionAvailability RuntimeAvailability(RuntimeAction action) const;
    bool InvokeRuntime(RuntimeAction action);
    ActionAvailability Availability(EditorAction action) const;
    bool Require(EditorAction action);
    void MarkSceneSaved();
    void ScenePublished(std::string authored, uint64_t revision);
    void SceneSaveConflict(bool differentTarget, const std::string& diagnostic);
    DocumentHistory &SceneHistory() { return m_SceneHistory; }
    void CancelEdits();
    void PrepareSave();
    bool UndoRedo(bool redo);
    void ReportOpen(const std::filesystem::path& path,const DocumentLoadReport& report);
    bool SpriteDirty() const { return m_Sprites.Dirty(); }
    void GuardPlay(bool simulate);
    void Startup(const std::vector<std::string>& arguments);
    void FlushWorkspace();
    void RestoreWorkspace(bool scene);
    void SceneOpened();
    const std::string& RenderingRestartReason() const;
    void ApplyRuntimeVSync();
    void RestoreEditorVSync();

private:
    void Preferences();
    // An unsuccessful candidate has its own operation, never the admitted scene's targets.
    struct OpenRecord {
        uint64_t Operation=0, Project=0, Scene=0;
        bool IsProject=false;
        std::filesystem::path Path;
        DocumentLoadReport Report;
        struct Target { uint64_t Lifetime=0, Component=0; bool Resolved=false; };
        std::vector<Target> Targets;
        size_t Resolved=0;
        bool Pending() const { return Resolved<Report.Problems.size(); }
    };
    uint64_t m_OpenSequence=0;
    OpenRecord m_AdmittedOpen, m_RejectedOpen;
    std::deque<std::string> m_OpenHistory;
    const OpenRecord* CurrentOpen(uint64_t operation) const;
    bool HasOpenProblems() const;
    bool CurrentTarget(uint64_t operation, size_t index) const;
    bool LocateOpen(uint64_t operation, size_t index);
    void OpenControls(const OpenRecord& record);
    void RecoveryControls(bool problems=false);
    void OpenHistory();
    void OpenSkeletalGraph(const std::filesystem::path& path);
    void ShowAnimationConflict(const PublicationError& error);
    void AnimationCopyControls();
    void SaveAnimationCopy(SkeletalGraphPanel::Member member, const std::filesystem::path& target);
    void SaveConflictControls();
    void SaveConflictCopy(const std::filesystem::path& target);
    void WorkspaceControls();
    void CaptureWorkspace();
    void ProjectSettings();
    void ProjectOptions();
    void OpenProjectSettings();
    void ApplicationSettings();
    void About();
    bool m_ShowAbout = false;
    Ref<Texture2D> m_Hero, m_Mark, m_Wordmark;
    ApplicationIdentity m_ApplicationDraft;
    AssetPickerState m_IconPicker, m_SplashPicker;
    struct ApplicationPreview {
        std::filesystem::path Root, Reference;
        uint64_t Epoch = 0;
        std::string Error;
        Ref<Texture2D> Image;
        void Load(const std::filesystem::path& root, const std::filesystem::path& reference,
                  bool icon, uint64_t epoch);
        void Draw(float width, float height, bool icon) const;
    };
    ApplicationPreview m_IconPreview, m_SplashPreview;
    bool ApplicationValid() const;
    static void DrawSceneReconstruction(ScenePresentation& settings);
    void SceneSettings();
    bool EditDaylight(ScenePresentation& settings);
    bool CreateSun();
    bool m_ArrangeDaylight=false;
    void EditPresentation(bool quick);
    void PublishPresentation(const ScenePresentation& settings, bool continuous = false);
    int m_SceneCategory = 0, m_ProjectCategory = 0;
    bool SaveNewSceneDefaults();
    void ProjectRendering();
    void EditorRendering();
    void CopyDeviceReport();
    bool SaveRenderingRequests(const RuntimeRendererRequests& requests);
    void NewProject();
    void ImportAssets();
    void StartProbeBake(Entity entity);
    void AdvanceProbeBake();
    void FinishProbeBake(bool prepared);
    void CancelProbeBake();
    std::string ProbeBakeStatus() const;
    void PrepareEnvironment(const std::filesystem::path &reference);
    void BeginImport(const std::filesystem::path& folder,const std::filesystem::path& source={});
    bool StartImport(bool reimport,const std::filesystem::path& manifest={},bool projectSource=false,
                     const std::filesystem::path& locatedSource={});
    void Scripts();
    struct CompilerLocation {
        std::string File;
        unsigned Line=0, Column=0;
        static CompilerLocation Parse(std::string_view message, std::string_view project = {});
        std::filesystem::path Read(const std::filesystem::path& assets, std::string& text) const;
    };
    std::string m_SourceLine;
    void Diagnostics();
    void Readiness();
    void DeviceDiagnostics();
    void ShowSetupOperation(SetupOperation operation);
    bool StartSetup(SetupOperation operation, std::string packageName = {}, std::filesystem::path destination = {},
                    ReviewAction review = ReviewAction::None);
    const ToolReport *SetupReport(SetupOperation operation) const;
    void RecoverSetup(uint64_t id);
    bool CreateProject(const std::string& name,const std::string& identifier,const std::filesystem::path& destination);
    void Export();
    void BuildContents();
    BuildSettings m_BuildSettings;
    void Prefabs();
    void PrefabPreview();
    bool ToolStatus(SetupOperation operation, bool showingAttemptedInputs = true);
    void RefreshProjectChoices();
    bool UseAutomatic(ToolRecovery recovery);
    void Notify(const std::string& message,spdlog::level::level_enum level = spdlog::level::info);
    std::string SceneText() const;
    std::vector<DocumentInfo> Documents() const;
    DocumentSaveResult SaveDocument(const DocumentInfo &document);
    void ClosePrefab();
    void DocumentGuard();
    void ApplyDocumentFocus();
    std::string ActiveName() const;
    SceneTarget AssignmentTarget() const;
    DocumentHistory *ActiveHistory();
    Ref<Scene> ActiveHistoryScene() const;
    struct HistoryRoute {
        uint64_t Identity=0;
        std::string Undo="Undo", Redo="Redo";
        const char* Reason=nullptr;
        bool CanUndo=false, CanRedo=false;
    };
    void SyncHistoryFocus();
    HistoryRoute CurrentHistory();
    void HistoryMenu();
    void HistoryFeedback(DocumentHistory &history);
    Entity ResolveTarget(SceneTarget target);
    EditorLayer &m_Editor;
    EditorPreferences m_Preferences, m_Draft;
    std::unique_ptr<EditorState> m_State;
    ProjectWorkspace m_Workspace;
    bool m_RestoreRelocatedAssets = false, m_RelocationNeedsReopen = false;
    std::filesystem::path m_WorkspaceProject;
    std::filesystem::path m_CreatedProject;
    UIBindingEditor m_UIBindings;
    RuntimeRendererRequests m_RenderingDraft;
    bool m_RenderingAuthored=false;
    mutable std::string m_RenderingRestart;
    std::string m_MissingProject, m_MissingScene, m_PreviousWorkspace;
    std::string m_PendingState, m_WrittenState, m_PersistenceError;
    double m_StateClock=0, m_StateChanged=0, m_StatePolled=0;
    bool m_StartupRestore=true, m_RestoreAssetsPending=false;
    int m_PreferenceCategory=0;
    std::string m_PreferenceSearch;
    std::deque<ToolReport> m_SetupHistory;
    uint64_t m_PinnedSetupOperation = 0;
    SetupOperation m_RepairInstructions = SetupOperation::None;
    bool m_ShowDiagnostics = false;
    struct ProbeBake
    {
        Ref<ReflectionProbeCapture> Capture;
        uint64_t Scene = 0, Entity = 0, Component = 0;
        glm::vec3 Position{0};
        unsigned Resolution = 0;
        std::filesystem::path Root, Reference, Previous;
    };
    Scope<ProbeBake> m_ProbeBake;
    ProjectTools m_Tools;
    ToolReport m_Report;
    // One latest attempt per independent operation. Never retain registry pointers,
    // runtime entities, review rows or log strings owned by the background worker.
    struct ProblemKey {
        Issue Kind;
        std::filesystem::path Import;
        ProblemKey(Issue kind, const std::filesystem::path& import = {}) : Kind(kind), Import(import) {}
        bool operator<(const ProblemKey& other) const {
            return Kind == other.Kind ? Import < other.Import : Kind < other.Kind;
        }
    };
    struct Problem {
        Issue Kind{};
        uint64_t Serial=0;
        std::string Title, Reason, Section;
        std::filesystem::path Import;
        uint64_t ImportID=0, Generation=0;
        uint64_t Project=0, Scene=0, EntityID=0, Lifetime=0, Structure=0, Epoch=0, Operation=0;
    };
    std::map<ProblemKey, Problem> m_Problems;
    uint64_t m_ProblemSequence=0;
    // A setup result owns only the issues present when the user submitted it.
    struct SetupAttempt {
        uint64_t Operation=0, ThroughSerial=0, Scene=0;
    } m_SetupAttempt;
    // ProjectTools has one native job. Consume its token even on cancellation.
    struct ImportAttempt {
        uint64_t Operation=0, Project=0, ID=0, Generation=0;
        std::filesystem::path Reference;
    } m_Reimport;
    bool OwnsReimport() const;
    bool FocusProperties(uint64_t entity, const std::string& section);
    bool m_ShowProblems=false, m_FocusProblems=false;
    void ShowProblems();
    bool Current(const Problem& problem) const;
    bool Locate(const Problem& problem);
    void DrawProblems();
    uint64_t m_PlayConflict = 0;
    void ContinuePlay(bool simulate);
    void ApplyToolResult();
    void UpdateToolProblems();
    bool RevealImport(const Problem& problem);
    ConsolePanel m_Console;
    uint64_t m_ProjectGeneration=0;
    EditorDocuments m_Documents;
    std::function<void()> m_QueuedDocumentAction;
    std::optional<EditorDocument> m_DocumentFocus;
    EditorDocument m_GuardFocus = EditorDocument::Scene;
    DocumentHistory m_SceneHistory, m_PrefabHistory;
    EditorDocument m_ActiveDocument = EditorDocument::Scene;
    bool m_PrefabFocused = false;
    bool m_ResolvingDocumentAction = false;
    std::string m_LastTitle;
    std::filesystem::path m_ProjectChoiceRoot;
    std::vector<std::string> m_SceneChoices, m_ModuleChoices;
    bool m_ProjectChoicesLoaded = false;
    std::unordered_map<std::string, bool> m_RecentAvailable;
    bool m_ExitAfterJob = false;
    std::string m_PreferenceRecovery, m_PrefabReference,
        m_ProjectName, m_ScriptProject, m_SaveNamespace;
    NewSceneDefaults m_SceneDefaultsDraft;
    std::vector<std::string> m_CollisionLayers;
    int m_NewStarter = 0;

    bool m_ShowSceneSettings=false, m_IdentifierEdited=false;
    std::string m_NewProjectError, m_NewProjectParent;
    std::string m_Name = "My Game", m_Identifier = "MyGame", m_Startup, m_AssetDirectory,
                m_Module;
    std::string m_ScriptName = "NewScript", m_Namespace = "Game",
                m_PrefabName = "Prefabs/NewPrefab.hprefab", m_ExportPath, m_PackageName = "Game";
    Ref<Scene> m_PrefabScene;
    Ref<Framebuffer> m_PrefabPreview, m_PrefabOutput;
    NavigationCamera m_PrefabCamera{45,1,.1f,10000};
    bool m_PrefabFit=true;
    FileDocument m_PrefabFile;
    bool m_ShowSaveConflict=false;
    std::string m_AnimationConflict, m_AnimationCopyStatus;
    bool m_DifferentSceneTarget=false;
    std::string m_SceneSaveDiagnostic;
    EditorDocument m_ConflictDocument=EditorDocument::Scene;
    uint64_t m_ConflictIdentity=0;
    uint64_t m_PrefabSourceID = 0, m_PrefabSourceScene = 0;
    SceneHierarchyPanel m_PrefabInspector;
    SpriteSheetPanel m_Sprites;
    SpriteGraphPanel m_SpriteGraph;
    SkeletalGraphPanel m_SkeletalGraph;
    FontFamilyPanel m_Fonts;
    UIStylePanel m_Styles;
    MaterialPanel m_Materials;
    EnvironmentPanel m_Environments;
    AssetPickerState m_EnvironmentPicker,m_DefaultEnvironmentPicker;
    std::string m_ImportSource,m_ImportDestination,m_ImportError;
    int m_ImportScene=-1;
    bool m_ShowImport=false,m_ShowMesh=false,m_ClipOnlyImport=false;
    std::filesystem::path m_MeshReference,m_MetadataReference,m_MetadataImport;
    std::optional<ImportManifest> m_Metadata;
    Ref<const MeshAsset> m_MetadataAccepted;
    std::string m_MetadataError;
    uint64_t m_MetadataEpoch=0;
    int m_MetadataMesh=0;
    TransformComponent m_InitialTransform;
    bool m_ShowPreferences = false, m_ShowProject = false, m_ShowNew = false, m_ShowScripts = false,
         m_ShowBuild = false, m_ShowExport = false, m_ShowPrefab = false, m_CreatePrefab = false;
};
} // namespace Hazel
