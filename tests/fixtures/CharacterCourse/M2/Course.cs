using Hazel;
using System;

namespace CharacterCourse
{
    public class Driver : Entity
    {
        public bool Secondary, InPlace;
        public bool CompareRootMotion;
        public int Markers;
        public ulong LastMarkerTick, MarkerHash;
        private bool started, switchedToInPlace;

        void OnUpdate(float dt)
        {
            if (started) return;
            var renderer = Children[0].GetComponent<MeshRendererComponent>();
            var controller = GetComponent<CharacterControllerComponent>();
            if (!(renderer.SetAnimationBool("Armed", true) &&
                  renderer.SetAnimationInteger("Route", Secondary ? 2 : 1) &&
                  renderer.SetAnimationFloat("Pace", Secondary ? 1f : .25f) &&
                  renderer.SetAnimationTrigger("Start") &&
                  controller.SetMoveIntent(
                      new Vector3(0, 0, -1), Secondary && !InPlace ? 3.5f : 1.35f)))
                throw new InvalidOperationException("Could not latch course intent");
            started = true;
        }

        protected override void OnAnimationMarker(string marker, string clip, ulong source, ulong tick)
        {
            if (marker != "Step" || source != (Secondary ? 124UL : 123UL) || tick < LastMarkerTick)
                throw new InvalidOperationException("Unexpected course marker");
            if (InPlace && !switchedToInPlace && tick > 15)
            {
                if (!GetComponent<CharacterControllerComponent>().SetRootMotion(false))
                    throw new InvalidOperationException("Could not switch to in-place locomotion");
                switchedToInPlace = true;
                Console.WriteLine($"Secondary actor switched to in-place at tick {tick}");
            }
            ++Markers;
            LastMarkerTick = tick;
            MarkerHash = unchecked(MarkerHash * 31 + tick);
        }
    }

    public class Checkpoint : Entity
    {
        public int Entries, Exits;
        public bool RetireOnEnter;
        public ulong EnterTick, ExitTick;
        protected override void OnSensorEnter(ulong actor, ulong tick)
        {
            if (actor != 120) throw new InvalidOperationException("Unexpected checkpoint actor");
            ++Entries;
            EnterTick = tick;
            if (RetireOnEnter) FindEntityByName("Player").Destroy();
            Console.WriteLine($"Checkpoint enter actor {actor} tick {tick}");
        }
        protected override void OnSensorExit(ulong actor, ulong tick)
        {
            if (actor != 120) throw new InvalidOperationException("Unexpected checkpoint actor");
            ++Exits;
            ExitTick = tick;
            Console.WriteLine($"Checkpoint exit actor {actor} tick {tick}");
        }
    }
}

namespace CharacterCourse
{
    public class Cargo : Entity
    {
        public int Queries, Contacts, Ends;
        public ulong FirstContactTick;

        void OnCreate()
        {
            uint cargo = Physics3D.Layer("Cargo");
            var body = GetComponent<Body3DComponent>();
            Vector3 start = Translation + new Vector3(0, 2, 0);
            Vector3 down = new Vector3(0, -4, 0);
            PhysicsHit3D ray, sweep;
            if (cargo == 0 || !Physics3D.RayCast(start, down, out ray, cargo) || ray.EntityID != ID ||
                !Physics3D.SweepSphere(.1f, start, down, out sweep, cargo) || sweep.EntityID != ID ||
                sweep.Fraction >= ray.Fraction || ray.Normal.Y < .99f)
                throw new InvalidOperationException("Cargo query failed");
            if (Physics3D.RayCast(start, down, out ray, cargo, QueryLayers3D.All, this))
                throw new InvalidOperationException("Ignored cargo still hit");
            Queries = 3;
            if (!body.SetVelocity(Vector3.Zero) || !body.AddImpulse(new Vector3(.8f, 0, 0)))
                throw new InvalidOperationException("Cargo command failed");
            Console.WriteLine("Cargo queries and launch passed");
        }

        protected override void OnBodyContactBegin(ulong other, ulong tick)
        {
            if (other != 906) throw new InvalidOperationException("Unexpected cargo contact");
            if (Contacts != Ends) throw new InvalidOperationException("Duplicate cargo contact");
            if (Contacts++ == 0) FirstContactTick = tick;
            Console.WriteLine($"Cargo contacted pad at tick {tick}");
        }
        protected override void OnBodyContactEnd(ulong other, ulong tick)
        {
            if (other != 906 || Contacts != Ends + 1) throw new InvalidOperationException("Unpaired cargo exit");
            ++Ends;
        }
    }

    public class CargoPad : Entity
    {
        public int Contacts, Ends;
        protected override void OnBodyContactBegin(ulong other, ulong tick) { if (other == 904) ++Contacts; }
        protected override void OnBodyContactEnd(ulong other, ulong tick) { if (other == 904) ++Ends; }
    }

    public class CargoZone : Entity
    {
        public int Entries, Exits;
        protected override void OnSensorEnter(ulong actor, ulong tick)
        {
            if (actor != 904) throw new InvalidOperationException("Unexpected cargo zone occupant");
            ++Entries;
            Console.WriteLine($"Cargo entered zone at tick {tick}");
        }
        protected override void OnSensorExit(ulong actor, ulong tick) { ++Exits; }
    }
}
