// Compile-only check of static accept-first lowering. The exercised visibility
// path in Surface.hlsl uses an explicit Abort after acceptance.
RaytracingAccelerationStructure scene;
RWStructuredBuffer<uint> hits;
[numthreads(1,1,1)]
void flagsCS(uint i : SV_DispatchThreadID) {
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    RayDesc ray = { float3(0,0,1), .01, float3(0,0,-1), 4 };
    q.TraceRayInline(scene,RAY_FLAG_NONE,255,ray);
    uint count = 0;
    while(q.Proceed()) {
        ++count;
        q.CommitNonOpaqueTriangleHit();
    }
    hits[i] = count;
}
