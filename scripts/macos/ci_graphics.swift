import AppKit
import OpenGL.GL3
import Metal
import MetalFX

let device = MTLCreateSystemDefaultDevice()
print("GPU", device?.name ?? "none")
if let gpu = device {
    print("MetalFX temporal supported", MTLFXTemporalScalerDescriptor.supportsDevice(gpu))
    if let queue = gpu.makeCommandQueue(), let buffer = queue.makeCommandBuffer() {
        buffer.commit()
        buffer.waitUntilCompleted()
        precondition(buffer.status == .completed, "Metal command submission failed")
        print("Basic Metal queue completed (no Metal 4 rendering claim)")
    }
    if gpu.supportsFamily(.metal4) { print("metal") }
}
let attributes: [NSOpenGLPixelFormatAttribute] = [
    UInt32(NSOpenGLPFAOpenGLProfile), UInt32(NSOpenGLProfileVersion4_1Core),
    UInt32(NSOpenGLPFADoubleBuffer), 0
]
// A software context can compile shaders even if GLFW cannot open its
// accelerated window. Keep that result separate from application coverage.
if let format = NSOpenGLPixelFormat(attributes: attributes),
   let context = NSOpenGLContext(format: format, share: nil) {
    context.makeCurrentContext()
    let shader = glCreateShader(GLenum(GL_VERTEX_SHADER))
    "#version 410 core\nvoid main(){ gl_Position = vec4(0,0,0,1); }".withCString { text in
        var source: UnsafePointer<GLchar>? = text
        glShaderSource(shader, 1, &source, nil)
    }
    glCompileShader(shader)
    var compiled: GLint = 0
    glGetShaderiv(shader, GLenum(GL_COMPILE_STATUS), &compiled)
    glDeleteShader(shader)
    precondition(compiled == GL_TRUE, "GLSL 410 compilation failed")
    print("OpenGL shader compiler", String(cString: glGetString(GLenum(GL_RENDERER))))
    NSOpenGLContext.clearCurrentContext()
}
// Mirror the pinned GLFW nsgl_context.m defaults with Hazel's 4.1 core hints.
let window: [NSOpenGLPixelFormatAttribute] = [
    UInt32(NSOpenGLPFAAccelerated), UInt32(NSOpenGLPFAClosestPolicy),
    UInt32(NSOpenGLPFAOpenGLProfile), UInt32(NSOpenGLProfileVersion4_1Core),
    UInt32(NSOpenGLPFAColorSize), 24, UInt32(NSOpenGLPFAAlphaSize), 8,
    UInt32(NSOpenGLPFADepthSize), 24, UInt32(NSOpenGLPFAStencilSize), 8,
    UInt32(NSOpenGLPFADoubleBuffer), UInt32(NSOpenGLPFASampleBuffers), 0, 0
]
if let format = NSOpenGLPixelFormat(attributes: window),
   NSOpenGLContext(format: format, share: nil) != nil { print("opengl") }
