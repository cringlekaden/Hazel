# Diffuse transmission

The glTF Release Candidate partitions the dielectric diffuse contribution
between two hemispheres. Keep the existing reciprocal dielectric residual
and replace the requested fraction of front-side diffuse reflection with a
back-side lobe. The transmitted color is independent of base color. Reflective
GGX keeps its original energy. The back-side irradiance uses the opposite
cosine kernel. This design adds no scene readback or alpha compositing.

Front and back diffuse use the same Fresnel residual at each angle. Direct
backlight checks the authored surface side and evaluates visibility from the
incident hemisphere. Global indirect uses cosine-convolved IBL. Local
irradiance uses the existing overlapping probe weights and box projection as
an approximation. For optical transmission, the forward pass includes the
diffuse mixture in its replaceable radiance so the existing resolve crossfade
reduces both diffuse terms. Single scattering inside a scene-scale volume is
outside this thin-surface implementation.

The active diffuse lobe is a shader feature. Both map roles keep independent
UV sets, transforms and samplers. OpenGL uses the factor values with an
explicit capability diagnostic when more than sixteen active forward samplers
would be required. Existing core and earlier extension maps take precedence.
Metal keeps all texture roles in the forward argument buffer.

Check sRGB color and linear alpha against the Khronos controls. Compare back
and front directions against a Lambert and dielectric-residual reference,
including symmetric incidence and a white furnace. Check material document
history, package dependencies and the existing optical/frozen captures.
[Khronos diffuse transmission](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_materials_diffuse_transmission)

## Native qualification

Release on Apple M4 passed the independent FP64 front/back Lambert controls,
authored alpha versus RGB transfer tests, global and local IBL controls,
white furnace and stable depth/picking. The maximum linear RGB error was
0.00000437 on both backends. The Metal retirement fixture also passed.
The existing 135-readback parity suite passed on the new shader ABI.

OpenGL linked seven active samplers for the two-map fixture and five for
factor-only diffuse transmission. The simultaneous mixed-extension fixture
requested 18. Metal used all maps through its 208-byte material table.
OpenGL logged the capacity conflict and linked 16, retaining the diffuse
transmission factors and the other eleven maps. Both rendered and kept the
same surface identity and depth. In this cold run, the four OpenGL program
creations took 288–479 ms.

Release SceneFoundationSmoke passed required-extension defaults and bounds,
v13 serialization with independent coordinates, document edit/save/undo/redo
and reopening. The original Khronos Diffuse Transmission Teacup imports
unchanged and appears beside an opaque control in the Automotive Gallery.
The Khronos DiffuseTransmissionTest grid still depends on imported punctual
lights. The native oracle provides independently specified incident lighting.
Live Inspector interaction and native hardware outside the Apple M4 were
outside these checks. A clearcoat above the diffuse BTDF attenuates the
view-side exit. The thin model does not trace diffuse transport inside
a thick volume.

```sh
python3 scripts/hazel.py test --config Release --suite cpu --only SceneFoundationSmoke
export DYLD_LIBRARY_PATH="$PWD/build/dependencies/mono/macos-arm64/sdk/lib"
export HAZEL_RESOURCES="$PWD/Hazel/Resources"
export HAZEL_DIFFUSE_TRANSMISSION_TEST=1 HAZEL_FORWARD_VARIANT_REPORT=1
bin/Release-macos-arm64/MetalRenderer2DQuadSmoke/MetalRenderer2DQuadSmoke \
  "$HAZEL_RESOURCES" build/diffuse-transmission-metal --renderer3d-parity
bin/Release-macos-arm64/MigrationRenderer2DSmoke/MigrationRenderer2DSmoke \
  --renderer3d-parity build/diffuse-transmission-opengl
```
