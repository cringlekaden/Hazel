// Modified in this fork (final whitespace) from TheCherno/Hazel 1feb705.
#include "hzpch.h"
#include "Entity.h"

namespace Hazel {

	Entity::Entity(entt::entity handle, Scene* scene)
		: m_EntityHandle(handle), m_Scene(scene)
	{
	}

}
