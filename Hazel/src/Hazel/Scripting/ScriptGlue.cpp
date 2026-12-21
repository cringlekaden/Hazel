// Modified in this fork from TheCherno/Hazel 1feb705.
#include "hzpch.h"
#include "Hazel/Animation/SkeletalGraph.h"
#include "Hazel/Core/Application.h"
#include "ScriptGlue.h"
#include "ManagedString.h"
#include <cmath>
#include <string>
#include "ScriptEngine.h"
#include "Hazel/Scene/RuntimeSession.h"

#include "Hazel/Core/UUID.h"
#include "Hazel/Core/KeyCodes.h"
#include "Hazel/Core/Input.h"
#include "Hazel/Renderer/RendererAPI.h"

#include "Hazel/Scene/Scene.h"
#include "Hazel/Scene/Entity.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Project/Project.h"

#include "Hazel/Physics/Physics2D.h"

#include "box2d/b2_body.h"

namespace Hazel {

    using ManagedStrings::CopyOutput;
    using StringInput = ManagedStrings::Input;
    using ManagedStrings::Output;
    using ScriptBindings::ArgumentError;

    void ScriptBindings::SetError(Error& error, const char* message, const char* parameter) noexcept {
        // The managed wrapper reads the diagnostic before making another native call.
        try {
            thread_local std::string buffer;
            buffer.assign(message);
            error = {buffer.data(), buffer.size(), parameter};
        } catch (...) {
            static constexpr char fallback[] = "Native scripting diagnostic allocation failed";
            error = {fallback, sizeof(fallback) - 1, parameter};
        }
    }

    static_assert(sizeof(glm::vec2) == 8 && sizeof(glm::vec3) == 12 && sizeof(glm::vec4) == 16 &&
                  sizeof(glm::mat4) == 64);

    static RuntimeStorage& CheckedStorage() {
        auto* session=ScriptEngine::GetRuntimeSession();
        if(!session)throw std::runtime_error("SaveData requires an active runtime session");
        return session->Storage();
    }
    static bool SaveData_IsPersistent() {
        auto* session = ScriptEngine::GetRuntimeSession();
        return session && session->Storage().IsPersistent();
    }

    static Output SaveData_Read(StringInput slot) {
        const auto name = ManagedStrings::Read(slot, 96, 96, "Save slot");
        return CopyOutput(CheckedStorage().Read(name));
    }

    static void SaveData_Write(StringInput slot, StringInput payload) {
        const auto name = ManagedStrings::Read(slot, 96, 96, "Save slot");
        const auto text = ManagedStrings::Read(payload, RuntimeStorage::MaximumPayload, RuntimeStorage::MaximumPayload,
                                               "Save payload");
        CheckedStorage().Write(name, text);
    }

    static uint64_t Entity_GetSceneIdentity() {
        auto* scene=ScriptEngine::GetSceneContext(); return scene ? scene->GetIdentity():0;
    }
    static bool Entity_IsValid(uint64_t id,uint64_t identity) {
        auto* scene=ScriptEngine::GetSceneContext(); return scene && scene->GetIdentity()==identity && scene->IsEntityValid(id);
    }
    static void Entity_Destroy(uint64_t id,uint64_t identity) {
        auto* scene=ScriptEngine::GetSceneContext();
        if(scene && scene->GetIdentity()==identity && scene->IsEntityValid(id)) scene->DestroyEntity(scene->GetEntityByUUID(id));
    }
    static uint64_t Entity_Instantiate(StringInput path, glm::vec3* position, glm::vec3* rotation, glm::vec3* scale,
                                       bool replaceRotationAndScale) {
        try {
            const auto reference = ManagedStrings::Read(path, ManagedStrings::PathUnits,
                                                        ManagedStrings::PathBytes, "Prefab path");
            auto* scene = ScriptEngine::GetSceneContext();
            if (!scene || !Project::GetActive())
                throw std::runtime_error("Instantiation needs an active main-thread runtime project");
            TransformComponent transform;
            transform.Translation = *position;
            transform.Rotation = *rotation;
            transform.Scale = *scale;
            return Prefab::Instantiate(Project::GetAssetDirectory(), std::filesystem::u8path(reference), *scene,
                                       transform, replaceRotationAndScale)
                .GetUUID();
        } catch (const std::exception& error) {
            HZ_CORE_ERROR("Instantiate prefab: {}", error.what());
            throw;
        }
    }

    template<typename T> static Entity CheckedSpriteEntity(uint64_t id) {
        auto* scene=ScriptEngine::GetSceneContext();auto entity=scene?scene->GetEntityByUUID(id):Entity{};
        if (!entity || !entity.HasComponent<T>())
            throw std::runtime_error("Sprite operation requires a live entity with the requested component");
        return entity;
    }
    static void SpriteRendererComponent_SetSprite(uint64_t id, StringInput sheet, uint64_t region) {
        auto entity = CheckedSpriteEntity<SpriteRendererComponent>(id);
        const auto path =
            ManagedStrings::Read(sheet, ManagedStrings::PathUnits, ManagedStrings::PathBytes, "Sprite sheet path");
        SpriteReference reference{std::filesystem::u8path(path), region};
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene->GetAssets())
            throw std::runtime_error("Project assets unavailable");
        scene->GetAssets()->Resolve(reference);
        entity.GetComponent<SpriteRendererComponent>().Source = reference;
    }
    static void SpriteAnimationComponent_Play(uint64_t id, StringInput sheet, uint64_t clip) {
        auto entity = CheckedSpriteEntity<SpriteAnimationComponent>(id);
        const auto path =
            ManagedStrings::Read(sheet, ManagedStrings::PathUnits, ManagedStrings::PathBytes, "Animation sheet path");
        AnimationReference reference{std::filesystem::u8path(path), clip};
        if (!ScriptEngine::GetSceneContext()->PlayAnimation(entity, reference))
            throw std::runtime_error("Cannot play clip; see native asset diagnostic");
    }

    static bool SpriteAnimationComponent_SetGraphBool(uint64_t id, StringInput name, bool value) {
        const auto entity = CheckedSpriteEntity<SpriteAnimationComponent>(id);
        const auto parameter = ManagedStrings::Read(name, 80, 80, "Graph Boolean name");
        return ScriptEngine::GetSceneContext()->SetSpriteGraphBool(entity, parameter, value);
    }

    static bool MeshRendererComponent_SetAnimationParameter(uint64_t id, StringInput name, int type, double value) {
        const auto entity = CheckedSpriteEntity<MeshRendererComponent>(id);
        const auto parameter = ManagedStrings::Read(name, 80, 80, "Skeletal graph parameter");
        return ScriptEngine::GetSceneContext()->SetAnimationGraphParameter(entity, parameter, GraphParameterType(type),
                                                                           value);
    }

    static bool MeshRendererComponent_SetAnimationFloat(uint64_t id, StringInput name, float value) {
        return MeshRendererComponent_SetAnimationParameter(id, name, int(GraphParameterType::Float), value);
    }

    static Entity FindLiveEntity(uint64_t id)
    {
        auto* scene = ScriptEngine::GetSceneContext();
        return scene && !scene->IsStopping() && scene->IsEntityValid(UUID(id))
            ? scene->GetEntityByUUID(UUID(id)) : Entity{};
    }

    static bool MeshRendererComponent_SetModelReach(uint64_t id, const glm::vec3* target, const glm::vec3* pole, bool clear)
    {
        const auto entity = FindLiveEntity(id);
        return entity && target && pole && ScriptEngine::GetSceneContext()->SetModelReach(entity,*target,*pole,clear);
    }

    static bool Entity_BindJointAttachment(uint64_t id, StringInput joint) {
        auto entity = FindLiveEntity(id);
        if (!entity) return false;
        try { return ScriptEngine::GetSceneContext()->BindJointAttachment(entity, ManagedStrings::Read(joint,256,256,"Joint key")); }
        catch (const std::exception&) { return false; }
    }
    static bool Entity_GetJointAttachmentPosition(uint64_t id, glm::vec3* position)
    {
        auto entity = FindLiveEntity(id);
        return entity && position && ScriptEngine::GetSceneContext()->JointAttachmentPosition(entity,*position);
    }

    static uint32_t Physics3D_Layer(StringInput name) {
        auto* session = ScriptEngine::GetRuntimeSession();
        const auto project = session ? session->GetProject() : Project::GetActive();
        if (!project) return 0;
        try { return project->GetConfig().CollisionBit(ManagedStrings::Read(name, 64, 64, "Collision layer")); }
        catch (const std::exception&) { return 0; }
    }

    static bool Physics3D_Cast(bool sphere, float radius, const glm::vec3* origin, const glm::vec3* displacement,
        uint32_t categories, uint32_t layers, uint64_t ignore, uint64_t* entity, glm::vec3* point, glm::vec3* normal, float* fraction)
    {
        *entity = 0;
        *point = *normal = glm::vec3(0);
        *fraction = 0;
        const auto* scene = ScriptEngine::GetSceneContext();
        if (!scene || scene->IsStopping() || !scene->GetPhysics3D()) return false;
        const CollisionFilter3D filter{layers, UUID(ignore), categories};
        const auto* world = scene->GetPhysics3D();
        const auto hit = sphere ? world->SweepSphere(radius, *origin, *displacement, filter) :
            world->RayCast(*origin, *displacement, filter);
        if (!hit || !scene->IsEntityValid(hit->Entity)) return false;
        *entity = hit->Entity;
        *point = hit->Position;
        *normal = hit->Normal;
        *fraction = hit->Fraction;
        return true;
    }

    static PhysicsWorld3D* BodyWorld(uint64_t id)
    {
        return FindLiveEntity(id) ? ScriptEngine::GetSceneContext()->GetPhysics3D() : nullptr;
    }

    static bool Body3D_Command(uint64_t id, int command, const glm::vec3* value)
    {
        auto* world = BodyWorld(id);
        return world && command >= 0 && command <= int(BodyCommand3D::Reset) &&
            world->CommandBody(id, BodyCommand3D(command), *value);
    }

    static bool Body3D_MoveKinematic(uint64_t id, const glm::vec3* target)
    {
        auto* world = BodyWorld(id);
        return world && world->MoveKinematic(id, *target);
    }

    static bool Body3D_Velocity(uint64_t id, glm::vec3* linear, glm::vec3* angular, int32_t* active)
    {
        auto* world = BodyWorld(id);
        bool awake = false;
        *linear = *angular = glm::vec3(0);
        const bool ok = world && world->BodyVelocity(id, *linear, *angular, awake);
        *active = awake;
        return ok;
    }

    static bool CharacterControllerComponent_SetMoveIntent(uint64_t id, const glm::vec3* direction, float speed)
    {
        const auto entity = FindLiveEntity(id);
        return entity && ScriptEngine::GetSceneContext()->SetCharacterMove(entity, *direction, speed);
    }

    static bool CharacterControllerComponent_SetFacingIntent(uint64_t id, const glm::vec3* direction)
    {
        const auto entity = FindLiveEntity(id);
        return entity && ScriptEngine::GetSceneContext()->SetCharacterFacing(entity, *direction);
    }

    static bool CharacterControllerComponent_SetRootMotion(uint64_t id, bool enabled)
    {
        const auto entity = FindLiveEntity(id);
        return entity && ScriptEngine::GetSceneContext()->SetCharacterRootMotion(entity, enabled);
    }

    static bool CharacterControllerComponent_TryGetRootMotion(uint64_t id, int32_t* enabled)
    {
        const auto entity = FindLiveEntity(id);
        Scene::CharacterMotion motion;
        const bool available = entity && ScriptEngine::GetSceneContext()->GetCharacterMotion(entity, motion);
        *enabled = motion.RootDriven ? 1 : 0;
        return available;
    }

    static bool CharacterControllerComponent_RequestTurn(uint64_t id, int32_t direction)
    {
        const auto entity = FindLiveEntity(id);
        return entity && ScriptEngine::GetSceneContext()->RequestCharacterTurn(entity, direction);
    }

    static bool CharacterControllerComponent_RequestJump(uint64_t id)
    {
        const auto entity = FindLiveEntity(id);
        return entity && ScriptEngine::GetSceneContext()->RequestCharacterJump(entity);
    }

    static bool CharacterControllerComponent_Teleport(uint64_t id, glm::vec3* feet, float yaw)
    {
        auto entity = FindLiveEntity(id);
        return entity && feet && ScriptEngine::GetSceneContext()->RequestCharacterTeleport(entity, *feet, yaw);
    }

    static bool CharacterControllerComponent_RequestRestart(uint64_t id)
    {
        const auto entity = FindLiveEntity(id);
        return entity && ScriptEngine::GetSceneContext()->RequestCharacterRestart(entity);
    }

    static bool CharacterControllerComponent_GetMotion(uint64_t id, glm::vec3* velocity, glm::vec3* facing,
                                                       int32_t* support, uint64_t* jumpTick, uint64_t* landTick)
    {
        const auto entity = FindLiveEntity(id);
        Scene::CharacterMotion motion;
        const bool available = entity && ScriptEngine::GetSceneContext()->GetCharacterMotion(entity, motion);
        *velocity = motion.Velocity;
        *facing = motion.Facing;
        *support = int32_t(motion.Ground);
        *jumpTick = motion.JumpTick;
        *landTick = motion.LandTick;
        return available;
    }

    static bool CharacterControllerComponent_GetDisplacements(uint64_t id,glm::vec3* requested,glm::vec3* actor,
                                                              glm::vec3* support,glm::vec3* external,glm::vec3* relative)
    {
        const auto entity=FindLiveEntity(id);
        Scene::CharacterMotion motion;
        const bool available=entity && ScriptEngine::GetSceneContext()->GetCharacterMotion(entity,motion);
        *requested=motion.RequestedPlanar;
        *actor=motion.ResolvedPlanar;
        *support=motion.SupportDisplacement;
        *external=motion.ExternalDisplacement;
        *relative=motion.SupportRelative;
        return available;
    }

    static void SpriteAnimationComponent_Control(uint64_t id,int action) {
        auto entity=CheckedSpriteEntity<SpriteAnimationComponent>(id);if(!entity)return;
        auto& a=entity.GetComponent<SpriteAnimationComponent>();
        if(a.ResolvedGraph) {
            if(action==2) {
                a.GraphInstance.Reset(a.ResolvedGraph->Definition,a.Playback,false);
                a.Resolved=a.ResolvedGraph->Clips.at(a.GraphInstance.Active);
            } else {
                a.GraphInstance.Running=action==1;
                a.Playback.Playing=action==1 && !a.Playback.Finished;
            }
            return;
        }
        if(action==0)a.Playback.Playing=false;
        else if(action==2)a.Playback.Reset();
        else if(action==1 && a.Resolved){if(a.Playback.Finished)a.Playback.Reset();a.Playback.Playing=true;
        } else
            throw std::runtime_error("Cannot resume an unassigned or broken animation");
    }
    static bool AudioSourceComponent_Play(uint64_t id) {
        auto entity = CheckedSpriteEntity<AudioSourceComponent>(id);
        return ScriptEngine::GetSceneContext()->PlayAudio(entity);
    }

    static void AudioSourceComponent_Stop(uint64_t id) {
        auto entity = CheckedSpriteEntity<AudioSourceComponent>(id);
        ScriptEngine::GetSceneContext()->StopAudio(entity);
    }

    static bool SpriteAnimationComponent_State(uint64_t id, bool finished) {
        auto entity = CheckedSpriteEntity<SpriteAnimationComponent>(id);
        const auto& animation = entity.GetComponent<SpriteAnimationComponent>();
        return finished ? animation.Playback.Finished
                        : (animation.ResolvedGraph ? animation.GraphInstance.Running : animation.Playback.Playing);
    }

    template <typename T> static bool HasNativeComponent(Entity entity) {
        return entity.HasComponent<T>();
    }

    static bool Entity_HasComponent(uint64_t entityID, StringInput componentType) {
        struct ComponentBinding {
            std::u16string_view Name;
            bool (*HasComponent)(Entity);
        };
        static constexpr ComponentBinding bindings[] = {
            {u"Hazel.TransformComponent", HasNativeComponent<TransformComponent>},
            {u"Hazel.Rigidbody2DComponent", HasNativeComponent<Rigidbody2DComponent>},
            {u"Hazel.TextComponent", HasNativeComponent<TextComponent>},
            {u"Hazel.CameraComponent", HasNativeComponent<CameraComponent>},
            {u"Hazel.SpriteRendererComponent", HasNativeComponent<SpriteRendererComponent>},
            {u"Hazel.MeshRendererComponent", HasNativeComponent<MeshRendererComponent>},
            {u"Hazel.Body3DComponent", HasNativeComponent<StaticCollider3DComponent>},
            {u"Hazel.CharacterControllerComponent", HasNativeComponent<CharacterControllerComponent>},
            {u"Hazel.SpriteAnimationComponent", HasNativeComponent<SpriteAnimationComponent>},
            {u"Hazel.AudioSourceComponent", HasNativeComponent<AudioSourceComponent>},
            {u"Hazel.UICanvasComponent", HasNativeComponent<UICanvasComponent>},
            {u"Hazel.UIRectComponent", HasNativeComponent<UIRectComponent>},
            {u"Hazel.UILayoutComponent", HasNativeComponent<UILayoutComponent>},
            {u"Hazel.UITextStyleComponent", HasNativeComponent<UITextStyleComponent>},
            {u"Hazel.UINineSliceComponent", HasNativeComponent<UINineSliceComponent>},
            {u"Hazel.UIButtonComponent", HasNativeComponent<UIButtonComponent>},
            {u"Hazel.UIRadioGroupComponent", HasNativeComponent<UIRadioGroupComponent>},
            {u"Hazel.UIProgressComponent", HasNativeComponent<UIProgressComponent>},
            {u"Hazel.UISliderComponent", HasNativeComponent<UISliderComponent>},
            {u"Hazel.UIScrollViewComponent", HasNativeComponent<UIScrollViewComponent>},
            {u"Hazel.UIAppearanceComponent", HasNativeComponent<UIAppearanceComponent>},
            {u"Hazel.UITextEntryComponent", HasNativeComponent<UITextEntryComponent>},
            {u"Hazel.UITabsComponent", HasNativeComponent<UITabsComponent>},
            {u"Hazel.UITabComponent", HasNativeComponent<UITabComponent>},
            {u"Hazel.UITooltipComponent", HasNativeComponent<UITooltipComponent>},
            {u"Hazel.UIDropdownComponent", HasNativeComponent<UIDropdownComponent>},
        };

        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::runtime_error("Component lookup needs a runtime scene");
        scene->CheckThread();
        auto entity = scene->GetEntityByUUID(entityID);
        if (!entity || !scene->IsEntityValid(entityID))
            throw std::runtime_error("Component lookup needs a live entity and type");

        const std::u16string_view name(componentType.Data ? componentType.Data : u"", componentType.Length);
        for (const auto& binding : bindings)
            if (binding.Name == name)
                return binding.HasComponent(entity);
        throw std::runtime_error("Component type has no native binding");
    }

    static uint64_t Entity_FindEntityByName(StringInput name) {
        uint64_t result = 0;
        try {
            const auto text = ManagedStrings::Read(name, 32768, 131072, "Entity name");
            auto* scene = ScriptEngine::GetSceneContext();
            if (!scene)
                throw std::runtime_error("Entity lookup needs a runtime scene");
            auto entity = scene->FindEntityByName(text);
            if (entity)
                result = entity.GetUUID();
        } catch (const std::exception& e) {
            throw ArgumentError("name", e.what());
        }
        return result;
    }

    static b2Body* CheckedBody(Entity entity) {
        auto* body=static_cast<b2Body*>(entity.GetComponent<Rigidbody2DComponent>().RuntimeBody);
        if (!body)
            throw std::runtime_error("Rigidbody physics is unavailable; operate on a started runtime entity");
        return body;
    }
    static void Rigidbody2DComponent_ApplyLinearImpulse(uint64_t entityID, glm::vec2* impulse, glm::vec2* point,
                                                        bool wake) {
        Scene* scene = ScriptEngine::GetSceneContext();
        HZ_CORE_ASSERT(scene);
        Entity entity = scene->GetEntityByUUID(entityID);
        HZ_CORE_ASSERT(entity);

        b2Body* body = CheckedBody(entity);
        body->ApplyLinearImpulse(b2Vec2(impulse->x, impulse->y), b2Vec2(point->x, point->y), wake);
    }

    static void Rigidbody2DComponent_ApplyLinearImpulseToCenter(uint64_t entityID, glm::vec2* impulse, bool wake) {
        Scene* scene = ScriptEngine::GetSceneContext();
        HZ_CORE_ASSERT(scene);
        Entity entity = scene->GetEntityByUUID(entityID);
        HZ_CORE_ASSERT(entity);

        b2Body* body = CheckedBody(entity);
        body->ApplyLinearImpulseToCenter(b2Vec2(impulse->x, impulse->y), wake);
    }

    static void Rigidbody2DComponent_GetLinearVelocity(uint64_t entityID, glm::vec2* outLinearVelocity) {
        Scene* scene = ScriptEngine::GetSceneContext();
        HZ_CORE_ASSERT(scene);
        Entity entity = scene->GetEntityByUUID(entityID);
        HZ_CORE_ASSERT(entity);

        b2Body* body = CheckedBody(entity);
        const b2Vec2& linearVelocity = body->GetLinearVelocity();
        *outLinearVelocity = glm::vec2(linearVelocity.x, linearVelocity.y);
    }

    static void Rigidbody2DComponent_SetLinearVelocity(uint64_t entityID, glm::vec2* velocity) {
        if (!std::isfinite(velocity->x) || !std::isfinite(velocity->y)) {
            HZ_CORE_ERROR("Linear velocity must be finite"); return;
        }
        auto entity = ScriptEngine::GetSceneContext()->GetEntityByUUID(entityID);
        HZ_CORE_ASSERT(entity);
        auto* body = CheckedBody(entity);
        body->SetLinearVelocity(b2Vec2(velocity->x, velocity->y));
    }
    static float CameraComponent_GetOrthographicSize(uint64_t entityID) {
        auto entity = ScriptEngine::GetSceneContext()->GetEntityByUUID(entityID);
        HZ_CORE_ASSERT(entity);
        return entity.GetComponent<CameraComponent>().Camera.GetOrthographicSize();
    }
    static void CameraComponent_SetOrthographicSize(uint64_t entityID, float size) {
        if (!std::isfinite(size) || size <= 0) { HZ_CORE_ERROR("Orthographic size must be positive and finite"); return; }
        auto entity = ScriptEngine::GetSceneContext()->GetEntityByUUID(entityID);
        HZ_CORE_ASSERT(entity);
        entity.GetComponent<CameraComponent>().Camera.SetOrthographicSize(size);
    }
    static bool CameraComponent_Activate(uint64_t entityID, float seconds)
    {
        auto* scene = ScriptEngine::GetSceneContext();
        return scene && scene->SwitchCamera(entityID, seconds);
    }
    static void CameraComponent_Flare(uint64_t entityID, float strength, bool soft)
    {
        auto entity = ScriptEngine::GetSceneContext()->GetEntityByUUID(entityID);
        if (!entity || !entity.HasComponent<CameraComponent>() || !(strength >= 0 && strength <= 1))
            throw std::invalid_argument("Set flare on a camera with a strength from zero to one");
        auto& lens = entity.GetComponent<CameraComponent>().LensEffects;
        lens.FlareStrength = strength;
        lens.Style = soft ? FlareStyle::Soft : FlareStyle::Classic;
    }
    static bool Input_CapturePointer(bool capture)
    {
        auto* session = ScriptEngine::GetRuntimeSession();
        return session && session->CaptureGameplayPointer(capture);
    }
    static float CameraComponent_GetAspectRatio(uint64_t entityID) {
        auto entity = ScriptEngine::GetSceneContext()->GetEntityByUUID(entityID);
        HZ_CORE_ASSERT(entity);
        return entity.GetComponent<CameraComponent>().Camera.GetAspectRatio();
    }

    static int32_t Rigidbody2DComponent_GetType(uint64_t entityID) {
        Scene* scene = ScriptEngine::GetSceneContext();
        HZ_CORE_ASSERT(scene);
        Entity entity = scene->GetEntityByUUID(entityID);
        HZ_CORE_ASSERT(entity);

        b2Body* body = CheckedBody(entity);
        return int32_t(Utils::Rigidbody2DTypeFromBox2DBody(body->GetType()));
    }

    static void Rigidbody2DComponent_SetType(uint64_t entityID, int32_t type) {
        Scene* scene = ScriptEngine::GetSceneContext();
        HZ_CORE_ASSERT(scene);
        Entity entity = scene->GetEntityByUUID(entityID);
        HZ_CORE_ASSERT(entity);

        auto& rb2d = entity.GetComponent<Rigidbody2DComponent>();
        b2Body* body = CheckedBody(entity);
        const auto bodyType = static_cast<Rigidbody2DComponent::BodyType>(type);
        if (bodyType != Rigidbody2DComponent::BodyType::Static && bodyType != Rigidbody2DComponent::BodyType::Dynamic &&
            bodyType != Rigidbody2DComponent::BodyType::Kinematic)
            throw ArgumentError("bodyType", "Select a valid Rigidbody2D BodyType");
        rb2d.Type=bodyType;
		body->SetType(Utils::Rigidbody2DTypeToBox2DBody(bodyType));
    }

    static Output TextComponent_GetText(uint64_t entityID) {
        Entity entity=CheckedSpriteEntity<TextComponent>(entityID);

		auto& tc = entity.GetComponent<TextComponent>();
                if (entity.HasComponent<UITextEntryComponent>())
                    return CopyOutput(ScriptEngine::GetSceneContext()->GetUITextEntry(entityID));
                return CopyOutput(tc.TextString);
    }

    static void TextComponent_SetText(uint64_t entityID, StringInput textString) {
        try {
            auto* scene=ScriptEngine::GetSceneContext();
            if (!scene)
                throw std::invalid_argument("Text needs a runtime scene");
            scene->CheckThread();
            auto entity=scene->GetEntityByUUID(entityID);
            if (!entity || !scene->IsEntityValid(entityID) || !entity.HasComponent<TextComponent>())
                throw std::invalid_argument("Text needs a live Text component");
            const auto text = ManagedStrings::Read(textString, 32768, 65536, "Text");
            scene->SetDisplayText(entityID,text);
        } catch (const std::exception& e) {
            throw ArgumentError("text", e.what());
        }
    }

    struct TextSpanWire {uint32_t Begin,End,Flags;int32_t Face;glm::vec4 Color;};
    static_assert(sizeof(TextSpanWire)==32,"Managed emphasis ABI");
    static void TextComponent_SetRichText(uint64_t entityID, StringInput source, const TextSpanWire* array,
                                          int32_t length) {
        try {
            const auto text = ManagedStrings::Read(source, 32768, 65536, "Display text");
            const auto map = Text::SourceMap::Analyze(text);
            const size_t count = length < 0 ? 0 : size_t(length);
            if (count > Text::MaxSpans)
                throw std::invalid_argument("Display emphasis exceeds 128 spans");
            std::vector<Text::Span> spans;spans.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                auto wire = array[i];
                if (wire.Flags & ~3u)
                    throw std::invalid_argument("Invalid emphasis flags");
                Text::Span s;
                s.Begin=map.Scalar(wire.Begin,Text::SourceUnit::UTF16);s.End=map.Scalar(wire.End,Text::SourceUnit::UTF16);
                if (wire.Flags & 1) {
                    if (wire.Face < 0 || wire.Face > 3)
                        throw std::invalid_argument("Invalid emphasis face");
                    s.Face = FontStyle(wire.Face);
                }
                if (wire.Flags & 2)
                    s.Color = wire.Color;
                spans.push_back(s);
            }
            auto* scene = ScriptEngine::GetSceneContext();
            if (!scene)
                throw std::invalid_argument("Display text needs a runtime scene");
            scene->SetDisplayText(entityID, text, spans);
        } catch (const std::exception& e) {
            throw ArgumentError("emphasis", e.what());
        }
    }
    static int TextComponent_GetEmphasisCount(uint64_t entityID) {
        return int(CheckedSpriteEntity<TextComponent>(entityID).GetComponent<TextComponent>().Spans.size());
    }
    static void TextComponent_GetEmphasis(uint64_t entityID, TextSpanWire* array, int32_t length) {
        try {const auto& c=CheckedSpriteEntity<TextComponent>(entityID).GetComponent<TextComponent>();
            if (length < 0 || size_t(length) != c.Spans.size() || c.Spans.size() > Text::MaxSpans)
                throw std::invalid_argument("Emphasis array length changed; retry");
            auto map=Text::SourceMap::Analyze(c.TextString);Text::NormalizeSpans(map,c.Spans);
            for (size_t i = 0; i < c.Spans.size(); ++i) {
                const auto& s = c.Spans[i];
                TextSpanWire wire{map.Offset(s.Begin, Text::SourceUnit::UTF16),
                                  map.Offset(s.End, Text::SourceUnit::UTF16),
                                  uint32_t((s.Face ? 1 : 0) | (s.Color ? 2 : 0)), s.Face ? int(*s.Face) : 0,
                                  s.Color.value_or(glm::vec4(1))};
                array[i] = wire;
            }
        } catch (const std::exception& e) {
            throw ArgumentError("emphasis", e.what());
        }
    }

    static Output TextComponent_GetFontFamily(uint64_t entityID) {
        return CopyOutput(
            CheckedSpriteEntity<TextComponent>(entityID).GetComponent<TextComponent>().Font.Family.generic_u8string());
    }
    static int TextComponent_GetFontStyle(uint64_t entityID) {
        return int(CheckedSpriteEntity<TextComponent>(entityID).GetComponent<TextComponent>().Font.Style);
    }
    static void TextComponent_SetFont(uint64_t entityID, StringInput family, int style) {
        auto entity = CheckedSpriteEntity<TextComponent>(entityID);
        try {
            if(style<0 || style>3)throw std::invalid_argument("Font style must be Regular, Bold, Italic or BoldItalic");
            const auto path = ManagedStrings::Read(family, 1024, 1024, "Font family");
            FontSelection selection{std::filesystem::u8path(path), FontStyle(style)};
            selection.Validate();
            auto* scene=ScriptEngine::GetSceneContext();scene->CheckThread();
            if (!selection.Family.empty()) {
                auto assets = scene->GetAssets();
                if (!assets)
                    throw std::invalid_argument("Family selection needs project assets");
                (void)Project::ResolveOwnedAsset(assets->Root(), selection.Family);
            }
            entity.GetComponent<TextComponent>().Font=std::move(selection);
        } catch (const std::exception& error) {
            throw ArgumentError("font", error.what());
        }
    }

    static void TextComponent_GetColor(uint64_t entityID, glm::vec4* color) {
        Entity entity=CheckedSpriteEntity<TextComponent>(entityID);

		auto& tc = entity.GetComponent<TextComponent>();
		*color = tc.Color;
    }

    static void TextComponent_SetColor(uint64_t entityID, glm::vec4* color) {
        Entity entity=CheckedSpriteEntity<TextComponent>(entityID);

		auto& tc = entity.GetComponent<TextComponent>();
                for (int i = 0; i < 4; i++)
                    if (!std::isfinite((*color)[i]))
                        throw ArgumentError("color", "Text color must be finite");
                tc.Color = *color;
    }

    static float TextComponent_GetKerning(uint64_t entityID) {
        Entity entity=CheckedSpriteEntity<TextComponent>(entityID);

		auto& tc = entity.GetComponent<TextComponent>();
		return tc.Kerning;
    }

    static void TextComponent_SetKerning(uint64_t entityID, float kerning) {
        Entity entity=CheckedSpriteEntity<TextComponent>(entityID);

		auto& tc = entity.GetComponent<TextComponent>();
                if (!std::isfinite(kerning))
                    throw ArgumentError("kerning", "Text spacing must be finite");
                tc.Kerning = kerning;
    }

    static float TextComponent_GetLineSpacing(uint64_t entityID) {
        Entity entity=CheckedSpriteEntity<TextComponent>(entityID);

		auto& tc = entity.GetComponent<TextComponent>();
		return tc.LineSpacing;
    }

    static void TextComponent_SetLineSpacing(uint64_t entityID, float lineSpacing) {
        Entity entity=CheckedSpriteEntity<TextComponent>(entityID);

		auto& tc = entity.GetComponent<TextComponent>();
                if (!std::isfinite(lineSpacing))
                    throw ArgumentError("lineSpacing", "Text spacing must be finite");
                tc.LineSpacing = lineSpacing;
    }

    static Scene& DaylightScene(bool requireClock) {
        auto* scene=ScriptEngine::GetSceneContext();
        if (!scene || !scene->Presentation().Daylight.Linked)
            throw std::logic_error("Daylight controls require a linked runtime scene");
        if (requireClock && scene->Presentation().Daylight.Manual)
            throw std::logic_error("Solar time requires local solar time mode");
        return *scene;
    }

    static double Scene_SolarTime(double value,bool write) {
        auto& scene=DaylightScene(true);
        if (write) {
            try { scene.SetSolarTime(value); }
            catch (const std::invalid_argument& error) { throw ArgumentError("value",error.what()); }
        }
        return scene.SolarTime();
    }

    static bool Scene_DaylightPaused(bool value,bool write) {
        auto& scene=DaylightScene(true);
        if (write) scene.SetDaylightPlaying(!value);
        return !scene.DaylightPlaying();
    }

    static float Scene_DaylightRate(float value,bool write) {
        auto& scene=DaylightScene(true);
        if (write) {
            try { scene.SetDaylightRate(value); }
            catch (const std::invalid_argument& error) { throw ArgumentError("value",error.what()); }
        }
        return scene.DaylightRate();
    }

    static float Scene_DaylightHaze(float value,bool write) {
        auto& scene=DaylightScene(false);
        if (write) {
            try { scene.SetDaylightHaze(value); }
            catch (const std::invalid_argument& error) { throw ArgumentError("value",error.what()); }
        }
        return scene.DaylightHaze();
    }

    static void Scene_LoadScene(StringInput path) {
        auto* session = ScriptEngine::GetRuntimeSession();
        try {
            if (!session || !session->RequestSceneLoad(std::filesystem::u8path(ManagedStrings::Read(
                                path, ManagedStrings::PathUnits, ManagedStrings::PathBytes, "Scene path"))))
                HZ_CORE_ERROR("Scene.LoadScene request rejected (no running project session or conflicting/invalid request)");
        } catch (const std::exception& error) { HZ_CORE_ERROR("Scene.LoadScene request: {}", error.what()); }
    }
    static RuntimeSession& UI_Session() {
        auto* s = ScriptEngine::GetRuntimeSession();
        if (!s)
            throw std::logic_error("UI bindings require an active session");
        return *s;
    }
    static void UI_Binding(int action,int* key,int* alternate,int* pad,int* shift,bool write) {
        if (action < 1 || action >= int(GameUI::UIAction::Count) || !GameUI::IsBindable(GameUI::UIAction(action)))
            throw std::invalid_argument("Invalid digital UI action");
        auto& session = UI_Session();
        auto b = session.GetUIBindings();
        if (write) {
            if (*shift < 0 || *shift > 2)
                throw std::invalid_argument("Invalid Shift match");
            b.Actions[size_t(action)] = {*key, *alternate, *pad, GameUI::ShiftMatch(*shift)};
            session.ApplyUIBindings(b);
        } else {
            auto x = b.Actions[size_t(action)];
            *key = x.Key;
            *alternate = x.Alternate;
            *pad = x.Pad;
            *shift = int(x.Shift);
        }
    }
    struct UIInputSettings {int PointerButton,Stick;float DeadZone,NeutralZone,RepeatDelay,RepeatInterval;};
    static_assert(sizeof(UIInputSettings) == 24);
    static void UI_InputSettings(UIInputSettings* value,bool write) {
        auto& session = UI_Session();
        auto b = session.GetUIBindings();
        if (write) {
            b.PointerButton = value->PointerButton;
            b.Stick = value->Stick;
            b.DeadZone = value->DeadZone;
            b.NeutralZone = value->NeutralZone;
            b.RepeatDelay = value->RepeatDelay;
            b.RepeatInterval = value->RepeatInterval;
            session.ApplyUIBindings(b);
        } else
            *value = {b.PointerButton, b.Stick, b.DeadZone, b.NeutralZone, b.RepeatDelay, b.RepeatInterval};
    }
    static float Runtime_AudioVolume(float value, bool write) {
        auto& session = UI_Session();
        if (write)
            session.SetAudioVolume(value);
        return session.GetAudioVolume();
    }

    static bool Runtime_SimulationPaused(bool value, bool write) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene) throw std::logic_error("Simulation pause requires a runtime scene");
        if (write) scene->SetSimulationPaused(value);
        return scene->SimulationPaused();
    }

    // Keep the wire layout independent of C++ bool and enum sizes.
    struct ViewOptions {
        uint32_t Scale, Samples, Reconstruction, Effects;
    };
    static bool Runtime_ViewOptions(ViewOptions* options, bool write) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene) throw std::logic_error("Rendering settings require a runtime scene");
        auto& live = scene->Presentation();
        if (write) {
            if (options->Reconstruction > 2 || (options->Effects & ~31u))
                throw std::invalid_argument("Invalid reconstruction or effect selection");
            auto next = live;
            next.RenderScalePercent = options->Scale;
            next.OpaqueSamples = options->Samples;
            next.Reconstruction = ReconstructionMode(options->Reconstruction);
            next.Shadows.Enabled = options->Effects & 1;
            next.AmbientOcclusion.Enabled = options->Effects & 2;
            next.ScreenReflections.Enabled = options->Effects & 4;
            next.Bloom.Enabled = options->Effects & 8;
            next.TemporalAA = options->Effects & 16;
            next.Validate();
            live = std::move(next);
        } else {
            *options = {live.RenderScalePercent, live.OpaqueSamples, uint32_t(live.Reconstruction),
                        (live.Shadows.Enabled ? 1u : 0u) | (live.AmbientOcclusion.Enabled ? 2u : 0u) |
                        (live.ScreenReflections.Enabled ? 4u : 0u) | (live.Bloom.Enabled ? 8u : 0u) |
                        (live.TemporalAA ? 16u : 0u)};
        }
        return RendererAPI::GetAPI() == RendererAPI::API::Metal;
    }

    static void Runtime_Exit() {
        UI_Session().RequestExit();
    }

    static void UI_ResetBindings() {
        UI_Session().ResetUIBindings();
    }

    static bool UI_Focus(uint64_t identity, uint64_t id) {
        auto* scene = ScriptEngine::GetSceneContext();
        return scene && scene->GetIdentity() == identity && scene->FocusUI(id);
    }

    static bool UI_Screen(uint64_t identity, uint64_t id, int operation) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene || scene->GetIdentity() != identity)
            return false;

        scene->CheckThread();
        if (operation == -1) {
            scene->RefreshUI();
            return scene->IsUIScreenOpen(id);
        }
        if (operation >= 0 && operation <= 3)
            return scene->RequestUIScreen(GameUI::ScreenOperation(operation), id);
        throw std::invalid_argument("Invalid UI screen operation");
    }

    struct UIEventOutput {
        uint64_t Screen, Source, Sequence, PreviousSelection, Selection, Owner, Gesture;
        Output Action, PreviousText, Text;
        int32_t Kind;
        float PreviousValue, Value, StartValue;
        uint8_t PreviousChecked, Checked, Interrupted;
    };
    static_assert(sizeof(UIEventOutput) == 128 && offsetof(UIEventOutput, Kind) == 104);

    static bool UI_ConsumeEvent(uint64_t identity, UIEventOutput* output) {
        const auto owner = ScriptEngine::GetExecutingEntity();
        if (!owner)
            throw std::invalid_argument(
                "Scoped UI events must be consumed from the declared owner's lifecycle callback");
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene || scene->GetIdentity() != identity)
            return false;

        auto entity = scene->GetEntityByUUID(owner);
        auto instance = ScriptEngine::GetEntityScriptInstance(owner);
        if (!entity || !entity.HasComponent<ScriptComponent>() || !instance ||
            instance->GetScriptClass() !=
                ScriptEngine::GetEntityClass(entity.GetComponent<ScriptComponent>().ClassName))
            return false;

        GameUI::Action event;
        if (!scene->ConsumeUIEvent(owner, event))
            return false;

        output->Screen = event.Screen;
        output->Source = event.Entity;
        output->Sequence = event.Sequence;
        output->Kind = int(event.Kind);
        output->PreviousChecked = event.PreviousChecked;
        output->Checked = event.Checked;
        output->PreviousSelection = event.PreviousSelection;
        output->Selection = event.Selection;
        output->Owner = event.Owner;
        output->PreviousValue = event.PreviousValue;
        output->Value = event.Value;
        output->StartValue = event.StartValue;
        output->Gesture = event.Gesture;
        output->Interrupted = event.Interrupted;
        output->Action = CopyOutput(event.Name);
        output->PreviousText = CopyOutput(event.PreviousText);
        output->Text = CopyOutput(event.TextValue);
        return true;
    }

    static void UI_Style(uint64_t id, bool write, StringInput asset, StringInput variant, bool enabled,
                         Output* actualAsset, Output* actualVariant, uint8_t* actualEnabled) {
        *actualAsset = *actualVariant = {};
        *actualEnabled = false;
        auto scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("Style requires a runtime scene");
        scene->CheckThread();
        if (write)
            scene->SetUIStyle(id,
                              {std::filesystem::u8path(ManagedStrings::Read(asset, 1024, 1024, "UI style asset")),
                               ManagedStrings::Read(variant, 1024, 128, "UI style variant")},
                              enabled);
        auto selection = scene->GetUIStyle(id);
        *actualAsset = CopyOutput(selection.Asset.generic_u8string());
        *actualVariant = CopyOutput(selection.Variant);
        *actualEnabled = scene->GetEntityByUUID(id).GetComponent<UIAppearanceComponent>().Styled;
    }
    static uint32_t UI_StyleOverrides(uint64_t id, uint32_t groups, bool enable) {
        auto scene = ScriptEngine::GetSceneContext();
        if (!scene || scene->IsStopping())
            throw std::invalid_argument("Overrides need a live runtime scene");
        scene->CheckThread();
        auto entity = scene->GetEntityByUUID(id);
        if (!entity || !scene->IsEntityValid(id) || !entity.HasComponent<UIAppearanceComponent>() ||
            (groups & ~UIStyleAll))
            throw std::invalid_argument("Invalid UI override target/groups");
        auto& c = entity.GetComponent<UIAppearanceComponent>();
        auto before = c.Overrides;
        if (enable) {
            c.Overrides |= groups;
            try {
                scene->RefreshUI();
            } catch (...) {
                c.Overrides = before;
                try {
                    scene->RefreshUI();
                } catch (...) {
                }
                throw;
            }
        }
        return c.Overrides;
    }
    static void UI_StyleReset(uint64_t id, uint32_t groups) {
        auto scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("Style requires a runtime scene");
        scene->ResetUIStyleOverrides(id, groups);
    }
    static Output UI_TextEntry(uint64_t id, bool write, StringInput value) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("Text Entry requires a runtime scene");
        if (write) {
            const auto text =
                ManagedStrings::Read(value, Text::EditBuffer::MaxBytes, Text::EditBuffer::MaxBytes, "Text entry");
            scene->SetUITextEntry(id, text);
        }
        return CopyOutput(scene->GetUITextEntry(id));
    }

    static bool UI_Checked(uint64_t id, bool write, bool value) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("Control requires a runtime scene");
        if (write)
            scene->SetUIChecked(id, value);
        return scene->IsUIChecked(id);
    }

    static uint64_t UI_Selection(uint64_t id, bool write, uint64_t value) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("Control requires a runtime scene");
        if (write)
            scene->SetUISelection(id, value);
        return scene->GetUISelection(id);
    }

    static float UI_Progress(uint64_t id, bool write, float value) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("Control requires a runtime scene");
        if (write)
            scene->SetUIProgress(id, value);
        return scene->GetUIProgress(id);
    }

    static uint64_t UI_PresentationReference(uint64_t id, int kind) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("UI reference requires a live scene");
        auto entity = scene->GetEntityByUUID(id);
        if (!entity || !scene->IsEntityValid(id))
            throw std::invalid_argument("UI source retired");
        if (kind == 0 && entity.HasComponent<UITabComponent>())
            return entity.GetComponent<UITabComponent>().Page;
        if (kind == 1 && entity.HasComponent<UITooltipComponent>())
            return entity.GetComponent<UITooltipComponent>().Body;
        throw std::invalid_argument("UI presentation component missing");
    }

    static bool UI_Dropdown(uint64_t id, int operation) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("Dropdown requires a live scene");
        if (operation < -1 || operation > 1)
            throw std::invalid_argument("Invalid Dropdown operation");
        return operation < 0 ? scene->IsUIDropdownOpen(id) : scene->RequestUIDropdown(id, operation != 0);
    }

    static void UI_ScrollInfo(uint64_t id, glm::vec2* offset, glm::vec2* range, glm::vec2* viewport,
                              glm::vec2* extent) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("ScrollView requires a scene");
        const auto geometry = scene->GetUIScroll(id);
        *offset = geometry.Offset;
        *range = geometry.Range;
        *viewport = geometry.Viewport.Size;
        *extent = geometry.Extent;
    }

    static void UI_ScrollTo(uint64_t id, glm::vec2* offset, bool normalized) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("ScrollView requires a scene");
        scene->ScrollUITo(id, *offset, normalized);
    }

    static bool UI_EnsureVisible(uint64_t id, uint64_t target, bool focus) {
        auto* scene = ScriptEngine::GetSceneContext();
        return scene && scene->EnsureUIVisible(id, target, focus);
    }

    static float UI_Slider(uint64_t id, bool write, float value) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("Control requires a runtime scene");
        if (write)
            scene->SetUISliderValue(id, value);
        return scene->GetUISliderValue(id);
    }

    static uint64_t UI_FocusScope(){auto* scene=ScriptEngine::GetSceneContext();return scene?scene->GetUIDiagnostics().Scope:0;}
    static bool UI_Cancel(uint64_t identity, uint64_t scope) {
        auto* scene = ScriptEngine::GetSceneContext();
        return scene && scene->GetIdentity() == identity && scene->ConsumeUICancel(scope);
    }

    static bool UI_IsPointerCaptured(){auto* scene=ScriptEngine::GetSceneContext();return scene&&scene->IsUICapturingPointer();}
    static bool UI_TextInputOwned(){auto scene=ScriptEngine::GetSceneContext();return scene&&scene->IsUITextInputOwned();}
    static bool UI_IsKeyDown(uint16_t key) {
        auto* session = ScriptEngine::GetRuntimeSession();
        return session && session->IsInputEnabled() && session->GetScene() &&
               !session->GetScene()->IsUITextInputOwned() && Input::IsKeyPressed(key);
    }
    static bool UI_Consume(uint64_t identity, uint64_t id, uint64_t* entity, Output* name) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            return false;
        scene->CheckThread();
        GameUI::Action action;
        if (scene->GetIdentity() != identity || !scene->ConsumeUIAction(id, action))
            return false;
        *entity = action.Entity;
        *name = CopyOutput(action.Name);
        return true;
    }

    static uint32_t UI_LayoutVersion(uint64_t id) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("UI requires a runtime scene");
        scene->CheckThread();
        auto e = scene->GetEntityByUUID(id);
        if (!e || !scene->IsEntityValid(id) || !e.HasComponent<UIRectComponent>())
            throw std::invalid_argument("Sizing needs a live UI Rect");
        return GameUI::RectLayout::SchemaVersion;
    }
    static void UI_GetSizing(uint64_t id,int axis,int* mode,float* size,float* minimum,int* hasMaximum,float* maximum) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("UI requires a runtime scene");
        scene->CheckThread();
        auto e = scene->GetEntityByUUID(id);
        if (!e || !scene->IsEntityValid(id) || !e.HasComponent<UIRectComponent>() || axis < 0 || axis > 1)
            throw std::invalid_argument("Sizing needs a live UI Rect and valid axis");
        const auto& r = e.GetComponent<UIRectComponent>();
        *mode = int(axis ? r.HeightMode : r.WidthMode);
        *size = r.FixedSize[axis];
        *minimum = r.MinimumSize[axis];
        *hasMaximum = r.HasMaximum[axis] ? 1 : 0;
        *maximum = r.MaximumSize[axis];
    }
    static void UI_SetSizing(uint64_t id,int axis,int mode,float size,float minimum,int hasMaximum,float maximum) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("UI requires a runtime scene");
        if (axis < 0 || axis > 1 || hasMaximum < 0 || hasMaximum > 1)
            throw std::invalid_argument("Invalid sizing axis/maximum flag");
        scene->SetUISizing(id, GameUI::Axis(axis), GameUI::SizeMode(mode), size, minimum,
                           hasMaximum ? std::optional<float>(maximum) : std::optional<float>{});
    }
    static void UI_TextOverflow(uint64_t id,int* mode,uint32_t* lines,bool write) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene || scene->IsStopping())
            throw std::invalid_argument("Text overflow requires a runtime scene");
        scene->CheckThread();
        auto e = scene->GetEntityByUUID(id);
        if (!e || !scene->IsEntityValid(id) || !e.HasComponent<UITextStyleComponent>())
            throw std::invalid_argument("Text overflow needs a live UI Text Style");
        auto& style = e.GetComponent<UITextStyleComponent>();
        if (write) {
            if (*mode < 0 || *mode > 1 || *lines > 4096)
                throw std::invalid_argument("Overflow must be Clip/Ellipsis; MaxLines must be 0 to 4096");
            style.Overflow = Text::Overflow(*mode);
            style.MaxLines = *lines;
        } else {
            *mode = int(style.Overflow);
            *lines = style.MaxLines;
        }
    }
    // Blittable wire values: int flags, never native bool or retained managed references.
    struct UILayoutWire { int Kind,Direction,Main,Cross,LineAlign;float Gap,LineGap;glm::vec2 GridGap; };
    struct UITrackWire { int Mode;float Value,Minimum,Maximum;int HasMaximum; };
    static_assert(sizeof(UILayoutWire)==36 && sizeof(UITrackWire)==20,"Managed UI layout ABI");
    static Entity UI_LayoutEntity(uint64_t id) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("UI requires a runtime scene");
        scene->CheckThread();
        auto e = scene->GetEntityByUUID(id);
        if (!e || !scene->IsEntityValid(id) || !e.HasComponent<UILayoutComponent>())
            throw std::invalid_argument("Container needs a live UI Layout");
        return e;
    }
    static void UI_GetLayout(uint64_t id,UILayoutWire* result) {
        auto& v = UI_LayoutEntity(id).GetComponent<UILayoutComponent>();
        *result = {int(v.Kind), int(v.Direction), int(v.Main), int(v.Cross), int(v.LineAlign),
                   v.Gap,       v.LineGap,        v.GridGap};
    }
    static int UI_TrackCount(uint64_t id,bool rows) {
        auto& layout = UI_LayoutEntity(id).GetComponent<UILayoutComponent>();
        return int(rows ? layout.Rows.size() : layout.Columns.size());
    }
    static void UI_GetTrack(uint64_t id,bool rows,int index,UITrackWire* result) {
        auto& v = UI_LayoutEntity(id).GetComponent<UILayoutComponent>();
        auto& tracks = rows ? v.Rows : v.Columns;
        if (index < 0 || size_t(index) >= tracks.size())
            throw std::invalid_argument("Track index out of range");
        auto& t = tracks[index];
        *result = {int(t.Mode), t.Value, t.Minimum, t.Maximum, t.HasMaximum ? 1 : 0};
    }
    static void UI_SetLayout(uint64_t id, UILayoutWire* wire, const UITrackWire* columns, int32_t columnCount,
                             const UITrackWire* rows, int32_t rowCount) {
        auto e = UI_LayoutEntity(id);
        auto next = e.GetComponent<UILayoutComponent>();
        auto& v = *wire;
        next.Kind = GameUI::ContainerKind(v.Kind);
        next.Direction = GameUI::Axis(v.Direction);
        next.Main = GameUI::Align(v.Main);
        next.Cross = GameUI::Align(v.Cross);
        next.LineAlign = GameUI::Align(v.LineAlign);
        next.Gap = v.Gap;
        next.LineGap = v.LineGap;
        next.GridGap = v.GridGap;
        auto read = [](const UITrackWire* array, int32_t count, std::vector<GameUI::Track>& tracks) {
            if (count < 0)
                return;
            if (!count || count > 64)
                throw std::invalid_argument("Grid needs 1..64 tracks");
            tracks.clear();
            tracks.reserve(count);
            for (int32_t i = 0; i < count; ++i) {
                const auto& t = array[i];
                if (t.HasMaximum < 0 || t.HasMaximum > 1)
                    throw std::invalid_argument("Invalid track maximum flag");
                tracks.push_back({GameUI::TrackMode(t.Mode), t.Value, t.Minimum, t.Maximum, t.HasMaximum != 0});
            }
        };
        read(columns, columnCount, next.Columns);
        read(rows, rowCount, next.Rows);
        ScriptEngine::GetSceneContext()->SetUILayout(id, next);
    }
    static void UI_GetCell(uint64_t id,int* row,int* column,int* rowSpan,int* columnSpan) {
        auto e = CheckedSpriteEntity<UIRectComponent>(id);
        auto& r = e.GetComponent<UIRectComponent>();
        *row = r.GridRow;
        *column = r.GridColumn;
        *rowSpan = int(r.RowSpan);
        *columnSpan = int(r.ColumnSpan);
    }
    static void UI_SetCell(uint64_t id,int row,int column,int rowSpan,int columnSpan) {
        if (rowSpan < 1 || columnSpan < 1)
            throw std::invalid_argument("Cell spans must be positive");
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("UI requires a runtime scene");
        scene->SetUIGridCell(id, row, column, unsigned(rowSpan), unsigned(columnSpan));
    }
    static void UI_GetImageFit(uint64_t id,int* fit,glm::vec2* alignment) {
        auto e = CheckedSpriteEntity<UIRectComponent>(id);
        auto& r = e.GetComponent<UIRectComponent>();
        *fit = int(r.Fit);
        *alignment = r.ImageAlignment;
    }
    static void UI_SetImageFit(uint64_t id,int fit,glm::vec2* alignment) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::invalid_argument("UI requires a runtime scene");
        scene->SetUIImageFit(id, GameUI::ImageFit(fit), *alignment);
    }
    static bool* UI_Value(uint64_t id,int property) {
        auto* scene=ScriptEngine::GetSceneContext();auto e=scene?scene->GetEntityByUUID(id):Entity{};
        if(!e||!scene->IsEntityValid(id))return nullptr;
        if(property==3&&e.HasComponent<UIButtonComponent>())return &e.GetComponent<UIButtonComponent>().Interactable;
        if((property==4||property==5)&&e.HasComponent<UIRectComponent>()) {
            auto& r=e.GetComponent<UIRectComponent>();return property==4?&r.Visible:&r.Enabled;
        }
        if(e.HasComponent<UICanvasComponent>()) {
            auto& c = e.GetComponent<UICanvasComponent>();
            if (property == 0)
                return &c.Visible;
            if (property == 1)
                return &c.Enabled;
            if (property == 2)
                return &c.Modal;
        }
        if(e.HasComponent<UIRectComponent>()) {
            auto& c=e.GetComponent<UIRectComponent>();if(property==0)return &c.Visible;if(property==1)return &c.Enabled;
        }
        return nullptr;
    }
    static bool UI_GetValue(uint64_t id,int property) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::runtime_error("UI requires a runtime scene");
        scene->CheckThread();
        auto* value = UI_Value(id, property);
        if (!value)
            throw std::runtime_error("UI property needs a live UI component");
        return *value;
    }
    static void UI_SetValue(uint64_t id,int property,bool value) {
        auto* scene = ScriptEngine::GetSceneContext();
        if (!scene)
            throw std::runtime_error("UI requires a runtime scene");
        scene->CheckThread();
        auto* target = UI_Value(id, property);
        if (!target)
            throw std::runtime_error("UI property needs a live UI component");
        if (*target != value) {
            const bool before = *target;
            *target = value;
            try {
                for (auto child : scene->GetSubtree(scene->GetEntityByUUID(id)))
                    scene->RetireUI(child);
                scene->RefreshUI();
            } catch (...) {
                *target = before;
                // Restore authored state, but never resurrect retired input.
                // An invalid host surface stays fail-closed until repaired.
                try {
                    scene->RefreshUI();
                } catch (...) {
                }
                throw;
            }
        }
    }
    static bool Input_IsGameplayEnabled()
    {
        auto* session = ScriptEngine::GetRuntimeSession();
        return Application::TryGet() && Input::IsFocused() && (!session || session->IsGameplayInputEnabled());
    }

    static bool Input_GetPrimaryCameraPlanarBasis(glm::vec3* forward, glm::vec3* right)
    {
        *forward = {0, 0, -1};
        *right = {1, 0, 0};
        auto* scene = ScriptEngine::GetSceneContext();
        auto camera = scene ? scene->GetActiveCameraEntity() : Entity{};
        if (!camera) return false;
        const auto world = scene->GetWorldTransform(camera);
        const glm::vec3 projected(-world[2].x, 0, -world[2].z);
        const float length = glm::length(projected);
        if (!std::isfinite(length) || length < 1e-5f) return false;
        *forward = projected / length;
        *right = glm::cross(*forward, glm::vec3(0, 1, 0));
        return true;
    }

    static bool Input_WasKeyPressed(uint16_t key) {
        auto* session = ScriptEngine::GetRuntimeSession();
        return session && session->WasGameplayKeyPressed(key);
    }

    static bool Input_IsKeyDown(uint16_t keycode) {
        auto* session = ScriptEngine::GetRuntimeSession();
        return (!session || session->IsGameplayInputEnabled()) && Input::IsKeyPressed(keycode);
    }
    static bool Input_IsMouseButtonDown(uint16_t button) {
        auto* session = ScriptEngine::GetRuntimeSession();
        return session && session->IsGameplayMouseEnabled() && Input::IsMouseButtonPressed(button);
    }
    static bool Input_GetMousePosition(glm::vec2* position) {
        auto* session = ScriptEngine::GetRuntimeSession();
        const bool enabled = session && session->IsGameplayMouseEnabled();
        *position = enabled ? Input::GetMousePosition() : glm::vec2{};
        return enabled;
    }
    static bool Input_GetMouseWorldPosition(glm::vec2* position) {
        auto* session = ScriptEngine::GetRuntimeSession();
        *position = {};
        return session && session->GetMouseWorldPosition(*position);
    }

    void ScriptGlue::RegisterFunctions(Coral::ManagedAssembly& core) {
        RegisterHierarchyFunctions(core);
        ScriptBindings::Register<ManagedStrings::ReleaseBuffer>(core, "s_ReleaseBuffer");
#define HZ_ADD_INTERNAL_CALL(Name) ScriptBindings::Register<Name>(core, "s_" #Name)
        HZ_ADD_INTERNAL_CALL(UI_IsKeyDown);
        HZ_ADD_INTERNAL_CALL(UI_Binding);
        HZ_ADD_INTERNAL_CALL(UI_InputSettings);
        HZ_ADD_INTERNAL_CALL(UI_ResetBindings);
        HZ_ADD_INTERNAL_CALL(Runtime_AudioVolume);
        HZ_ADD_INTERNAL_CALL(Runtime_SimulationPaused);
        HZ_ADD_INTERNAL_CALL(Runtime_ViewOptions);
        HZ_ADD_INTERNAL_CALL(Runtime_Exit);
        HZ_ADD_INTERNAL_CALL(UI_Focus);
        HZ_ADD_INTERNAL_CALL(UI_Screen);
        HZ_ADD_INTERNAL_CALL(UI_ConsumeEvent);
        HZ_ADD_INTERNAL_CALL(UI_Style);
        HZ_ADD_INTERNAL_CALL(UI_StyleReset);
        HZ_ADD_INTERNAL_CALL(UI_StyleOverrides);
        HZ_ADD_INTERNAL_CALL(UI_TextEntry);
        HZ_ADD_INTERNAL_CALL(UI_TextInputOwned);
        HZ_ADD_INTERNAL_CALL(UI_Checked);
        HZ_ADD_INTERNAL_CALL(UI_Selection);
        HZ_ADD_INTERNAL_CALL(UI_Progress);
        HZ_ADD_INTERNAL_CALL(UI_Slider);
        HZ_ADD_INTERNAL_CALL(UI_Dropdown);
        HZ_ADD_INTERNAL_CALL(UI_PresentationReference);
        HZ_ADD_INTERNAL_CALL(UI_ScrollInfo);HZ_ADD_INTERNAL_CALL(UI_ScrollTo);HZ_ADD_INTERNAL_CALL(UI_EnsureVisible);
        HZ_ADD_INTERNAL_CALL(UI_FocusScope);
        HZ_ADD_INTERNAL_CALL(UI_Cancel);
        HZ_ADD_INTERNAL_CALL(UI_IsPointerCaptured);
        HZ_ADD_INTERNAL_CALL(UI_Consume);
        HZ_ADD_INTERNAL_CALL(UI_GetValue);
        HZ_ADD_INTERNAL_CALL(UI_SetValue);
        HZ_ADD_INTERNAL_CALL(UI_LayoutVersion);
        HZ_ADD_INTERNAL_CALL(UI_GetImageFit);
        HZ_ADD_INTERNAL_CALL(UI_SetImageFit);
        HZ_ADD_INTERNAL_CALL(UI_GetLayout);
        HZ_ADD_INTERNAL_CALL(UI_TrackCount);
        HZ_ADD_INTERNAL_CALL(UI_GetTrack);
        HZ_ADD_INTERNAL_CALL(UI_SetLayout);
        HZ_ADD_INTERNAL_CALL(UI_GetCell);
        HZ_ADD_INTERNAL_CALL(UI_SetCell);

        HZ_ADD_INTERNAL_CALL(UI_TextOverflow);
        HZ_ADD_INTERNAL_CALL(UI_GetSizing);
        HZ_ADD_INTERNAL_CALL(UI_SetSizing);
        HZ_ADD_INTERNAL_CALL(SpriteRendererComponent_SetSprite);
        HZ_ADD_INTERNAL_CALL(AudioSourceComponent_Play);
        HZ_ADD_INTERNAL_CALL(AudioSourceComponent_Stop);
        HZ_ADD_INTERNAL_CALL(MeshRendererComponent_SetModelReach);
        HZ_ADD_INTERNAL_CALL(Entity_BindJointAttachment);
        HZ_ADD_INTERNAL_CALL(Entity_GetJointAttachmentPosition);
        HZ_ADD_INTERNAL_CALL(MeshRendererComponent_SetAnimationFloat);
        HZ_ADD_INTERNAL_CALL(MeshRendererComponent_SetAnimationParameter);
        HZ_ADD_INTERNAL_CALL(Body3D_Command);
        HZ_ADD_INTERNAL_CALL(Body3D_MoveKinematic);
        HZ_ADD_INTERNAL_CALL(Body3D_Velocity);
        HZ_ADD_INTERNAL_CALL(Physics3D_Layer);
        HZ_ADD_INTERNAL_CALL(Physics3D_Cast);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_SetMoveIntent);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_SetFacingIntent);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_RequestJump);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_SetRootMotion);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_TryGetRootMotion);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_RequestTurn);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_Teleport);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_RequestRestart);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_GetMotion);
        HZ_ADD_INTERNAL_CALL(CharacterControllerComponent_GetDisplacements);
        HZ_ADD_INTERNAL_CALL(Input_IsGameplayEnabled);
        HZ_ADD_INTERNAL_CALL(Input_WasKeyPressed);
        HZ_ADD_INTERNAL_CALL(Input_GetPrimaryCameraPlanarBasis);
        HZ_ADD_INTERNAL_CALL(SpriteAnimationComponent_Play);
        HZ_ADD_INTERNAL_CALL(SpriteAnimationComponent_SetGraphBool);
        HZ_ADD_INTERNAL_CALL(SpriteAnimationComponent_Control);
        HZ_ADD_INTERNAL_CALL(SpriteAnimationComponent_State);
		HZ_ADD_INTERNAL_CALL(SaveData_IsPersistent);
        HZ_ADD_INTERNAL_CALL(SaveData_Read);
        HZ_ADD_INTERNAL_CALL(SaveData_Write);

        HZ_ADD_INTERNAL_CALL(Entity_HasComponent);
        HZ_ADD_INTERNAL_CALL(Entity_GetSceneIdentity);
        HZ_ADD_INTERNAL_CALL(Entity_IsValid);
        HZ_ADD_INTERNAL_CALL(Entity_Destroy);
        HZ_ADD_INTERNAL_CALL(Entity_Instantiate);
        HZ_ADD_INTERNAL_CALL(Entity_FindEntityByName);

		HZ_ADD_INTERNAL_CALL(Rigidbody2DComponent_ApplyLinearImpulse);
		HZ_ADD_INTERNAL_CALL(Rigidbody2DComponent_ApplyLinearImpulseToCenter);
		HZ_ADD_INTERNAL_CALL(Rigidbody2DComponent_GetLinearVelocity);
        HZ_ADD_INTERNAL_CALL(Rigidbody2DComponent_SetLinearVelocity);
        HZ_ADD_INTERNAL_CALL(CameraComponent_GetOrthographicSize);
        HZ_ADD_INTERNAL_CALL(CameraComponent_SetOrthographicSize);
        HZ_ADD_INTERNAL_CALL(CameraComponent_GetAspectRatio);
        HZ_ADD_INTERNAL_CALL(CameraComponent_Activate);
        HZ_ADD_INTERNAL_CALL(CameraComponent_Flare);
        HZ_ADD_INTERNAL_CALL(Input_CapturePointer);
		HZ_ADD_INTERNAL_CALL(Rigidbody2DComponent_GetType);
		HZ_ADD_INTERNAL_CALL(Rigidbody2DComponent_SetType);

		HZ_ADD_INTERNAL_CALL(TextComponent_GetText);
        HZ_ADD_INTERNAL_CALL(TextComponent_SetRichText);
        HZ_ADD_INTERNAL_CALL(TextComponent_GetEmphasisCount);
        HZ_ADD_INTERNAL_CALL(TextComponent_GetEmphasis);
        HZ_ADD_INTERNAL_CALL(TextComponent_GetFontFamily);
        HZ_ADD_INTERNAL_CALL(TextComponent_GetFontStyle);
        HZ_ADD_INTERNAL_CALL(TextComponent_SetFont);
		HZ_ADD_INTERNAL_CALL(TextComponent_SetText);
		HZ_ADD_INTERNAL_CALL(TextComponent_GetColor);
		HZ_ADD_INTERNAL_CALL(TextComponent_SetColor);
		HZ_ADD_INTERNAL_CALL(TextComponent_GetKerning);
		HZ_ADD_INTERNAL_CALL(TextComponent_SetKerning);
		HZ_ADD_INTERNAL_CALL(TextComponent_GetLineSpacing);
		HZ_ADD_INTERNAL_CALL(TextComponent_SetLineSpacing);

		HZ_ADD_INTERNAL_CALL(Input_IsKeyDown);
        HZ_ADD_INTERNAL_CALL(Input_IsMouseButtonDown);
        HZ_ADD_INTERNAL_CALL(Input_GetMousePosition);
        HZ_ADD_INTERNAL_CALL(Input_GetMouseWorldPosition);
        HZ_ADD_INTERNAL_CALL(Scene_SolarTime);
        HZ_ADD_INTERNAL_CALL(Scene_DaylightPaused);
        HZ_ADD_INTERNAL_CALL(Scene_DaylightRate);
        HZ_ADD_INTERNAL_CALL(Scene_DaylightHaze);
        HZ_ADD_INTERNAL_CALL(Scene_LoadScene);
#undef HZ_ADD_INTERNAL_CALL
        core.UploadInternalCalls();
    }
}
