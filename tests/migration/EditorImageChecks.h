// Platformer, one admitted host. Substitute only the subprocess transport.
// The real modal, importer, result handling and preview service run here.
std::string m_AtlasBytes, m_SeparateBytes;
int m_ImageContinuations = 0;
void CheckImageDrafts()
{
    // Change two different live documents at their own publication boundaries.
    auto& panel = *m_Editor.m_Authoring;
    auto& guard = panel.m_Documents;
    const auto assets = Project::GetActive()->GetAssets();
    const auto root = assets->Root();
    const auto prefab = root / "Prefabs/Probe.hprefab";
    FileSystem::WriteNewFile(prefab, Read(root / "Prefabs/Player.hprefab"));
    panel.SelectAsset(prefab);
    Check(panel.m_PrefabScene && panel.m_PrefabFile.Path()==prefab, "Missing prefab probe");
    SpriteSheetDocument(assets).Create("Art/Tiles.png", "Art/Reviewed.hsprites");
    const auto sheet = root / "Art/Reviewed.hsprites";
    Check(panel.m_Sprites.Open(sheet), panel.m_Sprites.m_Error);
    auto& document = *panel.m_Sprites.m_Document;
    auto& tag = Prefab::GetEntity(panel.m_PrefabScene).GetComponent<TagComponent>().Tag;
    tag = "Submitted";
    document.SelectTexture("Art/Grey.png");
    panel.Guard(OperationIntent::CloseEditor, [this] { ++m_ImageContinuations; return true; });
    Check(guard.Pending() && guard.Affected().size()==2, "Expected prefab and sheet together");
    int writes = 0;
    bool continued = false;
    {
        OperationProgress::Scope later([&](const std::string& step, size_t, size_t) {
            if (step != "Verifying published document") return;
            if (++writes == 1) tag = "Later";
            else document.SelectTexture("Art/Yellow.png");
        });
        continued = ResolveSaveAndContinue();
    }
    const auto first = Prefab::Load(root, "Prefabs/Probe.hprefab", true);
    const auto published = ReadSpriteSheet(sheet).Texture;
    Check(writes==2 && Prefab::GetEntity(first).GetName()=="Submitted" && tag=="Later" &&
          published=="Art/Grey.png" && document.Draft().Texture=="Art/Yellow.png",
          "Failed to isolate submitted bytes from later edits");
    const bool dirty = panel.m_PrefabHistory.Dirty(SceneSerializer(panel.m_PrefabScene).CaptureAuthoredState());
    std::cout << "IMAGES submitted=Submitted,Grey live=Later,Yellow prefabDirty=" << dirty
              << " sheetDirty=" << document.Dirty() << " continued=" << continued
              << " calls=" << m_ImageContinuations << std::endl;
    Check(!continued && !m_ImageContinuations && dirty && document.Dirty() && guard.Pending() &&
          guard.Affected().size()==2, "Close authorized over a later prefab or sheet edit");
    guard.Resolve(GuardChoice::Cancel);
}

void ImageImportWorkflow()
{
    auto& panel = *m_Editor.m_Authoring;
    auto& sprites = panel.m_Sprites;
    const auto assets = Project::GetActive()->GetAssets();
    const auto art = assets->Root() / "Art";
    Check(++m_Frame < 300 && EditorGraphicsValid(), "Image workflow stalled or lost the device");
    auto click = [&](const char* text) {
        auto* modal = ImGui::FindWindowByName("Import project texture");
        Check(modal && modal->WasActive && ActivateWorkflowItem(modal, modal->GetID(text)), text);
    };
    if (m_Frame == 4)
    {
        CheckImageDrafts();
        m_AtlasBytes = Read(art / "Tiles.png");
        m_SeparateBytes = Read(art / "Yellow.png");
        sprites.ImportImage = [this](const auto& source, const auto& destination,
                                     const std::string& expected, const std::string& reviewed) {
            auto& report = m_Editor.m_Authoring->m_Report;
            report = {};
            report.Request.Completion = ToolCompletion::PublishTexture;
            report.Request.Artifact = Project::GetAssetDirectory() / destination;
            report.Request.Label = "Image check";
            try
            {
                ProjectAssets tool(Project::GetAssetDirectory());
                tool.ImportTexture(source, destination, expected, reviewed);
                report.Success = true;
                report.Outcome = ToolOutcome::Succeeded;
            }
            catch (const std::exception& error) { report.Output = error.what(); }
            return true;
        };
        sprites.BeginImport({}, false, "Art/Yellow.png", art / "Tiles.png");
    }
    if (m_Frame == 8) click("Reimport image");
    if (m_Frame == 11)
    {
        Check(!sprites.m_ImagePending && sprites.Dirty() && sprites.m_Error.find("Reviewed.hsprites") != std::string::npos,
              "Unpublished sheet binding was ignored");
        click("Cancel import");
    }
    if (m_Frame == 14)
    {
        Check(!sprites.m_Import && sprites.UndoRedo(false) && !sprites.Dirty(), "Cancel lost draft undo");
        Check(sprites.UndoRedo(true) && sprites.Dirty(), "Redo lost later texture binding");
        panel.Guard(OperationIntent::CloseEditor, [this] { ++m_ImageContinuations; return true; });
        Check(panel.m_Documents.Pending() && ResolveSaveAndContinue() && m_ImageContinuations == 1 &&
              !sprites.Dirty() && ReadSpriteSheet(art / "Reviewed.hsprites").Texture=="Art/Yellow.png",
              "Retry did not save the later binding and continue once");
        const auto prefab = Prefab::Load(assets->Root(), "Prefabs/Probe.hprefab", true);
        Check(Prefab::GetEntity(prefab).GetName()=="Later", "Lost later prefab edit on retry");
        Check(sprites.Open(art / "Tiles.hsprites"), sprites.m_Error);
        std::cout << "PASS late prefab and sheet, guarded reimport, undo, redo, retry and reopen" << std::endl;
        sprites.BeginImport({}, false, "Art/Tiles.png", art / "Yellow.png");
    }
    if (m_Frame == 18) click("Reimport image");
    if (m_Frame == 21)
    {
        Check(sprites.m_ImagePending && !panel.m_Report.Success, "Accepted incompatible project texture");
        panel.ApplyToolResult();
        Check(sprites.m_Error.find("Tiles.hsprites") != std::string::npos &&
              sprites.m_Error.find("1320 x 792") != std::string::npos &&
              sprites.m_Error.find("384 x 128") != std::string::npos, sprites.m_Error);
        std::cout << sprites.m_Error << std::endl;
    }
    if (m_Frame == 24) click("Import separately");
    if (m_Frame == 27)
    {
        Check(sprites.m_ReplaceHash.empty() && !sprites.m_SourceHash.empty() &&
              sprites.m_ImportDestination == "Art/Yellow-copy.png", "Separate import lost source review");
        click("Import and Open");
    }
    if (m_Frame == 30)
    {
        Check(sprites.m_ImagePending && panel.m_Report.Success, panel.m_Report.Output);
        panel.ApplyToolResult();
    }
    if (m_Frame < 34) return;
    if (m_Frame == 34)
    {
        Check(Read(art / "Tiles.png") == m_AtlasBytes, "Separate import replaced the atlas");
        Check(Read(art / "Yellow-copy.png") == m_SeparateBytes, "Wrong separate import bytes");
    }
    auto preview = MaterialPreview::Request(assets, "Art/Yellow.png", 3);
    if (!preview.Image.Handle) { Check(preview.Status == "Loading", preview.Status); return; }
    if (!m_ImportPhase)
    {
        Check(!sprites.m_Import, "Separate import did not finish");
        m_BrowserImage = preview.Image;
        sprites.BeginImport({}, false, "Art/Yellow.png", art / "Grey.png");
        m_ImportPhase = m_Frame + 4;
    }
    if (m_Frame == m_ImportPhase) click("Reimport image");
    if (m_Frame == m_ImportPhase + 3)
    {
        Check(sprites.m_ImagePending && panel.m_Report.Success, panel.m_Report.Output);
        panel.ApplyToolResult();
    }
    if (m_Frame > m_ImportPhase + 5 && !m_Done)
    {
        Check(!sprites.m_Import && preview.Image.Handle != m_BrowserImage.Handle &&
              Read(art / "Yellow.png") == Read(art / "Grey.png"), "Reimport retained stale thumbnail");
        Check(Read(art / "Tiles.png") == m_AtlasBytes && Read(art / "Yellow-copy.png") == m_SeparateBytes,
              "Later replacement changed the separate import");
        Check(sprites.Open(art / "Tiles.hsprites") && sprites.m_Document->Draft().Region(0x100).Rect.X == 2,
              "Reopen lost sprite identity");
        std::cout << "PASS image modal, draft/undo, refusal, separate import, refresh and reopen" << std::endl;
        m_Done = true;
        Application::Get().GetWindow().RequestClose();
    }
}
