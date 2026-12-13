using System;
using Hazel;

namespace Sponza;

public sealed class Gallery : Entity
{
    static readonly string[] States = { "Day", "Evening", "Night" };
    static readonly string[] Views = { "Atrium", "Upper gallery", "Lower corridor", "Stone floor",
                                      "Silk and glass", "Flight helmet", "Motor study", "Lanterns" };
    static readonly uint[] Scales = { 50, 60, 67, 80, 100 };
    static readonly string[] Presets = { "Custom", "Performance", "Balanced", "Quality" };
    // One handoff between scenes in the same script assembly. No camera state on disk.
    static (int state, int view, Vector3 position, Vector3 rotation)? arrival;
    ViewOptions options, defaults;
    int state, view, preset;
    bool menu, touring, dragging, metal;
    Vector2 previous;
    float elapsed;
    TextComponent Text(string name) => FindEntityByName(name).GetComponent<TextComponent>();
    UICanvasComponent Screen(string name) => FindEntityByName(name).GetComponent<UICanvasComponent>();

    void OnCreate()
    {
        state = Array.FindIndex(States, name => FindEntityByName(name)?.ID == ID);
        defaults = options = ViewOptions.Read(out metal);
        if (arrival is { } a && a.state == state)
        {
            view = a.view;
            Translation = a.position;
            LocalRotation = a.rotation;
        }
        arrival = null;
        var saved = SaveData.Read("rendering")?.Split(',');
        if (saved?.Length == 5 && uint.TryParse(saved[0], out var scale) &&
            Array.IndexOf(Scales, scale) >= 0 && uint.TryParse(saved[1], out var samples) &&
            samples is 1 or 2 or 4 && uint.TryParse(saved[2], out var mode) && mode <= 2 &&
            uint.TryParse(saved[3], out var flags) && flags < 32 &&
            int.TryParse(saved[4], out var index) && index >= 0 && index < Presets.Length)
        {
            options.RenderScalePercent = scale;
            options.OpaqueSamples = samples;
            options.Reconstruction = (Reconstruction)mode;
            options.Effects = (ViewEffects)flags;
            preset = index;
            options.Apply();
        }
    }

    void Refresh()
    {
        Text("light label").Text = "Light    " + States[state];
        Text("view label").Text = "View    " + Views[view];
        Text("tour label").Text = touring ? "Stop tour" : "Camera tour";
        Text("preset label").Text = "Preset    " + Presets[preset];
        Text("scale label").Text = $"Scale    {options.RenderScalePercent}%";
        Text("recon label").Text = !metal ? "Basic" : options.Reconstruction switch
        {
            Reconstruction.MetalFXSpatial => "MetalFX spatial",
            Reconstruction.MetalFXTemporal => "MetalFX temporal",
            _ => options.Effects.HasFlag(ViewEffects.TemporalAA) ? "Native TAA" : "Basic"
        };
        Text("samples label").Text = !metal ? "MSAA unavailable" :
            options.Reconstruction == Reconstruction.MetalFXSpatial ? "MSAA inactive" : $"MSAA    {options.OpaqueSamples}×";
        Text("Device").Text = metal ? "Metal 4    /    Requested settings" : "OpenGL    /    Basic reconstruction";
        void Effect(string action, string title, ViewEffects bit) =>
            Text(action + " label").Text = title + (options.Effects.HasFlag(bit) ? "    On" : "    Off");
        Effect("shadows", "Sun shadows", ViewEffects.Shadows);
        if (metal) Effect("ao", "Occlusion", ViewEffects.Occlusion);
        else Text("ao label").Text = "Occlusion unavailable";
        Effect("ssr", "Reflections", ViewEffects.Reflections);
        Effect("bloom", "Bloom", ViewEffects.Bloom);
    }

    void Save()
    {
        options.Apply();
        SaveData.Write("rendering", $"{options.RenderScalePercent},{options.OpaqueSamples},{(uint)options.Reconstruction},{(uint)options.Effects},{preset}");
        Refresh();
    }

    void Change(string action)
    {
        if (!metal && (action == "samples" || action == "recon" || action == "ao")) return;
        if (action == "samples" && options.Reconstruction == Reconstruction.MetalFXSpatial) return;
        int next = preset % 3 + 1;
        preset = 0;
        switch (action)
        {
            case "preset":
                preset = next;
                options.RenderScalePercent = next == 1 ? 60u : next == 2 ? 80u : 100u;
                options.OpaqueSamples = 1;
                options.Effects &= ViewEffects.TemporalAA;
                if (next >= 2) options.Effects |= ViewEffects.Shadows | ViewEffects.Occlusion | ViewEffects.Bloom;
                if (next == 3) options.Effects |= ViewEffects.Reflections;
                break;
            case "scale":
                options.RenderScalePercent = Scales[(Array.IndexOf(Scales, options.RenderScalePercent) + 1) % Scales.Length];
                break;
            case "samples":
                options.OpaqueSamples = options.OpaqueSamples == 4 ? 1 : options.OpaqueSamples * 2;
                break;
            case "recon":
                if (options.Reconstruction == Reconstruction.Basic && !options.Effects.HasFlag(ViewEffects.TemporalAA))
                    options.Effects |= ViewEffects.TemporalAA;
                else
                {
                    options.Reconstruction = (Reconstruction)(((int)options.Reconstruction + 1) % 3);
                    options.Effects &= ~ViewEffects.TemporalAA;
                }
                break;
            case "shadows": options.Effects ^= ViewEffects.Shadows; break;
            case "ao": options.Effects ^= ViewEffects.Occlusion; break;
            case "ssr": options.Effects ^= ViewEffects.Reflections; break;
            case "bloom": options.Effects ^= ViewEffects.Bloom; break;
            default: return;
        }
        Save();
    }

    void Jump(int index)
    {
        touring = false;
        view = index % Views.Length;
        var mark = FindEntityByName(Views[view]);
        Translation = mark.LocalTranslation;
        LocalRotation = mark.LocalRotation;
    }

    void Light(int index)
    {
        if (state == index) return;
        arrival = (index, view, Translation, LocalRotation);
        Scene.LoadScene("Scenes/" + States[index] + ".hazel");
    }

    void Close()
    {
        GameUI.PopScreen();
        menu = false;
    }

    void OnUpdate(float dt)
    {
        if (menu)
        {
            while (GameUI.TryConsumeEvent(out var e))
            {
                if (e.Kind == UIEventKind.Cancel)
                {
                    if (e.Screen.ID == FindEntityByName("Gallery").ID) Close();
                    else Screen("Gallery").ReplaceTop();
                    return;
                }
                if (e.Kind != UIEventKind.Activated) continue;
                switch (e.Action)
                {
                    case "resume": Close(); break;
                    case "graphics": Screen("Rendering").ReplaceTop(); break;
                    case "help": Screen("Controls").ReplaceTop(); break;
                    case "back": case "close": Screen("Gallery").ReplaceTop(); break;
                    case "tour": Close(); Tour(); break;
                    case "light": Close(); Light((state + 1) % 3); break;
                    case "view": Close(); Jump(view + 1); break;
                    case "reset": Close(); Jump(0); preset = 0; options = defaults; Save(); Light(0); break;
                    case "quit": Game.Exit(); break;
                    default: Change(e.Action); break;
                }
                return;
            }
            return;
        }
        if (!Input.GameplayEnabled) { dragging = false; return; }
        if (Input.WasKeyPressed(KeyCode.Escape))
        {
            Refresh();
            Screen("Gallery").Open();
            menu = true;
            dragging = false;
            return;
        }
        if (Input.WasKeyPressed(KeyCode.L)) { Light((state + 1) % 3); return; }
        if (Input.WasKeyPressed(KeyCode.Space)) Tour();
        if (Input.WasKeyPressed(KeyCode.V)) Jump(view + 1);
        for (int i = 0; i < Views.Length; ++i)
            if (Input.WasKeyPressed((KeyCode)((int)KeyCode.D1 + i))) Jump(i);
        dt = Math.Min(.1f, dt);
        if (touring) Travel(dt);
        else Fly(dt);
    }

    void Tour()
    {
        touring = !touring;
        elapsed = 0;
        dragging = false;
    }

    void Travel(float dt)
    {
        // A slow continuous crane move along the open centre of the courtyard.
        elapsed += dt;
        float t = elapsed * MathF.PI / 24;
        Translation = new(-9.5f * MathF.Cos(t), 1.58f + 5.45f * (.5f - .5f * MathF.Cos(t)), -.76f * MathF.Cos(t));
        LocalRotation = new(.21f * MathF.Cos(t), -1.69f - t + .4f * MathF.Sin(2 * t), 0);
    }

    static float Axis(KeyCode positive, KeyCode negative) =>
        (Input.IsKeyDown(positive) ? 1 : 0) - (Input.IsKeyDown(negative) ? 1 : 0);

    void Fly(float dt)
    {
        Vector3 r = LocalRotation;
        r.X += Axis(KeyCode.Up, KeyCode.Down) * dt;
        r.Y += Axis(KeyCode.Left, KeyCode.Right) * dt;
        if (Input.IsMouseButtonDown(MouseCode.Right) && Input.GetMousePosition(out var mouse))
        {
            if (dragging)
            {
                r.Y -= (mouse.X - previous.X) * .004f;
                r.X -= (mouse.Y - previous.Y) * .004f;
            }
            previous = mouse;
            dragging = true;
        }
        else dragging = false;
        r.X = Math.Clamp(r.X, -1.55f, 1.55f);
        LocalRotation = r;
        float speed = dt * (Input.IsKeyDown(KeyCode.LeftShift) ? 7 : Input.IsKeyDown(KeyCode.LeftControl) ? .55f : 2.6f);
        float f = Axis(KeyCode.W, KeyCode.S), s = Axis(KeyCode.D, KeyCode.A);
        float h = f * MathF.Cos(r.X);
        Translation += new Vector3(s * MathF.Cos(r.Y) - h * MathF.Sin(r.Y),
            Axis(KeyCode.E, KeyCode.Q) + f * MathF.Sin(r.X),
            -s * MathF.Sin(r.Y) - h * MathF.Cos(r.Y)) * speed;
    }
}
