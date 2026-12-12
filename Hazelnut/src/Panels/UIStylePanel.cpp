#include "Hazel/ImGui/ImGuiLayer.h"
#include "UIStylePanel.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/UI/UIStyleApplication.h"
#include "UI/PropertyUI.h"
#include <algorithm>
namespace Hazel
{
namespace
{
constexpr int SpecimenWidth = 576, SpecimenHeight = 96;
}
void UIStylePanel::Close()
{
    m_Document.reset();
    m_Preview.reset();
    m_SpecimenStale = true;
    m_SpecimenNeedsPaint = false;
    m_SpecimenError.clear();
    m_Target.reset();
    m_Output.reset();
    m_Widgets = {};
    m_Open = m_Focused = m_Create = m_ResumeCreate = false;
    ++m_Identity;
    m_Error.clear();
}
bool UIStylePanel::Create(const std::filesystem::path &reference,
                          const UIStyleDefinition &definition)
{
    if (!CanEdit())
        return false;
    try
    {
        auto candidate = CreateScope<UIStyleDocument>(m_Assets);
        candidate->Create(reference, definition);
        m_Document = std::move(candidate);
        m_Open = true;
        m_ResumeCreate = false;
        m_Error.clear();
        m_Variant = 0;
        m_SpecimenStale = true;
        ++m_Identity;
        if (AssetsChanged)
            AssetsChanged();
        return true;
    }
    catch (const std::exception &e)
    {
        m_Error = e.what();
        if (ReportError)
            ReportError(m_Error);
        return false;
    }
}
bool UIStylePanel::Open(const std::filesystem::path &file)
{
    try
    {
        auto candidate = CreateScope<UIStyleDocument>(m_Assets);
        candidate->Open(Project::MakeAssetReference(m_Assets->Root(), file));
        m_Document = std::move(candidate);
        m_Open = true;
        m_Error.clear();
        m_Preview.reset();
        m_Widgets = {};
        m_Variant = 0;
        m_SpecimenStale = true;
        ++m_Identity;
        return true;
    }
    catch (const std::exception &e)
    {
        m_Error = e.what();
        if (ReportError)
            ReportError(m_Error);
        return false;
    }
}
void UIStylePanel::BeginCreate(const std::filesystem::path &folder)
{
    if (!CanEdit())
        return;
    m_Destination = (folder / "NewStyle.hstyle").generic_u8string();
    m_Create = true;
    m_Error.clear();
}
bool UIStylePanel::Save()
{
    if (!CanEdit() || !m_Document)
        return false;
    try
    {
        m_Document->Save(Resources::Get().UserData / "recovery");
        m_Error.clear();
        if (AssetsChanged)
            AssetsChanged();
        return true;
    }
    catch (const std::exception &e)
    {
        m_Error = e.what();
        if (ReportError)
            ReportError(m_Error);
        return false;
    }
}
void UIStylePanel::UpdatePreview()
{
    m_SpecimenStale = false;
    m_SpecimenEpoch = m_Assets->Epoch();
    m_SpecimenNeedsPaint = false;
    try
    {
        const auto &values = m_Document->Draft().Variants.at(m_Variant).Values;
        values.Validate();
        auto scene = CreateRef<Scene>();
        scene->SetAssets(m_Assets);
        scene->OnViewportResize(SpecimenWidth, SpecimenHeight);
        auto canvas = scene->CreateEntity("Style specimen");
        canvas.AddComponent<UICanvasComponent>().ReferenceSize = {SpecimenWidth, SpecimenHeight};
        const char *labels[] = {"Normal", "Focused", "Disabled"};
        uint64_t focus = 0;
        for (int i = 0; i < 3; ++i)
        {
            auto control = scene->CreateEntity(labels[i]);
            scene->Reparent(control, canvas, TransformPolicy::KeepLocal);
            auto &bounds = control.AddComponent<UIRectComponent>();
            bounds.Offset = {14.f + 188.f * i, 21.f};
            bounds.FixedSize = {172, 54};
            ApplyUIStyle(bounds, values);
            ApplyUIStyle(control.AddComponent<SpriteRendererComponent>(), values);
            auto &text = control.AddComponent<TextComponent>();
            text.TextString = labels[i];
            ApplyUIStyle(text, values);
            auto &layout = control.AddComponent<UITextStyleComponent>();
            ApplyUIStyle(layout, values);
            layout.Horizontal = layout.Vertical = GameUI::Align::Center;
            ApplyUIStyle(control.AddComponent<UIAppearanceComponent>(), values);
            auto &button = control.AddComponent<UIButtonComponent>();
            ApplyUIStyle(button, values);
            button.Interactable = i != 2;
            if (i == 1)
                focus = control.GetUUID();
        }
        scene->PrepareSprites();
        scene->ValidateUI(false);
        GameUI::InputFrame input;
        input.Enabled = true;
        input.Mouse = {-1, -1};
        // This detached scene receives neutral input and an explicit focus
        // target. It never attaches scripts or receives host activation events.
        scene->UpdateUIInput(input);
        if (!scene->FocusUI(focus))
            throw std::runtime_error("The specimen's focused control is unavailable.");
        m_Preview = std::move(scene);
        m_SpecimenError.clear();
        m_SpecimenNeedsPaint = true;
    }
    catch (const std::exception &error)
    {
        m_Preview.reset();
        m_SpecimenError = error.what();
    }
}
void UIStylePanel::PaintSpecimen()
{
    if (!m_Target)
    {
        FramebufferSpecification spec;
        spec.Width = SpecimenWidth;
        spec.Height = SpecimenHeight;
        spec.Attachments = {FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER,
                            FramebufferTextureFormat::Depth};
        auto target = Framebuffer::CreateEditor(spec);
        spec.Attachments = {FramebufferTextureFormat::RGBA8};
        m_Output = Framebuffer::CreateEditor(spec);
        m_Target = std::move(target);
    }
    {
        struct Binding
        {
            Ref<Framebuffer> Target;
            RasterState State;
            ~Binding() { Target->Unbind(); RenderCommand::SetRasterState(State); }
        } binding{m_Target, RenderCommand::GetRasterState()};
        m_Target->Bind();
        m_Target->ClearEditor(ColorSpace::FromSRGB({.08f, .09f, .11f, 1}));
        m_Target->ClearAttachment(1, -1);
        m_Camera.SetViewportSize(SpecimenWidth, SpecimenHeight);
        m_Preview->OnUpdateEditor(0, m_Camera, nullptr, m_Target);
    }
    if (!m_Preview->GetUIError().empty())
        throw std::runtime_error(m_Preview->GetUIError());
    m_Target->EncodeOutput(m_Output);
}
void UIStylePanel::Specimen()
{
    ImGui::SeparatorText("Control specimen");
    if (m_SpecimenStale || m_SpecimenEpoch != m_Assets->Epoch())
        UpdatePreview();
    if (m_SpecimenNeedsPaint)
    {
        m_SpecimenNeedsPaint = false;
        try { PaintSpecimen(); }
        catch (const std::exception &error)
        {
            m_Preview.reset();
            m_SpecimenError = error.what();
        }
    }
    if (m_Preview && m_Output)
    {
        const float width = std::min(float(SpecimenWidth), ImGui::GetContentRegionAvail().x);
        ImGuiLayer::Image(m_Output->GetEditorTexture(), width, width * SpecimenHeight / SpecimenWidth);
    }
    PropertyUI::Validation(m_SpecimenError.c_str());
}
void UIStylePanel::Render(bool editable)
{
    if (m_ResumeCreate && (!GuardPending || !GuardPending()))
    {
        m_ResumeCreate = false;
        m_Create = true;
    }
    if (m_Create)
    {
        ImGui::OpenPopup("Create UI style");
        m_Create = false;
    }
    if (ImGui::BeginPopupModal("Create UI style", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        PropertyUI::Text("destination", "Project .hstyle", m_Destination);
        ImGui::BeginDisabled(!editable);
        if (ImGui::Button("Create"))
        {
            auto reference = std::filesystem::u8path(m_Destination);
            UIStyleDefinition definition = DefaultUIStyle();
            definition.Name = reference.stem().generic_u8string();
            m_ResumeCreate = true;
            ImGui::CloseCurrentPopup();
            auto action = [this, reference, definition] { return Create(reference, definition); };
            if (ReplaceDocument)
                ReplaceDocument(action);
            else
                action();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            m_ResumeCreate = false;
            ImGui::CloseCurrentPopup();
        }
        PropertyUI::Validation(m_Error.c_str());
        ImGui::EndPopup();
    }
    if (!m_Open || !m_Document)
        return;
    bool open = true;
    ImGui::SetNextWindowSize({440, 620}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("UI Style", &open))
    {
        m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        auto &d = m_Document->Draft();
        ImGui::TextWrapped("%s%s", d.Name.c_str(), Dirty() ? " *" : "");
        PropertyUI::Help(Name().c_str());
        ImGui::BeginDisabled(!editable);
        if (Dirty() ? PropertyUI::PrimaryButton("Save style") : ImGui::Button("Save style")) Save();
        ImGui::EndDisabled();
        {
            PropertyUI::Row row("variant", "Variant");
            row.Width();
            if (ImGui::BeginCombo("##variant", d.Variants.at(m_Variant).Name.c_str()))
            {
                for (size_t i = 0; i < d.Variants.size(); ++i)
                    if (ImGui::Selectable(d.Variants[i].Name.c_str()))
                    {
                        m_Variant = i;
                        m_Widgets = {};
                        m_SpecimenStale = true;
                    }
                ImGui::EndCombo();
            }
        }
        Specimen();
        ImGui::BeginDisabled(!editable);
        bool changed = false;
        if (ImGui::CollapsingHeader("Style settings"))
        {
            changed |= PropertyUI::Text("name", "Style name", d.Name).Changed;
            changed |=
                PropertyUI::Text("variant-name", "Variant name", d.Variants[m_Variant].Name).Changed;
            if (d.Variants.size() < 16 && ImGui::SmallButton("Duplicate variant"))
            {
                auto v = d.Variants[m_Variant];
                v.Name = "Variant " + std::to_string(d.Variants.size() + 1);
                d.Variants.push_back(std::move(v));
                m_Variant = d.Variants.size() - 1;
                changed = true;
            }
            ImGui::SameLine();
            if (d.Variants.size() > 1 && ImGui::SmallButton("Remove variant"))
            {
                d.Variants.erase(d.Variants.begin() + m_Variant);
                m_Variant = 0;
                changed = true;
            }
            try
            {
                changed |= StyleValuesEditor(d.Variants[m_Variant].Values, m_Widgets);
            }
            catch (const std::exception &error)
            {
                m_Error = error.what();
            }
            if (ImGui::TreeNode("Shared edits across variants"))
            {
                static int group = 0;
                std::string names;
                for (unsigned i = 0; i < unsigned(UIStyleGroup::Count); ++i)
                {
                    names += UIStyleGroupName(UIStyleGroup(i));
                    names.push_back('\0');
                }
                names.push_back('\0');
                PropertyUI::Combo("copy-group", "Typed group", group, names.c_str());
                if (ImGui::SmallButton("Copy this group to all variants"))
                {
                    auto source = d.Variants[m_Variant].Values;
                    for (auto &v : d.Variants)
                        CopyUIStyleGroups(v.Values, source, UIStyleBit(UIStyleGroup(group)));
                    changed = true;
                }
                PropertyUI::Help(
                    "An explicit draft edit, not inheritance. Useful for updating one family/size "
                    "across control roles while retaining each role's colors and metrics.");
                ImGui::TreePop();
            }
            if (ImGui::SmallButton("Reopen / discard") && ReplaceDocument)
            {
                const auto path = m_Assets->Root() / m_Document->Reference();
                ReplaceDocument([this, path] { return Open(path); });
            }
            PropertyUI::WrapButton("Reload saved");
            if (ImGui::SmallButton("Reload saved"))
            {
                m_Assets->Reload(m_Document->Reference());
                m_SpecimenStale = true;
            }
        }
        if (changed)
        {
            m_Document->Changed();
            m_SpecimenStale = true;
        }
        ImGui::EndDisabled();
        const auto status = m_Assets->Style(m_Document->Reference());
        PropertyUI::Validation(status.Error.c_str());
        PropertyUI::Validation(m_Error.c_str());
        if (ImGui::TreeNode("Resource diagnostics"))
        {
            ImGui::Text("%zu metadata entries · %.1f KiB", m_Assets->StyleCount(), m_Assets->StyleBytes() / 1024.0);
            ImGui::Text("%zu live versions · %.1f KiB", m_Assets->StyleLiveVersions(), m_Assets->StyleLiveBytes() / 1024.0);
            ImGui::TreePop();
        }
    }
    else
        m_Focused = false;
    ImGui::End();
    if (!open && RequestClose)
        RequestClose();
}
} // namespace Hazel
