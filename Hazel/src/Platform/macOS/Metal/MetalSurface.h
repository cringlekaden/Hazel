#pragma once
#include <cstdint>
#include <memory>
struct GLFWwindow;
namespace CA { class MetalLayer; }
namespace MTL { class Device; }
namespace Hazel {
struct MetalSurfaceSize { uint32_t Width=0, Height=0, LogicalWidth=0, LogicalHeight=0; double Scale=1; bool Visible=false; };
// Keep automatic layer residency through the last pending viewport.
std::shared_ptr<CA::MetalLayer> AttachMetalLayer(GLFWwindow* window, MTL::Device* device);
void DetachMetalLayer(GLFWwindow* window, CA::MetalLayer* layer);
MetalSurfaceSize UpdateMetalLayer(GLFWwindow* window, CA::MetalLayer* layer);
}
