using System;

namespace Hazel
{
    [Flags]
    public enum QueryLayers3D : uint { Solid = 1, QueryOnly = 2, Sensor = 4, All = 7 }

    public struct PhysicsHit3D
    {
        public ulong EntityID;
        public Vector3 Point, Normal;
        public float Fraction;
    }

    public static class Physics3D
    {
        public static uint Layer(string projectName) => InternalCalls.Physics3D_Layer(projectName);

        public static bool RayCast(Vector3 origin, Vector3 displacement, out PhysicsHit3D hit,
            uint categories = uint.MaxValue, QueryLayers3D layers = QueryLayers3D.Solid, Entity ignore = null)
            => Cast(false, 0, origin, displacement, categories, layers, ignore, out hit);

        public static bool SweepSphere(float radius, Vector3 origin, Vector3 displacement, out PhysicsHit3D hit,
            uint categories = uint.MaxValue, QueryLayers3D layers = QueryLayers3D.Solid, Entity ignore = null)
            => Cast(true, radius, origin, displacement, categories, layers, ignore, out hit);

        private static bool Cast(bool sphere, float radius, Vector3 origin, Vector3 displacement, uint categories,
            QueryLayers3D layers, Entity ignore, out PhysicsHit3D hit)
        {
            hit = new PhysicsHit3D();
            return InternalCalls.Physics3D_Cast(sphere, radius, ref origin, ref displacement, categories, (uint)layers,
                ignore == null ? 0UL : ignore.CheckedID, out hit.EntityID, out hit.Point, out hit.Normal, out hit.Fraction);
        }
    }

    public class Body3DComponent : Component
    {
        private enum Command { SetVelocity, SetAngularVelocity, AddImpulse, Wake, Sleep, Teleport, Reset }

        private bool Send(Command command, Vector3 value)
            => InternalCalls.Body3D_Command(Entity.CheckedID, (int)command, ref value);

        public bool SetVelocity(Vector3 metresPerSecond) => Send(Command.SetVelocity, metresPerSecond);
        public bool SetAngularVelocity(Vector3 radiansPerSecond) => Send(Command.SetAngularVelocity, radiansPerSecond);
        public bool AddImpulse(Vector3 newtonSeconds) => Send(Command.AddImpulse, newtonSeconds);
        public bool Wake() => Send(Command.Wake, Vector3.Zero);
        public bool Sleep() => Send(Command.Sleep, Vector3.Zero);
        public bool Teleport(Vector3 worldPosition) => Send(Command.Teleport, worldPosition);
        public bool Reset() => Send(Command.Reset, Vector3.Zero);
        public bool MoveKinematic(Vector3 worldPosition) => InternalCalls.Body3D_MoveKinematic(Entity.CheckedID, ref worldPosition);

        public bool TryGetVelocity(out Vector3 linear, out Vector3 angular, out bool awake)
        {
            bool available = InternalCalls.Body3D_Velocity(Entity.CheckedID, out linear, out angular, out int active);
            awake = active != 0;
            return available;
        }
    }
}
