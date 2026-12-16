#include <SDL3/SDL.h>
#include <errno.h>
#include <mach/mach_time.h>
#include <stdio.h>
#include <time.h>

static Uint64 native_ns(void)
{
    static mach_timebase_info_data_t scale;
    if (!scale.denom) {
        mach_timebase_info(&scale);
    }
    return (Uint64)((__uint128_t)mach_continuous_time() * scale.numer / scale.denom);
}

static bool native_wait(void)
{
    struct timespec remaining = { 0, 1000000 };
    for (;;) {
        struct timespec request = remaining;
        if (nanosleep(&request, &remaining) == 0) {
            return true;
        }
        if (errno != EINTR) {
            return false;
        }
    }
}

static Uint64 SDLCALL callback(void *userdata, SDL_TimerID id, Uint64 interval)
{
    (void)id;
    if (interval != SDL_MS_TO_NS(20)) {
        return 0;
    }
    SDL_SignalSemaphore(userdata);
    return 0;
}

int main(void)
{
    const Uint64 requested = SDL_MS_TO_NS(1);
    Uint64 max_native[4] = { 0 };
    Uint64 max_sdl[4] = { 0 };
    unsigned outliers[4] = { 0 };
    unsigned early[4] = { 0 };
    bool monotonic = true;
    Uint64 previous = SDL_GetTicksNS();
    for (unsigned i = 0; i < 4000; ++i) {
        const unsigned kind = i % 4;
        const Uint64 native_start = native_ns();
        const Uint64 sdl_start = SDL_GetTicksNS();
        switch (kind) {
        case 0:
            if (!native_wait()) {
                perror("nanosleep");
                return 1;
            }
            break;
        case 1: SDL_Delay(1); break;
        case 2: SDL_DelayNS(requested); break;
        case 3: SDL_DelayPrecise(requested); break;
        }
        const Uint64 sdl_end = SDL_GetTicksNS();
        const Uint64 native_elapsed = native_ns() - native_start;
        monotonic = monotonic && previous <= sdl_start && sdl_start <= sdl_end;
        previous = sdl_end;
        const Uint64 sdl_elapsed = sdl_end - sdl_start;
        max_native[kind] = SDL_max(max_native[kind], native_elapsed);
        max_sdl[kind] = SDL_max(max_sdl[kind], sdl_elapsed);
        if (sdl_elapsed < requested) {
            ++early[kind];
        }
        if (sdl_elapsed > SDL_MS_TO_NS(100) || native_elapsed > SDL_MS_TO_NS(100)) {
            printf("outlier kind=%u sample=%u SDL=%" SDL_PRIu64 " ns native=%" SDL_PRIu64 " ns\n",
                   kind, i, sdl_elapsed, native_elapsed);
            ++outliers[kind];
        }
    }
    const char *names[] = { "nanosleep", "SDL_Delay", "SDL_DelayNS", "SDL_DelayPrecise" };
    for (unsigned i = 0; i < SDL_arraysize(names); ++i) {
        printf("%s: SDL max=%" SDL_PRIu64 " ns native max=%" SDL_PRIu64
               " ns, early=%u, >100ms=%u\n", names[i], max_sdl[i], max_native[i], early[i],
               outliers[i]);
    }

    SDL_Semaphore *signal = SDL_CreateSemaphore(0);
    if (!signal) {
        return 1;
    }
    const Uint64 start = native_ns();
    const SDL_TimerID timer = SDL_AddTimerNS(SDL_MS_TO_NS(20), callback, signal);
    const bool fired = timer && SDL_WaitSemaphoreTimeout(signal, 1000);
    const Uint64 elapsed = native_ns() - start;
    const bool repeated = SDL_WaitSemaphoreTimeout(signal, 100);
    SDL_Quit();
    SDL_DestroySemaphore(signal);
    printf("monotonic=%d callback=%d callback_elapsed=%" SDL_PRIu64 " ns repeated=%d\n",
           monotonic, fired, elapsed, repeated);
    return (!monotonic || !fired || elapsed < SDL_MS_TO_NS(20) || repeated ||
            early[1] || early[2] || early[3]);
}
