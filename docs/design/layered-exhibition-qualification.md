# Layered Exhibition qualification

The 206-second Full Exhibition preserves the Pavilion aviation route, car
gallery, Materials Collection and finished Cornell room. The standalone
89.8-second Highlights descriptor follows the same galleries and spends
more of its running time on the hero objects. Both routes include the
source-authored Mango Velvet Sheen Chair and Iridescence Lamp. Their asset
licenses, authored changes and exact image comparisons are recorded in the
[Pavilion audit](../../examples/RenderingShowcase/GLTF-AUDIT.md).
The original Pavilion and the Cornell reference preset remain selectable.

## Native material gates

| Gate | Result on Apple M4 |
| --- | --- |
| Sheen | Debug and Release PASS on Metal 4 and OpenGL 4.1. Direct Charlie reciprocity, independent hemispherical quadrature, global and local light, layered furnace energy and independent RGB/alpha maps. Maximum test RGB error 0.0000292. |
| Iridescence | Debug and Release PASS on both backends. Airy frequency integration reference, dielectric and metallic substrates, direct reciprocity, global/local IBL, reversed thickness endpoints and zero thickness. Maximum test RGB error 0.000553. |
| Diffuse transmission | Debug and Release PASS on both backends. Textured front/back controls and constant-environment energy. Maximum test RGB error 0.00000437. |
| Import | Unmodified Khronos CompareSheen, SheenTestGrid and CompareIridescence cooked. Original Khronos EmissiveStrengthTest passed the native asset suite. |
| Resource lifetime and capacity | Three pending Metal frames retained accepted mesh/material data and retired cleanly. The 22-resource combination matched its folded factor control on Metal and its explicitly downgraded 16-unit layout on OpenGL. The fallback reused the linked program. |
| Authoring data | Native Material document edit, save, Undo, Redo and fresh reload passed for all three layers together. Hazelnut opened an isolated verification scene and saved its project descriptor. The clean Release editor also rendered 60 frames in the Automotive Gallery. The live material Inspector click-through remains incomplete. |
| Signed Nutella archive | PASS after relocation to a space/Unicode path with source and developer SDK access denied. The cooked scene assets and the sheen table were present. The final committed-source archive completed 64 Metal submissions with zero errors, zero live attachment generations and zero pending bytes. OpenGL rendered 60 frames and closed normally. |

[Sheen design](sheen-materials.md) ·
[Iridescence design](iridescent-materials.md) ·
[Material resource budgets](material-shader-variants.md)

A committed-source Release and Debug build used the existing Premake workspace
and a Clang file overlay mapping each locally edited source path to its tracked
contents. The runtime used tracked shader and resource snapshots. The first
run exposed the 32-entry mesh limit. The byte-budget fix admitted all 175
mesh references and passed the full Release startup smoke on both backends
and Debug startup on Metal. The Debug startup audit took about 210 seconds,
with sampled CPU time concentrated in hashing and validating cooked geometry
across the scene's import references. The clean Release build reached the
tour in approximately 32 seconds.

The final locally signed archive used that clean Release executable and
tracked shaders. It was unpacked and launched from a separate space/Unicode
path on both Apple backends. The project audit and package launches used
cooked scene assets with the original GLB, glTF and HDR sources absent.

[Qualification manifest and artifact digests](evidence/LayeredExhibition_v1/qualification.json)

## Full tour performance

The instrumented Release runner followed the full route by wall-clock time
on the M4 at physical 1920 × 1080. It used the authored High and Ultra
presets with VSync requested and positive native presentation callbacks on
the 180 Hz VG272U V3 display. The trace joins Metal completion, actual
presentation time and CPU scene submission using recorded serials. This
working-checkout measurement used the existing local timing instrumentation
and extended its time limit to the full track. CPU-to-present starts at the
beginning of the joined application update and includes frame queueing.

| Metric | High | Ultra |
| --- | ---: | ---: |
| Actual presentations per second | 30.12 | 23.89 |
| Positive presentations | 6,154 | 4,870 |
| Presented interval, median / p95 / p99 | 33.42 / 44.57 / 50.14 ms | 39.00 / 55.71 / 55.71 ms |
| GPU command execution, median / p95 / p99 | 31.94 / 45.26 / 49.63 ms | 40.34 / 53.40 / 56.94 ms |
| CPU-to-present, median / p95 / p99 | 96.83 / 134.39 / 149.39 ms | 123.30 / 161.02 / 172.08 ms |
| Scene CPU, median / p95 | 11.60 / 22.79 ms | 12.00 / 22.50 ms |
| Draw submissions, median / p95 | 807 / 1,217 | 806 / 1,218 |
| Peak native device allocation | 1,537 MiB | 1,602 MiB |
| Peak named view attachments and AO surfaces | 794 MiB | 859 MiB |

High most frequently presented after six refresh cycles. Ultra most
frequently presented after seven. Ultra averaged inside the target range but
its tail exceeded 50 ms and included a 2.21-second positive-presentation gap
during the cold run. The real 1080p automotive reveal had median GPU
execution of 43.05 ms High and 51.71 ms Ultra. The windshield and cabin
measured 45.16 and 52.12 ms. The thin-film and vase segment measured 33.78
and 41.91 ms. The previous 23.0/27.4 ms car result used 720p and a fixed
offscreen pose.

Full-tour medians for forward execution were 10.88 ms High and 10.75 ms
Ultra, with 0.95/1.39 ms for cascaded directional shadows and 1.70/1.67 ms
for bloom and grading. The six Ultra offscreen camera samples include
standalone AO and TAA timings. At the car reveal those medians were 13.63
and 5.39 ms respectively, with 17.38 ms in forward rendering. The trace
records three queued frames on both tiers. Native allocation includes
texture, mesh, buffer and driver storage. A separate full-tour peak for
asset textures alone and the complete presented-tour shader cache count
remain unmeasured. Targeted shader creation and cache reuse are documented
in the material audit.

A separate complete 480p Metal offscreen loop created seven forward
pipelines across all tour poses. The two 1080p fixed-view controls created
seven pipelines with sheen and iridescence active and five with their
factors zero. The same shots rendered the same number of draws. Forward
medians varied by roughly 0.3 ms for the lamp and 1.2 ms for the chair.
These short instrumented samples were collected while the host was
building and do not establish a stable full-tour disabled-feature cost.

[High measurements](evidence/LayeredExhibition_v1/m4-high-1080p.json) ·
[Ultra measurements](evidence/LayeredExhibition_v1/m4-ultra-1080p.json) ·
[Six fixed views](evidence/LayeredExhibition_v1/m4-ultra-fixed-views.csv) ·
[Layered material detail views](evidence/LayeredExhibition_v1/m4-ultra-layered-materials.csv) ·
[Feature-disabled controls](evidence/LayeredExhibition_v1/m4-feature-disabled-views.json)

## Presentation evidence and remaining gates

The deterministic 960 × 540 motion captures ran at 20 samples per authored
second. The 206-second route crossed the loop seam with history intact and
recorded 10 internal history resets. The 89.8-second highlights route
also retained seam history and recorded 42 resets at that sample cadence.
These counts describe two authored routes on the same renderer. The faster
route still has abrupt pans at a few gallery thresholds.

The native 1080p stills show the car's architectural highlights and cabin
through its windshield, grazing highlights on the velvet weave, and the
thin film's blue-to-purple shift on the lamp's transparent shell. The
Cornell reference room continues using its existing deterministic lighting
approximation. The exhibition preset uses its own graded compositions.
The full and highlights videos are retained with the local qualification
artifacts, along with the full presentation traces and relocated archive.

The shared Release parity suite passed its numerical, picking and depth
gates on all 135 captures for each backend. Against the prior frozen bytes,
OpenGL matched 135/135. Metal matched 133/135 exactly. Two surface
convention color readbacks differed by at most 0.000000060 with identical
picking and depth. The prior reference artifacts were preserved.

Owner visual acceptance remains open. Live Inspector interaction, strictly
matched feature-disabled full-exhibition performance, non-M4 hardware and
Windows/Linux execution remain outside the measurements in this record.

[Exhibition guide and stills](../../examples/RenderingShowcase/README.md)
