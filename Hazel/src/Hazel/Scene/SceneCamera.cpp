// Modified in this fork from TheCherno/Hazel 1feb705.
#include "hzpch.h"
#include "SceneCamera.h"
#include "Hazel/Renderer/Cameras/PerspectiveProjection.h"
#include "Hazel/Renderer/Cameras/OrthographicProjection.h"

#include <glm/gtc/matrix_transform.hpp>

namespace Hazel {

	SceneCamera::SceneCamera()
	{
		RecalculateProjection();
	}

	void SceneCamera::SetPerspective(float verticalFOV, float nearClip, float farClip)
	{
		m_ProjectionType = ProjectionType::Perspective;
		m_PerspectiveFOV = verticalFOV;
		m_PerspectiveNear = nearClip;
		m_PerspectiveFar = farClip;
		RecalculateProjection();
	}

	void SceneCamera::SetOrthographic(float size, float nearClip, float farClip)
	{
		m_ProjectionType = ProjectionType::Orthographic;
		m_OrthographicSize = size;
		m_OrthographicNear = nearClip;
		m_OrthographicFar = farClip;
		RecalculateProjection();
	}

	void SceneCamera::SetViewportSize(uint32_t width, uint32_t height)
	{
		// A minimized viewport must keep the last valid camera projection.
		if (!width || !height)
			return;
		m_AspectRatio = (float)width / (float)height;
		RecalculateProjection();
	}

	void SceneCamera::SetPhysicalCamera(const std::optional<PhysicalCamera>& camera)
	{
		if (camera)
			camera->Validate();
		m_PhysicalCamera = camera;
		RecalculateProjection();
	}

	float SceneCamera::GetEffectivePerspectiveVerticalFOV() const
	{
		return m_PhysicalCamera && m_PhysicalCamera->LensProjection
			? float(m_PhysicalCamera->VerticalFOV(m_AspectRatio)) : m_PerspectiveFOV;
	}

	void SceneCamera::RecalculateProjection()
	{
		if (m_ProjectionType == ProjectionType::Perspective)
		{
			m_Projection = PerspectiveProjection::Matrix(GetEffectivePerspectiveVerticalFOV(),
				m_AspectRatio, m_PerspectiveNear, m_PerspectiveFar);
		}
		else
		{
			float orthoLeft = -m_OrthographicSize * m_AspectRatio * 0.5f;
			float orthoRight = m_OrthographicSize * m_AspectRatio * 0.5f;
			float orthoBottom = -m_OrthographicSize * 0.5f;
			float orthoTop = m_OrthographicSize * 0.5f;

			m_Projection = OrthographicProjection::Matrix(orthoLeft, orthoRight,
				orthoBottom, orthoTop, m_OrthographicNear, m_OrthographicFar);
		}

	}

}
