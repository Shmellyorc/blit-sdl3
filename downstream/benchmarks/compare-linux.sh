#!/usr/bin/env bash
# Compare two installed Linux SDKs. Rebuild each profile separately when timing compilation.
set -euo pipefail
full=$(cd "${1:?missing Full SDK}" && pwd)
blit=$(cd "${2:?missing Blit SDK}" && pwd)
mkdir -p "${3:?missing output directory}"
out=$(cd "$3" && pwd)
trials=${4:-9}
[[ "$trials" =~ ^[1-9][0-9]*$ ]]
dir=$(cd "$(dirname "$0")" && pwd)
export SDL_VIDEODRIVER=offscreen VK_LOADER_LAYERS_DISABLE='~implicit~'
printf 'profile,shared_bytes,stripped_bytes,static_bytes\n' >"$out/size.csv"
printf 'profile,mode,trial,cycle,video_init_ns,gpu_create_ns,gpu_destroy_ns,video_quit_ns,idle_rss_kib,peak_rss_kib\n' >"$out/lifecycle.csv"

for profile in Full Blit; do
    sdk=$full
    [[ "$profile" != Blit ]] || sdk=$blit
    shared=$(realpath "$sdk/lib/libSDL3.so")
    strip --strip-all -o "$out/$profile.stripped.so" "$shared"
    printf '%s,%s,%s,%s\n' "$profile" "$(stat -c %s "$shared")" \
        "$(stat -c %s "$out/$profile.stripped.so")" "$(stat -c %s "$sdk/lib/libSDL3.a")" >>"$out/size.csv"
    readelf -d "$shared" >"$out/$profile.dynamic.txt"
    readelf -n "$shared" >"$out/$profile.notes.txt"
    "${CC:-cc}" -O2 -I"$sdk/include" "$dir/lifecycle.c" -L"$sdk/lib" \
        "-Wl,-rpath,$sdk/lib" -lSDL3 -o "$out/lifecycle-$profile"
done

for ((trial=1; trial<=trials; trial++)); do
    profiles=(Full Blit)
    ((trial % 2)) || profiles=(Blit Full)
    for profile in "${profiles[@]}"; do
        for mode in video vulkan; do
            "$out/lifecycle-$profile" "$mode" | sed "s/^/$profile,$mode,$trial,/" >>"$out/lifecycle.csv"
        done
    done
done
