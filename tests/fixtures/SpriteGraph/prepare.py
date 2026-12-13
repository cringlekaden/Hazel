"""Generate the source-only Phase 5 native test project in a new directory."""
import argparse
from pathlib import Path
import struct


def write_atlas(path):
    width, height = 128, 32
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, width, height, 32, 0x28)
    pixels = bytearray()
    for y in range(height):
        for column in range(width):
            frame, x = divmod(column, 32)
            dx, dy = abs(x * 2 - 31), abs(y * 2 - 31)
            rgba = (0, 0, 0, 0)
            if frame < 2:
                radius = dx + dy
                if radius <= (25, 29)[frame]:
                    rgba = (105, 47, 42, 255)
                if radius <= (19, 23)[frame]:
                    rgba = (243, 122 + frame * 42, 53, 255)
                if radius <= (8, 12)[frame]:
                    rgba = (255, 230, 134, 255)
            else:
                if (dx <= 21 and 13 <= dy <= 19) or (dy <= 19 and 15 <= dx <= 21):
                    rgba = (38, 124, 169, 255)
                if dx + dy <= (19, 13)[frame - 2] or (frame == 3 and min(dx, dy) <= 3 and max(dx, dy) <= 27):
                    rgba = (76, 230, 221, 255)
                if dx + dy <= 7:
                    rgba = (201, 255, 239, 255)
            r, g, b, a = rgba
            pixels.extend((b, g, r, a))
    path.write_bytes(header + pixels)


def make(root):
    root.mkdir()
    for folder in ("Scenes", "Sprites", "Scripts/Source"):
        (root / "Assets" / folder).mkdir(parents=True)
    (root / "Signal.hproj").write_text("""Project:
  Name: Signal
  StartScene: Scenes/Signal.hazel
  AssetDirectory: Assets
  ScriptModulePath: Scripts/Binaries/Signal.dll
  NewSceneDefaults:
    Projection: Orthographic
    Navigation: Planar
    Presentation: {Mode: DisplayReferred, Background: [0.012, 0.019, 0.027, 1]}
""")
    scene = """SceneVersion: 3
Scene: Signal
Presentation: {Mode: DisplayReferred, Background: [0.012, 0.019, 0.027, 1]}
Entities:
  - Entity: 1
    Relationship: {Parent: 0, Order: 0}
    TagComponent: {Tag: Camera}
    TransformComponent: {Translation: [0, 0, 3], Rotation: [0, 0, 0], Scale: [1, 1, 1]}
    CameraComponent:
      Camera: {ProjectionType: 1, PerspectiveFOV: 0.7854, PerspectiveNear: 0.1, PerspectiveFar: 100, OrthographicSize: 6, OrthographicNear: -1, OrthographicFar: 100}
      Primary: true
      FixedAspectRatio: false
"""
    for entity, order, name, x in ((10, 1, "Signal lamp", -1.7), (20, 2, "Reference lamp", 1.7)):
        scene += f"""  - Entity: {entity}
    Relationship: {{Parent: 0, Order: {order}}}
    TagComponent: {{Tag: {name}}}
    TransformComponent: {{Translation: [{x}, 0, 0], Rotation: [0, 0, 0], Scale: [2.5, 2.5, 1]}}
    SpriteRendererComponent:
      Color: [1, 1, 1, 1]
      Source: {{Type: Region, Sheet: Sprites/Signal.hsprites, RegionID: "0000000000000101"}}
    SpriteAnimationComponent:
      DefaultClip: {{Sheet: Sprites/Signal.hsprites, ClipID: "0000000000000201"}}
      Autoplay: true
      Speed: 1
"""
        if entity == 10:
            scene += """    ScriptComponent: {ClassName: Signal.SignalInput}
"""
    (root / "Assets/Scenes/Signal.hazel").write_text(scene)
    template = Path(__file__).resolve().parents[3] / "Hazel/Resources/Templates/HazelScripts.csproj"
    (root / "Assets/Scripts/HazelScripts.csproj").write_text(template.read_text().replace('"@IDENTIFIER@"', '"Signal"'))
    write_atlas(root / "Assets/Sprites/Signal.tga")
    sheet = """SpriteSheet:
  Version: 1
  Texture: Sprites/Signal.tga
  TextureSize: [128, 32]
  Sampling: {Encoding: SRGB, MinFilter: Nearest, MagFilter: Nearest, WrapS: ClampToEdge, WrapT: ClampToEdge, GenerateMips: false, Format: RGBA8}
  Regions:
"""
    for index, region in enumerate(("Ember low", "Ember high", "Beacon ring", "Beacon rays")):
        sheet += f'    - {{ID: "{0x101+index:016x}", Name: {region}, Rect: [{index*32}, 0, 32, 32], Pivot: [0.5, 0.5]}}\n'
    sheet += """  RetiredRegionIDs: []
  Clips:
    - ID: "0000000000000201"
      Name: Ember
      Loop: true
      Frames:
        - {RegionID: "0000000000000101", Duration: 0.125}
        - {RegionID: "0000000000000102", Duration: 0.25}
    - ID: "0000000000000202"
      Name: Beacon
      Loop: false
      Frames:
        - {RegionID: "0000000000000103", Duration: 0.25}
        - {RegionID: "0000000000000104", Duration: 0.5}
  RetiredClipIDs: []
"""
    (root / "Assets/Sprites/Signal.hsprites").write_text(sheet)
    (root / "Assets/Scripts/Source/SignalInput.cs").write_text(
        Path(__file__).with_name("SignalInput.cs").read_text(encoding="utf-8"), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    make(parser.parse_args().project)
