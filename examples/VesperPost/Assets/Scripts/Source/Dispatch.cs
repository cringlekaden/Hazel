using System;
using Hazel;

namespace VesperPost
{
    public class Framing : Entity
    {
        CameraComponent camera;
        void OnCreate() { camera = GetComponent<CameraComponent>(); }
        void OnUpdate(float dt) { camera.OrthographicSize = Math.Max(13.5f, 24f / camera.AspectRatio); }
    }

    public class Dispatch : Entity
    {
        public int Crossing;
        readonly Entity[] flowers = new Entity[3];
        Entity[] thistles;
        Vector3[] stems;
        Entity courier, lantern;
        Rigidbody2DComponent body;
        UICanvasComponent menu;
        TextComponent message, hud;
        int gathered, volume;
        float elapsed;
        bool failed, departing;

        bool InFlight { get { return Crossing == 1 || Crossing == 2; } }
        string Route { get { return Crossing == 1 ? "Glasshouse" : "CopperFen"; } }

        void OnCreate()
        {
            menu = GetComponent<UICanvasComponent>();
            message = FindEntityByName("Message").GetComponent<TextComponent>();
            if (!int.TryParse(SaveData.Read("volume"), out volume)) volume = 3;
            volume = Math.Max(0, Math.Min(4, volume));
            Game.AudioVolume = volume / 4f;
            if (!InFlight)
            {
                if (Crossing == 0 && SaveData.Read("route") == "2")
                    message.Text = "Your Copper Fen delivery is waiting.";
                return;
            }
            courier = FindEntityByName("Courier");
            body = courier.GetComponent<Rigidbody2DComponent>();
            hud = FindEntityByName("HUD").GetComponent<TextComponent>();
            lantern = FindEntityByName("Delivery");
            for (int i = 0; i < flowers.Length; i++)
                flowers[i] = FindEntityByName("Bloom " + (i + 1));
            thistles = new Entity[Crossing + 1];
            stems = new Vector3[thistles.Length];
            for (int i = 0; i < stems.Length; i++)
            {
                thistles[i] = FindEntityByName("Thistle " + (i + 1));
                stems[i] = thistles[i].Translation;
            }
        }

        void Travel(string scene)
        {
            departing = true;
            Scene.LoadScene("Scenes/" + scene + ".hazel");
        }

        void Action(string action)
        {
            switch (action)
            {
                case "volume":
                    volume = (volume + 1) % 5;
                    Game.AudioVolume = volume / 4f;
                    SaveData.Write("volume", volume.ToString());
                    Sound("Bloom");
                    message.Text = "Volume   " + (volume * 25) + "%";
                    break;
                case "fly": Travel(SaveData.Read("route") == "2" ? "CopperFen" : "Glasshouse"); break;
                case "again": SaveData.Write("route", "1"); Travel("Glasshouse"); break;
                case "home": Travel("PostOffice"); break;
                case "retry": Travel(Route); break;
                case "resume":
                    if (failed) Travel(Route);
                    else { menu.Close(); message.Text = "Find the gold flowers. Avoid red thistles."; }
                    break;
            }
        }

        void Sound(string name) { FindEntityByName(name + " sound").GetComponent<AudioSourceComponent>().Play(); }

        static bool Near(Vector3 p, Vector3 q, float r)
        {
            float x = p.X - q.X, y = p.Y - q.Y;
            return x*x + y*y < r*r;
        }

        static int Held(KeyCode first, KeyCode second)
        {
            return Input.IsKeyDown(first) || Input.IsKeyDown(second) ? 1 : 0;
        }

        void OnUpdate(float dt)
        {
            bool wasOpen = menu.IsOpen;
            UIEvent input;
            while (!departing && GameUI.TryConsumeEvent(out input))
            {
                if (input.Kind == UIEventKind.Activated) Action(input.Action);
                if (input.Kind == UIEventKind.Cancel && InFlight && !failed) menu.Close();
            }
            if (departing || !InFlight || wasOpen || menu.IsOpen) return;
            if (Input.WasKeyPressed(KeyCode.Escape))
            {
                body.LinearVelocity = Vector2.Zero;
                menu.Open();
                message.Text = "Flight paused";
                return;
            }

            elapsed += dt;
            Vector3 p = courier.Translation;
            float x = Held(KeyCode.D, KeyCode.Right) - Held(KeyCode.A, KeyCode.Left);
            float y = Held(KeyCode.W, KeyCode.Up) - Held(KeyCode.S, KeyCode.Down);
            Vector2 direction = new Vector2(x, y);
            Vector2 target = direction * (5.8f / Math.Max(1f, direction.Length()));
            Vector2 speed = body.LinearVelocity;
            float blend = Math.Min(1f, dt * 12);
            speed.X += (target.X - speed.X) * blend;
            speed.Y += (target.Y - speed.Y) * blend;
            if ((p.X < -10 && speed.X < 0) || (p.X > 10 && speed.X > 0)) speed.X = 0;
            if ((p.Y < -4.6 && speed.Y < 0) || (p.Y > 4.6 && speed.Y > 0)) speed.Y = 0;
            body.LinearVelocity = speed;

            for (int i = 0; i < thistles.Length; i++)
            {
                Vector3 stem = stems[i];
                stem.Y += 2.2f * (float)Math.Sin(elapsed * (.85 + .13*i) + i);
                thistles[i].Translation = stem;
                thistles[i].LocalRotation = new Vector3(0, 0, elapsed * .7f);
                if (Near(p, stem, .70f))
                {
                    failed = true;
                    FindEntityByName("resume").GetComponent<UIRectComponent>().Visible = false;
                    Sound("Gust");
                    body.LinearVelocity = Vector2.Zero;
                    menu.Open();
                    GameUI.Focus(FindEntityByName("retry"));
                    message.Text = "Caught in the thistles. Restart this crossing to try again.";
                    return;
                }
            }
            for (int i = 0; i < flowers.Length; i++)
            {
                if (flowers[i] == null || !Near(p, flowers[i].Translation, .77f)) continue;
                flowers[i].Destroy();
                flowers[i] = null;
                gathered++;
                Sound("Bloom");
                hud.Text = "Moonflowers   " + gathered + " / 3";
                if (gathered == 3) message.Text = "The post is ready. Fly to the amber lantern.";
            }
            if (gathered == 3 && Near(p, lantern.Translation, .9f))
            {
                Sound("Delivery");
                SaveData.Write("route", Crossing == 1 ? "2" : "1");
                Travel(Crossing == 1 ? "CopperFen" : "FirstLight");
            }
        }
    }
}
