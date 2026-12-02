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
