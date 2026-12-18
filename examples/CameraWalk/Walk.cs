using System;
using Hazel;

namespace Starter3D
{
    // Keep the rig in gameplay. All three cameras use the same projection.
    public class Walk : Entity
    {
        public float Sensitivity = .0025f; // radians per mouse unit
        public float Distance = 5, Height = 2, Recovery = 6;
        Entity runner, cap, eyes, follow, dolly;
        TextComponent hint;
        float yaw, pitch, arm, time;
        int mode, flare = 2;
        bool looking, held, night, moving, cinema;
        Vector2 last;

        void OnCreate()
        {
            runner = FindEntityByName("Runner");
            cap = FindEntityByName("Cap");
            eyes = FindEntityByName("Eyes");
            follow = FindEntityByName("Follow");
            dolly = FindEntityByName("Dolly");
            hint = FindEntityByName("Controls").GetComponent<TextComponent>();
            arm = Distance;
            // A recreated script starts in Follow, including a reload during a blend.
            Switch(0);
        }

        void Refresh()
        {
            foreach (var camera in new[] { eyes, follow, dolly })
                if (camera != null && camera.IsValid)
                    camera.GetComponent<CameraComponent>()?.SetFlare(flare == 0 ? 0 : cinema ? .82f : .38f, flare == 2);
            string view = mode == 0 ? "Follow" : mode == 1 ? "First person" : night ? "Gallery" : "Day";
            string effect = flare == 0 ? "OFF" : flare == 1 ? "Current" : "Improved";
            hint.Text = $"{view}   /   1 Eyes   2 Follow   B Blend   3 Day   4 Night   P Pan   F {effect}   C {(cinema ? "Cinema" : "Subtle")}";
        }

        void Switch(int target, float seconds = 0)
        {
            var camera = target == 0 ? follow : target == 1 ? eyes : dolly;
            if (camera == null || !camera.IsValid || camera.GetComponent<CameraComponent>()?.Activate(seconds) != true) return;
            mode = target;
            Refresh();
        }

        void Look()
        {
            bool down = Input.GameplayEnabled && Input.IsMouseButtonDown(MouseCode.Right);
            bool start = down && !held;
            held = down;
            if (!down || Input.IsKeyDown(KeyCode.Escape) || mode == 2)
            {
                if (looking) Input.CapturePointer(false);
                looking = false;
                return;
            }
            if (start) looking = Input.CapturePointer(true);
            if (!looking || !Input.GetMousePosition(out var mouse)) return;
            if (!start)
            {
                yaw -= (mouse.X - last.X) * Sensitivity;
                pitch = Math.Clamp(pitch - (mouse.Y - last.Y) * Sensitivity, -1.25f, 1.25f);
            }
            last = mouse;
        }

        void OnUpdate(float dt)
        {
            if (runner == null || !runner.IsValid)
            {
                if (looking) Input.CapturePointer(false);
                looking = false;
                if (mode != 2) Switch(2);
                return;
            }
            if (Input.WasKeyPressed(KeyCode.F)) { flare = (flare + 1) % 3; Refresh(); }
            if (Input.WasKeyPressed(KeyCode.C)) { cinema = !cinema; Refresh(); }
            if (Input.WasKeyPressed(KeyCode.D1)) Switch(1);
            if (Input.WasKeyPressed(KeyCode.D2)) Switch(0);
            if (Input.WasKeyPressed(KeyCode.B)) Switch(mode == 0 ? 1 : 0, mode == 2 ? 0 : .72f);
            if (Input.WasKeyPressed(KeyCode.D3) || Input.WasKeyPressed(KeyCode.D4))
            {
                night = Input.WasKeyPressed(KeyCode.D4);
                moving = false;
                time = 0;
                Switch(2);
            }
            if (Input.WasKeyPressed(KeyCode.P) && mode == 2) moving = !moving;
            if (mode == 2 && moving) time += dt;
            if (dolly.IsValid)
            {
                float phase = MathF.Sin(time * .75f);
                dolly.Translation = new Vector3((night ? 50 : 0) + 6 * phase, 2, 5);
                dolly.LocalRotation = new Vector3(-.06f, .48f * MathF.Sin(time * 1.5f), 0);
            }
            Look();
            float x = runner.Translation.X, z = runner.Translation.Z;
            if (Input.GameplayEnabled && mode != 2)
            {
                float Axis(KeyCode a, KeyCode b) => (Input.IsKeyDown(a) ? 1 : 0) - (Input.IsKeyDown(b) ? 1 : 0);
                x = Math.Clamp(x + 3 * dt * Axis(KeyCode.D, KeyCode.A), -4, 5);
                z = Math.Clamp(z + 3 * dt * Axis(KeyCode.S, KeyCode.W), -5, 1);
            }
            if (Input.WasKeyPressed(KeyCode.R))
            {
                x = z = yaw = pitch = 0;
                arm = Distance;
                Switch(0);
            }
            runner.Translation = new Vector3(x,.65f,z);
            if (cap.IsValid) cap.Translation = new Vector3(x,1.38f,z);
            float sin = MathF.Sin(yaw), cos = MathF.Cos(yaw);
            if (eyes.IsValid)
            {
                eyes.Translation = new Vector3(x-.42f*sin,1.65f,z-.42f*cos);
                eyes.LocalRotation = new Vector3(pitch,yaw,0);
            }
            if (!follow.IsValid) return;
            float angle = Math.Clamp(pitch - .06f, -.85f, .12f);
            var pivot = new Vector3(x, Math.Max(1.6f,Height-.3f), z);
            var back = new Vector3(sin*MathF.Cos(angle),-MathF.Sin(angle),cos*MathF.Cos(angle));
            float reach = Math.Clamp(Distance,1,9);
            if (Physics3D.SweepSphere(.22f, pivot, back*reach, out var hit, ignore: runner))
                reach = Math.Max(.05f, reach*hit.Fraction-.06f);
            // Retract immediately. Only damp recovery, so rapid reversals cannot cross the wall.
            arm = Math.Min(reach, arm + (reach-arm)*(1-MathF.Exp(-Math.Max(.1f,Recovery)*dt)));
            follow.Translation = pivot + back*arm;
            follow.LocalRotation = new Vector3(angle,yaw,0);
        }

        void OnDestroy() { if (looking) Input.CapturePointer(false); }
    }
}
