#!/usr/bin/env bash
# Qualify the designated Blit snapshot against the SDK installed by the matrix.
set -euo pipefail
blit=$(cd "${1:?missing Blit checkout}" && pwd)
sdk=$(cd "${2:?missing SDL SDK}" && pwd)
mkdir -p "${3:?missing output path}"
out=$(cd "$3" && pwd)
config=$(find "$sdk" -name SDL3Config.cmake -print -quit)
test -n "$config"

# Use the same pinned dependency recipes as Blit CI. The candidate SDK
# supplies SDL, so exclude that port from the temporary consumer manifest.
mkdir -p "$out/manifest"
revision=$(python3 - "$blit/tools/ci/vcpkg.json" "$out/manifest/vcpkg.json" <<'PYTHON'
import json
import sys
from pathlib import Path

source, destination = map(Path, sys.argv[1:])
manifest = json.loads(source.read_text())
manifest["dependencies"] = [
    dep for dep in manifest["dependencies"]
    if dep != "sdl3" and (isinstance(dep, str) or dep["name"] != "sdl3")
]
destination.write_text(json.dumps(manifest, indent=2) + "\n")
print(manifest["builtin-baseline"])
PYTHON
)
if [[ ! -x "$out/vcpkg/vcpkg" ]]; then
    git init "$out/vcpkg"
    git -C "$out/vcpkg" fetch --depth 1 https://github.com/microsoft/vcpkg.git "$revision"
    git -C "$out/vcpkg" checkout --detach FETCH_HEAD
    "$out/vcpkg/bootstrap-vcpkg.sh" -disableMetrics
fi
test "$(git -C "$out/vcpkg" rev-parse HEAD)" = "$revision"
cmake -S "$blit" -B "$out/build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DBLIT_GPU_TESTS=ON -DBLIT_REQUIRE_INTEROP_TESTS=ON \
    -DBLIT_DESKTOP_TESTS=ON -DBLIT_ENABLE_MIR=ON -DPython3_EXECUTABLE=/usr/bin/python3 \
    "-DCMAKE_TOOLCHAIN_FILE=$out/vcpkg/scripts/buildsystems/vcpkg.cmake" \
    "-DVCPKG_MANIFEST_DIR=$out/manifest" -DVCPKG_TARGET_TRIPLET=x64-linux \
    "-DSDL3_DIR=$(dirname "$config")"
grep -Fqx "SDL3_DIR:UNINITIALIZED=$(dirname "$config")" "$out/build/CMakeCache.txt" ||
    grep -Fqx "SDL3_DIR:PATH=$(dirname "$config")" "$out/build/CMakeCache.txt"
cmake --build "$out/build" --parallel 4

export SDL_VIDEODRIVER=offscreen SDL_GPU_DRIVER=vulkan
export LD_LIBRARY_PATH="$sdk/lib:$sdk/lib64${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
ctest --test-dir "$out/build" --output-on-failure --no-tests=error --timeout 120 \
    -LE 'audio-device' --output-junit "$out/results.xml"
cmake --install "$out/build" --prefix "$out/install"
/usr/bin/python3 -B "$blit/tests/release_examples.py" "$out/install/bin/blit" "$blit" \
    "$out/examples" --graphics-timeout 120
