using Hazel;

namespace CharacterCourse
{
    public class ReviewIntro : Entity
    {
        public bool Secondary;
        private float elapsed;

        void OnUpdate(float dt)
        {
            elapsed += dt;
            var controller = GetComponent<CharacterControllerComponent>();
            controller.SetMoveIntent(new Vector3(0,0,-1), Secondary ? 1.35f : 2.8f);
            if (!Secondary && (elapsed >= 2 || Input.WasKeyPressed(KeyCode.Enter)))
                Scene.LoadScene("CharacterCourse.hazel");
        }
    }

    public class ReviewCheckpoint : Entity
    {
        protected override void OnSensorEnter(ulong actor, ulong tick)
        {
            System.Console.WriteLine($"Review checkpoint enter {actor} at {tick}");
        }
        protected override void OnSensorExit(ulong actor, ulong tick)
        {
            System.Console.WriteLine($"Review checkpoint exit {actor} at {tick}");
        }
    }
}
