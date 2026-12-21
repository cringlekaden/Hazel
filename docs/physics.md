# Physics

## 2D platforms

Use a dynamic **Rigidbody 2D** with a collider for the player. Use static boxes for the ground. Keep physics bodies at the root and attach artwork as children. Test contact in **Simulate**, then use **Play** for scripted input. The 2D physics step follows frame time. Check fast movement at different frame rates.

In [Platformer](../examples/Platformer/README.md), move a ledge and its matching **Ground** box together. Keep Ground numbers consecutive. [Level.cs](../examples/Platformer/Assets/Scripts/Source/Level.cs) tests the tops of those boxes. [Runner.cs](../examples/Platformer/Assets/Scripts/Source/Runner.cs) buffers a jump for 120 ms and allows 95 ms of grace after leaving a ledge.

## 3D bodies

Add **Collider 3D** to an unscaled root. Choose **Static** for the floor, **Kinematic** for a moving platform or **Dynamic** for a crate. Put a scaled mesh on a child. Both collision masks must admit the other body’s category.

If Play or Simulate refuses a body, open **View → Problems** and check the named entity’s **Collider 3D**. A dynamic solid needs an inner radius of at least 0.05 m. For example, a saved sphere with radius 0.02 m opens for repair. Set **Radius** to 0.05 m or more, check the root scale is 1 on every axis, then retry **Simulate** or **Play**. A convex hull needs at least four points that do not all lie on one plane. Apply the same checks to prefabs and additional scenes selected for export.

A sensor reports overlaps at tick boundaries. A fast object can pass through between ticks. Use a ray or sphere sweep for continuous checks. [Body commands and queries](../Hazel-ScriptCore/Source/Hazel/Scene/Physics3D.cs)

## Character controller

A Jolt character uses a fixed upright capsule, 1.70 m tall with a 0.30 m radius. Its origin is at the feet. Step height is 0.32 m and takeoff speed is 4.8 m/s. Rolling in [Endless Runner](../examples/EndlessRunner/README.md) changes the pose and obstacle rules. The capsule stays upright.

Try this script on an entity with **Character Controller** above a static floor. Use A and D to move and Space to jump.

```csharp
using Hazel;

public class Walker : Entity
{
    void OnUpdate(float dt)
    {
        if (Game.SimulationPaused) return;
        var motor = GetComponent<CharacterControllerComponent>();
        int x = (Input.IsKeyDown(KeyCode.D) ? 1 : 0)
              - (Input.IsKeyDown(KeyCode.A) ? 1 : 0);
        motor.SetMoveIntent(new Vector3(x, 0, 0), x == 0 ? 0 : 5);
        if (Input.WasKeyPressed(KeyCode.Space) &&
            motor.TryGetMotion(out var motion) && motion.IsGrounded)
            motor.RequestJump();
    }
}
```

Movement persists until replaced. The next 60 Hz tick resolves a jump. Read `JumpTick` and `LandTick` from the last completed motion to detect actual events. [Drive the animation graph](animation.md#skeletal-animation)
