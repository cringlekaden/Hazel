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
| Presented playback, Inspector and owner review | BLOCKED on the locked desktop, with zero presented frames in the offscreen captures. The Material panel binds optical weight and per-slot editing through the native material document. Owner playback review remains open. |
| Windows, Linux and other GPUs | NOT RUN. |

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
