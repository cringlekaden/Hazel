import AppKit
import Metal
import MetalFX

let device = MTLCreateSystemDefaultDevice()
print("GPU", device?.name ?? "none")
if let gpu = device {
    print("MetalFX temporal supported", MTLFXTemporalScalerDescriptor.supportsDevice(gpu))
    if gpu.supportsFamily(.metal4) { print("metal") }
}
let attributes: [NSOpenGLPixelFormatAttribute] = [
    UInt32(NSOpenGLPFAOpenGLProfile), UInt32(NSOpenGLProfileVersion4_1Core),
    UInt32(NSOpenGLPFADoubleBuffer), 0
]
if let format = NSOpenGLPixelFormat(attributes: attributes),
   NSOpenGLContext(format: format, share: nil) != nil { print("opengl") }
