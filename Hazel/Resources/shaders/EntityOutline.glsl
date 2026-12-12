#type vertex
#version 410 core
void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2-1,0,1);}
#type fragment
#version 410 core
layout(location=0) out vec4 o_Color;
uniform isampler2D u_Entities;
uniform int u_Selected;
uniform int u_Radius;
uniform int u_FlipY;
uniform vec4 u_EncodedColor;
uniform vec4 u_OutputRect;
bool selectedAt(vec2 center){
    ivec2 dst=ivec2(floor(center-u_OutputRect.xy)), extent=ivec2(u_OutputRect.zw);
    if(any(lessThan(dst,ivec2(0)))||any(greaterThanEqual(dst,extent)))return false;
    if(u_FlipY==0)dst.y=extent.y-1-dst.y;
    ivec2 size=textureSize(u_Entities,0);
    ivec2 pixel=((2*dst+1)*size)/(2*extent);
    pixel.y=size.y-1-pixel.y;
    return texelFetch(u_Entities,pixel,0).r==u_Selected;
}
void main(){
    if(!selectedAt(gl_FragCoord.xy))discard;
    for(int y=-8;y<=8;++y)for(int x=-8;x<=8;++x){
        if(x*x+y*y<=u_Radius*u_Radius && !selectedAt(gl_FragCoord.xy+vec2(x,y))){
            o_Color=u_EncodedColor;return;
        }
    }
    discard;
}
