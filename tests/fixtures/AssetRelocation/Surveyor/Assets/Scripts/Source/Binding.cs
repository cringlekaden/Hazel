using Hazel;

namespace Relocation;

public class Actor : Entity
{
    void OnUpdate(float dt)
    {
        bool forward = Input.IsKeyDown(KeyCode.W);
        GetComponent<CharacterControllerComponent>().SetMoveIntent(new Vector3(0, 0, -1), forward ? 1.65f : 0);
        var rig = FindEntityByName("Field suit").GetComponent<MeshRendererComponent>();
        rig.SetAnimationBool("Moving", forward);
        rig.SetAnimationFloat("Forward", forward ? 1 : 0);
    }
}

public class Menu : Entity
{
    void OnUpdate(float dt)
    {
        while (GameUI.TryConsumeEvent(out var input))
            if (input.Kind == UIEventKind.Activated && input.Action == "go")
                GetComponent<UICanvasComponent>().Close();
    }
}
