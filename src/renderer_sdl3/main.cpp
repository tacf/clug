#include "../shared.hpp"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#include <vector>

// Shader blobs compiled from Slang at build time
#include "glyph_vs.spv.h"
#include "glyph_fs.spv.h"
#include "background_vs.spv.h"
#include "background_fs.spv.h"
#if defined(CLUG_SHADERS_MSL)
#include "glyph_vs.msl.h"
#include "glyph_fs.msl.h"
#include "background_vs.msl.h"
#include "background_fs.msl.h"
#endif
#if defined(CLUG_SHADERS_DXIL)
#include "glyph_vs.dxil.h"
#include "glyph_fs.dxil.h"
#include "background_vs.dxil.h"
#include "background_fs.dxil.h"
#endif


#define MAX_GLYPHS 64

struct ShaderBlob
{
	const u8* code;
	size_t size;
};

struct ShaderSet
{
	SDL_GPUShaderFormat format;
	const char* vsEntry;
	const char* fsEntry;
	ShaderBlob glyphVS;
	ShaderBlob glyphFS;
	ShaderBlob backgroundVS;
	ShaderBlob backgroundFS;
};

#define BLOB(name) { name, sizeof(name) }

// Preferred formats first, SDL3 picks the backend
static const ShaderSet shaderSets[] =
{
#if defined(CLUG_SHADERS_DXIL)
	{ SDL_GPU_SHADERFORMAT_DXIL, "vsMain", "fsMain", BLOB(glyph_vs_dxil), BLOB(glyph_fs_dxil), BLOB(background_vs_dxil), BLOB(background_fs_dxil) },
#endif
#if defined(CLUG_SHADERS_MSL)
	{ SDL_GPU_SHADERFORMAT_MSL, "vsMain", "fsMain", BLOB(glyph_vs_msl), BLOB(glyph_fs_msl), BLOB(background_vs_msl), BLOB(background_fs_msl) },
#endif
	// Slang names SPIR-V entry points "main"
	{ SDL_GPU_SHADERFORMAT_SPIRV, "main", "main", BLOB(glyph_vs_spv), BLOB(glyph_fs_spv), BLOB(background_vs_spv), BLOB(background_fs_spv) }
};

#undef BLOB

// Must match GlyphInstance in glyph.slang
struct GlyphInstance
{
	f32 scaleBias[4];
	f32 glyphBandScale[4];
	u32 bandMaxTexCoords[4];
};

struct System
{
	u64 frameDurationsUS[1 << 12];
	u32 frameCount;
	SDL_Window* window;
	SDL_GPUDevice* device;
	int displayWidth;
	int displayHeight;
	bool quit;
};

struct Renderer
{
	// general
	std::vector<SluggishCodePoint> codePoints;
	f32 zoomOffsetX, zoomOffsetY, zoom;
	int cursorX, cursorY;
	bool drawText = true;

	// GPU handles
	const ShaderSet* shaders;
	SDL_GPUGraphicsPipeline* glyphPipeline;
	SDL_GPUGraphicsPipeline* backgroundPipeline;
	SDL_GPUBuffer* curvesBuffer;
	SDL_GPUBuffer* bandsBuffer;
	SDL_GPUBuffer* glyphBuffer;
	SDL_GPUTransferBuffer* glyphTransferBuffer;

	// data for a single draw call
	GlyphInstance glyphs[MAX_GLYPHS];
	u32 glyphCount;
};

static System sys;
static Renderer rd;
static char g_text[256];


static SDL_GPUBuffer* GPU_CreateStaticBuffer(const void* data, u32 bytes, const char* name)
{
	SDL_GPUBufferCreateInfo bufferInfo = {};
	bufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
	bufferInfo.size = bytes;
	SDL_GPUBuffer* buffer = SDL_CreateGPUBuffer(sys.device, &bufferInfo);
	if(buffer == NULL)
	{
		FatalError("Failed to create %s buffer: %s", name, SDL_GetError());
	}

	SDL_GPUTransferBufferCreateInfo transferInfo = {};
	transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	transferInfo.size = bytes;
	SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(sys.device, &transferInfo);
	if(transfer == NULL)
	{
		FatalError("Failed to create %s transfer buffer: %s", name, SDL_GetError());
	}

	void* mapped = SDL_MapGPUTransferBuffer(sys.device, transfer, false);
	memcpy(mapped, data, bytes);
	SDL_UnmapGPUTransferBuffer(sys.device, transfer);

	SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(sys.device);
	SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(cmd);
	SDL_GPUTransferBufferLocation source = { transfer, 0 };
	SDL_GPUBufferRegion destination = { buffer, 0, bytes };
	SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
	SDL_EndGPUCopyPass(copyPass);
	SDL_SubmitGPUCommandBuffer(cmd);

	SDL_ReleaseGPUTransferBuffer(sys.device, transfer);

	return buffer;
}

static void Font_Load(const char* inputPath)
{
	File file;
	if(!file.Open(inputPath, "rb"))
	{
		FatalError("Failed to open font file: %s\n", inputPath);
	}

	char header[SLUGGISH_HEADER_LEN + 1];
	file.Read(header, SLUGGISH_HEADER_LEN);
	header[SLUGGISH_HEADER_LEN] = '\0';
	if(strcmp(header, SLUGGISH_HEADER_DATA) != 0)
	{
		FatalError("Invalid header found (%s instead of %s): %s\n", header, SLUGGISH_HEADER_DATA, inputPath);
	}

	u16 codePointCount = 0;
	file.Read(&codePointCount, sizeof(codePointCount));
	if(codePointCount == 0)
	{
		FatalError("No code points found: %s\n", inputPath);
	}

	rd.codePoints.resize((size_t)codePointCount);
	file.Read(&rd.codePoints[0], rd.codePoints.size() * sizeof(SluggishCodePoint));

	u16 curveTextureWidth;
	u16 curveTextureHeight;
	u32 curveTextureBytes;
	file.Read(&curveTextureWidth, sizeof(curveTextureWidth));
	file.Read(&curveTextureHeight, sizeof(curveTextureHeight));
	file.Read(&curveTextureBytes, sizeof(curveTextureBytes));
	if(curveTextureWidth == 0 || curveTextureHeight == 0 || curveTextureBytes == 0 || curveTextureWidth != TEXTURE_WIDTH)
	{
		FatalError("Invalid curves texture dimensions: %s\n", inputPath);
	}

	// RGBA32F texels, addressed linearly by the shader
	const size_t curveTexTexels = (size_t)curveTextureWidth * (size_t)curveTextureHeight;
	std::vector<f32> curvesData;
	curvesData.resize(curveTexTexels * 4);
	memset(&curvesData[0], 0xCD, curvesData.size() * sizeof(f32)); // @TODO: fix up constant
	file.Read(&curvesData[0], (size_t)curveTextureBytes);

	u16 bandsTextureWidth;
	u16 bandsTextureHeight;
	u32 bandsTextureBytes;
	file.Read(&bandsTextureWidth, sizeof(bandsTextureWidth));
	file.Read(&bandsTextureHeight, sizeof(bandsTextureHeight));
	file.Read(&bandsTextureBytes, sizeof(bandsTextureBytes));
	if(bandsTextureWidth == 0 || bandsTextureHeight == 0 || bandsTextureBytes == 0 || bandsTextureWidth != TEXTURE_WIDTH)
	{
		FatalError("Invalid bands texture dimensions: %s\n", inputPath);
	}

	// RG16UI texels, each read by the shader as one little-endian u32
	const size_t bandsTexTexels = (size_t)bandsTextureWidth * (size_t)bandsTextureHeight;
	std::vector<u32> bandsData;
	bandsData.resize(bandsTexTexels);
	memset(&bandsData[0], 0xAB, bandsData.size() * sizeof(u32)); // @TODO: fix up constant
	file.Read(&bandsData[0], (size_t)bandsTextureBytes);

	PrintInfo("Creating bands buffer...\n");
	rd.bandsBuffer = GPU_CreateStaticBuffer(&bandsData[0], (u32)(bandsData.size() * sizeof(u32)), "bands");

	PrintInfo("Creating curves buffer...\n");
	rd.curvesBuffer = GPU_CreateStaticBuffer(&curvesData[0], (u32)(curvesData.size() * sizeof(f32)), "curves");
}

static SDL_GPUShader* GPU_CreateShader(const ShaderBlob& blob, SDL_GPUShaderStage stage, u32 storageBufferCount, const char* name)
{
	SDL_GPUShaderCreateInfo info = {};
	info.code = blob.code;
	info.code_size = blob.size;
	info.entrypoint = stage == SDL_GPU_SHADERSTAGE_VERTEX ? rd.shaders->vsEntry : rd.shaders->fsEntry;
	info.format = rd.shaders->format;
	info.stage = stage;
	info.num_storage_buffers = storageBufferCount;

	SDL_GPUShader* shader = SDL_CreateGPUShader(sys.device, &info);
	if(shader == NULL)
	{
		FatalError("Failed to create %s shader: %s", name, SDL_GetError());
	}

	return shader;
}

static SDL_GPUGraphicsPipeline* GPU_CreatePipeline(SDL_GPUShader* vs, SDL_GPUShader* fs, const char* name)
{
	// Standard alpha blending
	SDL_GPUColorTargetDescription target = {};
	target.format = SDL_GetGPUSwapchainTextureFormat(sys.device, sys.window);
	target.blend_state.enable_blend = true;
	target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
	target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
	target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
	target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
	target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
	target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

	SDL_GPUGraphicsPipelineCreateInfo info = {};
	info.vertex_shader = vs;
	info.fragment_shader = fs;
	info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
	info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
	info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
	info.target_info.color_target_descriptions = &target;
	info.target_info.num_color_targets = 1;

	SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(sys.device, &info);
	if(pipeline == NULL)
	{
		FatalError("Failed to create %s pipeline: %s", name, SDL_GetError());
	}

	SDL_ReleaseGPUShader(sys.device, vs);
	SDL_ReleaseGPUShader(sys.device, fs);

	return pipeline;
}

static void GPU_SelectShaders()
{
	const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(sys.device);
	for(const ShaderSet& set : shaderSets)
	{
		if(formats & set.format)
		{
			rd.shaders = &set;
			return;
		}
	}

	FatalError("No compatible shader format for GPU driver %s", SDL_GetGPUDeviceDriver(sys.device));
}

static void R_QueueGlyph(u32 codePoint, f32 x, f32 y, f32 w, f32 h)
{
	if(rd.glyphCount == MAX_GLYPHS)
	{
		return;
	}

	const SluggishCodePoint* cp = NULL;
	for(const auto& c : rd.codePoints)
	{
		if(c.codePoint == codePoint)
		{
			cp = &c;
			break;
		}
	}

	if(cp == NULL)
	{
		return;
	}

	GlyphInstance& glyph = rd.glyphs[rd.glyphCount++];
	const f32 dw = (f32)sys.displayWidth;
	const f32 dh = (f32)sys.displayHeight;
	const f32 sx = w / dw;
	const f32 sy = h / dh;
	glyph.scaleBias[0] = sx;
	glyph.scaleBias[1] = sy;
	glyph.scaleBias[2] = 2.0f * (x / dw) - 1.0f + sx;
	glyph.scaleBias[3] = 2.0f * (y / dh) - 1.0f + sy;

	glyph.glyphBandScale[0] = (f32)cp->width;
	glyph.glyphBandScale[1] = (f32)cp->height;
	glyph.glyphBandScale[2] = (f32)cp->width / (f32)cp->bandDimX;
	glyph.glyphBandScale[3] = (f32)cp->height / (f32)cp->bandDimY;

	glyph.bandMaxTexCoords[0] = cp->bandCount - 1;
	glyph.bandMaxTexCoords[1] = cp->bandCount - 1;
	glyph.bandMaxTexCoords[2] = cp->bandsTexCoordX;
	glyph.bandMaxTexCoords[3] = cp->bandsTexCoordY;
}

static void R_UploadGlyphs(SDL_GPUCommandBuffer* cmd)
{
	const u32 bytes = rd.glyphCount * (u32)sizeof(GlyphInstance);

	// Cycling avoids stalling on buffers still used by previous frames
	void* mapped = SDL_MapGPUTransferBuffer(sys.device, rd.glyphTransferBuffer, true);
	memcpy(mapped, rd.glyphs, bytes);
	SDL_UnmapGPUTransferBuffer(sys.device, rd.glyphTransferBuffer);

	SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(cmd);
	SDL_GPUTransferBufferLocation source = { rd.glyphTransferBuffer, 0 };
	SDL_GPUBufferRegion destination = { rd.glyphBuffer, 0, bytes };
	SDL_UploadToGPUBuffer(copyPass, &source, &destination, true);
	SDL_EndGPUCopyPass(copyPass);
}

static void App_Init(const char* fontPath)
{
	GPU_SelectShaders();
	PrintInfo("GPU driver: %s\n", SDL_GetGPUDeviceDriver(sys.device));

	rd.glyphPipeline = GPU_CreatePipeline(
		GPU_CreateShader(rd.shaders->glyphVS, SDL_GPU_SHADERSTAGE_VERTEX, 1, "glyph vertex"),
		GPU_CreateShader(rd.shaders->glyphFS, SDL_GPU_SHADERSTAGE_FRAGMENT, 2, "glyph fragment"),
		"glyph");

	rd.backgroundPipeline = GPU_CreatePipeline(
		GPU_CreateShader(rd.shaders->backgroundVS, SDL_GPU_SHADERSTAGE_VERTEX, 0, "background vertex"),
		GPU_CreateShader(rd.shaders->backgroundFS, SDL_GPU_SHADERSTAGE_FRAGMENT, 0, "background fragment"),
		"background");

	Font_Load(fontPath);

	SDL_GPUBufferCreateInfo bufferInfo = {};
	bufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
	bufferInfo.size = sizeof(rd.glyphs);
	rd.glyphBuffer = SDL_CreateGPUBuffer(sys.device, &bufferInfo);

	SDL_GPUTransferBufferCreateInfo transferInfo = {};
	transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	transferInfo.size = sizeof(rd.glyphs);
	rd.glyphTransferBuffer = SDL_CreateGPUTransferBuffer(sys.device, &transferInfo);

	if(rd.glyphBuffer == NULL || rd.glyphTransferBuffer == NULL)
	{
		FatalError("Failed to create glyph buffers: %s", SDL_GetError());
	}

	rd.zoom = 1.0f;
	rd.zoomOffsetX = 0.0f;
	rd.zoomOffsetY = 0.0f;
}

static void App_Shutdown()
{
	SDL_WaitForGPUIdle(sys.device);
	SDL_ReleaseGPUTransferBuffer(sys.device, rd.glyphTransferBuffer);
	SDL_ReleaseGPUBuffer(sys.device, rd.glyphBuffer);
	SDL_ReleaseGPUBuffer(sys.device, rd.curvesBuffer);
	SDL_ReleaseGPUBuffer(sys.device, rd.bandsBuffer);
	SDL_ReleaseGPUGraphicsPipeline(sys.device, rd.glyphPipeline);
	SDL_ReleaseGPUGraphicsPipeline(sys.device, rd.backgroundPipeline);
}

static void App_TrackFrameTime()
{
	static u64 lastFrame = 0;
	static bool firstFrame = true;
	if(firstFrame)
	{
		firstFrame = false;
		lastFrame = SDL_GetPerformanceCounter();
		return;
	}
	const u64 now = SDL_GetPerformanceCounter();
	const u64 freq = SDL_GetPerformanceFrequency();
	const u64 elapsedUS = (u64)(1000000 * (now - lastFrame) / freq);
	const u32 maxFrameCount = (u32)(sizeof(sys.frameDurationsUS) / sizeof(sys.frameDurationsUS[0]));
	sys.frameDurationsUS[sys.frameCount++] = elapsedUS;
	lastFrame = now;
	if(sys.frameCount == maxFrameCount)
	{
		u64 frameTimeUS = 0;
		for(u32 i = 0; i < sys.frameCount; ++i)
		{
			frameTimeUS += sys.frameDurationsUS[i];
		}
		frameTimeUS /= (u64)sys.frameCount;
		PrintInfo("Frame time: %u us\n", (unsigned int)frameTimeUS);
		sys.frameCount = 0;
	}
}

static void App_Frame()
{
	SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(sys.device);
	if(cmd == NULL)
	{
		FatalError("SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
	}

	SDL_GPUTexture* swapchainTexture = NULL;
	u32 width = 0;
	u32 height = 0;
	if(!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, sys.window, &swapchainTexture, &width, &height))
	{
		FatalError("SDL_WaitAndAcquireGPUSwapchainTexture failed: %s", SDL_GetError());
	}

	if(swapchainTexture == NULL)
	{
		// window is minimized or otherwise not presentable
		SDL_SubmitGPUCommandBuffer(cmd);
		return;
	}

	sys.displayWidth = (int)width;
	sys.displayHeight = (int)height;

	rd.glyphCount = 0;
	if(rd.drawText)
	{
		const f32 top = (f32)sys.displayHeight;
		const f32 s = 300.0f;
		const f32 d = 25.0f;
		f32 y = top - s - d;
		f32 x = d;
		R_QueueGlyph(g_text[0], x, y, s, s); x += d + s;
		R_QueueGlyph(g_text[1], x, y, s, s); x += d + s;
		R_QueueGlyph(g_text[2], x, y, s, s); x = d; y -= d + s;
		R_QueueGlyph(g_text[3], x, y, s, s); x += d + s;
		R_QueueGlyph(g_text[4], x, y, s, s); x += d + s;
		R_QueueGlyph(g_text[5], x, y, s, s);
	}

	if(rd.glyphCount > 0)
	{
		R_UploadGlyphs(cmd);
	}

	SDL_GPUColorTargetInfo colorTarget = {};
	colorTarget.texture = swapchainTexture;
	colorTarget.clear_color = { 0.0f, 0.25f, 0.25f, 1.0f };
	colorTarget.load_op = SDL_GPU_LOADOP_CLEAR;
	colorTarget.store_op = SDL_GPU_STOREOP_STORE;
	SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &colorTarget, 1, NULL);

	// Zoom offsets are bottom-left based, SDL viewports are top-left based
	SDL_GPUViewport viewport = {};
	viewport.w = rd.zoom * (f32)sys.displayWidth;
	viewport.h = rd.zoom * (f32)sys.displayHeight;
	viewport.x = rd.zoomOffsetX;
	viewport.y = (f32)sys.displayHeight - rd.zoomOffsetY - viewport.h;
	viewport.min_depth = 0.0f;
	viewport.max_depth = 1.0f;
	SDL_SetGPUViewport(pass, &viewport);

	SDL_BindGPUGraphicsPipeline(pass, rd.backgroundPipeline);
	SDL_DrawGPUPrimitives(pass, 4, 1, 0, 0);

	if(rd.glyphCount > 0)
	{
		SDL_GPUBuffer* fragmentBuffers[] = { rd.curvesBuffer, rd.bandsBuffer };
		SDL_BindGPUGraphicsPipeline(pass, rd.glyphPipeline);
		SDL_BindGPUVertexStorageBuffers(pass, 0, &rd.glyphBuffer, 1);
		SDL_BindGPUFragmentStorageBuffers(pass, 0, fragmentBuffers, 2);
		SDL_DrawGPUPrimitives(pass, 4, rd.glyphCount, 0, 0);
	}

	SDL_EndGPURenderPass(pass);
	SDL_SubmitGPUCommandBuffer(cmd);

	App_TrackFrameTime();
}

static void Sys_KeyDown(const SDL_KeyboardEvent& event)
{
	switch(event.key)
	{
		case SDLK_ESCAPE:
			sys.quit = true;
			break;

		case SDLK_SPACE:
			rd.zoom = 1.0f;
			rd.zoomOffsetX = 0.0f;
			rd.zoomOffsetY = 0.0f;
			break;

		case SDLK_D:
		case SDLK_Z:
			PrintInfo("Zoom: %g - X: %g - Y: %g\n", rd.zoom, rd.zoomOffsetX, rd.zoomOffsetY);
			break;

		case SDLK_F:
			rd.drawText = !rd.drawText;
			break;

		default:
			break;
	}
}

static void Sys_Motion(const SDL_MouseMotionEvent& event)
{
	// Mouse coordinates are in window points, rendering is in pixels
	const f32 density = SDL_GetWindowPixelDensity(sys.window);

	if(event.state & SDL_BUTTON_LMASK)
	{
		rd.zoomOffsetX += event.xrel * density;
		rd.zoomOffsetY -= event.yrel * density;
	}

	rd.cursorX = (int)(event.x * density);
	rd.cursorY = (int)(event.y * density);
}

static void Sys_Wheel(const SDL_MouseWheelEvent& event, int cx, int cy)
{
	if(event.y == 0.0f)
	{
		return;
	}

	cy = sys.displayHeight - cy;
	const f32 zoomStrength = 1.0f + (1.0f / 32.0f);
	const f32 x = (f32)cx;
	const f32 y = (f32)cy;
	const f32 curX = (x - rd.zoomOffsetX) / rd.zoom;
	const f32 curY = (y - rd.zoomOffsetY) / rd.zoom;

	if(event.y > 0.0f)
	{
		rd.zoom *= zoomStrength;
	}
	else
	{
		rd.zoom /= zoomStrength;
	}
	rd.zoom = Clamp(rd.zoom, 1.0f / 16.0f, 16.0f);

	const f32 x1 = (curX * rd.zoom) + rd.zoomOffsetX;
	const f32 y1 = (curY * rd.zoom) + rd.zoomOffsetY;
	rd.zoomOffsetX += x - x1;
	rd.zoomOffsetY += y - y1;
}

static void Sys_HandleEvent(const SDL_Event& event)
{
	switch(event.type)
	{
		case SDL_EVENT_QUIT:
			sys.quit = true;
			break;

		case SDL_EVENT_KEY_DOWN:
			Sys_KeyDown(event.key);
			break;

		case SDL_EVENT_MOUSE_MOTION:
			Sys_Motion(event.motion);
			break;

		case SDL_EVENT_MOUSE_WHEEL:
			Sys_Wheel(event.wheel, rd.cursorX, rd.cursorY);
			break;

		default:
			break;
	}
}

int main(int argc, char** argv)
{
	if(ShouldPrintHelp(argc, argv))
	{
		printf("Renders up to 6 glyphs of a Sluggish font to a window using the SDL3 GPU API\n");
		printf("\n");
		printf("%s <input%s> [text]\n", GetExecutableFileName(argv[0]), SLUGGISH_EXTENSION_NAME);
		return 1337;
	}

	strcpy(g_text, "@#?{B~");
	if(argc >= 3 && argv[2][0] != '\0')
	{
		strncpy(g_text, argv[2], sizeof(g_text) - 1);
	}

	if(!SDL_Init(SDL_INIT_VIDEO))
	{
		FatalError("SDL_Init failed: %s", SDL_GetError());
	}

	SDL_GPUShaderFormat formats = 0;
	for(const ShaderSet& set : shaderSets)
	{
		formats |= set.format;
	}

#if defined(NDEBUG)
	const bool debugMode = false;
#else
	const bool debugMode = true;
#endif
	sys.device = SDL_CreateGPUDevice(formats, debugMode, NULL);
	if(sys.device == NULL)
	{
		FatalError("SDL_CreateGPUDevice failed: %s", SDL_GetError());
	}

	sys.window = SDL_CreateWindow("Sluggish", 1024, 768, 0);
	if(sys.window == NULL)
	{
		FatalError("SDL_CreateWindow failed: %s", SDL_GetError());
	}

	if(!SDL_ClaimWindowForGPUDevice(sys.device, sys.window))
	{
		FatalError("SDL_ClaimWindowForGPUDevice failed: %s", SDL_GetError());
	}

	// Uncapped frame rate without tearing when available, for meaningful frame times
	if(SDL_WindowSupportsGPUPresentMode(sys.device, sys.window, SDL_GPU_PRESENTMODE_MAILBOX))
	{
		SDL_SetGPUSwapchainParameters(sys.device, sys.window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_MAILBOX);
	}

	SDL_GetWindowSizeInPixels(sys.window, &sys.displayWidth, &sys.displayHeight);

	App_Init(argv[1]);

	while(!sys.quit)
	{
		SDL_Event event;
		while(SDL_PollEvent(&event))
		{
			Sys_HandleEvent(event);
		}

		App_Frame();
	}

	App_Shutdown();
	SDL_ReleaseWindowFromGPUDevice(sys.device, sys.window);
	SDL_DestroyWindow(sys.window);
	SDL_DestroyGPUDevice(sys.device);
	SDL_Quit();

	return 0;
}
