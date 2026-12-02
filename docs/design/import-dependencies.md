# Native import dependency gate

TinyGLTF **v3.0.1**, commit `0d9ce1a9561688c6c6e7471430d15a50a0b15f1a`,
is integrated as its C11 translation unit. The tag's header still describes itself
as 3.0.0-alpha; the committed provenance identifies the actual inspected bytes.
[Source hashes and original URLs](../../Hazel/vendor/tinygltf3/PROVENANCE.json),
[MIT notice](../../Hazel/vendor/tinygltf3/LICENSE) and bundled numeric-conversion
[notice](../../Hazel/vendor/tinygltf3/NOTICE.md) travel with pristine source.
Filesystem, image, writer and coroutine opt-ins remain off.

MikkTSpace commit `3e895b49d05ea07e4c2133156cfa94369e19e409` is also pristine;
[provenance](../../Hazel/vendor/mikktspace/PROVENANCE.json) records the source and
the original permissive notice remains in both source files. Tangents are returned
per corner, including mirrored UV handedness; callers must split/reindex vertices.

Premake builds producer-only static C libraries. Engine-owned force-included
allocation wrappers cap actual live allocations, count realloc's simultaneous
storage and latch failures. No CMake, system importer, modified vendor source or
runtime parser dependency is introduced.

`ImportDependencySmoke` checks valid GLB bytes, every truncated prefix, invalid
indices, overflowing offsets, exhaustion, 2,000 deterministic mutations, allocation
release and mirrored per-corner Mikk output. Apple Clang 21 Debug and Release pass.
The same corpus passes ASan + UBSan with stack-use-after-return detection under the
selected full Xcode toolchain. LeakSanitizer is unavailable on this macOS host;
the wrapper's live-allocation assertions run in all configurations. MSVC/GCC
qualification uses the canonical CI inventory; results must be recorded separately.
The first MSVC build exposed its missing C `max_align_t`; the engine allocation
wrapper now preserves MSVC x64 malloc alignment explicitly, without vendor edits.

The parser is not the engine validator. The inspected implementation does not
fully enforce its strictness option or fixed-vector field shapes. The adapter must
preflight supported JSON semantics and GLB framing, then common engine validation
must check the copied data. Allocation exhaustion is rejected even if upstream
returns success. Upstream error formatting can retain an invalid message pointer
when its arena is exhausted: consumers read numeric codes/offsets only and supply
owned diagnostics, without dereferencing upstream messages or JSON-path pointers.

The full owned C++ import/cook/publication CPU foundation also passes Apple Clang
21 ASan/UBSan. Source hashes remain pristine. Cross-platform compile/execution
and current CI limits are recorded in [stage-2 qualification](3d-import-stage2.md#ci-and-remaining-limits);
Windows compilation alone is not claimed as full corpus/runtime qualification.
## libwebp static image decoder

The producer links the [libwebp v1.6.0 decoder subset](../../Hazel/vendor/libwebp/PROVENANCE.json)
at `4fa21912338357f89e4fd51cf2368325b59e9bd9`. Premake compiles the checked-in
decoder sources, including portable routines and the upstream architecture
guards. The snapshot includes [BSD-3-Clause terms](../../Hazel/vendor/libwebp/COPYING)
and the [patent grant](../../Hazel/vendor/libwebp/PATENTS).
Hazel and Nutella use native cooked texture files. The decoder is linked into
HazelProject and the import qualification target.

## meshoptimizer

Premake links pristine decoder/codec sources from [meshoptimizer v0.25](../../Hazel/vendor/meshoptimizer/PROVENANCE.json)
at `6daea4695c48338363b08022d2fb15deaef6ac09` into HazelImport.
The [MIT license](../../Hazel/vendor/meshoptimizer/LICENSE.md) accompanies the
snapshot. Native geometry uses existing formats in Hazelnut and Nutella.
