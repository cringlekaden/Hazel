// Modified in this fork from TheCherno/Hazel 1feb705.
using System;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;

namespace Hazel
{
    public static unsafe class InternalCalls
    {
        [StructLayout(LayoutKind.Sequential)]
        private struct StringInput
        {
            public char* Data;
            public nuint Length;

            public StringInput(char* data, string value)
            {
                Data = data;
                Length = (nuint)(value?.Length ?? 0);
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct OwnedBuffer
        {
            public void* Data;
            public nuint Length;

            public string ReadString() => Data == null ? null :
                Encoding.UTF8.GetString((byte*)Data, checked((int)Length));

            public ulong[] ReadIDs() => new ReadOnlySpan<ulong>(Data, checked((int)(Length / sizeof(ulong)))).ToArray();

            public void Release()
            {
                if (Data != null)
                {
                    NativeError error = default;
                    s_ReleaseBuffer(Data, &error);
                    Data = null;
                }
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct UIEventOutput
        {
            public ulong Screen, Source, Sequence, PreviousSelection, Selection, Owner, Gesture;
            public OwnedBuffer Action, PreviousText, Text;
            public int Kind;
            public float PreviousValue, Value, StartValue;
            public byte PreviousChecked, Checked, Interrupted;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct NativeError
        {
            public NativeError()
            {
                this = default;
                if (Environment.CurrentManagedThreadId != s_SceneThread)
                    throw new InvalidOperationException("Hazel API calls require the scene thread");
                if (Retired) throw new InvalidOperationException("Script generation has retired");
            }

            public byte* Message;
            public nuint Length;
            public byte* Parameter;

            public void ThrowIfSet()
            {
                if (Message == null)
                    return;
                string message = Encoding.UTF8.GetString(Message, checked((int)Length));
                if (Parameter != null)
                    throw new ArgumentException(message, Marshal.PtrToStringUTF8((IntPtr)Parameter));
                throw new InvalidOperationException(message);
            }
        }

        internal static bool Retired;
        private static int s_SceneThread;

        // Coral installs these fields in the candidate context before scripts can run.
        internal static void ValidateBindings()
        {
            foreach (FieldInfo field in typeof(InternalCalls).GetFields(BindingFlags.Static | BindingFlags.NonPublic))
                if (field.FieldType.IsFunctionPointer && (IntPtr)field.GetValue(null) == IntPtr.Zero)
                    throw new InvalidOperationException("Missing native scripting binding " + field.Name);
            s_SceneThread = Environment.CurrentManagedThreadId;
        }

#pragma warning disable CS0649 // Assigned by Coral.
        private static delegate* unmanaged[Cdecl]<void*, NativeError*, void> s_ReleaseBuffer;
        private static delegate* unmanaged[Cdecl]<int, int*, int*, int*, int*, byte, NativeError*, void> s_UI_Binding;
        private static delegate* unmanaged[Cdecl]<UIInputSettings*, byte, NativeError*, void> s_UI_InputSettings;
        private static delegate* unmanaged[Cdecl]<NativeError*, void> s_UI_ResetBindings;
        private static delegate* unmanaged[Cdecl]<float, byte, NativeError*, float> s_Runtime_AudioVolume;
        private static delegate* unmanaged[Cdecl]<byte, byte, NativeError*, byte> s_Runtime_SimulationPaused;
        private static delegate* unmanaged[Cdecl]<ViewOptions*, byte, NativeError*, byte> s_Runtime_ViewOptions;
        private static delegate* unmanaged[Cdecl]<Vector2*, NativeError*, byte> s_Input_GetMousePosition;
        private static delegate* unmanaged[Cdecl]<NativeError*, void> s_Runtime_Exit;
        private static delegate* unmanaged[Cdecl]<NativeError*, ulong> s_UI_FocusScope;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, NativeError*, byte> s_UI_Focus;
        private static delegate* unmanaged[Cdecl]<ulong, byte, byte, NativeError*, byte> s_UI_Checked;
        private static delegate* unmanaged[Cdecl]<ulong, byte, ulong, NativeError*, ulong> s_UI_Selection;
        private static delegate* unmanaged[Cdecl]<ulong, byte, float, NativeError*, float> s_UI_Progress;
        private static delegate* unmanaged[Cdecl]<ulong, int, NativeError*, ulong> s_UI_PresentationReference;
        private static delegate* unmanaged[Cdecl]<ulong, int, NativeError*, byte> s_UI_Dropdown;
        private static delegate* unmanaged[Cdecl]<ulong, Vector2*, Vector2*, Vector2*, Vector2*, NativeError*,
            void> s_UI_ScrollInfo;
        private static delegate* unmanaged[Cdecl]<ulong, Vector2*, byte, NativeError*, void> s_UI_ScrollTo;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, byte, NativeError*, byte> s_UI_EnsureVisible;
        private static delegate* unmanaged[Cdecl]<ulong, byte, float, NativeError*, float> s_UI_Slider;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, int, NativeError*, byte> s_UI_Screen;
        private static delegate* unmanaged[Cdecl]<NativeError*, byte> s_UI_TextInputOwned;
        private static delegate* unmanaged[Cdecl]<ulong, byte, StringInput, StringInput, byte, OwnedBuffer*,
            OwnedBuffer*, byte*, NativeError*, void> s_UI_Style;
        private static delegate* unmanaged[Cdecl]<ulong, uint, NativeError*, void> s_UI_StyleReset;
        private static delegate* unmanaged[Cdecl]<ulong, uint, byte, NativeError*, uint> s_UI_StyleOverrides;
        private static delegate* unmanaged[Cdecl]<ulong, byte, StringInput, NativeError*, OwnedBuffer> s_UI_TextEntry;
        private static delegate* unmanaged[Cdecl]<ulong, UIEventOutput*, NativeError*, byte> s_UI_ConsumeEvent;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, NativeError*, byte> s_UI_Cancel;
        private static delegate* unmanaged[Cdecl]<ulong, int*, Vector2*, NativeError*, void> s_UI_GetImageFit;
        private static delegate* unmanaged[Cdecl]<ulong, int, Vector2*, NativeError*, void> s_UI_SetImageFit;
        private static delegate* unmanaged[Cdecl]<ulong, UILayoutSettings*, NativeError*, void> s_UI_GetLayout;
        private static delegate* unmanaged[Cdecl]<ulong, byte, NativeError*, int> s_UI_TrackCount;
        private static delegate* unmanaged[Cdecl]<ulong, byte, int, UITrack*, NativeError*, void> s_UI_GetTrack;
        private static delegate* unmanaged[Cdecl]<ulong, UILayoutSettings*, UITrack*, int, UITrack*, int,
            NativeError*, void> s_UI_SetLayout;
        private static delegate* unmanaged[Cdecl]<ulong, int*, int*, int*, int*, NativeError*, void> s_UI_GetCell;
        private static delegate* unmanaged[Cdecl]<ulong, int, int, int, int, NativeError*, void> s_UI_SetCell;
        private static delegate* unmanaged[Cdecl]<NativeError*, byte> s_UI_IsPointerCaptured;
        private static delegate* unmanaged[Cdecl]<ushort, NativeError*, byte> s_UI_IsKeyDown;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, ulong*, OwnedBuffer*, NativeError*,
            byte> s_UI_Consume;
        private static delegate* unmanaged[Cdecl]<ulong, int, NativeError*, byte> s_UI_GetValue;
        private static delegate* unmanaged[Cdecl]<ulong, int, byte, NativeError*, void> s_UI_SetValue;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, uint> s_UI_LayoutVersion;
        private static delegate* unmanaged[Cdecl]<ulong, int*, uint*, byte, NativeError*, void> s_UI_TextOverflow;
        private static delegate* unmanaged[Cdecl]<ulong, int, int*, float*, float*, int*, float*, NativeError*,
            void> s_UI_GetSizing;
        private static delegate* unmanaged[Cdecl]<ulong, int, int, float, float, int, float, NativeError*,
            void> s_UI_SetSizing;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, ulong, NativeError*,
            void> s_SpriteRendererComponent_SetSprite;
        private static delegate* unmanaged[Cdecl]<StringInput, NativeError*, uint> s_Physics3D_Layer;
        private static delegate* unmanaged[Cdecl]<byte, float, Vector3*, Vector3*, uint, uint, ulong, ulong*,
            Vector3*, Vector3*, float*, NativeError*, byte> s_Physics3D_Cast;
        private static delegate* unmanaged[Cdecl]<ulong, int, Vector3*, NativeError*, byte> s_Body3D_Command;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, NativeError*, byte> s_Body3D_MoveKinematic;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, Vector3*, int*, NativeError*,
            byte> s_Body3D_Velocity;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, float, NativeError*,
            byte> s_CharacterControllerComponent_SetMoveIntent;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, NativeError*,
            byte> s_CharacterControllerComponent_SetFacingIntent;
        private static delegate* unmanaged[Cdecl]<ulong, byte, NativeError*,
            byte> s_CharacterControllerComponent_SetRootMotion;
        private static delegate* unmanaged[Cdecl]<ulong, int*, NativeError*,
            byte> s_CharacterControllerComponent_TryGetRootMotion;
        private static delegate* unmanaged[Cdecl]<ulong, int, NativeError*,
            byte> s_CharacterControllerComponent_RequestTurn;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*,
            byte> s_CharacterControllerComponent_RequestJump;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, float, NativeError*,
            byte> s_CharacterControllerComponent_Teleport;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*,
            byte> s_CharacterControllerComponent_RequestRestart;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, Vector3*, Vector3*, Vector3*, Vector3*,
            NativeError*, byte> s_CharacterControllerComponent_GetDisplacements;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, Vector3*, int*, ulong*, ulong*, NativeError*,
            byte> s_CharacterControllerComponent_GetMotion;
        private static delegate* unmanaged[Cdecl]<NativeError*, byte> s_Input_IsGameplayEnabled;
        private static delegate* unmanaged[Cdecl]<ushort, NativeError*, byte> s_Input_WasKeyPressed;
        private static delegate* unmanaged[Cdecl]<Vector3*, Vector3*, NativeError*,
            byte> s_Input_GetPrimaryCameraPlanarBasis;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, Vector3*, byte, NativeError*,
            byte> s_MeshRendererComponent_SetModelReach;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, NativeError*,
            byte> s_Entity_BindJointAttachment;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, NativeError*,
            byte> s_Entity_GetJointAttachmentPosition;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, float, NativeError*,
            byte> s_MeshRendererComponent_SetAnimationFloat;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, int, double, NativeError*,
            byte> s_MeshRendererComponent_SetAnimationParameter;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, ulong, NativeError*,
            void> s_SpriteAnimationComponent_Play;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, byte, NativeError*,
            byte> s_SpriteAnimationComponent_SetGraphBool;
        private static delegate* unmanaged[Cdecl]<ulong, int, NativeError*, void> s_SpriteAnimationComponent_Control;
        private static delegate* unmanaged[Cdecl]<ulong, byte, NativeError*, byte> s_SpriteAnimationComponent_State;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, ulong> s_Hierarchy_GetParent;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, OwnedBuffer> s_Hierarchy_GetChildren;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, int, NativeError*, ulong> s_Hierarchy_SetParent;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, NativeError*, int> s_Hierarchy_GetStatus;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, NativeError*, OwnedBuffer> s_Hierarchy_GetReason;
        private static delegate* unmanaged[Cdecl]<ulong, int, Vector3*, NativeError*, void> s_Transform_GetLocal;
        private static delegate* unmanaged[Cdecl]<ulong, int, Vector3*, NativeError*, void> s_Transform_SetLocal;
        private static delegate* unmanaged[Cdecl]<ulong, Matrix4*, NativeError*, void> s_Transform_GetWorldMatrix;
        private static delegate* unmanaged[Cdecl]<NativeError*, ulong> s_Entity_GetSceneIdentity;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, NativeError*, byte> s_Entity_IsValid;
        private static delegate* unmanaged[Cdecl]<ulong, ulong, NativeError*, void> s_Entity_Destroy;
        private static delegate* unmanaged[Cdecl]<StringInput, Vector3*, Vector3*, Vector3*, byte, NativeError*,
            ulong> s_Entity_Instantiate;
        private static delegate* unmanaged[Cdecl]<NativeError*, byte> s_SaveData_IsPersistent;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, byte> s_AudioSourceComponent_Play;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, void> s_AudioSourceComponent_Stop;
        private static delegate* unmanaged[Cdecl]<StringInput, NativeError*, OwnedBuffer> s_SaveData_Read;
        private static delegate* unmanaged[Cdecl]<StringInput, StringInput, NativeError*, void> s_SaveData_Write;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, NativeError*, byte> s_Entity_HasComponent;
        private static delegate* unmanaged[Cdecl]<StringInput, NativeError*, ulong> s_Entity_FindEntityByName;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, NativeError*, void> s_TransformComponent_GetScale;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, NativeError*, void> s_TransformComponent_SetScale;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, NativeError*,
            void> s_TransformComponent_GetTranslation;
        private static delegate* unmanaged[Cdecl]<ulong, Vector3*, NativeError*,
            void> s_TransformComponent_SetTranslation;
        private static delegate* unmanaged[Cdecl]<ulong, Vector2*, NativeError*,
            void> s_Rigidbody2DComponent_SetLinearVelocity;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, float> s_CameraComponent_GetOrthographicSize;
        private static delegate* unmanaged[Cdecl]<ulong, float, NativeError*,
            void> s_CameraComponent_SetOrthographicSize;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, float> s_CameraComponent_GetAspectRatio;
        private static delegate* unmanaged[Cdecl]<ulong, float, NativeError*, byte> s_CameraComponent_Activate;
        private static delegate* unmanaged[Cdecl]<ulong, float, byte, NativeError*, void> s_CameraComponent_Flare;
        private static delegate* unmanaged[Cdecl]<byte, NativeError*, byte> s_Input_CapturePointer;
        private static delegate* unmanaged[Cdecl]<ulong, Vector2*, Vector2*, byte, NativeError*,
            void> s_Rigidbody2DComponent_ApplyLinearImpulse;
        private static delegate* unmanaged[Cdecl]<ulong, Vector2*, NativeError*,
            void> s_Rigidbody2DComponent_GetLinearVelocity;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, int> s_Rigidbody2DComponent_GetType;
        private static delegate* unmanaged[Cdecl]<ulong, int, NativeError*, void> s_Rigidbody2DComponent_SetType;
        private static delegate* unmanaged[Cdecl]<ulong, Vector2*, byte, NativeError*,
            void> s_Rigidbody2DComponent_ApplyLinearImpulseToCenter;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, OwnedBuffer> s_TextComponent_GetText;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, TextEmphasis*, int, NativeError*,
            void> s_TextComponent_SetRichText;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, int> s_TextComponent_GetEmphasisCount;
        private static delegate* unmanaged[Cdecl]<ulong, TextEmphasis*, int, NativeError*,
            void> s_TextComponent_GetEmphasis;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, OwnedBuffer> s_TextComponent_GetFontFamily;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, int> s_TextComponent_GetFontStyle;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, int, NativeError*,
            void> s_TextComponent_SetFont;
        private static delegate* unmanaged[Cdecl]<ulong, StringInput, NativeError*, void> s_TextComponent_SetText;
        private static delegate* unmanaged[Cdecl]<ulong, Vector4*, NativeError*, void> s_TextComponent_GetColor;
        private static delegate* unmanaged[Cdecl]<ulong, Vector4*, NativeError*, void> s_TextComponent_SetColor;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, float> s_TextComponent_GetKerning;
        private static delegate* unmanaged[Cdecl]<ulong, float, NativeError*, void> s_TextComponent_SetKerning;
        private static delegate* unmanaged[Cdecl]<ulong, NativeError*, float> s_TextComponent_GetLineSpacing;
        private static delegate* unmanaged[Cdecl]<ulong, float, NativeError*, void> s_TextComponent_SetLineSpacing;
        private static delegate* unmanaged[Cdecl]<ushort, NativeError*, byte> s_Input_IsKeyDown;
        private static delegate* unmanaged[Cdecl]<ushort, NativeError*, byte> s_Input_IsMouseButtonDown;
        private static delegate* unmanaged[Cdecl]<Vector2*, NativeError*, byte> s_Input_GetMouseWorldPosition;
        private static delegate* unmanaged[Cdecl]<double, byte, NativeError*, double> s_Scene_SolarTime;
        private static delegate* unmanaged[Cdecl]<byte, byte, NativeError*, byte> s_Scene_DaylightPaused;
        private static delegate* unmanaged[Cdecl]<float, byte, NativeError*, float> s_Scene_DaylightRate;
        private static delegate* unmanaged[Cdecl]<float, byte, NativeError*, float> s_Scene_DaylightHaze;
        private static delegate* unmanaged[Cdecl]<StringInput, NativeError*, void> s_Scene_LoadScene;
#pragma warning restore CS0649

        internal static void UI_Binding(int action, ref int key, ref int alternate, ref int pad, ref int shift,
            bool write)
        {
            NativeError error = new();
            fixed (int* keyData = &key, alternateData = &alternate, padData = &pad, shiftData = &shift)
                s_UI_Binding(action, keyData, alternateData, padData, shiftData, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
        }

        internal static void UI_InputSettings(ref UIInputSettings settings, bool write)
        {
            NativeError error = new();
            fixed (UIInputSettings* settingsData = &settings)
                s_UI_InputSettings(settingsData, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
        }

        internal static void UI_ResetBindings()
        {
            NativeError error = new();
            s_UI_ResetBindings(&error);
            error.ThrowIfSet();
        }

        internal static float Runtime_AudioVolume(float value, bool write)
        {
            NativeError error = new();
            var result = s_Runtime_AudioVolume(value, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static bool Runtime_SimulationPaused(bool value, bool write)
        {
            NativeError error = new();
            var result = s_Runtime_SimulationPaused(value ? (byte)1 : (byte)0, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Runtime_ViewOptions(ref ViewOptions options, bool write)
        {
            NativeError error = new();
            byte metal;
            fixed (ViewOptions* data = &options)
                metal = s_Runtime_ViewOptions(data, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return metal != 0;
        }

        internal static void Runtime_Exit()
        {
            NativeError error = new();
            s_Runtime_Exit(&error);
            error.ThrowIfSet();
        }

        internal static ulong UI_FocusScope()
        {
            NativeError error = new();
            var result = s_UI_FocusScope(&error);
            error.ThrowIfSet();
            return result;
        }

        internal static bool UI_Focus(ulong identity, ulong target)
        {
            NativeError error = new();
            var result = s_UI_Focus(identity, target, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool UI_Checked(ulong id, bool write, bool value)
        {
            NativeError error = new();
            var result = s_UI_Checked(id, write ? (byte)1 : (byte)0, value ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static ulong UI_Selection(ulong id, bool write, ulong value)
        {
            NativeError error = new();
            var result = s_UI_Selection(id, write ? (byte)1 : (byte)0, value, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static float UI_Progress(ulong id, bool write, float value)
        {
            NativeError error = new();
            var result = s_UI_Progress(id, write ? (byte)1 : (byte)0, value, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static ulong UI_PresentationReference(ulong id, int kind)
        {
            NativeError error = new();
            var result = s_UI_PresentationReference(id, kind, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static bool UI_Dropdown(ulong id, int operation)
        {
            NativeError error = new();
            var result = s_UI_Dropdown(id, operation, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static void UI_ScrollInfo(ulong id, out Vector2 offset, out Vector2 range, out Vector2 viewport,
            out Vector2 extent)
        {
            offset = default;
            range = default;
            viewport = default;
            extent = default;
            NativeError error = new();
            fixed (Vector2* offsetData = &offset, rangeData = &range, viewportData = &viewport)
            fixed (Vector2* extentData = &extent)
                s_UI_ScrollInfo(id, offsetData, rangeData, viewportData, extentData, &error);
            error.ThrowIfSet();
        }

        internal static void UI_ScrollTo(ulong id, ref Vector2 offset, bool normalized)
        {
            NativeError error = new();
            fixed (Vector2* offsetData = &offset)
                s_UI_ScrollTo(id, offsetData, normalized ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
        }

        internal static bool UI_EnsureVisible(ulong id, ulong target, bool focus)
        {
            NativeError error = new();
            var result = s_UI_EnsureVisible(id, target, focus ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static float UI_Slider(ulong id, bool write, float value)
        {
            NativeError error = new();
            var result = s_UI_Slider(id, write ? (byte)1 : (byte)0, value, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static bool UI_Screen(ulong identity, ulong screen, int operation)
        {
            NativeError error = new();
            var result = s_UI_Screen(identity, screen, operation, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool UI_TextInputOwned()
        {
            NativeError error = new();
            var result = s_UI_TextInputOwned(&error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static void UI_Style(ulong entity, bool write, string asset, string variant, bool enabled,
            out string actualAsset, out string actualVariant, out bool actualEnabled)
        {
            OwnedBuffer actualAssetBuffer = default;
            OwnedBuffer actualVariantBuffer = default;
            byte actualEnabledValue = 0;
            NativeError error = new();
            try
            {
                fixed (char* assetData = asset, variantData = variant)
                    s_UI_Style(entity, write ? (byte)1 : (byte)0, new StringInput(assetData, asset),
                        new StringInput(variantData, variant), enabled ? (byte)1 : (byte)0, &actualAssetBuffer,
                        &actualVariantBuffer, &actualEnabledValue, &error);
                error.ThrowIfSet();
                actualAsset = actualAssetBuffer.ReadString();
                actualVariant = actualVariantBuffer.ReadString();
                actualEnabled = actualEnabledValue != 0;
            }
            finally
            {
                actualAssetBuffer.Release();
                actualVariantBuffer.Release();
            }
        }

        internal static void UI_StyleReset(ulong entity, uint groups)
        {
            NativeError error = new();
            s_UI_StyleReset(entity, groups, &error);
            error.ThrowIfSet();
        }

        internal static uint UI_StyleOverrides(ulong entity, uint groups, bool enable)
        {
            NativeError error = new();
            var result = s_UI_StyleOverrides(entity, groups, enable ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static string UI_TextEntry(ulong id, bool write, string value)
        {
            OwnedBuffer result = default;
            NativeError error = new();
            try
            {
                fixed (char* valueData = value)
                    result = s_UI_TextEntry(id, write ? (byte)1 : (byte)0, new StringInput(valueData, value), &error);
                error.ThrowIfSet();
                return result.ReadString();
            }
            finally
            {
                result.Release();
            }
        }

        internal static bool UI_ConsumeEvent(ulong identity, out ulong screen, out ulong source, out int kind,
            out ulong sequence, out string action, out bool previousChecked, out bool checkedValue,
            out ulong previousSelection, out ulong selection, out ulong owner, out float previousValue,
            out float value, out float startValue, out ulong gesture, out bool interrupted, out string previousText,
            out string text)
        {
            UIEventOutput output = default;
            NativeError error = new();
            try
            {
                bool result = s_UI_ConsumeEvent(identity, &output, &error) != 0;
                error.ThrowIfSet();
                screen = output.Screen;
                source = output.Source;
                kind = output.Kind;
                sequence = output.Sequence;
                action = output.Action.ReadString();
                previousChecked = output.PreviousChecked != 0;
                checkedValue = output.Checked != 0;
                previousSelection = output.PreviousSelection;
                selection = output.Selection;
                owner = output.Owner;
                previousValue = output.PreviousValue;
                value = output.Value;
                startValue = output.StartValue;
                gesture = output.Gesture;
                interrupted = output.Interrupted != 0;
                previousText = output.PreviousText.ReadString();
                text = output.Text.ReadString();
                return result;
            }
            finally
            {
                output.Action.Release();
                output.PreviousText.Release();
                output.Text.Release();
            }
        }

        internal static bool UI_Cancel(ulong identity, ulong scope)
        {
            NativeError error = new();
            var result = s_UI_Cancel(identity, scope, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static void UI_GetImageFit(ulong id, out int fit, out Vector2 alignment)
        {
            fit = default;
            alignment = default;
            NativeError error = new();
            fixed (int* fitData = &fit)
            fixed (Vector2* alignmentData = &alignment)
                s_UI_GetImageFit(id, fitData, alignmentData, &error);
            error.ThrowIfSet();
        }

        internal static void UI_SetImageFit(ulong id, int fit, ref Vector2 alignment)
        {
            NativeError error = new();
            fixed (Vector2* alignmentData = &alignment)
                s_UI_SetImageFit(id, fit, alignmentData, &error);
            error.ThrowIfSet();
        }

        internal static void UI_GetLayout(ulong id, out UILayoutSettings settings)
        {
            settings = default;
            NativeError error = new();
            fixed (UILayoutSettings* settingsData = &settings)
                s_UI_GetLayout(id, settingsData, &error);
            error.ThrowIfSet();
        }

        internal static int UI_TrackCount(ulong id, bool rows)
        {
            NativeError error = new();
            var result = s_UI_TrackCount(id, rows ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void UI_GetTrack(ulong id, bool rows, int index, out UITrack track)
        {
            track = default;
            NativeError error = new();
            fixed (UITrack* trackData = &track)
                s_UI_GetTrack(id, rows ? (byte)1 : (byte)0, index, trackData, &error);
            error.ThrowIfSet();
        }

        internal static void UI_SetLayout(ulong id, ref UILayoutSettings settings, UITrack[] columns, UITrack[] rows)
        {
            NativeError error = new();
            fixed (UILayoutSettings* settingsData = &settings)
            fixed (UITrack* columnsData = columns, rowsData = rows)
                s_UI_SetLayout(id, settingsData, columnsData, columns?.Length ?? -1, rowsData,
                    rows?.Length ?? -1, &error);
            error.ThrowIfSet();
        }

        internal static void UI_GetCell(ulong id, out int row, out int column, out int rowSpan, out int columnSpan)
        {
            row = default;
            column = default;
            rowSpan = default;
            columnSpan = default;
            NativeError error = new();
            fixed (int* rowData = &row, columnData = &column, rowSpanData = &rowSpan)
            fixed (int* columnSpanData = &columnSpan)
                s_UI_GetCell(id, rowData, columnData, rowSpanData, columnSpanData, &error);
            error.ThrowIfSet();
        }

        internal static void UI_SetCell(ulong id, int row, int column, int rowSpan, int columnSpan)
        {
            NativeError error = new();
            s_UI_SetCell(id, row, column, rowSpan, columnSpan, &error);
            error.ThrowIfSet();
        }

        internal static bool UI_IsPointerCaptured()
        {
            NativeError error = new();
            var result = s_UI_IsPointerCaptured(&error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool UI_IsKeyDown(KeyCode key)
        {
            NativeError error = new();
            var result = s_UI_IsKeyDown((ushort)key, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool UI_Consume(ulong scene, ulong id, out ulong entity, out string action)
        {
            entity = default;
            OwnedBuffer actionBuffer = default;
            NativeError error = new();
            try
            {
                byte result;
                fixed (ulong* entityData = &entity)
                    result = s_UI_Consume(scene, id, entityData, &actionBuffer, &error);
                error.ThrowIfSet();
                action = actionBuffer.ReadString();
                return result != 0;
            }
            finally
            {
                actionBuffer.Release();
            }
        }

        internal static bool UI_GetValue(ulong id, int property)
        {
            NativeError error = new();
            var result = s_UI_GetValue(id, property, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static void UI_SetValue(ulong id, int property, bool value)
        {
            NativeError error = new();
            s_UI_SetValue(id, property, value ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
        }

        internal static uint UI_LayoutVersion(ulong id)
        {
            NativeError error = new();
            var result = s_UI_LayoutVersion(id, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void UI_TextOverflow(ulong id, ref int mode, ref uint lines, bool write)
        {
            NativeError error = new();
            fixed (int* modeData = &mode)
            fixed (uint* linesData = &lines)
                s_UI_TextOverflow(id, modeData, linesData, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
        }

        internal static void UI_GetSizing(ulong id, int axis, out int mode, out float size, out float minimum,
            out int hasMaximum, out float maximum)
        {
            mode = default;
            size = default;
            minimum = default;
            hasMaximum = default;
            maximum = default;
            NativeError error = new();
            fixed (int* modeData = &mode)
            fixed (float* sizeData = &size, minimumData = &minimum)
            fixed (int* hasMaximumData = &hasMaximum)
            fixed (float* maximumData = &maximum)
                s_UI_GetSizing(id, axis, modeData, sizeData, minimumData, hasMaximumData, maximumData,
                    &error);
            error.ThrowIfSet();
        }

        internal static void UI_SetSizing(ulong id, int axis, int mode, float size, float minimum, int hasMaximum,
            float maximum)
        {
            NativeError error = new();
            s_UI_SetSizing(id, axis, mode, size, minimum, hasMaximum, maximum, &error);
            error.ThrowIfSet();
        }

        internal static void SpriteRendererComponent_SetSprite(ulong id, string sheet, ulong region)
        {
            NativeError error = new();
            fixed (char* sheetData = sheet)
                s_SpriteRendererComponent_SetSprite(id, new StringInput(sheetData, sheet), region, &error);
            error.ThrowIfSet();
        }

        internal static uint Physics3D_Layer(string name)
        {
            NativeError error = new();
            uint result;
            fixed (char* nameData = name)
                result = s_Physics3D_Layer(new StringInput(nameData, name), &error);
            error.ThrowIfSet();
            return result;
        }

        internal static bool Physics3D_Cast(bool sphere, float radius, ref Vector3 origin, ref Vector3 displacement,
            uint categories, uint layers, ulong ignore, out ulong entity, out Vector3 point, out Vector3 normal,
            out float fraction)
        {
            entity = default;
            point = default;
            normal = default;
            fraction = default;
            NativeError error = new();
            byte result;
            fixed (Vector3* originData = &origin, displacementData = &displacement)
            fixed (ulong* entityData = &entity)
            fixed (Vector3* pointData = &point, normalData = &normal)
            fixed (float* fractionData = &fraction)
                result = s_Physics3D_Cast(sphere ? (byte)1 : (byte)0, radius, originData,
                    displacementData, categories, layers, ignore, entityData, pointData, normalData,
                    fractionData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Body3D_Command(ulong id, int command, ref Vector3 value)
        {
            NativeError error = new();
            byte result;
            fixed (Vector3* valueData = &value)
                result = s_Body3D_Command(id, command, valueData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Body3D_MoveKinematic(ulong id, ref Vector3 position)
        {
            NativeError error = new();
            byte result;
            fixed (Vector3* positionData = &position)
                result = s_Body3D_MoveKinematic(id, positionData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Body3D_Velocity(ulong id, out Vector3 linear, out Vector3 angular, out int active)
        {
            linear = default;
            angular = default;
            active = default;
            NativeError error = new();
            byte result;
            fixed (Vector3* linearData = &linear, angularData = &angular)
            fixed (int* activeData = &active)
                result = s_Body3D_Velocity(id, linearData, angularData, activeData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_SetMoveIntent(ulong id, ref Vector3 direction, float speed)
        {
            NativeError error = new();
            byte result;
            fixed (Vector3* directionData = &direction)
                result = s_CharacterControllerComponent_SetMoveIntent(id, directionData, speed, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_SetFacingIntent(ulong id, ref Vector3 direction)
        {
            NativeError error = new();
            byte result;
            fixed (Vector3* directionData = &direction)
                result = s_CharacterControllerComponent_SetFacingIntent(id, directionData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_SetRootMotion(ulong id, bool enabled)
        {
            NativeError error = new();
            var result = s_CharacterControllerComponent_SetRootMotion(id, enabled ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_TryGetRootMotion(ulong id, out int enabled)
        {
            enabled = default;
            NativeError error = new();
            byte result;
            fixed (int* enabledData = &enabled)
                result = s_CharacterControllerComponent_TryGetRootMotion(id, enabledData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_RequestTurn(ulong id, int direction)
        {
            NativeError error = new();
            var result = s_CharacterControllerComponent_RequestTurn(id, direction, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_RequestJump(ulong id)
        {
            NativeError error = new();
            var result = s_CharacterControllerComponent_RequestJump(id, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_Teleport(ulong id, ref Vector3 feet, float yaw)
        {
            NativeError error = new();
            byte result;
            fixed (Vector3* feetData = &feet)
                result = s_CharacterControllerComponent_Teleport(id, feetData, yaw, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_RequestRestart(ulong id)
        {
            NativeError error = new();
            var result = s_CharacterControllerComponent_RequestRestart(id, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_GetDisplacements(ulong id, out Vector3 requested,
            out Vector3 actor, out Vector3 support, out Vector3 external, out Vector3 relative)
        {
            requested = default;
            actor = default;
            support = default;
            external = default;
            relative = default;
            NativeError error = new();
            byte result;
            fixed (Vector3* requestedData = &requested, actorData = &actor, supportData = &support)
            fixed (Vector3* externalData = &external, relativeData = &relative)
                result = s_CharacterControllerComponent_GetDisplacements(id, requestedData, actorData,
                    supportData, externalData, relativeData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool CharacterControllerComponent_GetMotion(ulong id, out Vector3 velocity,
            out Vector3 facing, out int support, out ulong jumpTick, out ulong landTick)
        {
            velocity = default;
            facing = default;
            support = default;
            jumpTick = default;
            landTick = default;
            NativeError error = new();
            byte result;
            fixed (Vector3* velocityData = &velocity, facingData = &facing)
            fixed (int* supportData = &support)
            fixed (ulong* jumpTickData = &jumpTick, landTickData = &landTick)
                result = s_CharacterControllerComponent_GetMotion(id, velocityData, facingData, supportData,
                    jumpTickData, landTickData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Input_IsGameplayEnabled()
        {
            NativeError error = new();
            var result = s_Input_IsGameplayEnabled(&error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Input_WasKeyPressed(KeyCode key)
        {
            NativeError error = new();
            var result = s_Input_WasKeyPressed((ushort)key, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Input_GetPrimaryCameraPlanarBasis(out Vector3 forward, out Vector3 right)
        {
            forward = default;
            right = default;
            NativeError error = new();
            byte result;
            fixed (Vector3* forwardData = &forward, rightData = &right)
                result = s_Input_GetPrimaryCameraPlanarBasis(forwardData, rightData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool MeshRendererComponent_SetModelReach(ulong id, ref Vector3 target, ref Vector3 pole,
            bool clear)
        {
            NativeError error = new();
            byte result;
            fixed (Vector3* targetData = &target, poleData = &pole)
                result = s_MeshRendererComponent_SetModelReach(id, targetData, poleData, clear ? (byte)1 : (byte)0,
                    &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Entity_BindJointAttachment(ulong id, string joint)
        {
            NativeError error = new();
            byte result;
            fixed (char* jointData = joint)
                result = s_Entity_BindJointAttachment(id, new StringInput(jointData, joint), &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Entity_GetJointAttachmentPosition(ulong id, out Vector3 position)
        {
            position = default;
            NativeError error = new();
            byte result;
            fixed (Vector3* positionData = &position)
                result = s_Entity_GetJointAttachmentPosition(id, positionData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool MeshRendererComponent_SetAnimationFloat(ulong id, string name, float value)
        {
            NativeError error = new();
            byte result;
            fixed (char* nameData = name)
                result = s_MeshRendererComponent_SetAnimationFloat(id, new StringInput(nameData, name), value,
                    &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool MeshRendererComponent_SetAnimationParameter(ulong id, string name, int type,
            double value)
        {
            NativeError error = new();
            byte result;
            fixed (char* nameData = name)
                result = s_MeshRendererComponent_SetAnimationParameter(id, new StringInput(nameData, name), type,
                    value, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static void SpriteAnimationComponent_Play(ulong id, string sheet, ulong clip)
        {
            NativeError error = new();
            fixed (char* sheetData = sheet)
                s_SpriteAnimationComponent_Play(id, new StringInput(sheetData, sheet), clip, &error);
            error.ThrowIfSet();
        }

        internal static bool SpriteAnimationComponent_SetGraphBool(ulong id, string name, bool value)
        {
            NativeError error = new();
            byte result;
            fixed (char* nameData = name)
                result = s_SpriteAnimationComponent_SetGraphBool(id, new StringInput(nameData, name),
                    value ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static void SpriteAnimationComponent_Control(ulong id, int action)
        {
            NativeError error = new();
            s_SpriteAnimationComponent_Control(id, action, &error);
            error.ThrowIfSet();
        }

        internal static bool SpriteAnimationComponent_State(ulong id, bool finished)
        {
            NativeError error = new();
            var result = s_SpriteAnimationComponent_State(id, finished ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static ulong Hierarchy_GetParent(ulong id)
        {
            NativeError error = new();
            var result = s_Hierarchy_GetParent(id, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static ulong[] Hierarchy_GetChildren(ulong id)
        {
            OwnedBuffer result = default;
            NativeError error = new();
            try
            {
                result = s_Hierarchy_GetChildren(id, &error);
                error.ThrowIfSet();
                return result.ReadIDs();
            }
            finally
            {
                result.Release();
            }
        }

        internal static ulong Hierarchy_SetParent(ulong id, ulong parent, int mode)
        {
            NativeError error = new();
            var result = s_Hierarchy_SetParent(id, parent, mode, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static int Hierarchy_GetStatus(ulong scene, ulong request)
        {
            NativeError error = new();
            var result = s_Hierarchy_GetStatus(scene, request, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static string Hierarchy_GetReason(ulong scene, ulong request)
        {
            OwnedBuffer result = default;
            NativeError error = new();
            try
            {
                result = s_Hierarchy_GetReason(scene, request, &error);
                error.ThrowIfSet();
                return result.ReadString();
            }
            finally
            {
                result.Release();
            }
        }

        internal static void Transform_GetLocal(ulong id, int axis, out Vector3 value)
        {
            value = default;
            NativeError error = new();
            fixed (Vector3* valueData = &value)
                s_Transform_GetLocal(id, axis, valueData, &error);
            error.ThrowIfSet();
        }

        internal static void Transform_SetLocal(ulong id, int axis, ref Vector3 value)
        {
            NativeError error = new();
            fixed (Vector3* valueData = &value)
                s_Transform_SetLocal(id, axis, valueData, &error);
            error.ThrowIfSet();
        }

        internal static void Transform_GetWorldMatrix(ulong id, out Matrix4 value)
        {
            value = default;
            NativeError error = new();
            fixed (Matrix4* valueData = &value)
                s_Transform_GetWorldMatrix(id, valueData, &error);
            error.ThrowIfSet();
        }

        internal static ulong Entity_GetSceneIdentity()
        {
            NativeError error = new();
            var result = s_Entity_GetSceneIdentity(&error);
            error.ThrowIfSet();
            return result;
        }

        internal static bool Entity_IsValid(ulong id, ulong scene)
        {
            NativeError error = new();
            var result = s_Entity_IsValid(id, scene, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static void Entity_Destroy(ulong id, ulong scene)
        {
            NativeError error = new();
            s_Entity_Destroy(id, scene, &error);
            error.ThrowIfSet();
        }

        internal static ulong Entity_Instantiate(string path, ref Vector3 position, ref Vector3 rotation,
            ref Vector3 scale, bool replaceRotationAndScale)
        {
            NativeError error = new();
            ulong result;
            fixed (char* pathData = path)
            fixed (Vector3* positionData = &position, rotationData = &rotation, scaleData = &scale)
                result = s_Entity_Instantiate(new StringInput(pathData, path), positionData, rotationData,
                    scaleData, replaceRotationAndScale ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static bool SaveData_IsPersistent()
        {
            NativeError error = new();
            var result = s_SaveData_IsPersistent(&error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool AudioSourceComponent_Play(ulong entity)
        {
            NativeError error = new();
            var result = s_AudioSourceComponent_Play(entity, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static void AudioSourceComponent_Stop(ulong entity)
        {
            NativeError error = new();
            s_AudioSourceComponent_Stop(entity, &error);
            error.ThrowIfSet();
        }

        internal static string SaveData_Read(string slot)
        {
            OwnedBuffer result = default;
            NativeError error = new();
            try
            {
                fixed (char* slotData = slot)
                    result = s_SaveData_Read(new StringInput(slotData, slot), &error);
                error.ThrowIfSet();
                return result.ReadString();
            }
            finally
            {
                result.Release();
            }
        }

        internal static void SaveData_Write(string slot, string payload)
        {
            NativeError error = new();
            fixed (char* slotData = slot, payloadData = payload)
                s_SaveData_Write(new StringInput(slotData, slot), new StringInput(payloadData, payload), &error);
            error.ThrowIfSet();
        }

        internal static bool Entity_HasComponent(ulong entityID, Type componentType)
        {
            if (componentType?.Assembly != typeof(Component).Assembly)
                throw new InvalidOperationException("Component type has no native binding");
            string componentName = componentType.FullName;
            NativeError error = new();
            byte result;
            fixed (char* componentNameData = componentName)
                result = s_Entity_HasComponent(entityID, new StringInput(componentNameData, componentName), &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static ulong Entity_FindEntityByName(string name)
        {
            NativeError error = new();
            ulong result;
            fixed (char* nameData = name)
                result = s_Entity_FindEntityByName(new StringInput(nameData, name), &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void TransformComponent_GetScale(ulong id, out Vector3 scale)
        {
            scale = default;
            NativeError error = new();
            fixed (Vector3* scaleData = &scale)
                s_TransformComponent_GetScale(id, scaleData, &error);
            error.ThrowIfSet();
        }

        internal static void TransformComponent_SetScale(ulong id, ref Vector3 scale)
        {
            NativeError error = new();
            fixed (Vector3* scaleData = &scale)
                s_TransformComponent_SetScale(id, scaleData, &error);
            error.ThrowIfSet();
        }

        internal static void TransformComponent_GetTranslation(ulong entityID, out Vector3 translation)
        {
            translation = default;
            NativeError error = new();
            fixed (Vector3* translationData = &translation)
                s_TransformComponent_GetTranslation(entityID, translationData, &error);
            error.ThrowIfSet();
        }

        internal static void TransformComponent_SetTranslation(ulong entityID, ref Vector3 translation)
        {
            NativeError error = new();
            fixed (Vector3* translationData = &translation)
                s_TransformComponent_SetTranslation(entityID, translationData, &error);
            error.ThrowIfSet();
        }

        internal static void Rigidbody2DComponent_SetLinearVelocity(ulong entityID, ref Vector2 velocity)
        {
            NativeError error = new();
            fixed (Vector2* velocityData = &velocity)
                s_Rigidbody2DComponent_SetLinearVelocity(entityID, velocityData, &error);
            error.ThrowIfSet();
        }

        internal static float CameraComponent_GetOrthographicSize(ulong entityID)
        {
            NativeError error = new();
            var result = s_CameraComponent_GetOrthographicSize(entityID, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void CameraComponent_SetOrthographicSize(ulong entityID, float size)
        {
            NativeError error = new();
            s_CameraComponent_SetOrthographicSize(entityID, size, &error);
            error.ThrowIfSet();
        }

        internal static bool CameraComponent_Activate(ulong id, float seconds)
        {
            NativeError error = new();
            var result = s_CameraComponent_Activate(id, seconds, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static void CameraComponent_Flare(ulong id, float strength, bool soft)
        {
            NativeError error = new();
            s_CameraComponent_Flare(id, strength, soft ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
        }

        internal static bool Input_CapturePointer(bool capture)
        {
            NativeError error = new();
            var result = s_Input_CapturePointer(capture ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static float CameraComponent_GetAspectRatio(ulong entityID)
        {
            NativeError error = new();
            var result = s_CameraComponent_GetAspectRatio(entityID, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void Rigidbody2DComponent_ApplyLinearImpulse(ulong entityID, ref Vector2 impulse,
            ref Vector2 point, bool wake)
        {
            NativeError error = new();
            fixed (Vector2* impulseData = &impulse, pointData = &point)
                s_Rigidbody2DComponent_ApplyLinearImpulse(entityID, impulseData, pointData, wake ? (byte)1 : (byte)0,
                    &error);
            error.ThrowIfSet();
        }

        internal static void Rigidbody2DComponent_GetLinearVelocity(ulong entityID, out Vector2 linearVelocity)
        {
            linearVelocity = default;
            NativeError error = new();
            fixed (Vector2* linearVelocityData = &linearVelocity)
                s_Rigidbody2DComponent_GetLinearVelocity(entityID, linearVelocityData, &error);
            error.ThrowIfSet();
        }

        internal static Rigidbody2DComponent.BodyType Rigidbody2DComponent_GetType(ulong entityID)
        {
            NativeError error = new();
            var result = s_Rigidbody2DComponent_GetType(entityID, &error);
            error.ThrowIfSet();
            return (Rigidbody2DComponent.BodyType)result;
        }

        internal static void Rigidbody2DComponent_SetType(ulong entityID, Rigidbody2DComponent.BodyType type)
        {
            NativeError error = new();
            s_Rigidbody2DComponent_SetType(entityID, (int)type, &error);
            error.ThrowIfSet();
        }

        internal static void Rigidbody2DComponent_ApplyLinearImpulseToCenter(ulong entityID, ref Vector2 impulse,
            bool wake)
        {
            NativeError error = new();
            fixed (Vector2* impulseData = &impulse)
                s_Rigidbody2DComponent_ApplyLinearImpulseToCenter(entityID, impulseData, wake ? (byte)1 : (byte)0,
                    &error);
            error.ThrowIfSet();
        }

        internal static string TextComponent_GetText(ulong entityID)
        {
            OwnedBuffer result = default;
            NativeError error = new();
            try
            {
                result = s_TextComponent_GetText(entityID, &error);
                error.ThrowIfSet();
                return result.ReadString();
            }
            finally
            {
                result.Release();
            }
        }

        internal static void TextComponent_SetRichText(ulong entityID, string source, TextEmphasis[] spans)
        {
            NativeError error = new();
            fixed (char* sourceData = source)
            fixed (TextEmphasis* spansData = spans)
                s_TextComponent_SetRichText(entityID, new StringInput(sourceData, source), spansData,
                    spans?.Length ?? -1, &error);
            error.ThrowIfSet();
        }

        internal static int TextComponent_GetEmphasisCount(ulong entityID)
        {
            NativeError error = new();
            var result = s_TextComponent_GetEmphasisCount(entityID, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void TextComponent_GetEmphasis(ulong entityID, TextEmphasis[] spans)
        {
            NativeError error = new();
            fixed (TextEmphasis* spansData = spans)
                s_TextComponent_GetEmphasis(entityID, spansData, spans?.Length ?? -1, &error);
            error.ThrowIfSet();
        }

        internal static string TextComponent_GetFontFamily(ulong entityID)
        {
            OwnedBuffer result = default;
            NativeError error = new();
            try
            {
                result = s_TextComponent_GetFontFamily(entityID, &error);
                error.ThrowIfSet();
                return result.ReadString();
            }
            finally
            {
                result.Release();
            }
        }

        internal static int TextComponent_GetFontStyle(ulong entityID)
        {
            NativeError error = new();
            var result = s_TextComponent_GetFontStyle(entityID, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void TextComponent_SetFont(ulong entityID, string family, int style)
        {
            NativeError error = new();
            fixed (char* familyData = family)
                s_TextComponent_SetFont(entityID, new StringInput(familyData, family), style, &error);
            error.ThrowIfSet();
        }

        internal static void TextComponent_SetText(ulong entityID, string text)
        {
            NativeError error = new();
            fixed (char* textData = text)
                s_TextComponent_SetText(entityID, new StringInput(textData, text), &error);
            error.ThrowIfSet();
        }

        internal static void TextComponent_GetColor(ulong entityID, out Vector4 color)
        {
            color = default;
            NativeError error = new();
            fixed (Vector4* colorData = &color)
                s_TextComponent_GetColor(entityID, colorData, &error);
            error.ThrowIfSet();
        }

        internal static void TextComponent_SetColor(ulong entityID, ref Vector4 color)
        {
            NativeError error = new();
            fixed (Vector4* colorData = &color)
                s_TextComponent_SetColor(entityID, colorData, &error);
            error.ThrowIfSet();
        }

        internal static float TextComponent_GetKerning(ulong entityID)
        {
            NativeError error = new();
            var result = s_TextComponent_GetKerning(entityID, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void TextComponent_SetKerning(ulong entityID, float kerning)
        {
            NativeError error = new();
            s_TextComponent_SetKerning(entityID, kerning, &error);
            error.ThrowIfSet();
        }

        internal static float TextComponent_GetLineSpacing(ulong entityID)
        {
            NativeError error = new();
            var result = s_TextComponent_GetLineSpacing(entityID, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void TextComponent_SetLineSpacing(ulong entityID, float lineSpacing)
        {
            NativeError error = new();
            s_TextComponent_SetLineSpacing(entityID, lineSpacing, &error);
            error.ThrowIfSet();
        }

        internal static bool Input_IsKeyDown(KeyCode keycode)
        {
            NativeError error = new();
            var result = s_Input_IsKeyDown((ushort)keycode, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Input_IsMouseButtonDown(MouseCode button)
        {
            NativeError error = new();
            var result = s_Input_IsMouseButtonDown((ushort)button, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Input_GetMousePosition(out Vector2 position)
        {
            position = default;
            NativeError error = new();
            byte result;
            fixed (Vector2* positionData = &position)
                result = s_Input_GetMousePosition(positionData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static bool Input_GetMouseWorldPosition(out Vector2 position)
        {
            position = default;
            NativeError error = new();
            byte result;
            fixed (Vector2* positionData = &position)
                result = s_Input_GetMouseWorldPosition(positionData, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static double Scene_SolarTime(double value, bool write)
        {
            NativeError error = new();
            var result = s_Scene_SolarTime(value, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static bool Scene_DaylightPaused(bool value, bool write)
        {
            NativeError error = new();
            var result = s_Scene_DaylightPaused(value ? (byte)1 : (byte)0, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result != 0;
        }

        internal static float Scene_DaylightRate(float value, bool write)
        {
            NativeError error = new();
            var result = s_Scene_DaylightRate(value, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static float Scene_DaylightHaze(float value, bool write)
        {
            NativeError error = new();
            var result = s_Scene_DaylightHaze(value, write ? (byte)1 : (byte)0, &error);
            error.ThrowIfSet();
            return result;
        }

        internal static void Scene_LoadScene(string assetPath)
        {
            NativeError error = new();
            fixed (char* assetPathData = assetPath)
                s_Scene_LoadScene(new StringInput(assetPathData, assetPath), &error);
            error.ThrowIfSet();
        }
    }
}
