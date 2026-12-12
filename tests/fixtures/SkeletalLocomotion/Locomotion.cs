using System;
using Hazel;

namespace SkeletalLocomotion {
    public abstract class SpeedDriver : Entity {
        protected abstract KeyCode MoveKey { get; }
        protected abstract KeyCode RunKey { get; }
        private MeshRendererComponent mesh;
        private float previous = -1f;

        protected void Initialize() {
            mesh = GetComponent<MeshRendererComponent>();
            if (mesh.SetAnimationFloat("Missing", 1f) || mesh.SetAnimationFloat("Speed", Single.NaN))
                throw new InvalidOperationException("Skeletal graph accepted an invalid Float binding");
        }

        protected void UpdateSpeed(float speedOverride) {
            float input = Input.IsKeyDown(RunKey) ? 3.5f : (Input.IsKeyDown(MoveKey) ? 1.3f : 0f);
            float speed = speedOverride >= 0f ? speedOverride : input;
            if (!mesh.SetAnimationFloat("Speed", speed))
                throw new InvalidOperationException("Locomotion requires a compiled skeletal graph with a Speed Float");
            if (previous != speed) {
                Console.WriteLine(GetType().Name + " Speed " + speed);
                previous = speed;
            }
        }
    }

    public sealed class FirstCharacter : SpeedDriver {
        public float SpeedOverride = -1f;
        protected override KeyCode MoveKey { get { return KeyCode.W; } }
        protected override KeyCode RunKey { get { return KeyCode.R; } }
        void OnCreate() { Initialize(); }
        void OnUpdate(float timestep) { UpdateSpeed(SpeedOverride); }
    }

    public sealed class SecondCharacter : SpeedDriver {
        public float SpeedOverride = -1f;
        protected override KeyCode MoveKey { get { return KeyCode.Up; } }
        protected override KeyCode RunKey { get { return KeyCode.Right; } }
        void OnCreate() { Initialize(); }
        void OnUpdate(float timestep) { UpdateSpeed(SpeedOverride); }
    }
}
