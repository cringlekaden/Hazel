---
name: hazel-gltf-materials
description: Expand Hazel's glTF 2.0 import pipeline and physically based material model toward Filament-class fidelity. Use for source-versus-cooked asset audits, glTF extension support, texture color/alpha/UV/sampler semantics, KHR_materials features, layered BSDF, IOR, clearcoat, transmission, volume, anisotropy, sheen, iridescence, mesh compression, animation and asset qualification.
---

# Hazel glTF and PBR material fidelity

Read Pavilion's `GLTF-AUDIT.md` when present; inspect original glTF/GLB JSON/BIN, the actual importer admission gate, cooked material representation, shader inputs and native runtime output. Decoding a field with TinyGLTF is not full import support. Preserve licenses and original assets for reference.

## Data-loss audit first

Compare original versus cooked texture channels, alpha, transfer functions, resolution, sampler behavior, UV set, transforms, tangents, material slots and extension lists. Report all intentionally rejected, ignored, approximated or silently dropped properties. Do not JPEG-compress non-color data maps. Restore Helmet lens source semantic (`KHR_materials_transmission`) when the required transmission model qualifies; don't use metallic bronze as equivalent.

## Material implementation

Implement coherent optional BSDF lobes rather than disconnected shader overrides. Sequence using actual asset impact: emission strength and texture semantics; IOR/specular foundation; clearcoat; real transmission/alpha-blend distinctions; volume/thickness/absorption; anisotropy and sheen; iridescence; then importer compression/deformation as required. Build individual extension semantics using current Khronos specs, Filament material architecture and official glTF Sample Assets. Never claim parity solely because a JSON extension was parsed.

For each lobe, independently test FP64 Fresnel and energy, white furnace, grazing/roughness/normal boundaries, direct/local/global IBL, shadow visibility, scene-linear color, TAA/motion, SSR/probes, reflection captures, picking, editor and source-free package behavior. Transmission requires correct scene input and depth/coverage contracts, not only a refractive tint. Profile active and disabled material costs.

## Shipping

Maintain a source-versus-cooked feature matrix, extension fixture corpus, visual reference images and legal asset manifest. Document unsupported semantics as actual gaps; reject required unknown extensions with actionable diagnostics. Version asset schemas/migrations responsibly. Preserve existing frozen GGX/Kulla-Conty tests while adding separately versioned physical-model references where justified.
