using Hazel;

namespace CharacterCourse
{
    public class Driver : Entity
    {
        public bool Secondary;
        public bool CompareRootMotion;

        private CharacterControllerComponent m_Controller;
        private bool m_Armed;
        private bool m_JumpHeld;
        private bool m_RestartHeld;
        private bool m_ModeHeld, m_LeftTurnHeld, m_RightTurnHeld;

        void OnCreate()
        {
            m_Controller = GetComponent<CharacterControllerComponent>();
        }

        private static bool DirectionKey(KeyCode key) => Input.IsKeyDown(key) || Input.WasKeyPressed(key);

        void OnUpdate(float timestep)
        {
            if (m_Controller == null)
                return;
            if (!Input.GameplayEnabled)
            {
                m_Armed = m_JumpHeld = m_RestartHeld = false;
                m_ModeHeld = m_LeftTurnHeld = m_RightTurnHeld = false;
                return;
            }

            bool forward = DirectionKey(Secondary ? KeyCode.Up : KeyCode.W);
            bool back = DirectionKey(Secondary ? KeyCode.Down : KeyCode.S);
            bool right = DirectionKey(Secondary ? KeyCode.Right : KeyCode.D);
            bool left = DirectionKey(Secondary ? KeyCode.Left : KeyCode.A);
            bool run = DirectionKey(Secondary ? KeyCode.RightShift : KeyCode.LeftShift)
                || (!Secondary && DirectionKey(KeyCode.RightShift));
            KeyCode jumpKey = Secondary ? KeyCode.RightControl : KeyCode.Space;
            KeyCode restartKey = Secondary ? KeyCode.Enter : KeyCode.R;
            bool jump = Input.IsKeyDown(jumpKey);
            bool restart = Input.IsKeyDown(restartKey);

            if (!m_Armed)
            {
                m_Armed = !(forward || back || right || left || run || jump || restart);
                return;
            }

            if (Input.WasKeyPressed(restartKey) || (restart && !m_RestartHeld))
                m_Controller.RequestRestart();
            else if (Input.WasKeyPressed(jumpKey) || (jump && !m_JumpHeld))
                m_Controller.RequestJump();

            if (CompareRootMotion && !Secondary)
            {
                bool mode = Input.IsKeyDown(KeyCode.M);
                bool turnLeft = Input.IsKeyDown(KeyCode.Q);
                bool turnRight = Input.IsKeyDown(KeyCode.E);
                if ((Input.WasKeyPressed(KeyCode.M) || (mode && !m_ModeHeld))
                    && m_Controller.TryGetRootMotion(out bool extracting))
                    m_Controller.SetRootMotion(!extracting);
                if (Input.WasKeyPressed(KeyCode.Q) || (turnLeft && !m_LeftTurnHeld))
                    m_Controller.RequestTurn(1);
                else if (Input.WasKeyPressed(KeyCode.E) || (turnRight && !m_RightTurnHeld))
                    m_Controller.RequestTurn(-1);
                m_ModeHeld = mode;
                m_LeftTurnHeld = turnLeft;
                m_RightTurnHeld = turnRight;
            }

            m_JumpHeld = jump;
            m_RestartHeld = restart;

            Input.TryGetPrimaryCameraPlanarBasis(out Vector3 cameraForward, out Vector3 cameraRight);
            int along = (forward ? 1 : 0) - (back ? 1 : 0);
            int across = (right ? 1 : 0) - (left ? 1 : 0);
            Vector3 direction = cameraForward * along + cameraRight * across;
            m_Controller.SetMoveIntent(direction, run ? 3.5f : 1.35f);
            if (along != 0 || across != 0)
                m_Controller.SetFacingIntent(direction);
        }
    }
}
