#include "EnvironmentPanel.h"
#include "UI/MaterialPreview.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Utils/PlatformUtils.h"
#include "UI/PropertyUI.h"
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
namespace Hazel
{
void EnvironmentPanel::Error(const std::exception &e)
{
    m_Error = e.what();
    if (ReportError)
        ReportError(m_Error);
}
void EnvironmentPanel::Close()
{
    m_Document.reset();
    m_Picker = {};
    m_StatusEpoch = 0;
    m_Open = m_Focused = m_Create = false;
    ++m_Identity;
    m_Error.clear();
    m_Status.clear();
    LastPreparation.clear();
    PreparationOperation=0;
    m_SourceImport.clear();
    m_SourceDestination.clear();
}
bool EnvironmentPanel::Create(const std::filesystem::path &ref, const EnvironmentDefinition &value)
{
    if (!CanEdit())
        return false;
    try
    {
        auto candidate = CreateScope<EnvironmentDocument>(m_Assets);
        candidate->Create(ref, value);
        m_Document = std::move(candidate);
        LastPreparation.clear();
        PreparationOperation=0;
        m_Open = true;
        m_Create = false;
        m_Picker = {};
        m_StatusEpoch = 0;
        ++m_Identity;
        m_Error.clear();
        if (AssetsChanged)
            AssetsChanged();
        return true;
    }
    catch (const std::exception &e)
    {
        Error(e);
        return false;
    }
}
bool EnvironmentPanel::Open(const std::filesystem::path &file)
{
    try
    {
        auto candidate = CreateScope<EnvironmentDocument>(m_Assets);
        candidate->Open(file.is_absolute() ? Project::MakeAssetReference(m_Assets->Root(), file)
                                           : file);
        m_Document = std::move(candidate);
        LastPreparation.clear();
        PreparationOperation=0;
        m_Open = true;
        m_Picker = {};
        m_StatusEpoch = 0;
        ++m_Identity;
        m_Error.clear();
        return true;
    }
    catch (const std::exception &e)
    {
        Error(e);
        return false;
    }
}
void EnvironmentPanel::BeginCreate(const std::filesystem::path &folder, bool duplicate,
                                   const std::filesystem::path &image, bool importing)
{
    if (!CanEdit())
        return;
    m_CreateValues = duplicate && m_Document && !m_Document->Draft().SceneCapture ?
        m_Document->Draft() : EnvironmentDefinition{};
    m_Importing = importing || !image.empty();
    if (m_Importing) m_CreateValues.Profile = EnvironmentProfile::Preview();
    if (duplicate)
        m_CreateValues.Name += " copy";
    if (!image.empty())
    {
        m_CreateValues.Image = image;
        m_CreateValues.Name = image.stem().u8string();
    }
    m_Picker = {};
    m_SourceImport.clear();
    m_SourceDestination.clear();
    m_Destination =
        (folder / (duplicate ? "EnvironmentCopy.henv" : "NewEnvironment.henv")).generic_u8string();
    if (!image.empty())
        m_Destination = (folder / image.filename()).replace_extension(".henv").generic_u8string();
    m_Create = true;
    m_Error.clear();
}
void EnvironmentPanel::BeginExternalImport(const std::filesystem::path& folder,const std::filesystem::path& source)
{
    BeginCreate(folder,false,{},true);
    MaterialPreview::SelectSource(m_Assets,source);
    m_SourceImport = source.generic_u8string();
    m_SourceDestination = (folder/source.filename()).generic_u8string();
    m_CreateValues.Name=source.stem().u8string();
    m_Destination=(folder/source.filename()).replace_extension(".henv").generic_u8string();
}
bool EnvironmentPanel::Save()
{
    if (!CanEdit() || !m_Document)
        return false;
    try
    {
        m_Document->Save();
        m_Error.clear();
        if (AssetsChanged)
            AssetsChanged();
        return true;
    }
    catch (const std::exception &e)
    {
        Error(e);
        return false;
    }
}
bool EnvironmentPanel::UndoRedo(bool redo)
{
    if (!CanEdit() || !m_Document)
        return false;
    try
    {
        if (redo)
            m_Document->Redo();
        else
            m_Document->Undo();
        m_Error.clear();
        m_StatusEpoch = 0;
        return true;
    }
    catch (const std::exception &e)
    {
        Error(e);
        return false;
    }
}
void EnvironmentPanel::Inspect()
{
    m_StatusEpoch = m_Assets->Epoch();
    m_Status.clear();
    if (!m_Document)
        return;
    auto resolution = m_Assets->Environment(m_Document->Reference());
    if (resolution.Accepted)
    {
        auto &e = *resolution.Accepted;
        m_Status = "Accepted " + AssetKey(e.Generation) + " / " + e.Identity + "\nBackground " +
                   std::to_string(e.Background.Side) + "; irradiance " +
                   std::to_string(e.Irradiance.Side) + "; specular " +
                   std::to_string(e.Specular.Side) + " / " +
                   std::to_string(e.Specular.Mips.size()) + " explicit mips; LUT " +
                   std::to_string(e.BRDF.Side) + "\nLUT identity " + e.LUTIdentity + "\n" +
                   std::to_string(e.Seconds) + " s; peak resident " + std::to_string(e.PeakBytes) +
                   " bytes\nRGB32F cubes / RG32F LUT; " + e.Producer + "\nPreparation " + e.PreparationRecipe;
        if (e.PreparationRecipe != EnvironmentPreparationRecipe)
            m_Status += "\nEarlier quality revision: retained compatible evidence. Prepare publishes the current recipe.";
    }
    if (!resolution.Error.empty())
        m_Status += "\nPreparation required: " + resolution.Error;
    if (resolution.Accepted)
        try
        {
            const auto &d = m_Document->Draft();
            auto source = ReadAssetBytes(Project::ResolveOwnedAsset(m_Assets->Root(), d.Image),
                                         64 * 1024 * 1024);
            if (AssetHash(source) != resolution.Accepted->SourceHash)
                m_Status += "\nSTALE SOURCE: producer bytes changed. Prepare to accept a replacement; "
                            "accepted generation remains available.";
        }
        catch (const std::exception &e)
        {
            m_Status += "\nProducer input unavailable: " + std::string(e.what()) +
                        ". Accepted resources run without it.";
        }
}
namespace
{
void Resolution(const char *key, const char *label, uint32_t &value, unsigned maximum)
{
    PropertyUI::Row row(key, label);
    if (ImGui::BeginCombo("##value", std::to_string(value).c_str()))
    {
        for (unsigned n = 4; n <= maximum; n *= 2)
            if (ImGui::Selectable(std::to_string(n).c_str(), n == value))
                value = n;
        ImGui::EndCombo();
    }
}
} // namespace
void EnvironmentPanel::Properties()
{
    auto value = m_Document->Draft();
    PropertyUI::EditActivity activity;
    PropertyUI::ActivityScope scope(activity);
    PropertyUI::Text("name", "Name", value.Name);
    ImGui::SeparatorText("Image source");
    if (value.SceneCapture)
    {
        PropertyUI::ReadOnly("source", "Captured FP32 cube", value.Image.generic_u8string().c_str());
        ImGui::TextWrapped("Bake the probe again from its scene Inspector to update the capture.");
    }
    else
    {
        AssetPicker("source", "HDR source", value.Image, ".hdr", m_Assets, m_Picker);
        ImGui::TextWrapped("Linear Rec.709 / D65 Radiance HDR, top-down equirectangular rows.");
    }
    if (!value.SceneCapture && ImGui::TreeNode("Preparation quality"))
    {
        {
            PropertyUI::Row row("quality", "Quality");
            const EnvironmentProfile profiles[]={EnvironmentProfile::Preview(),EnvironmentProfile::Production(),EnvironmentProfile::High()};
            const char *labels[]={"Preview", "Production", "High"};
            const char *current="Custom";
            for(unsigned i=0;i<3;++i)if(value.Profile==profiles[i])current=labels[i];
            if(ImGui::BeginCombo("##value",current)) {
                for(unsigned i=0;i<3;++i)if(ImGui::Selectable(labels[i],value.Profile==profiles[i]))value.Profile=profiles[i];
                ImGui::EndCombo();
            }
        }
        Resolution("background", "Background face", value.Profile.Background, 512);
        Resolution("specular", "Specular face", value.Profile.Specular, 512);
        Resolution("irradiance", "Irradiance face", value.Profile.Irradiance, 64);
        {
            PropertyUI::Row row("samples", "Base MIS samples");
            if (ImGui::BeginCombo("##value", std::to_string(value.Profile.Samples).c_str()))
            {
                for (unsigned n = 64; n <= 65536; n *= 2)
                    if (ImGui::Selectable(std::to_string(n).c_str(), n == value.Profile.Samples))
                        value.Profile.Samples = n;
                ImGui::EndCombo();
            }
        }
        ImGui::TextWrapped(
            "Radiance + GGX proposals; sample budget doubles per roughness level up to 65536. "
            "Diffuse uses at least 16384 proposals. Explicit mips end at 4x4; shared LUT uses 4096 samples. Changes require "
            "Prepare. Yaw, gain and exposure belong to Scene Settings.");
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Provenance"))
    {
        PropertyUI::Text("notice", "Source attribution", value.Notice);
        ImGui::TreePop();
    }
    try
    {
        // AssetPicker/combos also participate even if a custom row has no gesture.
        if (!(value == m_Document->Draft()))
            m_Document->Preview(std::move(value));
        if (m_Document->Active() && (activity.Committed || !ImGui::IsAnyItemActive()))
            m_Document->Finish();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            m_Document->Finish(true);
    }
    catch (const std::exception &e)
    {
        Error(e);
    }
}
void EnvironmentPanel::Render(bool editable)
{
    if (m_Create)
    {
        ImGui::OpenPopup("Create environment");
        m_Create = false;
    }
    ImGui::SetNextWindowSizeConstraints({480, 0}, {FLT_MAX, FLT_MAX});
    if (ImGui::BeginPopupModal("Create environment", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::BeginDisabled(!editable);
        PropertyUI::Text("destination", "Project .henv", m_Destination);
        PropertyUI::Text("name", "Name", m_CreateValues.Name);
        AssetPicker("source", "HDR source", m_CreateValues.Image, ".hdr", m_Assets, m_Picker);
        if (ImGui::Button("Choose HDR file..."))
        {
            auto file = FileDialogs::OpenFile("Radiance HDR (*.hdr)\0*.hdr\0");
            if (!file.empty())
            {
                auto reference=Project::MakeAssetReference(m_Assets->Root(),std::filesystem::u8path(file));
                if (!reference.is_absolute())
                {
                    m_SourceImport.clear();
                    m_CreateValues.Image=reference;
                }
                else
                {
                    MaterialPreview::SelectSource(m_Assets,std::filesystem::u8path(file));
                    m_SourceImport = file;
                }
                if (m_Importing)
                {
                    m_CreateValues.Name=reference.stem().u8string();
                    auto folder=std::filesystem::u8path(m_Destination).parent_path();
                    m_Destination=(folder/reference.filename()).replace_extension(".henv").generic_u8string();
                }
                m_SourceDestination = (std::filesystem::u8path(m_Destination).parent_path() /
                                       std::filesystem::u8path(file).filename())
                                          .generic_u8string();
            }
        }
        if (!m_SourceImport.empty())
        {
            MaterialPreview::SourceReview(m_Assets,std::filesystem::u8path(m_SourceImport));
            PropertyUI::ReadOnly("import-source", "Source file", m_SourceImport.c_str());
            PropertyUI::Text("import-target", "New asset .hdr", m_SourceDestination);
        }
        const bool import = m_Importing || !m_SourceImport.empty();
        if (import && !m_CreateValues.Image.empty())
        {
            MaterialPreview::Panorama(m_Assets,m_CreateValues.Image);
            ImGui::TextWrapped("Import creates an environment and prepares lighting. You can apply it to the scene once preparation finishes.");
        }
        if (ImGui::Button(import ? "Import environment" : "Create"))
        {
            auto path = std::filesystem::u8path(m_Destination);
            auto value = m_CreateValues;
            const auto input=std::filesystem::u8path(m_SourceImport);
            const auto target=std::filesystem::u8path(m_SourceDestination);
            auto action = [this, path, value, import, input, target]() mutable {
                if (!input.empty())
                {
                    try
                    {
                        AssetPath(path,".henv");
                        AssetPath(target,".hdr");
                        value.Image=target;
                        value.Validate();
                        const auto output=Project::ResolveOwnedAsset(m_Assets->Root(),target);
                        auto bytes=ReadAssetBytes(input,64*1024*1024);
                        (void)DecodeRadianceHDR(bytes);
                        if (std::filesystem::exists(output))
                        {
                            if (ReadAssetBytes(output,64*1024*1024)!=bytes)
                                throw std::runtime_error("An image already uses this path. Choose another HDR destination.");
                        }
                        else
                        {
                            std::filesystem::create_directories(output.parent_path());
                            FileSystem::WriteFileAtomically(output,[&](auto& out){out.write(bytes.data(),bytes.size());},WriteMode::CreateNew);
                        }
                        m_CreateValues.Image=target;
                    }
                    catch (const std::exception& e) { Error(e); m_Create=true; return false; }
                }
                if (import)
                {
                    try
                    {
                        auto destination = Project::ResolveOwnedAsset(m_Assets->Root(),path);
                        if (std::filesystem::is_regular_file(destination))
                        {
                            if (!(ReadEnvironment(destination) == value))
                                throw std::runtime_error("Destination already exists with different settings. Choose a new project path.");
                            if (!Open(destination)) { m_Create = true; return false; }
                            if (Prepare) Prepare(path);
                            return true;
                        }
                    }
                    catch (const std::exception& e) { Error(e); m_Create = true; return false; }
                }
                if (!Create(path, value)) { m_Create = true; return false; }
                if (import && Prepare) Prepare(path);
                return true;
            };
            if (ReplaceDocument)
                ReplaceDocument(action);
            else
                action();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
            ImGui::CloseCurrentPopup();
        PropertyUI::Validation(m_Error.c_str());
        ImGui::EndPopup();
    }
    m_Focused = false;
    if (!m_Open || !m_Document)
        return;
    bool visible = true;
    auto title = std::string("Environment: ") + Name() + (Dirty() ? " *" : "") + "###Environment";
    ImGui::SetNextWindowSize({580, 600}, ImGuiCond_FirstUseEver);
    bool contents = ImGui::Begin(title.c_str(), &visible);
    m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!visible)
    {
        ImGui::End();
        if (RequestClose)
            RequestClose();
        return;
    }
    if (contents)
    {
        const bool busy = Busy && Busy();
        const bool ready = bool(m_Assets->Environment(m_Document->Reference()).Accepted);
        ImGui::TextUnformatted(m_Document->Draft().Name.c_str());
        if (!m_Document->Draft().SceneCapture && !m_Document->Draft().Image.empty())
            MaterialPreview::Panorama(m_Assets,ready && !Dirty() ? m_Document->Reference() : m_Document->Draft().Image);
        if (busy)
        {
            if (OperationStatus) ImGui::TextWrapped("%s",OperationStatus().c_str());
            if (ImGui::Button("Cancel preparation") && Cancel) Cancel();
            ImGui::SameLine();
            if (OpenOperation && ImGui::SmallButton("Show operation in Console")) OpenOperation();
        }
        else if (!LastPreparation.empty())
        {
            ImGui::TextColored({1,.76f,.35f,1},"%s",LastPreparation.c_str());
            if (ready) ImGui::TextWrapped("The last published lighting is available.");
            if (OpenOperation && ImGui::SmallButton("Show operation in Console")) OpenOperation();
        }
        ImGui::BeginDisabled(!editable || (GuardPending && GuardPending()) || busy);
        if (ready && Apply)
        {
            ImGui::Checkbox("Use as sky",&m_UseSky);
            ImGui::SameLine();
            ImGui::Checkbox("Use for lighting",&m_UseLighting);
            if (DaylightLinked && DaylightLinked())
                ImGui::TextWrapped("Applying switches to Independent HDRI and restores the authored light. Undo restores daylight.");
            ImGui::BeginDisabled((!m_UseSky && !m_UseLighting) || Dirty());
            if (PropertyUI::PrimaryButton("Apply to scene"))
                Apply(m_Document->Reference(),m_UseSky,m_UseLighting);
            ImGui::EndDisabled();
        }
        else if (!busy) ImGui::TextUnformatted("Lighting needs preparation");
        ImGui::BeginDisabled(Dirty());
        if (ImGui::Button(LastPreparation.empty() ? "Prepare lighting" : "Retry preparation") && Prepare)
            Prepare(m_Document->Reference());
        ImGui::EndDisabled();
        if (!m_Document->Draft().SceneCapture && !(m_Document->Draft().Profile==EnvironmentProfile::Preview()))
        {
            if (ImGui::Button("Prepare a preview-quality copy..."))
            {
                const auto ref=m_Document->Reference();
                BeginCreate(ref.parent_path(),true);
                m_CreateValues.Profile=EnvironmentProfile::Preview();
                m_CreateValues.Name=m_Document->Draft().Name+" Preview";
                m_Destination=(ref.parent_path()/(ref.stem().u8string()+" Preview.henv")).generic_u8string();
                m_Importing=true;
            }
        }
        if (Dirty()) ImGui::TextDisabled("Save source/settings before Prepare.");
        ImGui::Separator();
        if (ImGui::Button("Save"))
            Save();
        ImGui::SameLine();
        if (ImGui::Button("Reopen / discard") && ReplaceDocument)
        {
            auto path = m_Document->File().Path();
            ReplaceDocument([this, path] { return Open(path); });
        }
        ImGui::SameLine();
        if (ImGui::Button("Duplicate..."))
            BeginCreate(m_Document->Reference().parent_path(), true);
        ImGui::BeginDisabled(!CanUndo());
        if (ImGui::Button("Undo"))
            UndoRedo(false);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!CanRedo());
        if (ImGui::Button("Redo"))
            UndoRedo(true);
        ImGui::EndDisabled();
        Properties();
        if (ImGui::TreeNode("Preparation details"))
        {
            if (ImGui::Button("Refresh status"))
            {
                m_Assets->Reload(m_Document->Reference());
                Inspect();
            }
            if (m_StatusEpoch != m_Assets->Epoch() || m_Status.empty()) Inspect();
            ImGui::TextWrapped("%s",m_Status.c_str());
            ImGui::TreePop();
        }
        ImGui::EndDisabled();
        PropertyUI::Validation(m_Error.c_str());
    }
    ImGui::End();
}
} // namespace Hazel
