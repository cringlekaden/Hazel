# Iridescent materials

Hazel accepts the Khronos film weight and its linear red texture channel,
film IOR and nanometer thickness endpoints. The linear green thickness map
interpolates those endpoints in authored order. Omitting the map uses the
maximum endpoint and omitting the weight map uses one. Each image has
independent UV selection, UV transform and sampler state. Zero film weight
selects the original material variant. Zero effective thickness or a film
index of one collapses to the substrate. The native Material panel stores
these properties and image bindings in v15.

For direct illumination Hazel evaluates a dielectric film at the microfacet
angle, using the two interface reflectances, optical path difference and phase
shifts. Analytic spectral integration uses the first two interference
harmonics and a fitted color-matching response in linear Rec.709. Metal
substrates use an effective real index derived from their RGB F0, following
the Khronos model. The dielectric interface uses the existing IOR and
specular controls. Direct GGX, including the elliptical anisotropic lobe,
uses the same Fresnel evaluator. The direct multiple-scatter and diffuse
energy estimates use film reflectance at normal incidence, which preserves
the symmetry of those compensation terms. Sheen and clearcoat cover the film
as separate layers. The clearcoat-to-film optical interface is omitted
as described in the Khronos implementation notes.

Global and local IBL fit an equivalent Schlick F0 at the viewing angle and
reuse the existing split-sum BRDF and specular radiance pyramids, including
SSR replacement of the base lobe where allocated. The dielectric optical
throughput uses the corresponding view-dependent reflectance integral.
This approximates interference under rough or highly directional IBL.
The volume resolve still traces the same projected slab; it does not
transport spectral interference through multiple physical interfaces.

## Apple M4 evidence

Release Metal 4 and OpenGL 4.1 passed direct dielectric and metal tests,
reciprocal near-mirror directions, independent R and G maps with descending
thickness endpoints, global and local constant IBL, and the zero-thickness
control. The comparison integrates the Airy series' closed-form response
numerically over inverse wavelengths, using the same Schlick interface
approximation and treating its DC coefficient as neutral. The test checks
picking and depth and measures a maximum RGB error of 0.000553. It does not
measure polarization, complex conductor optical constants or a full
structured-light convolution.

The Khronos CompareIridescence GLB cooked unmodified. The two-map forward
variant linked seven active fragment samplers on Apple OpenGL and took
423 ms from variant creation through native linking. The higher Metal
capacity uses the existing argument-buffer layout. The function variants
eliminate thin-film computation when the factor is disabled.

[Khronos iridescence specification](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_iridescence) ·
[Belcour and Barla thin-film model](https://belcour.github.io/blog/research/publication/2017/05/01/brdf-thin-film.html)
