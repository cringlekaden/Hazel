namespace Hazel
{
    public class CharacterControllerComponent : Component
    {
        public enum GroundState { Grounded, Steep, Unsupported, Airborne }

        public struct Motion
        {
            public readonly Vector3 Velocity;
            public readonly Vector3 Facing;
            public readonly GroundState Ground;
            public readonly ulong JumpTick;
            public readonly ulong LandTick;
            public bool IsGrounded => Ground == GroundState.Grounded;

            internal Motion(Vector3 velocity, Vector3 facing, GroundState ground, ulong jumpTick, ulong landTick)
            {
                Velocity = velocity;
                Facing = facing;
                Ground = ground;
                JumpTick = jumpTick;
                LandTick = landTick;
            }
        }

        /// <summary>Holds a world XZ direction and speed in metres per second (0–30) until replaced.</summary>
        public bool SetMoveIntent(Vector3 worldDirection, float speed) =>
            InternalCalls.CharacterControllerComponent_SetMoveIntent(Entity.CheckedID, ref worldDirection, speed);

        /// <summary>Turns toward a nonzero world XZ direction at the next fixed tick.</summary>
        public bool SetFacingIntent(Vector3 worldDirection) =>
            InternalCalls.CharacterControllerComponent_SetFacingIntent(Entity.CheckedID, ref worldDirection);

        /// <summary>Queues a jump attempt for the next fixed tick. Ground contact determines whether it succeeds.</summary>
        public bool RequestJump() => InternalCalls.CharacterControllerComponent_RequestJump(Entity.CheckedID);
        /// <summary>Selects clip-driven motion when the controller has an extracting graph.</summary>
        public bool SetRootMotion(bool enabled) => InternalCalls.CharacterControllerComponent_SetRootMotion(Entity.CheckedID, enabled);

        public bool TryGetRootMotion(out bool enabled)
        {
            bool available = InternalCalls.CharacterControllerComponent_TryGetRootMotion(Entity.CheckedID, out int value);
            enabled = value != 0;
            return available;
        }

        /// <summary>Queues an authored turn, with +1 left and -1 right.</summary>
        public bool RequestTurn(int direction) => InternalCalls.CharacterControllerComponent_RequestTurn(Entity.CheckedID, direction);

        /// <summary>Places the feet and facing (world yaw in radians) at the next fixed tick and cuts interpolation history.</summary>
        public bool Teleport(Vector3 feet, float yaw) =>
            InternalCalls.CharacterControllerComponent_Teleport(Entity.CheckedID, ref feet, yaw);

        public bool RequestRestart() => InternalCalls.CharacterControllerComponent_RequestRestart(Entity.CheckedID);

        /// <summary>World-space metres over the last completed 60 Hz physics tick.</summary>
        public struct Displacements
        {
            public Vector3 RequestedPlanar, ActorPlanar, PlatformCarry, External, SupportRelative;
        }

        public bool TryGetDisplacements(out Displacements step)
        {
            step = new Displacements();
            return InternalCalls.CharacterControllerComponent_GetDisplacements(Entity.CheckedID,
                out step.RequestedPlanar, out step.ActorPlanar, out step.PlatformCarry, out step.External, out step.SupportRelative);
        }

        /// <summary>Reads the resolved pose signals. Event ticks are zero until the corresponding event occurs.</summary>
        public bool TryGetMotion(out Motion motion)
        {
            bool available = InternalCalls.CharacterControllerComponent_GetMotion(Entity.CheckedID,
                out Vector3 velocity, out Vector3 facing, out int support, out ulong jump, out ulong land);
            motion = new Motion(velocity, facing, (GroundState)support, jump, land);
            return available;
        }
    }
}
