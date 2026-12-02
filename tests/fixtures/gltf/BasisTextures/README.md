# Authored KTX2 mip fixtures

Hazel-authored CC0-1.0 texture data. Generated offline with Basis Universal
v2_1_0, commit `45d5f41015eecd9570d5a3f89ab9cc0037a25063`, using the
encoder in the upstream checkout. Build the upstream `basisu_encoder`
CMake target, compile `Generate.cpp` against its static library with the
upstream root on the include path, and pass this directory to the executable.

Every fixture has five distinct constant-color levels from 16 × 8 to 1 × 1.
For level `i`, the source bytes are `(40 + 40i, 200 - 30i, 70 + 20i,
64 + 40i)`, with alpha 255 for RGB fixtures. The Zstandard fixtures are
linear data. The other fixtures are sRGB with straight alpha.
