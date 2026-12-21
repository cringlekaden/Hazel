// Modified in this fork from TheCherno/Hazel 1feb705.
#pragma once
#include "Hazel/Renderer/Cameras/CameraDefocus.h"
#include "Hazel/Renderer/Cameras/CameraExposure.h"
#include "Hazel/Renderer/Cameras/CameraColorGrade.h"
#include "Hazel/Renderer/Cameras/CameraLensEffects.h"
#include "Hazel/Renderer/Cameras/CameraShutter.h"
#include "Hazel/Renderer/Scene/Lighting.h"
#include "Hazel/Renderer/Scene/ReflectionProbe.h"
#include "Hazel/UI/Dropdown.h"
#include "Hazel/UI/ScrollView.h"
#include "Hazel/UI/Slider.h"
#include "Hazel/UI/UIScreen.h"
// Actual target component shapes; explicit public-header prerequisites.
#include "Hazel/Core/Base.h"
#include "Hazel/Physics/Physics3D.h"
#include <string>

#include "SceneCamera.h"
#include "Hazel/UI/RuntimeUIModel.h"
#include "Hazel/Core/UUID.h"
#include "Hazel/Renderer/Resources/Texture.h"
#include "Hazel/Renderer/Text/Font.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Assets/ImportedAsset.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/quaternion.hpp>

namespace Hazel {

	struct IDComponent
	{
		UUID ID;

		IDComponent() = default;
		IDComponent(const IDComponent&) = default;
		IDComponent& operator=(const IDComponent&) = default;
	};

	struct TagComponent
	{
		std::string Tag;

		TagComponent() = default;
		TagComponent(const TagComponent&) = default;
		TagComponent& operator=(const TagComponent&) = default;
		TagComponent(const std::string& tag)
			: Tag(tag) {}
	};

	struct TransformComponent
	{
		glm::vec3 Translation = { 0.0f, 0.0f, 0.0f };
		glm::vec3 Rotation = { 0.0f, 0.0f, 0.0f };
		glm::vec3 Scale = { 1.0f, 1.0f, 1.0f };

		TransformComponent() = default;
		TransformComponent(const TransformComponent&) = default;
		TransformComponent& operator=(const TransformComponent&) = default;
		TransformComponent(const glm::vec3& translation)
			: Translation(translation) {}

		glm::mat4 GetTransform() const
		{
			glm::mat4 rotation = glm::toMat4(glm::quat(Rotation));

			return glm::translate(glm::mat4(1.0f), Translation)
				* rotation
				* glm::scale(glm::mat4(1.0f), Scale);
		}
	};

	struct SpriteRendererComponent
	{
		glm::vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f };
		SpriteSource Source;
		SpriteResolution Resolved;
		SpriteSource PreparedSource;
		uint64_t PreparedEpoch = 0;
		// Explicit bridge for procedural C++ drawing and legacy callers. File identity is captured once.
		void SetTexture(const Ref<Texture2D>& texture, float tiling = 1) {
			Source = texture ? SpriteSource(TextureSpriteSource{std::filesystem::u8path(texture->GetPath()),tiling,texture}) : SpriteSource(std::monostate{});
			auto draw=CreateRef<ResolvedSprite>();draw->Texture=texture;draw->TilingFactor=tiling;Resolved={draw,{}};PreparedSource=Source;PreparedEpoch=0;
		}

		SpriteRendererComponent() = default;
		SpriteRendererComponent(const SpriteRendererComponent&) = default;
		SpriteRendererComponent& operator=(const SpriteRendererComponent&) = default;
		SpriteRendererComponent(const glm::vec4& color)
			: Color(color) {}
	};
	struct SpriteAnimationComponent : SpriteAnimationSettings {
		// Independent per-entity transient state; copies reset this in Scene::CopyForScene.
		AnimationReference Current;
		SpritePlayback Playback;
		Ref<const ResolvedClip> Resolved;
		Ref<const ResolvedSpriteGraph> ResolvedGraph;
		std::filesystem::path PreparedGraph;
		SpriteGraphInstance GraphInstance;
        std::pair<SpriteID, size_t> LastGraphSample{};
		std::string GraphError;
		bool Initialized = false;
		uint64_t PreparedEpoch = 0;
		std::string Error;
		void ResetRuntime()
		{
			Current={};Playback.Reset();Resolved.reset();ResolvedGraph.reset();PreparedGraph.clear();
			GraphInstance={};LastGraphSample={};GraphError.clear();Initialized=false;PreparedEpoch=0;Error.clear();
		}
	};

    struct AudioSourceComponent {
        std::filesystem::path Clip;
        float Gain=0.5f;
        bool Loop=false, PlayOnStart=false;
    };

    struct DirectionalLightComponent : DirectionalLight
    {
    };
    struct PointLightComponent : PointLight {};
    struct SpotLightComponent : SpotLight {};
    struct RectLightComponent : RectLight {};
    struct ReflectionProbeComponent : ReflectionProbe {};
    struct JointAttachmentComponent { std::string Joint, Rig; };
    struct MeshRendererComponent : MeshBinding {}; // authored references only; no stage-2 drawing

	struct CircleRendererComponent
	{
		glm::vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f };
		float Thickness = 1.0f;
		float Fade = 0.005f;

		CircleRendererComponent() = default;
		CircleRendererComponent(const CircleRendererComponent&) = default;
		CircleRendererComponent& operator=(const CircleRendererComponent&) = default;
	};

	struct CameraComponent
	{
		SceneCamera Camera;
		std::optional<CameraExposure> ExposureOverride;
		DepthOfFieldSettings DepthOfField;
		MotionBlurSettings MotionBlur;
		LensEffectsSettings LensEffects;
		ColorGradeSettings ColorGrade;
		std::optional<bool> BloomOverride;
		bool Primary = true; // TODO: think about moving to Scene
		bool FixedAspectRatio = false;

		CameraComponent() = default;
		CameraComponent(const CameraComponent&) = default;
		CameraComponent& operator=(const CameraComponent&) = default;
	};

	struct ScriptComponent
	{
		std::string ClassName;

		ScriptComponent() = default;
		ScriptComponent(const ScriptComponent&) = default;
	};

	// Forward declaration
	class ScriptableEntity;

	struct NativeScriptComponent
	{
		Scope<ScriptableEntity> Instance;

		Scope<ScriptableEntity>(*InstantiateScript)() = nullptr;
		void (*DestroyScript)(NativeScriptComponent*) = nullptr;

		NativeScriptComponent();
		~NativeScriptComponent();
		NativeScriptComponent(const NativeScriptComponent&);
		NativeScriptComponent& operator=(const NativeScriptComponent&);
		NativeScriptComponent(NativeScriptComponent&&) noexcept;
		NativeScriptComponent& operator=(NativeScriptComponent&&) noexcept;

		template<typename T>
		void Bind()
		{
			InstantiateScript = []() -> Scope<ScriptableEntity> { return CreateScope<T>(); };
			DestroyScript = [](NativeScriptComponent* nsc) { nsc->Instance.reset(); };
		}
	};

	// Physics

	struct Rigidbody2DComponent
	{
		enum class BodyType { Static = 0, Dynamic, Kinematic };
		BodyType Type = BodyType::Static;
		bool FixedRotation = false;
		float GravityScale = 1.0f;

		// Storage for runtime
		void* RuntimeBody = nullptr;

		Rigidbody2DComponent() = default;
		Rigidbody2DComponent(const Rigidbody2DComponent&) = default;
		Rigidbody2DComponent& operator=(const Rigidbody2DComponent&) = default;
	};

	struct BoxCollider2DComponent
	{
		glm::vec2 Offset = { 0.0f, 0.0f };
		glm::vec2 Size = { 0.5f, 0.5f };

		// TODO(Yan): move into physics material in the future maybe
		float Density = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;
		float RestitutionThreshold = 0.5f;

		// Storage for runtime
		void* RuntimeFixture = nullptr;

		BoxCollider2DComponent() = default;
		BoxCollider2DComponent(const BoxCollider2DComponent&) = default;
	};

	struct CircleCollider2DComponent
	{
		glm::vec2 Offset = { 0.0f, 0.0f };
		float Radius = 0.5f;

		// TODO(Yan): move into physics material in the future maybe
		float Density = 1.0f;
		float Friction = 0.5f;
		float Restitution = 0.0f;
		float RestitutionThreshold = 0.5f;

		// Storage for runtime
		void* RuntimeFixture = nullptr;

		CircleCollider2DComponent() = default;
		CircleCollider2DComponent(const CircleCollider2DComponent&) = default;
	};

	struct TextComponent
	{
		std::string TextString;
		FontSelection Font; // sole authored family/style selection, shared by UI/world text
        // Transient active-user pin; never serialized, compared or retained in commands.
        Ref<Hazel::Font> ResolvedFont;
        FontSelection ResolvedSelection;
        std::weak_ptr<ProjectAssets> FontOwner;
        uint64_t FontEpoch=0;
        std::vector<Text::Span> Spans;
        FontPalette ResolvedFaces{}; // renderer-thread active users, never authored
        uint64_t FacesEpoch=0;
        uint8_t FaceRequests=0;
        FontSelection FacesSelection;
        std::weak_ptr<ProjectAssets> FacesOwner;
        mutable Ref<const Text::Layout> LayoutCache; // CPU-only, not authored/copied
        mutable float LayoutTracking=0, LayoutSpacing=0;
		glm::vec4 Color{ 1.0f };
		float Kerning = 0.0f;
		float LineSpacing = 0.0f;
	};


    // Authored logical pixels, top-left origin. Runtime resources/state live in Scene.
    struct UICanvasComponent : GameUI::CanvasLayout {
        int SortOrder=0;
        bool Visible=true, Enabled=true, Modal=false;
        GameUI::ScreenPolicy Screen;
    };
    struct UIRectComponent : GameUI::RectLayout {
        bool Visible=true, Enabled=true, ClipChildren=true;
        float Flex=0;
        GameUI::ImageFit Fit=GameUI::ImageFit::Stretch;
        glm::vec2 ImageAlignment{.5f,.5f};
    };
    struct UILayoutComponent : GameUI::FlowLayout {};
    struct UITextStyleComponent {
        float Size=24;
        GameUI::Align Horizontal=GameUI::Align::Start, Vertical=GameUI::Align::Start;
        bool Wrap=true;
        Text::Overflow Overflow=Text::Overflow::Clip;
        uint32_t MaxLines=0; // unlimited within CPU layout limits
    };
    struct UINineSliceComponent {
        glm::vec4 Borders{4}; // source pixels: left, top, right, bottom
        float BorderScale=1;
    };
    struct UIButtonComponent {
        GameUI::ControlKind Kind=GameUI::ControlKind::Button;
        bool InitiallyChecked=false;
        uint64_t Indicator=0, Group=0, EventOwner=0; // local identities, never borrowed objects
        std::string Action="activate";
        int TabOrder=0;
        bool Interactable=true;
        bool PointerOnly=false; // Standalone HUD buttons may leave navigation keys to gameplay.
        std::array<glm::vec4,5> Colors{{glm::vec4(1),glm::vec4(1.15f,1.15f,1.15f,1),glm::vec4(.75f,.75f,.75f,1),glm::vec4(.5f),glm::vec4(1.2f,1.15f,.8f,1)}};
        std::array<SpriteSource,5> Images;
    };

    struct UIRadioGroupComponent {
        bool Required=true;
        uint64_t InitialSelection=0, EventOwner=0;
        std::string Action="selection";
    };
    struct UIScrollViewComponent : GameUI::ScrollConfig {};
    struct UIAppearanceComponent {
        bool Styled=false;
        UIStyleSelection Selection;
        uint32_t Overrides=0; // explicit presence for local component appearance groups
        glm::vec4 Focus=ColorSpace::FromSRGB({1,.9f,.65f,1}),Selected{1},Editing=ColorSpace::FromSRGB({.3f,1,1,1});
    };
    struct UITextEntryComponent {
        std::string Placeholder;
        uint32_t MaxBytes=4096,MaxGraphemes=1024,MaxLines=64;
        bool Multiline=false,ReadOnly=false;
        glm::vec4 CaretColor{1}, SelectionColor=ColorSpace::FromSRGB({.18f,.42f,.8f,.5f});
    };
    struct UITabsComponent { bool RememberFocus=true; }; // required RadioGroup is the single selection authority
    struct UITabComponent { uint64_t Page=0, InitialFocus=0; };
    struct UITooltipComponent { uint64_t Body=0; float Delay=.6f, Gap=8; };
    struct UIDropdownComponent : GameUI::DropdownConfig {};
    struct UISliderComponent : GameUI::SteppedRange {
        float InitialValue=0;
        uint64_t Track=0, Fill=0, Thumb=0;
        GameUI::FillDirection Direction=GameUI::FillDirection::Right;
    };
    struct UIProgressComponent {
        float Minimum=0, Maximum=1, InitialValue=0;
        uint64_t Fill=0;
        GameUI::FillDirection Direction=GameUI::FillDirection::Right;
    };

	template<typename... Component>
	struct ComponentGroup
	{
	};

    using AllComponents = ComponentGroup<
        TransformComponent, DirectionalLightComponent, PointLightComponent, SpotLightComponent, RectLightComponent, ReflectionProbeComponent, MeshRendererComponent, JointAttachmentComponent,
        SpriteRendererComponent, SpriteAnimationComponent, AudioSourceComponent,
        CircleRendererComponent, CameraComponent, ScriptComponent, NativeScriptComponent,
        Rigidbody2DComponent, BoxCollider2DComponent, CircleCollider2DComponent, TextComponent,
        StaticCollider3DComponent, CapsuleProbe3DComponent, CharacterControllerComponent,
        UICanvasComponent, UIRectComponent, UILayoutComponent, UITextStyleComponent,
        UINineSliceComponent, UIButtonComponent, UIRadioGroupComponent, UIProgressComponent,
        UISliderComponent, UIScrollViewComponent, UIDropdownComponent, UITabsComponent,
        UITabComponent, UITooltipComponent, UITextEntryComponent, UIAppearanceComponent>;
}
