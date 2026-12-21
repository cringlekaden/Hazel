// Modified in this fork from TheCherno/Hazel 1feb705.
#include "hzpch.h"
#include "RuntimeReadiness.h"
#include "Hazel/Text/TextSpanSerialization.h"
#include "Hazel/UI/UIStyleApplication.h"
#include "Hazel/Core/OperationProgress.h"
#include "Hazel/Assets/ImportedAsset.h"
#include "Hazel/Assets/ImportedAssetAudit.h"
#include <cmath>
#include "SceneSerializer.h"

#include "Entity.h"
#include "Components.h"
#include "Hazel/UI/RuntimeUIConfig.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Core/UUID.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/DocumentSchema.h"
#include "Hazel/Core/FileDocument.h"
#include "Prefab.h"

#include "Hazel/Project/Project.h"

#include <fstream>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

#include <yaml-cpp/yaml.h>

namespace YAML {

	template<>
	struct convert<glm::vec2>
	{
		static Node encode(const glm::vec2& rhs)
		{
			Node node;
			node.push_back(rhs.x);
			node.push_back(rhs.y);
			node.SetStyle(EmitterStyle::Flow);
			return node;
		}

		static bool decode(const Node& node, glm::vec2& rhs)
		{
			if (!node.IsSequence() || node.size() != 2)
				return false;

			rhs.x = node[0].as<float>();
			rhs.y = node[1].as<float>();
			return true;
		}
	};

	template<>
	struct convert<glm::vec3>
	{
		static Node encode(const glm::vec3& rhs)
		{
			Node node;
			node.push_back(rhs.x);
			node.push_back(rhs.y);
			node.push_back(rhs.z);
			node.SetStyle(EmitterStyle::Flow);
			return node;
		}

		static bool decode(const Node& node, glm::vec3& rhs)
		{
			if (!node.IsSequence() || node.size() != 3)
				return false;

			rhs.x = node[0].as<float>();
			rhs.y = node[1].as<float>();
			rhs.z = node[2].as<float>();
			return true;
		}
	};

	template<>
	struct convert<glm::vec4>
	{
		static Node encode(const glm::vec4& rhs)
		{
			Node node;
			node.push_back(rhs.x);
			node.push_back(rhs.y);
			node.push_back(rhs.z);
			node.push_back(rhs.w);
			node.SetStyle(EmitterStyle::Flow);
			return node;
		}

		static bool decode(const Node& node, glm::vec4& rhs)
		{
			if (!node.IsSequence() || node.size() != 4)
				return false;

			rhs.x = node[0].as<float>();
			rhs.y = node[1].as<float>();
			rhs.z = node[2].as<float>();
			rhs.w = node[3].as<float>();
			return true;
		}
	};

	template<>
	struct convert<Hazel::UUID>
	{
		static Node encode(const Hazel::UUID& uuid)
		{
			Node node;
			node.push_back((uint64_t)uuid);
			return node;
		}

		static bool decode(const Node& node, Hazel::UUID& uuid)
		{
			uuid = node.as<uint64_t>();
			return true;
		}
	};

}

namespace Hazel {

#define WRITE_SCRIPT_FIELD(FieldType, Type)           \
			case ScriptFieldType::FieldType:          \
				out << scriptField.GetValue<Type>();  \
				break

#define READ_SCRIPT_FIELD(FieldType, Type)             \
	case ScriptFieldType::FieldType:                   \
	{                                                  \
		Type data = scriptField["Data"].as<Type>();    \
		fieldInstance.SetValue(data);                  \
		break;                                         \
	}

	YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec2& v)
	{
		out << YAML::Flow;
		out << YAML::BeginSeq << v.x << v.y << YAML::EndSeq;
		return out;
	}

	YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec3& v)
	{
		out << YAML::Flow;
		out << YAML::BeginSeq << v.x << v.y << v.z << YAML::EndSeq;
		return out;
	}

	YAML::Emitter& operator<<(YAML::Emitter& out, const glm::vec4& v)
	{
		out << YAML::Flow;
		out << YAML::BeginSeq << v.x << v.y << v.z << v.w << YAML::EndSeq;
		return out;
	}

	static std::string RigidBody2DBodyTypeToString(Rigidbody2DComponent::BodyType bodyType)
	{
		switch (bodyType)
		{
			case Rigidbody2DComponent::BodyType::Static:    return "Static";
			case Rigidbody2DComponent::BodyType::Dynamic:   return "Dynamic";
			case Rigidbody2DComponent::BodyType::Kinematic: return "Kinematic";
		}

		throw std::invalid_argument("Unknown rigid body type");
	}

	static Rigidbody2DComponent::BodyType RigidBody2DBodyTypeFromString(const std::string& bodyTypeString)
	{
		if (bodyTypeString == "Static")    return Rigidbody2DComponent::BodyType::Static;
		if (bodyTypeString == "Dynamic")   return Rigidbody2DComponent::BodyType::Dynamic;
		if (bodyTypeString == "Kinematic") return Rigidbody2DComponent::BodyType::Kinematic;

		throw std::invalid_argument("Unknown rigid body type: " + bodyTypeString);
	}

	SceneSerializer::SceneSerializer(const Ref<Scene>& scene)
		: SceneSerializer(scene, Project::GetActive() ? Project::GetAssetDirectory() : std::filesystem::path{})
	{
	}

	SceneSerializer::SceneSerializer(const Ref<Scene>& scene, const std::filesystem::path& assetRoot, bool repair, const Ref<ProjectAssets>& assets)
		: m_Scene(scene), m_AssetRoot(assetRoot), m_Repair(repair) {
        if(assets) scene->SetAssets(assets);
        else if(!scene->GetAssets()) {
            // Standalone legacy scenes used cwd-relative/absolute TexturePath values
            // before project assets existed. Keep that loading convention intact.
            const auto root=assetRoot.empty()?std::filesystem::current_path():assetRoot;
            auto active=Project::GetActive();
            scene->SetAssets(active && std::filesystem::weakly_canonical(active->GetAssetRoot())==std::filesystem::weakly_canonical(root)?active->GetAssets():CreateRef<ProjectAssets>(root));
        }
    }

	static void SerializeEntity(YAML::Emitter& out, Entity entity, const std::filesystem::path& assetRoot, bool portablePaths, Relationship relationship)
	{
		HZ_CORE_ASSERT(entity.HasComponent<IDComponent>());
        if (portablePaths && entity.HasComponent<NativeScriptComponent>())
            throw std::runtime_error("Cannot save native script factory on '" + entity.GetName() +
                "'. Assign a managed script for portable scene behavior.");

		out << YAML::BeginMap; // Entity
		out << YAML::Key << "Entity" << YAML::Value << entity.GetUUID();
        out << YAML::Key << "Relationship" << YAML::Value << YAML::BeginMap
            << YAML::Key << "Parent" << YAML::Value << uint64_t(relationship.Parent)
            << YAML::Key << "Order" << YAML::Value << relationship.Order << YAML::EndMap;

		if (entity.HasComponent<TagComponent>())
		{
			out << YAML::Key << "TagComponent";
			out << YAML::BeginMap; // TagComponent

			auto& tag = entity.GetComponent<TagComponent>().Tag;
			out << YAML::Key << "Tag" << YAML::Value << tag;

			out << YAML::EndMap; // TagComponent
		}

		if (entity.HasComponent<TransformComponent>())
		{
			out << YAML::Key << "TransformComponent";
			out << YAML::BeginMap; // TransformComponent

			auto& tc = entity.GetComponent<TransformComponent>();
			out << YAML::Key << "Translation" << YAML::Value << tc.Translation;
			out << YAML::Key << "Rotation" << YAML::Value << tc.Rotation;
			out << YAML::Key << "Scale" << YAML::Value << tc.Scale;

			out << YAML::EndMap; // TransformComponent
		}

		if (entity.HasComponent<CameraComponent>())
		{
			out << YAML::Key << "CameraComponent";
			out << YAML::BeginMap; // CameraComponent

			auto& cameraComponent = entity.GetComponent<CameraComponent>();
			auto& camera = cameraComponent.Camera;

			out << YAML::Key << "Camera" << YAML::Value;
			out << YAML::BeginMap; // Camera
			out << YAML::Key << "ProjectionType" << YAML::Value << (int)camera.GetProjectionType();
			out << YAML::Key << "PerspectiveFOV" << YAML::Value << camera.GetPerspectiveVerticalFOV();
			out << YAML::Key << "PerspectiveNear" << YAML::Value << camera.GetPerspectiveNearClip();
			out << YAML::Key << "PerspectiveFar" << YAML::Value << camera.GetPerspectiveFarClip();
			out << YAML::Key << "OrthographicSize" << YAML::Value << camera.GetOrthographicSize();
			out << YAML::Key << "OrthographicNear" << YAML::Value << camera.GetOrthographicNearClip();
			out << YAML::Key << "OrthographicFar" << YAML::Value << camera.GetOrthographicFarClip();
			if (const auto& lens = camera.GetPhysicalCamera())
			{
				out << YAML::Key << "PhysicalLens" << YAML::Value << YAML::BeginMap;
				out << YAML::Key << "Version" << YAML::Value << 1;
				out << YAML::Key << "Projection" << YAML::Value << lens->LensProjection;
				out << YAML::Key << "FocalLengthMM" << YAML::Value << lens->FocalLengthMM;
				out << YAML::Key << "SensorWidthMM" << YAML::Value << lens->SensorWidthMM;
				out << YAML::Key << "SensorHeightMM" << YAML::Value << lens->SensorHeightMM;
				out << YAML::Key << "Aperture" << YAML::Value << lens->Aperture;
				out << YAML::Key << "ShutterSeconds" << YAML::Value << lens->ShutterSeconds;
				out << YAML::Key << "ISO" << YAML::Value << lens->ISO;
				out << YAML::Key << "FocusDistance" << YAML::Value << lens->FocusDistance;
				out << YAML::EndMap;
			}
			out << YAML::EndMap; // Camera

			if (cameraComponent.ExposureOverride)
				out << YAML::Key << "CameraExposure" << YAML::Value << SceneDefaults::EncodeExposure(*cameraComponent.ExposureOverride);
			const auto& defocus = cameraComponent.DepthOfField;
			if (!(defocus == DepthOfFieldSettings{}))
			{
				defocus.Validate();
				out << YAML::Key << "DepthOfField" << YAML::Value << YAML::BeginMap;
				out << YAML::Key << "Version" << YAML::Value << 1;
				out << YAML::Key << "Enabled" << YAML::Value << defocus.Enabled;
				out << YAML::Key << "Quality" << YAML::Value
				    << (defocus.Quality == DepthOfFieldQuality::Cinematic ? "Cinematic" : "Balanced");
				out << YAML::Key << "ApertureBlades" << YAML::Value << defocus.ApertureBlades;
				out << YAML::Key << "ApertureRotationRadians" << YAML::Value << defocus.ApertureRotation;
				out << YAML::Key << "FocusHalfLifeSeconds" << YAML::Value << defocus.FocusHalfLife;
				if (defocus.TrackedSubject)
					out << YAML::Key << "TrackedSubject" << YAML::Value << defocus.TrackedSubject;
				out << YAML::EndMap;
			}
			const auto& shutter = cameraComponent.MotionBlur;
			if (!(shutter == MotionBlurSettings{}))
			{
				shutter.Validate();
				out << YAML::Key << "MotionBlur" << YAML::Value << YAML::BeginMap;
				out << YAML::Key << "Version" << YAML::Value << 1;
				out << YAML::Key << "Enabled" << YAML::Value << shutter.Enabled;
				out << YAML::Key << "Shutter" << YAML::Value
				    << (shutter.Shutter == MotionShutterMode::Angle ? "Angle" : "Duration");
				out << YAML::Key << "ShutterAngleDegrees" << YAML::Value << shutter.ShutterAngleDegrees;
				out << YAML::Key << "Quality" << YAML::Value
				    << (shutter.Quality == MotionBlurQuality::Cinematic ? "Cinematic" : "Balanced");
				out << YAML::EndMap;
			}
			out << YAML::Key << "Primary" << YAML::Value << cameraComponent.Primary;
			if (!(cameraComponent.LensEffects == LensEffectsSettings{}))
				out << YAML::Key << "LensEffects" << YAML::Value << DocumentSchema::EncodeLensEffects(cameraComponent.LensEffects);
            if (!(cameraComponent.ColorGrade == ColorGradeSettings{}))
                out << YAML::Key << "ColorGrade" << YAML::Value << DocumentSchema::EncodeColorGrade(cameraComponent.ColorGrade);
            if (cameraComponent.BloomOverride)
                out << YAML::Key << "BloomOverride" << YAML::Value << *cameraComponent.BloomOverride;
			out << YAML::Key << "FixedAspectRatio" << YAML::Value << cameraComponent.FixedAspectRatio;

			out << YAML::EndMap; // CameraComponent
		}

		if (entity.HasComponent<ScriptComponent>())
		{
			auto& scriptComponent = entity.GetComponent<ScriptComponent>();

			out << YAML::Key << "ScriptComponent";
			out << YAML::BeginMap; // ScriptComponent
			out << YAML::Key << "ClassName" << YAML::Value << scriptComponent.ClassName;

			// Fields
			// Stored metadata also survives a temporarily unavailable/renamed class.
			// Keep its published field names/types/data rather than silently dropping it.
			const auto& fields = ScriptEngine::GetScriptFieldMap(entity);
			if (fields.size() > 0)
			{
				out << YAML::Key << "ScriptFields" << YAML::Value;
				out << YAML::BeginSeq;
				for (const auto& [name, stored] : fields)
				{
					const auto& field = stored.Field;
					if (field.Type == ScriptFieldType::None)
                        throw std::runtime_error("Cannot save unsupported script field '" + name + "' on '" + entity.GetName() + "'");

					out << YAML::BeginMap; // ScriptField
					out << YAML::Key << "Name" << YAML::Value << name;
					out << YAML::Key << "Type" << YAML::Value << Utils::ScriptFieldTypeToString(field.Type);

					out << YAML::Key << "Data" << YAML::Value;
					const auto& scriptField = stored;

					switch (field.Type)
					{
						WRITE_SCRIPT_FIELD(Float,   float     );
						WRITE_SCRIPT_FIELD(Double,  double    );
						WRITE_SCRIPT_FIELD(Bool,    bool      );
						WRITE_SCRIPT_FIELD(Char,    uint16_t  );
						case ScriptFieldType::Byte: out << static_cast<int>(scriptField.GetValue<int8_t>()); break;
						WRITE_SCRIPT_FIELD(Short,   int16_t   );
						WRITE_SCRIPT_FIELD(Int,     int32_t   );
						WRITE_SCRIPT_FIELD(Long,    int64_t   );
						case ScriptFieldType::UByte: out << static_cast<unsigned>(scriptField.GetValue<uint8_t>()); break;
						WRITE_SCRIPT_FIELD(UShort,  uint16_t  );
						WRITE_SCRIPT_FIELD(UInt,    uint32_t  );
						WRITE_SCRIPT_FIELD(ULong,   uint64_t  );
						WRITE_SCRIPT_FIELD(Vector2, glm::vec2 );
						WRITE_SCRIPT_FIELD(Vector3, glm::vec3 );
						WRITE_SCRIPT_FIELD(Vector4, glm::vec4 );
						WRITE_SCRIPT_FIELD(Entity,  UUID      );
                        case ScriptFieldType::Prefab: out << scriptField.AssetReference; break;
                        case ScriptFieldType::Sprite: if(scriptField.AssetID)WriteSpriteReference(out,{std::filesystem::u8path(scriptField.AssetReference),scriptField.AssetID});else out<<YAML::Null;break;
                        case ScriptFieldType::SpriteAnimation: if(scriptField.AssetID)WriteAnimationReference(out,{std::filesystem::u8path(scriptField.AssetReference),scriptField.AssetID});else out<<YAML::Null;break;
						case ScriptFieldType::None: break;
					}
					out << YAML::EndMap; // ScriptFields
				}
				out << YAML::EndSeq;
			}

			out << YAML::EndMap; // ScriptComponent
		}

		if (entity.HasComponent<SpriteRendererComponent>())
		{
			out << YAML::Key << "SpriteRendererComponent";
			out << YAML::BeginMap; // SpriteRendererComponent

			auto& spriteRendererComponent = entity.GetComponent<SpriteRendererComponent>();
			out << YAML::Key << "Color" << YAML::Value << spriteRendererComponent.Color;
			auto source=spriteRendererComponent.Source;
            if(auto t=std::get_if<TextureSpriteSource>(&source);portablePaths && t && !t->Texture.empty() && spriteRendererComponent.Resolved.Error.empty())
                t->Texture=Project::MakeAssetReference(assetRoot,Project::ResolveAssetPath(assetRoot,t->Texture));
            WriteSpriteSource(out,source);

			out << YAML::EndMap; // SpriteRendererComponent
		}

        if(entity.HasComponent<SpriteAnimationComponent>()) {
            const auto& a=entity.GetComponent<SpriteAnimationComponent>();
            out<<YAML::Key<<"SpriteAnimationComponent"<<YAML::Value;
            WriteSpriteAnimationSettings(out,a);
        }
        if(entity.HasComponent<AudioSourceComponent>()) {
            const auto& a=entity.GetComponent<AudioSourceComponent>();
            out<<YAML::Key<<"AudioSourceComponent"<<YAML::Value<<YAML::BeginMap
                <<YAML::Key<<"Clip"<<YAML::Value<<a.Clip.generic_u8string()
                <<YAML::Key<<"Gain"<<YAML::Value<<a.Gain<<YAML::Key<<"Loop"<<YAML::Value<<a.Loop
                <<YAML::Key<<"PlayOnStart"<<YAML::Value<<a.PlayOnStart<<YAML::EndMap;
        }

        if (entity.HasComponent<DirectionalLightComponent>())
        {
            const auto &light = entity.GetComponent<DirectionalLightComponent>();
            light.Validate();
            out << YAML::Key << "DirectionalLightComponent" << YAML::Value << YAML::BeginMap
                << YAML::Key << "Color" << YAML::Value << light.Color << YAML::Key << "Intensity"
                << YAML::Value << light.Intensity << YAML::Key << "Enabled" << YAML::Value
                << light.Enabled << YAML::EndMap;
        }
        auto writeLocal = [&](auto component, const char *name) {
            using T = decltype(component);
            if (!entity.HasComponent<T>()) return;
            const auto &light = entity.GetComponent<T>();light.Validate();
            out << YAML::Key << name << YAML::Value << YAML::BeginMap
                << YAML::Key << "Color" << YAML::Value << light.Color
                << YAML::Key << "Intensity" << YAML::Value << light.Intensity
                << YAML::Key << "Enabled" << YAML::Value << light.Enabled
                << YAML::Key << "Range" << YAML::Value << light.Range;
            if constexpr (std::is_same_v<T,SpotLightComponent>)
                out << YAML::Key << "InnerCone" << YAML::Value << light.InnerCone
                    << YAML::Key << "OuterCone" << YAML::Value << light.OuterCone;
            out << YAML::Key << "CastShadows" << YAML::Value << light.CastShadows
                    << YAML::Key << "ShadowResolution" << YAML::Value << light.ShadowResolution;
            out << YAML::EndMap;
        };
        writeLocal(PointLightComponent{}, "PointLightComponent");
        writeLocal(SpotLightComponent{}, "SpotLightComponent");
        if (entity.HasComponent<RectLightComponent>())
        {
            const auto &light = entity.GetComponent<RectLightComponent>();
            light.Validate();
            out << YAML::Key << "RectLightComponent" << YAML::Value << YAML::BeginMap
                << YAML::Key << "Color" << YAML::Value << light.Color
                << YAML::Key << "Intensity" << YAML::Value << light.Intensity
                << YAML::Key << "Enabled" << YAML::Value << light.Enabled
                << YAML::Key << "Width" << YAML::Value << light.Width
                << YAML::Key << "Height" << YAML::Value << light.Height
                << YAML::Key << "NormalizePower" << YAML::Value << light.NormalizePower
                << YAML::Key << "CastShadows" << YAML::Value << light.CastShadows << YAML::EndMap;
        }
        if (entity.HasComponent<ReflectionProbeComponent>())
        {
            out << YAML::Key << "ReflectionProbeComponent" << YAML::Value;
            WriteReflectionProbe(out, entity.GetComponent<ReflectionProbeComponent>());
        }
        if (entity.HasComponent<JointAttachmentComponent>())
        {
            const auto& binding = entity.GetComponent<JointAttachmentComponent>();
            out << YAML::Key << "JointAttachmentComponent" << YAML::Value << YAML::BeginMap
                << YAML::Key << "Version" << YAML::Value << 1
                << YAML::Key << "Joint" << YAML::Value << binding.Joint
                << YAML::Key << "Rig" << YAML::Value << binding.Rig << YAML::EndMap;
        }
        if(entity.HasComponent<MeshRendererComponent>()) {
            out<<YAML::Key<<"MeshRendererComponent"<<YAML::Value;
            WriteMeshBinding(out,entity.GetComponent<MeshRendererComponent>());
        }

        if (entity.HasComponent<StaticCollider3DComponent>())
        {
            const auto& collider = entity.GetComponent<StaticCollider3DComponent>();
            out << YAML::Key << "StaticCollider3DComponent" << YAML::Value << YAML::BeginMap
                << YAML::Key << "HalfExtents" << YAML::Value << collider.HalfExtents
                << YAML::Key << "Layer" << YAML::Value << unsigned(collider.Layer)
                << YAML::Key << "ShowShape" << YAML::Value << collider.ShowShape;
            out << YAML::Key << "Category" << YAML::Value << collider.Category
                << YAML::Key << "Mask" << YAML::Value << collider.Mask;
            if (collider.Motion != BodyMotion3D::Static)
                out << YAML::Key << "Motion" << YAML::Value << unsigned(collider.Motion);
            if (collider.Primitive != Primitive3D::Box || collider.Radius != .5f || collider.HalfCylinder != .5f)
                out << YAML::Key << "Primitive" << YAML::Value << unsigned(collider.Primitive)
                    << YAML::Key << "Radius" << YAML::Value << collider.Radius
                    << YAML::Key << "HalfCylinder" << YAML::Value << collider.HalfCylinder;
            if (collider.Friction != .2f || collider.Restitution != 0 || collider.Motion == BodyMotion3D::Dynamic)
                out << YAML::Key << "Friction" << YAML::Value << collider.Friction
                    << YAML::Key << "Restitution" << YAML::Value << collider.Restitution;
            if (collider.Motion == BodyMotion3D::Dynamic || collider.Mass != 1 || collider.LinearDamping != .05f ||
                collider.AngularDamping != .05f || collider.GravityFactor != 1 || !collider.AllowSleep || !collider.StartAwake)
                out << YAML::Key << "Mass" << YAML::Value << collider.Mass
                    << YAML::Key << "LinearDamping" << YAML::Value << collider.LinearDamping
                    << YAML::Key << "AngularDamping" << YAML::Value << collider.AngularDamping
                    << YAML::Key << "GravityFactor" << YAML::Value << collider.GravityFactor
                    << YAML::Key << "AllowSleep" << YAML::Value << collider.AllowSleep
                    << YAML::Key << "StartAwake" << YAML::Value << collider.StartAwake;
            if (collider.Translation.TravelTicks)
                out << YAML::Key << "TranslationOffset" << YAML::Value << collider.Translation.Offset
                    << YAML::Key << "TravelTicks" << YAML::Value << collider.Translation.TravelTicks;
            if (!collider.Hull.empty())
            {
                out << YAML::Key << "Hull" << YAML::Value << YAML::BeginSeq;
                for (auto point : collider.Hull) out << point;
                out << YAML::EndSeq;
            }
            out << YAML::EndMap;
        }
        if (entity.HasComponent<CharacterControllerComponent>())
        {
            const auto& character = entity.GetComponent<CharacterControllerComponent>();
            out << YAML::Key << "CharacterControllerComponent" << YAML::Value << YAML::BeginMap
                << YAML::Key << "FollowWithPrimaryCamera" << YAML::Value << character.FollowWithPrimaryCamera
                << YAML::Key << "ShowDiagnostics" << YAML::Value << character.ShowDiagnostics;
            out << YAML::Key << "Category" << YAML::Value << character.Category
                << YAML::Key << "Mask" << YAML::Value << character.Mask;
            if (character.OrbitFollowCamera) out << YAML::Key << "OrbitFollowCamera" << YAML::Value << true;
            out << YAML::EndMap;
        }
        if (entity.HasComponent<CapsuleProbe3DComponent>())
            out << YAML::Key << "CapsuleProbe3DComponent" << YAML::Value << YAML::BeginMap
                << YAML::Key << "ReviewControls" << YAML::Value << entity.GetComponent<CapsuleProbe3DComponent>().ReviewControls
                << YAML::EndMap;

		if (entity.HasComponent<CircleRendererComponent>())
		{
			out << YAML::Key << "CircleRendererComponent";
			out << YAML::BeginMap; // CircleRendererComponent

			auto& circleRendererComponent = entity.GetComponent<CircleRendererComponent>();
			out << YAML::Key << "Color" << YAML::Value << circleRendererComponent.Color;
			out << YAML::Key << "Thickness" << YAML::Value << circleRendererComponent.Thickness;
			out << YAML::Key << "Fade" << YAML::Value << circleRendererComponent.Fade;

			out << YAML::EndMap; // CircleRendererComponent
		}

		if (entity.HasComponent<Rigidbody2DComponent>())
		{
			out << YAML::Key << "Rigidbody2DComponent";
			out << YAML::BeginMap; // Rigidbody2DComponent

			auto& rb2dComponent = entity.GetComponent<Rigidbody2DComponent>();
			out << YAML::Key << "BodyType" << YAML::Value << RigidBody2DBodyTypeToString(rb2dComponent.Type);
			out << YAML::Key << "FixedRotation" << YAML::Value << rb2dComponent.FixedRotation;
			out << YAML::Key << "GravityScale" << YAML::Value << rb2dComponent.GravityScale;

			out << YAML::EndMap; // Rigidbody2DComponent
		}

		if (entity.HasComponent<BoxCollider2DComponent>())
		{
			out << YAML::Key << "BoxCollider2DComponent";
			out << YAML::BeginMap; // BoxCollider2DComponent

			auto& bc2dComponent = entity.GetComponent<BoxCollider2DComponent>();
			out << YAML::Key << "Offset" << YAML::Value << bc2dComponent.Offset;
			out << YAML::Key << "Size" << YAML::Value << bc2dComponent.Size;
			out << YAML::Key << "Density" << YAML::Value << bc2dComponent.Density;
			out << YAML::Key << "Friction" << YAML::Value << bc2dComponent.Friction;
			out << YAML::Key << "Restitution" << YAML::Value << bc2dComponent.Restitution;
			out << YAML::Key << "RestitutionThreshold" << YAML::Value << bc2dComponent.RestitutionThreshold;

			out << YAML::EndMap; // BoxCollider2DComponent
		}

		if (entity.HasComponent<CircleCollider2DComponent>())
		{
			out << YAML::Key << "CircleCollider2DComponent";
			out << YAML::BeginMap; // CircleCollider2DComponent

			auto& cc2dComponent = entity.GetComponent<CircleCollider2DComponent>();
			out << YAML::Key << "Offset" << YAML::Value << cc2dComponent.Offset;
			out << YAML::Key << "Radius" << YAML::Value << cc2dComponent.Radius;
			out << YAML::Key << "Density" << YAML::Value << cc2dComponent.Density;
			out << YAML::Key << "Friction" << YAML::Value << cc2dComponent.Friction;
			out << YAML::Key << "Restitution" << YAML::Value << cc2dComponent.Restitution;
			out << YAML::Key << "RestitutionThreshold" << YAML::Value << cc2dComponent.RestitutionThreshold;

			out << YAML::EndMap; // CircleCollider2DComponent
		}

		if (entity.HasComponent<TextComponent>())
		{
			out << YAML::Key << "TextComponent";
			out << YAML::BeginMap; // TextComponent

			auto& textComponent = entity.GetComponent<TextComponent>();
			out << YAML::Key << "TextString" << YAML::Value << textComponent.TextString;
			textComponent.Font.Validate();
            out << YAML::Key << "FontFamily" << YAML::Value << textComponent.Font.Family.generic_u8string();
            out << YAML::Key << "FontStyle" << YAML::Value << int(textComponent.Font.Style);
            if(!textComponent.Spans.empty()){out<<YAML::Key<<"Emphasis"<<YAML::Value;Text::WriteSpans(out,textComponent.TextString,textComponent.Spans);}
			out << YAML::Key << "Color" << YAML::Value << textComponent.Color;
			out << YAML::Key << "Kerning" << YAML::Value << textComponent.Kerning;
			out << YAML::Key << "LineSpacing" << YAML::Value << textComponent.LineSpacing;

			out << YAML::EndMap; // TextComponent
		}

        WriteUIComponents(out,entity);
		out << YAML::EndMap; // Entity
	}

    std::string SceneSerializer::SerializeText(Entity only)
    {
        auto text = SerializeTextImpl(only, true);
        DocumentSchema::Scene(YAML::Load(text));
        return text;
    }
    std::string SceneSerializer::SerializeAuthoredSnapshot(Entity only, bool controls) { return SerializeTextImpl(only, false, controls); }
	std::string SceneSerializer::SerializeTextImpl(Entity only, bool portablePaths, bool controls)
	{
		m_Scene->ValidateHierarchy();
        // A structural command's value capture is not a validation boundary.
        // Its decoded candidate is fully validated before live publication.
        if(controls)m_Scene->ValidateUI(false);
		YAML::Emitter out;
        if(!portablePaths)out<<YAML::DoubleQuoted;
		out.SetFloatPrecision(std::numeric_limits<float>::max_digits10);
		out.SetDoublePrecision(std::numeric_limits<double>::max_digits10);
		out << YAML::BeginMap;
        out << YAML::Key << "SceneVersion" << YAML::Value << 3;
		out << YAML::Key << "Scene" << YAML::Value << m_Scene->GetName();
        out << YAML::Key << "Presentation" << YAML::Value << SceneDefaults::Encode(m_Scene->Presentation());
		out << YAML::Key << "Entities" << YAML::Value << YAML::BeginSeq;
        std::vector<UUID> ordered;
        if(only)ordered={only.GetUUID()};
        else for(auto root:m_Scene->GetChildren()) {
            auto subtree=m_Scene->GetSubtree(m_Scene->GetEntityByUUID(root));
            ordered.insert(ordered.end(),subtree.begin(),subtree.end());
        }
        for(auto id:ordered) {
            auto entity=m_Scene->GetEntityByUUID(id);
            if(entity)SerializeEntity(out,entity,m_AssetRoot,portablePaths,only?Relationship{}:m_Scene->GetRelationship(entity));
        }
		out << YAML::EndSeq;
		out << YAML::EndMap;

		if (!out.good()) throw std::runtime_error(out.GetLastError());
		return out.c_str();
    }

    void SceneSerializer::Serialize(const std::string& filepath) {
        auto text=SerializeText();
        FileDocument::Admit(text.size());
        FileSystem::WriteFileAtomically(std::filesystem::u8path(filepath), [&](std::ostream& stream) { stream << text; });
	}

	bool SceneSerializer::Deserialize(const std::string& filepath) {
        m_Report = {};
        try{return DeserializeText(FileDocument::Read(std::filesystem::u8path(filepath)),std::filesystem::u8path(filepath).extension()==".hprefab");}
        catch(const std::exception& error){m_Report.Error=error.what();return false;}
    }

    Ref<Scene> SceneSerializer::LoadProjectScene(const Project& project, const std::filesystem::path& reference, Admission admission)
    {
        const auto root = project.GetAssetRoot();
        if (!std::filesystem::is_directory(root)) throw std::runtime_error("Missing project asset root: " + root.generic_u8string());
        const auto path = Project::ResolveAssetPath(root, reference);
        if (path.extension() != ".hazel") throw std::runtime_error("Scene must be a .hazel file: " + path.generic_u8string());
        auto scene = CreateRef<Scene>();
        SceneSerializer loader(scene, root, false, project.GetAssets());
        // Only RuntimeSession can use the private runtime path. It runs the
        // full UI and mesh checks on this fresh scene before loading scripts.
        try {
            if (loader.DeserializeImpl(FileDocument::Read(path), false, ResourceLoading::Resolve, admission))
                return scene;
        } catch (const std::exception& error) {
            loader.m_Report.Error = error.what();
        }
        throw std::runtime_error("Cannot load scene/assets: " + path.generic_u8string() + ": " + loader.Report().Error);
    }

    bool SceneSerializer::DeserializeText(const std::string& text, bool prefabDocument, ResourceLoading resources)
    {
        return DeserializeImpl(text, prefabDocument, resources, Admission::Document);
    }

    bool SceneSerializer::DeserializeImpl(const std::string& text, bool prefabDocument, ResourceLoading resources, Admission admission)
	{
        m_Report = {};
		if (m_Scene->m_IsRunning || m_Scene->m_PhysicsWorld) {
			HZ_CORE_ERROR("Stop scene runtime/simulation before deserializing"); return false;
		}
		YAML::Node data;
		try
		{
            data = OperationProgress::CPU("Parse scene YAML",[&text]{return YAML::Load(text);});
            m_Report.Migration = DocumentSchema::Scene(data,prefabDocument);
            if (!data["Entities"]) m_Report.Problems.push_back({0,"Entities","Known legacy missing entity list becomes an empty list on Save",{},true});
            for (auto node : data["Entities"]) {
                const auto id=node["Entity"].as<uint64_t>();
                if (!node["TagComponent"]) m_Report.Problems.push_back({id,"Name","Known legacy default: Entity; Save writes TagComponent explicitly",{},true});
                if (!node["TransformComponent"]) m_Report.Problems.push_back({id,"Transform","Known legacy default: identity transform; Save writes it explicitly",{},true});
                if (node["Rigidbody2DComponent"] && !node["Rigidbody2DComponent"]["GravityScale"])
                    m_Report.Problems.push_back({id,"Gravity scale","Known legacy default: 1; Save writes it explicitly",{},true});
                if(auto animation=node["SpriteAnimationComponent"]) {
                    if(!animation["Autoplay"])m_Report.Problems.push_back({id,"Autoplay","Known default: true; Save writes it explicitly",{},true});
                    if(!animation["Speed"])m_Report.Problems.push_back({id,"Animation speed","Known default: 1; Save writes it explicitly",{},true});
                    if(!animation["DefaultClip"])m_Report.Problems.push_back({id,"Default clip","Known default: unassigned; Save writes it explicitly",{},true});
                }
                if(auto sprite=node["SpriteRendererComponent"]) {
                    if(sprite["Source"] && sprite["Source"]["Type"].as<std::string>()=="Texture" && !sprite["Source"]["TilingFactor"])
                        m_Report.Problems.push_back({id,"Tiling factor","Known default: 1; Save writes it explicitly",{},true});
                }
                if (node["SpriteRendererComponent"] && !node["SpriteRendererComponent"]["Source"])
                    m_Report.Problems.push_back({id,"Sprite encoding","Legacy TexturePath becomes an explicit Source on Save; its reference is retained",{},true});
            }
			auto staged = CreateRef<Scene>();
            staged->SetAssets(m_Scene->GetAssets());
            staged->Presentation()=SceneDefaults::ReadPresentation(data["Presentation"]);
			staged->m_ViewportWidth = m_Scene->m_ViewportWidth;
			staged->m_ViewportHeight = m_Scene->m_ViewportHeight;
			std::unordered_map<UUID, ScriptFieldMap> stagedScriptFields;

		if (!data["Scene"])
			return false;

		std::string sceneName = data["Scene"].as<std::string>();
        OperationProgress::Report("Create entities and resolve sprite previews",0,data["Entities"].size());
		HZ_CORE_TRACE("Deserializing scene '{0}'", sceneName);

		auto entities = data["Entities"];
		if (entities)
		{
            size_t created=0;
			for (auto entity : entities)
			{
                if(created%64==0)OperationProgress::Report("Create entities and authored components",created,entities.size());
                ++created;
				uint64_t uuid = entity["Entity"].as<uint64_t>();

				std::string name;
				auto tagComponent = entity["TagComponent"];
				if (tagComponent)
					name = tagComponent["Tag"].as<std::string>();

				HZ_CORE_TRACE("Deserialized entity with ID = {0}, name = {1}", uuid, name);

				Entity deserializedEntity = staged->CreateEntityWithUUID(uuid, name);
                if(tagComponent) { deserializedEntity.GetComponent<TagComponent>().Tag=name; }
                if(auto relationship=entity["Relationship"])staged->m_Relationships[uuid]={UUID(relationship["Parent"].as<uint64_t>()),relationship["Order"].as<uint32_t>()};

				ReadUIComponents(entity,deserializedEntity);
				auto transformComponent = entity["TransformComponent"];
				if (transformComponent)
				{
					// Entities always have transforms
					auto& tc = deserializedEntity.GetComponent<TransformComponent>();
					tc.Translation = transformComponent["Translation"].as<glm::vec3>();
					tc.Rotation = transformComponent["Rotation"].as<glm::vec3>();
					tc.Scale = transformComponent["Scale"].as<glm::vec3>();
				}

				auto cameraComponent = entity["CameraComponent"];
				if (cameraComponent)
				{
					auto& cc = deserializedEntity.AddComponent<CameraComponent>();

					auto cameraProps = cameraComponent["Camera"];
					cc.Camera.SetProjectionType((SceneCamera::ProjectionType)cameraProps["ProjectionType"].as<int>());

					cc.Camera.SetPerspectiveVerticalFOV(cameraProps["PerspectiveFOV"].as<float>());
					cc.Camera.SetPerspectiveNearClip(cameraProps["PerspectiveNear"].as<float>());
					cc.Camera.SetPerspectiveFarClip(cameraProps["PerspectiveFar"].as<float>());

					cc.Camera.SetOrthographicSize(cameraProps["OrthographicSize"].as<float>());
					cc.Camera.SetOrthographicNearClip(cameraProps["OrthographicNear"].as<float>());
					cc.Camera.SetOrthographicFarClip(cameraProps["OrthographicFar"].as<float>());

					if (const auto node = cameraProps["PhysicalLens"])
						cc.Camera.SetPhysicalCamera(DocumentSchema::ReadPhysicalLens(node));

					if (const auto exposure = cameraComponent["CameraExposure"])
						cc.ExposureOverride = SceneDefaults::ReadExposure(exposure);
					if (const auto defocus = cameraComponent["DepthOfField"])
						cc.DepthOfField = DocumentSchema::ReadDepthOfField(defocus);
					if (const auto motion = cameraComponent["MotionBlur"])
						cc.MotionBlur = DocumentSchema::ReadMotionBlur(motion);
					if (const auto lens = cameraComponent["LensEffects"])
						cc.LensEffects = DocumentSchema::ReadLensEffects(lens);
                    if (const auto grade = cameraComponent["ColorGrade"])
                        cc.ColorGrade = DocumentSchema::ReadColorGrade(grade);
                    if (const auto bloom = cameraComponent["BloomOverride"])
                        cc.BloomOverride = bloom.as<bool>();
					cc.Primary = cameraComponent["Primary"].as<bool>();
					cc.FixedAspectRatio = cameraComponent["FixedAspectRatio"].as<bool>();
				}

				auto scriptComponent = entity["ScriptComponent"];
				if (scriptComponent)
				{
					auto& sc = deserializedEntity.AddComponent<ScriptComponent>();
					sc.ClassName = scriptComponent["ClassName"].as<std::string>();

					auto scriptFields = scriptComponent["ScriptFields"];
					if (scriptFields)
					{
						// Stored fields are independent of the currently loaded project/domain.
						{
							auto& entityFields = stagedScriptFields[deserializedEntity.GetUUID()];

							for (auto scriptField : scriptFields)
							{
								std::string name = scriptField["Name"].as<std::string>();
								std::string typeString = scriptField["Type"].as<std::string>();
								ScriptFieldType type = Utils::ScriptFieldTypeFromString(typeString);

								ScriptFieldInstance& fieldInstance = entityFields[name];

								fieldInstance.Field = { type, name};


								switch (type)
								{
									READ_SCRIPT_FIELD(Float, float);
									READ_SCRIPT_FIELD(Double, double);
									READ_SCRIPT_FIELD(Bool, bool);
									case ScriptFieldType::Char: {
										// Write a UTF-16 code unit. Accept original ASCII char scalars too.
										const auto value = scriptField["Data"].Scalar();
										uint16_t code;
										if (value.size() == 1 && (value[0] < '0' || value[0] > '9')) code = static_cast<unsigned char>(value[0]);
										else code = scriptField["Data"].as<uint16_t>();
										fieldInstance.SetValue<uint16_t>(code); break;
									}
									READ_SCRIPT_FIELD(Byte, int8_t);
									READ_SCRIPT_FIELD(Short, int16_t);
									READ_SCRIPT_FIELD(Int, int32_t);
									READ_SCRIPT_FIELD(Long, int64_t);
									READ_SCRIPT_FIELD(UByte, uint8_t);
									READ_SCRIPT_FIELD(UShort, uint16_t);
									READ_SCRIPT_FIELD(UInt, uint32_t);
									READ_SCRIPT_FIELD(ULong, uint64_t);
									READ_SCRIPT_FIELD(Vector2, glm::vec2);
									READ_SCRIPT_FIELD(Vector3, glm::vec3);
									READ_SCRIPT_FIELD(Vector4, glm::vec4);
									READ_SCRIPT_FIELD(Entity, UUID);
                                    case ScriptFieldType::Prefab: fieldInstance.AssetReference=scriptField["Data"].as<std::string>(); break;
                                    case ScriptFieldType::Sprite: {auto r=ReadSpriteReference(scriptField["Data"]);fieldInstance.AssetReference=r.Sheet.generic_u8string();fieldInstance.AssetID=r.Region;break;}
                                    case ScriptFieldType::SpriteAnimation: {auto r=ReadAnimationReference(scriptField["Data"]);fieldInstance.AssetReference=r.Sheet.generic_u8string();fieldInstance.AssetID=r.Clip;break;}
									case ScriptFieldType::None: throw std::runtime_error("Unsupported stored script field type");
								}
							}
						}
					}

				}

				auto spriteRendererComponent = entity["SpriteRendererComponent"];
				if (spriteRendererComponent)
				{
					auto& src = deserializedEntity.AddComponent<SpriteRendererComponent>();
					src.Color = spriteRendererComponent["Color"].as<glm::vec4>();
					src.Source=ReadSpriteSource(spriteRendererComponent);
				}

                if(auto node=entity["SpriteAnimationComponent"]) {
                    auto& a=deserializedEntity.AddComponent<SpriteAnimationComponent>();
                    static_cast<SpriteAnimationSettings&>(a)=ReadSpriteAnimationSettings(node);
                    if(!deserializedEntity.HasComponent<SpriteRendererComponent>()) throw std::runtime_error("Sprite animation requires SpriteRendererComponent");
                }

                if(auto node=entity["AudioSourceComponent"]) {
                    auto& a=deserializedEntity.AddComponent<AudioSourceComponent>();
                    a.Clip=Project::NormalizeAssetPath(std::filesystem::u8path(node["Clip"].as<std::string>()));
                    a.Gain=node["Gain"].as<float>();a.Loop=node["Loop"].as<bool>();a.PlayOnStart=node["PlayOnStart"].as<bool>();
                    if(!a.Clip.empty() && !std::filesystem::is_regular_file(Project::ResolveOwnedAsset(m_AssetRoot,a.Clip))) {
                        if(!m_Repair)throw std::runtime_error("Missing audio clip: "+a.Clip.generic_u8string());
                        m_Report.Problems.push_back({uuid,"Audio","Missing audio clip",m_AssetRoot/a.Clip});
                    }
                }

                if (auto node = entity["DirectionalLightComponent"])
                {
                    auto &light = deserializedEntity.AddComponent<DirectionalLightComponent>();
                    light.Color = node["Color"].as<glm::vec3>();
                    light.Intensity = node["Intensity"].as<float>();
                    light.Enabled = node["Enabled"].as<bool>();
                    light.Validate();
                }
                auto readLocal = [&](auto component, const char *name) {
                    using T = decltype(component);
                    if (auto node = entity[name]) {
                        auto &light = deserializedEntity.AddComponent<T>();
                        light.Color = node["Color"].template as<glm::vec3>();
                        light.Intensity = node["Intensity"].template as<float>();
                        light.Enabled = node["Enabled"].template as<bool>();
                        light.Range = node["Range"].template as<float>();
                        if constexpr (std::is_same_v<T,SpotLightComponent>) {
                            light.InnerCone = node["InnerCone"].template as<float>();
                            light.OuterCone = node["OuterCone"].template as<float>();
                        }
                        if (auto cast = node["CastShadows"]) light.CastShadows = cast.template as<bool>();
                        if (auto side = node["ShadowResolution"]) light.ShadowResolution = side.template as<unsigned>();
                        light.Validate();
                    }
                };
                readLocal(PointLightComponent{}, "PointLightComponent");
                readLocal(SpotLightComponent{}, "SpotLightComponent");
                if (auto node = entity["RectLightComponent"])
                    static_cast<RectLight &>(deserializedEntity.AddComponent<RectLightComponent>()) =
                        DocumentSchema::ReadRectLight(node);
                if (auto node = entity["ReflectionProbeComponent"])
                    static_cast<ReflectionProbe &>(deserializedEntity.AddComponent<ReflectionProbeComponent>()) =
                        ReadReflectionProbe(node);
                if (auto node=entity["JointAttachmentComponent"])
                    deserializedEntity.AddComponent<JointAttachmentComponent>(JointAttachmentComponent{
                        node["Joint"].as<std::string>(),node["Rig"].as<std::string>()});
                if(auto node=entity["MeshRendererComponent"])
                    static_cast<MeshBinding&>(deserializedEntity.AddComponent<MeshRendererComponent>())=ReadMeshBinding(node);

                if (auto node = entity["StaticCollider3DComponent"])
                {
                    StaticCollider3DComponent collider;
                    if (auto half = node["HalfExtents"]) collider.HalfExtents = half.as<glm::vec3>();
                    collider.Layer = CollisionLayer3D(node["Layer"].as<unsigned>(0));
                    collider.Motion = BodyMotion3D(node["Motion"].as<unsigned>(0));
                    collider.Primitive = Primitive3D(node["Primitive"].as<unsigned>(0));
                    collider.Mass = node["Mass"].as<float>(collider.Mass);
                    collider.Friction = node["Friction"].as<float>(collider.Friction);
                    collider.Restitution = node["Restitution"].as<float>(collider.Restitution);
                    collider.LinearDamping = node["LinearDamping"].as<float>(collider.LinearDamping);
                    collider.AngularDamping = node["AngularDamping"].as<float>(collider.AngularDamping);
                    collider.GravityFactor = node["GravityFactor"].as<float>(collider.GravityFactor);
                    collider.Radius = node["Radius"].as<float>(collider.Radius);
                    collider.HalfCylinder = node["HalfCylinder"].as<float>(collider.HalfCylinder);
                    collider.AllowSleep = node["AllowSleep"].as<bool>(collider.AllowSleep);
                    collider.StartAwake = node["StartAwake"].as<bool>(collider.StartAwake);
                    collider.Category = node["Category"].as<uint32_t>(0);
                    collider.Mask = node["Mask"].as<uint32_t>(UINT32_MAX);
                    collider.Translation.TravelTicks = node["TravelTicks"].as<uint32_t>(0);
                    if (auto offset = node["TranslationOffset"]) collider.Translation.Offset = offset.as<glm::vec3>();
                    collider.ShowShape = node["ShowShape"].as<bool>(false);
                    if (auto hull = node["Hull"])
                        for (const auto& point : hull) collider.Hull.push_back(point.as<glm::vec3>());
                    deserializedEntity.AddComponent<StaticCollider3DComponent>(std::move(collider));
                }
                if (auto node = entity["CharacterControllerComponent"])
                    deserializedEntity.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{
                        node["FollowWithPrimaryCamera"].as<bool>(false), node["ShowDiagnostics"].as<bool>(false), node["OrbitFollowCamera"].as<bool>(false),
                        node["Mask"].as<uint32_t>(UINT32_MAX), node["Category"].as<uint32_t>(CategoryBit(BodyCategory3D::Character))});
                if (auto node = entity["CapsuleProbe3DComponent"])
                    deserializedEntity.AddComponent<CapsuleProbe3DComponent>(
                        CapsuleProbe3DComponent{node["ReviewControls"].as<bool>(false)});

				auto circleRendererComponent = entity["CircleRendererComponent"];
				if (circleRendererComponent)
				{
					auto& crc = deserializedEntity.AddComponent<CircleRendererComponent>();
					crc.Color = circleRendererComponent["Color"].as<glm::vec4>();
					crc.Thickness = circleRendererComponent["Thickness"].as<float>();
					crc.Fade = circleRendererComponent["Fade"].as<float>();
				}

				auto rigidbody2DComponent = entity["Rigidbody2DComponent"];
				if (rigidbody2DComponent)
				{
					auto& rb2d = deserializedEntity.AddComponent<Rigidbody2DComponent>();
					rb2d.Type = RigidBody2DBodyTypeFromString(rigidbody2DComponent["BodyType"].as<std::string>());
					rb2d.FixedRotation = rigidbody2DComponent["FixedRotation"].as<bool>();
					if (auto gravity = rigidbody2DComponent["GravityScale"]) rb2d.GravityScale = gravity.as<float>();
				}

				auto boxCollider2DComponent = entity["BoxCollider2DComponent"];
				if (boxCollider2DComponent)
				{
					auto& bc2d = deserializedEntity.AddComponent<BoxCollider2DComponent>();
					bc2d.Offset = boxCollider2DComponent["Offset"].as<glm::vec2>();
					bc2d.Size = boxCollider2DComponent["Size"].as<glm::vec2>();
					bc2d.Density = boxCollider2DComponent["Density"].as<float>();
					bc2d.Friction = boxCollider2DComponent["Friction"].as<float>();
					bc2d.Restitution = boxCollider2DComponent["Restitution"].as<float>();
					bc2d.RestitutionThreshold = boxCollider2DComponent["RestitutionThreshold"].as<float>();
				}

				auto circleCollider2DComponent = entity["CircleCollider2DComponent"];
				if (circleCollider2DComponent)
				{
					auto& cc2d = deserializedEntity.AddComponent<CircleCollider2DComponent>();
					cc2d.Offset = circleCollider2DComponent["Offset"].as<glm::vec2>();
					cc2d.Radius = circleCollider2DComponent["Radius"].as<float>();
					cc2d.Density = circleCollider2DComponent["Density"].as<float>();
					cc2d.Friction = circleCollider2DComponent["Friction"].as<float>();
					cc2d.Restitution = circleCollider2DComponent["Restitution"].as<float>();
					cc2d.RestitutionThreshold = circleCollider2DComponent["RestitutionThreshold"].as<float>();
				}

				auto textComponent = entity["TextComponent"];
				if (textComponent)
				{
					auto& tc = deserializedEntity.AddComponent<TextComponent>();
					tc.TextString = textComponent["TextString"].as<std::string>();
					if(textComponent["FontFamily"])tc.Font.Family=std::filesystem::u8path(textComponent["FontFamily"].as<std::string>());
                    if(textComponent["FontStyle"])tc.Font.Style=FontStyle(textComponent["FontStyle"].as<unsigned>());
                    tc.Font.Validate();
                    tc.Spans=Text::ReadSpans(textComponent["Emphasis"],tc.TextString);
					tc.Color = textComponent["Color"].as<glm::vec4>();
					tc.Kerning = textComponent["Kerning"].as<float>();
					tc.LineSpacing = textComponent["LineSpacing"].as<float>();
				}
			}
		}

        OperationProgress::Report("Validate hierarchy and physics");staged->RebuildChildren();staged->ValidateHierarchy();
        if (admission == Admission::Document) {
            staged->ValidateUI(resources==ResourceLoading::Resolve,false);
        }
        try { staged->ValidateRectLights(prefabDocument); }
        catch (const ReadinessError &error) { m_Report.Problems.push_back({error.EntityID, error.Component, error.what(), {}}); }
        catch (const std::runtime_error &error) { m_Report.Problems.push_back({0, "Rectangle lights", error.what(), {}}); }
        // Keep authored references repairable. Runtime Start/Save/export remain strict;
        // Edit previews use the service's safe missing-part/group behavior.
        if (admission == Admission::Document)
            try{staged->ValidateUIControls();}catch(const std::exception &error){m_Report.Problems.push_back({0,"UI controls",error.what(),{}});}
        if(prefabDocument && data["PrefabVersion"].as<int>()==3) {
            const auto roots=staged->GetChildren();
            if(roots.size()!=1 || uint64_t(roots.front())!=data["PrefabRoot"].as<uint64_t>() || staged->GetSubtree(staged->GetEntityByUUID(roots.front())).size()!=staged->m_EntityMap.size())throw std::runtime_error("PrefabRoot must identify one complete connected subtree");
        }
        OperationProgress::Report("Resolve sprite previews");if(resources==ResourceLoading::Resolve)staged->PrepareSprites(!m_Repair);
        if(resources==ResourceLoading::Resolve)for(const auto& [id,fields]:stagedScriptFields)
            for(const auto& [name,field]:fields) {
                std::filesystem::path resource;
                if(field.Field.Type==ScriptFieldType::Prefab && !field.AssetReference.empty())
                    resource=Prefab::Resolve(m_AssetRoot,std::filesystem::u8path(field.AssetReference));
                else if((field.Field.Type==ScriptFieldType::Sprite || field.Field.Type==ScriptFieldType::SpriteAnimation) && field.AssetID)
                    resource=Project::ResolveOwnedAsset(m_AssetRoot,std::filesystem::u8path(field.AssetReference));
                if(resource.empty())continue;
                try {
                    if(!std::filesystem::is_regular_file(resource))throw std::runtime_error("Missing referenced asset: "+resource.generic_u8string());
                    if(field.Field.Type==ScriptFieldType::Sprite)staged->GetAssets()->Resolve(SpriteReference{std::filesystem::u8path(field.AssetReference),field.AssetID});
                    if(field.Field.Type==ScriptFieldType::SpriteAnimation)staged->GetAssets()->Clip({std::filesystem::u8path(field.AssetReference),field.AssetID});
                }catch(const std::exception& error){
                    m_Report.Problems.push_back({id,"Script field "+name,error.what(),resource});
                }
            }
        if(resources==ResourceLoading::Resolve) {
            size_t styleProblems=0;
            for(auto handle:staged->GetAllEntitiesWith<UIAppearanceComponent>()) {
                Entity entity(handle,staged.get());const auto& c=entity.GetComponent<UIAppearanceComponent>();
                if(!c.Styled)continue;
                try {
                    Ref<const UIStyleDefinition> accepted;std::string error;
                    (void)ResolveUIStyle(entity,staged->GetAssets(),accepted,error);
                    if(!error.empty())throw std::runtime_error(error);
                } catch(const std::exception& error) {
                    if(++styleProblems<=32)m_Report.Problems.push_back({entity.GetUUID(),"UI style",std::string(error.what()).substr(0,1024),m_AssetRoot/c.Selection.Asset});
                }
            }
            if(styleProblems>32)m_Report.Problems.push_back({0,"UI styles",std::to_string(styleProblems-32)+" additional style issues; inspect affected controls",{}});
        }
        if(resources==ResourceLoading::Resolve)for(auto handle:staged->GetAllEntitiesWith<TextComponent>()) {
            Entity entity(handle,staged.get());auto& text=entity.GetComponent<TextComponent>();
            if(auto assets=staged->GetAssets()) {
                auto font=assets->FamilyStatus(text.Font);
                if(!font.Error.empty())m_Report.Problems.push_back({entity.GetUUID(),"Text family",font.Error,m_AssetRoot/text.Font.Family});
            }
        }
        if(resources==ResourceLoading::Resolve && !staged->Presentation().Environment.Asset.empty())try{
            AuditEnvironment(m_AssetRoot,staged->Presentation().Environment.Asset);
        }catch(const std::exception &error){if(!m_Repair)throw;m_Report.Problems.push_back({0,"Environment",error.what(),m_AssetRoot/staged->Presentation().Environment.Asset});}
        if (resources == ResourceLoading::Resolve)
            for (auto handle : staged->GetAllEntitiesWith<ReflectionProbeComponent>())
            {
                Entity entity(handle, staged.get());
                const auto &probe = entity.GetComponent<ReflectionProbeComponent>();
                if (probe.Environment.empty())
                    continue;
                try
                {
                    ValidateReflectionProbeEnvironment(ReadPreparedEnvironment(m_AssetRoot, probe.Environment));
                }
                catch (const std::exception &error)
                {
                    if (!m_Repair && probe.Enabled) throw;
                    m_Report.Problems.push_back({entity.GetUUID(), "Reflection probe", error.what(),
                                                 m_AssetRoot / probe.Environment});
                }
            }
        if (resources == ResourceLoading::Resolve && admission == Admission::Document)
        {
            using BindingKey = std::pair<std::filesystem::path, std::map<uint64_t, std::filesystem::path>>;
            std::map<BindingKey, std::string> checked;
            SceneMeshReader reader;
            for (auto handle : staged->GetAllEntitiesWith<MeshRendererComponent>())
            {
                Entity entity(handle, staged.get());
                const auto &binding = entity.GetComponent<MeshRendererComponent>();
                auto [entry, inserted] = checked.try_emplace({binding.Mesh, binding.Materials});
                if (inserted)
                {
                    try
                    {
                        binding.Validate();
                        if (binding.Mesh.empty())
                            throw std::runtime_error("Mesh renderer is unassigned; select a .hmesh asset");
                        // Scene loading checks the selected mesh and material slots.
                        // Packaging separately validates every accepted import output.
                        const auto mesh = reader.Read(m_AssetRoot, binding.Mesh);
                        if (!binding.Materials.empty())
                            ValidateMeshAssignment(m_AssetRoot, mesh, {});
                        ValidateMeshAssignment(m_AssetRoot, mesh, binding.Materials);
                    }
                    catch (const std::exception &error)
                    {
                        if (!m_Repair) throw;
                        entry->second = error.what();
                    }
                }
                if (!entry->second.empty())
                    m_Report.Problems.push_back({entity.GetUUID(), "Mesh asset", entry->second,
                                                 m_AssetRoot / binding.Mesh});
            }
        }
        for (auto handle : staged->GetAllEntitiesWith<SpriteRendererComponent>())
        {
            Entity entity(handle, staged.get());
            const auto& error = entity.GetComponent<SpriteRendererComponent>().Resolved.Error;
            if (!error.empty()) {
                std::filesystem::path resource;
                const auto& source=entity.GetComponent<SpriteRendererComponent>().Source;
                if(auto texture=std::get_if<TextureSpriteSource>(&source))resource=Project::ResolveAssetPath(m_AssetRoot,texture->Texture);
                if(auto region=std::get_if<SpriteReference>(&source))resource=m_AssetRoot/region->Sheet;
                m_Report.Problems.push_back({entity.GetUUID(), "Sprite source", error, resource});
            }
        }
        for (auto handle : staged->GetAllEntitiesWith<SpriteAnimationComponent>())
        {
            Entity entity(handle, staged.get());
            const auto& animation = entity.GetComponent<SpriteAnimationComponent>();
            if (!animation.GraphError.empty()) m_Report.Problems.push_back({entity.GetUUID(), "Sprite graph", animation.GraphError, m_AssetRoot/animation.Graph});
            if (!animation.Error.empty()) m_Report.Problems.push_back({entity.GetUUID(), "Animation", animation.Error, m_AssetRoot/animation.DefaultClip.Sheet});
        }
		// Commit only after parsing every component and loading every referenced asset.
		// Existing scene/field data remains untouched on malformed input or asset failure.
		std::vector<Entity> oldEntities;
		m_Scene->m_Registry.each([&](auto id) { oldEntities.emplace_back(id, m_Scene.get()); });
		for (auto entity : oldEntities) m_Scene->DestroyEntity(entity);
        m_Scene->ResetUI();
		m_Scene->InvalidateRenderScene();
        m_Scene->m_Registry = std::move(staged->m_Registry);
		m_Scene->m_EntityMap = std::move(staged->m_EntityMap);
        // A same-Scene document replacement must never reuse authoring lifetime
        // tokens from either the old content or the staging Scene.
        for(const auto &item:m_Scene->m_EntityMap)m_Scene->ChangedAuthoringStructure(item.first);
        m_Scene->m_Relationships=std::move(staged->m_Relationships);
        m_Scene->RebuildChildren();
		m_Scene->m_ScriptFields = std::move(stagedScriptFields);
        m_Scene->SetName(sceneName);
        m_Scene->Presentation() = staged->Presentation();
        m_Report.State = m_Report.Problems.empty() ? DocumentLoadState::Ready : DocumentLoadState::EditableWithProblems;
		return true;
		}
		catch (const std::runtime_error& error) {
            m_Report.Error=error.what();m_Report.State=DocumentLoadState::Rejected;
			HZ_CORE_ERROR("Failed to load .hazel file '{}': {}", "scene document", error.what());
			return false;
		}
		catch (const std::invalid_argument& error) {
            m_Report.Error=error.what();m_Report.State=DocumentLoadState::Rejected;
			HZ_CORE_ERROR("Failed to load .hazel file '{}': {}", "scene document", error.what());
			return false;
		}
	}

}
