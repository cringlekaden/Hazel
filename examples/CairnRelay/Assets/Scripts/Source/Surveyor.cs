using Hazel;
using System;

namespace CairnRelay
{
    public class Surveyor : Entity
    {
        CharacterControllerComponent controller;
        MeshRendererComponent rig;
        TextComponent journal;
        UICanvasComponent menu;
        Entity camera;
        int reached;
        float running;
        bool resumed;

        void OnCreate()
        {
            controller = GetComponent<CharacterControllerComponent>();
            rig = FindEntityByName("Field suit").GetComponent<MeshRendererComponent>();
            journal = FindEntityByName("Dispatch").GetComponent<TextComponent>();
            menu = FindEntityByName("Route menu").GetComponent<UICanvasComponent>();
            camera = FindEntityByName("Orbit camera");
            int saved;
            if (int.TryParse(SaveData.Read("checkpoint"), out saved))
                reached = Math.Min(2, Math.Max(0, saved));
            journal.Text = "CAIRN RELAY     /     The salt causeway\nCarry the survey prism through three copper gates.";
        }

        public void Stamp(int number)
        {
            if (number != reached + 1 || menu.IsOpen) return;
            reached = number;
            SaveData.Write("checkpoint", reached == 3 ? "0" : reached.ToString());
            FindEntityByName("Signal chime").GetComponent<AudioSourceComponent>().Play();
            Brief();
            if (reached == 3) menu.Open();
        }

        public void Brief()
        {
            string[] instructions = {
                "Pass between the copper standards at Tide Station.",
                "Climb the stairs to the Wind Terrace.",
                "Ride the ferry to the receiver beyond the channel.",
                "Signal received. All three stations are connected."
            };
            journal.Text = "CAIRN RELAY     /     " + reached + " of 3\n" + instructions[reached];
        }

        public void ResumeRoute()
        {
            if (!resumed && reached > 0) ReturnToStation();
            resumed = true;
            Brief();
        }

        public bool Complete { get { return reached == 3; } }

        void ReturnToStation()
        {
            Vector3[] spots = {new Vector3(0,.12f,9), new Vector3(0,.12f,2), new Vector3(0,1.05f,-7)};
            controller.Teleport(spots[Math.Min(2,reached)], 0);
        }

        static float Axis(KeyCode positive, KeyCode negative)
        {
            return (Input.IsKeyDown(positive) ? 1 : 0) - (Input.IsKeyDown(negative) ? 1 : 0);
        }

        void OnUpdate(float dt)
        {
            if (menu.IsOpen)
            {
                controller.SetMoveIntent(Vector3.Zero, 0);
                rig.SetAnimationBool("Moving", false);
                return;
            }
            if (Input.WasKeyPressed(KeyCode.Escape))
            {
                menu.Open();
                journal.Text = "CAIRN RELAY     /     Field journal\nEnter the causeway to resume.";
                return;
            }
            if (Translation.Y < -3 || Input.WasKeyPressed(KeyCode.R))
            {
                ReturnToStation();
                Brief();
                return;
            }
            camera.LocalRotation += new Vector3(0, Axis(KeyCode.Q,KeyCode.E)*dt*1.5f,0);
            Vector3 forward, right;
            if (!Input.TryGetPrimaryCameraPlanarBasis(out forward, out right)) return;
            Vector3 direction = forward*Axis(KeyCode.W,KeyCode.S) + right*Axis(KeyCode.D,KeyCode.A);
            bool moving = Math.Abs(direction.X) + Math.Abs(direction.Z) > .01f;
            float side = Axis(KeyCode.D, KeyCode.A), ahead = Axis(KeyCode.W, KeyCode.S);
            float divisor = Math.Max(1f, Math.Abs(side) + Math.Abs(ahead));
            rig.SetAnimationFloat("Side", side / divisor);
            rig.SetAnimationFloat("Forward", ahead / divisor);
            bool jog = moving && Input.IsKeyDown(KeyCode.LeftShift);
            running = jog ? running + dt : 0;
            bool sprint = running > .65f;
            controller.SetMoveIntent(direction, sprint ? 5.7f : jog ? 3.7f : 1.65f);
            if (moving) controller.SetFacingIntent(direction);
            if (Input.WasKeyPressed(KeyCode.Space)) controller.RequestJump();
            rig.SetAnimationBool("Moving",moving);
            rig.SetAnimationBool("Run",jog);
            rig.SetAnimationBool("Sprint",sprint);
            if (Input.WasKeyPressed(KeyCode.F))
            {
                PhysicsHit3D hit;
                if (Physics3D.SweepSphere(.45f, Translation+new Vector3(0,.45f,0), forward*2f,
                    out hit, Physics3D.Layer("Cargo")))
                    FindEntityByName("Survey crate").GetComponent<Body3DComponent>().AddImpulse(forward*6);
            }
        }
    }

    public class Ferry : Entity
    {
        Entity passenger;
        Body3DComponent hull;
        UICanvasComponent journal;
        Vector3 dock;
        float progress;
        bool outbound;
        void OnCreate()
        {
            dock = Translation;
            passenger = FindEntityByName("Surveyor");
            journal = FindEntityByName("Route menu").GetComponent<UICanvasComponent>();
            hull = GetComponent<Body3DComponent>();
        }
        void OnUpdate(float dt)
        {
            if (journal.IsOpen) return;
            Vector3 p = passenger.Translation;
            if (progress <= 0 && Math.Abs(p.X - dock.X) < 1.45f &&
                p.Z < dock.Z + .45f && p.Z > dock.Z - 1.4f &&
                p.Y > .70f && p.Y < 1.25f) outbound = true;
            if (progress >= 1 && (p.Z < -17.2f || p.Y < .2f || p.Z > -10.7f)) outbound = false;
            float next = Math.Max(0,Math.Min(1,progress + (outbound ? dt : -dt) / 3.0f));
            if (next == progress) return;
            progress = next;
            float eased = progress * progress * (3 - 2 * progress);
            hull.MoveKinematic(dock + new Vector3(0,0,-3.7f*eased));
        }
    }

    public class Relay : Entity
    {
        public int Number;
        protected override void OnSensorEnter(ulong visitor, ulong tick)
        {
            Entity player = FindEntityByName("Surveyor");
            if (player.ID == visitor) player.As<Surveyor>().Stamp(Number);
        }
    }

    public class RouteMenu : Entity
    {
        int volume;
        void OnCreate()
        {
            if (!int.TryParse(SaveData.Read("volume"), out volume)) volume = 3;
            Game.AudioVolume = volume / 4f;
        }
        void OnUpdate(float dt)
        {
            UIEvent e;
            while (GameUI.TryConsumeEvent(out e))
            {
                if (e.Kind != UIEventKind.Activated) continue;
                var player = FindEntityByName("Surveyor").As<Surveyor>();
                if (e.Action == "restart" || (e.Action == "go" && player.Complete))
                {
                    SaveData.Write("checkpoint","0");
                    Scene.LoadScene("Scenes/Causeway.hazel");
                    return;
                }
                if (e.Action == "go")
                {
                    GetComponent<UICanvasComponent>().Close();
                    player.ResumeRoute();
                }
                if (e.Action == "volume")
                {
                    volume = (volume + 1) % 5;
                    Game.AudioVolume = volume / 4f;
                    SaveData.Write("volume",volume.ToString());
                    FindEntityByName("Signal chime").GetComponent<AudioSourceComponent>().Play();
                    FindEntityByName("Dispatch").GetComponent<TextComponent>().Text = "CAIRN RELAY     /     Volume " + (volume*25) + "%";
                }
            }
        }
    }
}
