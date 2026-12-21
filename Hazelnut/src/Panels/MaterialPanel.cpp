#include "UI/MaterialPreview.h"
#include <imgui_internal.h>
#include "Hazel/ImGui/ImGuiLayer.h"
#include "MaterialPanel.h"
#include "UI/PropertyUI.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Renderer/Color.h"
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <limits>
namespace Hazel
{
void MaterialPanel::Error(const std::exception &e)
{
    m_Error = e.what();
    if (ReportError)
        ReportError(m_Error);
}
void MaterialPanel::Close()
{
    if (m_Document) MaterialPreview::ForgetDraft(m_Assets,m_Document->Reference());
    m_Document.reset();
    m_Pickers = {};
    m_Previews = {};
    m_Open = m_Focused = m_Create = false;
    ++m_Identity;
    m_Error.clear();
}
bool MaterialPanel::Create(const std::filesystem::path &ref, const MaterialDefinition &value)
{
    if (!CanEdit())
        return false;
    try
    {
        auto candidate = CreateScope<MaterialDocument>(m_Assets);
        candidate->Create(ref, value);
        if (m_Document) MaterialPreview::ForgetDraft(m_Assets,m_Document->Reference());
        m_Document = std::move(candidate);
        m_Open = true;
        m_Create = false;
        m_Pickers = {};
        m_Previews = {};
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
bool MaterialPanel::Open(const std::filesystem::path &file)
{
    try
    {
        auto candidate = CreateScope<MaterialDocument>(m_Assets);
        candidate->Open(file.is_absolute() ? Project::MakeAssetReference(m_Assets->Root(), file)
                                           : file);
        if (m_Document) MaterialPreview::ForgetDraft(m_Assets,m_Document->Reference());
        m_Document = std::move(candidate);
        m_Open = true;
        m_Pickers = {};
        m_Previews = {};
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
void MaterialPanel::BeginCreate(const std::filesystem::path &folder, bool duplicate)
{
    if (!CanEdit())
        return;
    m_Duplicate=duplicate;
    m_CreateValues = duplicate && m_Document ? m_Document->Draft() : MaterialDefinition{};
    if (duplicate)
        m_CreateValues.Name += " copy";
    m_Destination =
        (folder / (duplicate ? "MaterialCopy.hmat" : "NewMaterial.hmat")).generic_u8string();
    m_Create = true;
    m_Error.clear();
}
bool MaterialPanel::Save()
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
bool MaterialPanel::UndoRedo(bool redo)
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
        m_Previews = {};
        return true;
    }
    catch (const std::exception &e)
    {
        Error(e);
        return false;
    }
}
void MaterialPanel::Properties()
{
    auto value = m_Document->Draft();
    PropertyUI::EditActivity activity;
    PropertyUI::ActivityScope scope(activity);
    PropertyUI::Text("name", "Name", value.Name);
    int model = int(value.Model);
    if (PropertyUI::Combo("model", "Model", model, "Metallic / roughness\0Unlit\0"))
        value.Model = MaterialModel(model);
    PropertyUI::Color("base", "Base color", glm::value_ptr(value.BaseColor));
    if (value.Model == MaterialModel::MetallicRoughness)
    {
        PropertyUI::SliderFloat("metallic", "Metallic", value.Metallic, 0, 1);
        PropertyUI::SliderFloat("roughness", "Roughness", value.Roughness, 0, 1);
    }
    const bool lit = value.Model == MaterialModel::MetallicRoughness;
    const bool showInactive = m_ShowInactive;
    int alpha = int(value.Alpha);
    if (PropertyUI::Combo("alpha", "Alpha", alpha, "Opaque\0Mask\0Blend\0"))
        value.Alpha = MaterialAlpha(alpha);
    if (value.Alpha == MaterialAlpha::Mask || showInactive)
        PropertyUI::SliderFloat("cutoff", "Alpha cutoff", value.AlphaCutoff, 0, 1);
    PropertyUI::Checkbox("sided", "Double sided", value.DoubleSided);

    auto mapControls = [&](unsigned i)
    {
        ImGui::PushID(int(i));
        auto &texture = value.Textures[i];
        const auto slot = MaterialTexture(i);
        const char *label = slot == MaterialTexture::BaseColor ? "Base color"
                            : slot == MaterialTexture::MetallicRoughness ? "Metallic / roughness"
                            : MaterialTextureName(slot);
        AssetPicker("image", label, texture.Image, "Image",
                    m_Assets, m_Pickers[i]);

        auto &preview = m_Previews[i];
        if (preview.Source != texture.Image || preview.Epoch != m_Assets->Epoch())
            preview = {};
        if (slot == MaterialTexture::Normal && (!texture.Image.empty() || showInactive))
            PropertyUI::DragFloat("normal", "Normal scale", value.NormalScale, .01f, -16, 16);
        if (slot == MaterialTexture::ClearcoatNormal && (!texture.Image.empty() || showInactive))
            PropertyUI::DragFloat("clearcoat-normal", "Clearcoat normal scale", value.ClearcoatNormalScale, .01f);
        if (slot == MaterialTexture::Occlusion && (!texture.Image.empty() || showInactive))
            PropertyUI::SliderFloat("occlusion", "Occlusion strength", value.OcclusionStrength, 0, 1);
        if ((!texture.Image.empty() || showInactive) && ImGui::TreeNode("Sampling and source preview"))
        {
            const auto encoding = MaterialTextureEncoding(slot);
            if (slot == MaterialTexture::SpecularWeight)
                ImGui::TextDisabled("Linear alpha multiplies specular weight");
            else if (slot == MaterialTexture::ClearcoatWeight)
                ImGui::TextDisabled("Linear red multiplies clearcoat weight");
            else if (slot == MaterialTexture::ClearcoatRoughness)
                ImGui::TextDisabled("Linear green multiplies clearcoat roughness");
            else if (slot == MaterialTexture::Anisotropy)
                ImGui::TextDisabled("Linear RG direction, blue multiplies strength");
            else if (slot == MaterialTexture::DiffuseTransmissionWeight)
                ImGui::TextDisabled("Linear alpha multiplies diffuse transmission");
            else if (slot == MaterialTexture::Transmission)
                ImGui::TextDisabled("Linear red multiplies optical transmission");
            else if (slot == MaterialTexture::Thickness)
                ImGui::TextDisabled("Linear green multiplies volume thickness");
            else
                ImGui::TextDisabled("%s", encoding == TextureEncoding::SRGB
                                              ? "sRGB color; alpha stays linear"
                                              : "Linear data; channels remain unchanged");
            int min = int(texture.Min), mag = int(texture.Mag), s = int(texture.S),
                t = int(texture.T);
            if (PropertyUI::Combo("min", "Minification", min,
                                  "Nearest\0Linear\0Nearest mip / nearest\0Linear mip / "
                                  "nearest\0Nearest mip / linear\0Linear mip / linear\0"))
                texture.Min = TextureFilter(min);
            if (PropertyUI::Combo("mag", "Magnification", mag, "Nearest\0Linear\0"))
                texture.Mag = TextureFilter(mag);
            if (PropertyUI::Combo("s", "Wrap S", s, "Repeat\0Clamp to edge\0Mirrored repeat\0"))
                texture.S = TextureWrap(s);
            if (PropertyUI::Combo("t", "Wrap T", t, "Repeat\0Clamp to edge\0Mirrored repeat\0"))
                texture.T = TextureWrap(t);
            int set = int(texture.Coordinates.Set);
            if (PropertyUI::Combo("uv-set", "UV set", set, "UV0\0UV1\0"))
                texture.Coordinates.Set = unsigned(set);
            PropertyUI::Vector("uv-offset", "UV offset", glm::value_ptr(texture.Coordinates.Offset), 2, .01f);
            PropertyUI::Vector("uv-scale", "UV scale", glm::value_ptr(texture.Coordinates.Scale), 2, .01f);
            PropertyUI::DragFloat("uv-rotation", "UV rotation (rad)", texture.Coordinates.Rotation, .01f);
            if (!texture.Image.empty())
                try
                {
                    if (!preview.Image)
                        preview = {texture.Image, Texture2D::Create(
                            Project::ResolveOwnedAsset(m_Assets->Root(), texture.Image)
                                .generic_u8string(),
                            TextureSpecification::ImGuiFile()), m_Assets->Epoch()};
                    const auto &image = preview.Image;
                    if (const auto* storage = image->GetCookedStorage(); storage && ImGui::TreeNode("Texture diagnostics"))
                    {
                        const char* source = storage->Source == CookedTextureSource::ETC1S ? "ETC1S" :
                            storage->Source == CookedTextureSource::UASTCZstandard ? "UASTC + Zstandard" : "UASTC";
                        ImGui::TextDisabled("%s source / %s selected / %s", source,
                            storage->Format == CookedTextureFormat::BC7 ? "BC7" : "RGBA8", storage->Selection);
                        ImGui::TextDisabled("%u x %u, %u authored mips, %llu payload bytes",
                            image->GetWidth(), image->GetHeight(), storage->Levels,
                            static_cast<unsigned long long>(storage->PayloadBytes));
                        if (storage->AllocatedBytes)
                            ImGui::TextDisabled("%llu device allocation bytes",
                                static_cast<unsigned long long>(storage->AllocatedBytes));
                        ImGui::TreePop();
                    }
                    const float aspect = float(image->GetWidth()) / float(image->GetHeight());
                    const float width = std::min({180.f, 140.f * aspect, ImGui::GetContentRegionAvail().x});
                    ImGui::Image(ImGuiLayer::Texture(image->GetEditorTexture()),
                                 {width, width / aspect}, {0, 0},
                                 {1, 1});
                }
                catch (const std::exception &e)
                {
                    PropertyUI::Validation(e.what());
                }
            ImGui::TreePop();
        }
        ImGui::PopID();
    };
    if (ImGui::CollapsingHeader("Texture maps", ImGuiTreeNodeFlags_DefaultOpen))
        for (unsigned i = 0; i < (lit ? CoreMaterialTextureCount : 1u); ++i)
            mapControls(i);

    if (ImGui::CollapsingHeader("Advanced material settings"))
    {
        ImGui::Checkbox("Show inactive authored controls", &m_ShowInactive);
        if (showInactive && !lit)
        {
            PropertyUI::SliderFloat("metallic", "Metallic", value.Metallic, 0, 1);
            PropertyUI::SliderFloat("roughness", "Roughness", value.Roughness, 0, 1);
            for (unsigned i = 1; i < CoreMaterialTextureCount; ++i)
                mapControls(i);
        }
        if (lit || showInactive)
        {
            bool constantFresnel = value.IndexOfRefraction == 0;
            if (PropertyUI::Checkbox("constant-fresnel", "Constant dielectric Fresnel", constantFresnel))
                value.IndexOfRefraction = constantFresnel ? 0 : MaterialDefinition::DefaultIOR;
            if (!constantFresnel)
                PropertyUI::DragFloat("ior", "Index of refraction", value.IndexOfRefraction, .005f,
                                      1, MaterialDefinition::MaxIOR, "%.3f", &MaterialDefinition::DefaultIOR);
            PropertyUI::SliderFloat("specular-factor", "Specular weight", value.SpecularFactor, 0, 1);
            PropertyUI::Vector("specular-color-factor", "Specular color multiplier (linear)",
                               glm::value_ptr(value.SpecularColorFactor), 3, .01f);
            PropertyUI::SliderFloat("anisotropy-strength", "Anisotropy strength", value.AnisotropyStrength, 0, 1);
            if (value.AnisotropyStrength != 0 || showInactive)
                PropertyUI::DragFloat("anisotropy-rotation", "Anisotropy rotation (rad)", value.AnisotropyRotation, .01f);
            PropertyUI::SliderFloat("clearcoat-factor", "Clearcoat weight", value.ClearcoatFactor, 0, 1);
            if (value.ClearcoatFactor != 0 || showInactive)
                PropertyUI::SliderFloat("clearcoat-roughness", "Clearcoat roughness", value.ClearcoatRoughness, 0, 1);
            PropertyUI::SliderFloat("transmission-factor", "Optical transmission", value.TransmissionFactor, 0, 1);
            glm::vec4 sheenColor(value.SheenColor, 1);
            if (PropertyUI::Color("sheen-color", "Sheen color", glm::value_ptr(sheenColor), {}, false))
                value.SheenColor = glm::vec3(sheenColor);
            if (value.SheenColor != glm::vec3(0) || showInactive)
                PropertyUI::SliderFloat("sheen-roughness", "Sheen roughness", value.SheenRoughness, 0, 1);
            PropertyUI::SliderFloat("iridescence-weight", "Iridescence weight", value.IridescenceFactor, 0, 1);
            if (value.IridescenceFactor != 0 || showInactive)
            {
                PropertyUI::DragFloat("film-ior", "Thin-film IOR", value.IridescenceIOR, .01f, 1,
                                      std::numeric_limits<float>::max());
                PropertyUI::DragFloat("film-minimum", "Thin-film thickness at 0 (nm)",
                                      value.IridescenceThicknessMinimum, 1, 0, std::numeric_limits<float>::max());
                PropertyUI::DragFloat("film-maximum", "Thin-film thickness at 1 (nm)",
                                      value.IridescenceThicknessMaximum, 1, 0, std::numeric_limits<float>::max());
            }
            PropertyUI::SliderFloat("diffuse-transmission-factor", "Diffuse transmission", value.DiffuseTransmissionFactor, 0, 1);
            glm::vec4 diffuseColor(value.DiffuseTransmissionColor, 1);
            if (PropertyUI::Color("diffuse-transmission-color", "Diffuse transmission color",
                                  glm::value_ptr(diffuseColor), {}, false))
                value.DiffuseTransmissionColor = glm::vec3(diffuseColor);
            if (value.TransmissionFactor > 0 || value.HasVolumeProperties() || value.Dispersion != 0 || showInactive)
            {
                PropertyUI::DragFloat("volume-thickness", "Thickness (mesh units)", value.ThicknessFactor, .005f,
                                      0, std::numeric_limits<float>::max());
                if (value.ThicknessFactor > 0 || value.Dispersion != 0 || showInactive)
                    PropertyUI::DragFloat("volume-dispersion", "Dispersion (20 / Abbe)", value.Dispersion, .01f,
                                          0, std::numeric_limits<float>::max());
                bool absorbs = std::isfinite(value.AttenuationDistance);
                if (PropertyUI::Checkbox("volume-absorption", "Volume absorption", absorbs))
                    value.AttenuationDistance = absorbs ? 1.f : std::numeric_limits<float>::infinity();
                if (absorbs)
                {
                    PropertyUI::DragFloat("volume-distance", "Attenuation distance (world units)", value.AttenuationDistance,
                                          .01f, .000001f, std::numeric_limits<float>::max());
                    glm::vec4 color(value.AttenuationColor, 1);
                    if (PropertyUI::Color("volume-attenuation", "Attenuation color", glm::value_ptr(color), {}, false))
                        value.AttenuationColor = glm::vec3(color);
                }
            }
            auto emissive = glm::vec4(value.Emissive, 1);
            if (PropertyUI::Color("emissive", "Emissive", glm::value_ptr(emissive), {}, false))
                value.Emissive = glm::vec3(emissive);
            PropertyUI::DragFloat("emissive-strength", "Emissive strength", value.EmissiveStrength, .05f,
                                  0, MaterialDefinition::MaxEmissiveStrength);
            for (unsigned i = CoreMaterialTextureCount; i < value.Textures.size(); ++i)
                mapControls(i);
        }
    }
    try
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape,false) && m_Focused) {
            if (m_Document->Active() && activity.Item && ImGui::GetActiveID()==activity.Item)
                ImGui::ClearActiveID();
            m_Document->Finish(true);
            return;
        }
        if (activity.Changed)
        {
            m_Document->Preview(std::move(value));
            m_Error.clear();
        }
        if (m_Document->Active() &&
            (activity.Committed || (!ImGui::IsAnyItemActive() &&
                                    !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))))
            m_Document->Finish();
    }
    catch (const std::exception &e)
    {
        Error(e);
    }
}
void MaterialPanel::Render(bool editable)
{
    if (m_Create)
    {
        ImGui::OpenPopup("Create material");
        m_Create = false;
    }
    if (ImGui::BeginPopupModal("Create material", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::BeginDisabled(!editable);
        if (m_Duplicate)
            ImGui::TextWrapped("Duplicate the current draft, including unsaved changes. Textures stay shared. No slot changes.");
        PropertyUI::Text("destination", "Project .hmat", m_Destination);
        PropertyUI::Text("name", "Name", m_CreateValues.Name);
        PropertyUI::Help("Metallic and roughness maps require scene-referred presentation.");
        if (ImGui::Button("Create"))
        {
            auto path = std::filesystem::u8path(m_Destination);
            auto values = m_CreateValues;
            auto action = [this, path, values] { return Create(path, values); };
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
    auto title = std::string("Material: ") + m_Document->Draft().Name + (Dirty() ? " *" : "") + "###Material";
    const auto *viewport = ImGui::GetMainViewport();
    const float width = std::min(520.f, viewport->WorkSize.x);
    const float height = std::min(650.f, std::max(1.f, viewport->WorkSize.y - 64.f));
    if (auto* properties = ImGui::FindWindowByName("Properties"); properties && properties->DockId)
        ImGui::SetNextWindowDockID(properties->DockId, ImGuiCond_FirstUseEver);
    else
        ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x - width,
                                viewport->WorkPos.y + 56.f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({width, height}, ImGuiCond_FirstUseEver);
    bool contents = ImGui::Begin(title.c_str(), &visible, Dirty() ? ImGuiWindowFlags_UnsavedDocument : 0);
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
        ImGui::TextColored(PropertyUI::Emerald,"Shared material");
        ImGui::SameLine();
        ImGui::TextDisabled("%s", Dirty() ? "Unsaved changes" : "Saved");
        ImGui::TextWrapped("%s",Name().c_str());
        ImGui::TextWrapped("Save updates every user. For one object, choose Make local copy in Mesh Renderer.");
        ImGui::BeginDisabled(!editable || (GuardPending && GuardPending()));
        if (PropertyUI::PrimaryButton("Save"))
            Save();
        PropertyUI::WrapButton("Duplicate...");
        if (ImGui::Button("Duplicate..."))
            BeginCreate(m_Document->Reference().parent_path(), true);
        PropertyUI::Help("Duplicate the current draft without assigning a slot.");
        PropertyUI::WrapButton("Revert");
        if (ImGui::Button("Revert") && ReplaceDocument)
        {
            auto path = m_Document->File().Path();
            ReplaceDocument([this, path] { return Open(path); });
        }
        ImGui::BeginDisabled(!CanUndo());
        if (ImGui::Button("Undo"))
            UndoRedo(false);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!CanRedo());
        if (ImGui::Button("Redo"))
            UndoRedo(true);
        ImGui::EndDisabled();
        MaterialPreview::Tile(m_Assets,m_Document->Reference(),std::min(160.f,ImGui::GetContentRegionAvail().x),3,&m_Document->Draft());
        Properties();
        ImGui::EndDisabled();
        PropertyUI::Validation(m_Error.c_str());
    }
    ImGui::End();
}
} // namespace Hazel
