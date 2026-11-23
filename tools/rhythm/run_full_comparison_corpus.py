"""Run local audio through the common CLI, then evaluate separately read labels."""
import argparse
import copy
import hashlib
import json
import math
import os
import platform
from pathlib import Path
import subprocess
import sys

from corpus_manifest import root_bindings, normalize_groundtruth
from evaluate_corpus import evaluate_files
from measurement import MetricConfig, load_measurement, load_reference


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, data):
    with path.open("x", encoding="utf-8") as stream:
        json.dump(data, stream, indent=2, allow_nan=False)
        stream.write("\n")


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while block := stream.read(1048576):
            digest.update(block)
    return digest.hexdigest()


def source_extent(repository):
    roots = ["apps", "adapters", "application", "domain", "libs", "presentation", "cmake"]
    files = [p for root in roots for p in (repository/root).rglob("*") if p.is_file()]
    files += [p for name in ("CMakeLists.txt", "CMakePresets.json", "DEPS", "VERSION.txt") if (p := repository/name).is_file()]
    members = {p.relative_to(repository).as_posix(): sha256(p) for p in sorted(files)}
    digest = hashlib.sha256(json.dumps(members, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
    return {"sha256": digest, "members": members, "scope": "local application/runtime/backend source and build configuration; no Git identity inferred"}


def audio_path(track, roots):
    member = track["audio"]
    root = roots[member["root_id"]].resolve()
    path = (root/member["path"]).resolve()
    if not path.is_relative_to(root) or sha256(path) != member["sha256"]:
        raise ValueError("Audio path escapes its bound root or differs from the frozen inventory")
    return path


def bound_reference(track, roots, measurement):
    # This happens only after the analyzer process exits. No labels or label
    # paths are present in the analyzer command, environment, graph or config.
    reference = normalize_groundtruth(track, roots, None)
    if len(reference["epochs"]) != 1 or len(measurement["processed_extents"]) != 1:
        raise ValueError("This corpus entry point supports one explicit finite source epoch")
    result = copy.deepcopy(reference)
    old = result["epochs"][0]["epoch"]
    actual = measurement["processed_extents"][0]["epoch"]
    result["epochs"][0]["epoch"] = actual
    result["provenance"]["epoch_mapping"] = {"normalized_reference_epoch": old, "runtime_measurement_epoch": actual,
                                               "basis": "same track, audio origin and finite source interval; timestamps unchanged"}
    load_reference(result)
    return result


def run_track(args, track, roots, binary_hash):
    name = track["track_id"].replace(":", "-").replace("/", "-")
    path = audio_path(track, roots)
    output = args.out/name
    command = [str(args.runner.resolve()), "--full-comparison", "--input", str(path), "--output", str(output),
               "--comparison-track-id", track["track_id"], "--comparison-max-seconds", str(args.seconds),
               "--packet-samples", str(args.packet_samples)]
    completed = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=args.timeout)
    (args.out/f"{name}-runner.log").write_text(completed.stdout+completed.stderr, encoding="utf-8")
    if completed.returncode not in (0, 3):
        raise RuntimeError(f"Actual analyzer failed for {track['track_id']}: {completed.returncode}; see runner log")
    measurement_path = output/"measurements.json"
    measurement = read(measurement_path)
    load_measurement(measurement)
    if measurement["telemetry"].get("bounded_capture_overflow") or measurement["telemetry"].get("operation_capture_overflow") or measurement["telemetry"].get("frame_marker_error"):
        raise ValueError("Incomplete measurement capture cannot be treated as complete corpus coverage")
    if measurement["track_id"] != track["track_id"] or measurement["input_sha256"] != track["audio"]["sha256"]:
        raise ValueError("Actual analyzer input identity differs from selected inventory member")
    if sha256(args.runner) != binary_hash or sha256(path) != track["audio"]["sha256"]:
        raise ValueError("Executable or audio changed during actual corpus run")
    reference = bound_reference(track, roots, measurement)
    reference_path = args.out/f"{name}-reference.json"
    write(reference_path, reference)
    evaluation = evaluate_files([measurement_path], [reference_path], MetricConfig())
    evaluation_path = args.out/f"{name}-evaluation.json"
    write(evaluation_path, evaluation)
    return {"track_id": track["track_id"], "adapter": track["adapter"], "dataset_split": track["dataset_split"], "use": track["use"],
            "input_sha256": track["audio"]["sha256"], "measurement": measurement_path.relative_to(args.out).as_posix(),
            "measurement_sha256": sha256(measurement_path), "reference": reference_path.name, "reference_sha256": sha256(reference_path),
            "evaluation": evaluation_path.name, "evaluation_sha256": sha256(evaluation_path),
            "processed_extents": measurement["processed_extents"], "reference_semantics": reference["provenance"],
            "configuration_id": measurement["configuration_id"], "profile_id": measurement["profile"]["id"],
            "runner_exit_code": completed.returncode, "complete": measurement["complete"], "processing_status": measurement["processing_status"],
            "frame_cpu_us": measurement["telemetry"]["frame_cpu_us"], "packet_elapsed_us": measurement["telemetry"]["packet_elapsed_us"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--root", action="append", default=[])
    parser.add_argument("--track-id", action="append", required=True)
    parser.add_argument("--seconds", type=float, default=12)
    parser.add_argument("--packet-samples", type=int, default=4096)
    parser.add_argument("--timeout", type=int, default=1800)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if not math.isfinite(args.seconds) or args.seconds <= 0 or not 1 <= args.packet_samples <= 4096 or len(set(args.track_id)) != len(args.track_id):
        raise ValueError("Require positive bounded seconds, a valid packet size and unique explicit tracks")
    manifest = read(args.manifest)
    if manifest["schema"] != "rhythm-corpus-manifest.v1":
        raise ValueError("Expected frozen local corpus inventory")
    tracks = {t["track_id"]: t for t in manifest["tracks"]}
    selected = [tracks[identity] for identity in args.track_id]
    if any(t["adapter"] not in ("gmd", "musicnet") or t["use"] in ("quarantine", "holdout") for t in selected):
        raise ValueError("Only explicitly selected nonquarantined GMD/MusicNet roles are supported; original roles remain in reports")
    roots = root_bindings(args.root)
    args.out.mkdir(parents=True, exist_ok=False)
    binary_hash = sha256(args.runner)
    source = source_extent(Path(__file__).resolve().parents[2])
    write(args.out/"source-extent.json", source)
    results = [run_track(args, track, roots, binary_hash) for track in selected]
    report = {"schema": "rhythm-full-comparison-corpus-run.v1", "runner_sha256": binary_hash,
              "adapter_sha256": sha256(Path(__file__)),
              "source_extent_sha256": source["sha256"], "source_extent_file": "source-extent.json", "inventory_sha256": sha256(args.manifest),
              "hardware": {"system": platform.system(), "release": platform.release(), "version": platform.version(),
                           "machine": platform.machine(), "processor": platform.processor(), "logical_cpus": os.cpu_count()},
              "runs": results, "limitations": ["GMD clock grids are typed MIDI-clock references, not perceptual beat annotations",
                 "MusicNet is note-onset stress only; no perceived beat reference is inferred", "instrumented desktop timing is not an MCU or uninstrumented latency claim",
                 "processed prefixes and original train/test/use roles are preserved; no tuning occurs"]}
    write(args.out/"corpus-run.json", report)
    print(json.dumps({"runs": len(results), "report": str(args.out/"corpus-run.json")}))


if __name__ == "__main__":
    main()
