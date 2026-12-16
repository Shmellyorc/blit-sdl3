cmake_minimum_required(VERSION 3.20)
project(BlitSDLGPUQualification LANGUAGES C)

find_package(SDL3 3.4 CONFIG REQUIRED COMPONENTS SDL3-static)
add_executable(blit-sdl-gpu gpu.c)
target_include_directories(blit-sdl-gpu PRIVATE ../../test/testgpu)
target_link_libraries(blit-sdl-gpu PRIVATE SDL3::SDL3-static)
target_compile_features(blit-sdl-gpu PRIVATE c_std_11)
