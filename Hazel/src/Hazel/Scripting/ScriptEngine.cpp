// Modified in this fork from TheCherno/Hazel 1feb705.
#include "hzpch.h"
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Core/Resources.h"
#include "ScriptEngine.h"
#include "ScriptInitializationError.h"
#include "ScriptGlue.h"
#include <Coral/HostInstance.hpp>
#include <Coral/GC.hpp>
#include <set>
#include "Hazel/Utils/FileWatcher.h"

#include <atomic>
#include <limits>
#include <stdexcept>

#include "Hazel/Core/Application.h"
#include "Hazel/Core/Timer.h"
#include "Hazel/Core/Buffer.h"
#include "Hazel/Core/FileSystem.h"

#include "Hazel/Project/Project.h"

namespace Hazel {
    static RuntimeSession* s_RuntimeSession = nullptr;
    static thread_local uint64_t s_ExecutingEntity=0;
    struct ScriptInvocation {uint64_t Previous;explicit ScriptInvocation(uint64_t id):Previous(s_ExecutingEntity){s_ExecutingEntity=id;}~ScriptInvocation(){s_ExecutingEntity=Previous;}};
    static const std::thread::id s_RuntimeThread = std::this_thread::get_id();
    uint64_t ScriptEngine::GetExecutingEntity(){return std::this_thread::get_id()==s_RuntimeThread?s_ExecutingEntity:0;}
    RuntimeSession* ScriptEngine::GetRuntimeSession() {
        // Reject managed worker requests before observing the borrowed owner.
        return std::this_thread::get_id() == s_RuntimeThread ? s_RuntimeSession : nullptr;
    }
    void ScriptEngine::SetRuntimeSession(RuntimeSession* session) {
        if (std::this_thread::get_id() != s_RuntimeThread) throw std::logic_error("Runtime session binding requires the main thread");
        s_RuntimeSession = session;
    }

	static std::unordered_map<std::string, ScriptFieldType> s_ScriptFieldTypeMap =
	{
		{ "System.Single", ScriptFieldType::Float },
		{ "System.Double", ScriptFieldType::Double },
		{ "System.Boolean", ScriptFieldType::Bool },
		{ "System.Char", ScriptFieldType::Char },
		{ "System.Int16", ScriptFieldType::Short },
		{ "System.Int32", ScriptFieldType::Int },
		{ "System.Int64", ScriptFieldType::Long },
		{ "System.SByte", ScriptFieldType::Byte },
		{ "System.Byte", ScriptFieldType::UByte },
		{ "System.UInt16", ScriptFieldType::UShort },
		{ "System.UInt32", ScriptFieldType::UInt },
		{ "System.UInt64", ScriptFieldType::ULong },

		{ "Hazel.Vector2", ScriptFieldType::Vector2 },
		{ "Hazel.Vector3", ScriptFieldType::Vector3 },
		{ "Hazel.Vector4", ScriptFieldType::Vector4 },

		{ "Hazel.Entity", ScriptFieldType::Entity },
        { "Hazel.Prefab", ScriptFieldType::Prefab },
        { "Hazel.Sprite", ScriptFieldType::Sprite },
        { "Hazel.SpriteAnimation", ScriptFieldType::SpriteAnimation },
	};

	namespace {
        enum class Operation : int32_t { Discover, Construct, Create, Update, Destroy, Contact,
            Sensor, Marker, Read, Write, Invoke, Retire };

        // Shared with RuntimeBridge.Call. All strings are borrowed UTF-8.
        struct Call {
            uint64_t Id = 0, Other = 0, Tick = 0;
            const char* Name = nullptr;
            const char* Text = nullptr;
            void* Value = nullptr;
            int (*Emit)(void*, const char*, const char*, const char*) = nullptr;
            void* Owner = nullptr;
            float Delta = 0;
            int32_t Flag = 0;
        };
        static_assert(sizeof(Call)==72 && offsetof(Call, Delta)==64);
        using Dispatch = int (*)(Operation, Call*);

        thread_local std::string s_Error;
        bool s_Retained = false;
        // CoreCLR treats a Windows drive prefix with a forward slash as relative.
        // Keep native separators at the host boundary, including private .NET probing.
        std::string HostDirectory(const std::filesystem::path& path) {
            return std::filesystem::absolute(path).make_preferred().u8string();
        }

        struct ProcessHost {
            Coral::HostInstance Host;
            std::set<unsigned> Slots;
            ProcessHost() {
                Coral::HostSettings settings;
                auto directory = FileSystem::GetEnvironmentPath("HAZEL_CORAL");
                if (directory.empty()) directory = Resources::Resolve("Scripts");
                settings.CoralDirectory = HostDirectory(directory);
                settings.DotnetRoot = HostDirectory(Resources::Get().DotnetRoot);
                settings.ExceptionCallback = [](std::string_view message) { s_Error.assign(message); };
                settings.MessageCallback = [](std::string_view message, Coral::MessageLevel level) {
                    if (level == Coral::MessageLevel::Error) s_Error.assign(message);
                };
                if (Host.Initialize(settings) != Coral::CoralInitStatus::Success)
                    throw std::runtime_error("Cannot initialize Coral with private .NET 10 at " + settings.DotnetRoot + " " + s_Error);
            }
            ~ProcessHost() { Host.Shutdown(); }
        };
        std::shared_ptr<ProcessHost> GetHost() {
            static auto host = std::make_shared<ProcessHost>();
            return host;
        }
        void RequireReload() {
            if (s_Retained) throw std::runtime_error(ScriptEngine::ReloadWarning());
            if (std::this_thread::get_id()!=s_RuntimeThread || s_ExecutingEntity)
                throw std::logic_error("Script replacement requires a quiescent scene thread");
        }
        struct AssemblyGeneration {
            std::shared_ptr<ProcessHost> Process = GetHost();
            unsigned Slot = 0;
            Coral::AssemblyLoadContext Context;
            Dispatch Invoke = nullptr;
            explicit AssemblyGeneration(const std::filesystem::path& directory) {
                while (Process->Slots.count(Slot)) ++Slot;
                Context = Process->Host.CreateAssemblyLoadContext("Hazel" + std::to_string(Slot), HostDirectory(directory));
                if (Context.GetContextId()==-1) throw std::runtime_error("Cannot reserve Coral context");
                Process->Slots.insert(Slot);
            }
            ~AssemblyGeneration() {
                auto id = Context.GetContextId();
                if (Invoke) {
                    Call call;
                    Invoke(Operation::Retire, &call);
                    Invoke=nullptr;
                }
                auto& host = Process->Host;
                host.UnloadAssemblyLoadContext(Context);
                // Finalizable dynamic methods can precede the loader allocator.
                // Check each boundary once, never spin waiting for user code.
                Coral::GC::Collect();
                Coral::GC::WaitForPendingFinalizers();
                Coral::GC::Collect();
                if (host.IsAssemblyLoadContextCollected(id) == false) {
                    Coral::GC::WaitForPendingFinalizers();
                    Coral::GC::Collect();
                }
                if (host.IsAssemblyLoadContextCollected(id).value_or(false)) Process->Slots.erase(Slot);
                else {
                    s_Retained=true;
                    HZ_CORE_ERROR("{}", ScriptEngine::ReloadWarning());
                }
            }
        };
    }

    const char* ScriptEngine::ReloadWarning() {
        return s_Retained ? "A script or dependency retained a retired assembly. Further script reloads and project switches are blocked. Save your work and restart Hazelnut. Check background tasks, event subscriptions and serializer caches." : nullptr;
    }

    struct ScriptEngineData
    {
        ~ScriptEngineData() {
            ShuttingDown = true;
            AppAssemblyFileWatcher.reset();
        }
        Scope<AssemblyGeneration> Runtime;
        std::filesystem::path CoreAssemblyFilepath;
		std::filesystem::path AppAssemblyFilepath;

		std::unordered_map<std::string, Ref<ScriptClass>> EntityClasses;
		std::unordered_map<UUID, Ref<ScriptInstance>> EntityInstances;
		std::unordered_map<UUID, ScriptFieldMap> ReloadFields; // Live snapshots, never editor defaults.

		Scope<FileWatcher> AppAssemblyFileWatcher;
		std::atomic_bool AssemblyReloadPending{false};
		std::atomic_bool ShuttingDown{false};
		uint64_t Generation = 0;

        bool Initialized = false;
		// Runtime

		Scene* SceneContext = nullptr;
	};

	static Scope<ScriptEngineData> s_Data;
	static uint64_t s_Generation = 0;

	static void OnAppAssemblyFileSystemEvent(const std::filesystem::path&, FileWatchEvent change_type)
	{
		if (!s_Data || s_Data->ShuttingDown) return;
		if (change_type != FileWatchEvent::modified && change_type != FileWatchEvent::added && change_type != FileWatchEvent::renamed_new) return;
		if (s_Data->AssemblyReloadPending.exchange(true)) return;
		const auto generation = s_Data->Generation;
		if (auto* application = Application::TryGet()) {
			application->SubmitToMainThread([generation]() {
				if (!s_Data || s_Data->Generation != generation || s_Data->ShuttingDown) return;
				try { ScriptEngine::ReloadAssembly(); }
				catch (const std::exception& error) { HZ_CORE_ERROR("Assembly reload: {}", error.what()); }
				if (s_Data && s_Data->Generation == generation)
                    s_Data->AssemblyReloadPending = false;
            });
            HZ_CORE_TRACE("Queued script reload for generation {}", generation);
        } else s_Data->AssemblyReloadPending = false; // Hosts without an application explicitly call ReloadAssembly.
	}

    ScriptAssemblyCandidate::ScriptAssemblyCandidate()=default;
    ScriptAssemblyCandidate::~ScriptAssemblyCandidate()=default;
    Scope<ScriptAssemblyCandidate> ScriptEngine::StageAssembly(const std::filesystem::path& applicationAssembly)
	{
		auto appPath = applicationAssembly;
		if (appPath.empty()) {
			if (!Project::GetActive()) throw std::logic_error("Scripting requires an active project");
			appPath = Project::GetAssetFileSystemPath(Project::GetActive()->GetConfig().ScriptModulePath);
		}
		if (!s_Data) {
			s_Data = CreateScope<ScriptEngineData>();
			s_Data->Generation = ++s_Generation;
		}
		RequireReload();
        Scope<ScriptAssemblyCandidate> candidate(new ScriptAssemblyCandidate());
        candidate->m_Data=PrepareDomain(Resources::Resolve("Scripts/Hazel-ScriptCore.dll"),appPath);
        candidate->m_Generation=s_Data->Generation;
        return candidate;
	}
    void ScriptEngine::ActivateBuild(const std::filesystem::path& staged, const Ref<Scene>& authored)
    {
        RequireReload();
        if (!Project::GetActive() || GetRuntimeSession() || (s_Data && s_Data->SceneContext))
            throw std::runtime_error("Return to Edit and retry Build Scripts.");
        const auto target = Project::ResolveOwnedAsset(Project::GetAssetDirectory(),
                                                       Project::GetActive()->GetConfig().ScriptModulePath);
        auto bytes = FileSystem::ReadFileBinary(staged);
        if (!bytes) throw std::runtime_error("Missing staged module. Retry Build Scripts.");
        if (!s_Data) {
            s_Data = CreateScope<ScriptEngineData>();
            s_Data->Generation = ++s_Generation;
        }
        std::filesystem::create_directories(target.parent_path());
        Scope<ScriptAssemblyCandidate> candidate(new ScriptAssemblyCandidate());
        candidate->m_Generation = s_Data->Generation;
        candidate->m_Data = PrepareDomain(Resources::Resolve("Scripts/Hazel-ScriptCore.dll"), target, &bytes);
        if (authored) for (const auto& name : RuntimeSession::RequiredScriptClasses(authored))
            if (!candidate->m_Data->EntityClasses.count(name))
                throw std::runtime_error("Build is missing " + name + ". Restore the class or correct the scene assignment.");
        // CommitAssembly checks generation and retention before this final fallible step.
        CommitAssembly(std::move(candidate), [&] {
            FileSystem::WriteFileAtomically(target, [&](std::ostream& out) {
                out.write(reinterpret_cast<const char*>(bytes.Data), bytes.Size);
            });
        });
    }

    void ScriptEngine::CommitAssembly(Scope<ScriptAssemblyCandidate> candidate,const std::function<void()>& beforeReplacement)
    {
        if(!candidate || !candidate->m_Data || !s_Data || candidate->m_Generation!=s_Data->Generation)
            throw std::runtime_error("Script environment changed after assembly staging; retry");
        RequireReload();
        if(beforeReplacement)beforeReplacement();
        s_Data->ShuttingDown=true;s_Data->AppAssemblyFileWatcher.reset();
        ReleaseDomainMetadata();
        s_Data=std::move(candidate->m_Data);
        s_Data->ShuttingDown=false;
    }
    void ScriptEngine::Init(const std::filesystem::path& applicationAssembly,const std::function<void()>& beforeReplacement)
    {
        CommitAssembly(StageAssembly(applicationAssembly),beforeReplacement);
    }

	void ScriptEngine::Shutdown()
	{
        if (auto* session = GetRuntimeSession()) session->Stop();
		if (!s_Data) return;
		s_Data->ShuttingDown = true;
		s_Data->AppAssemblyFileWatcher.reset();
		ReleaseDomainMetadata();

		s_Data.reset();
	}
	bool ScriptEngine::IsInitialized() { return s_Data && s_Data->Initialized; }
    void ScriptEngine::ClearApplicationAssembly()
    {
        if (!s_Data) return;
        if (s_Data->SceneContext) throw std::logic_error("Stop scripts before retiring the project domain");
        s_Data->ShuttingDown=true;
        s_Data->AppAssemblyFileWatcher.reset();
        ReleaseDomainMetadata();
        s_Data = CreateScope<ScriptEngineData>();
        s_Data->Generation=++s_Generation;
    }

    Scope<ScriptEngineData> ScriptEngine::PrepareDomain(const std::filesystem::path& corePath, const std::filesystem::path& appPath, const Buffer* staged)
	{
		ScopedBuffer core(FileSystem::ReadFileBinary(corePath)), app(staged ? Buffer::Copy(*staged) : FileSystem::ReadFileBinary(appPath));
		if (!core || !app) throw std::runtime_error("Missing or empty script assembly: " + corePath.generic_u8string() + " / " + appPath.generic_u8string());
        if (core.Size() == app.Size() && std::memcmp(core.As<const char>(), app.As<const char>(), core.Size()) == 0)
            throw std::runtime_error("Game module is ScriptCore: " + appPath.generic_u8string() +
                ". Set ScriptModulePath to your game DLL and rebuild trusted sources.");
		auto candidate = CreateScope<ScriptEngineData>();
		candidate->CoreAssemblyFilepath = corePath;
		candidate->AppAssemblyFilepath = appPath;
		candidate->Generation = ++s_Generation;
		candidate->ShuttingDown = true; // Candidate watcher cannot publish into the old session.
		RequireReload();
        s_Error.clear();
        candidate->Runtime = CreateScope<AssemblyGeneration>(std::filesystem::absolute(appPath).parent_path());
        auto& runtime = *candidate->Runtime;
        auto load = [&](ScopedBuffer& bytes, const std::filesystem::path& path) -> Coral::ManagedAssembly& {
            auto& assembly = runtime.Context.LoadAssemblyFromMemory(bytes.As<const std::byte>(), bytes.Size());
            if (assembly.GetLoadStatus()!=Coral::AssemblyLoadStatus::Success || !s_Error.empty())
                throw std::runtime_error("Invalid script assembly " + path.generic_u8string() + ". Replace or rebuild for .NET 10 with matching ScriptCore. " + s_Error);
            return assembly;
        };
        auto& api = load(core, corePath);
        const auto& bridge = api.GetLocalType("Hazel.RuntimeBridge");
        if (!bridge || !api.GetLocalType("Hazel.APIContractV1"))
            throw std::runtime_error("Incompatible ScriptCore. Rebuild with the matching .NET 10 tools.");
        ScriptGlue::RegisterFunctions(api);
        if (!s_Error.empty()) throw std::runtime_error("ScriptCore binding failed: " + s_Error);
        auto& game = load(app, appPath);
        runtime.Invoke = reinterpret_cast<Dispatch>(bridge.InvokeStaticMethod<int64_t>("EntryPoint"));
        if (!runtime.Invoke || !s_Error.empty()) throw std::runtime_error("Invalid ScriptCore entry point: " + s_Error);
        Call call;
        call.Owner = candidate.get();
        call.Name = game.GetName().data();
        call.Emit = [](void* owner, const char* name, const char* field, const char* type) -> int {
            try {
                if (std::strcmp(type,"error")==0) {
                    s_Error = std::string(name) + ": " + field;
                    return 1;
                }
                auto& classes = static_cast<ScriptEngineData*>(owner)->EntityClasses;
                if (!*field) {
                    auto script = CreateRef<ScriptClass>();
                    script->m_ClassName = name;
                    return classes.emplace(name, script).second;
                }
                auto it = s_ScriptFieldTypeMap.find(type);
                if (it!=s_ScriptFieldTypeMap.end())
                    classes.at(name)->m_Fields[field] = {it->second,field};
                return 1;
            } catch (...) { return 0; }
        };
        if (!runtime.Invoke(Operation::Discover,&call) || !s_Error.empty())
            throw std::runtime_error("Script discovery failed in " + appPath.generic_u8string() +
                ". Check sibling dependencies and rebuild with matching ScriptCore. " + s_Error);
        auto* owner = candidate.get();
        candidate->AppAssemblyFileWatcher = FileWatcher::Create(appPath, [owner](const auto& path, auto event) {
            if (!owner->ShuttingDown) OnAppAssemblyFileSystemEvent(path,event);
        });
        candidate->Initialized = true;
        return candidate;
    }

void ScriptEngine::ReplaceAssembly(const std::filesystem::path& core, const std::filesystem::path& app, bool preserveRuntime, const std::function<void()>& beforeReplacement)
	{
		// Fully load/reflect/validate and reserve the watcher before touching the old domain.
		auto candidate = PrepareDomain(core, app);
		Scene* scene = preserveRuntime ? s_Data->SceneContext : nullptr;
		candidate->SceneContext = scene;
		if (scene) {
			for (auto handle : scene->GetAllEntitiesWith<ScriptComponent>()) {
                Entity entity{handle, scene};
                const auto& name = entity.GetComponent<ScriptComponent>().ClassName;
                if (scene->IsEntityValid(entity.GetUUID()) && !name.empty() && !candidate->EntityClasses.count(name))
                    throw std::runtime_error("Cannot reload scripts for '" + entity.GetName() +
                        "': replacement is missing " + name + ". Restore the class or stop Play and change its assignment.");
            }
			candidate->ReloadFields = s_Data->ReloadFields;
			for (auto& [id, instance] : s_Data->EntityInstances)
				for (const auto& [name, field] : instance->GetScriptClass()->GetFields()) {
					if (field.Type == ScriptFieldType::None) continue;
					auto& saved = candidate->ReloadFields[id][name];
					saved.Field = { field.Type, name };
					if (!instance->GetFieldValueInternal(name, saved.m_Buffer, &saved)) throw std::invalid_argument("Cannot snapshot field " + name);
				}
		}
		// Project replacement stops the old scene only after validation, while its domain is still alive.
		if (beforeReplacement) beforeReplacement();
		s_Data->ShuttingDown = true;
		s_Data->AppAssemblyFileWatcher.reset(); // Join before changing the global owner/metadata.
		if(scene) { if(auto* session=GetRuntimeSession())session->CancelUIGestures(); scene->ResetUI(); scene->m_Stopping=true; scene->CancelPendingLifecycle(); OnRuntimeStop(); scene->CancelPendingLifecycle(); candidate->SceneContext=scene; }
        ReleaseDomainMetadata();
		s_Data = std::move(candidate);
        s_Data->ShuttingDown = false;
		if (scene) {
            scene->m_Stopping=false;
            scene->ClearCharacterCommands();
            scene->ClearAnimationMarkers();
            std::vector<UUID> ids; for(auto e:scene->GetAllEntitiesWith<ScriptComponent>()) ids.push_back(Entity{e,scene}.GetUUID());
            for(auto id:ids) if(scene->IsEntityValid(id)) OnCreateEntity(scene->GetEntityByUUID(id));
        }
	}

	void ScriptEngine::ReloadAssembly()
	{
		if (!IsInitialized()) throw std::runtime_error("Open a valid project before reloading scripts");
        try { ReplaceAssembly(s_Data->CoreAssemblyFilepath, s_Data->AppAssemblyFilepath, true); }
        catch (const ScriptInitializationError& error) {
            // Only recreation can fail this way. Preflight failures keep the old world.
            if (auto* session = GetRuntimeSession()) session->FailInitialization(error);
            throw;
        }
	}

	void ScriptEngine::OnRuntimeStart(Scene* scene)
	{
		if (s_Data) s_Data->SceneContext = scene;
	}

	bool ScriptEngine::EntityClassExists(const std::string& fullClassName)
	{
		return s_Data && s_Data->EntityClasses.find(fullClassName) != s_Data->EntityClasses.end();
	}

	void ScriptEngine::OnCreateEntity(Entity entity)
	{
		const auto& sc = entity.GetComponent<ScriptComponent>();
		if (ScriptEngine::EntityClassExists(sc.ClassName))
		{
			UUID entityID = entity.GetUUID();
            if(s_Data->EntityInstances.count(entityID)) return;

			Ref<ScriptInstance> instance = CreateRef<ScriptInstance>(s_Data->EntityClasses[sc.ClassName], entity);
			s_Data->EntityInstances[entityID] = instance;

			// Authored values belong to this scene; live reload snapshots are separate.
			ScriptFieldMap fieldMap = GetScriptFieldMap(entity);
			if (auto snapshots = s_Data->ReloadFields.find(entityID); snapshots != s_Data->ReloadFields.end())
				for (const auto& [name, field] : snapshots->second) fieldMap[name] = field;
			for (const auto& [name, fieldInstance] : fieldMap)
				if (auto known = instance->GetScriptClass()->GetFields().find(name);
					known != instance->GetScriptClass()->GetFields().end() && known->second.Type == fieldInstance.Field.Type)
					instance->SetFieldValueInternal(name, fieldInstance.m_Buffer, &fieldInstance);

			instance->InvokeOnCreate();
		}
	}

	void ScriptEngine::OnDestroyEntity(UUID entityID)
	{
		if (!s_Data) return;
		s_Data->ReloadFields.erase(entityID);
		auto instance = s_Data->EntityInstances.find(entityID);
		if (instance != s_Data->EntityInstances.end()) {
			auto owned=instance->second; s_Data->EntityInstances.erase(instance);
            owned->InvokeOnDestroy(); owned->Invalidate();
		}
	}

	void ScriptEngine::OnUpdateEntity(Entity entity, Timestep ts)
	{
		UUID entityUUID = entity.GetUUID();
		if (s_Data->EntityInstances.find(entityUUID) != s_Data->EntityInstances.end())
		{
			Ref<ScriptInstance> instance = s_Data->EntityInstances[entityUUID];
			instance->InvokeOnUpdate((float)ts);
		}
		else
		{
			HZ_CORE_ERROR("Could not find ScriptInstance for entity {}", static_cast<uint64_t>(entityUUID));
		}
	}

	Scene* ScriptEngine::GetSceneContext()
	{
		return std::this_thread::get_id()==s_RuntimeThread && s_Data ? s_Data->SceneContext : nullptr;
	}

	Ref<ScriptInstance> ScriptEngine::GetEntityScriptInstance(UUID entityID)
	{
		if (!s_Data) return nullptr;
		auto it = s_Data->EntityInstances.find(entityID);
		if (it == s_Data->EntityInstances.end())
			return nullptr;

		return it->second;
	}


	Ref<ScriptClass> ScriptEngine::GetEntityClass(const std::string& name)
	{
		if (!s_Data) return nullptr;
		if (s_Data->EntityClasses.find(name) == s_Data->EntityClasses.end())
			return nullptr;

		return s_Data->EntityClasses.at(name);
	}

	void ScriptEngine::OnRuntimeStop()
	{
		if (!s_Data) return;
		std::vector<UUID> ids;
        if(s_Data->SceneContext)ids=s_Data->SceneContext->OrderedForCleanup();
        else for(auto& [id,instance]:s_Data->EntityInstances)ids.push_back(id);
        for(auto id:ids) OnDestroyEntity(id);
        s_Data->SceneContext = nullptr;
		s_Data->EntityInstances.clear();
		s_Data->ReloadFields.clear();
	}

	std::unordered_map<std::string, Ref<ScriptClass>> ScriptEngine::GetEntityClasses()
	{
		return s_Data ? s_Data->EntityClasses : std::unordered_map<std::string, Ref<ScriptClass>>{};
	}

	ScriptFieldMap& ScriptEngine::GetScriptFieldMap(Entity entity)
	{
		if (!entity) throw std::logic_error("Script fields require a valid entity");

		UUID entityID = entity.GetUUID();
		return entity.m_Scene->m_ScriptFields[entityID];
	}

	void ScriptEngine::ReleaseDomainMetadata()
    {
        s_Data->Initialized = false;
        for (auto& [id, instance] : s_Data->EntityInstances) instance->Invalidate();
        s_Data->EntityInstances.clear();
        for (auto& [name, type] : s_Data->EntityClasses) {
            type->m_ClassName.clear();
            type->m_Fields.clear();
        }
        s_Data->EntityClasses.clear();
    }

    static bool Send(Operation op, Call& call) {
        ScriptInvocation invocation(call.Id);
        call.Emit = [](void* owner, const char* text, const char* detail, const char* type) -> int {
            try {
                if (*type) s_Error = std::string(text) + ": " + detail;
                else if (owner) static_cast<std::string*>(owner)->assign(text);
                return 1;
            } catch (...) { return 0; }
        };
        s_Error.clear();
        if (s_Data->Runtime->Invoke(op,&call)) return true;
        if (op != Operation::Construct && op != Operation::Create)
            HZ_CORE_ERROR("Managed exception {}", s_Error);
        return false;
    }

    static ScriptInitializationError InitializationError(const Call& call, const char* phase) {
        return ScriptInitializationError(fmt::format(
            "{} failed for {} on entity {} ({} generation {}): {}", phase, call.Name, call.Id,
            s_Data->AppAssemblyFilepath.filename().generic_u8string(), s_Data->Generation,
            s_Error.empty() ? "Managed initialization failed without exception details" : s_Error));
    }

    ScriptInstance::ScriptInstance(Ref<ScriptClass> scriptClass, Entity entity)
        : m_ScriptClass(scriptClass), m_EntityID(entity.GetUUID())
    {
        Call call{m_EntityID};
        call.Name = scriptClass->m_ClassName.c_str();
        if (!Send(Operation::Construct,call)) throw InitializationError(call, "Script constructor");
    }

    ScriptInstance::~ScriptInstance() { Invalidate(); }
    void ScriptInstance::Invalidate() {
        m_Created = false;
        m_ScriptClass.reset();
    }

    int ScriptClass::InvokeStatic(const std::string& method, const char* argument) const {
        if (!IsValid()) throw std::logic_error("Retired script class");
        Call call;
        call.Name = method.c_str();
        call.Text = m_ClassName.c_str();
        call.Value = const_cast<char*>(argument);
        if (!Send(Operation::Invoke,call)) throw std::runtime_error(s_Error);
        return call.Flag;
    }
    void ScriptInstance::Invoke(const std::string& method) {
        if (!IsValid()) throw std::logic_error("Retired script instance");
        Call call{m_EntityID};
        call.Name = method.c_str();
        if (!Send(Operation::Invoke,call)) throw std::runtime_error(s_Error);
    }

    void ScriptInstance::InvokeOnCreate() {
        if (!IsValid() || m_Created) return;
        Call call{m_EntityID};
        call.Name = m_ScriptClass->m_ClassName.c_str();
        if (!Send(Operation::Create,call)) throw InitializationError(call, "OnCreate");
        m_Created = true;
    }
    void ScriptInstance::InvokeOnDestroy() {
        if (!m_Created) return;
        m_Created = false;
        Call call{m_EntityID};
        Send(Operation::Destroy,call);
    }
    void ScriptInstance::InvokeOnUpdate(float ts) {
        if (!m_Created) return;
        Call call{m_EntityID};
        call.Delta = ts;
        Send(Operation::Update,call);
    }
    void ScriptInstance::InvokeOnBodyContact(uint64_t other, uint64_t tick, bool began) {
        if (!m_Created) return;
        Call call{m_EntityID,other,tick};
        call.Flag = began;
        Send(Operation::Contact,call);
    }
    void ScriptInstance::InvokeOnSensor(uint64_t actor, uint64_t tick, bool entered) {
        if (!m_Created) return;
        Call call{m_EntityID,actor,tick};
        call.Flag = entered;
        Send(Operation::Sensor,call);
    }
    void ScriptInstance::InvokeOnAnimationMarker(const std::string& name, const std::string& clip,
                                                  uint64_t source, uint64_t tick) {
        if (!m_Created) return;
        Call call{m_EntityID,source,tick,name.c_str(),clip.c_str()};
        Send(Operation::Marker,call);
    }

    bool ScriptInstance::GetFieldValueInternal(const std::string& name, void* buffer, ScriptFieldInstance* snapshot) {
        if (!IsValid() || !m_ScriptClass->GetFields().count(name)) return false;
        Call call{m_EntityID};
        call.Name = name.c_str();
        call.Value = buffer;
        auto type = m_ScriptClass->GetFields().at(name).Type;
        if (type==ScriptFieldType::Prefab || type==ScriptFieldType::Sprite || type==ScriptFieldType::SpriteAnimation) {
            // Scalar callers supply only 16 bytes. Asset fields require their typed owner.
            if (!snapshot) return false;
            call.Owner = &snapshot->AssetReference;
            if (!Send(Operation::Read,call)) return false;
            snapshot->AssetID = call.Other;
            return true;
        }
        return Send(Operation::Read,call);
    }

    bool ScriptInstance::SetFieldValueInternal(const std::string& name, const void* value, const ScriptFieldInstance* snapshot) {
        if (!IsValid() || !m_ScriptClass->GetFields().count(name)) return false;
        Call call{m_EntityID};
        call.Name = name.c_str();
        call.Value = const_cast<void*>(value);
        auto type = m_ScriptClass->GetFields().at(name).Type;
        if (type==ScriptFieldType::Prefab || type==ScriptFieldType::Sprite || type==ScriptFieldType::SpriteAnimation) {
            if (!snapshot) return false;
            call.Text = snapshot->AssetReference.c_str();
            call.Other = snapshot->AssetID;
        }
        return Send(Operation::Write,call);
    }
}
