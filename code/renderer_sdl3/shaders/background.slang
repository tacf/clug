// Translucent quad covering the zoomed viewport

// Vulkan style IDs skip the base vertex/instance offsets, which would need the DrawParameters capability
// D3D IDs already behave that way
#if defined(TARGET_DXIL)
#define VERTEX_ID   SV_VertexID
#define INSTANCE_ID SV_InstanceID
#else
#define VERTEX_ID   SV_VulkanVertexID
#define INSTANCE_ID SV_VulkanInstanceID
#endif

static const float2 corners[4] = { float2(-1.0, -1.0), float2(-1.0, 1.0), float2(1.0, -1.0), float2(1.0, 1.0) };

[shader("vertex")]
float4 vsMain(uint vertexId : VERTEX_ID) : SV_Position
{
	return float4(corners[vertexId], 0.0, 1.0);
}

[shader("fragment")]
float4 fsMain() : SV_Target0
{
	return float4(1.0, 1.0, 0.25, 0.125);
}
