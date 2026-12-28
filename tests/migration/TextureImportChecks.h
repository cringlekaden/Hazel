// Run in a separate asset root. No sheet is loaded into the importing service.
static void TextureImportChecks(const std::filesystem::path& root)
{
    namespace fs = std::filesystem;
    fs::create_directories(root / "Art");
    const auto target = root / "Art/tiles.tga";
    const auto source = root / "source.tga";
    const auto first = root / "first.hsprites", other = root / "Art/other.hsprites";
    Image(target);
    const auto original = Read(target);
    auto smaller = original, replacement = original;
    smaller[12] = 2;
    smaller.resize(18 + 2 * 4 * 4);
    replacement[18] = 37;
    auto write = [](const fs::path& path, const std::string& data) {
        FileSystem::WriteFileAtomically(path, [&](auto& out) { out << data; });
    };
    SpriteSheetDefinition sheet;
    sheet.Texture = "Art/tiles.tga";
    sheet.Sampling.Width = sheet.Sampling.Height = 4;
    sheet.Regions = {{7, "Corner", {2, 2, 2, 2}}};
    const auto saved = WriteSpriteSheetText(sheet);
    sheet.Texture = fs::exists(root / "art/TILES.tga") ? "art/TILES.tga" : "Art/./tiles.tga";
    const auto alias = WriteSpriteSheetText(sheet);
    write(first, saved);
    write(other, alias);
    ProjectAssets assets(root);
    const auto epoch = assets.Epoch();
    auto publish = [&] { assets.ImportTexture(source, "Art/tiles.tga", AssetHash(original)); };
    auto intact = [&] {
        Check(Read(target) == original && Read(first) == saved && assets.Epoch() == epoch &&
              !fs::exists(root / "Art/tiles.tga.hazel-recovery"), "Rejected import mutated the atlas");
    };

    // A successful stb decode alone does not guarantee the final row exists.
    for (const auto& truncated : {original.substr(0, 18), original.substr(0, original.size() - 1)})
    {
        write(source, truncated);
        Reject(publish);
        intact();
    }
    const auto disguised = root.parent_path() / "binary.hsprites";
    write(disguised, original);
    Reject([&] { assets.ImportTexture(disguised, "first.hsprites", AssetHash(saved)); });
    fs::remove(disguised);
    intact();
    write(source, smaller);
    std::string reason;
    try { publish(); } catch (const std::exception& error) { reason = error.what(); }
    Check(reason.find("first.hsprites") != std::string::npos &&
          reason.find("Art/other.hsprites") != std::string::npos &&
          reason.find("2 x 4") != std::string::npos && reason.find("4 x 4") != std::string::npos &&
          Read(other) == alias, "Missing shared atlas diagnostic");
    intact();
    write(source, replacement);
    Reject([&] { assets.ImportTexture(source, "Art/tiles.tga", AssetHash(original), AssetHash(smaller)); });
    write(other, "SpriteSheet: {Version: 99}");
    Reject(publish);
    write(other, alias);
    intact();
    for (int mode = 0; mode != 4; ++mode)
    {
        bool staged = false;
        OperationProgress::Scope race([&](const std::string& step, size_t, size_t) {
            if (step != "Checking staged document") return;
            staged = true;
            if (mode == 0) fs::remove(other);
            if (mode == 1) write(other, alias + "\n# edited");
            if (mode == 2) write(root / "added.hsprites", alias);
            if (mode == 3) throw std::runtime_error("Cancelled");
        });
        Reject(publish);
        Check(staged, "Missed staged validation");
        intact();
        write(other, alias);
        fs::remove(root / "added.hsprites");
    }
    {
        OperationProgress::Scope change([&](const std::string& step, size_t, size_t) {
            if (step == "Publishing validated texture") write(source, smaller);
        });
        publish();
    }
    Check(Read(source) == smaller && Read(target) == replacement && Read(other) == alias &&
          Read(first) == saved && assets.Sheet("first.hsprites")->Region(7).Rect.X == 2 &&
          assets.Epoch() == epoch + 1, "Import reopened the source or rewrote a sheet");
    assets.ImportTexture(source, "free.tga");
    write(source, replacement);
    assets.ImportTexture(source, "free.tga", AssetHash(smaller));
    Check(Read(root / "free.tga") == replacement, "Unbound image resize rejected");
    {
        const auto before = assets.Epoch();
        bool superseded = false;
        OperationProgress::Scope race([&](const std::string& step, size_t, size_t) {
            if (step == "Verifying published document") write(target, smaller);
        });
        try { assets.ImportTexture(source, "Art/tiles.tga", AssetHash(replacement)); }
        catch (const PublicationError& error) { superseded = error.Reason == PublicationFailure::Superseded; }
        const auto recovery = root / "Art/tiles.tga.hazel-recovery";
        const auto previous = fs::exists(recovery / "previous") ? recovery / "previous" : recovery / "revision";
        Check(superseded && assets.Epoch() == before + 1 && Read(target) == smaller &&
              Read(previous) == replacement,
              "Lost superseding image, cached stale pixels or dropped recovery");
    }
    fs::remove_all(root);
    std::cout << "PASS: atlas aliases, staged sheet races, source snapshot, resize and supersession\n";
}
