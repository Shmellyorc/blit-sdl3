#!/usr/bin/env python3
"""Exercise a checksummed SDL SDK from the standard qualification matrix."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tarfile
from xml.etree import ElementTree


HERE = Path(__file__).resolve().parent
TARGETS = {
    "linux-x64": ("x86_64", "", ("vulkan",)),
    "linux-arm64": ("arm64", "", ("vulkan",)),
    "windows-x64": ("x86_64", "x64", ("direct3d12", "vulkan")),
    "windows-arm64": ("arm64", "ARM64", ("direct3d12", "vulkan")),
    "macos-universal": ("arm64", "arm64;x86_64", ("metal",)),
}


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def run(*command, **kwargs):
    print(subprocess.list2cmdline([str(arg) for arg in command]), flush=True)
    return subprocess.run(command, check=True, **kwargs)


def revisions(path):
    result = dict(line.split("=", 1) for line in path.read_text().splitlines())
    for key in ("upstream_commit", "downstream_head", "candidate_commit"):
        if not re.fullmatch(r"[0-9a-f]{40}", result.get(key, "")):
            raise ValueError(f"Invalid {key} in {path}")
    return result


def unpack(artifact, expected, target, profile, destination):
    name = f"blit-sdl3-candidate-{target}-{profile}.tar.gz"
    archive = artifact / name
    checksum = (artifact / f"{name}.sha256").read_text().split()
    digest = sha256(archive)
    if checksum != [digest, name]:
        raise ValueError(f"Checksum mismatch for {archive}")
    with tarfile.open(archive, "r:gz") as bundle:
        for member in bundle.getmembers():
            if not member.name.startswith("qualification/sdk/") and member.name != "qualification/sdk":
                raise ValueError(f"Unexpected SDK archive path: {member.name}")
        bundle.extractall(destination, filter="data")
    sdk = destination / "qualification" / "sdk"
    if revisions(sdk / "revisions.txt") != expected:
        raise ValueError(f"{name} does not belong to the selected replay")
    metadata = json.loads((sdk / "qualification.json").read_text())
    if metadata["profile"] != profile or metadata["sanitizers"] or metadata["upstream_tests_exit_code"] != 0:
        raise ValueError(f"{name} did not pass the matching standard test build")
    configs = list(sdk.rglob("SDL3Config.cmake"))
    if len(configs) != 1:
        raise ValueError(f"Expected one installed CMake package in {name}")
    return sdk, configs[0].parent, digest, sha256(sdk / "SDL_build_config.h")


def cmake_architecture(target):
    _, arch, _ = TARGETS[target]
    if target.startswith("macos-"):
        return [f"-DCMAKE_OSX_ARCHITECTURES={arch}"]
    if target.startswith("windows-"):
        vswhere = (Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe")
        components = {"x64": "x86.x64", "ARM64": "ARM64"}
        version = run(vswhere, "-latest", "-products", "*", "-requires",
                      f"Microsoft.VisualStudio.Component.VC.Tools.{components[arch]}",
                      "-property", "installationVersion", capture_output=True, text=True).stdout.strip()
        generators = {"17": "Visual Studio 17 2022", "18": "Visual Studio 18 2026"}
        generator = generators.get(version.split(".", 1)[0])
        if not generator:
            raise RuntimeError(f"No supported Visual Studio SDK for {target}: {version}")
        return ["-G", generator, "-A", arch]
    return ["-G", "Ninja"]


def shader(build, backend, shader_dir):
    if backend == "metal":
        return HERE / "storage.metal"
    if backend == "direct3d12":
        output = shader_dir / "storage.dxil"
        if output.is_file():
            return output
        dxc = shutil.which("dxc")
        if not dxc:
            kits = Path(os.environ["ProgramFiles(x86)"]) / "Windows Kits" / "10" / "bin"
            compilers = sorted(kits.glob("*/x64/dxc.exe"))
            if not compilers:
                raise RuntimeError("The Windows SDK did not provide dxc.exe")
            dxc = compilers[-1]
        compiled = build / "storage.dxil"
        run(dxc, "-T", "cs_6_0", "-E", "main", "-Fo", compiled, HERE / "storage.hlsl")
        shutil.move(compiled, output)
        return output
    output = shader_dir / "storage.spv"
    if not output.is_file():
        compiled = build / "storage.spv"
        run("glslangValidator", "-V", HERE / "storage.comp", "-o", compiled)
        shutil.move(compiled, output)
    return output


def execute(exe, target, output, shader_dir):
    arch, _, drivers = TARGETS[target]
    launches = [(arch, [], "native")]
    if target == "macos-universal":
        slices = run("lipo", "-archs", exe, capture_output=True, text=True).stdout.split()
        if set(slices) != {"arm64", "x86_64"} or platform.machine() != "arm64":
            raise RuntimeError(f"Expected a Universal binary on Apple Silicon, got {slices} on {platform.machine()}")
        launches.append(("x86_64", ["arch", "-x86_64"], "Rosetta"))
    reports = []
    env = os.environ.copy()
    env.pop("SDL_GPU_DRIVER", None)
    for backend in drivers:
        code = shader(exe.parent, backend, shader_dir)
        for slice_arch, prefix, execution in launches:
            command = [*prefix, exe, backend, code]
            print(subprocess.list2cmdline([str(arg) for arg in command]), flush=True)
            process = subprocess.run(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            (output / f"{backend}-{slice_arch}.log").write_text(process.stdout)
            print(process.stdout, end="", flush=True)
            optional = target.startswith("windows-") and backend == "vulkan"
            result = {"backend": backend, "architecture": slice_arch, "execution": execution,
                      "compute_shader_sha256": sha256(code),
                      "required": not optional}
            if process.returncode == 77 and optional:
                result["status"] = "adapter-unavailable"
            else:
                proof = [f"backend={backend} architecture={slice_arch} cycle={i} readback=passed presentation=passed"
                         for i in range(1, 4)]
                if process.returncode or not all(line in process.stdout.splitlines() for line in proof):
                    raise RuntimeError(f"{backend} {execution} qualification failed with exit {process.returncode}")
                result.update(status="passed", readback=True, presentation=True, cycles=len(proof))
            reports.append(result)
    return reports


def check_blit(source, sdk, config, target, work, vcpkg):
    manifest = json.loads((source / "tools" / "ci" / "vcpkg.json").read_text())
    manifest["dependencies"] = [
        entry for entry in manifest["dependencies"]
        if (entry if isinstance(entry, str) else entry["name"]) != "sdl3"
    ]
    manifest_dir = work / "manifest"
    manifest_dir.mkdir(exist_ok=True)
    (manifest_dir / "vcpkg.json").write_text(json.dumps(manifest, indent=2) + "\n")

    revision = manifest["builtin-baseline"]
    if not (vcpkg / ".git").is_dir():
        run("git", "init", vcpkg)
        run("git", "-C", vcpkg, "fetch", "--depth", "1", "https://github.com/microsoft/vcpkg.git", revision)
        run("git", "-C", vcpkg, "checkout", "--detach", revision)
        if target.startswith("windows-"):
            run("cmd.exe", "/c", vcpkg / "bootstrap-vcpkg.bat", "-disableMetrics", cwd=vcpkg)
        else:
            run("bash", vcpkg / "bootstrap-vcpkg.sh", "-disableMetrics", cwd=vcpkg)
    actual = run("git", "-C", vcpkg, "rev-parse", "HEAD", capture_output=True, text=True).stdout.strip()
    if actual != revision:
        raise RuntimeError(f"vcpkg checkout {actual} does not match the consumer baseline {revision}")

    build = work / "build"
    env = os.environ.copy()
    options = cmake_architecture(target)
    excluded = []
    if target.startswith("linux-"):
        triplet = target.removeprefix("linux-") + "-linux"
        options += ["-DBLIT_DESKTOP_TESTS=ON", "-DBLIT_ENABLE_MIR=ON"]
        env.update(SDL_GPU_DRIVER="vulkan", SDL_VIDEODRIVER="offscreen")
        env["LD_LIBRARY_PATH"] = os.pathsep.join(str(sdk / name) for name in ("lib", "lib64")) + (
            os.pathsep + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else ""
        )
    elif target.startswith("windows-"):
        triplet = target.removeprefix("windows-") + "-windows-static"
        options.append("-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded")
        env["PATH"] = str(sdk / "bin") + os.pathsep + env["PATH"]
        env["SDL_GPU_DRIVER"] = "direct3d12"
        env.pop("SDL_VIDEODRIVER", None)
    else:
        triplet = "arm64-osx"
        options = ["-DCMAKE_OSX_ARCHITECTURES=arm64", "-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0"]
        env["SDL_GPU_DRIVER"] = "metal"
        env.pop("SDL_VIDEODRIVER", None)
        # Blit's native macOS CI runs these only with the combined Universal player.
        excluded = ["game_package", "xpack"]

    run("cmake", "-S", source, "-B", build, "-DCMAKE_BUILD_TYPE=Release", "-DBLIT_GPU_TESTS=ON",
        "-DBLIT_REQUIRE_INTEROP_TESTS=ON", f"-DPython3_EXECUTABLE={sys.executable}",
        f"-DCMAKE_TOOLCHAIN_FILE={vcpkg / 'scripts/buildsystems/vcpkg.cmake'}",
        f"-DVCPKG_MANIFEST_DIR={manifest_dir}", f"-DVCPKG_TARGET_TRIPLET={triplet}",
        f"-DSDL3_DIR={config}", *options, env=env)
    cache = (build / "CMakeCache.txt").read_text()
    selected = re.search(r"^SDL3_DIR:[^=]+=(.+)$", cache, re.MULTILINE)
    if not selected or Path(selected[1]).resolve() != config.resolve():
        raise RuntimeError("Blit did not select the candidate SDL SDK")
    run("cmake", "--build", build, "--config", "Release", "--parallel", "3", env=env)
    junit = work / "blit-results.xml"
    test_options = ["-E", f"^({'|'.join(excluded)})$"] if excluded else []
    run("ctest", "--test-dir", build, "-C", "Release", "--output-on-failure", "--no-tests=error",
        "--timeout", "120", "--output-junit", junit, *test_options, env=env)
    cases = list(ElementTree.parse(junit).iter("testcase"))
    if not cases or any(case.find(tag) is not None for case in cases for tag in ("failure", "error", "skipped")):
        raise RuntimeError("Blit regression report has failed, skipped, or missing tests")
    return {
        "revision": run("git", "-C", source, "rev-parse", "HEAD", capture_output=True, text=True).stdout.strip(),
        "tests_passed": len(cases),
        "universal_player_tests": "separate Blit SDK release tests" if excluded else "applicable tests included",
        "inapplicable_tests": excluded,
        "junit_sha256": sha256(junit),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifact", type=Path)
    parser.add_argument("replay", type=Path)
    parser.add_argument("target", choices=TARGETS)
    parser.add_argument("profile", choices=("Full", "Blit"))
    parser.add_argument("output", type=Path)
    parser.add_argument("--build-run", type=int, required=True)
    parser.add_argument("--shaders", type=Path)
    parser.add_argument("--blit", type=Path)
    parser.add_argument("--vcpkg", type=Path)
    options = parser.parse_args()
    if bool(options.blit) != bool(options.vcpkg):
        parser.error("--blit and --vcpkg must be provided together")

    output = options.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    shader_dir = options.shaders.resolve() if options.shaders else output / "shaders"
    shader_dir.mkdir(parents=True, exist_ok=True)
    expected = revisions(options.replay)
    sdk, config, digest, config_hash = unpack(options.artifact, expected, options.target, options.profile, output)
    build = output / "probe"
    run("cmake", "-S", HERE, "-B", build, "-DCMAKE_BUILD_TYPE=Release",
        f"-DSDL3_DIR={config}", *cmake_architecture(options.target))
    run("cmake", "--build", build, "--config", "Release", "--parallel", "3")
    exe = build / ("Release/blit-sdl-gpu.exe" if options.target.startswith("windows-") else "blit-sdl-gpu")
    report = {
        **expected,
        "build_run": options.build_run,
        "probe_revision": run("git", "rev-parse", "HEAD", cwd=HERE, capture_output=True, text=True).stdout.strip(),
        "probe_tree": run("git", "rev-parse", "HEAD:downstream/gpu", cwd=HERE,
                          capture_output=True, text=True).stdout.strip(),
        "shader_tree": run("git", "rev-parse", "HEAD:test/testgpu", cwd=HERE,
                           capture_output=True, text=True).stdout.strip(),
        "workflow_sha256": sha256(HERE.parents[1] / ".github" / "workflows" / "blit-sdl-gpu.yml"),
        "target": options.target,
        "profile": options.profile,
        "sdk_sha256": digest,
        "sdk_config_sha256": config_hash,
        "configuration": "Release",
        "runner_image": os.environ.get("ImageOS", ""),
        "runner_image_version": os.environ.get("ImageVersion", ""),
        "host": platform.platform(),
        "results": execute(exe, options.target, output, shader_dir),
    }
    (output / "gpu.json").write_text(json.dumps(report, indent=2) + "\n")
    if options.blit:
        report["blit"] = check_blit(options.blit.resolve(), sdk, config, options.target,
                                   output, options.vcpkg.resolve())
    (output / "gpu.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
