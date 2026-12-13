using System;
using Hazel;

namespace EndlessRunner;

internal sealed class Screens
{
    readonly Runner player;
    readonly AudioSourceComponent select;
    readonly TextComponent score, coins, best;
    int record, volume;
    public bool Far { get; private set; }

    public Screens(Runner owner)
    {
        player = owner;
        select = Find("select").GetComponent<AudioSourceComponent>();
        score = Text("Distance");
        coins = Text("Coins");
        best = Text("Best");
        int.TryParse(SaveData.Read("best"), out record);
        volume = int.TryParse(SaveData.Read("volume"), out int v) ? Math.Clamp(v, 0, 4) : 3;
        Far = SaveData.Read("camera") == "far";
        Apply();
    }

    Entity Find(string name) => player.FindEntityByName(name);
    TextComponent Text(string name) => Find(name).GetComponent<TextComponent>();
    public void Show(string name)
    {
        var hud = Find("HUD").GetComponent<UICanvasComponent>();
        bool wasPlaying = hud.Visible;
        hud.Visible = name == "HUD";
        if (hud.Visible)
        {
            if (!wasPlaying) GameUI.PopScreen();
            return;
        }
        var screen = Find(name).GetComponent<UICanvasComponent>();
        if (wasPlaying) screen.Open();
        else screen.ReplaceTop();
    }

    void Apply()
    {
        Game.AudioVolume = volume * .25f;
        Text("volume label").Text = $"Volume   {volume * 25}%";
        Text("view label").Text = Far ? "Camera   Far" : "Camera   Near";
    }

    public void Score(int metres, int count)
    {
        score.Text = $"{metres} m";
        coins.Text = count.ToString();
        best.Text = $"Best   {Math.Max(metres, record)} m";
    }

    public void SaveBest(int metres)
    {
        if (metres > record)
        {
            record = metres;
            SaveData.Write("best", record.ToString());
        }
    }

    public void Finish(int metres, int count)
    {
        Score(metres, count);
        SaveBest(metres);
        Text("Result").Text = $"{metres} m     {count} coins";
        Text("Record").Text = $"Best   {record} m";
    }

    public string Action()
    {
        while (GameUI.TryConsumeEvent(out var e))
        {
            if (e.Kind == UIEventKind.Cancel)
            {
                if (e.Screen.ID == Find("Paused").ID) return "resume";
                if (e.Screen.ID == Find("Controls").ID || e.Screen.ID == Find("Settings").ID) Show("Menu");
            }
            if (e.Kind != UIEventKind.Activated) continue;
            select.Play();
            switch (e.Action)
            {
                case "settings": Show("Settings"); break;
                case "controls": Show("Controls"); break;
                case "back": case "close": Show("Menu"); break;
                case "volume":
                    volume = (volume + 1) % 5;
                    SaveData.Write("volume", volume.ToString());
                    Apply();
                    break;
                case "view":
                    Far = !Far;
                    SaveData.Write("camera", Far ? "far" : "near");
                    Apply();
                    break;
                case "quit": Game.Exit(); break;
                default: return e.Action;
            }
        }
        return null;
    }
}
