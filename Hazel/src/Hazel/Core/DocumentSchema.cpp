#include "hzpch.h"
#include <type_traits>
#include "DocumentSchema.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Assets/FontFamily.h"
#include "Hazel/Assets/ImportedAsset.h"
#include "Hazel/Core/OperationProgress.h"
#include "Hazel/Physics/Physics3D.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Project/RendererRequestsSerializer.h"
#include "Hazel/Project/RuntimeStorage.h"
#include "Hazel/Renderer/Cameras/CameraDefocus.h"
#include "Hazel/Renderer/Cameras/CameraColorGrade.h"
#include "Hazel/Renderer/Cameras/CameraLensEffects.h"
#include "Hazel/Renderer/Cameras/CameraShutter.h"
#include "Hazel/Renderer/Scene/Lighting.h"
#include "Hazel/Renderer/Scene/ReflectionProbe.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Text/TextSpanSerialization.h"
#include "Hazel/UI/RuntimeUIConfig.h"
#include <cmath>
#include <set>

namespace Hazel::DocumentSchema
{
namespace
{
void Finite(const YAML::Node& node, bool wide = false)
{
    if (node.IsSequence()) { for (auto value : node) Finite(value,wide); }
    else if (!std::isfinite(wide?node.as<double>():static_cast<double>(node.as<float>())))
        throw std::runtime_error("Non-finite authored numeric value");
}
void Vector(const YAML::Node& node,size_t size)
{
    if(!node.IsSequence() || node.size()!=size)throw std::runtime_error("Wrong authored vector size (expected "+std::to_string(size)+")");
    Finite(node);
}
}
PhysicalCamera ReadPhysicalLens(const YAML::Node& node)
{
    Keys(node, {"Version", "Projection", "FocalLengthMM", "SensorWidthMM",
                "SensorHeightMM", "Aperture", "ShutterSeconds", "ISO", "FocusDistance"}, "PhysicalLens");
    if (node["Version"].as<unsigned>() != 1)
        throw std::runtime_error("Unsupported PhysicalLens version");
    PhysicalCamera lens;
    lens.LensProjection = node["Projection"].as<bool>();
    lens.FocalLengthMM = node["FocalLengthMM"].as<float>();
    lens.SensorWidthMM = node["SensorWidthMM"].as<float>();
    lens.SensorHeightMM = node["SensorHeightMM"].as<float>();
    lens.Aperture = node["Aperture"].as<float>();
    lens.ShutterSeconds = node["ShutterSeconds"].as<float>();
    lens.ISO = node["ISO"].as<float>();
    lens.FocusDistance = node["FocusDistance"].as<float>();
    lens.Validate();
    return lens;
}
DepthOfFieldSettings ReadDepthOfField(const YAML::Node& node)
{
    Keys(node, {"Version", "Enabled", "Quality", "ApertureBlades", "ApertureRotationRadians", "FocusHalfLifeSeconds", "TrackedSubject"},
         "DepthOfField");
    if (node["Version"].as<unsigned>() != 1)
        throw std::runtime_error("Unsupported DepthOfField version");
    DepthOfFieldSettings settings;
    settings.Enabled = node["Enabled"].as<bool>();
    const auto quality = node["Quality"].as<std::string>();
    if (quality == "Cinematic") settings.Quality = DepthOfFieldQuality::Cinematic;
    else if (quality != "Balanced") throw std::runtime_error("Unknown depth of field quality");
    settings.ApertureBlades = node["ApertureBlades"].as<unsigned>();
    settings.ApertureRotation = node["ApertureRotationRadians"].as<float>();
    settings.FocusHalfLife = node["FocusHalfLifeSeconds"].as<float>();
    if (const auto subject = node["TrackedSubject"])
        settings.TrackedSubject = subject.as<uint64_t>();
    settings.Validate();
    return settings;
}
MotionBlurSettings ReadMotionBlur(const YAML::Node& node)
{
    Keys(node, {"Version", "Enabled", "Shutter", "ShutterAngleDegrees", "Quality"}, "MotionBlur");
    if (node["Version"].as<unsigned>() != 1)
        throw std::runtime_error("Unsupported MotionBlur version");
    MotionBlurSettings settings;
    settings.Enabled = node["Enabled"].as<bool>();
    const auto shutter = node["Shutter"].as<std::string>();
    if (shutter == "Angle") settings.Shutter = MotionShutterMode::Angle;
    else if (shutter != "Duration") throw std::runtime_error("Unknown motion-blur shutter mode");
    const auto quality = node["Quality"].as<std::string>();
    if (quality == "Cinematic") settings.Quality = MotionBlurQuality::Cinematic;
    else if (quality != "Balanced") throw std::runtime_error("Unknown motion-blur quality");
    settings.ShutterAngleDegrees = node["ShutterAngleDegrees"].as<float>();
    settings.Validate();
    return settings;
}
RectLight ReadRectLight(const YAML::Node& node)
{
    Keys(node, {"Color", "Intensity", "Enabled", "Width", "Height", "NormalizePower", "CastShadows"},
         "RectLightComponent");
    RectLight light;
    Vector(node["Color"], 3);
    for (int i = 0; i < 3; ++i) light.Color[i] = node["Color"][i].as<float>();
    light.Intensity = node["Intensity"].as<float>();
    light.Enabled = node["Enabled"].as<bool>();
    light.Width = node["Width"].as<float>();
    light.Height = node["Height"].as<float>();
    light.NormalizePower = node["NormalizePower"].as<bool>();
    light.CastShadows = node["CastShadows"].as<bool>();
    light.Validate();
    return light;
}
LensEffectsSettings ReadLensEffects(const YAML::Node& node)
{
    Keys(node, {"Version", "SoftFlare", "FlareStyle", "FlareStrength", "GhostCount", "GhostSpacing", "HaloStrength", "HaloRadius",
        "Starburst", "AnamorphicStreak", "DirtTexture", "DirtStrength", "DirtScale", "Vignette",
        "ChromaticPixels1080p", "Distortion", "Grain"}, "LensEffects");
    if (node["Version"].as<unsigned>() != 1)
        throw std::runtime_error("Unsupported LensEffects version");
    LensEffectsSettings settings;
    const auto optional = [&](const char* key, auto& value) {
        if (const auto field = node[key]) value = field.as<std::decay_t<decltype(value)>>();
    };
    if (const auto style = node["FlareStyle"]) {
        if (node["SoftFlare"] || style.as<std::string>() != "Aperture")
            throw std::runtime_error("Unknown or conflicting lens flare selection");
        settings.Style = FlareStyle::Aperture;
    } else if (node["SoftFlare"] && node["SoftFlare"].as<bool>()) {
        settings.Style = FlareStyle::Soft;
    }
    optional("FlareStrength", settings.FlareStrength);
    optional("GhostCount", settings.GhostCount);
    optional("GhostSpacing", settings.GhostSpacing);
    optional("HaloStrength", settings.HaloStrength);
    optional("HaloRadius", settings.HaloRadius);
    optional("Starburst", settings.Starburst);
    optional("AnamorphicStreak", settings.AnamorphicStreak);
    if (const auto asset = node["DirtTexture"])
        settings.DirtTexture = std::filesystem::u8path(asset.as<std::string>());
    optional("DirtStrength", settings.DirtStrength);
    optional("DirtScale", settings.DirtScale);
    optional("Vignette", settings.Vignette);
    optional("ChromaticPixels1080p", settings.ChromaticPixels);
    optional("Distortion", settings.Distortion);
    optional("Grain", settings.Grain);
    settings.Validate();
    return settings;
}
YAML::Node EncodeLensEffects(const LensEffectsSettings& settings)
{
    settings.Validate();
    YAML::Node node;
    node["Version"] = 1;
    if (settings.Style == FlareStyle::Soft) node["SoftFlare"] = true;
    if (settings.Style == FlareStyle::Aperture) node["FlareStyle"] = "Aperture";
    node["FlareStrength"] = settings.FlareStrength;
    node["GhostCount"] = settings.GhostCount;
    node["GhostSpacing"] = settings.GhostSpacing;
    node["HaloStrength"] = settings.HaloStrength;
    node["HaloRadius"] = settings.HaloRadius;
    node["Starburst"] = settings.Starburst;
    node["AnamorphicStreak"] = settings.AnamorphicStreak;
    if (!settings.DirtTexture.empty()) node["DirtTexture"] = settings.DirtTexture.generic_u8string();
    node["DirtStrength"] = settings.DirtStrength;
    node["DirtScale"] = settings.DirtScale;
    node["Vignette"] = settings.Vignette;
    node["ChromaticPixels1080p"] = settings.ChromaticPixels;
    node["Distortion"] = settings.Distortion;
    node["Grain"] = settings.Grain;
    return node;
}
ColorGradeSettings ReadColorGrade(const YAML::Node& node)
{
    Keys(node, {"Version", "WhiteKelvin", "TintUV", "Saturation", "Contrast", "Shadows", "Highlights",
        "LUT", "LUTStrength"}, "ColorGrade");
    if (node["Version"].as<unsigned>(0) != 1) throw std::runtime_error("Unsupported ColorGrade version");
    ColorGradeSettings grade;
    const auto read = [&](const char* name, float& value) {
        if (const auto field = node[name]) value = field.as<float>();
    };
    read("WhiteKelvin", grade.WhiteKelvin);
    read("TintUV", grade.TintUV);
    read("Saturation", grade.Saturation);
    read("Contrast", grade.Contrast);
    read("Shadows", grade.Shadows);
    read("Highlights", grade.Highlights);
    read("LUTStrength", grade.LUTStrength);
    if (const auto lut = node["LUT"]) grade.LUT = std::filesystem::u8path(lut.as<std::string>());
    grade.Validate();
    return grade;
}

YAML::Node EncodeColorGrade(const ColorGradeSettings& grade)
{
    grade.Validate();
    YAML::Node node;
    node["Version"] = 1;
    node["WhiteKelvin"] = grade.WhiteKelvin;
    node["TintUV"] = grade.TintUV;
    node["Saturation"] = grade.Saturation;
    node["Contrast"] = grade.Contrast;
    node["Shadows"] = grade.Shadows;
    node["Highlights"] = grade.Highlights;
    if (!grade.LUT.empty()) node["LUT"] = grade.LUT.generic_u8string();
    node["LUTStrength"] = grade.LUTStrength;
    return node;
}

bool Project(const YAML::Node& root)
{
    Structure(root);
    Keys(root, {"Project"}, "root");
    auto project = root["Project"];
    Keys(project, {"NewSceneDefaults", "Version", "Name", "ScriptProject", "StartScene", "AssetDirectory", "ScriptModulePath", "AuthoringVersion", "Rendering", "SaveNamespace", "UIBindings", "CameraTour", "CollisionLayers", "Application"}, "Project");
    if (auto app = project["Application"])
    {
        Keys(app, {"DisplayName", "Icon", "Splash", "SplashImage"}, "Project.Application");
        for (auto field : {"DisplayName", "Icon", "SplashImage"})
            if (auto value = app[field])
            {
                auto text = value.as<std::string>();
                if (!value.IsScalar() || text.find_first_not_of(' ') == std::string::npos ||
                    std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32; }))
                    throw std::runtime_error(std::string("Invalid application ") + field);
                if (std::string(field) != "DisplayName") {
                    auto path = Hazel::Project::NormalizeAssetPath(std::filesystem::u8path(text));
                    if (path.has_root_path() || text.find(':') != std::string::npos ||
                        std::find(path.begin(), path.end(), "..") != path.end())
                        throw std::runtime_error("Application images must be relative to Assets");
                }
            }
        auto mode = app["Splash"] ? app["Splash"].as<std::string>() : "Hazel";
        if (mode != "Hazel" && mode != "Disabled" && mode != "Custom")
            throw std::runtime_error("Application splash must be Hazel, Custom or Disabled");
        if ((mode == "Custom") != bool(app["SplashImage"]))
            throw std::runtime_error("Only a custom splash requires a SplashImage");
    }
    if (auto layers = project["CollisionLayers"])
        if (!layers.IsSequence() || !ProjectConfig::ValidCollisionLayers(layers.as<std::vector<std::string>>()))
            throw std::runtime_error("CollisionLayers requires up to 32 unique names of 1–64 bytes");
    if(project["SaveNamespace"] && !project["SaveNamespace"].as<std::string>().empty() && !RuntimeStorage::ValidName(project["SaveNamespace"].as<std::string>()))throw std::runtime_error("Invalid project SaveNamespace");
    if(project["UIBindings"])GameUI::ParseBindings(YAML::Dump(project["UIBindings"]));
    if(project["NewSceneDefaults"])SceneDefaults::Read(project["NewSceneDefaults"]);
    if(project["Rendering"])RendererRequestsSerializer::Read(project["Rendering"]);
    if(project["AuthoringVersion"] && project["AuthoringVersion"].as<int>()!=1)
        throw std::runtime_error("Unsupported project authoring/template contract; use a compatible editor");
    if (project["Version"] && project["Version"].as<int>() != 1)
        throw std::runtime_error("Unsupported Project Version (expected 1 or known legacy without Version)");
    for(const char* key:{"Name","StartScene","AssetDirectory","ScriptModulePath"}) {
        if(!project[key].IsScalar())throw std::runtime_error(std::string("Missing/invalid required Project.")+key);
        const auto value=project[key].as<std::string>();
        if(value.empty() || value.find('\0')!=std::string::npos)throw std::runtime_error(std::string("Empty/invalid required Project.")+key);
    }
    const auto rendering=project["Rendering"];
    return !project["Version"] || !project["ScriptProject"] ||
           (rendering && rendering["Version"].as<int>() == 1 &&
            (!rendering["VSync"] || !rendering["TextureSlots"] || !rendering["ShaderLoading"]));
}
bool Scene(const YAML::Node& root, bool prefabDocument)
{
    OperationProgress::Report("Validate document structure");
    Structure(root);
    if(prefabDocument) {
        Keys(root, {"Scene", "SceneVersion", "PrefabVersion", "PrefabRoot", "Presentation", "Entities"}, "root");
        if(!root["PrefabVersion"])throw std::runtime_error("Missing required PrefabVersion");
    } else Keys(root, {"Scene", "SceneVersion", "Presentation", "Entities"}, "Scene (open prefabs through Content Browser)");
    for (const char* key : {"SceneVersion", "PrefabVersion"})
        if (root[key] && root[key].as<int>() > 3)
            throw std::runtime_error(std::string(key) + " is newer than supported version 3. Open the original in a compatible editor.");
    if (!root["SceneVersion"] || root["SceneVersion"].as<int>() != 3)
        throw std::runtime_error("Canonical linear-color content requires SceneVersion 3; update authored RGB values deliberately before opening");
    if (root["PrefabVersion"] && root["PrefabVersion"].as<int>() != 3)
        throw std::runtime_error("Canonical linear-color prefabs require PrefabVersion 3");
    SceneDefaults::ReadPresentation(root["Presentation"]);
    root["Scene"].as<std::string>();
    auto entities = root["Entities"];
    if (entities && !entities.IsSequence()) throw std::runtime_error("Entities must be a sequence");
    const bool hierarchy=root["SceneVersion"] && root["SceneVersion"].as<int>()==3;
    if(root["PrefabVersion"] && root["PrefabVersion"].as<int>()==3 && (!hierarchy || !root["PrefabRoot"] || !entities || entities.size()==0))throw std::runtime_error("PrefabVersion 3 requires SceneVersion 3, PrefabRoot and entities");
    bool legacy = !hierarchy || !entities;
    std::set<uint64_t> ids;
    size_t checked=0;
    unsigned enabledProbes = 0;
    for (auto entity : entities)
    {
        if(checked%64==0)OperationProgress::Report("Validate entity schema",checked,entities.size());
        ++checked;
        Keys(entity,
             {"Entity",
              "TagComponent",
              "TransformComponent",
              "CameraComponent",
              "ScriptComponent",
              "DirectionalLightComponent", "PointLightComponent", "SpotLightComponent", "RectLightComponent",
              "MeshRendererComponent", "JointAttachmentComponent", "ReflectionProbeComponent",
              "SpriteRendererComponent",
              "SpriteAnimationComponent",
              "CircleRendererComponent",
              "AudioSourceComponent",
              "Rigidbody2DComponent",
              "BoxCollider2DComponent",
              "CircleCollider2DComponent",
              "StaticCollider3DComponent", "CapsuleProbe3DComponent", "CharacterControllerComponent",
              "TextComponent",
              "Relationship",
              "UICanvasComponent",
              "UIRectComponent",
              "UILayoutComponent",
              "UITextStyleComponent",
              "UINineSliceComponent",
              "UIButtonComponent",
              "UIRadioGroupComponent",
              "UIProgressComponent",
              "UISliderComponent",
              "UIScrollViewComponent",
              "UIDropdownComponent",
              "UITabsComponent",
              "UITabComponent",
              "UITooltipComponent",
              "UITextEntryComponent",
              "UIAppearanceComponent"},
             "Entity");
        if(hierarchy) {
            auto rel=entity["Relationship"];
            Keys(rel,{"Parent","Order"},"Relationship");rel["Parent"].as<uint64_t>();rel["Order"].as<uint32_t>();
        } else if(entity["Relationship"])throw std::runtime_error("Relationships require SceneVersion 3");
        Hazel::ValidateUIConfiguration(entity);
        const auto id = entity["Entity"].as<uint64_t>();
        if (!id || !ids.insert(id).second) throw std::runtime_error("Duplicate or null entity UUID");
        if (auto n = entity["TagComponent"]) { Keys(n, {"Tag"}, "TagComponent"); n["Tag"].as<std::string>(); }
        else legacy=true;
        if (auto n = entity["TransformComponent"])
        {
            Keys(n, {"Translation", "Rotation", "Scale"}, "TransformComponent");
            for (const char* key : {"Translation", "Rotation", "Scale"}) Vector(n[key],3);
        }
        else legacy = true; // documented identity transform
        if (auto n = entity["CameraComponent"])
        {
            Keys(n, {"Camera", "Primary", "FixedAspectRatio", "CameraExposure", "DepthOfField", "MotionBlur", "LensEffects",
                "ColorGrade", "BloomOverride"}, "CameraComponent");
            if (const auto grade = n["ColorGrade"])
                ReadColorGrade(grade);
            if (const auto bloom = n["BloomOverride"])
                bloom.as<bool>();
            if (const auto lens = n["LensEffects"])
                ReadLensEffects(lens);
            if (const auto motion = n["MotionBlur"])
                ReadMotionBlur(motion);
            if (const auto defocus = n["DepthOfField"])
                ReadDepthOfField(defocus);
            if (const auto exposure = n["CameraExposure"]) SceneDefaults::ReadExposure(exposure);
            auto camera = n["Camera"];
            Keys(camera, {"ProjectionType", "PerspectiveFOV", "PerspectiveNear", "PerspectiveFar",
                          "OrthographicSize", "OrthographicNear", "OrthographicFar", "PhysicalLens"}, "Camera");
            const auto type = camera["ProjectionType"].as<int>();
            if (type < 0 || type > 1) throw std::runtime_error("Unsupported camera ProjectionType");
            for (auto field : camera)
                if (field.first.as<std::string>() != "PhysicalLens")
                    Finite(field.second);
            if (const auto lens = camera["PhysicalLens"])
                ReadPhysicalLens(lens);
            const auto fov=camera["PerspectiveFOV"].as<float>(),perspectiveNear=camera["PerspectiveNear"].as<float>(),perspectiveFar=camera["PerspectiveFar"].as<float>();
            if(fov<=0 || fov>=3.14159265359f || perspectiveNear<=0 || perspectiveFar<=perspectiveNear || camera["OrthographicSize"].as<float>()<=0 || camera["OrthographicFar"].as<float>()<=camera["OrthographicNear"].as<float>())
                throw std::runtime_error("Camera requires positive size/FOV, ordered clipping, and positive perspective near");
        }
        if (auto n = entity["ScriptComponent"])
        {
            Keys(n, {"ClassName", "ScriptFields"}, "ScriptComponent");
            auto fields = n["ScriptFields"];
            if (fields && !fields.IsSequence()) throw std::runtime_error("ScriptFields must be a sequence");
            std::set<std::string> names;
            for (auto field : fields)
            {
                Keys(field, {"Name", "Type", "Data"}, "ScriptField");
                if (!names.insert(field["Name"].as<std::string>()).second)
                    throw std::runtime_error("Duplicate stored script field name");
                const auto type=field["Type"].as<std::string>();
                if(Utils::ScriptFieldTypeFromString(type)==ScriptFieldType::None)throw std::runtime_error("Unsupported stored script field type");
                if(type=="Vector2" || type=="Vector3" || type=="Vector4")Vector(field["Data"],size_t(type.back()-'0'));
                if(type=="Float" || type=="Double" || type=="Vector2" || type=="Vector3" || type=="Vector4")Finite(field["Data"],type=="Double");
            }
        }
        if (auto n = entity["SpriteRendererComponent"])
        {
            Keys(n, {"Color", "Source", "TexturePath", "TilingFactor"}, "SpriteRendererComponent");
            Vector(n["Color"],4);
            if (!n["Source"] || (n["Source"]["Type"].as<std::string>()=="Texture" && !n["Source"]["TilingFactor"])) legacy = true;
        }
        if(auto n=entity["SpriteAnimationComponent"])
            if(!n["DefaultClip"] || !n["Autoplay"] || !n["Speed"])legacy=true;
        // Sprite Source / animation / typed references have their own strict readers.
        if(auto n=entity["AudioSourceComponent"]) {
            Keys(n,{"Clip","Gain","Loop","PlayOnStart"},"AudioSourceComponent");
            const auto path=n["Clip"].as<std::string>();
            if(!path.empty()) {auto ref=Hazel::Project::NormalizeAssetPath(std::filesystem::u8path(path));
                if(ref.has_root_path() || ref.extension()!=".wav" || path.find(':')!=std::string::npos)throw std::runtime_error("Audio clip must be project-relative WAV");
                for(auto part:ref)if(part=="..")throw std::runtime_error("Audio clip escapes asset root");}
            const auto gain=n["Gain"].as<float>();if(!std::isfinite(gain) || gain<0 || gain>1)throw std::runtime_error("Audio gain must be between 0 and 1");
            n["Loop"].as<bool>();n["PlayOnStart"].as<bool>();
        }
        if (auto n = entity["DirectionalLightComponent"])
        {
            Keys(n, {"Color", "Intensity", "Enabled"}, "DirectionalLightComponent");
            if (!n["Color"].IsSequence() || n["Color"].size() != 3)
                throw std::runtime_error("Directional color requires three linear values");
            DirectionalLight l;
            for (int i = 0; i < 3; ++i)
                l.Color[i] = n["Color"][i].as<float>();
            l.Intensity = n["Intensity"].as<float>();
            l.Enabled = n["Enabled"].as<bool>();
            l.Validate();
        }
        auto readLocal = [&](auto light, const char* name) {
            auto n = entity[name];
            if (!n) return;
            if constexpr (std::is_same_v<decltype(light), SpotLight>) {
                Keys(n, {"Color","Intensity","Enabled","Range","InnerCone","OuterCone","CastShadows","ShadowResolution"}, name);
                light.InnerCone = n["InnerCone"].as<float>();
                light.OuterCone = n["OuterCone"].as<float>();
            } else {
                Keys(n, {"Color","Intensity","Enabled","Range","CastShadows","ShadowResolution"}, name);
            }
            Vector(n["Color"],3);
            for (int i = 0; i < 3; ++i) light.Color[i] = n["Color"][i].as<float>();
            light.Intensity = n["Intensity"].as<float>();
            light.Enabled = n["Enabled"].as<bool>();
            light.Range = n["Range"].as<float>();
            if (auto cast = n["CastShadows"]) light.CastShadows = cast.as<bool>();
            if (auto side = n["ShadowResolution"]) light.ShadowResolution = side.as<unsigned>();
            light.Validate();
        };
        readLocal(PointLight{}, "PointLightComponent");
        readLocal(SpotLight{}, "SpotLightComponent");
        if (auto n = entity["RectLightComponent"]) ReadRectLight(n);
        if (auto n = entity["ReflectionProbeComponent"]; n && ReadReflectionProbe(n).Enabled &&
            ++enabledProbes > MaxReflectionProbes)
            throw std::runtime_error("Only two enabled reflection probes are supported");
        if (auto n=entity["JointAttachmentComponent"])
        {
            Keys(n, {"Version","Rig","Joint"}, "JointAttachmentComponent");
            if (n["Version"].as<unsigned>() != 1 || n["Joint"].as<std::string>().empty() ||
                n["Joint"].as<std::string>().size() > 256)
                throw std::runtime_error("Invalid joint attachment key or version");
            ReadDigest(n["Rig"].as<std::string>());
        }
        if(auto n=entity["MeshRendererComponent"])ReadMeshBinding(n);
        if (auto n = entity["CircleRendererComponent"])
        {
            Keys(n, {"Color", "Thickness", "Fade"}, "CircleRendererComponent");
            Vector(n["Color"],4);
            for (auto field : n) Finite(field.second);
        }
        if (auto n = entity["Rigidbody2DComponent"])
        {
            Keys(n, {"BodyType", "FixedRotation", "GravityScale"}, "Rigidbody2DComponent");
            if (n["GravityScale"]) Finite(n["GravityScale"]); else legacy = true;
        }
        for (const char* component : {"BoxCollider2DComponent", "CircleCollider2DComponent"})
            if (auto n = entity[component])
            {
                if (std::string(component) == "BoxCollider2DComponent")
                    Keys(n, {"Offset", "Size", "Density", "Friction", "Restitution", "RestitutionThreshold"}, component);
                else Keys(n, {"Offset", "Radius", "Density", "Friction", "Restitution", "RestitutionThreshold"}, component);
                Vector(n["Offset"],2);
                if(n["Size"])Vector(n["Size"],2);
                for (auto field : n) Finite(field.second);
            }
        if (const auto n = entity["StaticCollider3DComponent"])
        {
            Keys(n, {"HalfExtents", "Hull", "Layer", "ShowShape",  "TranslationOffset", "TravelTicks", "Category", "Mask",
                     "Motion", "Primitive", "Radius", "HalfCylinder", "Mass", "Friction", "Restitution",
                     "GravityFactor", "LinearDamping", "AngularDamping", "AllowSleep", "StartAwake"}, "StaticCollider3DComponent");
            const auto motion = n["Motion"] ? n["Motion"].as<unsigned>() : 0u;
            const auto primitive = n["Primitive"] ? n["Primitive"].as<unsigned>() : 0u;
            const auto layer = n["Layer"] ? n["Layer"].as<unsigned>() : 0u;
            if (motion > unsigned(BodyMotion3D::Dynamic) || primitive > unsigned(Primitive3D::Capsule))
                throw std::runtime_error("Unknown 3D motion or primitive");
            for (const char* key : {"Mass","Friction","Restitution","GravityFactor","LinearDamping","AngularDamping","Radius","HalfCylinder"})
                if (n[key] && !std::isfinite(n[key].as<float>())) throw std::runtime_error("Nonfinite 3D body setting");
            if (n["Mass"].as<float>(1) <= 0 || n["Friction"].as<float>(.2f) < 0 ||
                n["Restitution"].as<float>(0) < 0 || n["Restitution"].as<float>(0) > 1 ||
                n["Radius"].as<float>(.5f) < .005f || n["HalfCylinder"].as<float>(.5f) <= 0 ||
                n["LinearDamping"].as<float>(.05f) < 0 || n["AngularDamping"].as<float>(.05f) < 0)
                throw std::runtime_error("3D body material, mass or dimensions outside range");
            if (motion == unsigned(BodyMotion3D::Dynamic) && (n["TravelTicks"].as<unsigned>(0) || layer))
                throw std::runtime_error("Dynamic bodies require a solid layer and exclusive motion ownership");
            if (primitive && n["Hull"]) throw std::runtime_error("Round primitives cannot also specify a hull");
            for (const char* field : {"AllowSleep", "StartAwake", "ShowShape"})
                if (n[field]) n[field].as<bool>();
            if (auto offset = n["TranslationOffset"]) Vector(offset, 3);
            for (const char* field : {"TravelTicks", "Category", "Mask"})
                if (n[field]) n[field].as<uint32_t>();
            if (auto half = n["HalfExtents"])
            {
                Vector(half, 3);
                for (const auto& extent : half)
                    if (extent.as<float>() < .005f) throw std::runtime_error("A 3D box half extent is below 0.005 m");
            }
            if (auto hull = n["Hull"])
            {
                if (!hull.IsSequence() || hull.size() < 4 || hull.size() > StaticCollider3DComponent::MaxHullPoints)
                    throw std::runtime_error("Expected a convex hull with 4–64 local points");
                for (const auto& point : hull) Vector(point, 3);
            }
            if (layer > unsigned(CollisionLayer3D::Sensor))
                throw std::runtime_error("Unknown static 3D collision layer");
        }
        if (const auto n = entity["CharacterControllerComponent"])
        {
            Keys(n, {"FollowWithPrimaryCamera", "ShowDiagnostics", "OrbitFollowCamera", "Category", "Mask"}, "CharacterControllerComponent");
            for (const char* field : {"Category", "Mask"})
                if (n[field]) n[field].as<uint32_t>();
            for (const char* field : {"FollowWithPrimaryCamera", "OrbitFollowCamera", "ShowDiagnostics"})
                if (n[field]) n[field].as<bool>();
        }
        if (const auto n = entity["CapsuleProbe3DComponent"])
        {
            Keys(n, {"ReviewControls"}, "CapsuleProbe3DComponent");
            if (n["ReviewControls"]) n["ReviewControls"].as<bool>();
        }
        if (auto n = entity["TextComponent"])
        {
            Keys(n, {"TextString", "Color", "Kerning", "LineSpacing", "FontFamily", "FontStyle", "Emphasis"}, "TextComponent");
            auto spans=Text::ReadSpans(n["Emphasis"],n["TextString"].as<std::string>());
            if(entity["UITextEntryComponent"]&&!spans.empty())throw std::invalid_argument("Runtime text entry is plain; remove display emphasis");
            FontSelection selection;
            if(n["FontFamily"])selection.Family=std::filesystem::u8path(n["FontFamily"].as<std::string>());
            if(n["FontStyle"]) {auto style=n["FontStyle"].as<unsigned>();if(style>3)throw std::runtime_error("Invalid Text FontStyle");selection.Style=FontStyle(style);}
            selection.Validate();
            Vector(n["Color"],4);
            for (const char* key : {"Color", "Kerning", "LineSpacing"}) Finite(n[key]);
        }
    }
    return legacy;
}
}
