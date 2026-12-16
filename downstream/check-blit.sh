#!/usr/bin/env bash
# Qualify the designated Blit snapshot against the SDK installed by the matrix.
set -euo pipefail
blit=$(cd "${1:?missing Blit checkout}" && pwd)
sdk=$(cd "${2:?missing SDL SDK}" && pwd)
mkdir -p "${3:?missing output path}"
out=$(cd "$3" && pwd)
config=$(find "$sdk" -name SDL3Config.cmake -print -quit)
test -n "$config"

cmake -S "$blit" -B "$out/build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DBLIT_GPU_TESTS=ON -DBLIT_REQUIRE_INTEROP_TESTS=ON \
    -DPython3_EXECUTABLE=/usr/bin/python3 "-DSDL3_DIR=$(dirname "$config")"
grep -Fqx "SDL3_DIR:UNINITIALIZED=$(dirname "$config")" "$out/build/CMakeCache.txt" ||
    grep -Fqx "SDL3_DIR:PATH=$(dirname "$config")" "$out/build/CMakeCache.txt"
cmake --build "$out/build" --parallel 4

export SDL_VIDEODRIVER=offscreen SDL_GPU_DRIVER=vulkan
export LD_LIBRARY_PATH="$sdk/lib:$sdk/lib64${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
ctest --test-dir "$out/build" --output-on-failure --no-tests=error --timeout 120 \
    -LE 'desktop|audio-device' --output-junit "$out/results.xml"
cmake --install "$out/build" --prefix "$out/install"
/usr/bin/python3 -B "$blit/tests/release_examples.py" "$out/install/bin/blit" "$blit" \
    "$out/examples" --graphics-timeout 120
