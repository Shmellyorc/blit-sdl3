#define _POSIX_C_SOURCE 200809L
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static Uint64 monotonic_ns(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return (Uint64)now.tv_sec * 1000000000 + (Uint64)now.tv_nsec;
}

static long memory_kib(const char *metric)
{
    char line[200];
    long kib = -1;
    FILE *status = fopen("/proc/self/status", "r");
    if (status) {
        while (fgets(line, sizeof(line), status)) {
            size_t length = strlen(metric);
            if (!strncmp(line, metric, length) && sscanf(line + length, "%ld", &kib) == 1) break;
        }
        fclose(status);
    }
    return kib;
}

int main(int argc, char **argv)
{
    const bool gpu = argc == 2 && strcmp(argv[1], "vulkan") == 0;
    SDL_SetMainReady();
    for (int cycle = 0; cycle < (gpu ? 8 : 1); ++cycle) {
        Uint64 start = monotonic_ns();
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            fprintf(stderr, "video initialization: %s\n", SDL_GetError());
            return 1;
        }
        Uint64 initialized = monotonic_ns();
        SDL_GPUDevice *device = NULL;
        if (gpu) {
            device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, "vulkan");
            if (!device) {
                fprintf(stderr, "GPU initialization: %s\n", SDL_GetError());
                SDL_Quit();
                return 1;
            }
        }
        Uint64 created = monotonic_ns();
        long idle_kib = memory_kib("VmRSS:");
        Uint64 destroying = monotonic_ns();
        if (device) SDL_DestroyGPUDevice(device);
        Uint64 destroyed = monotonic_ns();
        SDL_Quit();
        Uint64 stopped = monotonic_ns();
        long peak_kib = memory_kib("VmHWM:");
        if (!start || stopped < start || idle_kib < 0 || peak_kib < 0) return 1;
        printf("%d,%llu,%llu,%llu,%llu,%ld,%ld\n", cycle,
               (unsigned long long)(initialized - start),
               (unsigned long long)(created - initialized),
               (unsigned long long)(destroyed - destroying),
               (unsigned long long)(stopped - destroyed), idle_kib, peak_kib);
    }
    return 0;
}
