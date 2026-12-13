#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
namespace Hazel {
	enum class ScriptFieldType
	{
		None = 0,
		Float, Double,
		Bool, Char, Byte, Short, Int, Long,
		UByte, UShort, UInt, ULong,
		Vector2, Vector3, Vector4,
		Entity, Prefab, Sprite, SpriteAnimation
	};

	struct ScriptField
	{
		ScriptFieldType Type = ScriptFieldType::None;
		std::string Name;

		};

	// ScriptField + data storage
	struct ScriptFieldInstance
	{
		ScriptField Field;
        std::string AssetReference;
        uint64_t AssetID = 0;
        void* Storage() {return Field.Type==ScriptFieldType::Prefab?static_cast<void*>(&AssetReference):Field.Type==ScriptFieldType::Sprite || Field.Type==ScriptFieldType::SpriteAnimation?static_cast<void*>(this):m_Buffer;}
        const void* Storage() const {return Field.Type==ScriptFieldType::Prefab?static_cast<const void*>(&AssetReference):Field.Type==ScriptFieldType::Sprite || Field.Type==ScriptFieldType::SpriteAnimation?static_cast<const void*>(this):m_Buffer;}

		ScriptFieldInstance()
		{
			memset(m_Buffer, 0, sizeof(m_Buffer));
		}
		template<typename T>
		T GetValue() const
		{
			static_assert(sizeof(T) <= 16, "Type too large!");
			T value{};
			std::memcpy(&value, m_Buffer, sizeof(T));
			return value;
		}

		template<typename T>
		void SetValue(T value)
		{
			static_assert(sizeof(T) <= 16, "Type too large!");
			std::memset(m_Buffer, 0, sizeof(m_Buffer));
			std::memcpy(m_Buffer, &value, sizeof(T));
		}
	private:
		uint8_t m_Buffer[16];

		friend class ScriptEngine;
		friend class ScriptInstance;
	};

	using ScriptFieldMap = std::unordered_map<std::string, ScriptFieldInstance>;

}
