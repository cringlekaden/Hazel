using System;
using Hazel;

namespace Platformer;

// Box2D owns collision and gravity. The suit can face left without mirroring the body.
internal sealed class Runner
{
    const float Speed = 7.4f, JumpSpeed = 13.9f;
    public readonly Entity Root;
    readonly Entity suit;
    readonly SpriteAnimationComponent animation;
    readonly Rigidbody2DComponent body;
    Vector2 suspended;
    float grace, buffer;
    bool cutJump;
    // Stable clip IDs from Tiles.hsprites, independent of frame order.
    const ulong Idle = 0x200, Run = 0x201, Jump = 0x202, Hit = 0x203;
    ulong pose = Idle;

    public Runner(Prefab prefab, Vector3 spawn)
    {
        Root = Entity.Instantiate(prefab, spawn);
        body = Root.GetComponent<Rigidbody2DComponent>();
        suit = Root.Children[0];
        animation = suit.GetComponent<SpriteAnimationComponent>();
    }

    public Vector2 Velocity => body.LinearVelocity;

    public void Freeze(bool hit)
    {
        suspended = Velocity;
        body.Type = Rigidbody2DComponent.BodyType.Kinematic;
        body.LinearVelocity = Vector2.Zero;
        if (hit) Pose(Hit);
        animation.Pause();
    }

    public void Resume()
    {
        body.Type = Rigidbody2DComponent.BodyType.Dynamic;
        body.LinearVelocity = suspended;
        animation.Resume();
    }

    void Pose(ulong id)
    {
        if (pose == id) return;
        animation.Play(new SpriteAnimation("Art/Tiles.hsprites", id));
        pose = id;
    }

    public void Bounce()
    {
        body.LinearVelocity = new Vector2(Velocity.X, 10.5f);
        cutJump = false;
        grace = 0;
    }

    public bool Move(float dt, bool landed)
    {
        int axis = (Input.IsKeyDown(KeyCode.D) || Input.IsKeyDown(KeyCode.Right) ? 1 : 0)
                 - (Input.IsKeyDown(KeyCode.A) || Input.IsKeyDown(KeyCode.Left) ? 1 : 0);
        bool pressed = Input.WasKeyPressed(KeyCode.Space) || Input.WasKeyPressed(KeyCode.Up)
            || Input.WasKeyPressed(KeyCode.W);
        bool held = Input.IsKeyDown(KeyCode.Space) || Input.IsKeyDown(KeyCode.Up) || Input.IsKeyDown(KeyCode.W);

        var speed = Velocity;
        float step = (landed ? (axis == 0 ? 72 : 55) : 36) * dt;
        speed.X += Math.Clamp(axis * Speed - speed.X, -step, step);

        // A late press just off an edge and an early press before landing both count.
        grace = landed ? .095f : grace - dt;
        buffer = pressed ? .12f : buffer - dt;
        bool jumped = grace > 0 && buffer > 0;
        if (jumped)
        {
            speed.Y = JumpSpeed;
            buffer = grace = 0;
            cutJump = true;
        }
        else if (cutJump && !held)
        {
            speed.Y = Math.Min(speed.Y, 6.4f);
            cutJump = false;
        }
        speed.Y = Math.Max(speed.Y, -19);
        body.LinearVelocity = speed;

        if (axis != 0)
        {
            var scale = suit.LocalScale;
            if (Math.Sign(scale.X) != axis)
                suit.LocalScale = new Vector3(-scale.X, scale.Y, scale.Z);
        }
        Pose(jumped || !landed ? Jump : Math.Abs(speed.X) > .4f ? Run : Idle);
        return jumped;
    }
}
