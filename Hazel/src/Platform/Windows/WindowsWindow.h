// Modified in this independent fork of TheCherno/Hazel.
#pragma once

#include "Hazel/Core/Window.h"
#include "Hazel/Renderer/Resources/GraphicsContext.h"

#include <GLFW/glfw3.h>
#include <memory>

namespace Hazel {
    class WindowsCaption;

    class WindowsWindow : public Window
    {
    public:
        WindowsWindow(const WindowProps& props);
        virtual ~WindowsWindow();

        void OnUpdate() override;

        inline unsigned int GetWidth() const override { return m_Data.Width; }
        inline unsigned int GetHeight() const override { return m_Data.Height; }

        // Window attributes
        inline void SetEventCallback(const EventCallbackFn& callback) override { m_Data.EventCallback = callback; }
        inline void* GetNativeWindow() const override { return m_Window; };
        void SetVSync(bool enabled) override;
        void SetTitle(const std::string& title) override;
        void RequestClose() override;
        void SetCustomCaption(bool requested) override;
        void UseNativeCaption(const std::string& reason) override;
        bool IsVSync() const override;

    protected:
        void ReadNormalPlacement(WindowPlacement& value) const override;
    private:
        virtual void Init(const WindowProps& props);
        virtual void Shutdown();
    private:
        Scope<WindowsCaption> m_Caption;
        GLFWwindow* m_Window;
        Scope<GraphicsContext> m_Context;

        struct WindowData
        {
            std::string Title;
            unsigned int Width, Height;
            bool VSync;

            EventCallbackFn EventCallback;
        };

        WindowData m_Data;
    };

}