// Modified from TheCherno/Hazel for this fork’s editor and rendering workflows.
#include "Hazel/Animation/SkeletalGraph.h"
#include "UI/MaterialPreview.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Assets/MaterialDocument.h"
#include "UI/CameraExposureUI.h"
#include "UI/CharacterFollow.h"
#include "UI/ScriptEntityPicker.h"
#include "UI/TextEmphasisUI.h"
#include "Authoring/StructuralCommand.h"
#include "Authoring/LightEditing.h"
#include "SceneHierarchyPanel.h"
#include "Hazel/Scene/CameraPresets.h"
#include "ContentBrowserPayload.h"
#include "Hazel/Scene/Components.h"

#include "Hazel/Project/Project.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/UI/UI.h"
#include "Hazel/Core/Application.h"
#include "SpriteWidgets.h"
#include "Hazel/UI/UIStyleApplication.h"
#include "Hazel/Assets/UIStyleDocument.h"
#include "Hazel/Utils/PlatformUtils.h"
#include "UI/StyleWidgets.h"
#include "UI/PropertyUI.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstring>
#include <cstdio>
#include <iterator>
#include <type_traits>

/* The Microsoft C++ compiler is non-compliant with the C++ standard and needs
 * the following definition to disable a security warning on std::strncpy().
 */
#ifdef _MSVC_LANG
#define _CRT_SECURE_NO_WARNINGS
#endif

namespace Hazel
{

SceneHierarchyPanel::SceneHierarchyPanel(const Ref<Scene> &context) { SetContext(context); }

void SceneHierarchyPanel::SetContext(const Ref<Scene> &context)
{
    FinishUIEdit();
    m_SelectMultiple = false;
    m_GroupSelection.clear();
    m_GroupOffset = {};
    AssignSelection({});
    m_SlotCopy={};
    m_ScriptClassChange.reset();
    m_HierarchyError.clear();m_Matches.clear();m_Reveal.clear();m_DeleteWanted=false;m_DeleteScene=m_DeleteEntity=0;m_DragHover=0;m_DragHoverSince=0;
    m_Pickers.clear();m_AssetPickers.clear();m_UIStatePickers={};m_UIFontInitialized=false;
    m_PrefabChoices.clear();
    m_PrefabChoicesReady = false;
    m_Context = context;
}

bool SceneHierarchyPanel::CanEdit(bool report) const
{
    const auto available =
        Availability
            ? Availability(EditOperation)
            : ActionAvailability{m_Context && !m_Context->IsRunning() ? nullptr : "Stop Play to edit"};
    if (!available && report && ReportError)
        ReportError(available.Reason);
    return bool(available);
}
bool SceneHierarchyPanel::AddEntity(const std::string &name)
{
    if (!m_Context || !CanEdit(true))
        return false;
    if(!m_Structuring)return Structural("Create entity",[&]{return AddEntity(name);});
    if(PrefabDocument) { auto roots=m_Context->GetChildren();return !roots.empty() && AddChild(m_Context->GetEntityByUUID(roots.front()),name); }
    try {m_HierarchyError.clear();return SetSelectedEntity(m_Context->CreateEntity(name));}
    catch(const std::exception& error){return HierarchyFailed(error.what());}
}
Entity SceneHierarchyPanel::EnabledDirectionalLight() const
{
    if (m_Context)
        for (auto h : m_Context->GetAllEntitiesWith<DirectionalLightComponent>()) {
            Entity e(h, m_Context.get());
            if (e.GetComponent<DirectionalLightComponent>().Enabled) return e;
        }
    return {};
}
bool SceneHierarchyPanel::AddDirectionalLight()
{
    if (!m_Context || !CanEdit(true)) return false;
    if (auto e = EnabledDirectionalLight()) {
        if (!SetSelectedEntity(e)) return false;
        RevealSelected();
        return true;
    }
    return Structural("Create directional light", [&] {
        if (!AddEntity("Directional Light")) return false;
        GetSelectedEntity().AddComponent<DirectionalLightComponent>();
        return true;
    });
}
bool SceneHierarchyPanel::AddLocalLight(bool spot) {
    if(!m_Context || !CanEdit(true))return false;
    if(!m_Structuring)return Structural("Create local light",[&]{return AddLocalLight(spot);});
    if(!AddEntity(spot?"Spot Light":"Point Light"))return false;
    auto entity=GetSelectedEntity();
    if(spot)entity.AddComponent<SpotLightComponent>();else entity.AddComponent<PointLightComponent>();
    return true;
}
bool SceneHierarchyPanel::AddRectLight()
{
    if (!m_Context || !CanEdit(true)) return false;
    if (!m_Structuring) return Structural("Create rectangle light", [&] { return AddRectLight(); });
    if (!AddEntity("Rectangle Light")) return false;
    GetSelectedEntity().AddComponent<RectLightComponent>();
    return true;
}
bool SceneHierarchyPanel::AddUI(int kind) {
    if(!m_Context||!CanEdit(true))return false;
    if(!m_Structuring)return Structural("Create UI composition",[&]{return AddUI(kind);});
    try {
        if(kind>=24&&kind<=26){
            const int base=kind==24?3:kind==25?22:4;
            if(!AddUI(base))return false;auto root=GetSelectedEntity();
            if(!root.HasComponent<UIAppearanceComponent>())root.AddComponent<UIAppearanceComponent>();
            auto& a=root.GetComponent<UIAppearanceComponent>();a.Styled=true;a.Selection.Variant=kind==24?"Control":kind==25?"Field":"Panel";
            if(kind==26){if(!root.HasComponent<SpriteRendererComponent>())root.AddComponent<SpriteRendererComponent>();SetSelectedEntity(root);if(!AddUI(2))return false;auto title=GetSelectedEntity();title.GetComponent<TextComponent>().TextString="Screen heading";if(!title.HasComponent<UIAppearanceComponent>())title.AddComponent<UIAppearanceComponent>();title.GetComponent<UIAppearanceComponent>().Styled=true;title.GetComponent<UIAppearanceComponent>().Selection.Variant="Heading";SetSelectedEntity(root);if(!AddUI(24))return false;SetSelectedEntity(root);if(!AddUI(25))return false;SetSelectedEntity(root);}
            return true;
        }
        if(kind<0||kind>23)throw std::invalid_argument("Unknown UI creation preset");
        Entity parent=GetSelectedEntity();
        if(PrefabDocument&&!parent){auto roots=m_Context->GetChildren();if(!roots.empty())parent=m_Context->GetEntityByUUID(roots.front());}
        uint64_t dropdownGroup=0;
        if(kind==18||kind==20){
            auto ancestor=parent;for(size_t depth=0;ancestor&&depth<Scene::MaxDepth;++depth){
                if((kind==18&&ancestor.HasComponent<UITabsComponent>())||(kind==20&&ancestor.HasComponent<UIRadioGroupComponent>()&&!ancestor.HasComponent<UITabsComponent>()&&!ancestor.HasComponent<UIDropdownComponent>())){dropdownGroup=ancestor.GetUUID();break;}
                ancestor=m_Context->GetEntityByUUID(m_Context->GetRelationship(ancestor).Parent);
            }
            if(!dropdownGroup)throw std::invalid_argument(kind==18?"Select Tabs or one of its parts":"Select a selectable list or row");
            parent={};auto group=m_Context->GetEntityByUUID(dropdownGroup);
            for(auto id:m_Context->GetChildrenView(group.GetUUID())){auto child=m_Context->GetEntityByUUID(id);
                if(kind==18&&child.HasComponent<UILayoutComponent>())parent=child;
                if(kind==20&&child.HasComponent<UIScrollViewComponent>())parent=m_Context->GetEntityByUUID(child.GetComponent<UIScrollViewComponent>().Content);
            }
            if(!parent||m_Context->GetChildrenView(parent.GetUUID()).size()>=128)throw std::invalid_argument("Repair named strip/content first, or remove rows (limit 128)");
        }
        if(kind==21){
            if(parent&&parent.HasComponent<UIDropdownComponent>())parent=m_Context->GetEntityByUUID(parent.GetComponent<UIDropdownComponent>().Trigger);
            if(!parent||!parent.HasComponent<UIButtonComponent>()||!parent.HasComponent<UIRectComponent>())throw std::invalid_argument("Select a control to explain with a Tooltip");
            if(parent.HasComponent<UITooltipComponent>())throw std::invalid_argument("Control already has a Tooltip; edit its named body");
        }
        if(kind==16){auto ancestor=parent;for(size_t depth=0;ancestor&&depth<Scene::MaxDepth;++depth){if(ancestor.HasComponent<UIDropdownComponent>()){dropdownGroup=ancestor.GetUUID();break;}ancestor=m_Context->GetEntityByUUID(m_Context->GetRelationship(ancestor).Parent);}
            if(!dropdownGroup)throw std::invalid_argument("Select a Dropdown or one of its parts before adding an option");
            auto popup=m_Context->GetEntityByUUID(m_Context->GetEntityByUUID(dropdownGroup).GetComponent<UIDropdownComponent>().Popup);
            if(!popup||!popup.HasComponent<UIScrollViewComponent>())throw std::invalid_argument("Repair Dropdown popup first");parent=m_Context->GetEntityByUUID(popup.GetComponent<UIScrollViewComponent>().Content);
            if(!parent||m_Context->GetChildrenView(parent.GetUUID()).size()>=128)throw std::invalid_argument("Dropdown Content missing or option limit reached (128)");
        }
        if(kind!=0&&kind!=7&&(!parent||(!parent.HasComponent<UIRectComponent>()&&!parent.HasComponent<UICanvasComponent>()))) {
            auto canvas=m_Context->CreateEntity("UI Canvas");canvas.AddComponent<UICanvasComponent>();if(parent)m_Context->Reparent(canvas,parent,TransformPolicy::KeepLocal);parent=canvas;
        }
        if(kind!=0&&kind!=7&&parent&&!parent.HasComponent<UICanvasComponent>()&&parent.HasComponent<UILayoutComponent>()){
            const auto &layout=parent.GetComponent<UILayoutComponent>();GameUI::Validate(layout);
            if(layout.Kind==GameUI::ContainerKind::Grid){
                size_t occupied=0;for(auto id:m_Context->GetChildrenView(parent.GetUUID())){auto child=m_Context->GetEntityByUUID(id);
                    if(child&&!child.HasComponent<UICanvasComponent>()&&child.HasComponent<UIRectComponent>()){auto &r=child.GetComponent<UIRectComponent>();GameUI::Validate(r);occupied+=size_t(r.RowSpan)*r.ColumnSpan;}}
                if(occupied>=layout.Rows.size()*layout.Columns.size())throw std::invalid_argument("Grid has no free cell; add row/column tracks before creating another child");
            }
        }
        const char* names[]={"UI Canvas","UI Panel","UI Text","UI Button","UI Stack","UI Grid","UI Wrap","UI Screen","UI Checkbox","UI Radio Group","UI Progress","UI Slider","UI Vertical Slider","UI ScrollView","UI Horizontal ScrollView","UI Dropdown","Dropdown option","UI Tabs","Tab and page","UI Selectable List","List row","Tooltip body","UI Text Entry","UI Multiline Entry"};
        auto e=m_Context->CreateEntity(names[kind]);if(parent)m_Context->Reparent(e,parent,TransformPolicy::KeepLocal);
        if(kind==0||kind==7){auto &c=e.AddComponent<UICanvasComponent>();if(kind==7){c.Screen.Managed=true;c.Modal=true;}}
        else {
            auto& rect=e.AddComponent<UIRectComponent>();rect.Offset={24,24};
            if(kind==22||kind==23){
                rect.FixedSize={360,kind==23?160.f:48.f};rect.Padding=glm::vec4(10);rect.ClipChildren=true;
                e.AddComponent<SpriteRendererComponent>(glm::vec4(.06f,.09f,.14f,1));e.AddComponent<TextComponent>().TextString="";
                auto &style=e.AddComponent<UITextStyleComponent>();style.Size=20;style.Wrap=kind==23;style.Horizontal=style.Vertical=GameUI::Align::Start;
                auto &entry=e.AddComponent<UITextEntryComponent>();entry.Multiline=kind==23;entry.Placeholder=kind==23?"Write a note…":"Name";entry.MaxLines=kind==23?64:1;
                auto &button=e.AddComponent<UIButtonComponent>();button.Kind=GameUI::ControlKind::TextEntry;button.Action=kind==23?"note":"name";
            }
            if(kind==1){rect.FixedSize={360,240};e.AddComponent<SpriteRendererComponent>(glm::vec4(.08f,.12f,.18f,.95f));}
            if(kind==2||kind==3){auto& text=e.AddComponent<TextComponent>();text.TextString=kind==3?"Button":"Text";auto& style=e.AddComponent<UITextStyleComponent>();if(kind==3){style.Horizontal=GameUI::Align::Center;style.Vertical=GameUI::Align::Center;rect.Padding=glm::vec4(8);}}
            if(kind==3){e.AddComponent<SpriteRendererComponent>(glm::vec4(.15f,.25f,.35f,1));e.AddComponent<UIButtonComponent>();}
            if(kind==4){rect.FixedSize={360,240};auto &flow=e.AddComponent<UILayoutComponent>();flow.Cross=GameUI::Align::Start;rect.HeightMode=GameUI::SizeMode::Content;rect.Padding=glm::vec4(12);}
            if(kind==5){rect.FixedSize={360,240};auto &grid=e.AddComponent<UILayoutComponent>();grid.Kind=GameUI::ContainerKind::Grid;grid.Columns.assign(3,GameUI::Track{});grid.Rows.assign(2,GameUI::Track{});}
            if(kind==6){rect.FixedSize={360,240};auto &wrap=e.AddComponent<UILayoutComponent>();wrap.Kind=GameUI::ContainerKind::Wrap;wrap.Direction=GameUI::Axis::Horizontal;rect.HeightMode=GameUI::SizeMode::Content;rect.Padding=glm::vec4(12);}
            if(kind==2){rect.WidthMode=rect.HeightMode=GameUI::SizeMode::Content;}
            if(kind==3){rect.HeightMode=GameUI::SizeMode::Content;rect.MinimumSize={48,40};}
            if(parent && !parent.HasComponent<UICanvasComponent>() && parent.HasComponent<UIRectComponent>() && parent.HasComponent<UILayoutComponent>()){
                rect.Offset={};
                auto &container=parent.GetComponent<UILayoutComponent>();
                if(container.Kind==GameUI::ContainerKind::Grid || (container.Kind==GameUI::ContainerKind::Stack && container.Direction==GameUI::Axis::Vertical))rect.WidthMode=GameUI::SizeMode::Fill;
                if(container.Kind==GameUI::ContainerKind::Wrap && kind==3)rect.WidthMode=GameUI::SizeMode::Content;
            }
        }
        if(kind>=8&&kind<=21){
            auto &rect=e.GetComponent<UIRectComponent>();rect.FixedSize={280,44};
            auto option=[&](Entity control,const char *label,GameUI::ControlKind kind){
                auto &r=control.GetComponent<UIRectComponent>();r.Padding={40,6,8,6};
                control.AddComponent<SpriteRendererComponent>(glm::vec4(.12f,.19f,.27f,1));
                control.AddComponent<TextComponent>().TextString=label;
                control.AddComponent<UITextStyleComponent>().Vertical=GameUI::Align::Center;
                auto &b=control.AddComponent<UIButtonComponent>();b.Kind=kind;
            };
            if(kind==8){option(e,"Checkbox",GameUI::ControlKind::Toggle);e.GetComponent<UIButtonComponent>().Action="checked";}
            if(kind==9){
                rect.HeightMode=GameUI::SizeMode::Content;auto &flow=e.AddComponent<UILayoutComponent>();flow.Direction=GameUI::Axis::Vertical;flow.Gap=8;
                auto &g=e.AddComponent<UIRadioGroupComponent>();
                for(int i=0;i<3;++i){auto child=m_Context->CreateEntity("Option "+std::to_string(i+1));m_Context->Reparent(child,e,TransformPolicy::KeepLocal);
                    auto &r=child.AddComponent<UIRectComponent>();r.WidthMode=GameUI::SizeMode::Fill;r.FixedSize={280,44};
                    option(child,("Option "+std::to_string(i+1)).c_str(),GameUI::ControlKind::Radio);
                    child.GetComponent<UIButtonComponent>().Group=e.GetUUID();child.GetComponent<UIButtonComponent>().TabOrder=i;
                    if(i==0)g.InitialSelection=child.GetUUID();
                }
            }
            if(kind==17||kind==18||kind==19||kind==20||kind==21){
                auto part=[&](const char *name,Entity owner){auto child=m_Context->CreateEntity(name);m_Context->Reparent(child,owner,TransformPolicy::KeepLocal);child.AddComponent<UIRectComponent>();return child;};
                auto row=[&](Entity item,uint64_t group,const std::string &label){auto &r=item.GetComponent<UIRectComponent>();r.Offset={};r.WidthMode=GameUI::SizeMode::Fill;r.FixedSize.y=44;option(item,label.c_str(),GameUI::ControlKind::Radio);auto &b=item.GetComponent<UIButtonComponent>();b.Group=group;auto &t=item.GetComponent<UITextStyleComponent>();t.Size=18;t.Wrap=false;t.MaxLines=1;t.Overflow=Text::Overflow::Ellipsis;};
                auto page=[&](Entity tab,Entity group,int index){
                    auto p=part(("Page "+std::to_string(index)).c_str(),group);auto &r=p.GetComponent<UIRectComponent>();r.WidthMode=r.HeightMode=GameUI::SizeMode::Fill;r.Margin.y=52;r.Padding=glm::vec4(12);p.AddComponent<SpriteRendererComponent>(glm::vec4(.06f,.09f,.14f,1));
                    auto button=part("Page action",p);button.GetComponent<UIRectComponent>().FixedSize={240,44};option(button,"Page action",GameUI::ControlKind::Button);button.GetComponent<UIButtonComponent>().Action="page-action";auto &c=tab.AddComponent<UITabComponent>();c.Page=p.GetUUID();c.InitialFocus=button.GetUUID();
                };
                if(kind==17){
                    rect.FixedSize={600,360};auto &g=e.AddComponent<UIRadioGroupComponent>();g.Action="page";e.AddComponent<UITabsComponent>();
                    auto strip=part("Tab strip",e);auto &r=strip.GetComponent<UIRectComponent>();r.WidthMode=GameUI::SizeMode::Fill;r.FixedSize.y=44;auto &flow=strip.AddComponent<UILayoutComponent>();flow.Direction=GameUI::Axis::Horizontal;flow.Gap=6;
                    for(int i=0;i<3;++i){auto tab=part(("Tab "+std::to_string(i+1)).c_str(),strip);row(tab,e.GetUUID(),"Page "+std::to_string(i+1));tab.GetComponent<UIButtonComponent>().TabOrder=i;page(tab,e,i+1);if(!i)g.InitialSelection=tab.GetUUID();}
                }
                if(kind==18){rect.Offset={};row(e,dropdownGroup,"Page");page(e,m_Context->GetEntityByUUID(dropdownGroup),int(m_Context->GetChildrenView(parent.GetUUID()).size()));}
                if(kind==19){
                    rect.FixedSize={360,240};auto &g=e.AddComponent<UIRadioGroupComponent>();g.Action="entry";
                    auto view=part("List viewport",e);auto &r=view.GetComponent<UIRectComponent>();r.WidthMode=r.HeightMode=GameUI::SizeMode::Fill;r.Padding={8,8,24,8};view.AddComponent<SpriteRendererComponent>(glm::vec4(.05f,.07f,.10f,1));auto &v=view.AddComponent<UIScrollViewComponent>();
                    auto content=part("List rows",view);auto &cr=content.GetComponent<UIRectComponent>();cr.WidthMode=GameUI::SizeMode::Fill;cr.HeightMode=GameUI::SizeMode::Content;content.AddComponent<UILayoutComponent>().Gap=4;v.Content=content.GetUUID();
                    for(int i=0;i<8;++i){auto item=part(("Entry "+std::to_string(i+1)).c_str(),content);row(item,e.GetUUID(),"Journal entry "+std::to_string(i+1));item.GetComponent<UIButtonComponent>().TabOrder=i;if(!i)g.InitialSelection=item.GetUUID();}
                    auto track=part("List scroll track",view);auto &tr=track.GetComponent<UIRectComponent>();tr.FixedSize={8,0};tr.HeightMode=GameUI::SizeMode::Fill;tr.Anchor.x=1;tr.Offset.x=4;track.AddComponent<SpriteRendererComponent>(glm::vec4(.2f,.25f,.3f,1));auto thumb=part("List scroll thumb",view);thumb.GetComponent<UIRectComponent>().FixedSize={8,16};thumb.AddComponent<SpriteRendererComponent>(glm::vec4(.7f,.8f,.85f,1));v.VerticalTrack=track.GetUUID();v.VerticalThumb=thumb.GetUUID();
                }
                if(kind==20){rect.Offset={};row(e,dropdownGroup,"Journal entry");}
                if(kind==21){
                    rect.Offset={};rect.FixedSize.x=280;rect.HeightMode=GameUI::SizeMode::Content;rect.Padding=glm::vec4(8);
                    e.AddComponent<TextComponent>().TextString="Explain this control's purpose or consequences.";auto &style=e.AddComponent<UITextStyleComponent>();style.Size=18;style.MaxLines=8;style.Overflow=Text::Overflow::Ellipsis;e.AddComponent<SpriteRendererComponent>(glm::vec4(.025f,.035f,.05f,1));parent.AddComponent<UITooltipComponent>().Body=e.GetUUID();
                }
            }
            if(kind==15||kind==16){
                auto radio=[&](Entity item,uint64_t group,const std::string &label){auto &r=item.GetComponent<UIRectComponent>();r.WidthMode=GameUI::SizeMode::Fill;r.FixedSize.y=44;r.Padding={32,6,6,6};item.AddComponent<SpriteRendererComponent>(glm::vec4(.12f,.19f,.27f,1));item.AddComponent<TextComponent>().TextString=label;auto &t=item.AddComponent<UITextStyleComponent>();t.Size=20;t.Vertical=GameUI::Align::Center;t.Wrap=false;t.Overflow=Text::Overflow::Ellipsis;t.MaxLines=1;auto &b=item.AddComponent<UIButtonComponent>();b.Kind=GameUI::ControlKind::Radio;b.Group=group;};
                if(kind==16){rect.Offset={};radio(e,dropdownGroup,"Option");}
                else{
                    auto &g=e.AddComponent<UIRadioGroupComponent>();g.Action="choice";auto &d=e.AddComponent<UIDropdownComponent>();
                    auto part=[&](const char *name,Entity owner){auto child=m_Context->CreateEntity(name);m_Context->Reparent(child,owner,TransformPolicy::KeepLocal);child.AddComponent<UIRectComponent>();return child;};
                    auto trigger=part("Dropdown trigger",e);auto &tr=trigger.GetComponent<UIRectComponent>();tr.WidthMode=tr.HeightMode=GameUI::SizeMode::Fill;tr.Padding={8,6,32,6};trigger.AddComponent<UIButtonComponent>();trigger.AddComponent<SpriteRendererComponent>(glm::vec4(.12f,.19f,.27f,1));trigger.AddComponent<TextComponent>().TextString="Computed selection";auto &ts=trigger.AddComponent<UITextStyleComponent>();ts.Size=20;ts.Vertical=GameUI::Align::Center;ts.Wrap=false;ts.Overflow=Text::Overflow::Ellipsis;ts.MaxLines=1;
                    auto cue=part("Dropdown arrow",trigger);auto &ar=cue.GetComponent<UIRectComponent>();ar.FixedSize={20,32};ar.Anchor={1,.5f};ar.Pivot={1,.5f};ar.Offset={28,0};cue.AddComponent<TextComponent>().TextString="v";auto &as=cue.AddComponent<UITextStyleComponent>();as.Size=18;as.Horizontal=as.Vertical=GameUI::Align::Center;
                    auto popup=part("Dropdown popup",e);auto &pr=popup.GetComponent<UIRectComponent>();pr.FixedSize={280,240};pr.Padding={4,4,20,4};popup.AddComponent<SpriteRendererComponent>(glm::vec4(.045f,.065f,.10f,1));auto &view=popup.AddComponent<UIScrollViewComponent>();
                    auto content=part("Dropdown options",popup);auto &cr=content.GetComponent<UIRectComponent>();cr.WidthMode=GameUI::SizeMode::Fill;cr.HeightMode=GameUI::SizeMode::Content;auto &flow=content.AddComponent<UILayoutComponent>();flow.Gap=2;view.Content=content.GetUUID();
                    for(int i=0;i<8;++i){auto item=part(("Option "+std::to_string(i+1)).c_str(),content);radio(item,e.GetUUID(),"Option "+std::to_string(i+1));if(i==0)g.InitialSelection=item.GetUUID();}
                    auto track=part("Dropdown scroll track",popup);auto &rt=track.GetComponent<UIRectComponent>();rt.FixedSize={8,0};rt.HeightMode=GameUI::SizeMode::Fill;rt.Anchor.x=1;rt.Offset.x=4;track.AddComponent<SpriteRendererComponent>(glm::vec4(.20f,.25f,.30f,1));
                    auto thumb=part("Dropdown scroll thumb",popup);thumb.GetComponent<UIRectComponent>().FixedSize={8,16};thumb.AddComponent<SpriteRendererComponent>(glm::vec4(.70f,.80f,.85f,1));view.VerticalTrack=track.GetUUID();view.VerticalThumb=thumb.GetUUID();d.Trigger=trigger.GetUUID();d.Popup=popup.GetUUID();
                }
            }
            if(kind==13||kind==14){
                bool horizontal=kind==14;rect.FixedSize={360,240};rect.Padding=horizontal?glm::vec4(8,8,8,24):glm::vec4(8,8,24,8);
                e.AddComponent<SpriteRendererComponent>(glm::vec4(.06f,.09f,.14f,1));auto &v=e.AddComponent<UIScrollViewComponent>();v.Horizontal=horizontal;v.Vertical=!horizontal;
                auto content=m_Context->CreateEntity("Scroll content");m_Context->Reparent(content,e,TransformPolicy::KeepLocal);auto &r=content.AddComponent<UIRectComponent>();r.WidthMode=horizontal?GameUI::SizeMode::Content:GameUI::SizeMode::Fill;r.HeightMode=horizontal?GameUI::SizeMode::Fill:GameUI::SizeMode::Content;
                auto &flow=content.AddComponent<UILayoutComponent>();flow.Direction=horizontal?GameUI::Axis::Horizontal:GameUI::Axis::Vertical;flow.Gap=8;v.Content=content.GetUUID();
                for(int i=0;i<8;++i){auto item=m_Context->CreateEntity("Scroll item "+std::to_string(i+1));m_Context->Reparent(item,content,TransformPolicy::KeepLocal);auto &ir=item.AddComponent<UIRectComponent>();ir.FixedSize={160,40};if(horizontal)ir.HeightMode=GameUI::SizeMode::Fill;else ir.WidthMode=GameUI::SizeMode::Fill;
                    item.AddComponent<SpriteRendererComponent>(glm::vec4(.13f,.21f,.30f,1));item.AddComponent<TextComponent>().TextString="Item "+std::to_string(i+1);auto &style=item.AddComponent<UITextStyleComponent>();style.Size=18;style.Vertical=GameUI::Align::Center;ir.Padding=glm::vec4(6);auto &b=item.AddComponent<UIButtonComponent>();b.TabOrder=i;b.Action="item-"+std::to_string(i+1);}
                auto track=m_Context->CreateEntity("Scroll track");m_Context->Reparent(track,e,TransformPolicy::KeepLocal);auto &tr=track.AddComponent<UIRectComponent>();tr.FixedSize=horizontal?glm::vec2(0,10):glm::vec2(10,0);
                if(horizontal){tr.WidthMode=GameUI::SizeMode::Fill;tr.Anchor.y=1;tr.Offset.y=4;}else{tr.HeightMode=GameUI::SizeMode::Fill;tr.Anchor.x=1;tr.Offset.x=4;}
                track.AddComponent<SpriteRendererComponent>(glm::vec4(.20f,.25f,.30f,1));
                auto thumb=m_Context->CreateEntity("Scroll thumb");m_Context->Reparent(thumb,e,TransformPolicy::KeepLocal);thumb.AddComponent<UIRectComponent>().FixedSize={16,16};thumb.AddComponent<SpriteRendererComponent>(glm::vec4(.70f,.80f,.85f,1));
                if(horizontal){v.HorizontalTrack=track.GetUUID();v.HorizontalThumb=thumb.GetUUID();}else{v.VerticalTrack=track.GetUUID();v.VerticalThumb=thumb.GetUUID();}
            }
            if(kind==11||kind==12){
                bool vertical=kind==12;rect.FixedSize=vertical?glm::vec2(64,240):glm::vec2(280,48);rect.Padding=glm::vec4(8);
                e.AddComponent<SpriteRendererComponent>(glm::vec4(.07f,.10f,.15f,1));
                auto &b=e.AddComponent<UIButtonComponent>();b.Kind=GameUI::ControlKind::Slider;b.Action=vertical?"level":"volume";
                auto &v=e.AddComponent<UISliderComponent>();v.InitialValue=.5f;v.Direction=vertical?GameUI::FillDirection::Up:GameUI::FillDirection::Right;
                auto part=[&](const char *name,glm::vec4 color,bool thumb){auto child=m_Context->CreateEntity(name);m_Context->Reparent(child,e,TransformPolicy::KeepLocal);
                    auto &r=child.AddComponent<UIRectComponent>();r.Anchor=r.Pivot=glm::vec2(.5f);
                    r.FixedSize=thumb?glm::vec2(20,28):(vertical?glm::vec2(8,200):glm::vec2(240,8));
                    if(vertical&&thumb)r.FixedSize={28,20};
                    if(!thumb){if(vertical){r.HeightMode=GameUI::SizeMode::Fill;r.Anchor.y=r.Pivot.y=0;}else{r.WidthMode=GameUI::SizeMode::Fill;r.Anchor.x=r.Pivot.x=0;}}
                    child.AddComponent<SpriteRendererComponent>(color);return uint64_t(child.GetUUID());};
                v.Track=part("Slider track",{.22f,.27f,.33f,1},false);
                v.Fill=part("Slider fill",{.3f,.65f,.8f,1},false);
                v.Thumb=part("Slider thumb",{.95f,.95f,.85f,1},true);
            }
            if(kind==10){
                rect.FixedSize={280,24};rect.Padding=glm::vec4(3);e.AddComponent<SpriteRendererComponent>(glm::vec4(.08f,.12f,.18f,1));
                auto fill=m_Context->CreateEntity("Progress fill");m_Context->Reparent(fill,e,TransformPolicy::KeepLocal);
                auto &r=fill.AddComponent<UIRectComponent>();r.WidthMode=r.HeightMode=GameUI::SizeMode::Fill;r.FixedSize={};
                fill.AddComponent<SpriteRendererComponent>(glm::vec4(.35f,.75f,.65f,1));auto &p=e.AddComponent<UIProgressComponent>();p.Fill=fill.GetUUID();p.InitialValue=.5f;
            }
        }
        if(e.HasComponent<UIRectComponent>()&&!e.HasComponent<UIAppearanceComponent>())e.AddComponent<UIAppearanceComponent>();
        return SetSelectedEntity(e);
    }catch(const std::exception& error){return HierarchyFailed(error.what());}
}
void SceneHierarchyPanel::UIAddMenu(){
    if(ImGui::BeginMenu("Runtime UI")) {
        const char* names[]={"Canvas","Panel","Text","Button","Stack","Grid","Wrap","Screen","Checkbox / Toggle","Radio Group","Progress","Slider","Vertical Slider","ScrollView","Horizontal ScrollView","Dropdown","Dropdown option","Tabs","Tab and page","Selectable List","List row","Tooltip for selected control","Text Entry","Multiline Text Entry","Styled Button","Styled Text Entry","Styled Panel template"};
        for(size_t i=0;i<std::size(names);++i)if(ImGui::MenuItem(names[i]))AddUI(int(i));
        ImGui::EndMenu();
    }
}
bool SceneHierarchyPanel::DeleteSelected(DestroyPolicy policy,TransformPolicy mode) {
    auto entity=GetSelectedEntity();if(!entity)return false;
    return ConfirmDelete(m_Context->GetIdentity(),entity.GetUUID(),m_Context->GetSubtree(entity).size(),policy,mode);
}
void SceneHierarchyPanel::DrawAssetProperties(Entity entity)
{
    if (entity != m_SelectionContext)
    {
        FinishUIEdit();
        m_Pickers.clear();m_AssetPickers.clear();m_UIStatePickers={};m_UIFontInitialized=false;
        AssignSelection(entity);
    }
    DrawComponents(entity);
}
void SceneHierarchyPanel::OnImGuiRender()
{
    m_Focused=false;
    if(HierarchyVisible) {
        if (ImGui::Begin("Scene Hierarchy", &HierarchyVisible))
        {
            m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
            DrawHierarchy();
        }
        ImGui::End();
    }
    if(!PropertiesVisible){FinishUIEdit();return;}
    if (!ImGui::Begin("Properties",&PropertiesVisible)) { ImGui::End(); return; }
    m_Focused |= ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!m_GroupSelection.empty())
    {
        ImGui::Text("%zu entities selected", m_GroupSelection.size());
        ImGui::BeginDisabled(!CanEdit());
        ImGui::InputFloat3("World offset", &m_GroupOffset.x, "%.3f");
        if (ImGui::Button("Move selection"))
            TranslateSelection(m_GroupOffset);
        ImGui::EndDisabled();
        if (!m_HierarchyError.empty())
            ImGui::TextWrapped("%s", m_HierarchyError.c_str());
    }
    else if (auto entity = GetSelectedEntity())
    {
        DrawComponents(entity);
    }
    else {
        FinishUIEdit();
        ImGui::TextDisabled("Select an entity to edit its properties.");
    }
    ImGui::End();
}

bool SceneHierarchyPanel::SetSelectedEntity(Entity entity)
{
    m_GroupSelection.clear();
    m_GroupOffset = {};
    if(m_SelectionContext != entity){FinishUIEdit();m_ScriptClassChange.reset();m_SlotCopy={};}
    if (!entity.BelongsTo(m_Context.get()))
    {
        AssignSelection({});
        return false;
    }
    if (!m_Context || !entity || !m_Context->IsEntityValid(entity.GetUUID()))
    {
        AssignSelection({});
        return false;
    }
    if (m_SelectionContext != entity) {m_Pickers.clear();m_AssetPickers.clear();m_UIStatePickers={};m_UIFontInitialized=false;m_HierarchyError.clear();}
    AssignSelection(entity);
    RevealSelected();
    return true;
}

void SceneHierarchyPanel::ToggleEntitySelection(Entity entity)
{
    if (!entity || !entity.BelongsTo(m_Context.get()))
        return;
    auto group = m_GroupSelection;
    if (auto selected = GetSelectedEntity())
        group.insert(selected.GetUUID());
    const uint64_t id = entity.GetUUID();
    if (!group.erase(id))
        group.insert(id);
    SetSelectedEntity({});
    if (group.size() == 1)
        SetSelectedEntity(m_Context->GetEntityByUUID(*group.begin()));
    else
        m_GroupSelection = std::move(group);
}

bool SceneHierarchyPanel::TranslateSelection(const glm::vec3& offset)
{
    if (m_GroupSelection.empty() || offset == glm::vec3(0))
        return false;
    const auto group = m_GroupSelection;
    const glm::vec3 delta = offset;
    const bool applied = Structural("Move selection", [&] {
        for (auto id : group)
        {
            auto entity = m_Context->GetEntityByUUID(id);
            if (!entity)
                throw std::runtime_error("A selected entity has been removed");
            auto parent = m_Context->GetRelationship(entity).Parent;
            while (uint64_t(parent) && !group.count(parent))
                parent = m_Context->GetRelationship(m_Context->GetEntityByUUID(parent)).Parent;
            if (uint64_t(parent))
                continue;
            auto transform = m_Context->GetWorldTransform(entity);
            transform[3] += glm::vec4(delta, 0);
            m_Context->SetWorldTransform(entity, transform);
        }
        return true;
    });
    m_GroupSelection = group;
    if (applied)
        m_GroupOffset = {};
    return applied;
}

bool SceneHierarchyPanel::AssignSpriteTexture(SpriteRendererComponent &component,
                                              const std::filesystem::path &path)
{
    try
    {
        auto texture = Texture2D::Create(path.generic_u8string());
        component.SetTexture(std::move(texture));
        return true;
    }
    catch (const std::runtime_error &error)
    {
        HZ_ERROR("Texture assignment '{}': {}", path.generic_u8string(), error.what());
        return false;
    }
}

static bool SamePhysics(const Rigidbody2DComponent& a,const Rigidbody2DComponent& b){return a.Type==b.Type && a.FixedRotation==b.FixedRotation && a.GravityScale==b.GravityScale;}
static bool SamePhysics(const BoxCollider2DComponent& a,const BoxCollider2DComponent& b){return a.Offset==b.Offset && a.Size==b.Size && a.Density==b.Density && a.Friction==b.Friction && a.Restitution==b.Restitution && a.RestitutionThreshold==b.RestitutionThreshold;}
static bool SamePhysics(const CircleCollider2DComponent& a,const CircleCollider2DComponent& b){return a.Offset==b.Offset && a.Radius==b.Radius && a.Density==b.Density && a.Friction==b.Friction && a.Restitution==b.Restitution && a.RestitutionThreshold==b.RestitutionThreshold;}
template <typename T, typename UIFunction>
static void DrawComponentBody(const std::string &name, Entity entity, std::map<std::string,bool>& sections,std::set<std::string>& restore,UIFunction uiFunction, const std::function<void(const std::string&)>& report = {}, const std::function<void()> &beforeRemove = {},const std::function<void()>& remove = {})
{
    const ImGuiTreeNodeFlags treeNodeFlags =
        ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth |
        ImGuiTreeNodeFlags_AllowItemOverlap | ImGuiTreeNodeFlags_FramePadding;
    if (entity.HasComponent<T>())
    {
        ImGui::PushID(name.c_str());
        auto &component = entity.GetComponent<T>();
        ImVec2 contentRegionAvailable = ImGui::GetContentRegionAvail();

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{4, 4});
        float lineHeight = GImGui->Font->FontSize + GImGui->Style.FramePadding.y * 2.0f;
        ImGui::Separator();
        if(restore.erase(name))ImGui::SetNextItemOpen(sections[name],ImGuiCond_Always);
        bool open = ImGui::TreeNodeEx("##component", treeNodeFlags, "%s", name.c_str());
        sections[name]=open;
        ImGui::PopStyleVar();
        bool removeComponent = false;
        // The expanded camera puts all component commands in its own header.
        if (!std::is_same_v<T, TransformComponent> && !(open && std::is_same_v<T, CameraComponent>))
        {
            ImGui::SameLine(std::max(0.f, contentRegionAvailable.x - lineHeight));
            if (ImGui::SmallButton("..."))
                ImGui::OpenPopup("ComponentSettings");
            PropertyUI::Help("Component actions");
            if (ImGui::BeginPopup("ComponentSettings"))
            {
                removeComponent = ImGui::MenuItem("Remove component");
                ImGui::EndPopup();
            }
        }

        if (open)
        {
            if constexpr(std::is_same_v<T,Rigidbody2DComponent> || std::is_same_v<T,BoxCollider2DComponent> || std::is_same_v<T,CircleCollider2DComponent>) {
                auto proposed=component;uiFunction(proposed);
                if(!SamePhysics(component,proposed))try{entity.AddOrReplaceComponent<T>(proposed);}catch(const std::exception& error){if(report)report(error.what());}
            } else uiFunction(component);
            ImGui::TreePop();
        }

        if (removeComponent)
        {
            if(beforeRemove)beforeRemove();
            if(remove)remove();else entity.RemoveComponent<T>();
        }
        ImGui::PopID();
    }
}

template<class F>
void SceneHierarchyPanel::DrawScopedValues(Entity entity, UIEditValues::Scope scope,
                                           const std::string& name, F draw)
{
    try
    {
        const auto document = m_Context;
        const auto target = entity.GetUUID();
        const auto before = UIEditValues::Capture(entity, scope);
        UIEditCommand guard(*document, target, name, before);
        auto proposed = before;
        PropertyUI::EditActivity activity;
        {
            PropertyUI::ActivityScope observation(activity);
            draw(proposed);
        }
        if (document != m_Context || GetSelectedEntity() != entity)
            throw std::runtime_error("Inspector target changed. Retry in the current document.");
        if (before.Same(proposed) && !activity.Deactivated) return;
        if (!CanEdit(true)) return;
        if (before.Script && before.Script->ClassName != proposed.Script->ClassName)
        {
            activity.Label = "Class";
            activity.Changed = activity.Committed = true;
        }
        guard.Check(*document);
        if (!m_UIInspectorEdit.Edit(*document, m_History, target, name, before,
                                    std::move(proposed), activity, ImGui::GetActiveID()))
            HierarchyFailed(m_UIInspectorEdit.Error());
        else
            m_HierarchyError.clear();
    }
    catch (const std::exception& error)
    {
        HierarchyFailed(error.what());
    }
}

template <class T, class F>
void SceneHierarchyPanel::DrawComponent(const std::string &name, Entity entity,
                                        std::map<std::string, bool> &sections,
                                        std::set<std::string> &restore, F ui,
                                        std::function<void(const std::string &)> report,
                                        std::function<void()> beforeRemove)
{
    const auto id = uint64_t(entity.GetUUID());
    DrawComponentBody<T>(
        name, entity, sections, restore, [&](T& component) {
            if constexpr (std::is_same_v<T, ScriptComponent>)
            {
                if (m_Context->IsRunning())
                    ImGui::TextWrapped("Runtime script values are temporary. Stop Play to edit authored fields.");
                else
                    DrawScopedValues(entity, UIEditValues::Scope::Script, name,
                                     [&](UIEditValues& values) { ui(*values.Script); });
            }
            else if constexpr (std::is_same_v<T, CharacterControllerComponent>)
                DrawScopedValues(entity, UIEditValues::Scope::Controller, name,
                                 [&](UIEditValues& values) { ui(*values.Controller); });
            else
                ui(component);
        }, report, beforeRemove, [this, id, name] {
            Structural("Remove " + name, [&] { return RemoveAuthoredComponent<T>(id); });
        });
}
void SceneHierarchyPanel::RestoreHistorySelection(uint64_t id)
{
    m_ScriptClassChange.reset();
    m_GroupSelection.clear();
    m_GroupOffset = {};
    AssignSelection({});
    m_Pickers.clear();m_AssetPickers.clear();
    m_UIStatePickers = {};
    m_UIFontInitialized = false;
    m_SectionEntity = 0;
    m_Reveal.clear();
    m_DragHover = 0;
    AssignSelection(m_Context ? m_Context->GetEntityByUUID(id) : Entity{});
    try
    {
        RevealSelected();
    }
    catch (const std::bad_alloc &)
    {
        m_Reveal.clear();
    }
}
bool SceneHierarchyPanel::Structural(const std::string &name,
                                     const std::function<bool()> &operation)
{
    if (!m_Context || !CanEdit(true))
        return false;
    if (m_Structuring)
        return operation();
    FinishUIEdit(false);
    if (BeforeStructure)
        BeforeStructure();
    if (ImGui::GetCurrentContext())
        ImGui::ClearActiveID();
    const auto document = m_Context;
    auto *history = m_History;
    auto selected = GetSelectedEntity();
    const auto id = selected ? uint64_t(selected.GetUUID()) : 0;
    if (history && history->Active())
        return HierarchyFailed("Finish or cancel the active transaction before changing structure");
    try
    {
        auto staged = Scene::CopyForAuthoring(document);
        m_Context = staged;
        m_History = nullptr;
        m_Structuring = true;
        AssignSelection(staged->GetEntityByUUID(id));
        bool ok = false;
        uint64_t result = 0;
        try
        {
            ok = operation();
            // Normalize only newly introduced components in the disposable edit.
            // Never rewrite existing roles on load, restore, or an unrelated edit.
            if (ok) {
                std::vector<uint64_t> added;
                for (auto cameraID : PrimaryIDs(*staged)) {
                    auto original = document->GetEntityByUUID(cameraID);
                    if (!original || !original.HasComponent<CameraComponent>())
                        added.push_back(cameraID);
                }
                if (added.size() > 1 || !document->GetAllEntitiesWith<CameraComponent>().empty())
                    for (auto cameraID : added)
                        staged->GetEntityByUUID(cameraID).GetComponent<CameraComponent>().Primary = false;
            }
            auto e = GetSelectedEntity();
            result = e ? uint64_t(e.GetUUID()) : 0;
        }
        catch (...)
        {
            m_Context = document;
            m_History = history;
            m_Structuring = false;
            RestoreHistorySelection(id);
            throw;
        }
        m_Context = document;
        m_History = history;
        m_Structuring = false;
        RestoreHistorySelection(id);
        if (!ok)
            throw std::runtime_error(m_HierarchyError.empty() ? "Structural operation rejected"
                                                              : m_HierarchyError);
        auto command = CreateScope<StructuralCommand>(document, staged, name, id, result);
        staged.reset();
        // Detached previews/tools have no retained document history and advertise
        // no Undo. Real scene/prefab panels bind their document-owned service.
        DocumentHistory transient;
        auto *owner = history ? history : &transient;
        if (!history)
            owner->Bind(document->GetIdentity());
        AssignSelection({});
        m_Pickers.clear();m_AssetPickers.clear();
        m_UIStatePickers = {};
        if (!owner->Execute(*document, std::move(command)))
        {
            RestoreHistorySelection(id);
            return HierarchyFailed(owner->Diagnostic());
        }
        RestoreHistorySelection(owner->Selection().value_or(id));
        m_HierarchyError.clear();
        return true;
    }
    catch (const std::exception &error)
    {
        m_Context = document;
        m_History = history;
        m_Structuring = false;
        RestoreHistorySelection(id);
        return HierarchyFailed(error.what());
    }
}

std::vector<uint64_t> SceneHierarchyPanel::PrimaryIDs(Scene& scene)
{
    std::vector<uint64_t> ids;
    for (auto handle : scene.GetAllEntitiesWith<CameraComponent>()) {
        Entity e(handle, &scene);
        if (scene.IsEntityValid(e.GetUUID()) && e.GetComponent<CameraComponent>().Primary)
            ids.push_back(e.GetUUID());
    }
    return ids;
}

bool SceneHierarchyPanel::SetCameraRole(uint64_t target, bool primary)
{
    return Structural(primary ? "Make primary" : "Clear primary", [&] {
        auto chosen = m_Context->GetEntityByUUID(target);
        if (!chosen || !chosen.HasComponent<CameraComponent>())
            throw std::runtime_error("Camera no longer available");
        if (primary)
            for (auto id : PrimaryIDs(*m_Context))
                m_Context->GetEntityByUUID(id).GetComponent<CameraComponent>().Primary = false;
        chosen.GetComponent<CameraComponent>().Primary = primary;
        return true;
    });
}

static std::string CameraPath(Scene& scene, uint64_t id)
{
    auto camera = scene.GetEntityByUUID(id);
    std::string path = camera.GetName() + " · " + std::to_string(id);
    for (size_t depth = 0; depth < Scene::MaxDepth; ++depth) {
        camera = scene.GetEntityByUUID(scene.GetRelationship(camera).Parent);
        if (!camera) break;
        path = camera.GetName() + " / " + path;
    }
    return path;
}

bool SceneHierarchyPanel::DrawCameraConflict()
{
    if (!m_Context) return false;
    auto flags = PrimaryIDs(*m_Context);
    if (flags.size() < 2) return false;
    ImGui::TextWrapped("%zu primary cameras · Choose one to keep", flags.size());
    for (auto id : flags) ImGui::TextWrapped("%s", CameraPath(*m_Context,id).c_str());
    ImGui::BeginDisabled(!CanEdit(false));
    for (auto id : flags) {
        ImGui::PushID(std::to_string(id).c_str());
        if (ImGui::SmallButton("Use this camera")) SetCameraRole(id, true);
        ImGui::PopID();
        ImGui::TextWrapped("%s", CameraPath(*m_Context,id).c_str());
    }
    ImGui::EndDisabled();
    return true;
}

void SceneHierarchyPanel::FinishUIEdit(bool cancel)
{
    if(m_Context)m_UIInspectorEdit.Finish(*m_Context,m_History,cancel);
}
template<class T,class F>
void SceneHierarchyPanel::DrawUIComponent(const std::string &name,Entity entity,
    std::map<std::string,bool> &sections,std::set<std::string> &restore,F ui,
    std::function<void(const std::string&)> report)
{
    if(!m_Context || !entity.BelongsTo(m_Context.get()) || !entity || !m_Context->IsEntityValid(entity.GetUUID()))return;
    if (!std::is_same_v<T, TextComponent> && !std::is_same_v<T, TransformComponent> &&
        !std::is_same_v<T, SpriteRendererComponent> &&
        !std::is_same_v<T, CircleRendererComponent> && !std::is_same_v<T, CameraComponent> &&
        !std::is_same_v<T, MeshRendererComponent> &&
        !std::is_same_v<T, DirectionalLightComponent> && !std::is_same_v<T, PointLightComponent> && !std::is_same_v<T, SpotLightComponent> &&
        !std::is_same_v<T, RectLightComponent> && !std::is_same_v<T, ReflectionProbeComponent> &&
        !entity.HasComponent<UIRectComponent>() &&
        !entity.HasComponent<UICanvasComponent>())
    {
        DrawComponent<T>(name,entity,sections,restore,ui,report);return;
    }
    DrawComponent<T>(name,entity,sections,restore,[&](auto &component){
        try {
            const auto document=m_Context;
            const auto target=entity.GetUUID();
            auto before=UIEditValues::Capture(entity),proposed=before;
            UIEditCommand guard(*document,target,name,before);
            auto draft=component;
            const bool styled=before.Appearance&&before.Appearance->Styled;
            if(styled){
                ApplyUIStyle(draft,document->GetUIPresentation(target));
                uint32_t groups=0;
                if constexpr(std::is_same_v<T,UIRectComponent>)groups=UIStyleBit(UIStyleGroup::Padding);
                if constexpr(std::is_same_v<T,UITextStyleComponent>)groups=UIStyleBit(UIStyleGroup::Size);
                if constexpr(std::is_same_v<T,TextComponent>)groups=UIStyleBit(UIStyleGroup::Font)|UIStyleBit(UIStyleGroup::Foreground)|UIStyleBit(UIStyleGroup::Spacing);
                if constexpr(std::is_same_v<T,SpriteRendererComponent>)groups=UIStyleBit(UIStyleGroup::Background)|UIStyleBit(UIStyleGroup::Image);
                if constexpr(std::is_same_v<T,UIButtonComponent>)groups=UIStyleBit(UIStyleGroup::States);
                if constexpr(std::is_same_v<T,UINineSliceComponent>)groups=UIStyleBit(UIStyleGroup::Slice);
                if constexpr(std::is_same_v<T,UITextEntryComponent>)groups=UIStyleBit(UIStyleGroup::Caret)|UIStyleBit(UIStyleGroup::Selection);
                std::string origins;for(unsigned i=0;i<unsigned(UIStyleGroup::Count);++i)if(groups&UIStyleBit(UIStyleGroup(i))){if(!origins.empty())origins+=" | ";origins+=UIStyleGroupName(UIStyleGroup(i));origins+=(before.Appearance->Overrides&UIStyleBit(UIStyleGroup(i)))?": local":": style";}
                if(!origins.empty()){ImGui::PushTextWrapPos(0);ImGui::TextDisabled("%s",origins.c_str());ImGui::PopTextWrapPos();}
            }
            const auto shown=draft;
            PropertyUI::EditActivity activity;
            {PropertyUI::ActivityScope observation(activity);ui(draft);}
            if(m_Context!=document || GetSelectedEntity()!=entity)
                throw std::runtime_error("UI document or selection changed while editing; retry in the current Inspector");
            guard.Check(*document);
            if(styled){auto local=component;auto groups=MergeUIStyleEdit(entity,shown,draft,local);if constexpr(std::is_same_v<T,UIAppearanceComponent>)local.Overrides|=groups;draft=std::move(local);proposed.Appearance->Overrides|=groups;}
            proposed.Set(draft);
            const bool changed=!before.Same(proposed);
            if(!m_UIInspectorEdit.Edit(*document,m_History,target,name,before,
                std::move(proposed),activity,ImGui::GetActiveID()))m_HierarchyError=m_UIInspectorEdit.Error();
            else if(changed)m_HierarchyError.clear();
        }catch(const std::exception &error){m_HierarchyError=error.what();if(report)report(error.what());}
    },report,[this]{FinishUIEdit(false);});
}
void SceneHierarchyPanel::BeginSlotCopy(uint64_t slot, const std::filesystem::path& source, bool local)
{
    m_SlotCopy={};
    auto entity=GetSelectedEntity();
    if (!entity || !entity.HasComponent<MeshRendererComponent>() || !m_Context->GetAssets()) return;
    auto& copy=m_SlotCopy;
    copy.Target=entity.GetUUID();
    copy.Document=m_Context->GetIdentity();
    copy.Lifetime=m_Context->GetAuthoringLifetime(copy.Target);
    copy.Version=m_Context->GetAuthoringComponentVersion(copy.Target,typeid(MeshRendererComponent));
    copy.Epoch=m_Context->GetAssets()->Epoch();
    copy.Mesh=entity.GetComponent<MeshRendererComponent>().Mesh;
    copy.Slot=slot;
    copy.Source=source;
    copy.Local=local;
    copy.Destination="Materials/MaterialCopy.hmat";
}

bool SceneHierarchyPanel::ApplySlotCopy()
{
    auto& copy=m_SlotCopy;
    if (!copy.Retained.empty()) return false;
    try {
        auto entity=GetSelectedEntity();
        auto assets=m_Context ? m_Context->GetAssets() : nullptr;
        if (!assets || !Project::GetActive() || Project::GetActive()->GetAssets()!=assets ||
            !CanEdit() || (Availability && !Availability(EditorAction::EditAsset)) ||
            !m_History || m_History->Active() || m_History->Identity()!=copy.Document ||
            m_Context->GetIdentity()!=copy.Document || copy.Epoch!=assets->Epoch() ||
            !entity || entity.GetUUID()!=copy.Target || !entity.HasComponent<MeshRendererComponent>() ||
            copy.Lifetime!=m_Context->GetAuthoringLifetime(copy.Target) ||
            copy.Version!=m_Context->GetAuthoringComponentVersion(copy.Target,typeid(MeshRendererComponent)))
            throw std::runtime_error("Selection or assets changed. Close this form and try again.");

        const auto& binding=entity.GetComponent<MeshRendererComponent>();
        const auto mesh=assets->Mesh(copy.Mesh);
        if (!mesh.Accepted || !mesh.Error.empty() || binding.Mesh!=copy.Mesh)
            throw std::runtime_error("The mesh changed. Refresh before copying.");
        const auto& slots=mesh.Accepted->Definition.Slots;
        const auto slot=std::find_if(slots.begin(),slots.end(),[&](const auto& value){ return value.ID==copy.Slot; });
        const auto local=binding.Materials.find(copy.Slot);
        if (slot==slots.end() || copy.Local!=(local!=binding.Materials.end()) ||
            (copy.Local ? local->second : slot->Material)!=copy.Source)
            throw std::runtime_error("The slot assignment changed. Check the source and try again.");
        const auto accepted=assets->Material(copy.Source);
        MaterialDocument saved(assets);
        saved.Open(copy.Source);
        if (!accepted.Accepted || !accepted.Error.empty() || !(saved.Draft()==*accepted.Accepted))
            throw std::runtime_error("The saved material changed. Refresh before copying.");

        auto material=saved.Draft();
        material.Name+=" copy";
        const auto target=std::filesystem::u8path(copy.Destination);
        auto before=UIEditValues::Capture(entity);
        auto next=before;
        next.Mesh->Materials[copy.Slot]=target;
        auto command=CreateScope<UIEditCommand>(*m_Context,copy.Target,"Assign local material",std::move(before));
        auto* edit=command.get();
        // CreateNew is the irreversible boundary. This file remains valid
        // independently of history, assignment failure and later Undo.
        MaterialDocument(assets).Create(target,material);
        copy.Retained=target;
        if (!m_History->Begin(*m_Context,std::move(command))) throw std::runtime_error(m_History->Diagnostic());
        try {
            std::string reason;
            if (!edit->Preview(*m_Context,std::move(next),reason)) throw std::runtime_error(reason);
            if (!m_History->Commit(*m_Context)) throw std::runtime_error(m_History->Diagnostic());
        } catch (...) {
            m_History->Cancel(*m_Context);
            throw;
        }
        copy={};
        return true;
    } catch (const std::exception& error) {
        copy.Error=error.what();
        if (!copy.Retained.empty()) {
            copy.Error="Created "+copy.Retained.generic_u8string()+". Assignment failed. "+copy.Error;
            if (ReportError) ReportError(copy.Error);
        }
        return false;
    }
}

void SceneHierarchyPanel::DrawLights(Entity entity, Entity& reveal)
{
    if (!entity.HasComponent<DirectionalLightComponent>() && !entity.HasComponent<PointLightComponent>() &&
        !entity.HasComponent<SpotLightComponent>() && !entity.HasComponent<RectLightComponent>()) return;
    const auto selected = uint64_t(entity.GetUUID());
    const auto* maps = ViewShadowMaps ? ViewShadowMaps() : nullptr;
    const bool path = PathViewActive && PathViewActive();
    const float unit = ImGui::GetFontSize();
    const float one = 1.f, two = 2.f, ten = 10.f;
    auto number = [&](const char* key, const char* label, float& value, float step, float lo, float hi,
                      const float& reset, const char* help, const char* format = "%.4g") {
        PropertyUI::Row row(key, label, {help, nullptr, nullptr, unit * 7});
        row.Width(true);
        auto edit = row.Result(ImGui::DragFloat("##value", &value, step, lo, hi, format,
                               ImGuiSliderFlags_NoRoundToFormat | ImGuiSliderFlags_AlwaysClamp));
        if (row.Reset(true)) { value = reset; return true; }
        return edit.Changed;
    };
    auto color = [&](auto& light) {
        glm::vec4 swatch(light.Color, 1);
        if (PropertyUI::Color("light-color", "Color", &swatch.x,
                              {"sRGB swatch stored as linear Rec.709", nullptr, nullptr, unit * 9}, false))
            light.Color = glm::vec3(swatch);
    };
    auto strength = [&](auto& light) {
        color(light);
        number("intensity", "Intensity", light.Intensity, .05f, 0, 1000, one,
               "Relative intensity. Double-click to enter an exact value.");
    };
    auto show = [&](Entity other, const char* type, const char* state) {
        if (!other) return;
        auto id = uint64_t(other.GetUUID());
        ImGui::PushID(type);
        ImGui::PushID(int(entt::entity(other)));
        if (id == selected) ImGui::TextDisabled("Selected");
        else if (ImGui::SmallButton("Select")) reveal = other;
        PropertyUI::WrapButton("Lamp");
        ImGui::TextWrapped("%s", other.GetName().c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nEntity %llu", other.GetName().c_str(), (unsigned long long)id);
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s · %04llx%s%s", type, (unsigned long long)(id & 0xffff),
                            *state ? " · " : "", state);
        ImGui::PopTextWrapPos();
        ImGui::PopID();
        ImGui::PopID();
    };
    DrawUIComponent<DirectionalLightComponent>("Directional Light", entity, m_Sections, m_RestoreSections, [&](auto& light) {
        PropertyUI::Checkbox("enabled", "Enabled", light.Enabled);
        const auto& scene = m_Context->Presentation();
        const auto& day = scene.Daylight;
        const bool linked = day.Linked && day.Sun == selected;
        if (!linked) strength(light);
        PropertyUI::ReadOnly("owner", "Source", linked ? "Linked daylight" : "Transform · local -Z",
            {linked ? "Daylight supplies direction and intensity. Rotation applies when unlinked."
                    : "Rotate to aim. Moving the light does not change the direction."});
        if (OpenSceneSettings && ImGui::SmallButton(linked ? "Edit sun path" : "Environment...")) OpenSceneSettings(1);
        if (OpenSceneSettings) {
            PropertyUI::WrapButton("Shadows...");
            if (ImGui::SmallButton("Shadows...")) OpenSceneSettings(4);
        }
        const auto conflict = m_Context->DaylightProblem();
        unsigned keys = 0;
        for (auto h : m_Context->GetAllEntitiesWith<DirectionalLightComponent>())
            keys += Entity(h, m_Context.get()).GetComponent<DirectionalLightComponent>().Enabled;
        if (keys > 1 || !conflict.empty()) {
            PropertyUI::Validation(conflict.empty() ? "Keep one directional light enabled." : conflict.c_str());
            for (auto h : m_Context->GetAllEntitiesWith<DirectionalLightComponent>()) {
                Entity other(h, m_Context.get());
                if (other != entity && other.GetComponent<DirectionalLightComponent>().Enabled) show(other, "Directional", "");
            }
        } else if (!light.Enabled) ImGui::TextDisabled("Light disabled");
        else if (path) ImGui::TextWrapped("Path tracing samples visibility. Cascades apply to Raster.");
        else if (!maps || light.Enabled != entity.GetComponent<DirectionalLightComponent>().Enabled ||
                 (!linked && (light.Intensity != entity.GetComponent<DirectionalLightComponent>().Intensity ||
                              light.Color != entity.GetComponent<DirectionalLightComponent>().Color)))
            ImGui::TextDisabled("Raster status unavailable");
        else if (maps->Sun == selected) {
            char value[96];
            auto triple = [&](const char* key, const char* label, glm::vec3 v) {
                std::snprintf(value, sizeof(value), "%.3g   %.3g   %.3g", v.x, v.y, v.z);
                PropertyUI::ReadOnly(key, label, value);
            };
            triple("travel", "Direction", maps->Travel);
            triple("rgb", "Direct RGB", maps->Incident);
            PropertyUI::ReadOnly("maps", "Raster", maps->Cascades ? "4 cascades" : "Cascades off");
        } else if (linked && EvaluateSun(day, m_Context->SolarTime()).Elevation <= 0)
            ImGui::TextWrapped("Sun at or below horizon · no direct light");
        else ImGui::TextDisabled("No direct sun in this view");
        if (linked && ImGui::TreeNode("When unlinked")) {
            strength(light);
            ImGui::TreePop();
        }
    });
    auto allocated = [&](uint64_t id, bool point, bool rectangle) {
        if (point) return maps->Point == id;
        const auto& slots = rectangle ? maps->Panels : maps->Spots;
        return std::find(slots.begin(), slots.end(), id) != slots.end();
    };
    auto shadows = [&](auto& light) {
        using T = std::decay_t<decltype(light)>;
        constexpr bool point = std::is_same_v<T, PointLightComponent>;
        constexpr bool panel = std::is_same_v<T, RectLightComponent>;
        {
            PropertyUI::Row row("cast-shadows", "Shadows",
                                {"Request a raster map. Path tracing samples visibility separately."});
            row.Result(ImGui::Checkbox("##request", &light.CastShadows), true);
            const char* state = light.CastShadows ? "Requested" : "Off";
            PropertyUI::WrapButton(state);
            ImGui::TextDisabled("%s", state);
        }
        const auto& actual = entity.GetComponent<T>();
        bool pending = actual.Enabled != light.Enabled || actual.CastShadows != light.CastShadows ||
                       actual.Intensity != light.Intensity || actual.Color != light.Color;
        if constexpr (panel) pending |= actual.Width != light.Width || actual.Height != light.Height ||
                                        actual.NormalizePower != light.NormalizePower;
        const bool zero = light.Intensity * light.Color == glm::vec3(0);
        bool contest = false;
        if (!light.Enabled) ImGui::TextDisabled("Light disabled");
        else if (path) ImGui::TextWrapped("Path tracing samples visibility. Maps apply to Raster.");
        else if (!maps || pending) ImGui::TextDisabled("Raster status unavailable");
        else {
            const char* reason = nullptr;
            if constexpr (panel)
                for (const auto& rejected : maps->RejectedPanels)
                    if (rejected.first == selected) reason = rejected.second.c_str();
            if (reason) {
                PropertyUI::Validation("Light excluded from this view");
                ImGui::TextWrapped("%s", reason);
                contest = light.CastShadows;
            } else if (allocated(selected, point, panel)) {
                PropertyUI::ReadOnly("maps", "Raster", zero ? "Mapped · zero output" :
                    point ? "Point map · 6 faces" : panel ? "Center map · 512 px" : "Spot map");
            } else if (zero) ImGui::TextDisabled("Zero output · no map");
            else if (light.CastShadows) {
                PropertyUI::Validation("Lighting active · no free map");
                contest = true;
            }
            if ((contest || light.CastShadows) &&
                ImGui::TreeNodeEx("Map requests", contest ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
                unsigned requests = 0, mapped = 0;
                struct Peer { Entity Target; const char* Kind; const char* State; };
                std::vector<Peer> peers;
                auto list = [&](auto component, const char* name) {
                    using U = decltype(component);
                    for (auto h : m_Context->GetAllEntitiesWith<U>()) {
                        Entity e(h, m_Context.get());
                        const auto& source = e.GetComponent<U>();
                        if (!source.Enabled || !source.CastShadows) continue;
                        ++requests;
                        const bool assigned = allocated(e.GetUUID(), point, std::is_same_v<U, RectLightComponent>);
                        mapped += assigned;
                        if (e == entity && std::is_same_v<T, U>) continue;
                        const bool dark = source.Intensity * source.Color == glm::vec3(0);
                        peers.push_back({e, name, assigned ? "Mapped" : dark ? "Zero output" : "No map"});
                    }
                };
                if constexpr (point) list(PointLightComponent{}, "Point");
                else {
                    list(SpotLightComponent{}, "Spot");
                    list(RectLightComponent{}, "Rectangle");
                }
                ImGui::TextWrapped("%u requested · %u / %u mapped", requests, mapped, point ? 1u : MaxSpotShadows);
                if (contest && !reason && !peers.empty())
                    ImGui::TextWrapped("Turn off Shadows on another light to free a map.");
                for (const auto& peer : peers) show(peer.Target, peer.Kind, peer.State);
                ImGui::TreePop();
            }
        }
        if (light.CastShadows && ImGui::TreeNode("Shadow settings")) {
            if constexpr (panel) {
                ImGui::TextWrapped("The center map approximates a hard shadow. Light can leak beyond 64 units or 80° from the axis.");
            } else {
                int resolution = light.ShadowResolution == 256 ? 0 : light.ShadowResolution == 512 ? 1 : 2;
                if (PropertyUI::Combo("size", point ? "Face size" : "Map size", resolution,
                                      point ? "256 px\0" "512 px\0" : "256 px\0" "512 px\0" "1024 px\0"))
                    light.ShadowResolution = 256u << resolution;
            }
            ImGui::TreePop();
        }
    };
    auto local = [&](auto& light) {
        PropertyUI::Checkbox("enabled", "Enabled", light.Enabled);
        strength(light);
        float range = light.Range;
        if (number("range", "Range", range, .05f, .01f, 10000, ten,
                   "World units. Falloff reaches zero at the edge. Scale does not change range.", "%.4g world units"))
            LightEditing::Range(light, range);
    };
    DrawUIComponent<PointLightComponent>("Point Light", entity, m_Sections, m_RestoreSections, [&](auto& light) {
        local(light);
        if (!PrefabDocument) ImGui::TextDisabled("R   Drag range in the viewport");
        shadows(light);
    });
    DrawUIComponent<SpotLightComponent>("Spot Light", entity, m_Sections, m_RestoreSections, [&](auto& light) {
        local(light);
        float outer = glm::degrees(light.OuterCone);
        if (number("outer", "Outer", outer, .1f, .1f, 89, 30, "Outer half angle from local -Z.", "%.2f°"))
            LightEditing::Cone(light, true, glm::radians(outer));
        float inner = glm::degrees(light.InnerCone);
        if (number("inner", "Inner", inner, .1f, 0, glm::degrees(LightEditing::MaxInnerCone(light)), 20,
                   "Inner half angle from local -Z. The outer angle limits the inner cone.", "%.2f°"))
            LightEditing::Cone(light, false, glm::radians(inner));
        if (!PrefabDocument) ImGui::TextDisabled("R   Drag half angles in the viewport");
        shadows(light);
    });
    DrawUIComponent<RectLightComponent>("Rectangle Light", entity, m_Sections, m_RestoreSections, [&](auto& light) {
        PropertyUI::Checkbox("enabled", "Enabled", light.Enabled);
        color(light);
        number("intensity", light.NormalizePower ? "Power" : "Radiance", light.Intensity, .05f, 0,
               light.NormalizePower ? 1.e12f : 1000.f, one, light.NormalizePower ?
               "A larger surface spreads the same power across more area." :
               "A larger surface emits more total power at the same radiance.");
        if (number("width", "Width", light.Width, .02f, .001f, 10000.f, two, "Local width. Press R to resize."))
            light.Width = LightEditing::PanelSize(light.Width);
        if (number("height", "Height", light.Height, .02f, .001f, 10000.f, one, "Local height. Press R to resize."))
            light.Height = LightEditing::PanelSize(light.Height);
        try {
            auto shape = light;
            shape.Intensity = 0; // Keep dimensions editable if power is too high.
            const auto panel = ResolveRectLight(shape, m_Context->GetWorldTransform(entity));
            char size[64];
            std::snprintf(size, sizeof(size), "%.4g × %.4g", glm::length(panel.X), glm::length(panel.Y));
            PropertyUI::ReadOnly("world-size", "World size", size);
            int mode = light.NormalizePower ? 1 : 0;
            if (PropertyUI::Combo("mode", "Keep", mode, "Radiance\0Power\0")) light.SetPowerMode(mode == 1, panel.Area);
        } catch (const std::runtime_error& error) {
            if (!maps || std::none_of(maps->RejectedPanels.begin(), maps->RejectedPanels.end(),
                    [&](const auto& rejected) { return rejected.first == selected && rejected.second == error.what(); }))
                ImGui::TextWrapped("%s", error.what());
        }
        if (!PrefabDocument) ImGui::TextDisabled("R   Resize from any edge");
        shadows(light);
    });
}

void SceneHierarchyPanel::DrawComponents(Entity entity)
{
    if (!entity || !m_Context || !entity.BelongsTo(m_Context.get()) || !m_Context->IsEntityValid(entity.GetUUID()))return;
    const auto document=m_Context; // keep the observed scene alive through modal property callbacks
    m_UIInspectorEdit.Poll(*m_Context,m_History,entity.GetUUID(),CanEdit(),!ImGui::GetIO().AppFocusLost,ImGui::IsKeyPressed(ImGuiKey_Escape,false),ImGui::GetActiveID());
    if(m_SectionEntity!=uint64_t(entity.GetUUID())){m_Sections.clear();m_RestoreSections.clear();m_UIEmphasisNotice.clear();m_SectionEntity=entity.GetUUID();}
    ImGui::PushID(std::to_string(m_Context->GetIdentity()).c_str());
    ImGui::PushID(std::to_string(uint64_t(entity.GetUUID())).c_str());
    const bool editable = CanEdit();
    if (!editable)
        ImGui::TextWrapped("%s", Availability ? Availability(EditOperation).Reason
                                              : "Stop Play to edit authored content");
    ImGui::BeginDisabled(!editable);
    if (entity.HasComponent<TagComponent>())
        PropertyUI::Text("tag", "Name", entity.GetComponent<TagComponent>().Tag);

    if (ImGui::Button("Add Component"))
    {
        m_ComponentFilter.Clear();
        ImGui::OpenPopup("AddComponent");
    }

    if (ImGui::BeginPopup("AddComponent"))
    {
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(230.f);
        if (ImGui::InputTextWithHint("##component-search", "Find a component...", m_ComponentFilter.InputBuf, sizeof(m_ComponentFilter.InputBuf)))
            m_ComponentFilter.Build();
        ImGui::Separator();
        m_ComponentMatches = false;
        DisplayAddComponentEntry<CameraComponent>("Camera");
        DisplayAddComponentEntry<ScriptComponent>("Script");
        DisplayAddComponentEntry<SpriteRendererComponent>("Sprite Renderer");
        if (entity.HasComponent<SpriteRendererComponent>())
            DisplayAddComponentEntry<SpriteAnimationComponent>("Sprite Animation");
        DisplayAddComponentEntry<CircleRendererComponent>("Circle Renderer");
        DisplayAddComponentEntry<MeshRendererComponent>("Mesh Renderer");
        DisplayAddComponentEntry<DirectionalLightComponent>("Directional Light");
        DisplayAddComponentEntry<PointLightComponent>("Point Light");
        DisplayAddComponentEntry<SpotLightComponent>("Spot Light");
        DisplayAddComponentEntry<RectLightComponent>("Rectangle Light");
        DisplayAddComponentEntry<ReflectionProbeComponent>("Reflection Probe");
        DisplayAddComponentEntry<Rigidbody2DComponent>("Rigidbody 2D");
        DisplayAddComponentEntry<BoxCollider2DComponent>("Box Collider 2D");
        DisplayAddComponentEntry<StaticCollider3DComponent>("Collider 3D");
        DisplayAddComponentEntry<CharacterControllerComponent>("Character Controller");
        DisplayAddComponentEntry<CapsuleProbe3DComponent>("Capsule Probe 3D");
        DisplayAddComponentEntry<CircleCollider2DComponent>("Circle Collider 2D");
        DisplayAddComponentEntry<TextComponent>("Text Component");
        DisplayAddComponentEntry<AudioSourceComponent>("Audio Source");
        DisplayAddComponentEntry<UICanvasComponent>("UI Canvas");
        DisplayAddComponentEntry<UIRectComponent>("UI Rect");
        if(entity.HasComponent<UIRectComponent>()){
            DisplayAddComponentEntry<UILayoutComponent>("UI Container");
            DisplayAddComponentEntry<UIButtonComponent>("UI Button");
            DisplayAddComponentEntry<UIRadioGroupComponent>("UI Radio Group");
            DisplayAddComponentEntry<UIProgressComponent>("UI Progress");
            DisplayAddComponentEntry<UISliderComponent>("UI Slider");
            DisplayAddComponentEntry<UIScrollViewComponent>("UI ScrollView");
            DisplayAddComponentEntry<UIAppearanceComponent>("UI Appearance");
            DisplayAddComponentEntry<UITextEntryComponent>("UI Text Entry");
            DisplayAddComponentEntry<UITabsComponent>("UI Tabs");
            DisplayAddComponentEntry<UITabComponent>("UI Tab");
            DisplayAddComponentEntry<UITooltipComponent>("UI Tooltip");
            DisplayAddComponentEntry<UIDropdownComponent>("UI Dropdown");
            if(entity.HasComponent<TextComponent>())DisplayAddComponentEntry<UITextStyleComponent>("UI Text Style");
            if(entity.HasComponent<SpriteRendererComponent>())DisplayAddComponentEntry<UINineSliceComponent>("UI Nine Slice");
        }

        if (m_ComponentFilter.IsActive())
        {
            const auto prerequisite=[&](const char* component, const char* needed) {
                if (!m_ComponentFilter.PassFilter(component)) return;
                ImGui::TextDisabled("%s needs %s", component, needed);
                m_ComponentMatches=true;
            };
            if (!entity.HasComponent<SpriteRendererComponent>())
                prerequisite("Sprite Animation", "Sprite Renderer");
            if (!entity.HasComponent<UIRectComponent>())
            {
                for (auto name : {"UI Container", "UI Button", "UI Radio Group", "UI Progress", "UI Slider",
                                  "UI ScrollView", "UI Appearance", "UI Text Entry", "UI Tabs", "UI Tab",
                                  "UI Tooltip", "UI Dropdown", "UI Text Style", "UI Nine Slice"})
                    prerequisite(name, "UI Rect");
            }
            else
            {
                if (!entity.HasComponent<TextComponent>()) prerequisite("UI Text Style", "Text Component");
                if (!entity.HasComponent<SpriteRendererComponent>()) prerequisite("UI Nine Slice", "Sprite Renderer");
            }
        }
        if (!m_ComponentMatches)
            ImGui::TextDisabled("No matching components");
        ImGui::EndPopup();
    }

    DrawUIComponent<TransformComponent>(
        "Transform",entity,m_Sections,m_RestoreSections,[this,entity](auto& component)mutable {
            const TransformComponent defaults;auto proposed=component;bool changed=false;
            changed|=bool(PropertyUI::Vector("translation","Position",glm::value_ptr(proposed.Translation),3,.1f,glm::value_ptr(defaults.Translation)));
            auto rotation=glm::degrees(proposed.Rotation);
            if(PropertyUI::Vector("rotation","Rotation°",glm::value_ptr(rotation),3,.5f,glm::value_ptr(defaults.Rotation))){proposed.Rotation=glm::radians(rotation);changed=true;}
            changed|=bool(PropertyUI::Vector("scale","Scale",glm::value_ptr(proposed.Scale),3,.1f,glm::value_ptr(defaults.Scale)));
            if(changed && CanEdit(true))component=proposed;
        });

    DrawUIComponent<MeshRendererComponent>(
        "Mesh Renderer", entity, m_Sections, m_RestoreSections, [&](auto &c) {
            auto assets = m_Context->GetAssets();
            auto before = c.Mesh;
            if (AssetPicker("mesh", "Mesh", c.Mesh, ".hmesh", assets,
                            m_AssetPickers[ImGui::GetID("mesh-picker")], OpenAsset) &&
                before != c.Mesh)
                { c.Materials.clear(); c.SkeletalGraph.clear(); }
            if (c.Mesh.empty() || !assets)
                return;
            auto resolution = assets->Mesh(c.Mesh);
            PropertyUI::Validation(resolution.Error.c_str());
            if (!resolution.Accepted)
                return;
            auto &mesh = *resolution.Accepted;
            if (mesh.Geometry.Skeleton)
            {
                const auto &clip = mesh.Geometry.Skeleton->Info();
                if (AssetPicker("skeletal-graph", "Graph", c.SkeletalGraph, ".hskgraph", assets,
                                m_AssetPickers[ImGui::GetID("skeletal-graph-picker")], OpenAsset))
                    c.Validate();
                if (c.SkeletalGraph.empty() && !PrefabDocument && !m_Context->IsRunning() && !m_Context->IsSimulating())
                    ImGui::TextWrapped("Skinned mesh · Choose Create > Skeletal Graph in Content Browser. Save the graph, then Bind to actor.");
                PropertyUI::Validation(m_Context->AnimationGraphError(entity.GetUUID()).c_str());
                ImGui::SeparatorText("Skeletal Clip");
                ImGui::TextUnformatted(clip.Name.c_str());
                ImGui::TextDisabled("%u tracks · %zu joints", clip.Tracks, clip.Joints.size());
                auto &transport = m_Context->AnimationTransport(entity);
                double time = std::clamp(transport.Time, 0., double(clip.Duration));
                ImGui::BeginDisabled(m_Context->IsRunning());
                if (ImGui::Button(transport.Playing ? "Pause" : "Play"))
                {
                    transport.Time = time;
                    transport.Playing = !transport.Playing;
                }
                ImGui::SameLine();
                if (ImGui::Button("Step"))
                {
                    transport.Playing = false;
                    transport.Time = std::min(time + 1. / 60., double(clip.Duration));
                    ++transport.Discontinuity;
                }
                ImGui::SameLine();
                if (ImGui::Button("Reset"))
                {
                    transport.Playing = false;
                    transport.Time = 0;
                    ++transport.Discontinuity;
                }
                ImGui::SameLine();
                if (ImGui::Checkbox("Loop", &transport.Loop))
                    transport.Time = time;
                const double begin = 0, end = clip.Duration;
                if (ImGui::SliderScalar("Time", ImGuiDataType_Double, &time, &begin, &end, "%.3f s"))
                {
                    transport.Playing = false;
                    transport.Time = time;
                    ++transport.Discontinuity;
                }
                ImGui::EndDisabled();
            }

            for (auto &slot : mesh.Definition.Slots)
            {
                ImGui::PushID(AssetKey(slot.ID).c_str());
                auto found = c.Materials.find(slot.ID);
                auto value = found == c.Materials.end() ? std::filesystem::path{} : found->second;
                const auto &effective = value.empty() ? slot.Material : value;
                const auto accepted = assets->Material(effective);
                const auto display=accepted.Accepted ? accepted.Accepted->Name : effective.filename().u8string();
                const bool dirty=HasMaterialDraft && HasMaterialDraft(effective);
                ImGui::Separator();
                const auto unit=ImGui::GetFontSize();
                const auto tile=std::min(76.f,unit*4.8f);
                MaterialPreview::Tile(assets,effective,tile,2);
                if (ImGui::GetContentRegionAvail().x > tile+unit*8) ImGui::SameLine();
                ImGui::BeginGroup();
                ImGui::TextWrapped("%s",display.empty() ? "No material" : display.c_str());
                if (!slot.Name.empty() && slot.Name!=display) ImGui::TextWrapped("Slot · %s",slot.Name.c_str());
                ImGui::TextColored(PropertyUI::Emerald,"%s",value.empty() ? "Inherited" : "Local");
                if (dirty) ImGui::TextWrapped("Saved preview · draft open");
                ImGui::EndGroup();
                ImGui::TextWrapped("Saving the file affects all users of this material.");
                if (ImGui::TreeNode("Details")) {
                    ImGui::TextWrapped("%s",effective.generic_u8string().c_str());
                    ImGui::TextWrapped("%s",value.empty() ? "This slot uses the mesh default." :
                        "Only this slot assignment is local. The mesh default stays unchanged.");
                    ImGui::TreePop();
                }
                PropertyUI::Validation(accepted.Error.c_str());
                ImGui::BeginDisabled(effective.empty() || !OpenAsset);
                if (PropertyUI::PrimaryButton("Edit shared")) OpenAsset(assets->Root()/effective);
                ImGui::EndDisabled();
                PropertyUI::WrapButton("Make local copy");
                ImGui::BeginDisabled(!accepted.Accepted || !accepted.Error.empty() || !resolution.Error.empty() ||
                                     !CanEdit() || (Availability && !Availability(EditorAction::EditAsset)));
                if (ImGui::Button("Make local copy")) {
                    BeginSlotCopy(slot.ID,effective,!value.empty());
                    ImGui::OpenPopup("Copy material to slot");
                }
                ImGui::EndDisabled();
                if (ImGui::BeginPopup("Copy material to slot")) {
                    auto& copy=m_SlotCopy;
                    const auto width=std::min(unit*24,std::max(unit*12,ImGui::GetWindowViewport()->WorkSize.x-unit*3));
                    ImGui::PushTextWrapPos(width);
                    ImGui::TextWrapped("Copy the saved material for %s / %s",entity.GetName().c_str(),slot.Name.c_str());
                    ImGui::TextWrapped("%s",copy.Source.generic_u8string().c_str());
                    ImGui::TextWrapped("Textures stay shared. Undo restores the assignment and keeps the new file.");
                    if (HasMaterialDraft && HasMaterialDraft(copy.Source)) {
                        ImGui::TextWrapped("Unsaved changes are excluded. Use Duplicate in Material to copy the draft.");
                        if (OpenAsset && ImGui::Button("Show draft")) {
                            OpenAsset(assets->Root()/copy.Source);
                            ImGui::CloseCurrentPopup();
                        }
                    }
                    ImGui::BeginDisabled(!copy.Retained.empty());
                    ImGui::TextUnformatted("Project .hmat");
                    ImGui::SetNextItemWidth(width);
                    ImGui::InputText("##destination",&copy.Destination);
                    if (ImGui::Button("Copy and assign") && ApplySlotCopy()) ImGui::CloseCurrentPopup();
                    ImGui::EndDisabled();
                    PropertyUI::WrapButton("Cancel");
                    if (ImGui::Button("Cancel")) { CancelSlotCopy(); ImGui::CloseCurrentPopup(); }
                    PropertyUI::Validation(copy.Error.c_str());
                    if (!copy.Retained.empty() && RevealAsset && ImGui::Button("Reveal created file"))
                        RevealAsset(assets->Root()/copy.Retained);
                    ImGui::PopTextWrapPos();
                    ImGui::EndPopup();
                }
                ImGui::BeginDisabled(effective.empty() || !RevealAsset);
                if (ImGui::Button("Reveal")) RevealAsset(assets->Root()/effective);
                ImGui::EndDisabled();
                if (!value.empty()) {
                    PropertyUI::WrapButton("Restore inheritance");
                    if (ImGui::Button("Restore inheritance")) c.Materials.erase(slot.ID);
                }
                if (AssetPicker("material", "Replace", value, ".hmat", assets,
                                m_AssetPickers[ImGui::GetID("slot-picker")]))
                {
                    if (value.empty())
                        c.Materials.erase(slot.ID);
                    else
                        c.Materials[slot.ID] = value;
                }
                ImGui::PopID();
            }
        });
    const auto rigParent = m_Context->GetRelationship(entity).Parent;
    auto parentRig = m_Context->GetEntityByUUID(rigParent);
    if (parentRig && parentRig.HasComponent<MeshRendererComponent>() && m_Context->GetAssets())
    {
        auto mesh = m_Context->GetAssets()->Mesh(parentRig.GetComponent<MeshRendererComponent>().Mesh).Accepted;
        if (mesh && mesh->Geometry.Skeleton)
        {
            const bool attached = entity.HasComponent<JointAttachmentComponent>();
            const auto selected = attached ? entity.GetComponent<JointAttachmentComponent>().Joint : "None";
            ImGui::BeginDisabled(!CanEdit(true));
            if (ImGui::BeginCombo("Attachment joint",selected.c_str()))
            {
                if (ImGui::Selectable("None",!attached) && attached) entity.RemoveComponent<JointAttachmentComponent>();
                for (auto key : mesh->Geometry.Skeleton->NodeKeys())
                    if (ImGui::Selectable(std::string(key).c_str(),key == selected) && !m_Context->BindJointAttachment(entity,key))
                        m_HierarchyError = "A joint attachment requires a visual subtree.";
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
        }
    }
    if (entity.HasComponent<JointAttachmentComponent>())
        PropertyUI::Validation(m_Context->JointAttachmentError(entity).c_str());

    // Named, document-local choices; no cross-document drag payloads or stored pointers.
    auto targetPicker=[&](const char *key,const char *label,uint64_t &id,std::function<bool(Entity)> allowed,
                         const char* none = "None / automatic"){
        auto target=m_Context->GetEntityByUUID(id);auto current=!id?std::string(none):target?target.GetName():"Missing #"+std::to_string(id);
        PropertyUI::Row row(key,label);bool changed=false;
        if(ImGui::BeginCombo("##value",current.c_str())){
            if(ImGui::Selectable(none,!id)){id=0;changed=true;}
            for(auto handle:m_Context->GetAllEntitiesWith<IDComponent>()){
                Entity candidate(handle,m_Context.get());if(!m_Context->IsEntityValid(candidate.GetUUID())||!allowed(candidate))continue;
                auto value=uint64_t(candidate.GetUUID());auto name=candidate.GetName()+"##"+std::to_string(value);
                if(ImGui::Selectable(name.c_str(),value==id)){id=value;changed=true;}
            }ImGui::EndCombo();
        }row.Result(changed,true);
    };
    auto visualTarget=[&](Entity candidate){return m_Context->GetRelationship(candidate).Parent==entity.GetUUID()&&candidate.HasComponent<SpriteRendererComponent>()&&candidate.HasComponent<UIRectComponent>()&&!candidate.HasComponent<UIButtonComponent>()&&!candidate.HasComponent<TextComponent>()&&!candidate.HasComponent<UIScrollViewComponent>()&&!candidate.HasComponent<UISliderComponent>()&&!candidate.HasComponent<UIProgressComponent>()&&!candidate.HasComponent<UIRadioGroupComponent>()&&!candidate.HasComponent<UICanvasComponent>()&&m_Context->GetChildrenView(candidate.GetUUID()).empty();};
    auto ownerTarget=[](Entity candidate){return candidate.HasComponent<ScriptComponent>()||candidate.HasComponent<NativeScriptComponent>();};
    DrawUIComponent<UICanvasComponent>("UI Canvas",entity,m_Sections,m_RestoreSections,[this,entity](auto& c)mutable{
        PropertyUI::Vector("reference","Reference pixels",glm::value_ptr(c.ReferenceSize),2,1,nullptr,"%.0f",{},1,8192);
        PropertyUI::Vector("insets","Safe L/T/R/B (px)",glm::value_ptr(c.SafeInsets),4,1,nullptr,"%.0f",{},0,4096);
        PropertyUI::DragInt("order","Sort order",c.SortOrder);
        PropertyUI::Checkbox("visible","Visible",c.Visible);PropertyUI::Checkbox("enabled","Enabled",c.Enabled);PropertyUI::Checkbox("modal","Block gameplay",c.Modal);
        PropertyUI::Help("Uniform reference scale; extra aspect space extends logical space. Ordinary canvases use sort order; managed screens draw above them in open order.");
        PropertyUI::Checkbox("screen","Managed screen",c.Screen.Managed);
        if(c.Screen.Managed){
            PropertyUI::Checkbox("initial-open","Initially open",c.Screen.InitiallyOpen);
            int policy=int(c.Screen.Cancel);if(PropertyUI::Combo("cancel-policy","Cancel",policy,"Ignore\0Close screen\0Notify owner\0"))c.Screen.Cancel=GameUI::ScreenCancel(policy);
            auto canvasOf=[&](Entity e){for(size_t depth=0;e&&depth<Scene::MaxDepth;++depth){if(e.HasComponent<UICanvasComponent>())return uint64_t(e.GetUUID());e=m_Context->GetEntityByUUID(m_Context->GetRelationship(e).Parent);}return uint64_t(0);};
            auto picker=[&](const char* key,const char* label,uint64_t &id,int kind){
                auto target=m_Context->GetEntityByUUID(id);std::string current=!id?"Automatic / none":target?target.GetName():"Missing target #"+std::to_string(id);
                PropertyUI::Row row(key,label);bool changed=false;
                if(ImGui::BeginCombo("##value",current.c_str())){
                    if(ImGui::Selectable("Automatic / none",!id)){id=0;changed=true;}
                    for(auto handle:m_Context->GetAllEntitiesWith<IDComponent>()){
                        Entity candidate(handle,m_Context.get());if(!m_Context->IsEntityValid(candidate.GetUUID()))continue;
                        bool valid=kind==0?(candidate.HasComponent<UIButtonComponent>()&&canvasOf(candidate)==uint64_t(entity.GetUUID())):
                            kind==1?(candidate.HasComponent<UIButtonComponent>()&&canvasOf(candidate)!=uint64_t(entity.GetUUID())):(candidate.HasComponent<ScriptComponent>()||candidate.HasComponent<NativeScriptComponent>());
                        if(!valid)continue;auto value=uint64_t(candidate.GetUUID());auto name=candidate.GetName()+"##"+std::to_string(value);
                        if(ImGui::Selectable(name.c_str(),id==value)){id=value;changed=true;}
                    }ImGui::EndCombo();
                }row.Result(changed,true);
            };
            picker("event-owner","Event owner",c.Screen.EventOwner,2);
            if(!c.Screen.EventOwner)PropertyUI::Validation("Assign one script owner for button events. Built-in Close works without an owner.");
            picker("initial-focus","Initial focus",c.Screen.InitialFocus,0);
            if(ImGui::TreeNode("Focus and Cancel details")){
                picker("default-action","Default action",c.Screen.DefaultAction,0);
                if(c.Screen.Cancel==GameUI::ScreenCancel::NotifyOwner)picker("cancel-target","Cancel context",c.Screen.CancelTarget,0);
                picker("return-focus","Return fallback",c.Screen.ReturnFocus,1);
                PropertyUI::Help("Initial focus defaults to the first eligible button. Default action is used only without eligible focus. Cancel context identifies a control in the semantic Cancel event; it never clicks it. Return fallback is tried after remembered underlying focus.");
                ImGui::TreePop();
            }
            PropertyUI::Help("Open/Close/ReplaceTop are queued runtime operations. Initially open is authored; Play stack/focus/events never modify this document.");
        }
    });
    DrawUIComponent<UIRectComponent>("UI Rect",entity,m_Sections,m_RestoreSections,[this,entity](auto& c)mutable{
        auto parent=m_Context->GetEntityByUUID(m_Context->GetRelationship(entity).Parent);
        bool derivedPosition=false,scrollContent=false;
        if(parent&&parent.HasComponent<UITooltipComponent>()&&parent.GetComponent<UITooltipComponent>().Body==uint64_t(entity.GetUUID())){PropertyUI::DragFloat("tooltip-width","Width",c.FixedSize.x,1,1,4096);PropertyUI::Vector("padding","Padding L/T/R/B",glm::value_ptr(c.Padding),4,1,nullptr,"%.0f",{},0,4096);PropertyUI::Help("Tooltip owns placement and Content height. Edit text/style on this leaf; preview from the source's Tooltip section.");return;}
        if(parent&&parent.HasComponent<UIDropdownComponent>()&&parent.GetComponent<UIDropdownComponent>().Popup==uint64_t(entity.GetUUID())){PropertyUI::Help("Dropdown owns popup placement and size on the invoking surface. Edit its minimum width/maximum height; padding reserves scrollbar gutters.");PropertyUI::Vector("padding","Padding L/T/R/B",glm::value_ptr(c.Padding),4,1,nullptr,"%.0f",{},0,4096);return;}

        if(parent&&parent.HasComponent<UIScrollViewComponent>()){
            auto &v=parent.GetComponent<UIScrollViewComponent>();scrollContent=derivedPosition=v.Content==uint64_t(entity.GetUUID());
            if(v.HorizontalThumb==uint64_t(entity.GetUUID())||v.VerticalThumb==uint64_t(entity.GetUUID())){PropertyUI::Help("ScrollView computes thumb size and position. Edit track bounds or Minimum thumb on its viewport.");return;}
            if(derivedPosition)PropertyUI::Help("ScrollView owns content origin. Fixed/Content sizes define its extent; Fill is valid only on non-scroll axes. Preview offsets never alter this Rect.");
        }
        if(parent&&parent.HasComponent<UISliderComponent>()){
            auto &s=parent.GetComponent<UISliderComponent>();derivedPosition=s.Thumb==uint64_t(entity.GetUUID());
            if(s.Fill==uint64_t(entity.GetUUID())){PropertyUI::Help("Slider computes this fill from its track and live value. Edit the track bounds or the slider range; this Rect is a decorative leaf.");return;}
            if(derivedPosition)PropertyUI::Help("Slider computes thumb position. Size remains authored; edit track bounds to change travel.");
        }
        bool flowOwned=parent&&!parent.HasComponent<UICanvasComponent>()&&parent.HasComponent<UIRectComponent>()&&parent.HasComponent<UILayoutComponent>();
        {
            auto resolved=m_Context->GetUISnapshot().Find(entity.GetUUID());
            for(int axis=0;axis<2;++axis){ImGui::PushID(axis);
                auto &mode=axis?c.HeightMode:c.WidthMode;int value=int(mode);
                if(PropertyUI::Combo("sizing",axis?"Height":"Width",value,"Fixed\0Fill\0Content\0",
                    {"Fixed authors a border size. Fill owns parent space/position; free Fill clears this axis's anchor, offset and pivot. Content measures visuals/children."})){
                    mode=GameUI::SizeMode(value);
                    if(mode==GameUI::SizeMode::Fill && !flowOwned)c.Anchor[axis]=c.Offset[axis]=c.Pivot[axis]=0;
                    if(mode==GameUI::SizeMode::Fixed && resolved&&resolved->LayoutResolved)c.FixedSize[axis]=resolved->Bounds.Size[axis];
                }
                if(mode==GameUI::SizeMode::Fixed)PropertyUI::DragFloat("fixed","Fixed size (px)",c.FixedSize[axis],1,0,FLT_MAX,"%.1f");
                else {char value[48];if(resolved&&resolved->LayoutResolved)std::snprintf(value,sizeof(value),"%.1f px",resolved->Bounds.Size[axis]);else std::snprintf(value,sizeof(value),"Unresolved");PropertyUI::ReadOnly("computed","Computed size",value);}
                PropertyUI::DragFloat("min","Minimum (px)",c.MinimumSize[axis],1,0,FLT_MAX,"%.1f");
                bool has=c.HasMaximum[axis];
                if(PropertyUI::Checkbox("bounded","Maximum enabled",has)){c.HasMaximum[axis]=has;if(has)c.MaximumSize[axis]=std::max(c.MinimumSize[axis],resolved&&resolved->LayoutResolved?resolved->Bounds.Size[axis]:c.FixedSize[axis]);}
                if(has)PropertyUI::DragFloat("max","Maximum (px)",c.MaximumSize[axis],1,0,FLT_MAX,"%.1f");
                bool owned=derivedPosition||flowOwned||mode==GameUI::SizeMode::Fill;
                if(!owned){
                PropertyUI::DragFloat("anchor","Anchor",c.Anchor[axis],.01f,0,1,"%.2f");
                PropertyUI::DragFloat("offset","Offset (px)",c.Offset[axis],1,-FLT_MAX,FLT_MAX,"%.1f");
                PropertyUI::DragFloat("pivot","Pivot",c.Pivot[axis],.01f,0,1,"%.2f");}
                if(owned)PropertyUI::Help(derivedPosition?"The composing control owns position; edit its sizing/parent viewport.":flowOwned?"The parent container owns position. Set child sizing/margins; positions are computed.":"Fill owns this axis's position and size. Margins set its insets; maximum can leave spare space.");
                if(resolved&&resolved->LayoutResolved){if(resolved->Available[axis]<0)ImGui::TextDisabled("Available unbounded | measured %.1f | arranged %.1f",resolved->Measured[axis],resolved->Bounds.Size[axis]);else ImGui::TextDisabled("Available %.1f | measured %.1f | arranged %.1f",resolved->Available[axis],resolved->Measured[axis],resolved->Bounds.Size[axis]);}
                ImGui::PopID();
            }
        }
        if(!derivedPosition && !flowOwned && c.WidthMode!=GameUI::SizeMode::Fill && c.HeightMode!=GameUI::SizeMode::Fill){
            int preset=0;if(PropertyUI::Combo("anchor-preset","Anchor preset",preset,"Custom\0Top left\0Top center\0Top right\0Center\0Bottom left\0Bottom center\0Bottom right\0")){
                const glm::vec2 anchors[]={{0,0},{0,0},{.5f,0},{1,0},{.5f,.5f},{0,1},{.5f,1},{1,1}};
                if(preset){c.Anchor=c.Pivot=anchors[preset];c.Offset={};}}
        }
        if(flowOwned && parent.GetComponent<UILayoutComponent>().Kind==GameUI::ContainerKind::Grid){
            bool automatic=c.GridRow<0;
            if(PropertyUI::Checkbox("auto-cell","Automatic cell",automatic)){
                auto resolved=m_Context->GetUISnapshot().Find(entity.GetUUID());
                c.GridRow=automatic?-1:resolved&&resolved->GridRow>=0?resolved->GridRow:0;
                c.GridColumn=automatic?-1:resolved&&resolved->GridColumn>=0?resolved->GridColumn:0;
            }
            if(!automatic){
                const auto &grid=parent.GetComponent<UILayoutComponent>();char current[48];std::snprintf(current,sizeof(current),"Row %d / Column %d",c.GridRow,c.GridColumn);
                PropertyUI::Row row("cell","Cell",{"Choose both coordinates atomically. Occupied/out-of-range spans reject without changing the document."});bool changed=false;
                if(ImGui::BeginCombo("##value",current)){
                    ImGuiListClipper clipper;clipper.Begin(int(grid.Rows.size()*grid.Columns.size()));
                    while(clipper.Step())for(int cell=clipper.DisplayStart;cell<clipper.DisplayEnd;++cell){int r=cell/int(grid.Columns.size()),col=cell%int(grid.Columns.size());char label[48];std::snprintf(label,sizeof(label),"Row %d / Column %d",r,col);
                        if(ImGui::Selectable(label,r==c.GridRow&&col==c.GridColumn)){c.GridRow=r;c.GridColumn=col;changed=true;}}
                    ImGui::EndCombo();}
                row.Result(changed,true);
            }
            int rows=int(c.RowSpan),cols=int(c.ColumnSpan);
            if(PropertyUI::DragInt("row-span","Row span",rows,1,1,64))c.RowSpan=unsigned(rows);
            if(PropertyUI::DragInt("column-span","Column span",cols,1,1,64))c.ColumnSpan=unsigned(cols);
        }
        if(entity.HasComponent<SpriteRendererComponent>()){
            int fit=int(c.Fit);
            if(entity.HasComponent<UINineSliceComponent>())PropertyUI::ReadOnly("fit-owned","Image fit","Stretch (nine-slice)");
            else if(PropertyUI::Combo("image-fit","Image fit",fit,"Stretch\0Contain\0Cover\0Native size\0"))c.Fit=GameUI::ImageFit(fit);
            if(c.Fit!=GameUI::ImageFit::Stretch)PropertyUI::Vector("image-align","Image alignment",glm::value_ptr(c.ImageAlignment),2,.01f,nullptr,"%.2f",{},0,1);
            PropertyUI::Help("Stretch paints the border box. Other modes use the padded content box and source region; alignment is 0 = left/top, 1 = right/bottom. Fit changes art, not text layout or button hit bounds. UI uses one tile; the sprite tiling value applies to world sprites.");
        }
        if(scrollContent)PropertyUI::ReadOnly("margin","Margin L/T/R/B","0 (viewport owns origin)");
        else PropertyUI::Vector("margin","Margin L/T/R/B",glm::value_ptr(c.Margin),4,1,nullptr,"%.0f",{},0,4096);
        PropertyUI::Vector("padding","Padding L/T/R/B",glm::value_ptr(c.Padding),4,1,nullptr,"%.0f",{},0,4096);
        if(flowOwned){
            const auto &container=parent.GetComponent<UILayoutComponent>();
            bool mainFill=container.Direction==GameUI::Axis::Horizontal?c.WidthMode==GameUI::SizeMode::Fill:c.HeightMode==GameUI::SizeMode::Fill;
            if(container.Kind!=GameUI::ContainerKind::Grid&&mainFill)PropertyUI::DragFloat("flex","Fill weight (0 = 1)",c.Flex,.1f,0,100);
            if(auto resolved=m_Context->GetUISnapshot().Find(entity.GetUUID());resolved&&resolved->LayoutResolved){char value[80];std::snprintf(value,sizeof(value),"%.1f, %.1f px (computed)",resolved->Bounds.Position.x,resolved->Bounds.Position.y);PropertyUI::ReadOnly("position","Canvas position",value);}
        }
        PropertyUI::Checkbox("visible","Visible",c.Visible);PropertyUI::Checkbox("enabled","Enabled",c.Enabled);PropertyUI::Checkbox("clip","Clip children",c.ClipChildren);
        PropertyUI::Help("Logical pixels, top-left origin. Drag a selected element in the viewport to move it; drag an edge/corner handle to resize. Escape cancels the gesture. Containers own child positions; Fill owns free positioning on its axis.");
    },[this](const std::string& error){m_HierarchyError=error;});
    DrawUIComponent<UILayoutComponent>("UI Container",entity,m_Sections,m_RestoreSections,[](auto& c){
        int kind=int(c.Kind),axis=int(c.Direction),main=int(c.Main),cross=int(c.Cross);
        if(PropertyUI::Combo("kind","Container",kind,"Stack\0Grid\0Wrap\0"))c.Kind=GameUI::ContainerKind(kind);
        bool gridSettings=c.Kind==GameUI::ContainerKind::Grid;
        if(!gridSettings)gridSettings=ImGui::TreeNode("Grid settings (inactive)");
        if(gridSettings){
            PropertyUI::Vector("grid-gap","Column / row gaps",glm::value_ptr(c.GridGap),2,1,nullptr,"%.1f",{},0,4096);
            auto tracks=[](const char *name,std::vector<GameUI::Track> &values){
                if(!ImGui::TreeNode(name))return;
                int count=int(values.size());if(PropertyUI::DragInt("count","Tracks",count,1,1,64)){if(count>=1&&count<=64)values.resize(size_t(count));else PropertyUI::Validation("Grid track count must be 1..64");}
                for(size_t i=0;i<values.size();++i){ImGui::PushID(int(i));
                    if(ImGui::TreeNode("track","%zu",i)){auto &t=values[i];int mode=int(t.Mode);
                        if(PropertyUI::Combo("mode","Sizing",mode,"Fixed\0Fill\0"))t.Mode=GameUI::TrackMode(mode);
                        PropertyUI::DragFloat("value",mode?"Weight":"Pixels",t.Value,1,mode?.01f:0,FLT_MAX,"%.1f");
                        PropertyUI::DragFloat("min","Minimum",t.Minimum,1,0,FLT_MAX,"%.1f");
                        if(PropertyUI::Checkbox("bounded","Maximum enabled",t.HasMaximum)&&t.HasMaximum)t.Maximum=std::max(t.Minimum,t.Value);
                        if(t.HasMaximum)PropertyUI::DragFloat("max","Maximum",t.Maximum,1,0,FLT_MAX,"%.1f");
                        ImGui::TreePop();}ImGui::PopID();}
                ImGui::TreePop();};
            tracks("Columns",c.Columns);tracks("Rows",c.Rows);
            PropertyUI::Help("Explicit cells reserve first; automatic children use the first free row-major cell. Hidden children retain cells. Track minima overflow rather than shrink.");
            if(c.Kind!=GameUI::ContainerKind::Grid)ImGui::TreePop();
        }
        if(c.Kind!=GameUI::ContainerKind::Grid){
            if(PropertyUI::Combo("axis","Direction",axis,"Horizontal\0Vertical\0"))c.Direction=GameUI::Axis(axis);
            PropertyUI::DragFloat("gap","Item gap (px)",c.Gap,1,0,4096);
            if(c.Kind==GameUI::ContainerKind::Wrap){
                PropertyUI::DragFloat("line-gap","Line gap (px)",c.LineGap,1,0,4096);
                int line=int(c.LineAlign);if(PropertyUI::Combo("line-align","Line block alignment",line,"Start\0Center\0End\0"))c.LineAlign=GameUI::Align(line);
                PropertyUI::Help("Main size must be Fixed/Fill. Items break greedily; Fill uses its minimum for breaking and shares space within the resulting line. Cross Fill fills line thickness, not the panel.");}

        }
        if(PropertyUI::Combo("main",c.Kind==GameUI::ContainerKind::Grid?"Cell horizontal":"Main alignment",main,"Start\0Center\0End\0"))c.Main=GameUI::Align(main);
        if(PropertyUI::Combo("cross",c.Kind==GameUI::ContainerKind::Grid?"Cell vertical":"Cross alignment",cross,"Start\0Center\0End\0"))c.Cross=GameUI::Align(cross);
    });
    DrawUIComponent<UITextStyleComponent>("UI Text Style",entity,m_Sections,m_RestoreSections,[this,entity](auto& c) mutable {
        PropertyUI::DragFloat("size","Size (px)",c.Size,1,1,512);
        if(entity.HasComponent<UITextEntryComponent>()){
            if(entity.GetComponent<UITextEntryComponent>().Multiline)PropertyUI::Checkbox("entry-wrap","Wrap note",c.Wrap);
            PropertyUI::ReadOnly("entry-layout","Text window","Top left / clipped internal scrolling");
            PropertyUI::Help("UI Text Entry owns content limits. Caret/selection use these font metrics; display ellipsis and line limiting are unavailable while editing.");return;
        }
        int horizontal=int(c.Horizontal),vertical=int(c.Vertical);
        if(PropertyUI::Combo("horizontal","Horizontal",horizontal,"Left\0Center\0Right\0"))c.Horizontal=GameUI::Align(horizontal);
        if(PropertyUI::Combo("vertical","Vertical",vertical,"Top\0Center\0Bottom\0"))c.Vertical=GameUI::Align(vertical);
        PropertyUI::Checkbox("wrap","Wrap",c.Wrap);
        int overflow=int(c.Overflow);
        if(PropertyUI::Combo("overflow","Overflow",overflow,"Clip\0Ellipsis\0"))c.Overflow=Text::Overflow(overflow);
        int lines=int(c.MaxLines);
        if(PropertyUI::DragInt("max-lines","Max lines",lines,1,0,4096))c.MaxLines=uint32_t(lines);
        PropertyUI::Help("0 lines means unlimited. Clip keeps partial lines at box edges; Max lines removes whole lines. Ellipsis fits complete lines and marks omitted content. Source text is unchanged.");
    });
    DrawUIComponent<UINineSliceComponent>("UI Nine Slice",entity,m_Sections,m_RestoreSections,[](auto& c){
        PropertyUI::Vector("border","Source L/T/R/B (px)",glm::value_ptr(c.Borders),4,1,nullptr,"%.0f",{},0,4096);
        PropertyUI::DragFloat("border-scale","Border scale",c.BorderScale,.1f,.01f,64);
        PropertyUI::Help("Borders must fit the source sprite region. Pixel borders retain their size; the middle stretches. Small targets clamp borders proportionally.");
    });
    DrawUIComponent<UIButtonComponent>("UI Button",entity,m_Sections,m_RestoreSections,[&,entity](auto& c)mutable{
        PropertyUI::DragInt("tab","Tab order",c.TabOrder);PropertyUI::Checkbox("interactive","Interactable",c.Interactable);
        int kind=int(c.Kind);if(PropertyUI::Combo("kind","Behavior",kind,"Button\0Toggle / Checkbox\0Radio option\0Slider\0Text Entry\0")){
            c.Kind=GameUI::ControlKind(kind);if(c.Kind!=GameUI::ControlKind::Toggle&&c.Kind!=GameUI::ControlKind::Radio){c.Indicator=0;c.InitiallyChecked=false;}if(c.Kind!=GameUI::ControlKind::Toggle&&c.Kind!=GameUI::ControlKind::Slider&&c.Kind!=GameUI::ControlKind::TextEntry)c.EventOwner=0;if(c.Kind!=GameUI::ControlKind::Radio)c.Group=0;
            else if(!c.Group){auto current=m_Context->GetEntityByUUID(m_Context->GetRelationship(entity).Parent);for(size_t depth=0;current&&depth<Scene::MaxDepth;++depth){if(current.HasComponent<UIRadioGroupComponent>()){c.Group=current.GetUUID();break;}if(current.HasComponent<UICanvasComponent>())break;current=m_Context->GetEntityByUUID(m_Context->GetRelationship(current).Parent);}}
        }
        auto composition=m_Context->GetEntityByUUID(m_Context->GetRelationship(entity).Parent);
        bool ownedTrigger=composition&&composition.HasComponent<UIDropdownComponent>()&&composition.GetComponent<UIDropdownComponent>().Trigger==uint64_t(entity.GetUUID());
        if (!ownedTrigger && c.Kind == GameUI::ControlKind::Button)
            PropertyUI::Checkbox("pointer-only", "Pointer only on HUD", c.PointerOnly);
        if(ownedTrigger)PropertyUI::ReadOnly("action","Action identity","Owned by Dropdown / Radio Group");
        else if(c.Kind!=GameUI::ControlKind::Radio)PropertyUI::Text("action","Action identity",c.Action);
        else PropertyUI::Help("Selection changes use the group's action identity and member references.");
        if(c.Kind==GameUI::ControlKind::Toggle||c.Kind==GameUI::ControlKind::Radio){
            if(c.Kind==GameUI::ControlKind::Toggle)PropertyUI::Checkbox("initial-checked","Initially checked",c.InitiallyChecked);
            else targetPicker("group","Radio group",c.Group,[&](Entity candidate){
                if(!candidate.HasComponent<UIRadioGroupComponent>())return false;
                auto current=m_Context->GetEntityByUUID(m_Context->GetRelationship(entity).Parent);
                for(size_t depth=0;current&&depth<Scene::MaxDepth;++depth){if(current==candidate)return true;if(current.HasComponent<UICanvasComponent>())break;current=m_Context->GetEntityByUUID(m_Context->GetRelationship(current).Parent);}return false;
            });
            targetPicker("indicator","Selected visual",c.Indicator,visualTarget);
            if(!c.Indicator)PropertyUI::Help("A square cue is drawn when selected. Optional Sprite/Rect child replaces it; layout space stays reserved.");
            if(c.Kind==GameUI::ControlKind::Toggle&&ImGui::TreeNode("Standalone notification")){targetPicker("value-owner","Event owner",c.EventOwner,ownerTarget);PropertyUI::Help("Managed screens use their declared owner. Ordinary canvases require this explicit recipient.");ImGui::TreePop();}
        }
        if(c.Kind==GameUI::ControlKind::TextEntry)PropertyUI::Help("Text Entry owns editing; configure UI Text Entry and Text Renderer. It emits typed text events, never Activated.");
        if(c.Kind==GameUI::ControlKind::Slider){
            if(ImGui::TreeNode("Standalone notification")){targetPicker("value-owner","Event owner",c.EventOwner,ownerTarget);ImGui::TreePop();}
            PropertyUI::Help("Accept enters/confirms editing; Adjust changes a step; Cancel restores the starting value. Pointer track-click/drag edits directly. Slider configuration below owns range and parts.");
        }
        static constexpr const char* states[]={"Normal","Hovered","Pressed","Disabled","Focused"};
        static_assert(std::size(states)==std::tuple_size_v<decltype(c.Colors)>);
        static_assert(std::size(states)==std::tuple_size_v<decltype(c.Images)>);
        static_assert(std::size(states)==std::tuple_size_v<decltype(m_UIStatePickers)>);
        for(size_t i=0;i<std::size(states);++i){
            ImGui::PushID(int(i));
            PropertyUI::Color("tint",states[i],glm::value_ptr(c.Colors[i]));
            if(ImGui::TreeNode("State image (optional)")){
                SpriteRendererComponent temp;temp.Source=c.Images[i];temp.Color=c.Colors[i];
                SpriteSourceEditor(temp,m_UIStatePickers[i],OpenAsset,[this]{return CanEdit(true);});
                c.Images[i]=temp.Source;c.Colors[i]=temp.Color;ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if(c.Kind==GameUI::ControlKind::Button){
            if(ImGui::TreeNode("Standalone notification")){targetPicker("button-owner","Event owner",c.EventOwner,ownerTarget);PropertyUI::Help("Optional recipient for an ordinary Canvas button. Managed screens always use their screen owner.");ImGui::TreePop();}
            PropertyUI::Help("GameUI.TryConsumeEvent delivers to a declared owner. Without an owner on an ordinary Canvas, use TryConsumeAction. Pointer release / Accept activates once.");
        }
        else PropertyUI::Help("Pointer release / Accept changes the value once. GameUI.TryConsumeEvent delivers a typed change to the declared owner. Normal setters are silent.");
    });

    DrawUIComponent<UIRadioGroupComponent>("UI Radio Group",entity,m_Sections,m_RestoreSections,[&](auto &c){
        if(entity.HasComponent<UITabsComponent>())PropertyUI::ReadOnly("required","Selection","Required by Tabs");else PropertyUI::Checkbox("required","Require selection",c.Required);PropertyUI::Text("action","Action identity",c.Action);
        targetPicker("initial-selection","Initial selection",c.InitialSelection,[&](Entity candidate){return candidate.HasComponent<UIButtonComponent>()&&candidate.GetComponent<UIButtonComponent>().Kind==GameUI::ControlKind::Radio&&candidate.GetComponent<UIButtonComponent>().Group==uint64_t(entity.GetUUID());});
        if(ImGui::TreeNode("Standalone notification")){targetPicker("value-owner","Event owner",c.EventOwner,ownerTarget);PropertyUI::Help("Managed screens use their declared owner. Ordinary canvases require this explicit recipient.");ImGui::TreePop();}
        PropertyUI::Help(entity.HasComponent<UIDropdownComponent>()?"Dropdown owns one group value. Navigation highlights; Accept selects and closes. Setters are silent. Required fallback: Tab order then ID.":"Tab and directions move focus; Accept selects. Activating the current option does nothing. Required selection falls back by Tab order then ID.");
    });
    DrawUIComponent<UIAppearanceComponent>("UI Appearance",entity,m_Sections,m_RestoreSections,[&](auto& c){
        const auto previousAsset=c.Selection.Asset;const bool previouslyStyled=c.Styled;
        PropertyUI::Checkbox("styled","Use shared style",c.Styled);
        std::string path=c.Selection.Asset.generic_u8string();
        if(PropertyUI::Text("style-asset","Style asset",path))c.Selection.Asset=std::filesystem::u8path(path);
        if(ImGui::BeginDragDropTarget()){if(auto payload=ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))try{auto p=ContentBrowserPath(payload->Data,payload->DataSize);if(p.extension()!=".hstyle")throw std::invalid_argument("Drop a .hstyle asset");c.Selection.Asset=Project::MakeAssetReference(Project::GetAssetDirectory(),p);c.Styled=true;}catch(const std::exception& error){m_HierarchyError=error.what();}ImGui::EndDragDropTarget();}
        static std::vector<std::filesystem::path> styleChoices;
        if(ImGui::SmallButton("Choose style...")){styleChoices.clear();if(auto assets=m_Context->GetAssets())for(auto& entry:std::filesystem::recursive_directory_iterator(assets->Root()))if(entry.is_regular_file()&&entry.path().extension()==".hstyle")styleChoices.push_back(Project::MakeAssetReference(assets->Root(),entry.path()));std::sort(styleChoices.begin(),styleChoices.end());ImGui::OpenPopup("Choose UI style");}
        if(ImGui::BeginPopup("Choose UI style")){
            if(ImGui::Selectable("Engine defaults")){c.Selection.Asset.clear();c.Styled=true;}
            for(auto& ref:styleChoices)if(ImGui::Selectable(ref.generic_u8string().c_str())){c.Selection.Asset=ref;c.Styled=true;}
            ImGui::EndPopup();
        }
        if(c.Styled){auto assets=m_Context->GetAssets();auto status=assets?assets->Style(c.Selection.Asset):ProjectAssets::StyleResolution{CreateRef<UIStyleDefinition>(DefaultUIStyle()),{}};
            if(status.Accepted && (previousAsset!=c.Selection.Asset || !previouslyStyled) &&
               std::none_of(status.Accepted->Variants.begin(),status.Accepted->Variants.end(),[&](const auto& v){return v.Name==c.Selection.Variant;}))c.Selection.Variant=status.Accepted->Variants.front().Name;
            if(status.Accepted){PropertyUI::Row row("variant","Variant");row.Width();if(ImGui::BeginCombo("##variant",c.Selection.Variant.c_str())){for(auto& v:status.Accepted->Variants)if(ImGui::Selectable(v.Name.c_str()))c.Selection.Variant=v.Name;ImGui::EndCombo();}}
            PropertyUI::Validation(status.Error.c_str());
            if(ImGui::SmallButton("Reload saved style")&&assets)assets->Reload(c.Selection.Asset);
            if(!c.Selection.Asset.empty()){ImGui::SameLine();if(ImGui::SmallButton("Open style")&&OpenAsset)OpenAsset(Project::GetAssetDirectory()/c.Selection.Asset);}
            if(ImGui::TreeNode("Local override groups")){
            for(unsigned g=0;g<unsigned(UIStyleGroup::Count);++g){auto group=UIStyleGroup(g);bool local=(c.Overrides&UIStyleBit(group))!=0;ImGui::PushID(int(g));if(PropertyUI::Checkbox("override",UIStyleGroupName(group),local)){if(local)c.Overrides|=UIStyleBit(group);else c.Overrides&=~UIStyleBit(group);}ImGui::SameLine();ImGui::TextDisabled("%s",local?"local":"inherited");ImGui::PopID();}
            if(ImGui::SmallButton("Reset all to style"))c.Overrides=0;
            ImGui::TreePop();}
            PropertyUI::Help("Empty asset selects engine defaults. Existing presentation fields show resolved values; editing one creates a typed local override. Reset removes presence, never overwrites saved local values. Values/actions/part references are not styled.");
            if(ImGui::TreeNode("Local focus / selection / editing cues")){PropertyUI::Color("focus","Focus",glm::value_ptr(c.Focus));PropertyUI::Color("selected","Selected",glm::value_ptr(c.Selected));PropertyUI::Color("editing","Editing",glm::value_ptr(c.Editing));ImGui::TreePop();}
        }
        if(ImGui::SmallButton("Extract presentation to style...")){
            auto chosen=FileDialogs::SaveFile("Hazel UI Style\0*.hstyle\0");
            if(!chosen.empty())try{auto assets=m_Context->GetAssets();if(!assets)throw std::invalid_argument("Open a project");UIStyleDefinition def;def.Name=entity.GetName();def.Variants.front().Values=m_Context->GetUIPresentation(entity.GetUUID());UIStyleDocument doc(assets);doc.Create(Project::MakeAssetReference(assets->Root(),std::filesystem::u8path(chosen)),def);c.Selection={doc.Reference(),"Control"};c.Styled=true;c.Overrides=0;}catch(const std::exception& error){m_HierarchyError=error.what();}
        }
    });
    DrawUIComponent<UITextEntryComponent>("UI Text Entry",entity,m_Sections,m_RestoreSections,[&](auto &c){
        PropertyUI::Text("placeholder","Placeholder",c.Placeholder);
        PropertyUI::Checkbox("multiline","Multiline",c.Multiline);PropertyUI::Checkbox("readonly","Read only / selectable",c.ReadOnly);
        int bytes=int(c.MaxBytes),graphemes=int(c.MaxGraphemes),lines=int(c.MaxLines);
        if(PropertyUI::DragInt("entry-bytes","Maximum UTF-8 bytes",bytes,1,1,16384))c.MaxBytes=uint32_t(bytes);
        if(PropertyUI::DragInt("entry-graphemes","Maximum graphemes",graphemes,1,1,4096))c.MaxGraphemes=uint32_t(graphemes);
        if(PropertyUI::DragInt("entry-lines","Maximum explicit lines",lines,1,1,256))c.MaxLines=uint32_t(lines);
        PropertyUI::Color("caret-color","Caret color",glm::value_ptr(c.CaretColor));PropertyUI::Color("selection-color","Selection color",glm::value_ptr(c.SelectionColor));
        PropertyUI::Help("Text Renderer supplies initial content/font; Button supplies action/owner. Runtime values and local text undo stay in Play. Enter submits a single line; Ctrl+Enter submits notes; Escape restores. Tab commits and traverses. GLFW exposes committed text, not preedit/candidate positioning.");
    });
    DrawUIComponent<UITabsComponent>("UI Tabs",entity,m_Sections,m_RestoreSections,[&](auto &c){
        PropertyUI::Checkbox("remember-page-focus","Remember page focus",c.RememberFocus);
        PropertyUI::Help("Radio Group owns selection. Navigation focuses; Accept selects. Pages collapse when inactive. Add Tab and page from the hierarchy; drag/reorder tab siblings independently of page identities.");
        if(!m_Context->IsRunning()&&!m_Context->IsSimulating()&&ImGui::TreeNode("Page preview")){
            for(auto h:m_Context->GetAllEntitiesWith<UITabComponent>()){Entity tab(h,m_Context.get());if(tab.HasComponent<UIButtonComponent>()&&tab.GetComponent<UIButtonComponent>().Group==uint64_t(entity.GetUUID())){ImGui::PushID(std::to_string(uint64_t(tab.GetUUID())).c_str());if(ImGui::Selectable(tab.GetName().c_str()))try{m_Context->PreviewUITab(entity.GetUUID(),tab.GetUUID());}catch(const std::exception &e){m_HierarchyError=e.what();}ImGui::PopID();}}
            if(ImGui::SmallButton("Use authored initial page"))m_Context->PreviewUITab(entity.GetUUID(),0);ImGui::TreePop();
        }
    });
    DrawUIComponent<UITabComponent>("UI Tab",entity,m_Sections,m_RestoreSections,[&](auto &c){
        auto group=entity.HasComponent<UIButtonComponent>()?entity.GetComponent<UIButtonComponent>().Group:0;
        targetPicker("page","Page",c.Page,[&](Entity e){return e.HasComponent<UIRectComponent>()&&!e.HasComponent<UICanvasComponent>()&&uint64_t(m_Context->GetRelationship(e).Parent)==group;});
        targetPicker("page-focus","Initial page focus",c.InitialFocus,[&](Entity e){if(!e.HasComponent<UIButtonComponent>())return false;for(size_t d=0;e&&d<Scene::MaxDepth;++d){if(uint64_t(e.GetUUID())==c.Page)return true;e=m_Context->GetEntityByUUID(m_Context->GetRelationship(e).Parent);}return false;});
        PropertyUI::Help("One tab owns each direct page. Initial focus is used when focus leaves departing page content; tab activation keeps focus on the tab.");
    });
    DrawUIComponent<UITooltipComponent>("UI Tooltip",entity,m_Sections,m_RestoreSections,[&](auto &c){
        targetPicker("tip-body","Text body",c.Body,[&](Entity e){return e.HasComponent<UIRectComponent>()&&e.HasComponent<TextComponent>()&&!e.HasComponent<UIButtonComponent>()&&m_Context->GetRelationship(e).Parent==entity.GetUUID();});
        PropertyUI::DragFloat("delay","Delay (seconds)",c.Delay,.05f,0,5);PropertyUI::DragFloat("gap","Surface gap",c.Gap,1,0,64);PropertyUI::Help("Purpose/consequences, not a duplicate label. Hover or navigation focus discovers this passive overlay. Dropdowns, captures and edits suppress it.");
        if(!m_Context->IsRunning()&&!m_Context->IsSimulating()){if(ImGui::SmallButton("Preview tooltip"))try{m_Context->PreviewUITooltip(entity.GetUUID(),true);}catch(const std::exception &e){m_HierarchyError=e.what();}ImGui::SameLine();if(ImGui::SmallButton("Hide tooltip"))m_Context->PreviewUITooltip(entity.GetUUID(),false);}
    });
    DrawUIComponent<UIDropdownComponent>("UI Dropdown",entity,m_Sections,m_RestoreSections,[&](auto &c){
        targetPicker("trigger","Trigger",c.Trigger,[&](Entity e){return m_Context->GetRelationship(e).Parent==entity.GetUUID()&&e.HasComponent<UIButtonComponent>()&&e.HasComponent<TextComponent>();});
        targetPicker("popup","Popup",c.Popup,[&](Entity e){return m_Context->GetRelationship(e).Parent==entity.GetUUID()&&e.HasComponent<UIScrollViewComponent>()&&e.HasComponent<UIRectComponent>()&&!e.HasComponent<UICanvasComponent>();});
        PropertyUI::Text("placeholder","Placeholder",c.Placeholder);
        PropertyUI::DragFloat("min-width","Minimum width",c.MinimumWidth,1,1,4096);PropertyUI::DragFloat("max-height","Maximum height",c.MaximumHeight,1,1,4096);PropertyUI::DragFloat("gap","Popup gap",c.Gap,1,0,64);
        PropertyUI::Help("Radio Group below owns initial/required selection, action and recipient. Add Dropdown option or duplicate/reorder option children. Trigger label is computed; option labels remain editable.");
        if(!m_Context->IsRunning()&&!m_Context->IsSimulating()){bool preview=m_Context->IsUIDropdownOpen(entity.GetUUID());if(ImGui::Button(preview?"Close popup preview":"Preview popup"))try{m_Context->PreviewUIDropdown(entity.GetUUID(),!preview);}catch(const std::exception &e){m_HierarchyError=e.what();}}
    });
    DrawUIComponent<UIScrollViewComponent>("UI ScrollView",entity,m_Sections,m_RestoreSections,[&](auto &c){
        int axes=c.Horizontal?(c.Vertical?2:1):0;if(PropertyUI::Combo("axes","Axes",axes,"Vertical\0Horizontal\0Both\0")){c.Horizontal=axes!=0;c.Vertical=axes!=1;}
        targetPicker("content","Content root",c.Content,[&](Entity candidate){return m_Context->GetRelationship(candidate).Parent==entity.GetUUID()&&candidate.HasComponent<UIRectComponent>()&&!candidate.HasComponent<UICanvasComponent>();});
        PropertyUI::DragFloat("speed","Pixels per unit",c.PixelsPerUnit,1,1,1024);PropertyUI::DragFloat("reveal","Reveal margin",c.RevealMargin,1,0,64);
        if(ImGui::TreeNode("Scrollbar parts")){PropertyUI::DragFloat("thumb-min","Minimum thumb",c.MinimumThumb,1,1,256);
            targetPicker("h-track","Horizontal track",c.HorizontalTrack,visualTarget);targetPicker("h-thumb","Horizontal thumb",c.HorizontalThumb,visualTarget);
            targetPicker("v-track","Vertical track",c.VerticalTrack,visualTarget);targetPicker("v-thumb","Vertical thumb",c.VerticalThumb,visualTarget);ImGui::TreePop();}
        PropertyUI::Help("Fixed/Fill viewport; direct content group with zero origin/margins. Scroll axes use Content/Fixed extent. Padding can reserve fixed scrollbar gutters. Parts do not reflow when hidden. No nested Canvas in content.");
        if(!m_Context->IsRunning()&&ImGui::TreeNode("Transient preview")){
            try{auto g=m_Context->GetUIScroll(entity.GetUUID());glm::vec2 normalized{g.Range.x>0?g.Offset.x/g.Range.x:0,g.Range.y>0?g.Offset.y/g.Range.y:0};
                bool changed=PropertyUI::SliderFloat("preview-x","Horizontal position",normalized.x,0,1);changed|=PropertyUI::SliderFloat("preview-y","Vertical position",normalized.y,0,1);
                if(changed)m_Context->ScrollUITo(entity.GetUUID(),normalized,true);
                ImGui::TextDisabled("View %.0f x %.0f | content %.0f x %.0f",g.Viewport.Size.x,g.Viewport.Size.y,g.Extent.x,g.Extent.y);
            }catch(const std::exception &error){PropertyUI::Validation(error.what());}ImGui::TreePop();}
    });
    DrawUIComponent<UISliderComponent>("UI Slider",entity,m_Sections,m_RestoreSections,[&](auto &c){
        constexpr float defaults[]{0,1};
        PropertyUI::FloatRange("range","Minimum",c.Minimum,"Maximum",c.Maximum,.1f,defaults);
        PropertyUI::DragFloat("step","Step",c.Step,.01f);PropertyUI::DragFloat("initial","Initial value",c.InitialValue);
        int direction=int(c.Direction);if(PropertyUI::Combo("direction","Increasing toward",direction,"Right\0Left\0Down\0Up\0"))c.Direction=GameUI::FillDirection(direction);
        targetPicker("track","Track",c.Track,visualTarget);targetPicker("fill","Fill (optional)",c.Fill,visualTarget);targetPicker("thumb","Thumb",c.Thumb,visualTarget);
        PropertyUI::Help("Direct Sprite/Rect leaves. Track and thumb size determine travel; thumb position and fill extent are computed. Initial value clamps/snaps. Setters are silent; typed events report live, committed and cancelled edits.");
    });
    DrawUIComponent<UIProgressComponent>("UI Progress",entity,m_Sections,m_RestoreSections,[&](auto &c){
        PropertyUI::DragFloat("minimum","Minimum",c.Minimum);PropertyUI::DragFloat("maximum","Maximum",c.Maximum);PropertyUI::DragFloat("initial","Initial value",c.InitialValue);
        int direction=int(c.Direction);if(PropertyUI::Combo("direction","Fill direction",direction,"Right\0Left\0Down\0Up\0"))c.Direction=GameUI::FillDirection(direction);
        targetPicker("fill","Fill visual",c.Fill,visualTarget);if(!c.Fill)PropertyUI::Validation("Assign a direct Sprite/Rect child to show progress.");
        PropertyUI::Help("Finite values clamp to the increasing range. Fill is computed inside content bounds; no input or user events.");
    });
    if(entity.HasComponent<UICanvasComponent>()||entity.HasComponent<UIRectComponent>()) {
        if(ImGui::Button("Validate UI"))try{m_Context->ValidateUI(false);m_HierarchyError.clear();}catch(const std::exception& error){HierarchyFailed(error.what());}
        if(!m_HierarchyError.empty())PropertyUI::Validation(m_HierarchyError.c_str());
        if(!m_Context->GetUIError().empty())PropertyUI::Validation(m_Context->GetUIError().c_str());
    }
    std::optional<bool> role;
    bool alignCamera = false, pickFocus = false, removeCamera = false;
    DrawUIComponent<CameraComponent>(
        "Camera", entity, m_Sections,m_RestoreSections,
        [this, entity, &targetPicker, &role, &alignCamera, &pickFocus, &removeCamera](CameraComponent& component) mutable
        {
            auto& camera = component.Camera;
            auto& state = m_CameraProperties;
            const auto id = entity.GetUUID();
            const auto version = m_Context->GetAuthoringComponentVersion(id, typeid(CameraComponent));
            const auto lifetime = m_Context->GetAuthoringLifetime(id);
            if (state.Document != m_Context->GetIdentity() || state.Target != uint64_t(id) ||
                state.Lifetime != lifetime || state.Version != version)
            {
                state = {};
                state.Document = m_Context->GetIdentity();
                state.Target = id;
                state.Lifetime = lifetime;
                state.Version = version;
            }
            const auto& controls = ImGui::GetStyle();
            const float actions = ImGui::CalcTextSize("Find").x + ImGui::CalcTextSize("...").x +
                                  4 * controls.FramePadding.x + controls.ItemSpacing.x;
            const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            if (ImGui::GetContentRegionAvail().x > actions + ImGui::CalcTextSize("Camera").x + ImGui::GetFontSize())
                ImGui::SameLine(right - actions);
            const bool find = ImGui::SmallButton("Find");
            PropertyUI::Help("Find camera settings");
            if (find)
            {
                state.Finding = !state.Finding;
                state.Search.clear();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("...")) ImGui::OpenPopup("Camera actions");
            PropertyUI::Help("Presets and camera actions");
            bool preset = false;
            if (ImGui::BeginPopup("Camera actions"))
            {
                preset = ImGui::MenuItem("Apply preset...");
                if (component.Primary)
                {
                    ImGui::Separator();
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 16);
                    ImGui::TextUnformatted("Clearing the primary can block Play with follow, linked daylight or visible sky.");
                    ImGui::PopTextWrapPos();
                    if (ImGui::MenuItem("Clear primary")) role = false;
                }
                ImGui::Separator();
                removeCamera = ImGui::MenuItem("Remove component");
                ImGui::EndPopup();
            }
            if (preset) ImGui::OpenPopup("Apply camera preset");
            CameraProperties::PresetDialog(state, component);
            auto view = CameraViewport ? CameraViewport() : CameraProperties::Viewport{};
            auto flags = PrimaryIDs(*m_Context);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(component.Primary ? "Primary" : "Secondary");
            if (!component.Primary || flags.size() > 1)
            {
                PropertyUI::WrapButton("Make primary");
                if (ImGui::Button("Make primary")) role = true;
            }
            if (AlignCamera)
            {
                PropertyUI::WrapButton("Align to view");
                ImGui::BeginDisabled(!view.CanAlign);
                alignCamera = ImGui::Button("Align to view");
                ImGui::EndDisabled();
                PropertyUI::Help(view.CanAlign ? "Move this camera to the editor pose. Keep the current lens."
                                               : "Return to the editor view to align the camera.");
            }
            if (flags.size() > 1)
            {
                ImGui::TextWrapped("%zu primary cameras. Make primary replaces these assignments.", flags.size());
                for (auto flagged : flags) ImGui::TextWrapped("%s", CameraPath(*m_Context, flagged).c_str());
            }

            if (state.Finding)
            {
                if (find) ImGui::SetKeyboardFocusHere();
                ImGui::SetNextItemWidth(-1);
                ImGui::InputTextWithHint("##camera-search", "Find camera settings", &state.Search);
                if ((ImGui::IsItemActive() || ImGui::IsItemDeactivated()) && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                {
                    state.Search.clear();
                    state.Finding = false;
                }
            }
            const bool visibleGate = view.Output.x && view.Output.y;
            const double aspect = component.FixedAspectRatio || !visibleGate ? camera.GetAspectRatio() :
                double(view.Output.x) / view.Output.y;
            CameraProperties::Framing(camera, aspect);
            const bool perspective = camera.GetProjectionType() == SceneCamera::ProjectionType::Perspective;
            const auto original = camera.GetPhysicalCamera().value_or(PhysicalCamera{});
            auto lens = original;
            CameraProperties::Quantity(camera, lens);
            if (perspective && lens.LensProjection)
                CameraProperties::Prime(lens);
            if (CameraProperties::Gate(view, component.FixedAspectRatio, aspect, bool(SetViewportGate)))
                SetViewportGate(view.Gate);
            if (component.FixedAspectRatio)
                ImGui::TextWrapped("Fixed ratio may change on reopen.");
            else if (!visibleGate)
                ImGui::TextWrapped("Viewport unavailable");
            if (!perspective && !state.Search.empty() && state.Matches("focus fov lens focal distance sensor bokeh aperture blades prime"))
                ImGui::TextWrapped("Choose Perspective for lens framing and focus.");
            float nearClip = perspective ? camera.GetPerspectiveNearClip() : camera.GetOrthographicNearClip();
            float farClip = perspective ? camera.GetPerspectiveFarClip() : camera.GetOrthographicFarClip();
            char summary[96];
            std::snprintf(summary, sizeof(summary), "Clip %.5g to %.5g", nearClip, farClip);
            if (state.Section("Details", summary, "details clipping near far fixed aspect ratio output gate projection fov equivalent lens sensor film width height"))
            {
                if (PropertyUI::FloatRange("clips", "Near", nearClip, "Far", farClip, .01f))
                {
                    if (perspective) camera.SetPerspective(camera.GetPerspectiveVerticalFOV(), nearClip, farClip);
                    else camera.SetOrthographic(camera.GetOrthographicSize(), nearClip, farClip);
                }
                PropertyUI::Checkbox("fixed-aspect", "Fix ratio", component.FixedAspectRatio);
                if (visibleGate) ImGui::TextWrapped("Viewport %u × %u px", view.Output.x, view.Output.y);
                ImGui::TextWrapped("Projection %.6g:1 · Studio fits its own output.", aspect);
                if (component.FixedAspectRatio) ImGui::TextWrapped("Only the lock is saved.");
                if (perspective)
                {
                    if (lens.LensProjection)
                    {
                        CameraProperties::Sensor(lens);
                        ImGui::TextWrapped("Vertical FOV %.6g°", glm::degrees(lens.VerticalFOV(aspect)));
                    }
                    else
                    {
                        ImGui::TextWrapped("Equivalent %.4g mm on %.5g × %.5g mm",
                            CameraProperties::FocalLength(lens, aspect, camera.GetPerspectiveVerticalFOV()),
                            lens.SensorWidthMM, lens.SensorHeightMM);
                        ImGui::TextWrapped("Choose Lens to edit the sensor.");
                    }
                    ImGui::TextWrapped("Active sensor height %.5g mm", lens.ActiveSensorHeightMM(aspect));
                }
            }
            const auto& scene = m_Context->Presentation();
            const char* inactive = scene.SceneReferred ? view.Inactive :
                "Camera effects need scene-referred presentation in Scene Settings.";
            if (inactive) PropertyUI::Validation(inactive);

            auto policy = component.ExposureOverride.value_or(scene.Exposure);
            std::snprintf(summary, sizeof(summary), "%s · %s · %+.3g EV",
                component.ExposureOverride ? "Override" : "Scene",
                policy.Mode == ExposureMode::Automatic ? "Auto" : "Manual", policy.CompensationStops);
            if (state.Section("Exposure", summary,
                              "exposure automatic manual compensation stops lock metering aperture f-stop f/ shutter duration iso ev100 studio thin lens"))
            {
                if (CameraProperties::Compensation(policy))
                    component.ExposureOverride = policy;
                if (!component.ExposureOverride)
                {
                    if (ImGui::Button("Override exposure")) component.ExposureOverride = scene.Exposure;
                    PropertyUI::Help("Copy scene settings into this shot. Editing EV also creates an override.");
                    if (!state.Search.empty() && state.Matches("metering lock mode"))
                        ImGui::TextWrapped("Override to edit metering for this shot.");
                }
                else if (ImGui::Button("Use scene exposure"))
                    component.ExposureOverride.reset();
                if (component.ExposureOverride)
                {
                    auto& exposure = *component.ExposureOverride;
                    int mode = int(exposure.Mode);
                    if (PropertyUI::Combo("exposure-mode", "Mode", mode, "Manual physical\0Automatic\0",
                                          CameraProperties::FieldWidth(9)))
                        exposure.Mode = ExposureMode(mode);
                    DrawCameraMetering(exposure);
                }
                policy = component.ExposureOverride.value_or(scene.Exposure);
                if (policy.Mode == ExposureMode::Automatic && !state.Search.empty() && state.Matches("iso ev100"))
                    ImGui::TextWrapped("Choose manual exposure to edit ISO.");
                CameraProperties::PhotographicControls(state, lens, policy);
                if (state.Details("Studio requirements", "studio thin lens"))
                {
                    ImGui::TextWrapped("Named stills need scene-referred perspective with manual exposure.");
                    ImGui::TextWrapped("Thin lens also needs physical framing, manual focus and a rigid camera hierarchy.");
                }
            }

            auto& defocus = component.DepthOfField;
            if (defocus.TrackedSubject)
                std::snprintf(summary, sizeof(summary), "Tracking · Blur %s", defocus.Enabled ? "on" : "off");
            else
                std::snprintf(summary, sizeof(summary), "%.4g m · Blur %s", lens.FocusDistance, defocus.Enabled ? "on" : "off");
            if (perspective && state.Section("Focus", summary,
                                             "focus tracking subject distance depth of field blur bokeh pupil blades rotation half-life focal length prime"))
            {
                if (defocus.TrackedSubject)
                {
                    if (ImGui::Button("Clear tracking")) defocus.TrackedSubject = 0;
                }
                else if (PickCameraFocus)
                {
                    const char* blocked = component.LensEffects.Distortion != 0 ? "Turn off distortion in Lens effects." :
                        !view.CanPick ? "Pick in Raster outside Pilot or still rendering." : nullptr;
                    ImGui::BeginDisabled(blocked != nullptr);
                    pickFocus = ImGui::Button("Pick focus");
                    ImGui::EndDisabled();
                    PropertyUI::Help("Open the shot and click a solid surface to set focus distance.");
                    if (blocked) ImGui::TextWrapped("%s", blocked);
                }
                PropertyUI::Checkbox("depth-of-field", "Blur", defocus.Enabled, nullptr, {"Raster depth of field"});
                PropertyUI::DragFloat("focus-distance", defocus.TrackedSubject ? "Fallback" : "Distance",
                    lens.FocusDistance, .05f, lens.FocalLengthMM / 1000.f + .001f, 100000, "%.7g m");
                targetPicker("focus-subject", "Subject", defocus.TrackedSubject,
                    [entity](Entity candidate) { return candidate != entity; }, "Manual focus");

                if (defocus.TrackedSubject && defocus.Enabled)
                {
                    auto subject = m_Context->GetEntityByUUID(defocus.TrackedSubject);
                    const auto world = m_Context->GetRenderWorldTransform(entity);
                    const auto depth = subject ? glm::dot(glm::vec3(m_Context->GetRenderWorldTransform(subject)[3] - world[3]),
                        -glm::normalize(glm::vec3(world[2]))) : 0.f;
                    if (std::isfinite(depth) && depth > lens.FocalLengthMM / 1000.)
                        ImGui::TextWrapped("Subject depth %.4g m · smoothing may lag", depth);
                    else ImGui::TextWrapped("Using fallback distance");
                }
                if (!lens.LensProjection && (defocus.Enabled || state.Details("Blur lens", "focal length prime")))
                {
                    PropertyUI::DragFloat("focal-length", "Blur lens", lens.FocalLengthMM, .2f, 1, 2000, "%.7g mm",
                                          nullptr, {"Focal length affects blur. FOV still controls framing."});
                    CameraProperties::Prime(lens);
                }
                if (!defocus.Enabled && !state.Search.empty() && state.Matches("bokeh pupil blades rotation half-life"))
                    ImGui::TextWrapped("Enable blur to edit its shape and timing.");
                if (defocus.Enabled)
                {
                    int quality = int(defocus.Quality);
                    if (PropertyUI::Combo("depth-of-field-quality", "Quality", quality, "Balanced\0Cinematic\0"))
                        defocus.Quality = DepthOfFieldQuality(quality);
                    bool polygon = defocus.ApertureBlades != 0;
                    if (PropertyUI::Checkbox("pupil-outlined", "Polygon", polygon, nullptr, {"Use a polygonal aperture"}))
                        defocus.ApertureBlades = polygon ? 6u : 0u;
                    if (polygon)
                    {
                        int blades = int(defocus.ApertureBlades);
                        if (PropertyUI::DragInt("aperture-blades", "Blades", blades, 1, 3, 11))
                            defocus.ApertureBlades = unsigned(blades);
                        float degrees = glm::degrees(defocus.ApertureRotation);
                        if (PropertyUI::DragFloat("aperture-rotation", "Rotation", degrees, 1, -360, 360, "%.4g°"))
                            defocus.ApertureRotation = glm::radians(degrees);
                    }
                    PropertyUI::DragFloat("focus-half-life", "Half-life", defocus.FocusHalfLife, .01f, 0, 5, "%.4g s");
                    ImGui::TextWrapped("Aperture is shared with Exposure.");
                }
            }
            if (!(lens == original)) camera.SetPhysicalCamera(lens);

            auto& motion = component.MotionBlur;
            if (state.Section("Motion blur", !motion.Enabled ? "Off" :
                             motion.Shutter == MotionShutterMode::Angle ? "Angle" : "Physical duration",
                             "motion blur shutter angle duration quality"))
            {
                PropertyUI::Checkbox("motion-blur", "Enabled", motion.Enabled, nullptr, {"Motion blur needs history. Cuts reset history."});

                if (motion.Enabled)
                {
                    int mode = int(motion.Shutter);
                    if (PropertyUI::Combo("motion-shutter", "Shutter", mode, "Duration\0Angle\0"))
                        motion.Shutter = MotionShutterMode(mode);
                    if (motion.Shutter == MotionShutterMode::Angle)
                        PropertyUI::DragFloat("motion-angle", "Angle", motion.ShutterAngleDegrees, 1, 0, 360, "%.6g°");
                    int quality = int(motion.Quality);
                    if (PropertyUI::Combo("motion-quality", "Quality", quality, "Balanced\0Cinematic\0"))
                        motion.Quality = MotionBlurQuality(quality);
                    if (motion.Shutter == MotionShutterMode::Duration)
                        ImGui::TextWrapped("%s · Edit shutter in Exposure", CameraProperties::Shutter(lens.ShutterSeconds).c_str());
                }
            }
            auto assetStatus = [&](CameraProperties::AssetStatus& status, const std::filesystem::path& path,
                                   const char* label) {
                const auto assets = m_Context->GetAssets();
                if (!assets || path.empty()) return;
                if (status.Reference != path || status.Epoch != assets->Epoch() || status.Root != assets->Root())
                {
                    status = {assets->Epoch(), path, assets->Root(), false};
                    try { status.Available = std::filesystem::is_regular_file(Project::ResolveOwnedAsset(assets->Root(), path)); }
                    catch (const std::exception&) {}
                }
                if (!status.Available) PropertyUI::Validation("File unavailable. Drop a replacement or refresh the Content Browser.");
                else if (RevealAsset && ImGui::Button(label))
                    RevealAsset(Project::ResolveOwnedAsset(assets->Root(), path));
            };

            auto& optics = component.LensEffects;
            const bool bloom = component.BloomOverride.value_or(scene.Bloom.Enabled) && scene.Bloom.Intensity > 0;
            const bool flare = optics.FlareStrength > 0 && (optics.GhostCount || optics.HaloStrength > 0 ||
                               optics.Starburst > 0 || optics.AnamorphicStreak > 0);
            const bool dirtRequested = (bloom || flare) && optics.DirtStrength > 0 && !optics.DirtTexture.empty();
            const int enabled = bloom + flare + dirtRequested + (optics.Vignette > 0) + (optics.ChromaticPixels > 0) +
                                (optics.Distortion != 0) + (optics.Grain > 0);
            std::snprintf(summary, sizeof(summary), "%d %s%s", enabled, inactive ? "inactive" : "enabled",
                !component.BloomOverride ? "" : *component.BloomOverride ? " · Bloom override on" : " · Bloom override off");
            if (state.Section("Lens effects", enabled || component.BloomOverride ? summary : "Off",
                              "lens effects bloom flare ghost halo starburst aperture reflection streak dirt vignette chromatic distortion grain"))
            {
                int style = int(optics.Style);
                if (PropertyUI::Combo("flare-style", "Flare", style, "Classic\0Soft reflections\0Aperture\0", CameraProperties::FieldWidth(9)))
                    optics.Style = FlareStyle(style);
                PropertyUI::DragFloat("flare-strength", "Strength", optics.FlareStrength, .01f, 0, 1);
                if (optics.FlareStrength == 0) ImGui::TextDisabled("Flare off · raise strength");
                else if (!flare) ImGui::TextWrapped("Add ghosts, a halo, a starburst or a streak.");
                if (state.Details("Flare details", "ghost halo starburst streak reset flare"))
                {
                    if (ImGui::SmallButton("Reset flare")) {
                        optics.FlareStrength = optics.Starburst = optics.AnamorphicStreak = optics.HaloStrength = 0;
                        optics.GhostCount = 3;
                        optics.GhostSpacing = .42f;
                        optics.HaloRadius = .24f;
                        optics.Style = FlareStyle::Classic;
                    }
                    int ghosts = int(optics.GhostCount);
                    if (PropertyUI::DragInt("flare-ghosts", "Ghosts", ghosts, 1, 0, 4))
                        optics.GhostCount = unsigned(ghosts);
                    PropertyUI::DragFloat("ghost-spacing", "Ghost spacing", optics.GhostSpacing, .01f, .12f, .8f);
                    PropertyUI::DragFloat("halo-strength", "Halo strength", optics.HaloStrength, .01f, 0, 1);
                    PropertyUI::DragFloat("halo-radius", "Halo radius", optics.HaloRadius, .01f, .05f, .5f);
                    PropertyUI::DragFloat("flare-starburst", "Starburst", optics.Starburst, .01f, 0, 1);
                    PropertyUI::DragFloat("flare-streak", "Anamorphic streak", optics.AnamorphicStreak, .01f, 0, 1);
                }
                int bloomChoice = component.BloomOverride ? (*component.BloomOverride ? 1 : 2) : 0;
                const char* choices = scene.Bloom.Enabled ? "Scene · on\0Override on\0Override off\0" :
                                                            "Scene · off\0Override on\0Override off\0";
                if (PropertyUI::Combo("camera-bloom", "Bloom", bloomChoice, choices, CameraProperties::FieldWidth(8)))
                    component.BloomOverride = bloomChoice ? std::optional<bool>(bloomChoice == 1) : std::nullopt;
                if (scene.Bloom.Intensity <= 0 && component.BloomOverride.value_or(scene.Bloom.Enabled))
                    ImGui::TextWrapped("Scene bloom intensity is zero.");
                const auto dirt = optics.DirtTexture.empty() ? std::string("Drop an image asset") : optics.DirtTexture.generic_u8string();
                PropertyUI::ReadOnly("lens-dirt", "Lens dirt", dirt.c_str());
                if (ImGui::BeginDragDropTarget()) {
                    if (auto payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                        try {
                            const auto assets = m_Context->GetAssets();
                            if (!assets) throw std::runtime_error("Open a project before assigning lens dirt");
                            auto candidate = optics;
                            candidate.DirtTexture = Project::MakeAssetReference(assets->Root(),
                                ContentBrowserPath(payload->Data, payload->DataSize));
                            candidate.Validate();
                            optics = std::move(candidate);
                        } catch (const std::exception& error) { m_HierarchyError = error.what(); }
                    }
                    ImGui::EndDragDropTarget();
                }
                if (!optics.DirtTexture.empty()) {
                    assetStatus(state.Dirt, optics.DirtTexture, "Reveal lens dirt");
                    if (!bloom && !flare) ImGui::TextWrapped("Lens dirt needs bloom or flare.");
                    if (ImGui::Button("Clear lens dirt")) optics.DirtTexture.clear();
                    PropertyUI::DragFloat("dirt-strength", "Dirt strength", optics.DirtStrength, .01f, 0, 4);
                    PropertyUI::DragFloat("dirt-scale", "Dirt scale", optics.DirtScale, .01f, .25f, 4);
                }
                PropertyUI::DragFloat("vignette", "Vignette", optics.Vignette, .01f, 0, 1);
                PropertyUI::DragFloat("chromatic", "Chromatic", optics.ChromaticPixels, .01f, 0, 3, "%.3g px", nullptr, {"Edge offset in pixels at 1080p"});
                PropertyUI::DragFloat("distortion", "Distortion", optics.Distortion, .005f, -.25f, .25f);
                PropertyUI::DragFloat("sensor-grain", "Grain", optics.Grain, .001f, 0, .08f);
            }
            auto& grade = component.ColorGrade;
            if (state.Section("Color grade", grade == ColorGradeSettings{} ? "Neutral" : "Custom",
                              "color grade kelvin white balance tint saturation contrast shadows highlights lut cube"))
            {
                if (ImGui::Button("Reset grade")) grade = {};
                const auto a = ImGui::GetCursorScreenPos();
                const float width = ImGui::GetContentRegionAvail().x;
                const auto b = ImVec2(a.x + width, a.y + ImGui::GetFontSize() * .3f);
                const auto cool = IM_COL32(130,190,255,255), warm = IM_COL32(255,163,90,255);
                ImGui::GetWindowDrawList()->AddRectFilledMultiColor(a,b,warm,cool,cool,warm);
                ImGui::Dummy({width,b.y-a.y});
                ImGui::TextWrapped("2000 K · Neutral 6504 K · 12000 K");
                PropertyUI::DragFloat("white-kelvin", "White", grade.WhiteKelvin, 10, 2000, 12000, "%.0f K", nullptr, {"White balance in kelvin"});
                PropertyUI::DragFloat("tint-uv", "Tint", grade.TintUV, .0001f, -.02f, .02f, "%.4f", nullptr, {"CIE 1960 UV"});
                PropertyUI::DragFloat("saturation", "Saturation", grade.Saturation, .01f, 0, 2);
                PropertyUI::DragFloat("contrast", "Contrast", grade.Contrast, .01f, -1, 1);
                PropertyUI::DragFloat("grading-shadows", "Shadows", grade.Shadows, .01f, -1, 1);
                PropertyUI::DragFloat("grading-highlights", "Highlights", grade.Highlights, .01f, -1, 1);
                const auto label = grade.LUT.empty() ? std::string("Drop a linear .cube asset") : grade.LUT.generic_u8string();
                PropertyUI::ReadOnly("color-lut", "Grading LUT", label.c_str());
                if (ImGui::BeginDragDropTarget()) {
                    if (auto payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM")) {
                        try {
                            const auto assets = m_Context->GetAssets();
                            if (!assets) throw std::runtime_error("Open a project before assigning a camera LUT");
                            auto candidate = grade;
                            candidate.LUT = Project::MakeAssetReference(assets->Root(),
                                ContentBrowserPath(payload->Data, payload->DataSize));
                            candidate.Validate();
                            grade = std::move(candidate);
                        } catch (const std::exception& error) { m_HierarchyError = error.what(); }
                    }
                    ImGui::EndDragDropTarget();
                }
                if (!grade.LUT.empty()) {
                    assetStatus(state.LUT, grade.LUT, "Reveal grading LUT");
                    if (ImGui::Button("Clear grading LUT")) grade.LUT.clear();
                    PropertyUI::DragFloat("lut-strength", "LUT strength", grade.LUTStrength, .01f, 0, 1);
                }
            }
        });

    DrawComponent<ScriptComponent>(
        "Script", entity, m_Sections,m_RestoreSections,
        [this, entity](ScriptEditValue &component) mutable
        {
            auto classes = ScriptEngine::GetEntityClasses();
            std::vector<std::string> names;
            for (auto &[name, type] : classes)
                names.push_back(name);
            std::sort(names.begin(), names.end());
            std::optional<std::string> requested;
            {
                PropertyUI::Row classRow("class", "Class");
                if (ImGui::BeginCombo("##value", component.ClassName.empty()
                                                     ? "Select compiled class"
                                                     : component.ClassName.c_str()))
                {
                    if (ImGui::Selectable("None", component.ClassName.empty()))
                        requested = std::string{};
                    for (auto &name : names)
                        if (ImGui::Selectable(name.c_str(), name == component.ClassName))
                            requested = name;
                    ImGui::EndCombo();
                }
            }
            const auto scriptID = entity.GetUUID();
            constexpr auto prompt = "Change script class?";
            if (requested && *requested != component.ClassName &&
                !component.ChangeClass(*requested, false))
            {
                m_ScriptClassChange = ScriptClassChange{m_Context->GetIdentity(), scriptID,
                    m_Context->GetAuthoringLifetime(scriptID),
                    m_Context->GetAuthoringComponentVersion(scriptID, typeid(ScriptComponent)),
                    component, *requested};
                ImGui::OpenPopup(prompt);
            }
            if (ImGui::BeginPopupModal(prompt, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            {
                const auto& change = m_ScriptClassChange;
                const bool current = change && change->Document == m_Context->GetIdentity() &&
                    change->Target == uint64_t(scriptID) && change->Lifetime == m_Context->GetAuthoringLifetime(scriptID) &&
                    change->Version == m_Context->GetAuthoringComponentVersion(scriptID, typeid(ScriptComponent)) &&
                    (change->Requested.empty() || classes.count(change->Requested)) && change->Before == component;
                bool close = false;
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 18);
                if (current)
                    ImGui::TextWrapped("Changing %s to %s clears %zu stored field override%s.",
                        component.ClassName.empty() ? "None" : component.ClassName.c_str(),
                        change->Requested.empty() ? "None" : change->Requested.c_str(),
                        component.Fields.size(), component.Fields.size() == 1 ? "" : "s");
                else
                    ImGui::TextWrapped("Script or selection changed. Choose the class again.");
                ImGui::PopTextWrapPos();
                if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                    close = true;
                ImGui::SetItemDefaultFocus();
                if (current)
                {
                    ImGui::SameLine();
                    if (ImGui::Button("Change class") && !close)
                        close = component.ChangeClass(change->Requested, true);
                }
                if (close)
                {
                    ImGui::CloseCurrentPopup();
                    m_ScriptClassChange.reset();
                }
                ImGui::EndPopup();
            }
            if (EditScript && !component.ClassName.empty() && ImGui::Button("Open Script"))
                EditScript(component.ClassName);
            if (ImGui::CollapsingHeader("Script authoring help"))
                ImGui::TextWrapped(
                    "Project > Create Script / Build Scripts. Fields are authored overrides; "
                    "unset fields use C# defaults, which are not evaluated here.");
            auto type = ScriptEngine::GetEntityClass(component.ClassName);
            if (!type)
            {
                if (!component.ClassName.empty())
                    ImGui::TextWrapped(
                        "Class unavailable. Build Scripts or select an existing compiled class.");
                auto &stored = component.Fields;
                for (auto &[name, value] : stored) {
                    if (value.Field.Type != ScriptFieldType::Entity) continue;
                    ImGui::PushID(name.c_str());
                    const auto id = value.GetValue<uint64_t>();
                    auto target = m_Context->GetEntityByUUID(id);
                    const auto text = !id ? std::string("Explicit null")
                        : target ? ScriptEntityPicker::Path(*m_Context, target) + " · " + ScriptEntityPicker::Identity(target)
                                 : "Missing entity #" + std::to_string(id);
                    PropertyUI::ReadOnly("stored-entity", name.c_str(), text.c_str());
                    ImGui::BeginDisabled(!id);
                    if (ImGui::SmallButton("Clear stored reference"))
                        component.ClearStoredEntityReference(name);
                    ImGui::EndDisabled();
                    PropertyUI::Help("Writes an explicit unassigned entity override. Other stored fields are retained; the C# constructor default is not evaluated.");
                    ImGui::PopID();
                }
                return;
            }
            auto &values = component.Fields;
            for (auto &[name, field] : type->GetFields())
            {
                if (field.Type == ScriptFieldType::None)
                    continue;
                ImGui::PushID(name.c_str());
                auto found = values.find(name);
                bool authored = found != values.end() && found->second.Field.Type == field.Type;
                if (!authored)
                {
                    {
                        PropertyUI::Row row("default", name.c_str());
                        ImGui::TextWrapped("C# default (value not evaluated)");
                        if (ImGui::SmallButton("Create override..."))
                            ImGui::OpenPopup("New override");
                        if (ImGui::BeginPopup("New override"))
                        {
                            ImGui::TextWrapped(
                                "An explicit override starts at zero / unassigned. This is "
                                "not the C# constructor value.");
                            if (ImGui::Button("Create explicit override"))
                            {
                                ScriptFieldInstance initial;
                                initial.Field = {field.Type, name};
                                values[name] = initial;
                                ImGui::CloseCurrentPopup();
                            }
                            ImGui::EndPopup();
                        }
                    }
                    ImGui::PopID();
                    continue;
                }
                ScriptFieldInstance value;
                if (authored)
                    value = found->second;
                value.Field = {field.Type, name};
                bool changed = false;
                switch (field.Type)
                {
                case ScriptFieldType::Float:
                {
                    auto x = value.GetValue<float>();
                    changed = PropertyUI::DragFloat("value", name.c_str(), x, .05f);
                    value.SetValue(x);
                    break;
                }
                case ScriptFieldType::Double:
                {
                    auto x = value.GetValue<double>();
                    changed = PropertyUI::Double("value", name.c_str(), x);
                    value.SetValue(x);
                    break;
                }
                case ScriptFieldType::Bool:
                {
                    auto x = value.GetValue<bool>();
                    changed = PropertyUI::Checkbox("value", name.c_str(), x);
                    value.SetValue(x);
                    break;
                }
                case ScriptFieldType::Vector2:
                {
                    auto x = value.GetValue<glm::vec2>();
                    changed = PropertyUI::Vector("value", name.c_str(), glm::value_ptr(x), 2, .05f);
                    value.SetValue(x);
                    break;
                }
                case ScriptFieldType::Vector3:
                {
                    auto x = value.GetValue<glm::vec3>();
                    changed = PropertyUI::Vector("value", name.c_str(), glm::value_ptr(x), 3, .05f);
                    value.SetValue(x);
                    break;
                }
                case ScriptFieldType::Vector4:
                {
                    auto x = value.GetValue<glm::vec4>();
                    changed = PropertyUI::Vector("value", name.c_str(), glm::value_ptr(x), 4, .05f);
                    value.SetValue(x);
                    break;
                }
                case ScriptFieldType::Entity:
                {
                    auto id = value.GetValue<uint64_t>();
                    changed = ScriptEntityPicker::Draw(*m_Context, name.c_str(), id, m_ScriptEntitySearch);
                    if (changed) value.SetValue<uint64_t>(id);
                    break;
                }
                case ScriptFieldType::Prefab:
                {
                    PropertyUI::Row row("value", name.c_str());
                    if (ImGui::BeginCombo("##value", value.AssetReference.empty()
                                                         ? "None"
                                                         : value.AssetReference.c_str()))
                    {
                        if (ImGui::Selectable("None", value.AssetReference.empty()))
                        {
                            value.AssetReference.clear();
                            changed = true;
                        }
                        auto root = Project::GetAssetDirectory();
                        if (!m_PrefabChoicesReady || ImGui::Button("Refresh prefabs"))
                        {
                            m_PrefabChoicesReady = true;
                            m_PrefabChoices.clear();
                            std::error_code error;
                            for (auto it = std::filesystem::recursive_directory_iterator(root, error);
                                 !error && it != std::filesystem::recursive_directory_iterator();
                                 it.increment(error))
                                if (it->is_regular_file(error) && it->path().extension() == ".hprefab")
                                    m_PrefabChoices.push_back(
                                        it->path().lexically_relative(root).generic_u8string());
                            std::sort(m_PrefabChoices.begin(), m_PrefabChoices.end());
                        }
                        for (auto &path : m_PrefabChoices)
                            if (ImGui::Selectable(path.c_str(), path == value.AssetReference))
                            {
                                try
                                {
                                    Prefab::Load(root, std::filesystem::u8path(path));
                                    value.AssetReference = path;
                                    changed = true;
                                }
                                catch (const std::exception &error)
                                {
                                    if (ReportError)
                                        ReportError(error.what());
                                    else
                                        HZ_ERROR("Select prefab: {}", error.what());
                                }
                            }
                        ImGui::EndCombo();
                    }
                    break;
                }
                case ScriptFieldType::Sprite:
                {
                    SpriteReference r{std::filesystem::u8path(value.AssetReference), value.AssetID};
                    changed = SpritePicker(name.c_str(), r, m_Pickers[ImGui::GetID("sprite-field")],
                                           OpenAsset, [this] { return CanEdit(); });
                    value.AssetReference = r.Sheet.generic_u8string();
                    value.AssetID = r.Region;
                    break;
                }
                case ScriptFieldType::SpriteAnimation:
                {
                    AnimationReference r{std::filesystem::u8path(value.AssetReference), value.AssetID};
                    changed = ClipPicker(name.c_str(), r, m_Pickers[ImGui::GetID("clip-field")],
                                         OpenAsset, [this] { return CanEdit(); });
                    value.AssetReference = r.Sheet.generic_u8string();
                    value.AssetID = r.Clip;
                    break;
                }
#define HZ_FIELD_NUMBER(Type, Cpp, Gui)                                                                 \
    case ScriptFieldType::Type:                                                                         \
    {                                                                                                   \
        auto x = value.GetValue<Cpp>();                                                                 \
        changed = PropertyUI::Scalar("value", name.c_str(), Gui, &x);                                   \
        value.SetValue(x);                                                                              \
        break;                                                                                          \
    }
                    HZ_FIELD_NUMBER(Char, uint16_t, ImGuiDataType_U16)
                    HZ_FIELD_NUMBER(Byte, int8_t, ImGuiDataType_S8)
                    HZ_FIELD_NUMBER(Short, int16_t, ImGuiDataType_S16)
                    HZ_FIELD_NUMBER(Int, int32_t, ImGuiDataType_S32)
                    HZ_FIELD_NUMBER(Long, int64_t, ImGuiDataType_S64)
                    HZ_FIELD_NUMBER(UByte, uint8_t, ImGuiDataType_U8)
                    HZ_FIELD_NUMBER(UShort, uint16_t, ImGuiDataType_U16)
                    HZ_FIELD_NUMBER(UInt, uint32_t, ImGuiDataType_U32)
                    HZ_FIELD_NUMBER(ULong, uint64_t, ImGuiDataType_U64)
#undef HZ_FIELD_NUMBER
                case ScriptFieldType::None:
                    break;
                }
                if (changed)
                    values[name] = value;
                {
                    PropertyUI::Row resetRow("default", "Override");
                    if (ImGui::SmallButton("Use C# default"))
                        values.erase(name);
                }
                ImGui::PopID();
            }
        });

    Entity revealLight;
    DrawLights(entity, revealLight);
    bool requestProbeBake = false;
    DrawUIComponent<ReflectionProbeComponent>(
        "Reflection Probe", entity, m_Sections, m_RestoreSections, [&](auto &probe) {
            const auto assets = m_Context->GetAssets();
            AssetPicker("probe-cubemap", "Prepared HDR", probe.Environment, ".henv", assets,
                        m_AssetPickers[ImGui::GetID("probe-picker")], OpenAsset);
            PropertyUI::Checkbox("probe-enabled", "Enabled", probe.Enabled);
            if (BakeProbe)
            {
                int resolution = probe.BakeResolution == 128 ? 0 : probe.BakeResolution == 256 ? 1 : 2;
                if (PropertyUI::Combo("probe-bake-size", "Bake face size", resolution, "128\0" "256\0" "512\0"))
                    probe.BakeResolution = 128u << resolution;
                const auto status = ProbeBakeStatus ? ProbeBakeStatus() : std::string{};
                if (status.empty())
                {
                    ImGui::BeginDisabled(Availability && !Availability(EditorAction::StartTool));
                    requestProbeBake = ImGui::Button("Bake Static Probe");
                    ImGui::EndDisabled();
                }
                else
                {
                    ImGui::TextUnformatted(status.c_str());
                    if (CancelProbeBake && ImGui::Button("Cancel Probe Bake"))
                        CancelProbeBake();
                }
            }
            PropertyUI::Vector("influence-size", "Influence half size", &probe.InfluenceHalfSize.x, 3);
            PropertyUI::DragFloat("blend-distance", "Blend distance", probe.BlendDistance, .05f);
            PropertyUI::Vector("projection-size", "Projection half size", &probe.ProjectionHalfSize.x, 3);
            PropertyUI::Vector("projection-offset", "Projection offset", &probe.ProjectionOffset.x, 3);
            PropertyUI::Help("World-space offset from the capture point. The projection box must contain the influence box.");
            if (assets && !probe.Environment.empty())
            {
                const auto environment = assets->Environment(probe.Environment);
                PropertyUI::Validation(environment.Error.c_str());
                if (environment.Accepted)
                {
                    ImGui::Text("%u px specular faces", environment.Accepted->Specular.Side);
                    const auto& stamp = environment.Accepted->Daylight;
                    const auto& live = m_Context->PublishedDaylight();
                    if (m_Context->Presentation().Daylight.Linked)
                    {
                        if (!stamp)
                            ImGui::TextWrapped("Static probe. No linked daylight recorded.");
                        else if (!live.Sky || !m_Context->DaylightProblem().empty() || !m_Context->RenderError().empty())
                            ImGui::TextWrapped("Waiting for a valid sun to compare with this bake.");
                        else if (!stamp->Matches(live.Sky->Producer, live.Sun.ToSun, live.Haze))
                            ImGui::TextWrapped("Stale daylight. Pause at the desired time and bake this probe again.");
                        else
                            ImGui::TextDisabled("Sun and haze match the bake.");
                    }
                    else if (stamp)
                        ImGui::TextWrapped("This static probe was baked with linked daylight.");
                }
            }
        });
    if (requestProbeBake)
        BakeProbe(entity);
    DrawUIComponent<SpriteRendererComponent>(
        "Sprite Renderer", entity, m_Sections,m_RestoreSections,
        [this, worldSprite=!entity.HasComponent<UIRectComponent>()](auto &component)
        {
            PropertyUI::Color("Color", "Color", glm::value_ptr(component.Color));

            SpriteSourceEditor(component, m_Pickers[ImGui::GetID("source-picker")], OpenAsset,
                               [this] { return CanEdit(); }, worldSprite);
        });
    DrawComponent<SpriteAnimationComponent>(
        "Sprite Animation", entity, m_Sections,m_RestoreSections,
        [this](auto &component)
        {
            if (ClipPicker("Clip", component.DefaultClip, m_Pickers[ImGui::GetID("animation-picker")],
                           OpenAsset, [this] { return CanEdit(); }))
                component.ResetRuntime();
            if (!component.Graph.empty())
            {
                ImGui::TextWrapped("Sprite graph · %s", component.Graph.generic_u8string().c_str());
                if (ImGui::Button("Open graph") && OpenAsset && Project::GetActive())
                    OpenAsset(Project::GetActive()->GetAssetRoot() / component.Graph);
                ImGui::SameLine();
                if (ImGui::Button("Clear graph"))
                {
                    component.Graph.clear();
                    component.ResetRuntime();
                }
                if (!component.GraphError.empty()) PropertyUI::Validation(component.GraphError.c_str());
                ImGui::TextWrapped("The direct clip is the fallback if the graph cannot resolve.");
            }
            PropertyUI::Checkbox("Autoplay", "Autoplay", component.Autoplay);
            if (PropertyUI::Double("speed", "Speed", component.Speed, .1))
                component.PreparedEpoch = 0;
            ImGui::TextWrapped(
                "Animation supplies the rendered sprite while assigned. Clearing/removing it "
                "restores the static sprite source. Speed zero holds the frame.");
            if (!component.Error.empty())
                ImGui::TextColored({1, .4f, .3f, 1}, "%s", component.Error.c_str());
        });

    DrawUIComponent<CircleRendererComponent>(
        "Circle Renderer", entity, m_Sections,m_RestoreSections,
        [](auto &component)
        {
            PropertyUI::Color("Color", "Color", glm::value_ptr(component.Color));
            PropertyUI::DragFloat("Thickness", "Thickness", component.Thickness, 0.025f, 0.0f, 1.0f);
            PropertyUI::DragFloat("Fade", "Fade", component.Fade, 0.00025f, 0.0f, 1.0f);
        });

    DrawComponent<AudioSourceComponent>("Audio Source", entity, m_Sections,m_RestoreSections,[](auto& source) {
        std::string clip=source.Clip.generic_u8string();
        if(PropertyUI::Text("Clip", "WAV under Assets",clip))source.Clip=std::filesystem::u8path(clip);
        PropertyUI::Help("Type a path relative to Assets, such as Audio/Jump.wav. Enable Play on start to hear it in Play. Stop or changing scenes releases voices.");
        ImGui::SliderFloat("Gain",&source.Gain,0,1);
        ImGui::Checkbox("Loop",&source.Loop);ImGui::Checkbox("Play on start",&source.PlayOnStart);
    });
    DrawComponent<Rigidbody2DComponent>(
        "Rigidbody 2D", entity, m_Sections,m_RestoreSections,
        [](auto &component)
        {
            const Rigidbody2DComponent defaults;
            const char *bodyTypeStrings[] = {"Static", "Dynamic", "Kinematic"};
            const char *currentBodyTypeString = bodyTypeStrings[(int)component.Type];
            {
                PropertyUI::Row bodyRow("body-type", "Body Type");
                if (ImGui::BeginCombo("##value", currentBodyTypeString))
                {
                    for (int i = 0; i < 3; i++)
                    {
                        bool isSelected = currentBodyTypeString == bodyTypeStrings[i];
                        if (ImGui::Selectable(bodyTypeStrings[i], isSelected))
                        {
                            currentBodyTypeString = bodyTypeStrings[i];
                            component.Type = (Rigidbody2DComponent::BodyType)i;
                        }

                        if (isSelected)
                            ImGui::SetItemDefaultFocus();
                    }

                    ImGui::EndCombo();
                }
            }
            PropertyUI::Checkbox("Fixed Rotation", "Fixed Rotation", component.FixedRotation,
                                 &defaults.FixedRotation);
            PropertyUI::DragFloat("Gravity Scale", "Gravity Scale", component.GravityScale, 0.05f,
                                  -10.0f, 10.0f, "%.2f", &defaults.GravityScale);
        },[this](const std::string& error){HierarchyFailed(error);});

    const auto layerBits = [](const char* label, uint32_t& bits)
    {
        ImGui::PushID(label);
        PropertyUI::Scalar("bits", label, ImGuiDataType_U32, &bits);
        const auto project = Project::GetActive();
        if (project && !project->GetConfig().CollisionLayers.empty() && ImGui::TreeNode("Named layers"))
        {
            const auto& names = project->GetConfig().CollisionLayers;
            for (size_t i = 0; i < names.size(); ++i)
            {
                const uint32_t bit = uint32_t(1) << i;
                bool selected = (bits & bit) != 0;
                if (ImGui::Checkbox(names[i].c_str(), &selected))
                    bits = selected ? bits | bit : bits & ~bit;
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    };

    DrawComponent<StaticCollider3DComponent>(
        "Collider 3D", entity, m_Sections, m_RestoreSections,
        [&](auto& collider)
        {
            const auto diagnostic = m_Context->GetPhysics3DDiagnostic(entity);
            if (!diagnostic.empty()) ImGui::TextWrapped("%s", diagnostic.c_str());
            const char* motions[] = {"Static", "Kinematic", "Dynamic"};
            int motion = collider.Translation.TravelTicks ? int(BodyMotion3D::Kinematic) : int(collider.Motion);
            if (ImGui::Combo("Motion", &motion, motions, IM_ARRAYSIZE(motions)))
            {
                collider.Motion = BodyMotion3D(motion);
                if (collider.Motion != BodyMotion3D::Kinematic) collider.Translation = {};
                if (collider.Motion == BodyMotion3D::Dynamic) collider.Layer = CollisionLayer3D::Solid;
            }
            const char* shapes[] = {"Box", "Sphere", "Capsule", "Convex hull"};
            int shape = collider.Hull.empty() ? int(collider.Primitive) : 3;
            if (ImGui::Combo("Shape", &shape, shapes, IM_ARRAYSIZE(shapes)))
            {
                collider.Hull.clear();
                collider.Primitive = shape == 3 ? Primitive3D::Box : Primitive3D(shape);
                if (shape == 3)
                {
                    const auto h = collider.HalfExtents;
                    for (float x : {-h.x,h.x}) for (float y : {-h.y,h.y}) for (float z : {-h.z,h.z})
                        collider.Hull.emplace_back(x,y,z);
                }
            }
            const bool dynamic = motion == int(BodyMotion3D::Dynamic);
            if (shape == 0)
            {
                // Merely inspecting a repairable box must preserve every authored axis.
                const float minimum = dynamic ? .05f : .005f;
                auto half = collider.HalfExtents;
                if (PropertyUI::Vector("Half extents", "Half extents (m)", glm::value_ptr(half), 3, .05f))
                    for (int axis = 0; axis < 3; ++axis)
                        if (half[axis] != collider.HalfExtents[axis])
                            collider.HalfExtents[axis] = std::max(half[axis], minimum);
                if (dynamic && glm::any(glm::lessThan(collider.HalfExtents, glm::vec3(minimum))))
                    PropertyUI::Validation("Set each dynamic box half extent to at least 0.05 m or choose Static.");
            }
            else if (shape == 3)
            {
                if (ImGui::TreeNode("Hull points"))
                {
                    for (size_t i = 0; i < collider.Hull.size(); ++i)
                    {
                        ImGui::PushID(int(i));
                        ImGui::DragFloat3("##point", glm::value_ptr(collider.Hull[i]), .025f);
                        ImGui::PopID();
                    }
                    if (collider.Hull.size() < StaticCollider3DComponent::MaxHullPoints && ImGui::Button("Add point"))
                        collider.Hull.emplace_back(0.f);
                    if (collider.Hull.size() > 4 && ImGui::Button("Remove last point"))
                        collider.Hull.pop_back();
                    ImGui::TreePop();
                }
            }
            else
            {
                ImGui::DragFloat("Radius (m)", &collider.Radius, .01f, dynamic ? .05f : .005f, 8192);
                if (shape == 2) ImGui::DragFloat("Half-cylinder height (m)", &collider.HalfCylinder, .01f, .005f, 8192);
            }
            if (!dynamic)
            {
                const char* layers[] = {"Solid", "Query only", "Sensor"};
                int layer = int(collider.Layer);
                if (ImGui::Combo("Participation", &layer, layers, IM_ARRAYSIZE(layers))) collider.Layer = CollisionLayer3D(layer);
            }
            if (collider.Layer == CollisionLayer3D::Solid)
            {
                ImGui::DragFloat("Friction", &collider.Friction, .01f, 0, 10);
                ImGui::DragFloat("Restitution", &collider.Restitution, .01f, 0, 1);
            }
            if (dynamic)
            {
                ImGui::DragFloat("Mass (kg)", &collider.Mass, .1f, .001f, 1000000.f);
                ImGui::DragFloat("Linear damping", &collider.LinearDamping, .01f, 0, 100);
                ImGui::DragFloat("Angular damping", &collider.AngularDamping, .01f, 0, 100);
                ImGui::DragFloat("Gravity factor", &collider.GravityFactor, .05f);
                ImGui::Checkbox("Allow sleep", &collider.AllowSleep);
                ImGui::Checkbox("Start awake", &collider.StartAwake);
            }
            if (motion == int(BodyMotion3D::Kinematic))
            {
                if (ImGui::InputScalar("Track travel time (ticks)", ImGuiDataType_U32, &collider.Translation.TravelTicks))
                    collider.Motion = BodyMotion3D::Kinematic;
                if (collider.Translation.TravelTicks)
                    PropertyUI::Vector("Translation offset", "World travel (m)", glm::value_ptr(collider.Translation.Offset), 3, .05f);
                else ImGui::TextUnformatted("Position commands drive this body during Play.");
            }
            DrawScopedValues(entity, UIEditValues::Scope::ColliderFilter, "Collider 3D",
                [&](UIEditValues& values) {
                    layerBits("Category bits (0 = automatic)", values.ColliderFilter->Category);
                    layerBits("Collision mask", values.ColliderFilter->Mask);
                });
            PropertyUI::Checkbox("Show shape", "Show shape in Play", collider.ShowShape);
        });

    DrawComponent<CharacterControllerComponent>(
        "Character Controller", entity, m_Sections, m_RestoreSections,
        [&](auto& character)
        {
            const auto diagnostic = m_Context->GetPhysics3DDiagnostic(entity);
            if (!diagnostic.empty()) ImGui::TextWrapped("%s", diagnostic.c_str());
            ImGui::TextWrapped("Call SetMoveIntent and RequestJump from a C# script to control the character.");
            PropertyUI::Checkbox("Follow camera", "Follow with primary camera", character.FollowWithPrimaryCamera);
            if (character.FollowWithPrimaryCamera)
            {
                PropertyUI::Checkbox("Orbit camera", "Rotate follow offset and avoid walls", character.OrbitFollowCamera);
                CharacterFollow::Draw(*m_Context, entity.GetUUID());
            }
            if (ImGui::TreeNode("Collision filtering"))
            {
                layerBits("Category bits", character.Category);
                layerBits("Collision mask", character.Mask);
                ImGui::TreePop();
            }
            PropertyUI::Checkbox("Motion HUD", "Show live motion and graph", character.ShowDiagnostics);
            Scene::CharacterMotion motion;
            if (m_Context->GetCharacterMotion(entity, motion))
            {
                ImGui::Text("Planar speed %.2f m/s", std::hypot(motion.Velocity.x, motion.Velocity.z));
                ImGui::TextUnformatted(motion.Ground == CapsuleState3D::Support::Grounded ? "Grounded" : "Airborne");
                ImGui::Text("Jump %llu   Land %llu", static_cast<unsigned long long>(motion.JumpTick),
                            static_cast<unsigned long long>(motion.LandTick));
            }
        });

    DrawComponent<CapsuleProbe3DComponent>(
        "Capsule Probe 3D", entity, m_Sections, m_RestoreSections,
        [&](auto& probe)
        {
            const auto diagnostic = m_Context->GetPhysics3DDiagnostic(entity);
            if (!diagnostic.empty()) ImGui::TextWrapped("%s", diagnostic.c_str());
            ImGui::TextWrapped("The entity origin is at the feet. Rigid parents are supported. Live scale and shear suspend movement.");
            PropertyUI::Checkbox("Review controls", "Enable WASD, jump and restart", probe.ReviewControls);
        });

    DrawComponent<BoxCollider2DComponent>(
        "Box Collider 2D", entity, m_Sections,m_RestoreSections,
        [](auto &component)
        {
            const BoxCollider2DComponent defaults;
            PropertyUI::Vector("Offset", "Offset", glm::value_ptr(component.Offset), 2, .1f,
                               glm::value_ptr(defaults.Offset));
            PropertyUI::Vector("Size", "Size", glm::value_ptr(component.Size), 2, .1f,
                               glm::value_ptr(defaults.Size));
            PropertyUI::DragFloat("Density", "Density", component.Density, .01f, 0, 1, "%.3f",
                                  &defaults.Density);
            PropertyUI::DragFloat("Friction", "Friction", component.Friction, .01f, 0, 1, "%.3f",
                                  &defaults.Friction);
            PropertyUI::DragFloat("Restitution", "Restitution", component.Restitution, .01f, 0, 1,
                                  "%.3f", &defaults.Restitution);
            PropertyUI::DragFloat("Restitution Threshold", "Restitution Threshold",
                                  component.RestitutionThreshold, .01f, 0, 0, "%.3f",
                                  &defaults.RestitutionThreshold);
        },[this](const std::string& error){HierarchyFailed(error);});

    DrawComponent<CircleCollider2DComponent>(
        "Circle Collider 2D", entity, m_Sections,m_RestoreSections,
        [](auto &component)
        {
            const CircleCollider2DComponent defaults;
            PropertyUI::Vector("Offset", "Offset", glm::value_ptr(component.Offset), 2, .1f,
                               glm::value_ptr(defaults.Offset));
            PropertyUI::DragFloat("Radius", "Radius", component.Radius, .1f, 0, 0, "%.3f",
                                  &defaults.Radius);
            PropertyUI::DragFloat("Density", "Density", component.Density, .01f, 0, 1, "%.3f",
                                  &defaults.Density);
            PropertyUI::DragFloat("Friction", "Friction", component.Friction, .01f, 0, 1, "%.3f",
                                  &defaults.Friction);
            PropertyUI::DragFloat("Restitution", "Restitution", component.Restitution, .01f, 0, 1,
                                  "%.3f", &defaults.Restitution);
            PropertyUI::DragFloat("Restitution Threshold", "Restitution Threshold",
                                  component.RestitutionThreshold, .01f, 0, 0, "%.3f",
                                  &defaults.RestitutionThreshold);
        },[this](const std::string& error){HierarchyFailed(error);});

    DrawUIComponent<TextComponent>(
        "Text Renderer", entity, m_Sections,m_RestoreSections,
        [this,entity](auto &component) mutable
        {
            if(!m_UIFontInitialized || m_UIFontBound!=component.Font.Family){m_UIFontDraft=component.Font.Family.generic_u8string();m_UIFontBound=component.Font.Family;m_UIFontInitialized=true;}
            auto assign=[&](std::filesystem::path path){try {
                auto assets=m_Context->GetAssets();if(assets && path.is_absolute())path=Project::MakeAssetReference(assets->Root(),path);FontSelection selection{path,component.Font.Style};selection.Validate();
                if(!path.empty()) {if(!assets)throw std::runtime_error("Open a project before assigning a family");ReadFontFamily(Project::ResolveOwnedAsset(assets->Root(),path));}
                component.Font=selection;m_UIFontBound=path;m_UIFontDraft=path.generic_u8string();m_HierarchyError.clear();
            }catch(const std::exception& error){m_HierarchyError=error.what();}};
            auto edit=PropertyUI::Text("font","Font family",m_UIFontDraft);
            if(edit.Committed)assign(std::filesystem::u8path(m_UIFontDraft));
            if(ImGui::BeginDragDropTarget()){if(auto payload=ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))assign(ContentBrowserPath(payload->Data,payload->DataSize));ImGui::EndDragDropTarget();}
            PropertyUI::Help("Empty uses engine Open Sans. Create .hfont assets in Content Browser. Styles use real faces; an absent style uses Regular, never synthesis.");
            int face=int(component.Font.Style);if(PropertyUI::Combo("font-style","Face style",face,"Regular\0Bold\0Italic\0Bold Italic\0"))component.Font.Style=FontStyle(face);
            if(auto assets=m_Context->GetAssets()) {
                auto font=assets->FamilyStatus(component.Font);
                auto faceName=font.Face.lexically_relative(assets->Root());if(faceName.empty() || *faceName.begin()=="..")faceName=std::filesystem::path("[engine]")/font.Face.filename();
                PropertyUI::ReadOnly("actual-face","Resolved face",faceName.generic_u8string().c_str());
                if(font.StyleFallback)ImGui::TextWrapped("Requested face is absent; using Regular.");
                if(font.DefaultFallback)ImGui::TextWrapped("Using engine Regular fallback; authored selection retained.");
                if(!font.Error.empty())ImGui::TextWrapped("%s",font.Error.c_str());
                if(ImGui::TreeNode("Font details")) {
                    char description[128];std::snprintf(description,sizeof(description),"%u pages | %.1f KiB",font.Actual->PageCount(),double(font.Actual->GetAtlasBytes())/1024);
                    PropertyUI::ReadOnly("font-atlas","Pages (estimated)",description);
                    if(!font.Actual->PageError().empty())ImGui::TextWrapped("%s",font.Actual->PageError().c_str());
                    if(!font.Actual->TextWarning().empty())ImGui::TextWrapped("%s",font.Actual->TextWarning().c_str());
                    if(ImGui::SmallButton("Reload family"))assets->Reload(component.Font.Family);
                    if(!component.Font.Family.empty() && OpenAsset){ImGui::SameLine();if(ImGui::SmallButton("Edit family"))OpenAsset(Project::ResolveOwnedAsset(assets->Root(),component.Font.Family));}
                    ImGui::TextWrapped("Check glyph coverage in the font family. CJK, color and vertical text are unsupported.");
                    ImGui::TreePop();
                }
            }
            auto p=m_Context->GetEntityByUUID(m_Context->GetRelationship(entity).Parent);
            if(p&&p.HasComponent<UIDropdownComponent>()&&p.GetComponent<UIDropdownComponent>().Trigger==uint64_t(entity.GetUUID()))PropertyUI::ReadOnly("text","Text","Computed from selection / placeholder");
            else {
                auto beforeSource=component.TextString;
                if(PropertyUI::Multiline("text", "Text", component.TextString) && beforeSource!=component.TextString){
                    auto edit=Text::RemapSpans(beforeSource,component.TextString,component.Spans);component.Spans=std::move(edit.Spans);
                    if(edit.Removed||edit.Shifted)m_UIEmphasisNotice="Source edit: "+std::to_string(edit.Removed)+" affected emphasis ranges removed, "+std::to_string(edit.Shifted)+" unaffected ranges shifted. Undo restores both.";
                }
            }
            if(!m_UIEmphasisNotice.empty())ImGui::TextWrapped("%s",m_UIEmphasisNotice.c_str());
            DrawTextEmphasis(component,entity.HasComponent<UITextEntryComponent>()||(p&&p.HasComponent<UIDropdownComponent>()&&p.GetComponent<UIDropdownComponent>().Trigger==uint64_t(entity.GetUUID())),m_Context->GetAssets());
            PropertyUI::Color("Color", "Color", glm::value_ptr(component.Color));
            PropertyUI::DragFloat("Kerning", "Tracking", component.Kerning, 0.025f);
            PropertyUI::Help("Extra font-height gap per shaped cluster. OpenType kerning is already applied; Arabic joins retain their spacing.");
            PropertyUI::DragFloat("Line Spacing", "Line Spacing", component.LineSpacing, 0.025f);
        });

    m_UIInspectorEdit.Poll(*m_Context,m_History,entity.GetUUID(),CanEdit(),!ImGui::GetIO().AppFocusLost,ImGui::IsKeyPressed(ImGuiKey_Escape,false),ImGui::GetActiveID());
    if(!m_UIInspectorEdit.Error().empty())PropertyUI::Validation(m_UIInspectorEdit.Error().c_str());
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::PopID();
    if (revealLight && m_Context == document && GetSelectedEntity() == entity) {
        FinishUIEdit(false);
        SetSelectedEntity(revealLight);
    }
    else if (removeCamera && GetSelectedEntity() == entity && CanEdit(true))
    {
        FinishUIEdit(false);
        Structural("Remove Camera", [&] { return RemoveAuthoredComponent<CameraComponent>(entity.GetUUID()); });
    }
    else if (role) SetCameraRole(entity.GetUUID(), *role);
    else if ((alignCamera || pickFocus) && GetSelectedEntity() == entity && CanEdit(true))
    {
        FinishUIEdit(false);
        if (alignCamera) AlignCamera(entity);
        else PickCameraFocus(entity);
    }
}

template <typename T> void SceneHierarchyPanel::DisplayAddComponentEntry(const std::string &entryName)
{
    if (m_ComponentFilter.PassFilter(entryName.c_str()) && !m_SelectionContext.HasComponent<T>())
    {
        m_ComponentMatches = true;
        bool allowed=true;
        const char *unavailable="Unparent first: rigidbody and collider owners must be roots";
        if constexpr(std::is_same_v<T,Rigidbody2DComponent> || std::is_same_v<T,BoxCollider2DComponent> || std::is_same_v<T,CircleCollider2DComponent>)allowed=!uint64_t(m_Context->GetRelationship(m_SelectionContext).Parent);
        if constexpr(std::is_same_v<T,UINineSliceComponent>){
            allowed=m_SelectionContext.HasComponent<UIRectComponent>()&&m_SelectionContext.GetComponent<UIRectComponent>().Fit==GameUI::ImageFit::Stretch;
            unavailable="Choose Stretch in UI Rect before adding Nine Slice; it owns border fitting";
        }
        if (ImGui::MenuItem(entryName.c_str(),nullptr,false,allowed) && CanEdit(true))
        {
            try{if(Structural("Add "+entryName,[&]{return AddAuthoredComponent<T>(m_SelectionContext.GetUUID());})){m_HierarchyError.clear();ImGui::CloseCurrentPopup();}}
            catch(const std::exception& e){HierarchyFailed(e.what());}
        }
        if(!allowed)PropertyUI::Help(unavailable);
    }
}

} // namespace Hazel
