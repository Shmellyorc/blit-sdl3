#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>

static long resident_kib(void)
{
    char line[200];
    long rss = -1;
    FILE *status = fopen("/proc/self/status", "r");
    if (status) {
        while (fgets(line, sizeof(line), status)) {
            if (sscanf(line, "VmRSS: %ld kB", &rss) == 1) break;
        }
        fclose(status);
    }
    return rss;
}

int main(int argc, char **argv)
{
    const bool gpu = argc == 2 && strcmp(argv[1], "vulkan") == 0;
    SDL_SetMainReady();
    for (int cycle = 0; cycle < (gpu ? 8 : 1); ++cycle) {
        Uint64 start = SDL_GetTicksNS();
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            fprintf(stderr, "video initialization: %s\n", SDL_GetError());
            return 1;
        }
        Uint64 initialized = SDL_GetTicksNS();
        SDL_GPUDevice *device = NULL;
        if (gpu) {
            device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, "vulkan");
            if (!device) {
                fprintf(stderr, "GPU initialization: %s\n", SDL_GetError());
                SDL_Quit();
                return 1;
            }
        }
        Uint64 created = SDL_GetTicksNS();
        long idle_kib = resident_kib();
        Uint64 destroying = SDL_GetTicksNS();
        if (device) SDL_DestroyGPUDevice(device);
        Uint64 destroyed = SDL_GetTicksNS();
        SDL_Quit();
        Uint64 stopped = SDL_GetTicksNS();
        struct rusage usage;
        if (getrusage(RUSAGE_SELF, &usage)) return 1;
        printf("%d,%llu,%llu,%llu,%llu,%ld,%ld\n", cycle,
               (unsigned long long)(initialized - start),
               (unsigned long long)(created - initialized),
               (unsigned long long)(destroyed - destroying),
               (unsigned long long)(stopped - destroyed), idle_kib, usage.ru_maxrss);
    }
    return 0;
}
