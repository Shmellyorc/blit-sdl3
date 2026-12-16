# Keep package settings identical across both profiles.
set(SDL_SHARED ON CACHE BOOL "Build the shared library")
set(SDL_STATIC ON CACHE BOOL "Build the static library")
set(SDL_INSTALL ON CACHE BOOL "Install the SDL SDK")
set(SDL_INSTALL_TESTS OFF CACHE BOOL "Exclude runtime tests from the SDK")
set(SDL_INSTALL_DOCS OFF CACHE BOOL "Exclude upstream development documentation")
set(SDL_TEST_LIBRARY OFF CACHE BOOL "Exclude the SDL test support library")
set(SDL_TESTS OFF CACHE BOOL "Exclude upstream test programs")
set(SDL_EXAMPLES OFF CACHE BOOL "Exclude SDL examples")
