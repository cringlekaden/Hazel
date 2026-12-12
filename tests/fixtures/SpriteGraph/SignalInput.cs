using Hazel;
using System;

namespace Signal
{
    public class SignalInput : Entity
    {
        private SpriteAnimationComponent animation;
        private bool activated;
        private float elapsed;
        private readonly bool traceRun = Environment.GetEnvironmentVariable("HAZEL_SPRITE_GRAPH_TRACE") == "1";

        void OnCreate() { animation = GetComponent<SpriteAnimationComponent>(); }

        void OnUpdate(float timestep)
        {
            elapsed += timestep;
            if (!activated && (Input.IsKeyDown(KeyCode.Space) || (traceRun && elapsed >= 1.0f)))
                activated = animation.SetGraphBool("Switch", true);
            if (traceRun && elapsed >= 2.25f)
                Game.Exit();
        }
    }
}
