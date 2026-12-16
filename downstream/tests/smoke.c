#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #condition, SDL_GetError()); \
        goto cleanup; \
    } \
} while (0)

static bool SDLCALL rumble(void *userdata, Uint16 low, Uint16 high)
{
    int *events = userdata;
    if (low == 123 && high == 456) ++*events;
    return true;
}

static int SDLCALL worker(void *userdata)
{
    SDL_AtomicInt *completed = userdata;
    SDL_SetAtomicInt(completed, 1);
    return 0;
}

static bool gamepad(void)
{
    bool ok = false;
    SDL_Gamepad *pad = NULL;
    int rumble_events = 0;
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.name = "Blit qualification controller";
    desc.nbuttons = 1;
    desc.button_mask = 1u << SDL_GAMEPAD_BUTTON_SOUTH;
    desc.naxes = 1;
    desc.axis_mask = 1u << SDL_GAMEPAD_AXIS_LEFTX;
    desc.Rumble = rumble;
    desc.userdata = &rumble_events;

    SDL_Event event;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    CHECK(id && SDL_IsGamepad(id));
    bool added = false;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_GAMEPAD_ADDED && event.gdevice.which == id) added = true;
    }
    CHECK(added);
    pad = SDL_OpenGamepad(id);
    CHECK(pad);
    SDL_Joystick *joystick = SDL_GetGamepadJoystick(pad);
    CHECK(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true));
    CHECK(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 16000));
    SDL_UpdateGamepads();
    CHECK(SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH));
    CHECK(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) == 16000);
    CHECK(SDL_RumbleGamepad(pad, 123, 456, 100));
    CHECK(rumble_events == 1);
    CHECK(SDL_DetachVirtualJoystick(id));
    bool removed = false;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_GAMEPAD_REMOVED && event.gdevice.which == id) removed = true;
    }
    id = 0;
    CHECK(removed);
    ok = true;
cleanup:
    if (pad) SDL_CloseGamepad(pad);
    if (id) SDL_DetachVirtualJoystick(id);
    return ok;
}

static bool memory_stream(void)
{
    bool ok = false;
    SDL_IOStream *stream = SDL_IOFromDynamicMem();
    Uint8 byte = 0;
    CHECK(stream);
    CHECK(SDL_GetIOSize(stream) == 0 && SDL_SeekIO(stream, 0, SDL_IO_SEEK_SET) == 0);
    CHECK(SDL_ReadIO(stream, &byte, 1) == 0 && SDL_GetIOStatus(stream) == SDL_IO_STATUS_EOF);
    CHECK(SDL_WriteIO(stream, "Blit", 4) == 4);
    CHECK(SDL_SeekIO(stream, SDL_MAX_SINT64, SDL_IO_SEEK_CUR) == 4);
    CHECK(SDL_SeekIO(stream, SDL_MIN_SINT64, SDL_IO_SEEK_END) == 0);
    CHECK(SDL_ReadIO(stream, &byte, 1) == 1 && byte == 'B');
    ok = true;
cleanup:
    if (stream && !SDL_CloseIO(stream)) ok = false;
    return ok;
}

static bool window_and_input(bool desktop)
{
    bool ok = false;
    SDL_Window *window = SDL_CreateWindow("Blit SDL qualification", 320, 240,
                                         SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    CHECK(window);
    int w, h;
    CHECK(SDL_GetWindowSize(window, &w, &h) && w == 320 && h == 240);
    CHECK(SDL_GetWindowSizeInPixels(window, &w, &h) && w > 0 && h > 0);
    CHECK(SDL_GetWindowDisplayScale(window) > 0);
    SDL_DisplayID display = SDL_GetDisplayForWindow(window);
    SDL_Rect bounds;
    CHECK(display && SDL_GetDisplayBounds(display, &bounds) && bounds.w > 0);
    if (desktop) {
        CHECK(SDL_ShowWindow(window));
        CHECK(SDL_SetWindowFullscreen(window, true) && SDL_SyncWindow(window));
        CHECK(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN);
        CHECK(SDL_SetWindowFullscreen(window, false) && SDL_SyncWindow(window));
        CHECK(SDL_SetClipboardText("Blit SDL qualification"));
        char *clipboard = SDL_GetClipboardText();
        bool matches = clipboard && !strcmp(clipboard, "Blit SDL qualification");
        SDL_free(clipboard);
        CHECK(matches);
    }

    // Check event delivery independently of a desktop or physical input devices.
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    SDL_Event event = {0};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.windowID = SDL_GetWindowID(window);
    event.key.scancode = SDL_SCANCODE_A;
    CHECK(SDL_PushEvent(&event));
    SDL_zero(event);
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.windowID = SDL_GetWindowID(window);
    event.motion.x = 20;
    CHECK(SDL_PushEvent(&event));
    bool key = false, mouse = false;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_A) key = true;
        if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.x == 20) mouse = true;
    }
    CHECK(key && mouse);
    SDL_AtomicInt completed = {0};
    SDL_Thread *thread = SDL_CreateThread(worker, "Blit SDL worker", &completed);
    CHECK(thread);
    SDL_WaitThread(thread, NULL);
    CHECK(SDL_GetAtomicInt(&completed) == 1);
    CHECK(!SDL_SetWindowSize(NULL, 1, 1));
    CHECK(*SDL_GetError());
    ok = true;
cleanup:
    if (window) SDL_DestroyWindow(window);
    return ok;
}

static int gpu_cycle(const char *driver, bool probe)
{
    int result = 1;
    SDL_GPUDevice *gpu = NULL;
    SDL_Window *window = NULL;
    SDL_GPUTexture *target = NULL;
    SDL_GPUTransferBuffer *download = NULL;
    SDL_GPUFence *fence = NULL;
    SDL_GPUCommandBuffer *commands = NULL;
    SDL_GPUTexture *swapchain = NULL;
    bool claimed = false;
    SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL |
                                  SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_METALLIB;
    Uint64 start = SDL_GetTicksNS();
    gpu = SDL_CreateGPUDevice(formats, false, driver);
    Uint64 created = SDL_GetTicksNS();
    if (probe) {
        if (gpu) {
            printf("GPU available: %s\n", SDL_GetGPUDeviceDriver(gpu));
            SDL_DestroyGPUDevice(gpu);
            return 0;
        }
        fprintf(stderr, "GPU unavailable: %s\n", SDL_GetError());
        return 77;
    }
    CHECK(gpu);
    CHECK(strcmp(SDL_GetGPUDeviceDriver(gpu), driver) == 0);
    window = SDL_CreateWindow("Blit SDL GPU qualification", 64, 64, 0);
    CHECK(window && SDL_ClaimWindowForGPUDevice(gpu, window));
    claimed = true;
    SDL_GPUTextureCreateInfo texture_info = {
        .type = SDL_GPU_TEXTURETYPE_2D, .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
        .usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, .width = 8, .height = 8,
        .layer_count_or_depth = 1, .num_levels = 1
    };
    target = SDL_CreateGPUTexture(gpu, &texture_info);
    SDL_GPUTransferBufferCreateInfo transfer_info = {
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, .size = 8 * 8 * 4
    };
    download = SDL_CreateGPUTransferBuffer(gpu, &transfer_info);
    CHECK(target && download);
    commands = SDL_AcquireGPUCommandBuffer(gpu);
    CHECK(commands);
    CHECK(SDL_WaitAndAcquireGPUSwapchainTexture(commands, window, &swapchain, NULL, NULL));
    CHECK(swapchain);
    SDL_GPUColorTargetInfo color = {
        .texture = target, .clear_color = {1, 0, 0, 1},
        .load_op = SDL_GPU_LOADOP_CLEAR, .store_op = SDL_GPU_STOREOP_STORE
    };
    SDL_GPURenderPass *render = SDL_BeginGPURenderPass(commands, &color, 1, NULL);
    CHECK(render);
    SDL_EndGPURenderPass(render);
    color.texture = swapchain;
    render = SDL_BeginGPURenderPass(commands, &color, 1, NULL);
    CHECK(render);
    SDL_EndGPURenderPass(render);
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
    CHECK(copy);
    SDL_GPUTextureRegion source = {.texture = target, .w = 8, .h = 8, .d = 1};
    SDL_GPUTextureTransferInfo destination = {.transfer_buffer = download};
    SDL_DownloadFromGPUTexture(copy, &source, &destination);
    SDL_EndGPUCopyPass(copy);
    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
    commands = NULL;
    CHECK(fence && SDL_WaitForGPUFences(gpu, true, &fence, 1));
    const Uint8 *pixels = SDL_MapGPUTransferBuffer(gpu, download, false);
    CHECK(pixels);
    bool red = true;
    for (size_t pixel = 0; pixel < 8 * 8 * 4; pixel += 4) {
        if (pixels[pixel] != 255 || pixels[pixel + 1] || pixels[pixel + 2] ||
            pixels[pixel + 3] != 255) red = false;
    }
    SDL_UnmapGPUTransferBuffer(gpu, download);
    CHECK(red);
    result = 0;
cleanup:
    if (commands) {
        // A command buffer with an acquired swapchain texture must be submitted.
        if (swapchain) SDL_SubmitGPUCommandBuffer(commands);
        else SDL_CancelGPUCommandBuffer(commands);
    }
    if (fence) SDL_ReleaseGPUFence(gpu, fence);
    if (download) SDL_ReleaseGPUTransferBuffer(gpu, download);
    if (target) SDL_ReleaseGPUTexture(gpu, target);
    if (claimed) SDL_ReleaseWindowFromGPUDevice(gpu, window);
    if (window) SDL_DestroyWindow(window);
    Uint64 destroying = SDL_GetTicksNS();
    if (gpu) SDL_DestroyGPUDevice(gpu);
    Uint64 destroyed = SDL_GetTicksNS();
    if (!result) printf("gpu_ns,%llu,%llu,%llu\n", (unsigned long long)(created - start),
                        (unsigned long long)(destroying - created),
                        (unsigned long long)(destroyed - destroying));
    return result;
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3) return 2;
    bool basic = !strcmp(argv[1], "basic") || !strcmp(argv[1], "desktop");
    bool probe = !strcmp(argv[1], "probe");
    if (!basic && (argc != 3 || (!probe && strcmp(argv[1], "gpu")))) return 2;

    SDL_SetMainReady();
    for (int cycle = 0; cycle < (probe ? 1 : 4); ++cycle) {
        Uint32 flags = SDL_INIT_VIDEO | (basic ? SDL_INIT_GAMEPAD : 0);
        if (!SDL_Init(flags)) {
            fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
            return 1;
        }
        int result = basic ? !(window_and_input(!strcmp(argv[1], "desktop")) && gamepad() && memory_stream()) :
                             gpu_cycle(argv[2], probe);
        SDL_Quit();
        if (result) return result;
    }
    return 0;
}
