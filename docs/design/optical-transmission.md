# Optical transmission

## Pass design

Ordinary meshes currently write scene-linear HDR, entity IDs and depth in
ForwardPBR. When SSR is enabled, its composite replaces eligible reflection
radiance using those opaque surfaces. Metal's temporal reconstruction then
uses a jittered color render and separate center-sample depth, ID and velocity.
The physical-camera passes consume the resulting HDR image and visible depth.

Thin transmission adds one nearest optical interface per pixel before
reconstruction and presentation. Its source is a private snapshot of the
opaque color and depth after opaque SSR. An interface lighting pass reuses
ForwardPBR and writes the covered surface's ordinary radiance, its replaceable
diffuse term, its transmitted-light throughput, shading normal and roughness.
The optical resolve rasterizes that same geometry and samples the authored
red-channel transmission map. It tests against the opaque depth and selects
the same nearest interface as the lighting pass. The interface writes its own
depth and entity ID. The center-sample motion pass includes optical meshes.

Sampling the framebuffer in ForwardPBR would require additional active
texture units beyond the 16 available on Apple OpenGL 4.1 when material maps,
shadows and two reflection probes coexist. An ordered snapshot per surface
would also make visibility depend on primitive order and multiply HDR copies.
Separating interface lighting from the optical resolve keeps existing
material bindings intact and makes snapshot cost independent of the number
of surfaces. Filament likewise samples opaque radiance for screen-space
refraction and projects the thin interface at its original position.
[Filament reference implementation](https://github.com/google/filament/blob/main/shaders/src/surface_light_indirect.fs)

The optical resolve replaces the authored fraction of the diffuse lobe.
Fresnel reflection, clearcoat and emission keep their own energy. A thin wall
transmits along the incident view direction. Bounded roughness filtering only
accepts taps behind the interface. The existing shadow and reflection-probe
terms illuminate the interface. Optical geometry does not cast opaque shadow
silhouettes and is absent from the opaque SSR hit source. Its own reflection
uses probes and global IBL. Nested glass and caustics are outside this model.
The final interface depth drives picking and camera optics. TAA and shutter
motion use interface motion as an approximation for transmitted detail.
[Khronos thin transmission](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_transmission/README.md)

The optical buffers are view-local and allocated only for views with an active
optical interface. Metal records snapshot copy, interface rendering and resolve
in one dependency graph with queue-ordered barriers and retained attachment
generations. OpenGL executes the same sequence in its context. Opaque and mask
materials retain their existing forward path. Volume can extend the resolve
with a projected exit position and Beer–Lambert attenuation. Alpha coverage
uses a separate draw policy and compositing equation.

Qualification uses the faithful Flight Helmet and isolated tests for the
factor and red channel, IOR/specular endpoints, roughness, visibility,
picking and depth, and HDR parity. The gates also include resize and in-flight
storage, source-isolated export, and matched captures with existing opaque
controls. Desktop interaction and positive presentation timestamps require a
separate native run.

## Thin interface evidence

| Gate | Result |
| --- | --- |
| Native documents and producer | PASS in Debug and Release. Version 8 retains the factor and linear red texture binding with per-slot sampling and UV transforms. Older documents retain their original writes. Source decoding reproduced all 15 packaged Flight Helmet PNG payloads and their cooked RGBA8 texels. |
| Independent optical controls | PASS on Apple M4 Metal 4 and OpenGL 4.1, Debug and Release. The checks cover a fully transmitting surface, red weight and factor, zero transmission in a conductor, a mask hole, nearest optical interface, resize and opaque foreground. The largest scene-linear RGB error is 7.45e-9. |
| Existing IOR/specular and opaque controls | PASS for the 135 matched Release captures and per-case FP64 IOR, weighted-specular and IBL oracles. |
| Showcase | VISUAL CANDIDATE. Ultra and High switch to the original Helmet. The standalone Khronos diagnostic adds masked and mapped thin interfaces under the visible Studio environment. Its 1280×720 Metal and OpenGL captures differ by one 8-bit code in 22 channels. [Diagnostic capture](../../examples/RenderingShowcase/evidence/material-annex/06-transmission-diagnostic.jpg) [Pavilion comparison](../../examples/RenderingShowcase/evidence/material-annex/05-pavilion-visor-comparison.jpg) |
| Native completion and relocation | PASS for the offscreen workload. The 1080p Metal comparison completed all 72 candidate submissions and retired all attachment generations with zero validation errors. Signed archives verified under a Unicode relocation path. Both offscreen backends reproduced the Helmet camera from the Nutella archive with GLB/HDR inputs absent and checkout and SDK reads denied. Metal also omitted GLSL and MSL sources. |
| Presented playback and Inspector | PASS for the native smoke and isolated Inspector checks after the desktop was unlocked. The relocated Metal Nutella Ultra run completed 65 frames, of which 62 had positive presentation timestamps. The fixed Helmet camera completed 66 frames, of which 62 were presented. Scene-linear render validation reported zero errors. Owner playback review remains open. |
| Windows, Linux and other GPUs | NOT RUN. |

The [matched camera move](../../examples/RenderingShowcase/evidence/material-annex/11-pavilion-visor-motion.mp4)
shows 40 frames at 30 fps from the authored Helmet segment, starting at 25.5 s.
Both 1280×720 captures use the Metal renderer, the same scene and tour, the
authored presentation effects and 16 warmup frames. The left pane uses the
bronze preview and the right pane uses the restored asset. The clip was rendered
offscreen as a visual comparison. Presented timing uses the separate desktop runs.

Three 1920×1080 Pavilion camera windows ran six warmups and 18 samples each.
OpenGL median GPU frame times for bronze versus the source helmet were
48.93/50.73 ms, 46.18/49.15 ms, and 50.50/52.49 ms. Metal's opaque forward
medians were 11.82/11.76 ms, 18.67/18.78 ms, and 14.95/15.04 ms.
Those Metal intervals cover opaque forward rendering and exclude optical
resolve, camera and presentation. Peak tracked Metal attachments were
540,074,496/708,239,872 bytes. The A/B includes the restored texture footprint
and additional optical buffers. No desktop FPS is inferred.

```sh
python3 scripts/hazel.py test --config Release --suite cpu --only SceneFoundationSmoke
python3 scripts/hazel.py test --config Debug --suite cpu --only SceneFoundationSmoke
python3 scripts/macos/metal_m4.py --config Release --resources Hazel/Resources --output build/optical-forward
```

Set `HAZEL_OPTICAL_TRANSMISSION_TEST=1` when invoking either native graphics
runner with `--renderer3d-parity` to run the focused optical controls.

## Volume extension design

The transmission resolve can estimate one exit point beneath a front-facing
volume boundary. It uses Snell's law at the entry and the authored green
thickness channel in mesh space. The model transform converts the estimated
ray segment to world distance for Beer–Lambert attenuation. The shading
normal selects the transmitted ray and the geometric normal sets the
approximate thickness plane. This keeps normal maps from changing the
thickness axis. The resolve rejects opaque taps closer than the projected
exit. It falls back to the global environment with the authored yaw and gain or the
scene background color when the exit cannot be represented on screen.

A backface capture was considered as a geometric thickness source. It needs
a second visibility buffer per volume or matching front/back IDs for
overlaps. It also disagrees with the glTF raster contract for baked thickness
and does not identify the exit along a bent ray. The projected thickness
model uses the same snapshot and depth ownership as the thin interface.
It models a local slab and one exterior observer. Curved exit surfaces,
inside-camera views, interpenetrating media and caustics remain outside its
visibility model. Volume boundary draws ignore the double-sided flag.

Qualification compares exact Beer–Lambert values and Snell's law for a slab
with independent color, thickness, world scale and IOR. The Khronos
Transmission Roughness Test exercises thin/volume boundaries beside the
Pavilion lens. The thin grid remains a regression control.
[Khronos volume](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_volume/README.md)

Both native backends passed the orthographic slab oracle for world scale,
green-channel thickness, RGB absorption, matched IOR and off-screen fallback.
The matched 1280×720 Attenuation Test captures are byte-identical. The
Transmission Roughness Test captures differ by one display code in two
channels. These two official sources were cooked unchanged. The roughness
grid exercises unmapped collapsed UV charts whose Mikk defaults can be
invalid. The importer now replaces only invalid generated bases on surfaces
without normal maps. [Attenuation capture](../../examples/RenderingShowcase/evidence/material-annex/07-volume-attenuation.jpg)
[IOR capture](../../examples/RenderingShowcase/evidence/material-annex/08-volume-ior.jpg)

The live isolated Metal Hazelnut test used the imported attenuation block.
The Material panel saved transmission `0.46` and thickness `1.25` in a v9
document after Undo and Redo. Restoring both values reproduced the exact
accepted material hash. The relocated 1280×720 Nutella smoke measured 22.35
FPS over its positively presented Ultra frames. The fixed Helmet camera
measured 34.43 FPS in a separate 1280×720 smoke. Both were short desktop
checks. Full-tour pacing, other desktop GPUs and owner playback review
remain open.

The volume scene rendered from the signed, relocated Nutella archive on
Metal 4 and OpenGL 4.1 with authoring GLBs and HDRIs absent. The Metal run
also omitted shader sources. Hazelnut's signed archive passed relocation
inventory and signature checks.

## RGB dispersion

The volume resolve uses the glTF RGB approximation for `20 / Abbe`. It
keeps the authored IOR for green and offsets the red and blue IORs by half
the wavelength spread. Each channel samples its own projected exit and uses
Beer–Lambert attenuation for its own path. The central IOR continues to
control surface reflection and its specular/clearcoat energy allocation.
Dispersion zero and IOR one use a single ray. Zero sampled thickness keeps
the thin-wall path. This model shares the volume visibility and uses three
RGB samples through an approximate slab.
[Khronos dispersion](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_materials_dispersion/README.md)

Material v11 serializes the factor and continues reading earlier documents.
The native Debug and Release slab oracle separates a red ray at IOR 1.0
from green and blue rays that hit an opaque stripe. The same fixture verifies
zero dispersion, matched IOR, volume absorption and compositing with Blend.
Across the complete fixture the maximum scene-linear RGB error is 2.81e-8.
The original Khronos Dispersion Test imports all 25 prisms unchanged. The
1280×720 diagnostic images differ by one display code in 15 channels.
[Native dispersion capture](../../examples/RenderingShowcase/evidence/material-annex/10-dispersion.jpg)

At 1920×1080 with six warmups and 18 measured frames in each of three paired
windows, the zero/enabled whole-frame medians were 6.50/6.29 ms on Metal
and 13.13/12.58 ms on Apple OpenGL. This single sequential comparison
includes render, composite and readback command work. The measured deltas
do not resolve the cost of the RGB rays in isolation.

Nutella's desktop dispersion smoke completed 66 Metal frames, including
61 positively presented frames, with zero validation errors.
The signed Nutella archive also reproduced the diagnostic on Metal and
OpenGL with the checkout and SDK denied and the authoring GLB and HDRI
absent. The Metal archive probe omitted shader sources.

The fixed Helmet camera was also benchmarked with the authored Ultra
effects and a VSync-off request. On the Apple M4, 90 matched positive
presentations remained at 1920×1080 after warmup. The median interval was
50.14 ms and the 95th percentile was 55.71 ms. The 1280×720 median was
24.70 ms. All 246 submissions completed with zero errors or live attachment
generations after shutdown. This check covers the Helmet camera, with the
complete tour and owner playback review still open.
[Qualification record](evidence/OpticalMaterials_v1/qualification.json)
