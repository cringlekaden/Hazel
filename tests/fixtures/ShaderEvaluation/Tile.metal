#include <metal_stdlib>
using namespace metal;
struct Tile { half4 c [[color(0)]]; };
kernel void tileProbe(imageblock<Tile> block, ushort2 pos [[thread_position_in_threadgroup]]) {
    Tile value = block.read(pos, 1, imageblock_data_rate::sample);
    block.write(value,pos,1);
}
