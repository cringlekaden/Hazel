using Hazel;
using System;

namespace CharacterCourse
{
    public class Directional : Entity
    {
        public bool Secondary, Guided;
        private float elapsed;
        public int Markers;
        public ulong LastMarkerTick;
        private CharacterControllerComponent controller;
        private MeshRendererComponent rig;
        private float horizontal, vertical, yaw;
        private bool reaching = true;

        void OnCreate()
        {
            controller = GetComponent<CharacterControllerComponent>();
            rig = Children[0].GetComponent<MeshRendererComponent>();
        }

        private static float Axis(KeyCode positive, KeyCode negative)
        {
            return (Input.IsKeyDown(positive) ? 1 : 0) - (Input.IsKeyDown(negative) ? 1 : 0);
        }

        void OnUpdate(float dt)
        {
            if (!Input.GameplayEnabled) return;
            float x = Secondary ? Axis(KeyCode.Right, KeyCode.Left) : Axis(KeyCode.D, KeyCode.A);
            float y = Secondary ? Axis(KeyCode.Up, KeyCode.Down) : Axis(KeyCode.W, KeyCode.S);
            if (!Secondary && Input.WasKeyPressed(KeyCode.L))
            {
                Scene.LoadScene("Migrated.hazel");
                return;
            }
            if (x != 0 || y != 0) Guided = false;
            if (Guided)
            {
                elapsed += dt;
                if (elapsed < 6)
                {
                    double angle = elapsed * Math.PI / 3;
                    x = (Secondary ? -1 : 1) * (float)Math.Sin(angle);
                    y = (float)Math.Cos(angle);
                    if (!Secondary) rig.SetAnimationFloat("ReachWeight", Math.Min(1,Math.Max(0,elapsed-1)));
                }
                else Guided = false;
            }
            if (!Secondary && Input.WasKeyPressed(KeyCode.I))
            {
                reaching = !reaching;
                rig.SetAnimationFloat("ReachWeight", reaching ? 1 : 0);
            }
            if (!Secondary && Input.WasKeyPressed(KeyCode.T))
                rig.SetModelReach(new Vector3(-.35f,1.28f,.18f),new Vector3(-.7f,1.1f,-.1f));
            if (!Secondary && Input.WasKeyPressed(KeyCode.R)) rig.ClearModelReach();
            if (Secondary) rig.SetAnimationFloat("ReachWeight",0);
            if (!Secondary) yaw += Axis(KeyCode.Q, KeyCode.E) * dt;
            float approach = 1 - (float)Math.Exp(-12 * dt);
            horizontal += (x - horizontal) * approach;
            vertical += (y - vertical) * approach;
            if (Math.Abs(horizontal) < .001f) horizontal = 0;
            if (Math.Abs(vertical) < .001f) vertical = 0;
            rig.SetAnimationFloat("Side", horizontal);
            rig.SetAnimationFloat("Forward", vertical);
            rig.SetAnimationBool("Moving", horizontal != 0 || vertical != 0);
            controller.SetRootMotion(!Secondary);
            float cos = (float)Math.Cos(yaw), sin = (float)Math.Sin(yaw);
            controller.SetFacingIntent(new Vector3(-sin, 0, -cos));
            // The blend's outer edge is the unit diamond.
            float divisor = Math.Max(1, Math.Abs(horizontal) + Math.Abs(vertical));
            float vx = 1.716f * horizontal / divisor;
            float vz = -(vertical >= 0 ? 1.654f : 1.282f) * vertical / divisor;
            var velocity = new Vector3(cos * vx + sin * vz, 0, -sin * vx + cos * vz);
            controller.SetMoveIntent(velocity, (float)Math.Sqrt(vx * vx + vz * vz));
        }

        protected override void OnAnimationMarker(string marker, string clip, ulong source, ulong tick)
        {
            ++Markers;
            LastMarkerTick = tick;
        }
    }
}
