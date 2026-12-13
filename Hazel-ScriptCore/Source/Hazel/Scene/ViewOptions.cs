using System;
using System.Runtime.InteropServices;

namespace Hazel
{
    public enum Reconstruction : uint { Basic, MetalFXSpatial, MetalFXTemporal }
    [Flags]
    public enum ViewEffects : uint { None = 0, Shadows = 1, Occlusion = 2, Reflections = 4, Bloom = 8, TemporalAA = 16 }

    /// <summary>Live scene preferences. The host and device determine effective reconstruction and sampling.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct ViewOptions
    {
        public uint RenderScalePercent, OpaqueSamples;
        public Reconstruction Reconstruction;
        public ViewEffects Effects;

        public static ViewOptions Read(out bool metal)
        {
            ViewOptions options = default;
            metal = InternalCalls.Runtime_ViewOptions(ref options, false);
            return options;
        }

        /// <summary>Apply atomically to this runtime scene. Scale is 50–100, samples are 1, 2 or 4.</summary>
        public void Apply() => InternalCalls.Runtime_ViewOptions(ref this, true);
    }
}
