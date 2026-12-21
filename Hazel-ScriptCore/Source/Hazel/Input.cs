// Modified in this fork from TheCherno/Hazel 1feb705.
namespace Hazel
{
	public enum MouseCode { Left = 0, Right = 1, Middle = 2 }

    public static class Input
	{
        /// <summary>True for a non-repeat gameplay key press delivered for this script update.</summary>
        public static bool WasKeyPressed(KeyCode key) => InternalCalls.Input_WasKeyPressed(key);
        public static bool CapturePointer(bool capture) => InternalCalls.Input_CapturePointer(capture);
        public static bool GameplayEnabled => InternalCalls.Input_IsGameplayEnabled();
        public static bool TryGetPrimaryCameraPlanarBasis(out Vector3 forward, out Vector3 right) =>
            InternalCalls.Input_GetPrimaryCameraPlanarBasis(out forward, out right);

        public static bool IsMouseButtonDown(MouseCode button) { return InternalCalls.Input_IsMouseButtonDown(button); }
        /// <summary>Window coordinates for relative movement while gameplay owns the mouse.</summary>
        public static bool GetMousePosition(out Vector2 position) => InternalCalls.Input_GetMousePosition(out position);
        // Ray intersection with world z=0, valid only inside the active runtime viewport.
        public static bool GetMouseWorldPosition(out Vector2 position) { return InternalCalls.Input_GetMouseWorldPosition(out position); }

		public static bool IsKeyDown(KeyCode keycode)
		{
			return InternalCalls.Input_IsKeyDown(keycode);
		}
	}
}
