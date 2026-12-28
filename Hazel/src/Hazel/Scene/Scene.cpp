// Modified in this fork from TheCherno/Hazel 1feb705.
#include "hzpch.h"
#include "Hazel/Renderer/Scene/PathTrace.h"
#include "Hazel/Core/FileSystem.h"
#include "Scene.h"
#include "AuthoredEntityReferences.h"
#include "Entity.h"
#include "Hazel/Audio/AudioPlayback.h"
#include "Hazel/Assets/ImportedAssetAudit.h"
#include "Hazel/Core/Application.h"
#include "Hazel/Core/OperationProgress.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Renderer/RendererAPI.h"
#include "Hazel/UI/RuntimeUI.h"
#include "Hazel/UI/RuntimeUIConfig.h"
#include "RuntimeSession.h"
#include "RuntimeReadiness.h"
#include "SceneSerializer.h"

#include "Components.h"
#include "ScriptableEntity.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Renderer/Drawing/Renderer2D.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Physics/Physics2D.h"

#include <glm/glm.hpp>

#include "Entity.h"

// Box2D
#include "box2d/b2_world.h"
#include "box2d/b2_body.h"
#include "box2d/b2_fixture.h"
#include "box2d/b2_polygon_shape.h"
#include "box2d/b2_circle_shape.h"
#include <type_traits>
#include <stdexcept>
#include <cmath>

namespace Hazel {

	Scene::Scene()
	{
        m_UI=CreateScope<RuntimeUI>(*this);
	}

	Scene::~Scene()
	{
		if (m_IsRunning) OnRuntimeStop();
		std::vector<Entity> natives; for(auto id:OrderedForCleanup()){auto it=m_EntityMap.find(id);if(it!=m_EntityMap.end() && m_Registry.has<NativeScriptComponent>(it->second))natives.emplace_back(it->second,this);}
        for(auto entity:natives)if(entity)DestroyNativeScript(entity);
        CancelPendingLifecycle(); // Cleanup callbacks may retire gameplay-owned instances.
        m_Audio.reset();
        m_IsRunning = false;
        m_SkeletalInstances.clear();
        m_JointAttachments.clear();
        m_SkeletalClocks.clear();
        ClearAnimationMarkers();
        StopPhysics3D();
		OnPhysics2DStop();
	}

	// Runtime observations never become ownership in a copied editor scene.
	template<typename T> static T CopyForScene(const T& source)
	{
		T copy = source;
		if constexpr (std::is_same_v<T, Rigidbody2DComponent>) copy.RuntimeBody = nullptr;
		if constexpr (std::is_same_v<T, BoxCollider2DComponent> || std::is_same_v<T, CircleCollider2DComponent>) copy.RuntimeFixture = nullptr;
		if constexpr (std::is_same_v<T, NativeScriptComponent>) copy.Instance.reset();
        if constexpr (std::is_same_v<T, SpriteRendererComponent>) {copy.Resolved={};copy.PreparedEpoch=0;copy.PreparedSource=std::monostate{};}
        if constexpr (std::is_same_v<T, SpriteAnimationComponent>) copy.ResetRuntime();
        if constexpr (std::is_same_v<T, TextComponent>) {copy.ResolvedFont.reset();copy.ResolvedFaces={};copy.FacesOwner.reset();copy.FacesEpoch=0;copy.LayoutCache.reset();copy.FontOwner.reset();copy.FontEpoch=0;copy.ResolvedSelection={};}
		return copy;
	}

	template<typename... Component>
	static void CopyComponent(entt::registry& dst, entt::registry& src, const std::unordered_map<UUID, entt::entity>& enttMap)
	{
		([&]()
		{
			auto view = src.view<Component>();
			for (auto srcEntity : view)
			{
				entt::entity dstEntity = enttMap.at(src.get<IDComponent>(srcEntity).ID);

				auto& srcComponent = src.get<Component>(srcEntity);
				dst.emplace_or_replace<Component>(dstEntity, CopyForScene(srcComponent));
			}
		}(), ...);
	}

	template<typename... Component>
	static void CopyComponent(ComponentGroup<Component...>, entt::registry& dst, entt::registry& src, const std::unordered_map<UUID, entt::entity>& enttMap)
	{
		CopyComponent<Component...>(dst, src, enttMap);
	}

	template<typename... Component>
	static void CopyComponentIfExists(Entity dst, Entity src)
	{
		([&]()
		{
			if (src.HasComponent<Component>())
				dst.AddOrReplaceComponent<Component>(CopyForScene(src.GetComponent<Component>()));
		}(), ...);
	}

	template<typename... Component>
	static void CopyComponentIfExists(ComponentGroup<Component...>, Entity dst, Entity src)
	{
		CopyComponentIfExists<Component...>(dst, src);
	}

	Ref<Scene> Scene::Copy(Ref<Scene> other)
	{
		Ref<Scene> newScene = CreateRef<Scene>();
        newScene->m_Assets=other->m_Assets;

		newScene->m_ViewportWidth = other->m_ViewportWidth;
        newScene->m_Name = other->m_Name;
        newScene->m_Presentation = other->m_Presentation;
		newScene->m_ViewportHeight = other->m_ViewportHeight;

		auto& srcSceneRegistry = other->m_Registry;
		auto& dstSceneRegistry = newScene->m_Registry;
		std::unordered_map<UUID, entt::entity> enttMap;

		// Create entities in new scene
		auto idView = srcSceneRegistry.view<IDComponent>();
		for (auto e : idView)
		{
			UUID uuid = srcSceneRegistry.get<IDComponent>(e).ID;
			const auto& name = srcSceneRegistry.get<TagComponent>(e).Tag;
			Entity newEntity = newScene->CreateEntityWithUUID(uuid, name);
			enttMap[uuid] = (entt::entity)newEntity;
		}

		// Copy components (except IDComponent and TagComponent)
		CopyComponent(AllComponents{}, dstSceneRegistry, srcSceneRegistry, enttMap);
		newScene->m_ScriptFields = other->m_ScriptFields;
        newScene->m_Relationships=other->m_Relationships;
        newScene->RebuildChildren();newScene->ValidateHierarchy();

		return newScene;
	}

    Ref<Scene> Scene::CopyForAuthoring(const Ref<Scene> &source)
    {
        source->CheckThread();
        if (source->IsRunning() || source->IsSimulating() || source->IsStopping())
            throw std::runtime_error("Stop runtime before staging authoring changes");
        auto copy = CreateRef<Scene>();
        copy->m_Assets = source->m_Assets;
        copy->m_Name = source->m_Name;
        copy->m_Presentation = source->m_Presentation;
        copy->m_ViewportWidth = source->m_ViewportWidth;
        copy->m_ViewportHeight = source->m_ViewportHeight;
        if (source->m_Registry.size())
            copy->m_Registry.assign(source->m_Registry.data(),
                                    source->m_Registry.data() + source->m_Registry.size());
        copy->m_EntityMap = source->m_EntityMap;
        for (const auto &[id, h] : copy->m_EntityMap)
        {
            copy->m_Registry.emplace<IDComponent>(h, id);
            copy->m_Registry.emplace<TagComponent>(h, source->m_Registry.get<TagComponent>(h));
        }
        CopyComponent(AllComponents{}, copy->m_Registry, source->m_Registry, copy->m_EntityMap);
        copy->m_Relationships = source->m_Relationships;
        copy->m_Children = source->m_Children;
        copy->m_ScriptFields = source->m_ScriptFields;
        copy->m_AuthoringLifetimes = source->m_AuthoringLifetimes;
        copy->m_AuthoringComponentVersions = source->m_AuthoringComponentVersions;
        copy->m_AuthoringStructureVersions = source->m_AuthoringStructureVersions;
        copy->m_NextAuthoringStructureVersion = source->m_NextAuthoringStructureVersion;
        return copy;
    }
    template <class... T>
    static void PatchComponents(ComponentGroup<T...>, Scene &target, const Ref<Scene> &decoded,
                                Entity to, Entity from)
    {
        SceneSerializer a(Ref<Scene>(&target, [](Scene *) {})), b(decoded);
        (
            [&] {
                if constexpr (!std::is_same_v<T, NativeScriptComponent>)
                {
                    if (a.CaptureAuthoredState(to, &typeid(T)) ==
                        b.CaptureAuthoredState(from, &typeid(T)))
                        return;
                    if (to.HasComponent<T>())
                        to.RemoveComponent<T>();
                    if (from.HasComponent<T>())
                        to.AddComponent<T>(CopyForScene(from.GetComponent<T>()));
                }
            }(),
            ...);
    }
    static void KeepGenerated(SpriteSource &next, const SpriteSource &current)
    {
        if (auto generated = std::get_if<TextureSpriteSource>(&current);
            generated && generated->Texture.empty() && generated->Resource)
        {
            if (std::holds_alternative<std::monostate>(next))
                next = current;
            else if (auto texture = std::get_if<TextureSpriteSource>(&next);
                     texture && texture->Texture.empty())
                texture->Resource = generated->Resource;
        }
    }
    void Scene::PatchAuthoring(const Ref<Scene> &decoded, const std::vector<uint64_t> &affected)
    {
        CheckThread();
        // Work on a disposable staging scene. Decoded relationships are already
        // validated; install them before physics-placement component callbacks.
        auto graph = decoded->m_Relationships;
        for (auto id : affected)
            if (!decoded->IsEntityValid(id) && IsEntityValid(id))
            {
                auto h = m_EntityMap.at(id);
                m_Registry.destroy(h);
                m_EntityMap.erase(id);
                m_ScriptFields.erase(id);
                m_AuthoringLifetimes.erase(id);
                m_AuthoringComponentVersions.erase(id);
                m_AuthoringStructureVersions.erase(id);
                ++m_NextAuthoringStructureVersion;
            }
        for (auto id : affected)
            if (decoded->IsEntityValid(id) && !IsEntityValid(id))
                CreateEntityWithUUID(id, decoded->GetEntityByUUID(id).GetName());
        m_Relationships = std::move(graph);
        RebuildChildren();
        for (auto id : affected)
            if (decoded->IsEntityValid(id))
            {
                auto to = GetEntityByUUID(id), from = decoded->GetEntityByUUID(id);
                to.GetComponent<TagComponent>() = from.GetComponent<TagComponent>();
                if (to.HasComponent<SpriteRendererComponent>() &&
                    from.HasComponent<SpriteRendererComponent>())
                    KeepGenerated(from.GetComponent<SpriteRendererComponent>().Source,
                                  to.GetComponent<SpriteRendererComponent>().Source);
                if (to.HasComponent<UIButtonComponent>() && from.HasComponent<UIButtonComponent>())
                    for (size_t i = 0; i < 5; ++i)
                        KeepGenerated(from.GetComponent<UIButtonComponent>().Images[i],
                                      to.GetComponent<UIButtonComponent>().Images[i]);
                PatchComponents(AllComponents{}, *this, decoded, to, from);
                // Script values are part of the existing codec and exact inventory.
                auto f = decoded->m_ScriptFields.find(id);
                if (f != decoded->m_ScriptFields.end())
                    m_ScriptFields[id] = f->second;
                else
                    m_ScriptFields.erase(id);
                ChangedAuthoringStructure(id);
            }
        ValidateHierarchy();
        ValidateUI(false, false);
    }
    void Scene::PublishAuthoring(Scene &staged)
    {
        CheckThread();
        staged.CheckThread();
        if (IsRunning() || IsSimulating() || IsStopping() || staged.IsRunning() ||
            staged.IsSimulating())
            throw std::runtime_error("Authoring publication requires stopped scenes");
        // Every allocating operation/validation precedes this swap. Runtime UI
        // state is retired; it never travels with an authored UUID restoration.
        ResetUI();
        using std::swap;
        swap(m_Presentation, staged.m_Presentation);
        ResetDaylight();
        m_Daylight.reset();
        m_PublishedDaylight={};
        swap(m_Registry, staged.m_Registry);
        swap(m_EntityMap, staged.m_EntityMap);
        swap(m_Relationships, staged.m_Relationships);
        swap(m_Children, staged.m_Children);
        swap(m_ScriptFields, staged.m_ScriptFields);
        swap(m_AuthoringLifetimes, staged.m_AuthoringLifetimes);
        swap(m_AuthoringComponentVersions, staged.m_AuthoringComponentVersions);
        swap(m_AuthoringStructureVersions, staged.m_AuthoringStructureVersions);
        swap(m_NextAuthoringStructureVersion, staged.m_NextAuthoringStructureVersion);
        m_HierarchyValidationDirty = true;
    }

    Entity Scene::CreateEntity(const std::string& name)
	{
		return CreateEntityWithUUID(UUID(), name);
	}

    void Scene::ChangedAuthoringStructure(UUID id)
    {
        m_AuthoringStructureVersions[id] = ++m_NextAuthoringStructureVersion;
        m_AuthoringLifetimes.try_emplace(id, m_NextAuthoringStructureVersion);
    }
    void Scene::ChangedAuthoringStructure(UUID id, std::type_index type)
    {
        ChangedAuthoringStructure(id);
        m_AuthoringComponentVersions[id][type] = m_NextAuthoringStructureVersion;
    }
    uint64_t Scene::GetAuthoringLifetime(UUID id) const
    {
        CheckThread();auto it=m_AuthoringLifetimes.find(id);
        return IsEntityValid(id)&&it!=m_AuthoringLifetimes.end()?it->second:0;
    }
    uint64_t Scene::GetAuthoringComponentVersion(UUID id,std::type_index type) const
    {
        CheckThread();auto entity=m_AuthoringComponentVersions.find(id);
        if(!IsEntityValid(id)||entity==m_AuthoringComponentVersions.end())return 0;
        auto component=entity->second.find(type);
        return component==entity->second.end()?0:component->second;
    }
    uint64_t Scene::GetAuthoringStructureVersion(UUID id) const
    {
        CheckThread();
        auto found = m_AuthoringStructureVersions.find(id);
        return IsEntityValid(id) && found != m_AuthoringStructureVersions.end() ? found->second : 0;
    }

	Entity Scene::CreateEntityWithUUID(UUID uuid, const std::string& name)
	{
        CheckThread();
		if(m_Stopping)throw std::runtime_error("Scene is stopping; creation is unavailable during cleanup");
        if(!uint64_t(uuid) || m_EntityMap.size()>=MaxEntities)throw std::invalid_argument("Null entity UUID or scene entity limit (10000)");
        if (m_EntityMap.find(uuid) != m_EntityMap.end()) throw std::invalid_argument("Duplicate entity UUID");
		Entity entity = { m_Registry.create(), this };
		entity.AddComponent<IDComponent>(uuid);
		entity.AddComponent<TransformComponent>();
		auto& tag = entity.AddComponent<TagComponent>();
		tag.Tag = name.empty() ? "Entity" : name;

		m_EntityMap[uuid] = entity;
        m_HierarchyValidationDirty=true;
        auto& roots=m_Children[UUID(0)];m_Relationships[uuid]={UUID(0),uint32_t(roots.size())};roots.push_back(uuid);
        if(m_IsRunning)m_PendingStart.push_back(uuid);

		return entity;
	}

	bool Scene::IsEntityValid(UUID id) const {
        return m_EntityMap.count(id) && !m_PendingDestroy.count(id) && !m_Destroying.count(id);
    }
    void Scene::DestroyEntity(Entity entity,DestroyPolicy policy,TransformPolicy mode) {
        CheckThread();
        if(!entity.BelongsTo(this))throw std::invalid_argument("Entity belongs to another scene");
        if(!entity || !IsEntityValid(entity.GetUUID()))return;
        if(policy==DestroyPolicy::KeepChildren) {
            if(m_IsRunning || m_PhysicsWorld)throw std::runtime_error("Delete Parent/Keep Children is an authored operation; Stop first");
            auto graph=m_Relationships;Transforms changes;
            auto children=GetChildren(entity.GetUUID());
            uint32_t order=uint32_t(GetChildren().size());
            for(auto id:children) {
                if(mode==TransformPolicy::KeepWorld)changes[id]=ExactTRS(GetWorldTransform(GetEntityByUUID(id)));
                else if(mode!=TransformPolicy::KeepLocal)throw std::runtime_error("Unknown detach transform policy");
                graph.at(id)={UUID(0),order++};
            }
            // Validation includes the still-present parent until after detaching every child.
            graph[entity.GetUUID()]={m_Relationships.at(entity.GetUUID()).Parent,m_Relationships.at(entity.GetUUID()).Order};
            ValidateGraph(graph,changes);
            RetireUISubtree(entity.GetUUID());
            m_Relationships=std::move(graph);
            for(const auto& item:changes)m_Registry.get<TransformComponent>(m_EntityMap.at(item.first))=item.second;
            RebuildChildren();DestroyEntityNow(entity);return;
        }
        if(policy!=DestroyPolicy::Subtree)throw std::runtime_error("Unknown destruction policy");
        auto ids=GetSubtree(entity);for(auto id:ids)RetireUI(id);std::reverse(ids.begin(),ids.end());
        if(m_IsRunning) {
            for(auto id:ids)if(m_PendingDestroy.insert(id).second)m_DestroyOrder.push_back(id);
            return;
        }
        for(auto id:ids) {
            auto it=m_EntityMap.find(id);if(it!=m_EntityMap.end())DestroyEntityNow({it->second,this});
        }
    }
    void Scene::CancelPendingLifecycle() {
        m_Parenting.clear();
        for(auto& item:m_ParentingResults)if(item.second.State==ParentingState::Pending)item.second={ParentingState::Rejected,"Scene stopped before parenting committed"};
        auto pending=std::move(m_PendingStart);m_PendingStart.clear();
        for(auto it=pending.rbegin();it!=pending.rend();++it){auto found=m_EntityMap.find(*it);if(found!=m_EntityMap.end())DestroyEntityNow({found->second,this});}
        auto retired=std::move(m_DestroyOrder);m_DestroyOrder.clear();
        for(auto id:retired) {auto it=m_EntityMap.find(id);if(it!=m_EntityMap.end())DestroyEntityNow({it->second,this});}
        m_PendingDestroy.clear();
    }
    void Scene::FlushLifecycle() {
        auto retired=std::move(m_DestroyOrder);m_DestroyOrder.clear();
        for(auto id:retired) {auto it=m_EntityMap.find(id);if(it!=m_EntityMap.end())DestroyEntityNow({it->second,this});m_PendingDestroy.erase(id);}
        FlushParenting();
        auto starts=std::move(m_PendingStart);m_PendingStart.clear();
        SynchronizePhysics2D();
        SynchronizePhysics3D();
        for(auto id:starts) {auto entity=GetEntityByUUID(id);
            if(entity && IsEntityValid(id)) {
                if(entity.HasComponent<AudioSourceComponent>() && entity.GetComponent<AudioSourceComponent>().PlayOnStart)PlayAudio(entity);
                if(entity.HasComponent<ScriptComponent>())ScriptEngine::OnCreateEntity(entity);
            }
        }
    }
    namespace {
    struct RectCounts {
        unsigned Enabled = 0, Shadows = 0, SpotShadows = 0;

        void Include(const entt::registry &registry)
        {
            for (auto h : registry.view<const RectLightComponent>()) {
                const auto &light = registry.get<RectLightComponent>(h);
                if (!light.Enabled) continue;
                ++Enabled;
                Shadows += light.CastShadows ? 1u : 0u;
            }
            for (auto h : registry.view<const SpotLightComponent>()) {
                const auto &light = registry.get<SpotLightComponent>(h);
                if (light.Enabled && light.CastShadows) ++SpotShadows;
            }
        }
        void Validate() const { ValidateRectCapacity(Enabled, Shadows, SpotShadows); }
    };
    }
    void Scene::ValidateRectLights(bool prefab) const
    {
        ValidateRectComponents(prefab || m_Presentation.SceneReferred);
    }

    void Scene::ValidateRectComponents(bool allowEnabled) const
    {
        auto rects = m_Registry.view<const RectLightComponent>();
        if (rects.empty()) return;
        RectCounts counts;
        counts.Include(m_Registry);
        counts.Validate();
        for (auto h : rects) {
            const auto &light = m_Registry.get<RectLightComponent>(h);
            Entity e(h, const_cast<Scene *>(this));
            try {
                light.Validate();
                if (!light.Enabled) continue;
                if (!allowEnabled)
                    throw std::runtime_error("Enable scene-referred presentation to use rectangle lights");
                if (e.HasComponent<MeshRendererComponent>() && !e.GetComponent<MeshRendererComponent>().Mesh.empty())
                    throw std::runtime_error("Move the mesh and rectangle light to separate entities");
                ResolveRectLight(light, GetWorldTransform(e));
            } catch (const std::runtime_error &error) {
                throw ReadinessError(e.GetUUID(), "RectLightComponent", e.GetName() + " - " + error.what());
            }
        }
    }
    void Scene::ValidateSpawnCapacity(const Scene& fragment)
    {
        // Play may already have an explicitly accepted camera conflict. Never
        // introduce an additional primary or silently change the active shot.
        bool primary = false;
        for (auto h : fragment.m_Registry.view<const CameraComponent>())
        {
            if (!fragment.m_Registry.get<CameraComponent>(h).Primary) continue;
            if (primary || GetPrimaryCameraEntity())
                throw std::runtime_error("Prefab would add a second primary camera. Turn off Primary on the prefab camera.");
            primary = true;
        }

        if (!fragment.m_Registry.view<const UICanvasComponent>().empty() ||
            !fragment.m_Registry.view<const UIRectComponent>().empty())
            ValidateUICapacity(true, &fragment);

        RectCounts rects;
        unsigned local = 0, probes = 0, directional = 0;
        for (const auto* registry : {&std::as_const(m_Registry), &fragment.m_Registry})
        {
            rects.Include(*registry);
            for (auto h : registry->view<const PointLightComponent>())
                local += registry->get<PointLightComponent>(h).Enabled;
            for (auto h : registry->view<const SpotLightComponent>())
                local += registry->get<SpotLightComponent>(h).Enabled;
            for (auto h : registry->view<const ReflectionProbeComponent>())
                probes += registry->get<ReflectionProbeComponent>(h).Enabled;
            for (auto h : registry->view<const DirectionalLightComponent>())
                directional += registry->get<DirectionalLightComponent>(h).Enabled;
        }
        rects.Validate();
        if (local > MaxLocalLights) throw std::runtime_error("Prefab would exceed 320 enabled local lights");
        if (probes > MaxReflectionProbes) throw std::runtime_error("Prefab would exceed two enabled reflection probes");
        if (directional > 1) throw std::runtime_error("Prefab would exceed one enabled directional light");
    }

    Entity Scene::CloneSubtree(Entity source,const TransformComponent* placement,bool preserveIDs,bool retainExternal,bool sibling) {
        if(m_Stopping || !source)throw std::runtime_error("Subtree source unavailable or scene stopping");
        auto* from=source.m_Scene;
        if(retainExternal && from!=this)throw std::runtime_error("External scene references can only remain in same-scene duplicates");
        from->ValidateHierarchy();ValidateHierarchy();
        const auto sourceIDs=from->GetSubtree(source);
        if(m_EntityMap.size()+sourceIDs.size()>MaxEntities)throw std::runtime_error("Subtree would exceed scene's 10000-entity limit");
        std::unordered_map<UUID,UUID> remap;
        std::unordered_set<UUID> allocated;
        for(auto id:sourceIDs) {
            UUID next=id;
            if(!preserveIDs)do{next=UUID();}while(!uint64_t(next) || m_EntityMap.count(next) || from->m_EntityMap.count(next) || allocated.count(next));
            if(m_EntityMap.count(next))throw std::runtime_error("Subtree identity already exists in destination");
            remap.emplace(id,next);allocated.insert(next);
        }
        auto staged=CreateRef<Scene>();staged->SetAssets(m_Assets?m_Assets:from->m_Assets);
        for(auto id:sourceIDs)staged->CreateEntityWithUUID(remap.at(id),from->GetEntityByUUID(id).GetName());
        for(auto id:sourceIDs) {
            auto original=from->GetEntityByUUID(id);auto target=staged->GetEntityByUUID(remap.at(id));
            CopyComponentIfExists(AllComponents{},target,original);
            auto stored=from->m_ScriptFields.find(id);
            auto fields=stored==from->m_ScriptFields.end()?ScriptFieldMap{}:stored->second;
            VisitAuthoredEntityReferences(target, fields, [&](uint64_t& reference, std::string_view field) {
                if (auto found = remap.find(UUID(reference)); found != remap.end())
                    reference = found->second;
                else if (reference && !retainExternal)
                    throw std::runtime_error("External entity reference '" + std::string(field) +
                        "' on '" + original.GetName() + "'. Include the target or clear it");
            });
            staged->m_ScriptFields[target.GetUUID()]=std::move(fields);
        }
        // Copy relationships only after every component and identity is staged.
        for(auto id:sourceIDs) {
            const auto relation=from->m_Relationships.at(id);
            staged->m_Relationships[remap.at(id)]=id==source.GetUUID()?Relationship{}:Relationship{remap.at(relation.Parent),relation.Order};
        }
        const auto root=remap.at(source.GetUUID());
        if(placement)staged->GetEntityByUUID(root).GetComponent<TransformComponent>()=*placement;
        staged->RebuildChildren();
        if (m_IsRunning)
        {
            RuntimeSession::ValidateSpawn(staged, *this);
            ValidateSpawnCapacity(*staged);
        }
        else staged->ValidateHierarchy();

        const auto accepted=m_Relationships;
        std::vector<UUID> inserted;
        inserted.reserve(sourceIDs.size());
        try {
            for(auto id:sourceIDs) {
                const auto next=remap.at(id);auto original=staged->GetEntityByUUID(next);
                auto entity=CreateEntityWithUUID(next,original.GetName());inserted.push_back(next);
                CopyComponentIfExists(AllComponents{},entity,original);
                m_ScriptFields[next]=staged->m_ScriptFields.at(next);
            }
            for(auto id:sourceIDs)m_Relationships[remap.at(id)]=staged->m_Relationships.at(remap.at(id));
            if(sibling) {
                auto relation=from->m_Relationships.at(source.GetUUID());
                for(auto& [id,edge]:m_Relationships)if(id!=root && edge.Parent==relation.Parent && edge.Order>relation.Order)++edge.Order;
                m_Relationships[root]={relation.Parent,relation.Order+1};
            } else {
                uint32_t count=0;for(const auto& [id,edge]:accepted)if(!uint64_t(edge.Parent))++count;
                m_Relationships[root]={UUID(0),count};
            }
            RebuildChildren();ValidateHierarchy();
            if (m_IsRunning)
            {
                // Control limits and ownership span panels. Check the combined
                // graph inside rollback, before any callback sees the new IDs.
                if (!staged->m_Registry.view<UIRectComponent>().empty()) ValidateUIControls();
                SynchronizePhysics2D();
            }
            return GetEntityByUUID(root);
        }catch(...) {
            for(auto it=inserted.rbegin();it!=inserted.rend();++it){auto found=m_EntityMap.find(*it);if(found!=m_EntityMap.end())DestroyEntityNow({found->second,this});}
            m_Relationships=accepted;RebuildChildren();
            m_PendingStart.erase(std::remove_if(m_PendingStart.begin(),m_PendingStart.end(),[&](UUID id){return allocated.count(id);}),m_PendingStart.end());
            throw;
        }
    }
    Entity Scene::InstantiateEntity(Entity source,const TransformComponent& transform) {
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(transform.Translation[i]) || !std::isfinite(transform.Rotation[i]) ||
                !std::isfinite(transform.Scale[i]) || std::abs(transform.Scale[i]) < 1e-6f)
                throw std::runtime_error(
                    "Initial prefab transform must be finite with nonzero scale");
        return CloneSubtree(source,&transform,false,false,false);
    }
    Ref<Scene> Scene::ExtractSubtree(Entity root) {
        if(!root)throw std::runtime_error("Select a live subtree root");
        auto scene=CreateRef<Scene>();scene->SetAssets(root.m_Scene->GetAssets());scene->SetName(root.GetName());
        auto placement=root.GetComponent<TransformComponent>();
        if(uint64_t(root.m_Scene->GetRelationship(root).Parent))placement=ExactTRS(root.m_Scene->GetWorldTransform(root));
        scene->CloneSubtree(root,&placement,true,false,false);return scene;
    }
    void Scene::DestroyEntityNow(Entity entity)
    {
		if (entity.m_Scene != this) throw std::invalid_argument("Entity belongs to another scene");
		if (!entity) return;
        RetireUI(entity.GetUUID());
        auto id=entity.GetUUID(); if(m_Destroying.count(id))return; m_Destroying.insert(id);
		if (ScriptEngine::GetSceneContext() == this) ScriptEngine::OnDestroyEntity(entity.GetUUID());
        StopAudio(entity);
        DestroyNativeScript(entity);
        DestroyPhysicsBody(entity);
        RemovePhysics3D(id, false);
        RemovePhysics3D(id, true);
		RemoveRelationship(id);
        m_SkeletalInstances.erase(id);
        m_JointAttachments.erase(id);
        ClearAnimationMarkers(id);
        m_SkeletalClocks.erase(id);
        m_EntityMap.erase(entity.GetUUID());
        m_AuthoringStructureVersions.erase(id);
        ++m_NextAuthoringStructureVersion;
        m_AuthoringLifetimes.erase(id);
        m_AuthoringComponentVersions.erase(id);
		m_ScriptFields.erase(entity.GetUUID());
		m_Registry.destroy(entity);m_Destroying.erase(id);
	}

    bool Scene::PlayAudio(Entity entity) {
        if(!m_IsRunning || !entity || !entity.BelongsTo(this) || !entity.HasComponent<AudioSourceComponent>())throw std::logic_error("Audio requires a live runtime source");
        const auto& source=entity.GetComponent<AudioSourceComponent>();
        if(source.Clip.empty())return false;
        if(!m_Assets)throw std::runtime_error("Audio requires project assets");
        auto file=Project::ResolveOwnedAsset(m_Assets->Root(),source.Clip);
        // Direct scene users and clips first introduced after preparation.
        // Retain even a failed device so subsequent events never retry it.
        if(!m_Audio)m_Audio=CreateScope<AudioPlayback>();
        m_Audio->SetMasterVolume(m_AudioMasterVolume);
        return m_Audio->Play(entity.GetUUID(),file,source.Gain,source.Loop);
    }
    void Scene::SetAudioMasterVolume(float volume) {
        CheckThread();
        if(!std::isfinite(volume)||volume<0||volume>1)throw std::invalid_argument("Audio volume must be finite and between 0 and 1");
        if(m_Audio)m_Audio->SetMasterVolume(volume);
        m_AudioMasterVolume=volume;
    }
    void Scene::StopAudio(Entity entity) {if(m_Audio && entity && entity.BelongsTo(this))m_Audio->Stop(entity.GetUUID());}

	void Scene::OnRuntimeStart()
	{
		if (m_IsRunning) return;
		if (!ScriptEngine::IsInitialized())
            for (auto handle : m_Registry.view<ScriptComponent>())
                if (!m_Registry.get<ScriptComponent>(handle).ClassName.empty())
                    throw std::logic_error("Managed scene scripts require an initialized project script engine");
        ResetDaylight();
        if (m_Presentation.Daylight.Linked && DaylightProblem().empty()) {
            // Synchronous scene-load work. No GPU allocations, time step or
            // render publication until the first accepted view.
            if (!m_Daylight) m_Daylight=std::make_unique<DaylightProvider>();
            m_Daylight->Evaluate(m_Presentation.Daylight,SolarTime());
        }
        InvalidateRenderScene();
        m_CameraPlayback = {};
        m_IsRunning = true; m_Stopping = false; m_SimulationPaused = false;
        m_SkeletalInstances.clear();
        m_JointAttachments.clear();
        m_SkeletalClocks.clear();
        ClearAnimationMarkers();
        m_StandaloneAnimationClock = {};
        for(auto e:m_Registry.view<SpriteAnimationComponent>())m_Registry.get<SpriteAnimationComponent>(e).ResetRuntime();
        PrepareSprites(true);

		OnPhysics2DStart();
        StartPhysics3D();



		// Scripting
		{
			ScriptEngine::OnRuntimeStart(this);
            for(auto root:GetChildren())for(auto id:GetSubtree(GetEntityByUUID(root)))m_PendingStart.push_back(id);
            FlushLifecycle();
		}
	}

	void Scene::OnRuntimeStop()
    {
        RetireRuntime();
    }

    Scope<AudioPlayback> Scene::RetireRuntime()
    {
        InvalidateRenderScene();
        ResetUI();
        for(auto e:m_Registry.view<TextComponent>()){auto& text=m_Registry.get<TextComponent>(e);text.ResolvedFont.reset();text.ResolvedFaces={};text.FacesOwner.reset();text.FacesEpoch=0;text.LayoutCache.reset();text.FontOwner.reset();text.FontEpoch=0;}
		m_Stopping = true; CancelPendingLifecycle();
        m_CameraPlayback = {};
        if (ScriptEngine::GetSceneContext() == this) ScriptEngine::OnRuntimeStop();

		std::vector<Entity> natives; for(auto id:OrderedForCleanup()){auto it=m_EntityMap.find(id);if(it!=m_EntityMap.end() && m_Registry.has<NativeScriptComponent>(it->second))natives.emplace_back(it->second,this);}
        for(auto entity:natives)if(entity)DestroyNativeScript(entity);
        CancelPendingLifecycle(); // Cleanup callbacks may retire gameplay-owned instances.
        if (m_Audio) m_Audio->StopAll();
        m_IsRunning = false;
        m_SkeletalInstances.clear();
        m_JointAttachments.clear();
        m_SkeletalClocks.clear();
        ClearAnimationMarkers();
        StopPhysics3D();
        OnPhysics2DStop();
        m_Stopping=false;
        return std::move(m_Audio);
	}

	void Scene::OnSimulationStart()
	{
        m_SkeletalInstances.clear();
        m_SkeletalClocks.clear();
		OnPhysics2DStart();
        try { StartPhysics3D(); }
        catch (...) { StopPhysics3D(); OnPhysics2DStop(); throw; }
        for(auto e:m_Registry.view<SpriteAnimationComponent>()) m_Registry.get<SpriteAnimationComponent>(e).ResetRuntime();
        PrepareSprites(true);
	}

	void Scene::OnSimulationStop()
	{
        m_SkeletalInstances.clear();
        m_SkeletalClocks.clear();
        StopPhysics3D();
		OnPhysics2DStop();
        for(auto e:m_Registry.view<SpriteAnimationComponent>()) m_Registry.get<SpriteAnimationComponent>(e).ResetRuntime();
	}

    void Scene::SetSolarTime(double hour) { m_Solar.Hour=SolarHour(hour); }
    void Scene::SetDaylightRate(float rate)
    {
        auto d=m_Presentation.Daylight;
        d.Rate=rate;
        d.Validate();
        m_Solar.Rate=rate;
    }
    void Scene::SetDaylightHaze(float haze)
    {
        auto d=m_Presentation.Daylight;
        d.Haze=haze;
        d.Validate();
        m_Solar.Haze=haze;
    }
    void Scene::AdvanceDaylight(double seconds)
    {
        if (m_Presentation.Daylight.Linked && !m_Presentation.Daylight.Manual && DaylightPlaying())
            SetSolarTime(SolarTime()+seconds*DaylightRate()/60.);
    }
    std::string Scene::DaylightProblem() const
    {
        const auto& d=m_Presentation.Daylight;
        if (!d.Linked) return {};
        unsigned enabled=0;
        bool found=false, active=false;
        for (auto h:m_Registry.view<const DirectionalLightComponent>()) {
            const auto id = m_Registry.get<IDComponent>(h).ID;
            if (!IsEntityValid(id)) continue;
            const auto& lamp=m_Registry.get<DirectionalLightComponent>(h);
            enabled+=lamp.Enabled;
            if (uint64_t(id)==d.Sun) {
                found=true;
                active=lamp.Enabled;
            }
        }
        if (enabled>1) return "Several directional lights are enabled. Disable all except the linked sun.";
        if (!d.Sun || !found) return "Missing sun. Select a directional light in Scene Settings.";
        if (!active) return "The linked sun is disabled. Enable it or select another light.";
        return {};
    }
    void Scene::OnUpdateRuntime(Timestep ts, SceneRenderView *renderView,
                                const Ref<Framebuffer> &display, const SceneCameraView* inspection, bool reviewInput)
    {
        FlushLifecycle(); // Administrative work commits even while simulation is paused.
		if (!m_IsPaused || m_StepFrames > 0)
		{
            if (m_IsPaused) --m_StepFrames;
            auto& playback = m_CameraPlayback;
            AdvanceDaylight(ts.GetSeconds());
            playback.Elapsed = std::min(playback.Duration, playback.Elapsed + ts.GetSeconds());
            SynchronizePhysics2D(); // Components added between frames are ready for scripts.
			// Update scripts
			{
                struct CallbackPhase {bool &Active;explicit CallbackPhase(bool &value):Active(value){Active=true;}~CallbackPhase(){Active=false;}} callbackPhase(m_UIScriptCallbacks);
                DispatchAnimationMarkers();
				// C# Entity OnUpdate
                std::vector<UUID> updates;
                for(auto root:GetChildren())for(auto id:GetSubtree(GetEntityByUUID(root)))if(GetEntityByUUID(id).HasComponent<ScriptComponent>())updates.push_back(id);
                for(auto id:updates) if(IsEntityValid(id) && ScriptEngine::GetEntityScriptInstance(id))
                    ScriptEngine::OnUpdateEntity(GetEntityByUUID(id),ts);

                std::vector<UUID> natives;
                for(auto root:GetChildren())for(auto id:GetSubtree(GetEntityByUUID(root)))if(GetEntityByUUID(id).HasComponent<NativeScriptComponent>())natives.push_back(id);
                for(auto id:natives) {
                    if(!IsEntityValid(id)) continue;
                    auto entity=GetEntityByUUID(id); auto& nsc=entity.GetComponent<NativeScriptComponent>();
                    if(!nsc.Instance) {
                        if(!nsc.InstantiateScript) throw std::logic_error("Native script is not bound");
                        nsc.Instance=nsc.InstantiateScript(); nsc.Instance->m_Entity=entity; nsc.Instance->OnCreate();
                    }
                    if(IsEntityValid(id)) nsc.Instance->OnUpdate(ts);
                }
                // Creation receives physics/OnCreate here, then its first update next frame.
                FlushLifecycle();
			}

            if (!m_SimulationPaused)
            {
                AdvanceAnimations(ts);
                AdvanceSkeletalAnimations(ts);
                // Physics
                {
                    SynchronizePhysics2D(); // Native callbacks may add entities/components too.
                    const int32_t velocityIterations = 6;
                    const int32_t positionIterations = 2;
                    m_PhysicsWorld->Step(ts, velocityIterations, positionIterations);

                    // Retrieve transform from Box2D
                    auto view = m_Registry.view<Rigidbody2DComponent>();
                    for (auto e : view)
                    {
                        Entity entity = { e, this };
                        if(!IsEntityValid(entity.GetUUID()))continue;
                        auto& transform = entity.GetComponent<TransformComponent>();
                        auto& rb2d = entity.GetComponent<Rigidbody2DComponent>();

                        b2Body* body = (b2Body*)rb2d.RuntimeBody;

                        const auto& position = body->GetPosition();
                        transform.Translation.x = position.x;
                        transform.Translation.y = position.y;
                        transform.Rotation.z = body->GetAngle();
                    }
                }
                AdvancePhysics3D(ts.GetSeconds(), reviewInput);
                if (!m_Physics3D)
                {
                    const auto ticks = m_StandaloneAnimationClock.Advance(ts.GetSeconds(), m_IsPaused);
                    for (unsigned step = 0; step < ticks; ++step)
                        TickSkeletalOutputs(m_StandaloneAnimationClock.Ticks - ticks + step + 1);
                    m_CharacterPresentationAlpha = m_IsPaused ? 1.f : m_StandaloneAnimationClock.PresentationAlpha();
                }
                if (UpdateCharacterCamera() && renderView)
                    renderView->Reset();
            }
		}
        else SynchronizePhysics3D();

        UpdateJointAttachments();
        CommitUIScreens(); // Requests from script callbacks commit after all callbacks have returned.
        m_UI->Advance(ts.GetSeconds());
        if (display && RenderCommand::Backend().ViewportSuspended()) return;
        PrepareSprites();
        auto entity = GetActiveCameraEntity();
        if (!entity && renderView) {
            renderView->Suspend();
            if (renderView->Paths) renderView->Paths->Suspend();
        }
        if (entity)
        {
            const auto gate = display ? display->PresentationResolution().Output :
                ViewSurface::Full({m_ViewportWidth,m_ViewportHeight});
            if (!gate.Fits()) return;
            auto cameraView = EvaluateShot(0, gate);
            if (renderView && renderView->CameraCutSerial != cameraView.CutSerial) {
                renderView->Reset();
                if (renderView->Paths) renderView->Paths->Suspend();
                renderView->CameraCutSerial = cameraView.CutSerial;
            }
            if (inspection)
            {
                auto inspected = *inspection;
                inspected.Physical = cameraView.Physical;
                inspected.ExposureOverride = cameraView.ExposureOverride;
                inspected.DepthOfField = cameraView.DepthOfField;
                inspected.MotionBlur = cameraView.MotionBlur;
                inspected.LensEffects = cameraView.LensEffects;
                inspected.ColorGrade = cameraView.ColorGrade;
                inspected.BloomOverride = cameraView.BloomOverride;
                if (inspected.Physical && inspected.Physical->LensProjection && !cameraView.Orthographic)
                {
                    inspected.Projection = cameraView.Projection;
                    inspected.ViewProjection = inspected.Projection * inspected.View;
                }
                DrawView(inspected, renderView, display, ts);
            }
            else
                DrawView(cameraView, renderView, display, ts);
        }
        else if (renderView && renderView->Paths)
            throw std::invalid_argument("Path tracing requires a primary perspective camera.");
        else if(m_Presentation.SceneReferred)
        {
            if(!display)throw std::runtime_error("Scene-referred runtime output requires an explicit host view target");
            SceneRenderView local;
            SceneSubmission frame;
            frame.Presentation = m_Presentation;
            frame.FrameSeconds = ts.GetSeconds();
            frame.SceneIdentity = RenderEpoch();
            frame.Presentation.Validate();
            SceneRenderer::Render(
                frame, renderView ? *renderView : local, display, [] {}, [this, &display] { RenderUI(display); });
        }
        else RenderUI(display); // CPU-only updates and lightweight UI need no graphics pass.
    }

    void Scene::OnUpdateSimulation(Timestep ts, NavigationCamera &camera, SceneRenderView *view,
                                   const Ref<Framebuffer> &display)
    {
		if (!m_IsPaused || m_StepFrames > 0)
		{
			if (m_IsPaused) --m_StepFrames;
            AdvanceDaylight(ts.GetSeconds());
            AdvanceAnimations(ts);
            AdvanceSkeletalAnimations(ts);
			SynchronizePhysics2D();
			// Physics
			{
				const int32_t velocityIterations = 6;
				const int32_t positionIterations = 2;
				m_PhysicsWorld->Step(ts, velocityIterations, positionIterations);

				// Retrieve transform from Box2D
				auto view = m_Registry.view<Rigidbody2DComponent>();
				for (auto e : view)
				{
					Entity entity = { e, this };
                    if(!IsEntityValid(entity.GetUUID()))continue;
					auto& transform = entity.GetComponent<TransformComponent>();
					auto& rb2d = entity.GetComponent<Rigidbody2DComponent>();

					b2Body* body = (b2Body*)rb2d.RuntimeBody;
					const auto& position = body->GetPosition();
					transform.Translation.x = position.x;
					transform.Translation.y = position.y;
					transform.Rotation.z = body->GetAngle();
				}
			}
            AdvancePhysics3D(ts.GetSeconds());
		}
        else SynchronizePhysics3D();

		// Render
        UpdateJointAttachments();
        if (display && RenderCommand::Backend().ViewportSuspended()) return;
        RenderScene(camera, view, display, ts);
    }

    void Scene::OnUpdateEditor(Timestep ts, NavigationCamera &camera, SceneRenderView *view,
                               const Ref<Framebuffer> &display)
    {
        AdvanceSkeletalAnimations(ts);
        UpdateJointAttachments();
        RenderScene(camera, view, display, ts);
    }

	void Scene::OnViewportResize(uint32_t width, uint32_t height)
	{
		if (m_ViewportWidth == width && m_ViewportHeight == height)
			return;

		m_ViewportWidth = width;
		m_ViewportHeight = height;
        if(!width||!height)CancelUIInput();

		// Resize our non-FixedAspectRatio cameras
		auto view = m_Registry.view<CameraComponent>();
		for (auto entity : view)
		{
			auto& cameraComponent = view.get<CameraComponent>(entity);
			if (!cameraComponent.FixedAspectRatio)
				cameraComponent.Camera.SetViewportSize(width, height);
		}
	}

	Entity Scene::GetPrimaryCameraEntity()
	{
		auto view = m_Registry.view<CameraComponent>();
		for (auto entity : view)
		{
			const auto& camera = view.get<CameraComponent>(entity);
			if (camera.Primary && IsEntityValid(m_Registry.get<IDComponent>(entity).ID))
				return Entity{entity, this};
		}
		return {};
	}

    Entity Scene::GetActiveCameraEntity()
    {
        auto& state = m_CameraPlayback;
        if (state.Target) {
            auto target = GetEntityByUUID(state.Target);
            if (target && target.HasComponent<CameraComponent>()) return target;
            const auto cut = state.Cut + 1;
            state = {};
            state.Cut = cut;
        }
        return GetPrimaryCameraEntity();
    }

    bool Scene::SwitchCamera(UUID id, float seconds)
    {
        auto next = GetEntityByUUID(id);
        if (!m_IsRunning || m_Stopping || !next || !next.HasComponent<CameraComponent>() ||
            !std::isfinite(seconds) || seconds < 0) return false;
        auto current = GetActiveCameraEntity();
        auto& state = m_CameraPlayback;
        const auto& projection = next.GetComponent<CameraComponent>().Camera.GetProjection();
        const auto gate = ViewSurface::Full({m_ViewportWidth,m_ViewportHeight});
        if (seconds > 0 && current && gate.Fits() &&
            current.GetComponent<CameraComponent>().Camera.GetProjection() == projection) {
            const auto start = EvaluateShot(0,gate);
            const auto from = glm::inverse(start.View);
            if (PhysicsWorld3D::IsRigid(from) && PhysicsWorld3D::IsRigid(GetRenderWorldTransform(next))) {
                state = {id,start.Identity,state.Cut,seconds,0,from,projection};
                return true;
            }
        }
        // Explicit cuts include same-camera teleports and incompatible lenses.
        state = {id,id,state.Cut+1};
        return true;
    }

    SceneCameraView Scene::EvaluateShot(uint64_t id, const ViewSurface& output, Framing framing)
    {
        if (!output.Fits()) throw std::invalid_argument("Camera needs a visible output rectangle");
        auto active = GetActiveCameraEntity();
        auto pose = id ? GetEntityByUUID(id) : active;
        if (!pose) throw std::invalid_argument("Missing camera or pose marker");
        auto source = pose.HasComponent<CameraComponent>() ? pose : GetPrimaryCameraEntity();
        if (!source) throw std::invalid_argument("A pose marker requires a primary camera");
        const auto& authored = source.GetComponent<CameraComponent>();
        auto lens = authored.Camera;
        // A fixed viewport retains its legacy projection. Still export has always
        // fitted a lens copy to the requested output, even for fixed cameras.
        if (!authored.FixedAspectRatio || framing == Framing::FitStill)
            lens.SetViewportSize(output.Extent.x,output.Extent.y);
        SceneCameraView shot;
        shot.Output = output;
        shot.Tick = m_Physics3D ? m_Physics3D->Clock().Ticks : m_StandaloneAnimationClock.Ticks;
        shot.PresentationAlpha = m_CharacterPresentationAlpha;
        shot.Identity = shot.PoseID = pose.GetUUID();
        shot.LensID = source.GetUUID();
        shot.Projection = lens.GetProjection();
        shot.Orthographic = lens.GetProjectionType() == SceneCamera::ProjectionType::Orthographic;
        shot.NearClip = shot.Orthographic ? lens.GetOrthographicNearClip() : lens.GetPerspectiveNearClip();
        shot.FarClip = shot.Orthographic ? lens.GetOrthographicFarClip() : lens.GetPerspectiveFarClip();
        shot.Physical = lens.GetPhysicalCamera();
        shot.ExposureOverride = authored.ExposureOverride;
        shot.Exposure = authored.ExposureOverride.value_or(Presentation().Exposure);
        shot.DepthOfField = authored.DepthOfField;
        shot.MotionBlur = authored.MotionBlur;
        shot.LensEffects = authored.LensEffects;
        shot.ColorGrade = authored.ColorGrade;
        shot.BloomOverride = authored.BloomOverride;
        auto world = GetRenderWorldTransform(pose);
        auto& state = m_CameraPlayback;
        if (active && pose == active && state.Target) {
            if (state.Elapsed < state.Duration) {
                if (!PhysicsWorld3D::IsRigid(world) || state.Projection != authored.Camera.GetProjection()) {
                    state = {shot.PoseID,shot.PoseID,state.Cut+1};
                } else {
                    const float t = glm::smoothstep(0.f,state.Duration,state.Elapsed);
                    const auto rotation = glm::slerp(glm::quat_cast(state.From),glm::quat_cast(world),t);
                    world = glm::translate(glm::mat4(1),glm::vec3(glm::mix(state.From[3],world[3],t))) *
                            glm::mat4_cast(rotation);
                }
            }
            shot.Identity = state.History;
        }
        shot.CutSerial = state.Cut;
        shot.SetWorld(world);
        return shot;
    }

    SceneCameraView Scene::PreviewShot(uint64_t id, SceneRenderView& view,
                                       const Ref<Framebuffer>& output, Timestep dt, const NavigationCamera* pilot)
    {
        AdvanceSkeletalAnimations(dt);
        UpdateJointAttachments();
        auto shot = EvaluateShot(id,output->PresentationResolution().Output);
        if (pilot) shot.SetWorld(glm::inverse(pilot->GetViewMatrix()));
        DrawView(shot,&view,output,dt,&m_RenderError);
        return shot;
    }

    void Scene::Step(int frames)
	{
		if (frames < 0) throw std::invalid_argument("Scene step count cannot be negative");
		m_StepFrames = frames;
	}

    Entity Scene::DuplicateEntity(Entity entity) {
        CheckEntity(entity);return CloneSubtree(entity,nullptr,false,true,true);
    }

	Entity Scene::FindEntityByName(std::string_view name)
	{
		auto view = m_Registry.view<TagComponent>();
		for (auto entity : view)
		{
			const TagComponent& tc = view.get<TagComponent>(entity);
			if (tc.Tag == name && IsEntityValid(m_Registry.get<IDComponent>(entity).ID))
				return Entity{ entity, this };
		}
		return {};
	}

	Entity Scene::GetEntityByUUID(UUID uuid)
	{
		// TODO(Yan): Maybe should be assert
		if (IsEntityValid(uuid))
			return { m_EntityMap.at(uuid), this };

		return {};
	}

	void Scene::DestroyNativeScript(Entity entity)
	{
		if (!entity.HasComponent<NativeScriptComponent>()) return;
		auto& component = entity.GetComponent<NativeScriptComponent>();
		if (!component.Instance) return;
		NativeScriptComponent detached;
		detached.InstantiateScript = component.InstantiateScript;
		detached.DestroyScript = component.DestroyScript;
		detached.Instance = std::move(component.Instance); // Clear observer before callbacks.
		try { detached.Instance->OnDestroy(); }
		catch (const std::exception& error) { HZ_CORE_ERROR("Native script cleanup: {}", error.what()); }
		catch (...) { HZ_CORE_ERROR("Native script cleanup threw an unknown exception"); }
		if (detached.DestroyScript) detached.DestroyScript(&detached);
	}

	void Scene::DestroyPhysicsFixture(Entity entity, bool circle)
	{
		if (!m_PhysicsWorld) return;
		void*& observation = circle ? entity.GetComponent<CircleCollider2DComponent>().RuntimeFixture
		                           : entity.GetComponent<BoxCollider2DComponent>().RuntimeFixture;
		if (observation) {
			auto* fixture = static_cast<b2Fixture*>(observation);
			fixture->GetBody()->DestroyFixture(fixture);
			observation = nullptr;
		}
	}

	void Scene::DestroyPhysicsBody(Entity entity)
	{
		if (!entity.HasComponent<Rigidbody2DComponent>()) return;
		auto& body = entity.GetComponent<Rigidbody2DComponent>();
		if (m_PhysicsWorld && body.RuntimeBody) m_PhysicsWorld->DestroyBody(static_cast<b2Body*>(body.RuntimeBody));
		body.RuntimeBody = nullptr;
		if (entity.HasComponent<BoxCollider2DComponent>()) entity.GetComponent<BoxCollider2DComponent>().RuntimeFixture = nullptr;
		if (entity.HasComponent<CircleCollider2DComponent>()) entity.GetComponent<CircleCollider2DComponent>().RuntimeFixture = nullptr;
	}

	void Scene::OnPhysics2DStart()
	{
        ValidateHierarchy();
		if (m_PhysicsWorld) return;
		m_PhysicsWorld = CreateScope<b2World>(b2Vec2{ 0.0f, -9.8f });
		SynchronizePhysics2D();
	}

	void Scene::SynchronizePhysics2D()
	{
		if (!m_PhysicsWorld) return;
        // Graph/component changes require full validation; steady-state bodies
        // keep per-step physics checks without rescanning unrelated terrain.
        if(m_HierarchyValidationDirty)ValidateHierarchy();
		auto view = m_Registry.view<Rigidbody2DComponent>();
		for (auto e : view)
		{
			Entity entity = { e, this };
            if(!IsEntityValid(entity.GetUUID()))continue;
			auto& transform = entity.GetComponent<TransformComponent>();
			auto& rb2d = entity.GetComponent<Rigidbody2DComponent>();
            ValidatePhysics(entity,transform);

			if (!rb2d.RuntimeBody) {
				b2BodyDef bodyDef;
				bodyDef.type = Utils::Rigidbody2DTypeToBox2DBody(rb2d.Type);
				bodyDef.position.Set(transform.Translation.x, transform.Translation.y);
				bodyDef.angle = transform.Rotation.z;
				bodyDef.gravityScale = rb2d.GravityScale;
				auto* body = m_PhysicsWorld->CreateBody(&bodyDef);
				body->SetFixedRotation(rb2d.FixedRotation);
				rb2d.RuntimeBody = body;
			}
			auto* body = static_cast<b2Body*>(rb2d.RuntimeBody);

			if (entity.HasComponent<BoxCollider2DComponent>() && !entity.GetComponent<BoxCollider2DComponent>().RuntimeFixture)
			{
				auto& bc2d = entity.GetComponent<BoxCollider2DComponent>();

				b2PolygonShape boxShape;
				boxShape.SetAsBox(bc2d.Size.x * transform.Scale.x, bc2d.Size.y * transform.Scale.y, b2Vec2(bc2d.Offset.x, bc2d.Offset.y), 0.0f);

				b2FixtureDef fixtureDef;
				fixtureDef.shape = &boxShape;
				fixtureDef.density = bc2d.Density;
				fixtureDef.friction = bc2d.Friction;
				fixtureDef.restitution = bc2d.Restitution;
				fixtureDef.restitutionThreshold = bc2d.RestitutionThreshold;
				bc2d.RuntimeFixture = body->CreateFixture(&fixtureDef);
			}

			if (entity.HasComponent<CircleCollider2DComponent>() && !entity.GetComponent<CircleCollider2DComponent>().RuntimeFixture)
			{
				auto& cc2d = entity.GetComponent<CircleCollider2DComponent>();

				b2CircleShape circleShape;
				circleShape.m_p.Set(cc2d.Offset.x, cc2d.Offset.y);
				circleShape.m_radius = transform.Scale.x * cc2d.Radius;

				b2FixtureDef fixtureDef;
				fixtureDef.shape = &circleShape;
				fixtureDef.density = cc2d.Density;
				fixtureDef.friction = cc2d.Friction;
				fixtureDef.restitution = cc2d.Restitution;
				fixtureDef.restitutionThreshold = cc2d.RestitutionThreshold;
				cc2d.RuntimeFixture = body->CreateFixture(&fixtureDef);
			}
		}
	}

	void Scene::OnPhysics2DStop()
	{
		for (auto e : m_Registry.view<Rigidbody2DComponent>()) m_Registry.get<Rigidbody2DComponent>(e).RuntimeBody = nullptr;
		for (auto e : m_Registry.view<BoxCollider2DComponent>()) m_Registry.get<BoxCollider2DComponent>(e).RuntimeFixture = nullptr;
		for (auto e : m_Registry.view<CircleCollider2DComponent>()) m_Registry.get<CircleCollider2DComponent>(e).RuntimeFixture = nullptr;
		m_PhysicsWorld.reset();
	}

    void Scene::RenderScene(NavigationCamera &camera, SceneRenderView *view,
                            const Ref<Framebuffer> &display, Timestep ts)
    {
        m_RenderError.clear();
        try
        {
            SceneCameraView cameraView{camera.GetViewProjection(),camera.GetPosition(),-camera.GetForwardDirection(),camera.Navigation()==EditorNavigation::Planar};
            cameraView.View=camera.GetViewMatrix();cameraView.Projection=camera.GetProjection();
            if (m_Presentation.SceneReferred && camera.ExposurePreviewStops != 0) {
                cameraView.ExposureOverride = m_Presentation.Exposure;
                auto& stops = cameraView.ExposureOverride->CompensationStops;
                stops = std::clamp(stops + camera.ExposurePreviewStops, -16.f, 16.f);
            }
            DrawView(cameraView, view, display, ts, &m_RenderError);
        }
        catch (const std::exception &e)
        {
            m_RenderError = e.what();
            // SceneRenderer cancels failed Metal packets. Restore the host's
            // target before fallback UI and the editor's later overlay pass.
            if(display && RendererAPI::GetAPI()==RendererAPI::API::Metal) {
                Renderer2D::CancelScene();
                display->Cancel();display->Bind();display->ClearEditor(m_Presentation.Background);
                display->ClearAttachment(1,-1);
            }
            RenderUI(display);
        }
    }
    void Scene::DrawView(const SceneCameraView &camera, SceneRenderView *view,
                         const Ref<Framebuffer> &display, Timestep ts, std::string *bindingErrors)
    {
        PrepareSprites();
        SceneRenderView local;
        auto rasterExtent = display
            ? glm::uvec2(display->GetSpecification().Width, display->GetSpecification().Height) : glm::uvec2(0);
        if (view && view->TemporalCoverageEighths == 7 && display)
            rasterExtent = glm::max(glm::uvec2(1), (rasterExtent * 7u + 4u) / 8u);
        const auto revision = SealRenderScene(bindingErrors, false, camera.DepthOfField.TrackedSubject);
        if (view && view->Paths) {
            if (!display || camera.Orthographic || !revision->Presentation.SceneReferred)
                throw std::invalid_argument("Path tracing requires a scene-referred perspective view.");
            auto& paths=*view->Paths;
            const auto exposure=camera.ExposureOverride.value_or(revision->Presentation.Exposure);
            if (exposure.Mode==ExposureMode::Automatic)
                throw std::invalid_argument("Use manual exposure for progressive path tracing.");
            PathSettings settings;
            settings.Sampler=ProductionLightSampler;
            settings.View=camera.View;
            settings.Projection=camera.Projection;
            settings.Depth=unsigned(paths.Options.Depth);
            settings.CameraID=camera.Identity;
            const float scale=std::min(1.f,float(paths.ReferenceEdge)/std::max(rasterExtent.x,rasterExtent.y));
            settings.Extent=glm::max(glm::uvec2(1),glm::uvec2(glm::round(glm::vec2(rasterExtent)*scale)));
            display->Cancel();
            if (paths.Options.Denoised) {
                settings.Reconstruct(paths.Options,rasterExtent);
                try { paths.Advance(revision,settings,paths.Paused,0); }
                catch (const PathDenoiserUnavailable& error) {
                    HZ_CORE_WARN("{} Switching to reference path tracing.",error.what());
                    paths.Suspend();
                    paths.Options.Denoised=false;
                }
            } else if (RenderCommand::Backend().PreparePathTracing()) paths.Advance(revision,settings,paths.Paused,paths.ReferenceTarget);
            paths.Composite(display,camera.Physical.value_or(PhysicalCamera{}).Log2ExposureGain(exposure.CompensationStops));
            RenderUI(display);
            return;
        }
        auto frame = SceneRenderer::ProjectView(revision, camera, rasterExtent);
        frame.FrameSeconds = ts.GetSeconds();
        TraceCharacterView(frame, rasterExtent);
        if (view) {
            view->ApplyPreviewSampling(frame.Presentation);
            frame.Debug = view->Debug;
            frame.LocalLightingView = view->LocalLightingView;
            frame.ShadowView = view->ShadowView;
            frame.LocalMetrics = view->LocalMetrics;
            frame.AmbientOcclusionView = view->AmbientOcclusionView;
        }
        SceneRenderer::Render(
            frame, view ? *view : local, display,
            [this, camera] { DrawWorld2D(camera.ViewProjection); },
            [this, &display] { RenderUI(display); DrawPhysics3DHUD(); });
    }
    void Scene::ProjectEditorShot(const Ref<const RenderRevision>& published,
                                  const SceneCameraView& camera, SceneRenderView& view,
                                  const Ref<Framebuffer>& target, Timestep elapsed, RuntimeUI& overlay)
    {
        if (IsRunning() || IsSimulating() || !target || view.Paths || !published ||
            published != PublishedRenderScene() || published->SceneIdentity != RenderEpoch())
            throw std::invalid_argument("A shot needs the current Edit raster revision");
        const auto layout = target->PresentationResolution();
        if (view.CameraCutSerial != camera.CutSerial) {
            view.Reset();
            view.CameraCutSerial = camera.CutSerial;
        }
        auto frame = SceneRenderer::ProjectView(published, camera, layout.Scene.Allocation);
        frame.FrameSeconds = elapsed.GetSeconds();
        // Resolve only the preview's layout. No interaction or script authority.
        overlay.ResolveSurface({glm::vec2(ViewportSize()),glm::vec2(layout.Output.Extent)},true);
        SceneRenderer::Render(frame,view,target,
            [this,&camera] { DrawWorld2D(camera.ViewProjection,false); },
            [&] { if (!target->NeedsOutputComposition()) overlay.Draw(); });
        // A deferred daylight upload can render the previous complete revision.
        // Never label that result with a newer scene or its pick ownership.
        if (view.DaylightRevision && view.DaylightRevision != published)
            throw std::runtime_error("Waiting for the selected shot's daylight");
    }

    void Scene::DrawWorld2D(const glm::mat4 &matrix, bool debug)
    {
        Renderer2D::BeginScene(matrix);
        if (debug) DrawPhysics3D();

        // Draw sprites
		{
			auto group = m_Registry.group<TransformComponent>(entt::get<SpriteRendererComponent>);
			for (auto entity : group)
			{
				auto [transform, sprite] = group.get<TransformComponent, SpriteRendererComponent>(entity);
                    if(!IsEntityValid(m_Registry.get<IDComponent>(entity).ID) || m_Registry.has<UIRectComponent>(entity))continue;

                auto* draw=RenderedSprite(Entity(entity,this));
                if(draw) Renderer2D::DrawSprite(GetRenderWorldTransform({entity,this}),*draw,sprite.Color,(int)entity);
                else Renderer2D::DrawQuad(GetRenderWorldTransform({entity,this}),glm::vec4(1,0,1,1),(int)entity);
			}
		}

		// Draw circles
		{
			auto view = m_Registry.view<TransformComponent, CircleRendererComponent>();
			for (auto entity : view)
			{
				auto [transform, circle] = view.get<TransformComponent, CircleRendererComponent>(entity);
                    if(!IsEntityValid(m_Registry.get<IDComponent>(entity).ID) || m_Registry.has<UIRectComponent>(entity))continue;

				Renderer2D::DrawCircle(GetRenderWorldTransform({entity,this}), circle.Color, circle.Thickness, circle.Fade, (int)entity);
			}
		}

		// Draw text
		{
			auto view = m_Registry.view<TransformComponent, TextComponent>();
			for (auto entity : view)
			{
				auto [transform, text] = view.get<TransformComponent, TextComponent>(entity);
                    if(!IsEntityValid(m_Registry.get<IDComponent>(entity).ID) || m_Registry.has<UIRectComponent>(entity))continue;

				ResolveTextFonts(text,m_Assets,text.Spans);
                    Renderer2D::DrawString(text.TextString, GetRenderWorldTransform({entity,this}), text, (int)entity);
			}
		}

		Renderer2D::EndScene();
    }

    void Scene::PrepareSprites(bool strict)
    {
        size_t previewed=0;const auto previewCount=m_Registry.view<SpriteRendererComponent>().size();
        const uint64_t epoch=m_Assets?m_Assets->Epoch():1;
        for(auto e:m_Registry.view<SpriteRendererComponent>()) {
            if(previewed%128==0)OperationProgress::Report("Resolve sprite previews",previewed,previewCount);
            ++previewed;
            auto& s=m_Registry.get<SpriteRendererComponent>(e);
            if(s.PreparedEpoch!=epoch || !(s.PreparedSource==s.Source)) {
                s.PreparedEpoch=epoch;s.PreparedSource=s.Source;s.Resolved={};
                try {
                    if(m_Assets) s.Resolved.Data=m_Assets->Resolve(s.Source);
                    else if(std::holds_alternative<std::monostate>(s.Source)) s.Resolved.Data=CreateRef<ResolvedSprite>();
                    else if(auto t=std::get_if<TextureSpriteSource>(&s.Source);t && t->Resource) {
                        auto draw=CreateRef<ResolvedSprite>();draw->Texture=t->Resource;draw->TilingFactor=t->TilingFactor;s.Resolved.Data=draw;
                    } else throw std::runtime_error("Sprite needs a project asset root");
                } catch(const std::exception& error) {s.Resolved.Error=error.what();HZ_CORE_ERROR("Sprite '{}': {}",m_Registry.get<TagComponent>(e).Tag,s.Resolved.Error);}
            }
            if(strict && !s.Resolved.Error.empty()) throw std::runtime_error(s.Resolved.Error);
        }
        std::vector<const Font*> prewarmedFaces;
        if(strict && Application::TryGet() && m_ViewportWidth && m_ViewportHeight)for(auto e:m_Registry.view<TextComponent>()) {
            // UI must prepare only its final constrained result, not an unwrapped
            // world-text surrogate that requests discarded glyph pages.
            if(m_Registry.has<UIRectComponent>(e))continue;
            auto& text=m_Registry.get<TextComponent>(e);const auto& palette=ResolveTextFonts(text,m_Assets,text.Spans);auto font=palette[0];auto faces=TextFaces(palette);
            if(!text.LayoutCache || text.LayoutCache->Source!=text.TextString || text.LayoutCache->Faces!=faces || !Text::MatchesFaceRanges(*text.LayoutCache,text.Spans) ||
                text.LayoutTracking!=text.Kerning || text.LayoutSpacing!=text.LineSpacing) {
                OperationProgress::Report("Prepare shaped text pages");
                auto layout=font->Layout(text.TextString,-1,false,text.Kerning,text.LineSpacing,Text::Overflow::Clip,0,-1,faces,text.Spans);
                for(uint8_t i=0;i<5;++i)if(palette[i]&&std::any_of(layout->Glyphs.begin(),layout->Glyphs.end(),[&](const auto& g){return g.FaceIndex==i;}))(void)palette[i]->PreparePages(*layout,i);
                if(m_Assets && std::find(prewarmedFaces.begin(),prewarmedFaces.end(),font.get())==prewarmedFaces.end()) {
                    prewarmedFaces.push_back(font.get());
                    if(auto family=m_Assets->Family(text.Font.Family))for(const auto* corpus:{&family->Required,&family->Sample})if(!corpus->empty()) {
                        try{auto declared=font->Layout(*corpus,-1,false);(void)font->PreparePages(*declared);}
                        catch(const std::exception& error){HZ_CORE_WARN("Family corpus prewarm skipped: {}",error.what());}
                    }
                }
                text.LayoutCache=layout;text.LayoutTracking=text.Kerning;text.LayoutSpacing=text.LineSpacing;
            }
        }
        for(auto e:m_Registry.view<SpriteAnimationComponent>()) {
            auto& a=m_Registry.get<SpriteAnimationComponent>(e);
            const bool runtime=m_IsRunning || static_cast<bool>(m_PhysicsWorld);
            if(!a.Initialized || a.PreparedGraph!=a.Graph || (!runtime && !(a.Current==a.DefaultClip))) {
                a.ResetRuntime();a.Current=a.DefaultClip;a.PreparedGraph=a.Graph;a.Initialized=true;a.Playback.Reset(runtime && a.Autoplay && a.DefaultClip.Clip!=0);
            }
            if(a.PreparedEpoch!=epoch) {
                a.PreparedEpoch=epoch;
                a.Resolved.reset();
                a.Error.clear();
                a.GraphError.clear();
                try {
                    if(!Entity(e,this).HasComponent<SpriteRendererComponent>()) throw std::runtime_error("Animation requires Sprite Renderer");
                    if(!std::isfinite(a.Speed) || a.Speed<0) throw std::runtime_error("Animation speed must be finite and nonnegative");
                    auto previous = std::move(a.ResolvedGraph);
                    if(!a.Graph.empty()) {
                        try {
                            if(!m_Assets) throw std::runtime_error("Graph needs a project asset root");
                            a.ResolvedGraph=m_Assets->Graph(a.Graph);
                        } catch(const std::exception& error) {
                            a.GraphError=error.what();
                            HZ_CORE_WARN("Sprite graph '{}' on '{}': {}. Using sprite fallback.", a.Graph.generic_u8string(),
                                         m_Registry.get<TagComponent>(e).Tag, a.GraphError);
                        }
                    }
                    if(a.ResolvedGraph) {
                        if(previous!=a.ResolvedGraph)
                            a.GraphInstance.Reset(a.ResolvedGraph->Definition,a.Playback,runtime && a.Autoplay);
                        a.Resolved=a.ResolvedGraph->Clips.at(a.GraphInstance.Active);
                    } else {
                        if(previous) {
                            a.GraphInstance={};
                            a.Playback.Reset(runtime && a.Autoplay && a.Current.Clip!=0);
                        }
                        if(a.Current.Clip) {
                            if(!m_Assets) throw std::runtime_error("Animation needs a project asset root");
                            a.Resolved=m_Assets->Clip(a.Current);
                            a.Playback.Scrub(a.Resolved->Definition(),a.Playback.Time);
                        }
                    }
                } catch(const std::exception& error) {a.Error=error.what();HZ_CORE_ERROR("Animation '{}': {}",m_Registry.get<TagComponent>(e).Tag,a.Error);}
            }
            if(!std::isfinite(a.Speed) || a.Speed<0)a.Error="Animation speed must be finite and nonnegative";
            if(strict && !a.Error.empty() && (a.Graph.empty() || a.GraphError.empty())) throw std::runtime_error(a.Error);
        }
    }
    void Scene::ValidateSprites() {
        PrepareSprites(true);
        for(auto& entityFields:m_ScriptFields)for(auto& entry:entityFields.second){const auto& field=entry.second;
            if(!field.AssetID)continue;
            if(field.Field.Type==ScriptFieldType::Sprite){if(!m_Assets)throw std::runtime_error("Sprite field needs project assets");m_Assets->Resolve(SpriteReference{std::filesystem::u8path(field.AssetReference),field.AssetID});}
            if(field.Field.Type==ScriptFieldType::SpriteAnimation){if(!m_Assets)throw std::runtime_error("Animation field needs project assets");m_Assets->Clip({std::filesystem::u8path(field.AssetReference),field.AssetID});}
        }
    }
    bool Scene::PlayAnimation(Entity entity,const AnimationReference& reference)
    {
        try {
            if(!entity || !entity.BelongsTo(this) || !entity.HasComponent<SpriteAnimationComponent>()) throw std::runtime_error("Animation component is missing");
            if(!entity.HasComponent<SpriteRendererComponent>() || !m_Assets || !reference.Clip) throw std::runtime_error("Animation requires a valid clip and Sprite Renderer");
            auto& a=entity.GetComponent<SpriteAnimationComponent>();
            if(!a.Graph.empty()) throw std::runtime_error("Use SetGraphBool to control a graph-bound sprite");
            auto resolved=m_Assets->Clip(reference);
            a.Current=reference;a.Resolved=resolved;a.PreparedEpoch=m_Assets->Epoch();a.Initialized=true;a.Error.clear();a.Playback.Reset(true);return true;
        } catch(const std::exception& error) {HZ_CORE_ERROR("Play animation: {}",error.what());return false;}
    }
    bool Scene::SetSpriteGraphBool(Entity entity, const std::string& parameter, bool value)
    {
        CheckThread();
        if (!m_IsRunning || !entity || !entity.BelongsTo(this) || !entity.HasComponent<SpriteAnimationComponent>())
            return false;
        auto& animation = entity.GetComponent<SpriteAnimationComponent>();
        if (!animation.Initialized || (m_Assets && animation.PreparedEpoch != m_Assets->Epoch()))
            PrepareSprites();
        return animation.ResolvedGraph &&
               animation.GraphInstance.SetBool(animation.ResolvedGraph->Definition, parameter, value);
    }
    void Scene::AdvanceAnimations(double timestep)
    {
        PrepareSprites();
        for(auto e:m_Registry.view<SpriteAnimationComponent>()) {
            auto& a=m_Registry.get<SpriteAnimationComponent>(e);
            if(a.Resolved) {
                try {
                    if (a.ResolvedGraph) {
                        if (a.GraphInstance.Advance(a.ResolvedGraph->Definition,a.Resolved->Definition(),a.Playback,timestep,a.Speed))
                            a.Resolved=a.ResolvedGraph->Clips.at(a.GraphInstance.Active);
                    } else a.Playback.Advance(a.Resolved->Definition(),timestep,a.Speed);
                } catch(const std::exception& error) {
                    a.Error=error.what();a.Playback.Playing=false;a.GraphInstance.Running=false;
                }
            }
        }
    }
    const ResolvedSprite* Scene::RenderedSprite(Entity entity) const
    {
        if(!entity || !entity.HasComponent<SpriteRendererComponent>()) return nullptr;
        if(entity.HasComponent<SpriteAnimationComponent>()) {
            auto& a=entity.GetComponent<SpriteAnimationComponent>();
            if(!a.Error.empty()) return a.GraphError.empty() ? nullptr : entity.GetComponent<SpriteRendererComponent>().Resolved.Data.get();
            if(a.Resolved && a.Playback.Frame<a.Resolved->Frames.size()) {
                static const bool traceGraphs=FileSystem::GetEnvironmentPath("HAZEL_SPRITE_GRAPH_TRACE")=="1";
                const auto sample=std::make_pair(a.GraphInstance.Active,a.Playback.Frame);
                if(traceGraphs && m_IsRunning && a.ResolvedGraph && a.LastGraphSample!=sample) {
                    a.LastGraphSample=sample;
                    const auto* state=a.ResolvedGraph->Definition.Find(sample.first);
                    const auto region=a.Resolved->Definition().Frames[sample.second].Region;
                    HZ_CORE_INFO("Sprite graph draw entity={} state={} frame={} region={}",uint64_t(entity.GetUUID()),
                                 state->Name,sample.second,SpriteIDText(region));
                }
                return a.Resolved->Frames[a.Playback.Frame].get();
            }
        }
        return entity.GetComponent<SpriteRendererComponent>().Resolved.Data.get();
    }

    void Scene::ValidateMeshes(bool includeRendering, ImportedAssetAuditStats* stats) const
    {
        if (includeRendering) ValidateRenderEnvironment();
        ValidateMeshBindings(includeRendering ? &m_Presentation : nullptr, stats);
    }

    void Scene::ValidateMeshBindings(const ScenePresentation* presentation, ImportedAssetAuditStats* stats) const
    {
        const auto meshes = m_Registry.view<const MeshRendererComponent>();
        if (meshes.empty()) {
            if (presentation) ValidateRenderComponents(*presentation, nullptr);
            return;
        }
        if (!m_Assets) throw std::runtime_error("Mesh assets require a project asset root");
        // Share accepted definitions only across these two synchronous passes.
        // Each admission, including a retry, starts a fresh dependency audit.
        ImportedAssetAudit audit(m_Assets->Root(), stats);
        for (auto handle : meshes)
            audit.Binding(m_Registry.get<MeshRendererComponent>(handle));
        if (presentation) ValidateRenderComponents(*presentation, &audit);
    }

    void Scene::ValidateRendering() const
    {
        ValidateRenderEnvironment();
        ValidateRenderComponents(m_Presentation, nullptr);
    }

    void Scene::ValidateRenderEnvironment() const
    {
        m_Presentation.Validate();
        if(!m_Presentation.Environment.Asset.empty()) {
            if(!m_Assets)throw std::runtime_error("Environment requires project-owned prepared assets");
            AuditEnvironment(m_Assets->Root(),m_Presentation.Environment.Asset);
        }
    }

    void Scene::ValidateRenderComponents(const ScenePresentation& presentation, ImportedAssetAudit* audit) const
    {
        ValidateRectComponents(presentation.SceneReferred);
        unsigned probes = 0;
        for (auto h : m_Registry.view<const ReflectionProbeComponent>())
        {
            const auto &probe = m_Registry.get<ReflectionProbeComponent>(h);
            probe.Validate();
            if (probe.Enabled)
            {
                if (++probes > MaxReflectionProbes)
                    throw std::runtime_error("Only two enabled reflection probes are supported");
                if (!presentation.SceneReferred || !m_Assets)
                    throw std::runtime_error("Enabled reflection probes require scene-referred presentation and project assets");
                probe.ValidatePosition(glm::vec3(GetWorldTransform(Entity(h, const_cast<Scene *>(this)))[3]));
            }
            if (!probe.Environment.empty())
            {
                if (!m_Assets)
                    throw std::runtime_error("Reflection probe requires a project asset root");
                ValidateReflectionProbeEnvironment(ReadPreparedEnvironment(m_Assets->Root(), probe.Environment));
            }
        }
        unsigned localCount = 0;
        auto validateLocal = [&](auto component) {
            using T = decltype(component);
            for (auto h : m_Registry.view<const T>()) {
                const auto &light = m_Registry.get<T>(h);
                light.Validate();
                if (!light.Enabled) continue;
                ++localCount;
                const auto world = GetWorldTransform(Entity(h,const_cast<Scene*>(this)));
                LightPosition(world);
                if constexpr (std::is_same_v<T,SpotLightComponent>) DirectionalTravel(world);
            }
        };
        validateLocal(PointLightComponent{});validateLocal(SpotLightComponent{});
        if (localCount > MaxLocalLights) throw std::runtime_error("Scene exceeds 320 enabled local lights");
        unsigned lights = 0;
        for (auto h : m_Registry.view<const DirectionalLightComponent>())
        {
            auto &l = m_Registry.get<DirectionalLightComponent>(h);
            l.Validate();
            if(l.Enabled)DirectionalTravel(GetWorldTransform(Entity(h,const_cast<Scene*>(this))));
            lights += l.Enabled ? 1 : 0;
        }
        if (lights > 1)
            throw std::runtime_error("Only one enabled directional light is supported");
        for (auto h : m_Registry.view<const MeshRendererComponent>())
        {
            auto &binding = m_Registry.get<MeshRendererComponent>(h);
            if (binding.Mesh.empty())
                continue;
            SubmittedMesh transform;transform.SetWorld(GetWorldTransform(Entity(h,const_cast<Scene*>(this))));
            auto validateSlots = [&](const MeshDefinition& mesh) {
                for (const auto& slot : mesh.Slots) {
                    const auto override = binding.Materials.find(slot.ID);
                    const auto& path = override == binding.Materials.end() ? slot.Material : override->second;
                    if (audit)
                        SceneRenderer::ValidateMaterial(audit->Material(path), presentation);
                    else
                        SceneRenderer::ValidateMaterial(ReadMaterial(Project::ResolveOwnedAsset(m_Assets->Root(), path)), presentation);
                }
            };
            if (audit) validateSlots(audit->VisitMesh(binding.Mesh));
            else validateSlots(ReadMeshAsset(m_Assets->Root(), binding.Mesh).Definition);
        }
    }
    template <>
    void Scene::OnComponentAdded<DirectionalLightComponent>(Entity, DirectionalLightComponent &)
    {
    }
    template<> void Scene::OnComponentAdded<PointLightComponent>(Entity,PointLightComponent&) {}
    template<> void Scene::OnComponentAdded<SpotLightComponent>(Entity,SpotLightComponent&) {}
    template<> void Scene::OnComponentAdded<RectLightComponent>(Entity,RectLightComponent&) {}
    template<> void Scene::OnComponentAdded<ReflectionProbeComponent>(Entity,ReflectionProbeComponent&) {}
    template<> void Scene::OnComponentAdded<JointAttachmentComponent>(Entity,JointAttachmentComponent&) {}
    template<> void Scene::OnComponentAdded<MeshRendererComponent>(Entity,MeshRendererComponent&) {}
    template<> void Scene::OnComponentAdded<StaticCollider3DComponent>(Entity, StaticCollider3DComponent&) { m_Physics3DDirty = true; }
    template<> void Scene::OnComponentAdded<CharacterControllerComponent>(Entity, CharacterControllerComponent&) { m_Physics3DDirty = true; }
    template<> void Scene::OnComponentAdded<CapsuleProbe3DComponent>(Entity, CapsuleProbe3DComponent&) { m_Physics3DDirty = true; }
    template<> void Scene::OnComponentAdded<UICanvasComponent>(Entity,UICanvasComponent&) {}
    template<> void Scene::OnComponentAdded<UIRectComponent>(Entity,UIRectComponent&) {}
    template<> void Scene::OnComponentAdded<UILayoutComponent>(Entity,UILayoutComponent&) {}
    template<> void Scene::OnComponentAdded<UITextStyleComponent>(Entity,UITextStyleComponent&) {}
    template<> void Scene::OnComponentAdded<UINineSliceComponent>(Entity,UINineSliceComponent&) {}
    template<> void Scene::OnComponentAdded<UIButtonComponent>(Entity,UIButtonComponent&) {}
    template<> void Scene::OnComponentAdded<UIRadioGroupComponent>(Entity,UIRadioGroupComponent&) {}
    template<> void Scene::OnComponentAdded<UIProgressComponent>(Entity,UIProgressComponent&) {}
    template<> void Scene::OnComponentAdded<UIAppearanceComponent>(Entity,UIAppearanceComponent&) {}
    template<> void Scene::OnComponentAdded<UITextEntryComponent>(Entity,UITextEntryComponent&) {}
    template<> void Scene::OnComponentAdded<UITabsComponent>(Entity,UITabsComponent&) {}
    template<> void Scene::OnComponentAdded<UITabComponent>(Entity,UITabComponent&) {}
    template<> void Scene::OnComponentAdded<UITooltipComponent>(Entity,UITooltipComponent&) {}
    template<> void Scene::OnComponentAdded<UIDropdownComponent>(Entity,UIDropdownComponent&) {}
    template<> void Scene::OnComponentAdded<UIScrollViewComponent>(Entity,UIScrollViewComponent&) {}
    template<> void Scene::OnComponentAdded<UISliderComponent>(Entity,UISliderComponent&) {}
    template<typename T>

	void Scene::OnComponentAdded(Entity entity, T& component)
	{
		static_assert(sizeof(T) == 0);
	}

	template<>
	void Scene::OnComponentAdded<IDComponent>(Entity entity, IDComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<TransformComponent>(Entity entity, TransformComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<CameraComponent>(Entity entity, CameraComponent& component)
	{
		if (m_ViewportWidth > 0 && m_ViewportHeight > 0)
			component.Camera.SetViewportSize(m_ViewportWidth, m_ViewportHeight);
	}

	template<>
	void Scene::OnComponentAdded<ScriptComponent>(Entity entity, ScriptComponent& component)
	{
	}

    template<> void Scene::OnComponentAdded<AudioSourceComponent>(Entity, AudioSourceComponent&) {}

	template<>
	void Scene::OnComponentAdded<SpriteRendererComponent>(Entity entity, SpriteRendererComponent& component)
	{
	}

    template<> void Scene::OnComponentAdded<SpriteAnimationComponent>(Entity entity, SpriteAnimationComponent& component) {component.ResetRuntime();}

	template<>
	void Scene::OnComponentAdded<CircleRendererComponent>(Entity entity, CircleRendererComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<TagComponent>(Entity entity, TagComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<NativeScriptComponent>(Entity entity, NativeScriptComponent& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<Rigidbody2DComponent>(Entity entity, Rigidbody2DComponent& component)
	{
		component.RuntimeBody = nullptr;
	}

	template<>
	void Scene::OnComponentAdded<BoxCollider2DComponent>(Entity entity, BoxCollider2DComponent& component)
	{
		component.RuntimeFixture = nullptr;
	}

	template<>
	void Scene::OnComponentAdded<CircleCollider2DComponent>(Entity entity, CircleCollider2DComponent& component)
	{
		component.RuntimeFixture = nullptr;
	}

	template<>
	void Scene::OnComponentAdded<TextComponent>(Entity entity, TextComponent& component)
	{
	}

}
