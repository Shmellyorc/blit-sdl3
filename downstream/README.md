# Blit SDL engineering guide

The baseline is SDL 3.4.18 at `829a65d769d935c4852f8159e964312c0957260a`. The patch stack changes distribution configuration, CI and upstream test setup. Runtime source, library names, headers and the SDL license follow upstream.

## Build profiles

Build the profiles in separate directories. Full uses SDL's default functionality for the available build dependencies. The Blit profile disables SDL audio, traditional SDL rendering, camera, standalone sensors and tray integrations.

```sh
cmake -S . -B build-full -C downstream/cmake/Distribution.cmake -DCMAKE_BUILD_TYPE=Release
cmake -S . -B build-blit -C downstream/cmake/Distribution.cmake -C downstream/cmake/Blit.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-full --config Release
cmake --build build-blit --config Release
cmake --install build-full --config Release --prefix sdk-full
cmake --install build-blit --config Release --prefix sdk-blit
```

Both installations include the shared and static libraries, CMake metadata, headers and upstream license. Tests, test support library, examples and development documentation stay out of the SDK. A subset of SDL entry points remains present as upstream stubs when a subsystem is disabled. Consumers needing those subsystems should use Full.

### Dependency inventory

The audit covers Blit commit `662d63df8ac836ced968b6472069f3d39ef6d3b8`. `blit-sdl-calls.tsv` lists direct SDL function calls by source file, including tests.

| Area | Blit dependency and profile decision |
| --- | --- |
| Windowing and displays | SDL video initializes and manages windows, display discovery, modes, position, fullscreen, HDR properties, DPI, pixel sizes, cursor and icons. Retain Windows, Cocoa, X11, Wayland, offscreen and dummy drivers. Preserve KMSDRM and GL/EGL configuration for existing platform paths. |
| GPU | Blit uses SDL GPU devices, swapchains, command buffers, fences, pipeline state, shaders, samplers, render targets, texture uploads and readback. Keep Vulkan on Linux and Windows, Direct3D 12 on Windows, and Metal on macOS. SDL renderer APIs are unused. |
| Input and vibration | Blit polls SDL events, handles keyboard and text input, mouse motion and capture, touchscreen input, and gamepad enumeration and hotplugging. Preserve joystick, HIDAPI, virtual joystick, haptic and platform controller backends. The standalone sensor subsystem is unused. |
| Dialogs and clipboard | File dialogs and message boxes use SDL and need native integration. Blit's clipboard implementation uses native Windows APIs or platform commands. SDL clipboard remains part of the retained video API and is exercised in the desktop smoke test. |
| Core services | Blit uses SDL atomics, mutexes, conditions and threads, timers, errors, properties, memory, surfaces, filesystem and path info, child processes, IOStreams, and dynamic object loading. Keep the relevant services and platform code. |
| Audio | Blit uses miniaudio for output and capture. SDL atomics used by the audio module remain available with SDL audio disabled. |
| Camera and tray | No direct SDL camera or tray use in the audited revision. Disable them with upstream options. |
| SDK and CI | Blit supports an installed SDL package and a checksum-pinned upstream source fallback. The CI vcpkg manifest selects platform features including Vulkan and Linux desktop drivers. The SDK stages Blit tools, players, runtime metadata and third-party notices. Preserve SDL link selection and package interfaces for qualification. |

Revisit this inventory when changing Blit's SDL baseline. SDL backend availability depends on platform, SDK and installed development packages.

## Synchronization and qualification

The [synchronization workflow](../.github/workflows/blit-sdl-sync.yml) checks the official stable-release API daily. Its manual dispatch can select a published stable tag or the development track. Development builds carry the upstream main commit and stay outside the production release process. The workflow verifies the upstream ref and replays every downstream commit in order. It stops on conflicts and unexpected upstream workflows. The checkout retains the complete upstream ancestry.

The workflow records the upstream SHA, patch list, deterministic candidate SHA and Git bundle. The build matrix checks out the same verified candidate for each profile. Failed runs open at most one active maintainer issue per track. The workflow creates review artifacts for a limited time. It leaves production release decisions to the maintainer.

Tests run the upstream noninteractive suite with applicable features and a separate consumer of the installed SDK. The Blit profile omits the traditional rendering and audio tests that need those disabled subsystems. The Full profile runs those tests. Linux CI uses native processors and a software Vulkan ICD under Xvfb with an X11 window manager. Windows and macOS attempt GPU runtime checks for applicable backends. GPU capability failures are labeled in each platform report. Universal packages verify that both slices exist and execute the host slice. Physical controller input and vibration, genuine high-DPI displays, Wayland compositor behavior, and hardware GPU qualification require device runs.

Run qualification locally with `python3 downstream/qualify.py Full <output>` and the equivalent Blit invocation. For a Linux size and lifecycle comparison, run `downstream/benchmarks/compare-linux.sh <full-sdk> <blit-sdk> <output>` with a fixed `VK_DRIVER_FILES`. The lifecycle CSV reports repeat samples, idle resident memory and process peak resident memory. Use Blit's `tools/benchmark_release.py` with both Blit builds for rendering comparisons.

## Release promotion and rollback

A release tag uses `blit-sdl3-v<SDL version>-r<downstream revision>`, for example `blit-sdl3-v3.4.22-r1`. Increment the downstream revision for another release on the same SDL base. Existing release tags and assets are immutable.

Review the candidate from an all-target stable run. Verify the exact candidate commit, upstream base, complete patch stack, profile features and SDK checksums. Verify required Blit tests and real device or explicitly documented emulator coverage for each supported platform. A matrix success with GPU skips, missing physical input coverage or unresolved sanitizer failures is insufficient for production promotion.

After qualification, fetch the candidate bundle with the upstream commit available, verify its SHA and tag that commit. Publish the qualified archives, checksums, original SDL license, and release notes listing both commit IDs, patches, features, architectures, test results and limitations. Keep earlier releases available for rollback. Blit integration can select an exact distribution artifact and version. The release process does not update Blit's production pin.
