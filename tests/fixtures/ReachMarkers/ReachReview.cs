using Hazel;

namespace ReachReview
{
    public class Indicator : Entity
    {
        private TextComponent m_Text;
        private int m_Count;

        void OnCreate()
        {
            var name = ID == 123 ? "First marker indicator" : "Second marker indicator";
            m_Text = FindEntityByName(name).GetComponent<TextComponent>();
        }

        protected override void OnAnimationMarker(string marker, string clip, ulong sourceEntity, ulong tick)
        {
            if (marker != "ReachContact")
                return;
            ++m_Count;
            m_Text.Text = $"ReachContact  #{m_Count}\n{clip}  |  rig {sourceEntity}  |  tick {tick}";
            System.Console.WriteLine($"Managed marker {marker} clip {clip} rig {sourceEntity} tick {tick} count {m_Count}");
            m_Text.Color = m_Count % 2 == 1 ? new Vector4(.43f, 1f, .75f, 1f) : new Vector4(1f, .78f, .36f, 1f);
        }
    }

    public class Target : Entity
    {
        private Vector3 m_Home;
        private MeshRendererComponent m_Reach;
        private bool m_Sweep;
        private bool m_Automatic;
        private bool m_FullWeight = true;
        private float m_Time;

        void OnCreate()
        {
            m_Home = LocalTranslation;
            m_Automatic = System.Environment.GetEnvironmentVariable("HAZEL_REACH_DEMO") == "1";
            m_Reach = FindEntityByName("Player rig").GetComponent<MeshRendererComponent>();
        }

        void OnUpdate(float timestep)
        {
            if (m_Automatic)
            {
                LocalTranslation = Sweep(timestep);
                return;
            }
            if (!Input.GameplayEnabled)
                return;
            if (Input.WasKeyPressed(KeyCode.Space))
                m_Sweep = !m_Sweep;
            if (Input.WasKeyPressed(KeyCode.B))
            {
                m_FullWeight = !m_FullWeight;
                m_Reach.SetAnimationFloat("ReachWeight", m_FullWeight ? 1 : 0);
            }
            if (Input.WasKeyPressed(KeyCode.R))
            {
                m_Sweep = false;
                LocalTranslation = m_Home;
            }
            var point = LocalTranslation;
            if (m_Sweep)
                point = Sweep(timestep);
            else
            {
                float x = Held(KeyCode.D) - Held(KeyCode.A);
                float y = Held(KeyCode.W) - Held(KeyCode.S);
                float z = Held(KeyCode.E) - Held(KeyCode.Q);
                point += new Vector3(x, y, z) * (.46f * timestep);
            }
            LocalTranslation = point;
        }

        private Vector3 Sweep(float timestep)
        {
            m_Time += timestep;
            return m_Home + new Vector3(.24f * (float)System.Math.Sin(m_Time * 2),
                                       .13f * (float)System.Math.Sin(m_Time * 3), 0);
        }

        private static int Held(KeyCode key) => Input.IsKeyDown(key) ? 1 : 0;
    }
}
