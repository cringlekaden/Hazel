using System;
using Hazel;

namespace EndlessRunner;

public class Runner : Entity
{
    public int Seed;
    readonly Block[] blocks = new Block[7];
    CharacterControllerComponent motor;
    MeshRendererComponent rig;
    Entity camera;
    Screens ui;
    Course course;
    AudioSourceComponent coin, jump, roll, hit;
    int target, coins;
    double distance;
    float rollTime, jumpBuffer, failure;
    float feetAtImpact;
    bool playing;

    void OnCreate()
    {
        motor = GetComponent<CharacterControllerComponent>();
        rig = FindEntityByName("Athlete").GetComponent<MeshRendererComponent>();
        camera = FindEntityByName("Camera");
        ui = new Screens(this);
        coin = Sound("coin");
        jump = Sound("jump");
        roll = Sound("bump");
        hit = Sound("hurt");
        for (int i = 0; i < blocks.Length; ++i)
            blocks[i] = new Block(FindEntityByName("Block " + i), FindEntityByName("Row " + i),
                                  FindEntityByName("Trail " + i));
        ShowTitle();
    }

    AudioSourceComponent Sound(string name) => FindEntityByName(name).GetComponent<AudioSourceComponent>();

    void Reset(bool start)
    {
        if (playing) ui.SaveBest((int)distance);
        Game.SimulationPaused = false;
        playing = start;
        target = coins = 0;
        distance = rollTime = failure = jumpBuffer = 0;
        motor.SetMoveIntent(Vector3.Zero, 0);
        motor.Teleport(Vector3.Zero, 0);
        rig.SetAnimationBool("Failed", false);
        rig.SetAnimationBool("Started", true);
        rig.SetAnimationBool("Rolling", false);
        rig.SetAnimationFloat("Side", 0);
        rig.SetAnimationFloat("Pace", 0);
        rig.SetAnimationFloat("FootPlacementWeight", 0);
        course = new Course(Seed == 0 ? Random.Shared.Next() : Seed);
        for (int i = 0; i < blocks.Length; ++i)
            blocks[i].Place((start ? 1 - i : i - 1) * Course.Length, start && i >= 2 ? course : null);
    }

    void ShowTitle()
    {
        Reset(false);
        blocks[1].Preview();
        camera.LocalRotation = new(-.046f, MathF.PI, 0);
        camera.Translation = new(1.22f, 1.12f, -3.15f);
    }

    void Start()
    {
        Reset(true);
        ui.Show("HUD");
        ui.Score(0, 0);
        camera.LocalRotation = new(-.255f, 0, 0);
        camera.Translation = new(0, 3.28f, ui.Far ? 7.4f : 5.7f);
    }

    void OnUpdate(float dt)
    {
        switch (ui.Action())
        {
            case "play": case "retry": case "restart": Start(); return;
            case "menu": case "home": ShowTitle(); ui.Show("Menu"); return;
            case "resume": Game.SimulationPaused = false; ui.Show("HUD"); return;
            case "pause": Pause(); return;
        }
        if (!playing || Game.SimulationPaused) return;
        if (Input.WasKeyPressed(KeyCode.R)) { Start(); return; }
        if (failure > 0)
        {
            Vector3 view = camera.Translation;
            float shift = feetAtImpact - 2.12f;
            camera.Translation = new(view.X + (shift - view.X) * (1 - MathF.Exp(-5 * dt)), view.Y, view.Z);
            failure -= dt;
            if (failure <= 0) { playing = false; ui.Show("Game Over"); }
            return;
        }
        if (Input.WasKeyPressed(KeyCode.Escape)) { Pause(); return; }

        // Keep the controller at z=0. Double precision is only needed for the odometer.
        dt = Math.Min(dt, 1f / 20);
        float speed = Math.Min(Course.TopSpeed, 7.6f + (float)distance * .009f);
        Vector3 feet = Translation;
        Move(feet, speed, dt);
        Follow(feet, dt);
        int before = coins;
        int metres = (int)distance;
        float step = speed * dt;
        distance += step;
        bool clear = true;
        foreach (var block in blocks)
            clear &= block.Advance(step, blocks.Length * Course.Length, course, feet, rollTime > 0, ref coins);
        if (!clear)
        {
            motor.SetMoveIntent(Vector3.Zero, 0);
            rig.SetAnimationBool("Failed", true);
            rig.SetAnimationFloat("FootPlacementWeight", 0);
            hit.Play();
            ui.Finish((int)distance, coins);
            feetAtImpact = feet.X;
            failure = .85f;
            return;
        }
        if (coins != before) coin.Play();
        if (coins != before || (int)distance != metres) ui.Score((int)distance, coins);
    }

    void Pause()
    {
        if (!playing || failure > 0) return;
        Game.SimulationPaused = true;
        ui.Show("Paused");
    }

    void Move(Vector3 feet, float speed, float dt)
    {
        if (Input.WasKeyPressed(KeyCode.A) || Input.WasKeyPressed(KeyCode.Left)) target--;
        if (Input.WasKeyPressed(KeyCode.D) || Input.WasKeyPressed(KeyCode.Right)) target++;
        target = Math.Clamp(target, -1, 1);
        float dx = target * Course.LaneWidth - feet.X;
        float side = Math.Clamp(dx * 1.75f, -1, 1);
        motor.SetMoveIntent(new(side, 0, 0), Math.Abs(side) * 12);
        motor.SetFacingIntent(new(side * .52f, 0, -1));
        motor.TryGetMotion(out var motion);
        rollTime = Math.Max(0, rollTime - dt);
        jumpBuffer -= dt;
        if (Input.WasKeyPressed(KeyCode.Space) || Input.WasKeyPressed(KeyCode.W) ||
            Input.WasKeyPressed(KeyCode.Up)) jumpBuffer = .13f;
        if (motion.IsGrounded && rollTime == 0)
        {
            if (jumpBuffer > 0)
            {
                motor.RequestJump();
                jump.Play();
                jumpBuffer = 0;
            }
            else if (Input.WasKeyPressed(KeyCode.S) || Input.WasKeyPressed(KeyCode.Down))
            {
                rollTime = .72f;
                roll.Play();
            }
        }
        rig.SetAnimationFloat("Side", side);
        rig.SetAnimationFloat("Pace", speed);
        rig.SetAnimationBool("Rolling", rollTime > 0);
        rig.SetAnimationFloat("FootPlacementWeight", motion.IsGrounded && rollTime == 0 ? .35f : 0);
    }

    void Follow(Vector3 feet, float dt)
    {
        Vector3 focus = new(feet.X * .64f, 3.28f + feet.Y * .18f, ui.Far ? 7.4f : 5.7f);
        float keep = MathF.Exp(-8 * dt);
        camera.Translation = camera.Translation * keep + focus * (1 - keep);
    }
}
