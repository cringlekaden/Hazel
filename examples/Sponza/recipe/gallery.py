"""Assemble the gallery, then capture each room under its own lighting."""

import json
import math
import os
import subprocess

import yaml


def author(assets, intel):
    views = [
        ("Atrium", [-8.86, 1.53, -0.66], [0.23, -1.66, 0]),
        ("Upper gallery", [9.25, 7.15, 1.95], [-0.18, 1.38, 0]),
        ("Lower corridor", [-9.7, 1.57, -4.72], [0.055, -1.55, 0]),
        ("Stone floor", [-6.5, 0.36, 1.32], [0.05, -1.39, 0]),
        ("Silk and glass", [-5.48, 1.51, 2.99], [-0.21, 2.89, 0]),
        ("Flight helmet", [6.56, 1.62, -3.37], [-0.11, 0.31, 0]),
        ("Motor study", [6.97, 1.52, 1.21], [-0.46, 0.56, 0]),
        ("Lanterns", [8.4, 2.3, -1.12], [0.16, 1.67, 0]),
    ]

    def add(tag, pos=[0, 0, 0], rot=[0, 0, 0], scale=1, parent=0, **components):
        idx = len(entities) + 1
        entities.append(
            dict(
                Entity=idx,
                TagComponent=dict(Tag=tag),
                Relationship=dict(
                    Parent=parent,
                    Order=sum(
                        1 for x in entities if x["Relationship"]["Parent"] == parent
                    ),
                ),
                TransformComponent=dict(
                    Translation=pos,
                    Rotation=rot,
                    Scale=[scale] * 3 if type(scale) != list else scale,
                ),
                **components,
            )
        )
        return idx

    def model(m, tag, pos, yaw=0, scale=1, parent=0):
        group = add(tag, pos, [0, yaw, 0], scale, parent)
        data = yaml.safe_load((assets / "Models" / m / "Model.hprefab").read_text())
        for obj in data["Entities"]:
            if "MeshRendererComponent" not in obj:
                continue
            t = obj["TransformComponent"]
            add(
                obj["TagComponent"]["Tag"],
                t["Translation"],
                t["Rotation"],
                t["Scale"],
                group,
                MeshRendererComponent=obj["MeshRendererComponent"],
            )
        return group

    def panel(title, order):
        return add(
            title,
            UICanvasComponent=dict(
                ReferenceSize=[1280, 720],
                SortOrder=order,
                Visible=True,
                Enabled=True,
                Modal=True,
                Screen=dict(Managed=True, InitiallyOpen=False, Cancel=2, EventOwner=1),
            ),
        )

    def rect(name, parent, x, y, w, h, **more):
        return add(
            name,
            parent=parent,
            UIRectComponent=dict(
                LayoutVersion=3,
                WidthMode=0,
                HeightMode=0,
                FixedSize=[w, h],
                Anchor=[0.5, 0.5],
                Pivot=[0.5, 0.5],
                Offset=[x, y],
            ),
            **more,
        )

    gold = [0.99, 0.77, 0.47, 1]
    ivory = [0.97, 0.955, 0.91, 1]
    muted = [0.70, 0.75, 0.77, 1]

    def card(name, parent, x, y, w, h, c):
        return rect(
            name,
            parent,
            x,
            y,
            w,
            h,
            SpriteRendererComponent=dict(Color=c, Source=dict(Type="None")),
        )

    def label(name, parent, x, y, text, size, color=ivory, w=330, align=1):
        rect(
            name,
            parent,
            x,
            y,
            w,
            int(size * 1.8),
            TextComponent=dict(TextString=text, Color=color, Kerning=0, LineSpacing=0),
            UITextStyleComponent=dict(
                Size=size,
                Horizontal=align,
                Vertical=1,
                Wrap=False,
                Overflow="Clip",
                MaxLines=1,
            ),
        )

    def button(action, title, parent, x, y, w=292, highlight=False):
        btn = card(
            action,
            parent,
            x,
            y,
            w,
            48,
            ([0.9, 0.69, 0.42, 1] if highlight else [0.038, 0.061, 0.079, 1]),
        )
        entities[-1]["UIButtonComponent"] = dict(
            Images=[dict(Source=dict(Type="None"))] * 5,
            Action=action,
            TabOrder=btn,
            Interactable=True,
            Colors=[
                [1] * 4,
                [1.55, 1.45, 1.25, 1],
                [0.72, 0.7, 0.72, 1],
                [0.6, 0.6, 0.6, 1],
                [2.3, 2.1, 1.9, 1],
            ],
        )
        label(
            action + " label",
            btn,
            0,
            0,
            title,
            23,
            [0.067, 0.077, 0.082, 1] if highlight else ivory,
            w - 8,
        )

    def screen(name, sub, order):
        c = panel(name, order)
        card("Shade", c, 0, 0, 1280, 720, [0.015, 0.023, 0.035, 0.49])
        card("Slate", c, 0, 0, 752, 642, [0.012, 0.020, 0.030, 0.975])
        card("Brass", c, 0, -319, 752, 4, gold)
        label("Title", c, -178, -261, "Sponza", 54, ivory, 290, 0)
        label("Section", c, 165, -255, sub, 18, gold, 315, 2)
        card("Rule", c, 0, -213, 644, 1, [0.34, 0.36, 0.36, 1])
        return c

    def menus():
        c = screen("Gallery", "EXPLORE", 10)
        for i, (k, t) in enumerate(
            [
                ("resume", "Continue"),
                ("tour", "Camera tour"),
                ("light", "Day"),
                ("view", "Atrium"),
                ("graphics", "Rendering"),
                ("help", "Controls"),
                ("reset", "Reset all"),
                ("quit", "Quit"),
            ]
        ):
            button(k, t, c, -165 + 330 * (i % 2), -144 + 85 * (i // 2), 314, i == 0)
        label(
            "Hint",
            c,
            0,
            201,
            "WASD   Move      •      Right drag   Look      •      1 – 8   Views",
            19,
            muted,
            682,
        )
        label("Back", c, 0, 255, "Esc   Return to scene", 17, gold, 580)
        c = screen("Rendering", "RENDERING", 11)
        for i, (k, t) in enumerate(
            [
                ("preset", "Quality"),
                ("scale", "Render scale"),
                ("recon", "Reconstruction"),
                ("samples", "MSAA"),
                ("shadows", "Sun shadows"),
                ("ao", "Occlusion"),
                ("ssr", "Reflections"),
                ("bloom", "Bloom"),
            ]
        ):
            button(k, t, c, -165 + 330 * (i % 2), -150 + 76 * (i // 2), 314)
        label("Device", c, 0, 151, "", 18, muted, 700)
        button("back", "Back", c, 0, 239, 300, True)
        c = screen("Controls", "CONTROLS", 12)
        for i, (k, t) in enumerate(
            [
                ("W A S D    /    Q E", "Move    /    Descend, rise"),
                ("Right drag    /    Arrows", "Look around"),
                ("Shift    /    Ctrl", "Fast    /    Precise"),
                ("1 – 8    /    V", "Viewpoints    /    Next view"),
                ("L", "Change light"),
                ("Space", "Start or stop tour"),
                ("Esc", "Menu or back"),
            ]
        ):
            label("Key", c, -156, -164 + i * 52, k, 21, gold, 320, 0)
            label("Action", c, 155, -164 + i * 52, t, 21, ivory, 330, 2)
        button("close", "Back", c, 0, 240, 300, True)

    for j, state in enumerate(["Day", "Evening", "Night"]):
        entities = []
        p = dict(
            Mode="SceneReferred",
            Exposure=[0.32, 0.65, 0.45][j],
            Background=[0.03, 0.04, 0.06, 1],
            Environment=dict(
                Asset="Sky/" + state + ".henv",
                Gain=[1.14, 0.65, 0.39][j],
                Yaw=[0.53, 1.6, 2.1][j],
                Lighting=True,
                Background=True,
            ),
            TemporalAA=True,
            Reconstruction="MetalFXTemporal",
            OpaqueSamples=1,
            RenderScalePercent=67,
            AmbientOcclusion=dict(
                Enabled=True, Quality=2, Radius=0.72, Strength=1, Falloff=0.615
            ),
            ScreenReflections=dict(
                Enabled=True, Quality=1, Steps=36, Distance=22, Thickness=0.14
            ),
            Bloom=dict(Enabled=True, Intensity=[0.042, 0.073, 0.13][j], Radius=0.73),
            Shadows=dict(
                Enabled=True,
                Resolution=1024,
                Distance=38,
                SplitLambda=0.62,
                NormalBias=0.16,
                DepthBias=0.04,
                Blend=0.15,
            ),
        )
        lens = dict(
            Version=1,
            Projection=True,
            FocalLengthMM=20,
            SensorWidthMM=36,
            SensorHeightMM=24,
            Aperture=4,
            ShutterSeconds=0.015625,
            ISO=100,
            FocusDistance=4,
        )
        camera = dict(
            Camera=dict(
                ProjectionType=0,
                PerspectiveFOV=0.94,
                PerspectiveNear=0.045,
                PerspectiveFar=95,
                OrthographicSize=10,
                OrthographicNear=-1,
                OrthographicFar=1,
                PhysicalLens=lens,
            ),
            Primary=True,
            FixedAspectRatio=False,
            ColorGrade=dict(
                Version=1,
                WhiteKelvin=[6300, 6200, 6600][j],
                TintUV=0,
                Saturation=1.05,
                Contrast=0.15,
                Shadows=-0.045,
                Highlights=0.04,
                LUTStrength=0,
            ),
            LensEffects=dict(
                Version=1,
                FlareStrength=0.055,
                GhostCount=2,
                GhostSpacing=0.32,
                HaloStrength=0.04,
                HaloRadius=0.41,
                Starburst=0.12,
                AnamorphicStreak=0.05,
                DirtStrength=0,
                DirtScale=1,
                Vignette=0.15,
            ),
        )
        add(
            state,
            *views[0][1:],
            CameraComponent=camera,
            ScriptComponent=dict(ClassName="Sponza.Gallery"),
        )
        marks = add("Views")
        for v in views:
            add(*v, parent=marks)
        architecture = add("Palace")
        for file in sorted((assets / "Models").glob("*/Model.hprefab")):
            m = file.parent.name
            if m.startswith(("Hall", "Silk")):
                for ent in yaml.safe_load(file.read_text())["Entities"][1:]:
                    if "MeshRendererComponent" in ent:
                        add(
                            ent["TagComponent"]["Tag"],
                            parent=architecture,
                            MeshRendererComponent=ent["MeshRendererComponent"],
                        )
        display = add("Collection")
        for name, x, z in [
            ("Silk", -5.94, 4.73),
            ("Flight", 6, -5.10),
            ("Motor", 6.2, 0),
        ]:
            h = add(name, [x, 0, z], parent=display)
            model(
                "Table",
                "Walnut",
                [0, 0, 0],
                scale=[0.43, 0.87, 0.43] if name == "Motor" else 0.87,
                parent=h,
            )
            if name == "Silk":
                model(
                    "IridescenceLamp", "Thin film", [0, 0.872, 0], scale=1.45, parent=h
                )
                for sign in [-1, 1]:
                    model(
                        "SheenChair",
                        "Velvet",
                        [sign * 1.22, 0, 0.18],
                        -sign * 2.15,
                        1.12,
                        h,
                    )
            if name == "Flight":
                model("FlightHelmet", "Leather", [0, 0.872, 0], 0.18, 1.6, h)
            if name == "Motor":
                model("ToyCar", "Clearcoat", [0, 0.872, 0], 1.35, 23, h)
        lights = add("Lighting")
        add(
            "Sun" if j < 2 else "Moon",
            [0, 15, 0],
            [[-1.21, 1.21, 0], [-0.72, -1.28, 0], [-1.18, -0.75, 0]][j],
            parent=lights,
            DirectionalLightComponent=dict(
                Enabled=True,
                Color=[[1, 0.87, 0.68], [1, 0.46, 0.18], [0.32, 0.56, 1]][j],
                Intensity=[7.8, 8.8, 1.2][j],
            ),
        )

        def point(tag, pos, c, intensity, r):
            add(
                tag,
                pos,
                parent=lights,
                PointLightComponent=dict(
                    Enabled=True,
                    Color=c,
                    Intensity=intensity,
                    Range=r,
                    CastShadows=False,
                    ShadowResolution=256,
                ),
            )

        for n in intel["nodes"]:
            if "lamp_light" in n["name"]:
                x, y, z = n["translation"]
                point("Arcade", [x, y - 0.34, z], [1, 0.49, 0.19], [1.9, 6, 11][j], 6)
        for x in [-3.902, 0.141, 4.212]:
            for side in [-1, 1]:
                model(
                    "AnisotropyBarnLamp",
                    "Brass",
                    [x, 2.3, side * 2.82 - 0.035],
                    math.pi if side == 1 else 0,
                    1.4,
                    display,
                )
                point(
                    "Sconce",
                    [x, 2.06, side * 2.4],
                    [1, 0.41, 0.125],
                    [0.15, 1.9, 4][j],
                    4,
                )
        for x, z in [(-5.94, 4.73), (6, -5.10), (6.2, 0)]:
            add(
                "Exhibit",
                [x + 0.56, 3.63, z + 0.84],
                [-1.19, 0.59, 0],
                parent=lights,
                SpotLightComponent=dict(
                    Enabled=True,
                    Color=[1, 0.81, 0.58],
                    Intensity=[13, 19, 24][j],
                    Range=5,
                    InnerCone=0.29,
                    OuterCone=0.59,
                    CastShadows=True,
                    ShadowResolution=512,
                ),
            )
        point("Opal", [-5.94, 1.33, 4.73], [1, 0.51, 0.22], [0.14, 0.46, 0.9][j], 2)
        for name, x, z, w in [("Court", 4, 0, 2.65), ("Arcade", -4, 4.4, 1.75)]:
            env = "Probes/" + state + name + ".henv"
            add(
                name + " reflection",
                [x, 1.65, z],
                parent=lights,
                ReflectionProbeComponent=dict(
                    Environment=env
                    if (assets / (env + ".accepted")).exists()
                    else "Sky/" + state + ".henv",
                    Enabled=True,
                    InfluenceHalfSize=[11, 2.1, w],
                    ProjectionOffset=[0, 0.65, 0],
                    ProjectionHalfSize=[13, 2.8, w + 0.1],
                    BlendDistance=0.88,
                ),
            )
        menus()
        scene = {
            "SceneVersion": 3,
            "Scene": "Sponza / " + state,
            "Presentation": p,
            "Entities": entities,
        }
        (assets / "Scenes" / (state + ".hazel")).write_text(
            "SceneVersion: 3\nScene: Sponza / "
            + state
            + "\nPresentation: "
            + json.dumps(p)
            + "\nEntities:\n"
            + "".join(
                "  - Entity: "
                + str(e["Entity"])
                + "\n"
                + "".join(
                    "    " + k + ": " + json.dumps(v, ensure_ascii=False) + "\n"
                    for k, v in e.items()
                    if k != "Entity"
                )
                for e in entities
            )
        )


def sky(root, work, tool):
    assets = root / "Assets"
    (assets / "Sky").mkdir()
    for name, src in zip(
        ["Day", "Evening", "Night"],
        ["kloofendal_48d_partly_cloudy", "dikhololo_sunset", "rogland_clear_night"],
    ):
        data = (work / (src + ".hdr")).read_bytes()
        _, body = data.split(b"\n\n", 1)
        (assets / "Sky" / (name + ".hdr")).write_bytes(
            b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n" + body
        )
        desc = "Sky/" + name + ".henv"
        (assets / desc).write_text(f"""Environment:
  Version: 1
  Name: {name}
  Notice: Greg Zaal / Poly Haven, CC0-1.0, https://polyhaven.com/a/{src}
  Source:
    Kind: RadianceHDR
    Image: Sky/{name}.hdr
    Interpretation: LinearRec709D65TopDown
  Preparation:
    Recipe: Hazel.IBL_v1.GGX-correlated-single.r045.E-pi.AB-NoV-r.cube-top
    Background: 512
    Specular: 256
    Irradiance: 32
    Samples: 1024
""")
        subprocess.run(
            [tool, "prepare-environment", root / "Sponza.hproj", desc], check=True
        )


def probes(root, base, repo, products):
    assets = root / "Assets"
    probes = assets / "Probes"
    probes.mkdir(exist_ok=True)
    for name in ("Day", "Evening", "Night"):
        descriptor = root / (name + ".hproj")
        descriptor.write_text(
            (root / "Sponza.hproj").read_text().replace("Day.hazel", name + ".hazel")
        )
        out = base / ("probe" + name)
        out.mkdir(exist_ok=True)
        env = dict(
            os.environ,
            HAZEL_RESOURCES=str((repo / "Hazel/Resources").resolve()),
            HAZEL_DATA=str(base / "profile"),
            HAZEL_RENDERING_REFERENCE_PROJECT=str(descriptor),
            HAZEL_REFLECTION_DIAGNOSTIC="1",
            HAZEL_PROBE_CAPTURE_SIDE="256",
        )
        subprocess.run(
            [
                products / "MetalRenderer2DQuadSmoke/MetalRenderer2DQuadSmoke",
                env["HAZEL_RESOURCES"],
                out,
                "--reflection-probes",
            ],
            env=env,
            check=True,
        )
        for src, location in [("Warm", "Court"), ("Cool", "Arcade")]:
            dest = name + location
            (probes / (dest + ".hlight")).write_bytes(
                (out / (src + ".hlight")).read_bytes()
            )
            desc = "Probes/" + dest + ".henv"
            (assets / desc).write_text(f"""Environment:
  Version: 1
  Name: {name} {location}
  Notice: Sponza, static scene capture. Intel Sample Library and exhibit artists, CC BY 4.0. See NOTICE.md.
  Source:
    Kind: SceneCapture
    Image: Probes/{dest}.hlight
    Interpretation: LinearRec709D65Cube
  Preparation:
    Recipe: Hazel.IBL_v1.GGX-correlated-single.r045.E-pi.AB-NoV-r.cube-top
    Background: 16
    Specular: 256
    Irradiance: 64
    Samples: 1024
""")
            subprocess.run(
                [
                    products / "HazelProject/HazelProject",
                    "prepare-environment",
                    descriptor,
                    desc,
                ],
                check=True,
            )

        descriptor.unlink()
