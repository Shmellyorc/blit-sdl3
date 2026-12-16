#include <SDL3/SDL.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "cube.vert.spv.h"
#include "cube.frag.spv.h"
#include "cube.vert.dxil.h"
#include "cube.frag.dxil.h"
#include "cube.vert.msl.h"
#include "cube.frag.msl.h"
#include "overlay.vert.spv.h"
#include "overlay.frag.spv.h"
#include "overlay.vert.dxil.h"
#include "overlay.frag.dxil.h"
#include "overlay.vert.msl.h"
#include "overlay.frag.msl.h"

enum { SIDE = 64, ROW_BYTES = SIDE * 4, PIXEL_BYTES = ROW_BYTES * SIDE, WORDS = 8, SEED_OFFSET = 512 };

typedef struct {
    float position[3], color[3];
} Vertex;

static const Vertex vertices[] = {
    {{-.5f,  .5f, .6f}, {1, 0, 0}}, {{ .5f,  .5f, .6f}, {1, 0, 0}},
    {{ .5f, -.5f, .6f}, {1, 0, 0}}, {{-.5f, -.5f, .6f}, {1, 0, 0}},
    {{-.5f,  .5f, .3f}, {0, 1, 0}}, {{1.5f,  .5f, .3f}, {0, 1, 0}},
    {{-.5f,-1.5f, .3f}, {0, 1, 0}},
    {{-.5f,  .5f, .8f}, {0, 0, 1}}, {{1.5f,  .5f, .8f}, {0, 0, 1}},
    {{-.5f,-1.5f, .8f}, {0, 0, 1}},
    {{-.5f,  .5f, .1f}, {0, 0, .25f}}, {{1.5f,  .5f, .1f}, {0, 0, .25f}},
    {{-.5f,-1.5f, .1f}, {0, 0, .25f}},
};

static const Uint16 indices[] = {0, 1, 2, 0, 2, 3};

typedef struct {
    SDL_GPUDevice *device;
    SDL_Window *window;
    bool claimed;
    SDL_GPUTexture *seed, *color, *resolved, *depth, *swapchain;
    SDL_GPUBuffer *vertices, *indices, *storage;
    SDL_GPUTransferBuffer *upload, *download;
    SDL_GPUShader *mesh_vertex, *mesh_fragment, *overlay_vertex, *overlay_fragment;
    SDL_GPUGraphicsPipeline *seed_depth, *check_depth, *instances, *blend, *copy;
    SDL_GPUComputePipeline *compute;
    SDL_GPUSampler *linear, *nearest;
    SDL_GPUCommandBuffer *commands;
    SDL_GPUFence *fence;
} Resources;

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s failed: %s\n", __func__, __LINE__, #condition, SDL_GetError()); \
        return false; \
    } \
} while (0)

static SDL_GPUShader *graphics_shader(SDL_GPUDevice *device, SDL_GPUShaderFormat format, bool vertex, bool overlay)
{
    SDL_GPUShaderCreateInfo info = {
        .format = format,
        .stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT,
        .num_uniform_buffers = vertex && !overlay ? 1 : 0,
        .num_samplers = !vertex && overlay ? 1 : 0,
    };
#define SHADER_BYTES(suffix) \
    info.code = overlay ? (vertex ? overlay_vert_##suffix : overlay_frag_##suffix) : \
                          (vertex ? cube_vert_##suffix : cube_frag_##suffix); \
    info.code_size = overlay ? (vertex ? sizeof overlay_vert_##suffix : sizeof overlay_frag_##suffix) : \
                              (vertex ? sizeof cube_vert_##suffix : sizeof cube_frag_##suffix)
    if (format == SDL_GPU_SHADERFORMAT_DXIL) {
        SHADER_BYTES(dxil);
    } else if (format == SDL_GPU_SHADERFORMAT_MSL) {
        SHADER_BYTES(msl);
    } else {
        SHADER_BYTES(spv);
    }
#undef SHADER_BYTES
    return SDL_CreateGPUShader(device, &info);
}

static SDL_GPUComputePipeline *compute_pipeline(SDL_GPUDevice *device, SDL_GPUShaderFormat format, const char *path)
{
    size_t length;
    void *code = SDL_LoadFile(path, &length);
    if (!code) {
        return NULL;
    }
    SDL_GPUComputePipelineCreateInfo info = {
        .code = code, .code_size = length, .format = format,
        .entrypoint = format == SDL_GPU_SHADERFORMAT_MSL ? "main0" : "main",
        .num_readwrite_storage_buffers = 1,
        .threadcount_x = 1, .threadcount_y = 1, .threadcount_z = 1,
    };
    SDL_GPUComputePipeline *pipeline = SDL_CreateGPUComputePipeline(device, &info);
    SDL_free(code);
    return pipeline;
}

static SDL_GPUTexture *texture(SDL_GPUDevice *device, SDL_GPUTextureFormat format,
                               SDL_GPUTextureUsageFlags usage, Uint32 side)
{
    SDL_GPUTextureCreateInfo info = {
        .type = SDL_GPU_TEXTURETYPE_2D, .format = format, .usage = usage,
        .width = side, .height = side, .layer_count_or_depth = 1, .num_levels = 1,
    };
    return SDL_CreateGPUTexture(device, &info);
}

static bool create_resources(Resources *r, SDL_GPUShaderFormat format, const char *shader_path)
{
    SDL_GPUDevice *device = r->device;
    const SDL_GPUTextureFormat rgba = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    const SDL_GPUTextureUsageFlags color_usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    const SDL_GPUTextureUsageFlags depth_usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    SDL_GPUTextureFormat depth = SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
    if (!SDL_GPUTextureSupportsFormat(device, depth, SDL_GPU_TEXTURETYPE_2D, depth_usage)) {
        depth = SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
    }
    r->seed = texture(device, rgba, SDL_GPU_TEXTUREUSAGE_SAMPLER, 2);
    r->color = texture(device, rgba, color_usage, SIDE);
    r->resolved = texture(device, rgba, color_usage, SIDE);
    r->depth = texture(device, depth, depth_usage, SIDE);
    CHECK(r->seed && r->color && r->resolved && r->depth);
    r->vertices = SDL_CreateGPUBuffer(device, &(SDL_GPUBufferCreateInfo){
        .usage = SDL_GPU_BUFFERUSAGE_VERTEX, .size = sizeof vertices,
    });
    r->indices = SDL_CreateGPUBuffer(device, &(SDL_GPUBufferCreateInfo){
        .usage = SDL_GPU_BUFFERUSAGE_INDEX, .size = sizeof indices,
    });
    r->storage = SDL_CreateGPUBuffer(device, &(SDL_GPUBufferCreateInfo){
        .usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE, .size = WORDS * sizeof(Uint32),
    });
    r->upload = SDL_CreateGPUTransferBuffer(device, &(SDL_GPUTransferBufferCreateInfo){
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = SEED_OFFSET + 2 * ROW_BYTES,
    });
    r->download = SDL_CreateGPUTransferBuffer(device, &(SDL_GPUTransferBufferCreateInfo){
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, .size = PIXEL_BYTES + WORDS * sizeof(Uint32),
    });
    CHECK(r->vertices && r->indices && r->storage && r->upload && r->download);
    r->mesh_vertex = graphics_shader(device, format, true, false);
    r->mesh_fragment = graphics_shader(device, format, false, false);
    r->overlay_vertex = graphics_shader(device, format, true, true);
    r->overlay_fragment = graphics_shader(device, format, false, true);
    r->compute = compute_pipeline(device, format, shader_path);
    CHECK(r->mesh_vertex && r->mesh_fragment && r->overlay_vertex && r->overlay_fragment && r->compute);

    SDL_GPUColorTargetDescription color = {.format = rgba};
    SDL_GPUVertexBufferDescription buffer = {.pitch = sizeof(Vertex)};
    SDL_GPUVertexAttribute attrs[] = {
        {.location = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, .offset = offsetof(Vertex, position)},
        {.location = 1, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, .offset = offsetof(Vertex, color)},
    };
    SDL_GPUStencilOpState write = {
        .fail_op = SDL_GPU_STENCILOP_KEEP, .pass_op = SDL_GPU_STENCILOP_REPLACE,
        .depth_fail_op = SDL_GPU_STENCILOP_KEEP, .compare_op = SDL_GPU_COMPAREOP_ALWAYS,
    };
    SDL_GPUGraphicsPipelineCreateInfo mesh = {
        .vertex_shader = r->mesh_vertex, .fragment_shader = r->mesh_fragment,
        .vertex_input_state = {&buffer, 1, attrs, SDL_arraysize(attrs)},
        .primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
        .rasterizer_state = {.enable_depth_clip = true},
        .depth_stencil_state = {
            .compare_op = SDL_GPU_COMPAREOP_LESS, .back_stencil_state = write, .front_stencil_state = write,
            .compare_mask = 0xff, .write_mask = 0xff, .enable_depth_test = true,
            .enable_depth_write = true, .enable_stencil_test = true,
        },
        .target_info = {.color_target_descriptions = &color, .num_color_targets = 1,
                        .depth_stencil_format = depth, .has_depth_stencil_target = true},
    };
    r->seed_depth = SDL_CreateGPUGraphicsPipeline(device, &mesh);
    write.compare_op = SDL_GPU_COMPAREOP_EQUAL;
    write.pass_op = SDL_GPU_STENCILOP_KEEP;
    mesh.depth_stencil_state.front_stencil_state = mesh.depth_stencil_state.back_stencil_state = write;
    r->check_depth = SDL_CreateGPUGraphicsPipeline(device, &mesh);
    color.blend_state = (SDL_GPUColorTargetBlendState){
        .src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE, .dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
        .color_blend_op = SDL_GPU_BLENDOP_ADD, .src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
        .dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO, .alpha_blend_op = SDL_GPU_BLENDOP_ADD,
        .enable_blend = true,
    };
    mesh.target_info.has_depth_stencil_target = false;
    mesh.depth_stencil_state = (SDL_GPUDepthStencilState){0};
    r->instances = SDL_CreateGPUGraphicsPipeline(device, &mesh);
    SDL_GPUGraphicsPipelineCreateInfo overlay = {
        .vertex_shader = r->overlay_vertex, .fragment_shader = r->overlay_fragment,
        .primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
        .rasterizer_state = {.enable_depth_clip = true},
        .target_info = {.color_target_descriptions = &color, .num_color_targets = 1},
    };
    color.blend_state = (SDL_GPUColorTargetBlendState){0};
    r->copy = SDL_CreateGPUGraphicsPipeline(device, &overlay);
    color.blend_state = (SDL_GPUColorTargetBlendState){
        .src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA,
        .dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
        .color_blend_op = SDL_GPU_BLENDOP_ADD, .src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
        .dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
        .alpha_blend_op = SDL_GPU_BLENDOP_ADD, .enable_blend = true,
    };
    r->blend = SDL_CreateGPUGraphicsPipeline(device, &overlay);
    SDL_GPUSamplerCreateInfo sampler = {
        .min_filter = SDL_GPU_FILTER_LINEAR, .mag_filter = SDL_GPU_FILTER_LINEAR,
        .mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,
        .address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
        .address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
        .address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE,
    };
    r->linear = SDL_CreateGPUSampler(device, &sampler);
    sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_NEAREST;
    r->nearest = SDL_CreateGPUSampler(device, &sampler);
    CHECK(r->seed_depth && r->check_depth && r->instances && r->copy && r->blend && r->linear && r->nearest);
    return true;
}

static bool upload_and_compute(Resources *r)
{
    Uint8 *mapped = SDL_MapGPUTransferBuffer(r->device, r->upload, false);
    CHECK(mapped);
    const Uint8 seed[] = {0, 0, 255, 128, 255, 255, 255, 128};
    SDL_memcpy(mapped, vertices, sizeof vertices);
    SDL_memcpy(mapped + sizeof vertices, indices, sizeof indices);
    SDL_memcpy(mapped + SEED_OFFSET, seed, sizeof seed);
    SDL_memcpy(mapped + SEED_OFFSET + ROW_BYTES, seed, sizeof seed);
    SDL_UnmapGPUTransferBuffer(r->device, r->upload);

    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(r->commands);
    CHECK(copy);
    SDL_UploadToGPUBuffer(copy, &(SDL_GPUTransferBufferLocation){r->upload, 0},
                         &(SDL_GPUBufferRegion){r->vertices, 0, sizeof vertices}, false);
    SDL_UploadToGPUBuffer(copy, &(SDL_GPUTransferBufferLocation){r->upload, sizeof vertices},
                         &(SDL_GPUBufferRegion){r->indices, 0, sizeof indices}, false);
    SDL_UploadToGPUTexture(copy, &(SDL_GPUTextureTransferInfo){r->upload, SEED_OFFSET, SIDE, 2},
                          &(SDL_GPUTextureRegion){.texture = r->seed, .w = 2, .h = 2, .d = 1}, false);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(r->commands, NULL, 0,
        &(SDL_GPUStorageBufferReadWriteBinding){.buffer = r->storage}, 1);
    CHECK(pass);
    SDL_BindGPUComputePipeline(pass, r->compute);
    SDL_DispatchGPUCompute(pass, WORDS, 1, 1);
    SDL_EndGPUComputePass(pass);
    return true;
}

static bool render_scene(Resources *r)
{
    SDL_GPUColorTargetInfo color = {
        .texture = r->color, .load_op = SDL_GPU_LOADOP_CLEAR, .store_op = SDL_GPU_STOREOP_STORE,
    };
    SDL_GPUDepthStencilTargetInfo depth = {
        .texture = r->depth, .clear_depth = 1, .load_op = SDL_GPU_LOADOP_CLEAR,
        .stencil_load_op = SDL_GPU_LOADOP_CLEAR,
        .store_op = SDL_GPU_STOREOP_DONT_CARE, .stencil_store_op = SDL_GPU_STOREOP_DONT_CARE,
    };
    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(r->commands, &color, 1, &depth);
    CHECK(pass);
    float transform[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    SDL_PushGPUVertexUniformData(r->commands, 0, transform, sizeof transform);
    SDL_BindGPUGraphicsPipeline(pass, r->seed_depth);
    SDL_BindGPUVertexBuffers(pass, 0, &(SDL_GPUBufferBinding){r->vertices, 0}, 1);
    SDL_BindGPUIndexBuffer(pass, &(SDL_GPUBufferBinding){r->indices, 0}, SDL_GPU_INDEXELEMENTSIZE_16BIT);
    SDL_SetGPUStencilReference(pass, 1);
    SDL_DrawGPUIndexedPrimitives(pass, SDL_arraysize(indices), 1, 0, 0, 0);

    SDL_BindGPUGraphicsPipeline(pass, r->check_depth);
    SDL_SetGPUScissor(pass, &(SDL_Rect){0, 0, SIDE / 2, SIDE});
    SDL_DrawGPUPrimitives(pass, 3, 2, 4, 0);
    SDL_DrawGPUPrimitives(pass, 3, 1, 7, 0);
    SDL_SetGPUScissor(pass, &(SDL_Rect){SIDE / 2, 0, SIDE / 2, SIDE});
    SDL_SetGPUStencilReference(pass, 2);
    transform[14] = -.7f;
    SDL_PushGPUVertexUniformData(r->commands, 0, transform, sizeof transform);
    SDL_DrawGPUPrimitives(pass, 3, 1, 7, 0);
    SDL_EndGPURenderPass(pass);

    color.load_op = SDL_GPU_LOADOP_LOAD;
    pass = SDL_BeginGPURenderPass(r->commands, &color, 1, NULL);
    CHECK(pass);
    SDL_BindGPUGraphicsPipeline(pass, r->instances);
    SDL_BindGPUVertexBuffers(pass, 0, &(SDL_GPUBufferBinding){r->vertices, 0}, 1);
    transform[14] = 0;
    SDL_PushGPUVertexUniformData(r->commands, 0, transform, sizeof transform);
    SDL_SetGPUScissor(pass, &(SDL_Rect){SIDE - 8, 0, 8, 8});
    SDL_DrawGPUPrimitives(pass, 3, 2, 10, 0);

    SDL_BindGPUGraphicsPipeline(pass, r->blend);
    SDL_SetGPUScissor(pass, &(SDL_Rect){0, SIDE / 2, SIDE, SIDE / 2});
    SDL_BindGPUFragmentSamplers(pass, 0, &(SDL_GPUTextureSamplerBinding){r->seed, r->linear}, 1);
    SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
    SDL_EndGPURenderPass(pass);

    color.texture = r->resolved;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    pass = SDL_BeginGPURenderPass(r->commands, &color, 1, NULL);
    CHECK(pass);
    SDL_BindGPUGraphicsPipeline(pass, r->copy);
    SDL_BindGPUFragmentSamplers(pass, 0, &(SDL_GPUTextureSamplerBinding){r->color, r->nearest}, 1);
    SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    return true;
}

static bool pixel(const Uint8 *pixels, int x, int y, int red, int green, int blue)
{
    const Uint8 *actual = pixels + (y * SIDE + x) * 4;
    if (SDL_abs(actual[0] - red) <= 2 && SDL_abs(actual[1] - green) <= 2 &&
        SDL_abs(actual[2] - blue) <= 2 && actual[3] == 255) {
        return true;
    }
    return SDL_SetError("pixel %d,%d is %u,%u,%u,%u, expected %d,%d,%d,255", x, y,
                        actual[0], actual[1], actual[2], actual[3], red, green, blue);
}

static bool submit_and_verify(Resources *r)
{
    Uint32 width, height;
    CHECK(SDL_WaitAndAcquireGPUSwapchainTexture(r->commands, r->window, &r->swapchain, &width, &height));
    CHECK(r->swapchain && width && height);
    SDL_BlitGPUTexture(r->commands, &(SDL_GPUBlitInfo){
        .source = {.texture = r->resolved, .w = SIDE, .h = SIDE},
        .destination = {.texture = r->swapchain, .w = width, .h = height},
        .load_op = SDL_GPU_LOADOP_DONT_CARE, .filter = SDL_GPU_FILTER_NEAREST,
    });
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(r->commands);
    CHECK(copy);
    SDL_DownloadFromGPUTexture(copy, &(SDL_GPUTextureRegion){.texture = r->resolved, .w = SIDE, .h = SIDE, .d = 1},
                              &(SDL_GPUTextureTransferInfo){.transfer_buffer = r->download});
    SDL_DownloadFromGPUBuffer(copy, &(SDL_GPUBufferRegion){r->storage, 0, WORDS * sizeof(Uint32)},
                             &(SDL_GPUTransferBufferLocation){r->download, PIXEL_BYTES});
    SDL_EndGPUCopyPass(copy);

    r->fence = SDL_SubmitGPUCommandBufferAndAcquireFence(r->commands);
    r->commands = NULL;
    CHECK(r->fence && SDL_WaitForGPUFences(r->device, true, &r->fence, 1));
    const Uint8 *mapped = SDL_MapGPUTransferBuffer(r->device, r->download, false);
    CHECK(mapped);
    // The left passes depth and stencil above the scissor, while the right rejects stencil.
    // Below the scissor, check clamped blue, a filtered center texel, and clamped white.
    bool correct = pixel(mapped, 8, 8, 0, 255, 0) && pixel(mapped, 56, 8, 255, 0, 0) &&
                   pixel(mapped, 60, 4, 255, 0, 128) &&
                   pixel(mapped, 8, 56, 0, 127, 128) && pixel(mapped, 31, 56, 62, 189, 128) &&
                   pixel(mapped, 56, 56, 255, 128, 128);
    for (Uint32 i = 0; correct && i < WORDS; ++i) {
        Uint32 word;
        SDL_memcpy(&word, mapped + PIXEL_BYTES + i * sizeof word, sizeof word);
        if (word != 9 + i * 7) {
            correct = SDL_SetError("storage word %u is %u, expected %u", i, word, 9 + i * 7);
        }
    }
    SDL_UnmapGPUTransferBuffer(r->device, r->download);
    CHECK(correct);
    return true;
}

static void release(Resources *r)
{
    SDL_GPUDevice *device = r->device;
    if (r->commands) {
        if (r->swapchain) {
            SDL_SubmitGPUCommandBuffer(r->commands);
        } else {
            SDL_CancelGPUCommandBuffer(r->commands);
        }
    }
#define RELEASE(call, item) do { if (r->item) call(device, r->item); } while (0)
    RELEASE(SDL_ReleaseGPUFence, fence);
    RELEASE(SDL_ReleaseGPUGraphicsPipeline, seed_depth);
    RELEASE(SDL_ReleaseGPUGraphicsPipeline, check_depth);
    RELEASE(SDL_ReleaseGPUGraphicsPipeline, instances);
    RELEASE(SDL_ReleaseGPUGraphicsPipeline, blend);
    RELEASE(SDL_ReleaseGPUGraphicsPipeline, copy);
    RELEASE(SDL_ReleaseGPUComputePipeline, compute);
    RELEASE(SDL_ReleaseGPUShader, mesh_vertex);
    RELEASE(SDL_ReleaseGPUShader, mesh_fragment);
    RELEASE(SDL_ReleaseGPUShader, overlay_vertex);
    RELEASE(SDL_ReleaseGPUShader, overlay_fragment);
    RELEASE(SDL_ReleaseGPUSampler, linear);
    RELEASE(SDL_ReleaseGPUSampler, nearest);
    RELEASE(SDL_ReleaseGPUBuffer, vertices);
    RELEASE(SDL_ReleaseGPUBuffer, indices);
    RELEASE(SDL_ReleaseGPUBuffer, storage);
    RELEASE(SDL_ReleaseGPUTransferBuffer, upload);
    RELEASE(SDL_ReleaseGPUTransferBuffer, download);
    RELEASE(SDL_ReleaseGPUTexture, color);
    RELEASE(SDL_ReleaseGPUTexture, resolved);
    RELEASE(SDL_ReleaseGPUTexture, depth);
    RELEASE(SDL_ReleaseGPUTexture, seed);
#undef RELEASE
    if (r->claimed) {
        SDL_ReleaseWindowFromGPUDevice(device, r->window);
    }
    if (r->window) {
        SDL_DestroyWindow(r->window);
    }
    SDL_DestroyGPUDevice(device);
}

static bool cycle(Resources *r, const char *driver, SDL_GPUShaderFormat format, const char *shader_path)
{
    r->device = SDL_CreateGPUDevice(format, false, driver);
    CHECK(r->device && SDL_strcmp(SDL_GetGPUDeviceDriver(r->device), driver) == 0);
    r->window = SDL_CreateWindow("SDL GPU qualification", SIDE, SIDE, 0);
    CHECK(r->window && SDL_ClaimWindowForGPUDevice(r->device, r->window));
    r->claimed = true;
    CHECK(create_resources(r, format, shader_path));
    r->commands = SDL_AcquireGPUCommandBuffer(r->device);
    CHECK(r->commands);
    return upload_and_compute(r) && render_scene(r) && submit_and_verify(r);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s vulkan|direct3d12|metal compute-shader\n", argv[0]);
        return 2;
    }
    const char *driver = argv[1];
    SDL_GPUShaderFormat format = SDL_strcmp(driver, "vulkan") == 0 ? SDL_GPU_SHADERFORMAT_SPIRV :
        SDL_strcmp(driver, "direct3d12") == 0 ? SDL_GPU_SHADERFORMAT_DXIL :
        SDL_strcmp(driver, "metal") == 0 ? SDL_GPU_SHADERFORMAT_MSL : SDL_GPU_SHADERFORMAT_INVALID;
    if (!format || !SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "could not initialize video for %s: %s\n", driver, SDL_GetError());
        return 1;
    }
    if (!SDL_GPUSupportsShaderFormats(format, driver)) {
        fprintf(stderr, "%s adapter unavailable: %s\n", driver, SDL_GetError());
        SDL_Quit();
        return 77;
    }
#if defined(__aarch64__) || defined(_M_ARM64)
    const char *arch = "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    const char *arch = "x86_64";
#else
    const char *arch = "other";
#endif
    for (int i = 0; i < 3; ++i) {
        Resources resources = {0};
        bool ok = cycle(&resources, driver, format, argv[2]);
        if (resources.device) {
            release(&resources);
        }
        if (!ok) {
            SDL_Quit();
            return 1;
        }
        printf("backend=%s architecture=%s cycle=%d readback=passed presentation=passed\n", driver, arch, i + 1);
    }
    SDL_Quit();
    return 0;
}
