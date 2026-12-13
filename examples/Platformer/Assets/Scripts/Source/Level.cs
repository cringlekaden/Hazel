using System;
using System.Collections.Generic;
using Hazel;

namespace Platformer;

public class Level : Entity
{
    public int Number;
    public Prefab Player;

    Runner runner;
    Entity camera, clouds, hills, flag, exit;
    CameraComponent lens;
    Vector3 spawn;
    bool reached;
    float elapsed;
    UICanvasComponent overlay, pause;
    Entity[] coins, spikes;
    int collected;
    readonly List<Patrol> enemies = new();
    readonly List<(float left, float right, float top)> ground = new();
    readonly List<SpriteAnimationComponent> loops = new();

    void OnCreate()
    {
        Settings.Apply(FindEntityByName("Music").GetComponent<AudioSourceComponent>());
        pause = FindEntityByName("Pause").GetComponent<UICanvasComponent>();
        camera = FindEntityByName("Camera");
        lens = camera.GetComponent<CameraComponent>();
        clouds = FindEntityByName("Clouds");
        hills = FindEntityByName("Hills");
        flag = FindEntityByName("Checkpoint");
        exit = FindEntityByName("Exit");
        coins = FindEntityByName("Coins").Children;
        spikes = FindEntityByName("Spikes").Children;
        foreach (var coin in coins) loops.Add(coin.GetComponent<SpriteAnimationComponent>());
        foreach (var path in FindEntityByName("Enemies").Children)
        {
            var enemy = new Patrol(path.Children[0]);
            enemies.Add(enemy);
            loops.Add(enemy.Sprite.GetComponent<SpriteAnimationComponent>());
        }
        // Each static box spans its root's scale. Cache only the top faces for jump eligibility.
        for (int i = 1; ; i++)
        {
            var block = FindEntityByName("Ground " + i);
            if (block == null) break;
            var p = block.Translation;
            var half = block.Scale * .5f;
            ground.Add((p.X - half.X, p.X + half.X, p.Y + half.Y));
        }
        RefreshCount();
        spawn = FindEntityByName("Start").Translation;
        Spawn();
    }

    void RefreshCount() =>
        FindEntityByName("Count").GetComponent<TextComponent>().Text = $"{collected} / {coins.Length}";

    void Spawn()
    {
        runner = new Runner(Player, spawn);
        Follow(spawn, 1);
    }

    void Follow(Vector3 p, float blend)
    {
        // Follow the course horizontally. Jump arcs stay visible without vertical camera bob.
        lens.OrthographicSize = Math.Max(10.8f, 13 / lens.AspectRatio);
        float half = Math.Min(25, lens.OrthographicSize * lens.AspectRatio * .5f);
        float target = Math.Clamp(p.X + 2.1f, half, exit.Translation.X + 3 - half);
        float x = camera.Translation.X;
        x += (target - x) * blend;
        camera.Translation = new Vector3(x, 3.1f, 0);
        clouds.Translation = new Vector3(x * .92f, 0, 0);
        hills.Translation = new Vector3(x * .68f, 0, 0);
    }

    void Sound(string name) => FindEntityByName(name).GetComponent<AudioSourceComponent>().Play();

    void Show(string screen)
    {
        runner.Freeze(screen == "Retry");
        foreach (var loop in loops) if (loop.Entity.IsValid) loop.Pause();
        overlay = FindEntityByName(screen).GetComponent<UICanvasComponent>();
        overlay.Open();
    }

    void HandleMenu()
    {
        while (GameUI.TryConsumeEvent(out var input))
        {
            if (input.Kind == UIEventKind.Cancel && overlay.Entity.ID == pause.Entity.ID)
                runner.Resume();
            else if (input.Kind != UIEventKind.Activated) continue;
            else switch (input.Action)
            {
                case "resume": runner.Resume(); break;
                case "retry":
                    runner.Root.Destroy();
                    Spawn();
                    break;
                case "restart": Scene.LoadScene($"Scenes/Level{Number}.hazel"); return;
                case "next": Scene.LoadScene("Scenes/Level2.hazel"); return;
                case "home": Scene.LoadScene("Scenes/Menu.hazel"); return;
                default: continue;
            }
            foreach (var loop in loops) if (loop.Entity.IsValid) loop.Resume();
            overlay.Close();
            overlay = null;
            return;
        }
    }

    bool OnFloor(Vector3 p)
    {
        if (Math.Abs(runner.Velocity.Y) > .01f) return false;
        foreach (var box in ground)
            if (p.X > box.left - .33f && p.X < box.right + .33f && Math.Abs(p.Y - .54f - box.top) < .04f)
                return true;
        return false;
    }

    static bool Touches(Vector3 p, Vector3 q, float x, float y) =>
        Math.Abs(p.X - q.X) < x && Math.Abs(p.Y - q.Y) < y;

    void OnUpdate(float dt)
    {
        if (overlay != null) { HandleMenu(); return; }
        if (Input.WasKeyPressed(KeyCode.Escape)) { Show("Pause"); return; }
        if (Input.WasKeyPressed(KeyCode.R)) { Scene.LoadScene($"Scenes/Level{Number}.hazel"); return; }

        elapsed += dt;
        var p = runner.Root.Translation;
        Follow(p, 1 - MathF.Exp(-9 * dt));
        if (p.Y < -1.5f || HitHazard(p))
        {
            Sound("hurt");
            Show("Retry");
            return;
        }
        if (runner.Move(dt, OnFloor(p))) Sound("jump");

        foreach (var coin in coins)
        {
            if (!coin.IsValid || !Touches(p, coin.Translation, .59f, .79f)) continue;
            coin.Destroy();
            collected++;
            Sound("coin");
            RefreshCount();
        }
        if (!reached && p.X >= flag.Translation.X - .4f)
        {
            reached = true;
            spawn = flag.Translation + new Vector3(0, -.2f, 1);
            var wave = flag.GetComponent<SpriteAnimationComponent>();
            wave.Play(new SpriteAnimation("Art/Tiles.hsprites", 0x206));
            loops.Add(wave);
            Sound("gem");
        }
        if (p.X >= exit.Translation.X - .45f)
        {
            if (Number == 1) SaveData.Write("level", "2");
            FindEntityByName("Music").GetComponent<AudioSourceComponent>().Stop();
            FindEntityByName("Result").GetComponent<TextComponent>().Text = $"Coins   {collected} / {coins.Length}";
            Sound("Clear");
            Show("Complete");
        }
    }

    bool HitHazard(Vector3 p)
    {
        foreach (var spike in spikes)
            if (Touches(p, spike.Translation, .62f, .44f)) return true;
        foreach (var enemy in enemies)
        {
            if (!enemy.Sprite.IsValid) continue;
            enemy.Move(elapsed);
            var q = enemy.Sprite.Translation;
            if (!Touches(p, q, .77f, .69f)) continue;
            if (runner.Velocity.Y >= 0 || p.Y < q.Y + .1f) return true;
            enemy.Sprite.Destroy();
            runner.Bounce();
            Sound("bump");
        }
        return false;
    }

    // The parent's origin is the midpoint. Move its child to set the patrol radius.
    sealed class Patrol
    {
        public readonly Entity Sprite;
        readonly float radius;

        public Patrol(Entity sprite)
        {
            Sprite = sprite;
            radius = sprite.LocalTranslation.X;
        }

        public void Move(float time)
        {
            float phase = time * 1.48f;
            Sprite.LocalTranslation = new Vector3(radius * MathF.Cos(phase), 0, 0);
            var scale = Sprite.LocalScale;
            if ((scale.X < 0) != (MathF.Sin(phase) < 0))
                Sprite.LocalScale = new Vector3(-scale.X, scale.Y, scale.Z);
        }
    }
}
