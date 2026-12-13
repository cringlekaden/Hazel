using System;
using Hazel;

namespace Platformer;

internal static class Settings
{
    public static bool Unlocked => SaveData.Read("level") == "2";
    public static bool Music => SaveData.Read("music") != "off";
    public static int Volume => int.TryParse(SaveData.Read("volume"), out int value)
        ? Math.Clamp(value, 0, 4) : 3;

    public static void Apply(AudioSourceComponent track)
    {
        Game.AudioVolume = Volume * .25f;
        if (Music) track.Play();
        else track.Stop();
    }
}

public class Menu : Entity
{
    AudioSourceComponent music;
    Entity jumper;
    CameraComponent lens;
    Vector3 origin;
    float elapsed;

    void OnCreate()
    {
        lens = FindEntityByName("Camera").GetComponent<CameraComponent>();
        jumper = FindEntityByName("Jumper");
        origin = jumper.Translation;
        music = FindEntityByName("Music").GetComponent<AudioSourceComponent>();
        Settings.Apply(music);
        FindEntityByName("second").GetComponent<UIButtonComponent>().Interactable = Settings.Unlocked;
        if (!Settings.Unlocked) Label("second", "Level 2   Locked");
        Refresh();
    }

    void Label(string name, string text) =>
        FindEntityByName(name + " label").GetComponent<TextComponent>().Text = text;

    void Refresh()
    {
        Label("volume", $"Volume   {Settings.Volume * 25}%");
        Label("music", Settings.Music ? "Music   On" : "Music   Off");
    }

    void OnUpdate(float dt)
    {
        lens.OrthographicSize = Math.Max(10.8f, 19.2f / lens.AspectRatio);
        elapsed += dt;
        jumper.Translation = origin + new Vector3(0, .12f * MathF.Sin(2.4f * elapsed), 0);

        while (GameUI.TryConsumeEvent(out var input))
        {
            if (input.Kind == UIEventKind.Cancel && input.Screen.ID != ID)
                GetComponent<UICanvasComponent>().ReplaceTop();
            if (input.Kind != UIEventKind.Activated) continue;
            switch (input.Action)
            {
                case "play":
                case "first": Scene.LoadScene("Scenes/Level1.hazel"); return;
                case "second":
                    if (Settings.Unlocked) Scene.LoadScene("Scenes/Level2.hazel");
                    return;
                case "quit": Game.Exit(); return;
                case "levels": Open("Levels"); break;
                case "settings": Open("Settings"); break;
                case "controls": Open("Controls"); break;
                case "back": GetComponent<UICanvasComponent>().ReplaceTop(); break;
                case "volume":
                    SaveData.Write("volume", ((Settings.Volume + 1) % 5).ToString());
                    Game.AudioVolume = Settings.Volume * .25f;
                    Refresh();
                    break;
                case "music":
                    SaveData.Write("music", Settings.Music ? "off" : "on");
                    Settings.Apply(music);
                    Refresh();
                    break;
            }
            FindEntityByName("select").GetComponent<AudioSourceComponent>().Play();
        }
    }

    void Open(string name) => FindEntityByName(name).GetComponent<UICanvasComponent>().ReplaceTop();
}
