#include "hzpch.h"
#include "Hazel/Core/Window.h"
#include <GLFW/glfw3.h>
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/MacOSWindow.h"
#endif
namespace Hazel {
    void Window::PollStartupEvents() { glfwPollEvents(); }
    void Window::SetCustomCaption(bool requested) {
        m_CaptionState={requested,false,requested?"Native WM decorations retained: this platform has no complete custom-caption bridge":"Native decorations"};
        m_CaptionLayout={};
    }
    void Window::Minimize() {glfwIconifyWindow(static_cast<GLFWwindow*>(GetNativeWindow()));}
    void Window::ToggleMaximize() {
        auto w=static_cast<GLFWwindow*>(GetNativeWindow());GetPlacement();
        if(glfwGetWindowAttrib(w,GLFW_MAXIMIZED))glfwRestoreWindow(w);else glfwMaximizeWindow(w);
    }
    std::pair<unsigned int,unsigned int> Window::GetFramebufferSize() const {int width=0,height=0;glfwGetFramebufferSize(static_cast<GLFWwindow*>(GetNativeWindow()),&width,&height);return {static_cast<unsigned int>(std::max(0,width)),static_cast<unsigned int>(std::max(0,height))};}
    void Window::SetFramebufferSize(unsigned width, unsigned height) {
        auto window = static_cast<GLFWwindow*>(GetNativeWindow());
        const auto pixels = GetFramebufferSize();
        int w, h; glfwGetWindowSize(window, &w, &h);
        if (!pixels.first || !pixels.second || !width || !height)
            throw std::invalid_argument("Cannot size a window with an empty framebuffer");
        const int pointsWide = std::max(1, int(std::lround(double(width)*w/pixels.first)));
        const int pointsHigh = std::max(1, int(std::lround(double(height)*h/pixels.second)));
        auto monitor = glfwGetPrimaryMonitor();
        if (monitor) {
            int x, y, workWidth, workHeight;
            glfwGetMonitorWorkarea(monitor, &x, &y, &workWidth, &workHeight);
            if (pointsWide >= workWidth || pointsHigh >= workHeight) {
#ifdef HZ_PLATFORM_MACOS
                SetBorderlessFramebufferWindow(window);
#else
                glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
#endif
                glfwGetMonitorPos(monitor, &x, &y);
                glfwSetWindowPos(window, x, y);
            }
        }
        glfwSetWindowSize(window, pointsWide, pointsHigh);
    }
    void Window::SetPointerCaptured(bool captured){glfwSetInputMode(static_cast<GLFWwindow*>(GetNativeWindow()),GLFW_CURSOR,captured?GLFW_CURSOR_DISABLED:GLFW_CURSOR_NORMAL);}
    bool Window::IsPointerCaptured() const{return glfwGetInputMode(static_cast<GLFWwindow*>(GetNativeWindow()),GLFW_CURSOR)==GLFW_CURSOR_DISABLED;}
    bool Window::IsFocused() const {return glfwGetWindowAttrib(static_cast<GLFWwindow*>(GetNativeWindow()),GLFW_FOCUSED)!=0;}

    std::vector<DisplayArea> Window::GetDisplayAreas() const {
        std::vector<DisplayArea> areas;
        int count = 0;
        auto monitors = glfwGetMonitors(&count);
        auto primary = glfwGetPrimaryMonitor();
        auto append = [&](GLFWmonitor *m) {
            DisplayArea d;
            float y;
            glfwGetMonitorWorkarea(m, &d.X, &d.Y, &d.Width, &d.Height);
            glfwGetMonitorContentScale(m, &d.Scale, &y);
            areas.push_back(d);
        };
        if (primary)
            append(primary);
        for (int i = 0; i < count; ++i)
            if (monitors[i] != primary)
                append(monitors[i]);
        return areas;
    }
    float Window::GetContentScale() const {
        float x = 1, y = 1;
        glfwGetWindowContentScale(static_cast<GLFWwindow *>(GetNativeWindow()), &x, &y);
        return x;
    }
    void Window::ReadNormalPlacement(WindowPlacement& value) const {
        auto w=static_cast<GLFWwindow*>(GetNativeWindow());
        glfwGetWindowPos(w,&value.X,&value.Y);glfwGetWindowSize(w,&value.Width,&value.Height);
    }
    WindowPlacement Window::GetPlacement() {
        auto w = static_cast<GLFWwindow *>(GetNativeWindow());
        const bool maximized = glfwGetWindowAttrib(w, GLFW_MAXIMIZED) != 0;
        if (!maximized && !glfwGetWindowAttrib(w, GLFW_ICONIFIED)) {
            ReadNormalPlacement(m_NormalPlacement);
            m_NormalPlacement.Scale = GetContentScale();
        }
        auto result = m_NormalPlacement;
        result.Maximized = maximized;
        return result;
    }
    void Window::RestorePlacement(const WindowPlacement &requested) {
        auto w = static_cast<GLFWwindow *>(GetNativeWindow());
        auto displays = GetDisplayAreas();
        int left = 0, top = 0, right = 0, bottom = 0;
        glfwGetWindowFrameSize(w, &left, &top, &right, &bottom);
        // GLFW positions describe the client area. Keep native title/resize chrome reachable.
        for (auto &area : displays) {
            area.X += left;
            area.Y += std::max(top, 24);
            area.Width = std::max(1, area.Width - left - right);
            area.Height = std::max(1, area.Height - std::max(top, 24) - bottom);
        }
        auto p = FitWindow(requested, displays);
        glfwRestoreWindow(w);
        glfwSetWindowSize(w, p.Width, p.Height);
        glfwSetWindowPos(w, p.X, p.Y);
        m_NormalPlacement = p;
        if (p.Maximized)
            glfwMaximizeWindow(w);
    }
} // namespace Hazel

namespace Hazel {
CaptionHit Window::GetCaptionPointerHit() const {
    double x=0,y=0;glfwGetCursorPos(static_cast<GLFWwindow*>(GetNativeWindow()),&x,&y);
    return m_CaptionLayout.Hit(float(x),float(y));
}
void Window::UseNativeCaption(const std::string& reason) {m_CaptionState.Custom=false;m_CaptionState.Reason=reason;m_CaptionLayout={};}
}
