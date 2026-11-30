# Project context — read only when history or current direction matters

**Authority:** current source + pushed branch + canonical `docs/design/` records outrank this summary. Reconciled against the local `feature/3d-foundations` source and dated qualification records.

## Identity and origins

Hazel started from TheCherno's public C++ Hazel, retaining the spirit of a small, comprehensible engine rather than adopting a commercial engine's complexity. This fork has evolved its own cross-platform editor/runtime, 2D capabilities and a newer 3D foundation. It is **not** TheCherno's commercial Hazel engine. Main subsystems: `Hazel/` engine library, `Hazelnut/` editor, `Nutella/` player/export runtime, `tests/migration/` regression work, `examples/`, `docs/` and `scripts/`.

The 2D/editor base includes scene authoring, C# scripting, physics, asset/export support and runtime UI. Keep this working while 3D and Metal are developed.

## 3D implementation status (feature/3d-foundations)

- Separate `Renderer2D` and `Renderer3D`; one scene submission and shared editor/player render path.
- Static GLB meshes and cooked assets, inspection camera, depth-aware 3D selection, perspective/orthographic camera ownership, direct GGX metallic/roughness PBR and prepared HDR IBL.
- Implemented PBR concepts include GGX, correlated Smith, Schlick Fresnel, normal maps, diffuse irradiance and split-sum specular IBL. Verify details in current shader sources; don't claim feature completeness.
- `docs/design/ibl-view-dependent-investigation.md` and `docs/design/ibl-ab-compression-experiment.md`: measured directional specular approximation error remains; FP64 full-BRDF reference is too slow, tested SH ranks 8/16/32 failed accuracy. This is a **documented, accepted deferred limitation**, not a passed accuracy gate.
- Earlier environment reconstruction and AA-off geometric-normal/silhouette fixes are accepted work; preserve them and their frozen cases. Separate Hermes showcase work may not be on this branch—verify before assuming it landed.

## Native Metal 4 and later rendering work

- M1–M6 are historical. Automatic Metal is the qualified Apple Silicon configuration described in [metal-default-qualification.md](../design/metal-default-qualification.md). Use the specific feature's record for evidence about later work.
- See [ROADMAP.md](ROADMAP.md) for the current rendering and camera inventory, and [RENDERING_PROGRAM.md](RENDERING_PROGRAM.md) for the active quality program.
- Pavilion 2.0 includes an 80-second continuous player tour and authored inspection controls. Integrated stability remains open. The [source asset audit](../../examples/RenderingShowcase/GLTF-AUDIT.md) describes deliberate and incidental losses in the Helmet import.

## Local contracts

- Canonical working directory: `/Volumes/External/kadencringle/Projects/Hazel`, one checkout, Premake. Main dev host: Apple M4 Mac mini with 16 GB unified memory, native arm64, repo toolchain macOS deployment floor 27.0.
- Compatibility targets: macOS OpenGL 4.1, Linux/Windows OpenGL and real Intel HD 4000 GL4.2 on the CachyOS Dell (“Grandpa”). Do not substitute hosted/software GL for actual hardware evidence.
- Other reference code: MetalCup at `~/Projects/MetalCupWorkspace` may be inspected read-only when relevant; its renderer design, SSAO, bloom and root motion are not automatically appropriate for Hazel.

## Sources to read next (only as relevant)

`README.md`, `docs/design/metal-default-qualification.md`, `docs/design/macos-port.md`, `docs/design/ibl-view-dependent-investigation.md`, `docs/design/ibl-ab-compression-experiment.md`, and targeted `tests/migration/` fixtures. Do **not** reread the full project history for routine changes.


## Historical Automatic Metal checkpoint

Milestone COMPLETE for the owner-accepted scope at renderer/test candidate
`e2ce4c96cd0340304da1881f3653c602201d62b7`. Native Apple M4/macOS 27.3 Full-tier,
Automatic no-flag/default/source-free, actual save/restart and captures PASS.
Run 44824148613: Linux full job PASS, hosted macOS Debug/Release CPU/build PASS,
Windows FAIL at the Debug software Renderer2D 240-second timeout during its second
configuration. Windows color, exact picking/depth and canonical checks pass in the
first configuration; later Windows gates are skipped. Full Windows qualification
is INCOMPLETE and explicitly deferred by the owner. Do not call the overall CI run
successful. Rendering/shader math and frozen references are unchanged; only the
bounded silhouette interpolation envelope is revised, with strict production
controls. Evidence: `docs/design/metal-default-qualification.md` and
`metal-default-results.json`. Later rendering milestones have separate verdicts.
