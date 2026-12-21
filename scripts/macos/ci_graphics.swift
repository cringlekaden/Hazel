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
