# WebAssembly profile

The WebAssembly profile compiles SDL_GPU with the WebGPU backend and a static SDL library. Pass `-C downstream/cmake/WebAssembly.cmake` to the Emscripten CMake configuration. The player must link with Asyncify for SDL GPU initialization and synchronous GPU readback. Normal frames can acquire a swapchain texture without waiting.

In the pinned WebGPU driver, group 0 for vertex resources and group 2 for fragment resources each interleave every sampled texture with its matching sampler, starting at binding 0. Uniform buffers use groups 1 and 3 respectively. The browser profile follows upstream SDL development separately from the qualified desktop profiles.
