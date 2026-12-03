# Production texture pipeline

## T0 and T1

Baseline `9953ee6`. Local source and shader experiments are recorded in
`build/texture-pipeline/initial-status.txt` and `initial-owner.patch`.
The Windows Debug CI compiler saw no declaration name, a zero-argument
`isfinite` call, and unexpected comparison punctuation at the three uses
of `far`. The unchanged baseline blob was `7b8ffdf3798cd1f18dc3abfbcefd4fbfe1c40fbc`.
Commit `aef82dd` renames that identifier in the camera-cut depth estimate.

The current asset producer owns source spans or local dependency snapshots.
PNG/JPEG use stb and WebP uses libwebp. `ImportedImageData` owns top-left
RGBA8 pixels. `CookImage` writes top-left BGRA8 TGA. Publication hashes
canonical image bytes for material identity and retains stable material
paths. Textures are immutable within an accepted import, so a source
material/image change can require a fresh import to reconcile authored data.

Material slots describe sampling and color interpretation independently.
`AuditMaterial` currently decodes pixels for validation, and the runtime
decodes the image again when building the GPU resource. ProjectAssets
caches by canonical path, interpretation and sampler. Different samplers
can produce duplicate images. Metal uses shared storage, immutable
version snapshots and completion-safe frame retention. Metal generates
ordinary file mips during submission. OpenGL uses bind-based upload and
texture parameters with driver-managed lifetime. Renderer3D consumes
ordinary textures through the existing argument-buffer and compact
OpenGL binding paths. Editor previews use the same asset services.
Package closure retains native material image files and strips accepted
source bundles from Nutella exports.

There is no explicit LOD payload in TGA. A source mip chain, its authored
color differences and the GPU-compressed representation cannot survive
this contract. Decoded legacy files can still serve as authored assets
without rebuilding the Exhibition.

The previous idle-host Flight Helmet comparison is 1.09 versus 1.10 s
median with about 115 MiB peak RSS. The earlier 1.20 s observation
coincided with compilation. Raw previous evidence is in
`build/static-gltf/{baseline-helmet-*,candidate-helmet-idle-*}.log`.
Those are cold processes sharing the OS file cache. The Full Exhibition
native startup and 2.21 s presentation gap stay recorded in the prior
qualification. The causal operation inside that CPU scene phase remains open.

## T2 architecture decision

Use a portable `.htex` asset storing one BC7 RGBA mip chain when applicable
and one RGBA8 chain decoded directly from the source. Metal negotiates BC7
with the device capability. OpenGL uses BC7 only when BPTC support is
reported. Both can explicitly force RGBA8. BC7 covers RGB, alpha and
packed channels, shares a representation across supported platforms
and has an 8-bit-per-texel payload at full blocks. ASTC can serve future
devices after equivalent sample and memory qualification. Narrow formats
would require more source-channel semantics or shader reconstruction.

Target-specific export would reduce disk size, while coupling each archive
to an additional format decision and multiplying package configurations.
A runtime transcoder would shrink packages relative to pretranscoded
alternatives and require startup work, transient buffers and a codec in the
player. Portable dual chains keep the bounded set of targets and ordinary
packaging simple. Disk size increases relative to one fallback chain.
Runtime reads only one selected chain. The canonical schema and material
path carry engine formats and keep sampler state separate. Backends retain
existing lifetime mechanisms and shaders. Supplied partial chains clamp to
the last authored level, including base-only assets. They preserve authored
data and skip automatic mip generation. Legacy files keep their mip policy.

The producer will use standalone Basis Universal for ETC1S/UASTC, with
Zstandard for the applicable UASTC files. This uses one producer codec API.
KTX-Software additionally supplies broader container, encoding and upload
services. Hazel needs the extension-specific 2D subset and its own upload
and cache integration. KTX-Software can serve as an independent container
or fixture tool.

[Khronos KHR_texture_basisu at c995323](https://github.com/KhronosGroup/glTF/blob/c995323e16cccb299298dfa07697b0e39be76517/extensions/2.0/Khronos/KHR_texture_basisu/README.md) ·
[KTX 2.0.4](https://registry.khronos.org/KTX/specs/2.0/ktxspec.v2.html) ·
[Khronos GPU format guide](https://github.com/KhronosGroup/3D-Formats-Guidelines/blob/main/KTXDeveloperGuide.md)

Version 1 uses an eight-byte `HZTEX001` signature. Little-endian base
dimensions, level count, transfer and channel flags, source kind and
policy version precede fixed mip descriptors. Each descriptor holds its
dimensions and explicit byte ranges for RGBA8 and optional BC7. Payloads
are contiguous in level order and tightly packed with top-left rows.
The RGBA8 row has four bytes per texel. BC7 uses 16 bytes per 4 × 4
block, including rounded terminal blocks. All levels are authored.
The reader bounds the file to 256 MiB and validates every range and
the final file length before reading a selected payload. The initial
CPU checkpoint passed a non-square partial-chain round trip and all
truncated prefixes of its test artifact.

## Producer and runtime contract

The producer validates the extension, KTX2 layout and material use before
publication. It accepts ETC1S BasisLZ, UASTC LDR and Zstandard-supercompressed
UASTC LDR. Source resolution uses the same bounded external, embedded and
data-URI machinery as other glTF images. An unusable optional compressed
resource can use a valid PNG/JPEG fallback with a diagnostic. An unusable
required resource rejects the import before publication.

The file stores source encoding, transfer metadata, narrow channel mapping
and a cooking policy version. Its manifest producer identity includes the
cooking policy and pinned Basis Universal and Zstandard revisions. Existing
TGA projects and manifest versions still load. Accepted texture and material
references retain their existing immutability rules on reimport. A changed
producer or material recipe requires an explicit new import to reconcile
with the authored material. The file writer streams validated chunks into
the import staging directory and drops finished image buffers. The runtime
validates descriptors before uploading and reads one selected mip payload at
a time. It retains no source KTX2 or CPU mip chain. RGBA8-only data views are
used for narrow red and red-green channels. An incomplete pyramid clamps
minification to its last authored level.

Metal uses the native BC compression device query. OpenGL uses core BPTC or
`GL_ARB_texture_compression_bptc`, then checks the allocated level format.
Image reuse keys include path, transfer and representation policy. A second
sampler can share the same image with independent wrap and filter settings.
Metal frame snapshots retain the native texture and sampler. Both backends
keep the existing material shader keys and binding layouts. Set
`HAZEL_FORCE_RGBA8_TEXTURES=1` to exercise the portable fallback.
[Producer dependency pins and licenses](import-dependencies.md) ·
[Demonstration and commands](../../examples/TextureCompression/README.md)

## Practical resource limits and texture selection

The 16,384 per-axis schema limit bounds dimensions. The 256 MiB file
budget also includes the 32-byte header, 40 bytes per mip descriptor
and every retained representation. A complete 4,096 × 4,096 RGB
or RGBA dual chain occupies 111,848,684 bytes. The 8,192 × 8,192
RGBA8 base alone consumes 256 MiB, before descriptors, other levels
or BC7. The 256 MiB aggregate producer image budget counts the RGBA8
and BC7 payloads of all retained images. The 320 MiB aggregate
vertex/index/image limit and separate codec scratch protections still
apply. The closure qualified one and two independent 4K dual chains
in an import and rejected a third. Partial chains keep their terminal
authored level.

Cooked material bindings validate DFD transfer and channel availability
when accepting an edit, loading a material, and auditing a package. Each
sampler still has independent filter and wrap settings. Validation uses
one synchronous package traversal and discards its temporary resource
metadata when the audit ends.

Use the preserved authored image for a map whose Basis encoding exceeds
its semantic error budget. For the closure corpus this applies to the
wicker base normal, wicker packed map and the lamp's anisotropy input.
The direct Basis RGBA8 fallback and native BC7 share the source encoding
error. Switching the GPU representation cannot recover information lost
during encoding. See the [production-map results](production-texture-qualification.md#stabilization-evidence).

Set `HAZEL_TRACE_TEXTURE_LOADS=1` for optional producer codec and
runtime file-load traces. The logged payload and staging byte counts
describe engine-owned buffers. Metal-reported allocation and process
peak RSS are separate measurements.

## Native M4 evidence

Six offline textures encode RGB and RGBA in three source encodings. The
non-square 16 × 8 fixtures have distinct values at each of five authored
levels. The CPU test compares the fallback bytes with the authored input
using 12 code values per channel. The native shaders sample explicit LODs
and compare normalized linear results against the decoded fallback and the
independent authored input. The fixed limits were 0.045 for native BC7
relative error, 0.005 for RGBA8 sample conversion, and 0.085 for the source
encode in linear space. On the M4 the maximum native delta was 0.000123,
the maximum encode delta was 0.013560, and linear fixtures matched both
controls exactly. Shader readback exercised each mip, sRGB decoding, alpha
and packed channel independence. These simple patterns do not establish
error bounds for every production normal or other material map.

Metal selected sRGB and linear BC7. The 4.1 Apple OpenGL driver reported no
BPTC, so the same material samples used RGBA8. Metal forced RGBA8 matched
the fallback readback control. A small complete chain occupied 208 bytes
of block payload, or 684 bytes of RGBA8. Metal reported 640 and 1,024 bytes
respectively, demonstrating terminal block and allocation effects.
The native suite verifies that paired sampler settings share the image.

Relocated Nutella rendered 60 frames on Metal BC7, Apple OpenGL RGBA8 and
forced Metal RGBA8. The archive checks rejected original glTF, KTX2 and
image/buffer sidecars and proved matching cooked resources. Each run used
a fresh private profile and denied checkout, SDK and Homebrew reads.
Mapped native images and ad-hoc signatures were checked. Production
frame submission and explicit-LOD probes establish different properties
and are recorded separately.

## Repeatable stress measurements

Three serial runs on the Apple M4, with fresh processes and shared
filesystem cache, used a clearcoat workload with 24 separately referenced
1,024 × 1,024 textures. Repeated slots within a material shared the
underlying image. The source controls use the Flight Helmet lenses from
the local preserved GLB and the Khronos KTX2 derivatives. This comparison
uses the selected representations at their authored resolution.
[Khronos Flight Helmet sample and license](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea/Models/FlightHelmet)

| Metric | Legacy TGA | Portable RGBA8 forced | Portable BC7 |
| --- | ---: | ---: | ---: |
| Texture files on disk | 96.00 MiB | 160.01 MiB | 160.01 MiB |
| Selected mip payload | 128.00 MiB theoretical | 128.00 MiB | 32.00 MiB |
| Metal reported texture allocation | Unmeasured | 129.38 MiB | 32.25 MiB |
| Player ready median | 0.501 s | 0.172 s | 0.168 s |
| Player median process peak RSS | 249.84 MiB | 279.22 MiB | 177.78 MiB |
| One three-image material import median | 0.14 s | 0.11 s producer | 0.11 s producer |
| Import median process peak RSS | 31.63 MiB | 59.03 MiB producer | 59.03 MiB producer |

Metal reported a 75.07% native texture allocation reduction relative to the
same cooked asset forced to RGBA8. The portable disk payload is larger than
the base-only TGA files because it carries two full representations.
Process RSS includes code, Metal/graphics allocations and startup work.
Ready time is an application startup marker. These timings do not isolate
upload phase, bandwidth limits, presentation intervals or sustainable FPS.

Three legacy Flight Helmet imports measured 0.90 s median and 115.92 MiB
median peak RSS in the local integrated candidate. The earlier 1.09 s and
1.10 s medians provide context across revisions and machine sessions.
No result here isolates or resolves the historical 2.21 s presentation gap.

The benchmark scripts and raw logs are under `build/texture-pipeline/`
in `prepare-stress.py`, `measure.py` and `benchmarks/`. Further
qualification counts, CI and artifacts are in the
[texture milestone evidence record](production-texture-qualification.md).
