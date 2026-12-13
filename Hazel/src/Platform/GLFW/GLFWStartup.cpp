#include "hzpch.h"
#ifndef HZ_PLATFORM_MACOS
#include "Hazel/Core/Window.h"
#include "Hazel/Project/ApplicationImage.h"
#include <GLFW/glfw3.h>
#ifdef HZ_PLATFORM_WINDOWS
#define GLFW_EXPOSE_NATIVE_WIN32
#else
#define GLFW_EXPOSE_NATIVE_X11
#endif
#include <GLFW/glfw3native.h>
#ifdef HZ_PLATFORM_LINUX
#include <X11/Xutil.h>
#endif

namespace Hazel {
    void Window::SetIcon(const TextureImage& image) {
        auto large = ResizeApplicationImage(image, 128, 128);
        auto icon32 = ResizeApplicationImage(large, 32, 32);
        auto tiny = ResizeApplicationImage(large, 16, 16);
        GLFWimage icons[] = {{128,128,large.Pixels.data()}, {32,32,icon32.Pixels.data()}, {16,16,tiny.Pixels.data()}};
        glfwSetWindowIcon(static_cast<GLFWwindow*>(GetNativeWindow()), 3, icons);
    }

    // One native paint, replaced by the first normal swap. Never load a shader
    // or pump a synthetic gameplay frame to display an image.
    void Window::ShowStartupImage(const TextureImage& source, bool banner) {
        auto* window = static_cast<GLFWwindow*>(GetNativeWindow());
        int w = 0, h = 0;
        glfwGetFramebufferSize(window, &w, &h);
        if (w <= 0 || h <= 0) return;
        const double width = banner ? std::min(660., w*.82) : w;
        const double scale = std::min(width/source.Width, double(h)/source.Height);
        const int iw = std::max(1, int(source.Width*scale));
        const int ih = std::max(1, int(source.Height*scale));
        auto image = ResizeApplicationImage(source, uint32_t(iw), uint32_t(ih));
        std::vector<uint32_t> pixels(size_t(w)*h, 0x10191c);
        for (int y = 0; y < ih; ++y)
            for (int x = 0; x < iw; ++x) {
                auto p = &image.Pixels[4*(size_t(y)*iw+x)];
                auto channel = [p](int i, unsigned bg) { return (p[i]*p[3]+bg*(255-p[3])+127)/255; };
                pixels[(size_t(y)+(h-ih)/2)*w+x+(w-iw)/2] =
                    (channel(0,16)<<16) | (channel(1,25)<<8) | channel(2,28);
            }
#ifdef HZ_PLATFORM_WINDOWS
        HWND handle = glfwGetWin32Window(window);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        auto dc = GetDC(handle);
        if (dc) {
            SetDIBitsToDevice(dc, 0, 0, w, h, 0, 0, 0, h, pixels.data(), &info, DIB_RGB_COLORS);
            ReleaseDC(handle, dc);
        }
#else
        auto* display = glfwGetX11Display();
        auto handle = glfwGetX11Window(window);
        XWindowAttributes attr{};
        if (!XGetWindowAttributes(display, handle, &attr)) return;
        auto* bitmap = XCreateImage(display, attr.visual, attr.depth, ZPixmap, 0,
            reinterpret_cast<char*>(pixels.data()), w, h, 32, w*4);
        if (!bitmap) return;
        if (bitmap->bits_per_pixel == 32 && bitmap->red_mask == 0xff0000 && bitmap->blue_mask == 0xff) {
            if (auto gc = XCreateGC(display, handle, 0, nullptr)) {
                XPutImage(display, handle, gc, bitmap, 0, 0, 0, 0, w, h);
                XFreeGC(display, gc);
                XFlush(display);
            }
        }
        bitmap->data = nullptr;
        XDestroyImage(bitmap);
#endif
    }
}
#endif
