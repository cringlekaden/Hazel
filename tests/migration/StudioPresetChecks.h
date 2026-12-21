// Included in EditorWorkflowSmoke. Use a fresh profile separate from the active editor.
void StudioPresetChecks() {
    namespace fs=std::filesystem;
    using Action=RenderStudio::PresetEdit;
    const auto folder=m_Directory/("preset-test-"+std::to_string(uint64_t(UUID())));
    Check(fs::create_directory(folder),"Cannot create preset test directory");
    const auto file=folder/"studio-presets.yaml";
    auto refuse=[&](RenderStudio& studio,Action action) {
        const auto before=Read(file);
        bool refused=false;
        try { studio.EditPreset(action); }
        catch (const std::exception&) { refused=true; }
        Check(refused && Read(file)==before,"Invalid preset edit changed saved bytes");
    };
    RenderStudio first;
    first.LoadPresets(file);
    Check(first.m_PresetError.empty() && !fs::exists(file),"Empty profile created preset data");
    const std::string name=u8"Épreuve 1";
    first.m_NewPreset=name;
    first.m_Width="641"; first.m_Height="289"; first.m_Samples="3";
    first.m_Draft.Depth=4; first.m_Seed="811";
    first.EditPreset(Action::Save);
    first.m_Width="1920";
    refuse(first,Action::Save);
    first.m_Width="0";
    refuse(first,Action::Update);
    RenderStudio second;
    second.LoadPresets(file);
    Check(second.m_Presets.size()==1 && second.m_Preset.empty() && second.m_Width=="1920",
          "Preset reload changed the draft or lost an entry");
    second.m_Camera=72; second.m_FollowActive=true;
    second.m_Name="Unsaved"; second.m_Folder="Private"; second.m_Format=2;
    second.m_UseView=true; second.m_Result.Stops=-1;
    second.ApplyPreset(name);
    Check(second.m_Width=="641" && second.m_Height=="289" && second.m_Samples=="3" &&
          second.m_Seed=="811" && second.m_Draft.Depth==4 && second.m_Resolution==4 && second.m_Quality==4,
          "Custom preset did not restore exact fields");
    Check(second.m_Camera==72 && second.m_FollowActive && second.m_Name=="Unsaved" &&
          second.m_Folder=="Private" && second.m_Format==2 && second.m_UseView && second.m_Result.Stops==-1 &&
          Read(file).find("Private")==std::string::npos,"Preset captured or replaced shot-specific data");
    second.m_Width="3840"; second.m_Height="2160"; second.m_Samples="256";
    second.m_Seed="4294967295"; second.m_Draft.Depth=0;
    second.EditPreset(Action::Update);
    refuse(first,Action::Delete);
    first.LoadPresets(file);
    first.ApplyPreset(name);
    Check(first.m_Resolution==2 && first.m_Quality==2 && first.m_Seed=="4294967295" && first.m_Draft.Depth==0,
          "Updated preset lost fixed menus, large seed or zero depth");
    first.EditPreset(Action::Delete);
    second.LoadPresets(file);
    Check(second.m_PresetError.empty() && second.m_Presets.empty() && first.m_Width=="3840",
          "Delete lost the draft or failed to persist");
    for (auto text:{"Version: 0\nPresets: []","Version: 2\nPresets: []","Version: [",
                    "Version: 1\nPresets: [{Name: Bad, Width: 1, Height: 1, Samples: 0, Depth: 1, Seed: 1}]"}) {
        FileSystem::WriteFileAtomically(file,[&](auto& out){out<<text;});
        second.LoadPresets(file);
        Check(!second.m_PresetError.empty() && second.m_Presets.empty(),"Accepted invalid preset profile");
        second.m_NewPreset="New";
        refuse(second,Action::Save);
    }
    std::cout<<"PASS Studio preset round trip, apply, edit, stale writer, delete and invalid profile"<<std::endl;
}
