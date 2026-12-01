# glTF alpha coverage

Blend materials use straight-alpha source-over compositing in linear HDR.
The renderer sorts only blend primitives by the camera-space center of their
cooked bounds and draws back to front. Ties retain submission order.
The pass runs after opaque, SSR and optical transmission. On Metal it follows
temporal reconstruction so blended coverage does not reuse an opaque surface's
history. Camera optics and exposure consume the composited HDR color.

Blend draws test the opaque or optical depth and leave it available for
subsequent camera and world passes. Visible nonzero alpha writes selection ID
in draw order. Zero-alpha fragments leave color and selection untouched.
Blend surfaces have no independent temporal motion or defocus depth, and do
not cast opaque shadows. Sorting is at primitive granularity. Intersecting
surfaces and incorrect triangle order within one primitive require authored
partitioning or a future order-independent method. An active optical
transmission factor requires opaque or mask coverage on that material.

The native controls cover sorting independent of submission order, linear
compositing, zero coverage, opaque occlusion, stored depth and picking.
[glTF alpha coverage](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#alpha-coverage)

Native material v10 adds Blend. The accepted GLB tests include the unchanged
Khronos ClearCoatTest and the previously rejected AlphaBlend fixture. The
Debug and Release Metal 4 and OpenGL 4.1 focused controls exercised blending
over opaque color and optical transmission. The maximum scene-linear RGB
error was 2.81e-8 across the combined tests. The independent 135-capture
Release regression also passed.

The 1280×720 Alpha Coverage Diagnostic uses the original Khronos asset. The
existing Clearcoat Diagnostic keeps the mask derivative for comparison. The
original grid captures differ in 312 display channels across the two native
APIs. [Alpha coverage capture](../../examples/RenderingShowcase/evidence/material-annex/09-alpha-coverage.jpg)

Signed Nutella archives rendered the grid offscreen on both backends with
source assets, checkout and SDK reads absent. The Metal archive probe also
omitted shader sources. The first live application smoke timed out while
the console was locked. After it was unlocked, the relocated Metal Nutella
smoke completed all 65 submissions, including 60 positively presented
frames, with zero validation errors.
