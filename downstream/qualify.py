#!/usr/bin/env python3
"""Build and exercise one SDL profile. Collect evidence separately from the SDK."""
import argparse
import json
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import time
from xml.etree import ElementTree


def run(*args, env=None, check=True):
    print("+", subprocess.list2cmdline([str(arg) for arg in args]), flush=True)
    return subprocess.run(args, env=env, check=check).returncode



def diagnose_atomic_timeout(build, configuration, report, env, out):
    """Collect a second measurement without changing the CTest verdict."""
    cases = ElementTree.parse(report).iter("testcase")
    if not any(case.get("name") == "testatomic" and
               case.find("failure") is not None for case in cases):
        return

    listing = json.loads(subprocess.check_output([
        "ctest", "--test-dir", build, "-C", configuration, "--show-only=json-v1",
    ], text=True, env=env))
    test = next(case for case in listing["tests"] if case["name"] == "testatomic")
    properties = {prop["name"]: prop["value"] for prop in test["properties"]}
    started = time.monotonic()
    try:
        result = subprocess.run(test["command"], cwd=properties.get("WORKING_DIRECTORY"),
                                env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, errors="replace", timeout=120)
        status = result.returncode
        output = result.stdout
    except subprocess.TimeoutExpired as error:
        status = "diagnostic timeout"
        output = (error.stdout or b"").decode(errors="replace")
    record = {"qualification_timeout_seconds": properties.get("TIMEOUT"),
              "diagnostic_budget_seconds": 120, "diagnostic_result": status,
              "diagnostic_elapsed_seconds": time.monotonic() - started,
              "last_lines": output.splitlines()[-12:]}
    (out / "windows-atomic-diagnostic.json").write_text(json.dumps(record, indent=2) + "\n")
    print("Windows ARM64 testatomic diagnostic:", json.dumps(record), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=("Full", "Blit"))
    parser.add_argument("output", type=Path)
    parser.add_argument("--arch", default="")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--require-gpu", action="store_true")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[1]
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    build, sdk, smoke = (out / label for label in ("build", "sdk", "smoke"))
    system = platform.system()
    compiler = []
    if system == "Windows":
        component = "ARM64" if args.arch == "ARM64" else "x86.x64"
        vswhere = (Path(os.environ["ProgramFiles(x86)"]) /
                   "Microsoft Visual Studio/Installer/vswhere.exe")
        version = subprocess.check_output([
            vswhere, "-latest", "-products", "*", "-requires",
            f"Microsoft.VisualStudio.Component.VC.Tools.{component}",
            "-property", "installationVersion",
        ], text=True).strip()
        generators = {"17": "Visual Studio 17 2022", "18": "Visual Studio 18 2026"}
        generator = generators.get(version.split(".")[0])
        if not generator:
            raise RuntimeError(f"Unsupported Visual Studio installation for {args.arch}: {version}")
        compiler = ["-G", generator, "-A", args.arch, "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded"]
    elif system == "Darwin" and args.arch:
        compiler = [f"-DCMAKE_OSX_ARCHITECTURES={args.arch}", "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0"]
    env = os.environ.copy()
    env.update(SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    config = ["-DCMAKE_BUILD_TYPE=Release"]
    if args.sanitize:
        config = ["-DCMAKE_BUILD_TYPE=RelWithDebInfo", "-DSDL_SHARED=OFF",
                  "-DCMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all"]
        env["ASAN_OPTIONS"] = "detect_leaks=1"
    configuration = "RelWithDebInfo" if args.sanitize else "Release"
    profile = ["-C", root / "downstream/cmake/Blit.cmake"] if args.profile == "Blit" else []
    run("cmake", "-S", root, "-B", build, *compiler, *config, "-C",
        root / "downstream/cmake/Distribution.cmake", *profile,
        "-DSDL_TEST_LIBRARY=ON", "-DSDL_TESTS=ON", "-DSDL_TESTS_LINK_SHARED=OFF")
    started = time.monotonic()
    run("cmake", "--build", build, "--config", configuration, "--parallel", "4")
    elapsed = time.monotonic() - started

    required = {
        "Linux": ("SDL_GPU_VULKAN", "SDL_VIDEO_DRIVER_X11", "SDL_VIDEO_DRIVER_WAYLAND"),
        "Windows": ("SDL_GPU_D3D12", "SDL_GPU_VULKAN", "SDL_VIDEO_DRIVER_WINDOWS"),
        "Darwin": ("SDL_GPU_METAL", "SDL_VIDEO_DRIVER_COCOA"),
    }[system]
    headers = list(build.glob("include-config-*/build_config/SDL_build_config.h"))
    if not headers:
        raise RuntimeError("Missing generated SDL build configuration")
    for header in headers:
        defines = set(re.findall(r"^#define\s+(\w+)\s+1\s*$", header.read_text(), re.M))
        missing = set(required) - defines
        disabled = {f"SDL_{feature}_DISABLED" for feature in
                    ("AUDIO", "CAMERA", "RENDER", "SENSOR")}
        if missing or (args.profile == "Blit" and disabled - defines):
            absent = missing | (disabled - defines if args.profile == "Blit" else set())
            raise RuntimeError(f"{header}: required configuration missing {sorted(absent)}")
        if args.profile == "Full" and disabled & defines:
            raise RuntimeError(f"{header}: unexpected disabled subsystems {disabled & defines}")
    shutil.copyfile(headers[0], out / "SDL_build_config.h")

    upstream_tests = ["ctest", "--test-dir", build, "-C", configuration,
                      "--output-on-failure", "--no-tests=error", "--timeout", "130",
                      "--output-junit", out / "upstream-tests.xml"]
    if args.profile == "Blit":
        # The upstream YUV display program needs the renderer. The disabled
        # audio and rendering suites inside testautomation follow the build options.
        upstream_tests.extend(("-E", "^test(yuv|audioinfo)$"))
    upstream_status = run(*upstream_tests, env=env, check=False)
    if upstream_status and system == "Windows" and args.arch == "ARM64":
        diagnose_atomic_timeout(build, configuration, out / "upstream-tests.xml", env, out)

    # Reconfigure the same SDL source with SDK install settings. The build
    # used SDL's own test harness, which is excluded from the package.
    run("cmake", "-S", root, "-B", build, "-DSDL_TESTS=OFF", "-DSDL_TEST_LIBRARY=OFF")
    run("cmake", "--build", build, "--config", configuration, "--parallel", "4")
    run("cmake", "--install", build, "--config", configuration, "--prefix", sdk)
    licenses = [path for path in sdk.rglob("LICENSE.txt") if path.parent.name == "SDL3"]
    if len(licenses) != 1 or licenses[0].read_bytes() != (root / "LICENSE.txt").read_bytes():
        raise RuntimeError("The installed SDK does not contain the original SDL license")
    if system == "Linux":
        metadata = list(sdk.rglob("sdl3.pc"))
        if len(metadata) != 1:
            raise RuntimeError("Expected exactly one installed SDL pkg-config file")
        pc_env = {**env, "PKG_CONFIG_PATH": "", "PKG_CONFIG_LIBDIR": str(metadata[0].parent)}
        reported_prefix = subprocess.check_output(
            ["pkg-config", "--dont-define-prefix", "--variable=prefix", "sdl3"],
            env=pc_env, text=True,
        ).strip()
        if not reported_prefix or Path(reported_prefix).resolve() != sdk:
            raise RuntimeError(f"SDL pkg-config files resolve to {reported_prefix!r}, expected {str(sdk)!r}")
    run("cmake", "-S", root / "downstream/tests", "-B", smoke, *compiler, *config,
        f"-DCMAKE_PREFIX_PATH={sdk}")
    run("cmake", "--build", smoke, "--config", configuration)
    exe = smoke / (f"{configuration}/blit-sdl-check.exe" if system == "Windows" else "blit-sdl-check")
    arch_mode = "native"
    if system == "Windows":
        with exe.open("rb") as binary:
            binary.seek(0x3c)
            header_offset = struct.unpack("<I", binary.read(4))[0]
            binary.seek(header_offset)
            header = binary.read(6)
        expected_machine = 0xaa64 if args.arch == "ARM64" else 0x8664
        if header != b"PE\0\0" + struct.pack("<H", expected_machine):
            raise RuntimeError(f"{exe}: expected Windows {args.arch} executable")
        host_arch = os.environ.get("PROCESSOR_ARCHITEW6432", platform.machine()).lower()
        native_arches = {"arm64", "aarch64"} if args.arch == "ARM64" else {"amd64", "x86_64"}
        if host_arch not in native_arches:
            arch_mode = f"executed {args.arch} on {host_arch} with translation"
    universal = system == "Darwin" and args.arch == "arm64;x86_64"
    if universal:
        lipo = subprocess.check_output(["lipo", "-archs", exe], text=True).split()
        if set(lipo) != {"arm64", "x86_64"}:
            raise RuntimeError(f"Missing universal slices: {lipo}")
        arch_mode = f"universal, executed {platform.machine()} slice"

    run(exe, "basic", env=env)
    if system == "Linux" and os.environ.get("DISPLAY") and not args.sanitize:
        run(exe, "desktop", env={**env, "SDL_VIDEODRIVER": "x11"})
    backends = {"Linux": ("vulkan",), "Windows": ("direct3d12", "vulkan"),
                "Darwin": ("metal",)}[system]
    gpu_results = {}
    for driver in backends:
        gpu_env = env.copy()
        gpu_env.pop("SDL_VIDEODRIVER")
        gpu_env["SDL_GPU_DRIVER"] = driver
        if system == "Linux":
            gpu_env["SDL_VIDEODRIVER"] = "offscreen"
            # Hosted Linux jobs select Mesa's software ICD in the caller.
            gpu_env.setdefault("VK_LOADER_LAYERS_DISABLE", "~implicit~")
        result = subprocess.run([exe, "probe", driver], env=gpu_env, check=False).returncode
        if result == 77 and not args.require_gpu:
            gpu_results[driver] = "compiled, device unavailable"
            continue
        if result:
            raise RuntimeError(f"{driver} probe returned {result}")
        run(exe, "gpu", driver, env=gpu_env)
        gpu_results[driver] = "render, readback, and presentation passed"
    translated = {}
    if universal and platform.machine() == "arm64":
        launch = ["arch", "-x86_64"]
        if subprocess.run([*launch, "/usr/bin/true"], check=False).returncode:
            translated["x86_64"] = "compiled, translation unavailable"
        else:
            run(*launch, exe, "basic", env=env)
            translated["x86_64"] = "basic runtime passed with Rosetta"
            metal_env = {key: value for key, value in env.items() if key != "SDL_VIDEODRIVER"}
            metal_env["SDL_GPU_DRIVER"] = "metal"
            result = run(*launch, exe, "probe", "metal", env=metal_env, check=False)
            if result == 77:
                translated["metal"] = "compiled, device unavailable under Rosetta"
            elif result:
                raise RuntimeError(f"Metal probe under Rosetta returned {result}")
            else:
                run(*launch, exe, "gpu", "metal", env=metal_env)
                translated["metal"] = "render, readback, and presentation passed with Rosetta"

    (out / "qualification.json").write_text(json.dumps({
        "profile": args.profile, "os": system, "machine": platform.machine(),
        "execution": arch_mode, "sanitizers": args.sanitize, "build_seconds": elapsed,
        "gpu": gpu_results, "translated": translated, "vulkan_icd": env.get("VK_DRIVER_FILES"),
        "upstream_tests_exit_code": upstream_status,
    }, indent=2) + "\n")
    if upstream_status:
        raise RuntimeError(f"Upstream CTest qualification returned {upstream_status}")


if __name__ == "__main__":
    main()
