// Modified in this fork from TheCherno/Hazel 1feb705.
#pragma once

#include "Hazel/Scene/Scene.h"
#include "Hazel/Scripting/ScriptField.h"
#include "Hazel/Scene/Entity.h"

#include <filesystem>
#include <functional>
#include <string>
#include <map>
#include <cstring>
#include <cstddef>
#include <cstdint>

namespace Hazel {
	struct ScriptEngineData;
    struct Buffer;
    class ScriptAssemblyCandidate
    {
    public:
        ~ScriptAssemblyCandidate();
    private:
        ScriptAssemblyCandidate();
        Scope<ScriptEngineData> m_Data;
        uint64_t m_Generation=0;
        friend class ScriptEngine;
    };
    class RuntimeSession;


	class ScriptClass
	{
	public:
		bool IsValid() const { return !m_ClassName.empty(); }
        int InvokeStatic(const std::string& method, const char* argument = nullptr) const;
        const std::map<std::string, ScriptField>& GetFields() const { return m_Fields; }
	private:
		std::string m_ClassName;

		std::map<std::string, ScriptField> m_Fields;

		friend class ScriptInstance;
        friend class ScriptEngine;
	};

	class ScriptInstance
	{
	public:
		ScriptInstance(Ref<ScriptClass> scriptClass, Entity entity);
		~ScriptInstance();

		void InvokeOnCreate();
        void InvokeOnDestroy();
		void InvokeOnUpdate(float ts);
        void InvokeOnBodyContact(uint64_t other, uint64_t tick, bool began);
        void InvokeOnSensor(uint64_t actor, uint64_t tick, bool entered);
        void InvokeOnAnimationMarker(const std::string& name, const std::string& clip, uint64_t source, uint64_t tick);

		Ref<ScriptClass> GetScriptClass() { return m_ScriptClass; }

		template<typename T>
		T GetFieldValue(const std::string& name)
		{
			static_assert(sizeof(T) <= 16, "Type too large!");

			alignas(std::max_align_t) uint8_t buffer[16]{};
			bool success = GetFieldValueInternal(name, buffer);
			if (!success)
				return T();

			T value{};
			std::memcpy(&value, buffer, sizeof(T));
			return value;
		}

		template<typename T>
		void SetFieldValue(const std::string& name, T value)
		{
			static_assert(sizeof(T) <= 16, "Type too large!");

			alignas(std::max_align_t) uint8_t buffer[16]{};
            std::memcpy(buffer, &value, sizeof(T));
            SetFieldValueInternal(name, buffer);
		}

		bool IsValid() const { return m_ScriptClass && m_ScriptClass->IsValid(); }
        void Invoke(const std::string& method);
    private:
		void Invalidate();
		bool GetFieldValueInternal(const std::string& name, void* buffer, ScriptFieldInstance* snapshot = nullptr);
		bool SetFieldValueInternal(const std::string& name, const void* value, const ScriptFieldInstance* snapshot = nullptr);
	private:
		Ref<ScriptClass> m_ScriptClass;

		bool m_Created = false;
        uint64_t m_EntityID=0;


		friend class ScriptEngine;
		friend struct ScriptFieldInstance;
	};

	class ScriptEngine
	{
	public:
		static void Init(const std::filesystem::path& applicationAssembly = {}, const std::function<void()>& beforeReplacement = {});
        static void ActivateBuild(const std::filesystem::path& staged, const Ref<Scene>& authored);
        static Scope<ScriptAssemblyCandidate> StageAssembly(const std::filesystem::path& applicationAssembly);
        static void CommitAssembly(Scope<ScriptAssemblyCandidate> candidate,const std::function<void()>& beforeReplacement = {});
		static void Shutdown();
        // Retire project metadata/watcher while keeping CoreCLR reusable.
        static void ClearApplicationAssembly();
		static bool IsInitialized();

		static const char* ReloadWarning();
        static void ReloadAssembly();

		static void OnRuntimeStart(Scene* scene);
		static void OnRuntimeStop();

		static bool EntityClassExists(const std::string& fullClassName);
		static void OnCreateEntity(Entity entity);
		static void OnDestroyEntity(UUID entityID);
		static void OnUpdateEntity(Entity entity, Timestep ts);

		static Scene* GetSceneContext();
        // Borrowed until session Stop; never retained by managed code.
        static RuntimeSession* GetRuntimeSession();
        static uint64_t GetExecutingEntity(); // current main-thread managed lifecycle callback only

		static Ref<ScriptInstance> GetEntityScriptInstance(UUID entityID);

		static Ref<ScriptClass> GetEntityClass(const std::string& name);
		static std::unordered_map<std::string, Ref<ScriptClass>> GetEntityClasses();
		static ScriptFieldMap& GetScriptFieldMap(Entity entity);

		private:
		static void SetRuntimeSession(RuntimeSession* session);
        friend class RuntimeSession;
        static void ReleaseDomainMetadata();
		static Scope<ScriptEngineData> PrepareDomain(const std::filesystem::path& core, const std::filesystem::path& app, const Buffer* staged = nullptr);
		static void ReplaceAssembly(const std::filesystem::path& core, const std::filesystem::path& app, bool preserveRuntime, const std::function<void()>& beforeReplacement = {});

		friend class ScriptClass;
		friend class ScriptGlue;
	};

	namespace Utils {

		inline const char* ScriptFieldTypeToString(ScriptFieldType fieldType)
		{
			switch (fieldType)
			{
				case ScriptFieldType::None:    return "None";
				case ScriptFieldType::Float:   return "Float";
				case ScriptFieldType::Double:  return "Double";
				case ScriptFieldType::Bool:    return "Bool";
				case ScriptFieldType::Char:    return "Char";
				case ScriptFieldType::Byte:    return "Byte";
				case ScriptFieldType::Short:   return "Short";
				case ScriptFieldType::Int:     return "Int";
				case ScriptFieldType::Long:    return "Long";
				case ScriptFieldType::UByte:   return "UByte";
				case ScriptFieldType::UShort:  return "UShort";
				case ScriptFieldType::UInt:    return "UInt";
				case ScriptFieldType::ULong:   return "ULong";
				case ScriptFieldType::Vector2: return "Vector2";
				case ScriptFieldType::Vector3: return "Vector3";
				case ScriptFieldType::Vector4: return "Vector4";
				case ScriptFieldType::Entity:  return "Entity";
                case ScriptFieldType::Prefab: return "Prefab";
                case ScriptFieldType::Sprite: return "Sprite";
                case ScriptFieldType::SpriteAnimation: return "SpriteAnimation";
			}
			HZ_CORE_ASSERT(false, "Unknown ScriptFieldType");
			return "None";
		}

		inline ScriptFieldType ScriptFieldTypeFromString(std::string_view fieldType)
		{
			if (fieldType == "None")    return ScriptFieldType::None;
			if (fieldType == "Float")   return ScriptFieldType::Float;
			if (fieldType == "Double")  return ScriptFieldType::Double;
			if (fieldType == "Bool")    return ScriptFieldType::Bool;
			if (fieldType == "Char")    return ScriptFieldType::Char;
			if (fieldType == "Byte")    return ScriptFieldType::Byte;
			if (fieldType == "Short")   return ScriptFieldType::Short;
			if (fieldType == "Int")     return ScriptFieldType::Int;
			if (fieldType == "Long")    return ScriptFieldType::Long;
			if (fieldType == "UByte")   return ScriptFieldType::UByte;
			if (fieldType == "UShort")  return ScriptFieldType::UShort;
			if (fieldType == "UInt")    return ScriptFieldType::UInt;
			if (fieldType == "ULong")   return ScriptFieldType::ULong;
			if (fieldType == "Vector2") return ScriptFieldType::Vector2;
			if (fieldType == "Vector3") return ScriptFieldType::Vector3;
			if (fieldType == "Vector4") return ScriptFieldType::Vector4;
			if (fieldType == "Entity")  return ScriptFieldType::Entity;
            if (fieldType == "Prefab") return ScriptFieldType::Prefab;
            if (fieldType == "Sprite") return ScriptFieldType::Sprite;
            if (fieldType == "SpriteAnimation") return ScriptFieldType::SpriteAnimation;

			throw std::invalid_argument("Unknown stored ScriptFieldType: " + std::string(fieldType));
		}

	}

}
