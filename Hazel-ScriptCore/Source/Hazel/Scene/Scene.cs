using System;

namespace Hazel
{
    public static class Scene
    {
        /// <summary>Local solar hours. Wraps into [0, 24). Requires a linked solar clock. Runtime override only.</summary>
        public static double SolarTime
        {
            get => InternalCalls.Scene_SolarTime(default, false);
            set => InternalCalls.Scene_SolarTime(value, true);
        }

        /// <summary>Pause the linked solar clock independently of gameplay. Runtime override only.</summary>
        public static bool DaylightPaused
        {
            get => InternalCalls.Scene_DaylightPaused(default, false);
            set => InternalCalls.Scene_DaylightPaused(value, true);
        }

        /// <summary>Simulated minutes per second, −240 to 240. Requires a linked solar clock. Runtime override only.</summary>
        public static float DaylightRate
        {
            get => InternalCalls.Scene_DaylightRate(default, false);
            set => InternalCalls.Scene_DaylightRate(value, true);
        }

        /// <summary>Aerosol multiplier, 0.25 to 3. Requires linked daylight. Runtime override only.</summary>
        public static float DaylightHaze
        {
            get => InternalCalls.Scene_DaylightHaze(default, false);
            set => InternalCalls.Scene_DaylightHaze(value, true);
        }

        /// <summary>
        /// Request an asset-relative .hazel scene from a main-thread callback for the next runtime update.
        /// This does not synchronously load a scene or report loading success.
        /// First request wins until the boundary; Stop cancels pending requests.
        /// Failure is logged and the current scene continues running.
        /// </summary>
        public static void LoadScene(string assetPath)
        {
            if (string.IsNullOrWhiteSpace(assetPath))
                throw new ArgumentException("Supply an asset-relative .hazel path", nameof(assetPath));
            InternalCalls.Scene_LoadScene(assetPath);
        }
    }
}
