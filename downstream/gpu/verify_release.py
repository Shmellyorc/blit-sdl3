#!/usr/bin/env python3
"""Check that every selected release archive still matches its qualification."""

import argparse
from hashlib import sha256 as digest_bytes
import json
from pathlib import Path
import re
import subprocess
import tempfile
from xml.etree import ElementTree

from qualify import HERE, TARGETS, revisions, sha256, unpack


def verify_reports(report_root, target, profile, expected, consumer, workflow_hashes):
    report_dir = report_root / f"gpu-qualification-{target}" / profile
    report = json.loads((report_dir / "gpu.json").read_text())
    for key, value in expected.items():
        if report.get(key) != value:
            raise ValueError(f"{target} {profile}: qualification does not match {key}")

    if report["workflow_sha256"] not in workflow_hashes:
        raise ValueError(f"{target} {profile}: qualification does not match the workflow")

    architecture, _, backends = TARGETS[target]
    modes = [(architecture, "native")]
    if target == "macos-universal":
        modes.append(("x86_64", "Rosetta"))
    expected_results = {(backend, arch, mode) for backend in backends for arch, mode in modes}
    results = {}
    for result in report["results"]:
        key = (result["backend"], result["architecture"], result["execution"])
        if key in results:
            raise ValueError(f"{target} {profile}: duplicate GPU result {key}")
        results[key] = result
    if set(results) != expected_results:
        raise ValueError(f"{target} {profile}: GPU results do not cover the release architectures and backends")
    for (backend, arch, _), result in results.items():
        optional = target.startswith("windows-") and backend == "vulkan"
        if optional and result["status"] == "adapter-unavailable" and not result["required"]:
            continue
        if (result["status"] != "passed" or result["required"] != (not optional) or
            result.get("readback") is not True or result.get("presentation") is not True or result.get("cycles") != 3):
            raise ValueError(f"{target} {profile}: {backend} {arch} lacks functional evidence")

    blit = report["blit"]
    junit = report_dir / "blit-results.xml"
    if blit["revision"] != consumer or blit["junit_sha256"] != sha256(junit):
        raise ValueError(f"{target} {profile}: Blit regression report does not match the selected consumer")
    cases = list(ElementTree.parse(junit).iter("testcase"))
    excluded = ["game_package", "xpack"] if target == "macos-universal" else []
    if (not cases or len(cases) != blit["tests_passed"] or blit["inapplicable_tests"] != excluded or
        any(case.find(tag) is not None for case in cases for tag in ("failure", "error", "skipped"))):
        raise ValueError(f"{target} {profile}: missing or failing Blit regression results")
    return {"gpu": report["results"], "blit_tests": len(cases), "runner": report["host"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("builds", type=Path)
    parser.add_argument("reports", type=Path)
    parser.add_argument("platforms", choices=("all", "linux", "windows", "macos", *TARGETS))
    parser.add_argument("candidate")
    parser.add_argument("consumer")
    parser.add_argument("--upstream", required=True)
    parser.add_argument("--probe-revision", default="HEAD")
    parser.add_argument("--build-run", type=int, required=True)
    parser.add_argument("--gpu-run", type=int, required=True)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    if any(not re.fullmatch(r"[0-9a-f]{40}", commit)
           for commit in (options.candidate, options.consumer, options.upstream)):
        parser.error("Provide full commit IDs for SDL and Blit")

    source = revisions(options.builds / "replay" / "revisions.txt")
    if source["candidate_commit"] != options.candidate or source["upstream_commit"] != options.upstream:
        raise ValueError("The build run did not produce the requested stable SDL candidate")
    tree = subprocess.check_output(
        ["git", "rev-parse", f"{options.probe_revision}:downstream/gpu"], cwd=HERE, text=True
    ).strip()
    shaders = subprocess.check_output(["git", "rev-parse", "HEAD:test/testgpu"], cwd=HERE, text=True).strip()
    workflow = (HERE.parents[1] / ".github" / "workflows" / "blit-sdl-gpu.yml").read_bytes()
    workflow_lf = workflow.replace(b"\r\n", b"\n")
    workflow_hash = digest_bytes(workflow_lf).hexdigest()
    workflow_crlf_hash = digest_bytes(workflow_lf.replace(b"\n", b"\r\n")).hexdigest()
    common = {**source, "build_run": options.build_run, "probe_tree": tree, "shader_tree": shaders,
              "configuration": "Release"}
    manifest = {**common, "workflow_sha256": workflow_hash, "gpu_run": options.gpu_run,
                "blit_revision": options.consumer, "archives": []}
    for target in TARGETS:
        if options.platforms not in ("all", target, target.split("-", 1)[0]):
            continue
        for profile in ("Full", "Blit"):
            artifact = options.builds / f"qualification-{target}-{profile}"
            with tempfile.TemporaryDirectory() as sdk:
                _, _, digest, config = unpack(artifact, source, target, profile, Path(sdk))
            expected = {**common, "target": target, "profile": profile, "sdk_sha256": digest,
                        "sdk_config_sha256": config}
            # Windows checkout may materialize Git's LF workflow as CRLF.
            workflow_hashes = {workflow_hash}
            if target.startswith("windows-"):
                workflow_hashes.add(workflow_crlf_hash)
            results = verify_reports(options.reports, target, profile, expected, options.consumer,
                                     workflow_hashes)
            manifest["archives"].append({"target": target, "profile": profile, "sha256": digest,
                                         "sdk_config_sha256": config, **results})
            print(f"{target} {profile}: verified SDK checksum, GPU results and {results['blit_tests']} Blit tests")
    options.output.write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    main()
