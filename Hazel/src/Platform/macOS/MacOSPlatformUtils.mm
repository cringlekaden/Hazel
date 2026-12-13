#include "Hazel/Utils/PlatformUtils.h"
#define GLFW_EXPOSE_NATIVE_COCOA
#include "Platform/macOS/MacOSWindow.h"
#include <GLFW/glfw3native.h>
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include "Hazel/Renderer/Resources/Texture.h"
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace Hazel {
static NSImage* NativeImage(const TextureImage& image) {
    auto* bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:image.Width
        pixelsHigh:image.Height bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
        colorSpaceName:NSCalibratedRGBColorSpace bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
        bytesPerRow:image.Width*4 bitsPerPixel:32];
    if (!bitmap) throw std::runtime_error("Could not allocate the application image");
    std::memcpy(bitmap.bitmapData, image.Pixels.data(), image.Pixels.size());
    auto* result = [[NSImage alloc] initWithSize:NSMakeSize(image.Width, image.Height)];
    [result addRepresentation:[bitmap bitmapImageRepByRetaggingWithColorSpace:NSColorSpace.sRGBColorSpace] ?: bitmap];
    return result;
}

void Window::SetIcon(const TextureImage& image) {
    @autoreleasepool { [NSApp setApplicationIconImage:NativeImage(image)]; }
}

// A sibling view covers renderer and project initialization without a second
// graphics context. The window owns it until the first swap or failed startup.
static constexpr NSInteger SplashTag = 0x485a53;
void Window::ShowStartupImage(const TextureImage& image, bool banner) {
    @autoreleasepool {
        NSWindow* window = glfwGetCocoaWindow(static_cast<GLFWwindow*>(GetNativeWindow()));
        NSView* host = window.contentView;
        auto* picture = NativeImage(image);
        auto* overlay = [[NSView alloc] initWithFrame:host.bounds];
        overlay.wantsLayer = YES;
        overlay.layer.backgroundColor = [NSColor colorWithSRGBRed:16./255 green:25./255 blue:28./255 alpha:1].CGColor;
        overlay.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        auto size = host.bounds.size;
        CGFloat w = banner ? std::min(660., size.width*.82) : size.width;
        auto* view = [[NSImageView alloc] initWithFrame:NSMakeRect((size.width-w)/2, 0, w, size.height)];
        view.tag = SplashTag;
        view.imageScaling = NSImageScaleProportionallyUpOrDown;
        view.image = picture;
        view.autoresizingMask = NSViewMinXMargin | NSViewMaxXMargin | NSViewHeightSizable;
        [overlay addSubview:view];
        [host addSubview:overlay];
        [window displayIfNeeded];
        [CATransaction flush];
        m_StartupImage = true;
    }
}

void RemoveStartupImage(GLFWwindow* window) {
    NSWindow* native = glfwGetCocoaWindow(window);
    [[[native.contentView viewWithTag:SplashTag] superview] removeFromSuperview];
}

void SetBorderlessFramebufferWindow(GLFWwindow* window) {
    glfwSetWindowAttrib(window, GLFW_DECORATED, GLFW_FALSE);
    // GLFW drops the Cocoa resizable bit with the title bar. AppKit needs it
    // to resize this same window when entering or leaving native fullscreen.
    if (glfwGetWindowAttrib(window, GLFW_RESIZABLE)) {
        NSWindow* native = glfwGetCocoaWindow(window);
        native.styleMask |= NSWindowStyleMaskResizable;
    }
}

static std::string Dialog(const char* filter, bool save, bool folder) {
    if (![NSThread isMainThread]) throw std::logic_error("Native dialogs require the main thread");
    @autoreleasepool {
        NSSavePanel* panel = save ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
        if (!save) { auto* open = (NSOpenPanel*)panel; open.canChooseDirectories=folder; open.canChooseFiles=!folder; open.allowsMultipleSelection=NO; }
        NSMutableArray<NSString*>* types=[NSMutableArray array];
        for (const char* cursor=filter; cursor && *cursor;) {
            cursor += std::strlen(cursor)+1;
            std::string patterns(cursor); size_t begin=0;
            do { auto end=patterns.find(';',begin); auto part=patterns.substr(begin,end-begin);
                if (part.rfind("*.",0)==0 && part.find('*',1)==std::string::npos)
                    [types addObject:[NSString stringWithUTF8String:part.substr(2).c_str()]];
                if(end==std::string::npos) break; begin=end+1;
            } while(begin<patterns.size());
            cursor += std::strlen(cursor)+1;
        }
        if(types.count && !folder) panel.allowedFileTypes=types;
        if([panel runModal]!=NSModalResponseOK) return {};
        return panel.URL.fileSystemRepresentation;
    }
}
std::string FileDialogs::OpenFile(const char* filter) { return Dialog(filter,false,false); }
std::string FileDialogs::SaveFile(const char* filter) { return Dialog(filter,true,false); }
std::string FileDialogs::SelectFolder() { return Dialog(nullptr,false,true); }
bool FileDialogs::RevealFile(const std::string& path) {
    @autoreleasepool {
        auto* name = [NSString stringWithUTF8String:path.c_str()];
        if (!name || ![[NSFileManager defaultManager] fileExistsAtPath:name]) return false;
        [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:name]]];
        return true;
    }
}
bool FileDialogs::OpenPath(const std::string& path) {
    @autoreleasepool { return [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]]]; }
}
}
