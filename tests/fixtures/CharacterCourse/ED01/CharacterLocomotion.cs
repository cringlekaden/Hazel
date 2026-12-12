using Hazel;
using System;

namespace CharacterCourse
{
    public class CharacterLocomotion : Entity
    {
        public bool Secondary;
        public Entity Rig;
        private CharacterControllerComponent controller;
        private MeshRendererComponent rig;
        private float horizontal, vertical;
        public Entity FollowCamera;
        private float runHeld, gaitSpeed;
        private bool reaching;
        private bool footPlacement = true;

        void OnCreate()
        {
            controller = GetComponent<CharacterControllerComponent>();
            rig = Rig.GetComponent<MeshRendererComponent>();
        }

        private static float Axis(KeyCode positive, KeyCode negative)
        {
            return (Input.IsKeyDown(positive) ? 1 : 0) - (Input.IsKeyDown(negative) ? 1 : 0);
        }

        void OnUpdate(float dt)
        {
            float x = Secondary ? Axis(KeyCode.Right, KeyCode.Left) : Axis(KeyCode.D, KeyCode.A);
            float y = Secondary ? Axis(KeyCode.Up, KeyCode.Down) : Axis(KeyCode.W, KeyCode.S);
            if (Input.WasKeyPressed(Secondary ? KeyCode.P : KeyCode.F))
            {
                footPlacement = !footPlacement;
                rig.SetAnimationFloat("FootPlacementWeight", footPlacement ? 1 : 0);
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
            float turn = Secondary ? 0 : Axis(KeyCode.Q, KeyCode.E);
            rig.SetAnimationFloat("TurnIntent", turn);
            if (turn != 0 && FollowCamera != null)
            {
                var angles = FollowCamera.LocalRotation;
                angles.Y += turn * dt;
                FollowCamera.LocalRotation = angles;
            }
            float approach = 1 - (float)Math.Exp(-12 * dt);
            horizontal += (x - horizontal) * approach;
            vertical += (y - vertical) * approach;
            if (Math.Abs(horizontal) < .001f) horizontal = 0;
            if (Math.Abs(vertical) < .001f) vertical = 0;
            rig.SetAnimationFloat("LateralIntent", horizontal);
            rig.SetAnimationFloat("ForwardIntent", vertical);
            bool running = Input.IsKeyDown(Secondary ? KeyCode.RightShift : KeyCode.LeftShift)
                && vertical > .65f && Math.Abs(horizontal) < .15f;
            runHeld = running ? runHeld + dt : 0;
            bool sprinting = runHeld >= .55f;

            if (Input.WasKeyPressed(Secondary ? KeyCode.Enter : KeyCode.Space))
                controller.RequestJump();
            controller.SetRootMotion(Secondary);
            if (!Input.TryGetPrimaryCameraPlanarBasis(out var forward, out var right)) return;
            controller.SetFacingIntent(forward);
            // The blend's outer edge is the unit diamond.
            float divisor = Math.Max(1, Math.Abs(horizontal) + Math.Abs(vertical));
            float vx = 1.661f * horizontal / divisor;
            float strideSpeed = sprinting ? 5.916f : running ? 4.197f : 1.601f;
            gaitSpeed += (strideSpeed - gaitSpeed) * approach;
            float vz = (vertical >= 0 ? gaitSpeed : 1.241f) * vertical / divisor;
            var velocity = right * vx + forward * vz;
            float speed = (float)Math.Sqrt(vx * vx + vz * vz);
            rig.SetAnimationFloat("RequestedSpeed", speed);
            controller.SetMoveIntent(velocity, speed);

            // The in-place actor animates its completed step. The extracting actor
            // needs intent to produce the next step even while pressed against a wall.
            float side = horizontal, ahead = vertical, realized = speed;
            if (controller.TryGetDisplacements(out var step))
            {
                var actorVelocity = step.ActorPlanar * 60;
                realized = (float)Math.Sqrt(actorVelocity.X * actorVelocity.X + actorVelocity.Z * actorVelocity.Z);
                rig.SetAnimationFloat("VerticalVelocity", step.SupportRelative.Y * 60);
                if (!Secondary)
                {
                    side = Math.Max(-1, Math.Min(1, (actorVelocity.X * right.X + actorVelocity.Z * right.Z) / 1.661f));
                    float travel = actorVelocity.X * forward.X + actorVelocity.Z * forward.Z;
                    ahead = Math.Max(-1, Math.Min(1, travel / (travel >= 0 ? Math.Max(.1f, gaitSpeed) : 1.241f)));
                }
            }
            rig.SetAnimationFloat("Side", side);
            rig.SetAnimationFloat("Forward", ahead);
            rig.SetAnimationBool("Moving", Math.Abs(side) + Math.Abs(ahead) > .025f);
            rig.SetAnimationBool("Run", running && (Secondary || realized > 2.1f));
            rig.SetAnimationBool("Sprint", sprinting && (Secondary || realized > 4.7f));
        }
    }
}
