// Slug glyph rendering
// Resource bindings follow the SDL3 GPU conventions (see SDL_CreateGPUShader)

// Vulkan style IDs skip the base vertex/instance offsets, which would need the DrawParameters capability
// D3D IDs already behave that way
#if defined(TARGET_DXIL)
#define VERTEX_ID   SV_VertexID
#define INSTANCE_ID SV_InstanceID
#else
#define VERTEX_ID   SV_VulkanVertexID
#define INSTANCE_ID SV_VulkanInstanceID
#endif

// if you change this, TEXTURE_WIDTH in shared.hpp needs to change too
static const uint textureWidth = 4096;
static const float epsilon = 0.0001;

struct GlyphInstance
{
	float4 scaleBias;        // xy: scale, zw: bias (NDC)
	float4 glyphBandScale;   // xy: glyph size, zw: band scale
	uint4 bandMaxTexCoords;  // xy: max band index, zw: band data location
};

[[vk::binding(0, 0)]] StructuredBuffer<GlyphInstance> glyphs : register(t0, space0);
[[vk::binding(0, 2)]] StructuredBuffer<float4> curves : register(t0, space2); // RGBA32F texels
[[vk::binding(1, 2)]] StructuredBuffer<uint> bands : register(t1, space2);    // RG16UI texels packed as x | y << 16

struct VSOutput
{
	float4 position : SV_Position;
	float2 texCoords : TEXCOORD0;
	nointerpolation float4 glyphBandScale : TEXCOORD1;
	nointerpolation uint4 bandMaxTexCoords : TEXCOORD2;
};

// quad corners for a 4 vertex triangle strip
static const float2 corners[4] = { float2(-1.0, -1.0), float2(-1.0, 1.0), float2(1.0, -1.0), float2(1.0, 1.0) };

[shader("vertex")]
VSOutput vsMain(uint vertexId : VERTEX_ID, uint instanceId : INSTANCE_ID)
{
	const GlyphInstance glyph = glyphs[instanceId];
	const float2 corner = corners[vertexId];

	VSOutput output;
	output.position = float4(corner * glyph.scaleBias.xy + glyph.scaleBias.zw, 0.0, 1.0);
	output.texCoords = corner * 0.5 + 0.5;
	output.glyphBandScale = glyph.glyphBandScale;
	output.bandMaxTexCoords = glyph.bandMaxTexCoords;

	return output;
}

uint2 LoadBand(uint offset)
{
	const uint texel = bands[offset];

	return uint2(texel & 0xFFFFu, texel >> 16u);
}

// traces a horizontal ray against the curve with control points p1, p2, p3
// to trace a vertical ray, we simply swizzle the input coordinates
// returns the coverage value
float TraceRayCurveH(float2 p1, float2 p2, float2 p3, float pixelsPerEm)
{
	if(max(max(p1.x, p2.x), p3.x) * pixelsPerEm < -0.5)
	{
		// the right-most curve point is on this fragment's left
		// we can bail because the curves are sorted
		return 0.0;
	}

	// generate the classification code
	const uint code = (0x2E74u >> (((p1.y > 0.0) ? 2u : 0u) + ((p2.y > 0.0) ? 4u : 0u) + ((p3.y > 0.0) ? 8u : 0u))) & 3u;
	if(code == 0u)
	{
		// we're not intersecting this curve
		return 0.0;
	}

	// we solve the quadratic equation: a*t*t - 2*b*t + c = 0
	const float2 a = p1 - p2 * 2.0 + p3;
	const float2 b = p1 - p2;
	const float c = p1.y;
	const float ayr = 1.0 / a.y;
	const float d = sqrt(max(b.y * b.y - a.y * c, 0.0));
	float t1 = (b.y - d) * ayr;
	float t2 = (b.y + d) * ayr;

	if(abs(a.y) < epsilon)
	{
		// a is too close to 0, so we solve this linear equation instead: c - 2*b*t = 0
		t1 = t2 = c / (2.0 * b.y);
	}

	float coverage = 0.0;

	if((code & 1u) != 0u)
	{
		const float x1 = (a.x * t1 - b.x * 2.0) * t1 + p1.x;
		coverage += saturate(x1 * pixelsPerEm + 0.5);
	}

	if(code > 1u)
	{
		const float x2 = (a.x * t2 - b.x * 2.0) * t2 + p1.x;
		coverage -= saturate(x2 * pixelsPerEm + 0.5);
	}

	return coverage;
}

// traces a ray against all curves in the specified band
// vertical rays are traced by swizzling the curve coordinates
// returns the coverage value
float TraceRayBand(uint2 bandData, float2 texCoords, float2 glyphScale, float pixelsPerEm, bool vertical)
{
	float coverage = 0.0;

	// try intersecting against every curve in the selected band
	for(uint curve = 0u; curve < bandData.x; ++curve)
	{
		const uint2 curveLoc = LoadBand(bandData.y + curve);
		const uint curveIndex = curveLoc.y * textureWidth + curveLoc.x;
		const float4 p12 = curves[curveIndex] / float4(glyphScale, glyphScale) - float4(texCoords, texCoords);
		const float2 p3 = curves[curveIndex + 1u].xy / glyphScale - texCoords;

		if(vertical)
		{
			coverage += TraceRayCurveH(p12.yx, p12.wz, p3.yx, pixelsPerEm);
		}
		else
		{
			coverage += TraceRayCurveH(p12.xy, p12.zw, p3.xy, pixelsPerEm);
		}
	}

	return coverage;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target0
{
	const float2 texCoords = input.texCoords;
	const float2 glyphScale = input.glyphBandScale.xy;
	const float2 bandScale = input.glyphBandScale.zw;
	const uint2 bandMax = input.bandMaxTexCoords.xy;
	const uint2 bandsTexCoords = input.bandMaxTexCoords.zw;

	const float2 pixelsPerEm = float2(1.0 / fwidth(texCoords.x), 1.0 / fwidth(texCoords.y));

	// compute indices for horizontal and vertical bands
	// x : vertical band index
	// y : horizontal band index
	const uint2 bandIndex = clamp(uint2(texCoords * bandScale), uint2(0u, 0u), bandMax);

	// band descriptors
	// x : curve count
	// y : absolute texel offset into the bands data
	const uint bandsOffset = bandsTexCoords.y * textureWidth + bandsTexCoords.x;
	const uint2 hBandData = LoadBand(bandsOffset + bandIndex.y);
	const uint2 vBandData = LoadBand(bandsOffset + bandMax.y + 1u + bandIndex.x);

	// compute coverage values for each axis by tracing a horizontal ray and a vertical ray
	const float coverageX = min(abs(TraceRayBand(hBandData, texCoords, glyphScale, pixelsPerEm.x, false)), 1.0);
	const float coverageY = min(abs(TraceRayBand(vBandData, texCoords, glyphScale, pixelsPerEm.y, true)), 1.0);

	return float4(1.0, 1.0, 1.0, (coverageX + coverageY) * 0.5);
}
