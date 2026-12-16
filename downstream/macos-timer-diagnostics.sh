#!/usr/bin/env bash
set -euo pipefail

tools=$(cd "$(dirname "$0")" && pwd)
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
upstream=4efb4a0d95e8187a77f2574d197e6843e483c5bf
candidate=25e1121b15f92d8f1f11681b17f0bfee29f1b542
git fetch --no-tags https://github.com/libsdl-org/SDL.git refs/tags/release-3.4.22
test "$(git rev-parse 'FETCH_HEAD^{commit}')" = "$upstream"
gh run download 49785352210 --name synchronization-report --dir "$scratch/replay"
git bundle verify "$scratch/replay/candidate.bundle"
git fetch "$scratch/replay/candidate.bundle" HEAD
test "$(git rev-parse FETCH_HEAD)" = "$candidate"
git clone --shared --no-checkout --quiet . "$scratch/candidate"
git -C "$scratch/candidate" fetch --quiet "$PWD" "$candidate"
git -C "$scratch/candidate" checkout --quiet --detach "$candidate"
git clone --shared --no-checkout --quiet . "$scratch/upstream"
git -C "$scratch/upstream" fetch --quiet "$PWD" "$upstream"
git -C "$scratch/upstream" checkout --quiet --detach "$upstream"

result=0
for profile in Full Blit Upstream; do
    source="$scratch/candidate"
    profile_args=()
    case "$profile" in
        Blit) profile_args=(-C "$tools/cmake/Blit.cmake") ;;
        Upstream) source="$scratch/upstream" ;;
    esac
    build="$scratch/$profile"
    echo "::group::Build $profile"
    cmake -S "$source" -B "$build" '-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64' \
        -DCMAKE_BUILD_TYPE=Release -C "$tools/cmake/Distribution.cmake" \
        ${profile_args[@]+"${profile_args[@]}"} \
        -DSDL_TEST_LIBRARY=ON -DSDL_TESTS=ON -DSDL_TESTS_LINK_SHARED=OFF
    cmake --build "$build" --config Release --parallel 4 --target testtimer SDL3-shared
    echo "::endgroup::"
    dylib=$(find "$build" -name libSDL3.dylib -print -quit)
    test -n "$dylib"
    clang -std=c17 -Wall -Wextra -Werror -O2 -I"$source/include" "$tools/tests/macos-timer.c" \
        "$dylib" -Wl,-rpath,"$(dirname "$dylib")" -o "$build/timer-control"
    "$build/timer-control" || result=1
done

for round in 1 2 3 4 5; do
    for profile in Full Blit Upstream; do
        echo "::group::Standalone testtimer: $profile, round $round"
        ctest --test-dir "$scratch/$profile" -C Release -R '^testtimer$' \
            --no-tests=error --output-on-failure --verbose || result=1
        echo "::endgroup::"
    done
done
exit "$result"
