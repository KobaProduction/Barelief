"""Actual common-runner integration scenarios; never fabricate measurements."""
import argparse
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

REPOSITORY = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY / "tools" / "rhythm"))
from measurement import load_measurement, load_reference, MetricConfig  # noqa: E402
from evaluate_corpus import evaluate_files  # noqa: E402


def check(value, message):
    if not value:
        raise AssertionError(message)


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def validate(path):
    data = read(path)
    measurement = load_measurement(data)
    telemetry = data["telemetry"]
    frames = telemetry["analysis_frames"]
    check(data["complete"] and data["processing_status"] == 0, "actual run must complete")
    check(frames > 0, "actual analysis frames required")
    check({s.family for s in measurement.streams} == {"librosa", "aubio", "btrack", "madmom", "essentia"}, "all five families required")
    check(len(measurement.streams) == len(data["catalog"]["methods"]), "complete catalog export required")
    for stream in measurement.streams:
        check(len(stream.observations) == frames, f"every analysis frame must be collected for {stream.family}/{stream.variant}")
        check(not any(f.status == "error" for f in stream.observations), f"unexpected numerical error in {stream.family}/{stream.variant}")
        for left, right in zip(stream.observations, stream.observations[1:]):
            expected = data["profile"]["hop_samples"] / data["profile"]["sample_rate_hz"]
            check(math.isclose(right.t_obs_s-left.t_obs_s, expected, abs_tol=1e-9), "analysis clock must be independent of packet/UI cadence")
        check(math.isclose(stream.observations[0].t_obs_s, 0, abs_tol=1e-9), "first complete frame must start at the actual source origin")
    for stream in data["streams"]:
        always_on = stream["family"] == "aubio" or (stream["family"], stream["variant"]) in (("madmom", "superflux"), ("essentia", "shared-features"))
        if always_on:
            for frame in (stream["frames"][0], stream["frames"][-1]):
                check(frame["last_publication_s"] is not None and math.isclose(frame["last_publication_s"], frame["t_obs_s"], abs_tol=1e-9), "complete frame fan-out must collect first and last always-on publications")
                check(frame["lineage"]["producer_epoch"] > 0 and frame["lineage"]["generation"] > 0, "actual first/last publication lineage required")
    rfft = next(row for row in telemetry["physical_stage_ledger"] if row["node"] == telemetry["shared_pcm_rfft_node"])
    check(rfft["kind"] == "RealFourier" and rfft["measured"]["calls"] == frames, "one physical PCM RFFT invocation per actual frame")
    costs = [t["cost_us"] for t in data["timings"] if t["stage_id"] == "analysis-frame"]
    check(len(costs) == frames and telemetry["frame_cpu_us"]["strict_over_15000_us"] == sum(t > 15000 for t in costs), "exact strict deadline count")
    buffers = data["prepared_buffers"]
    check(buffers and len({b["buffer_id"] for b in buffers}) == len(buffers), "unique actual physical buffer ownership")
    return data


def same_predictions(left, right):
    check(left["input_sha256"] == right["input_sha256"], "packet comparison must use identical actual generated PCM")
    check(len(left["streams"]) == len(right["streams"]), "packet sizes must preserve the full catalog")
    for a, b in zip(left["streams"], right["streams"]):
        check((a["family"], a["variant"]) == (b["family"], b["variant"]), "stable catalog identity")
        check(len(a["frames"]) == len(b["frames"]), "packet sizes must preserve frame coverage")
        for x, y in zip(a["frames"], b["frames"]):
            check(x["status"] == y["status"], "packet sizes must preserve method status")
            for key in ("t_obs_s", "bpm", "snapshot_extent_s"):
                check(x.get(key) == y.get(key), f"packet sizes must preserve {a['family']}/{a['variant']} {key}")
            check(x.get("confidence") == y.get("confidence"), "raw source confidence must be packet independent")
            for kind in ("onsets", "beats"):
                first = None if x.get(kind) is None else [(e["event_id"], e["t_event_s"]) for e in x[kind]]
                second = None if y.get(kind) is None else [(e["event_id"], e["t_event_s"]) for e in y[kind]]
                check(first == second, f"packet sizes must preserve {kind} and revision identity")


def run_case(runner, directory, name, extra, milliseconds):
    command = [str(runner), "--full-comparison", "--synthetic", "--duration", str(milliseconds),
               "--output", str(directory/name), *extra]
    result = subprocess.run(command, capture_output=True, text=True, timeout=900, encoding="utf-8", errors="replace")
    (directory/f"{name}.log").write_text(result.stdout+result.stderr, encoding="utf-8")
    check(result.returncode == 0, f"{name} exited {result.returncode}; see scenario log")
    measurement_path = directory/name/"measurements.json"
    data = validate(measurement_path)
    reference_path = directory/name/"synthetic-reference.json"
    reference = read(reference_path)
    load_reference(reference)
    check(reference["provenance"]["audio_sha256"] == data["input_sha256"], "controlled reference must bind actual supplied PCM")
    epoch = reference["epochs"][0]
    check(not any(6 <= t < 7 for t in epoch["onsets_s"]), "muted gain attacks must not become onset truth")
    if epoch["end_s"] > 10.5:
        check(not any(math.isclose(t, 10, abs_tol=1e-9) for t in epoch["beats_s"]), "phase advance removes the would-be ten-second clock tick")
        check(math.isclose(next(t for t in epoch["beats_s"] if t >= 10), 10.5, abs_tol=1e-9), "declared quarter-cycle phase advance has independent known next tick")
    evaluation = evaluate_files([measurement_path], [reference_path], MetricConfig())
    (directory/name/"synthetic-evaluation.json").write_text(json.dumps(evaluation, indent=2, allow_nan=False)+"\n", encoding="utf-8")
    return data


def capacity_case(runner, directory, milliseconds, instrumented):
    command = [str(runner), "--comparison-capacity", "--synthetic", "--duration", str(milliseconds), "--output", str(directory/"capacity")]
    result = subprocess.run(command, capture_output=True, text=True, timeout=900, encoding="utf-8", errors="replace")
    (directory/"capacity.log").write_text(result.stdout+result.stderr, encoding="utf-8")
    check(result.returncode == 0, "actual all-method capacity run must complete")
    data = read(directory/"capacity"/"capacity.json")
    check(data["schema"] == "rhythm-capacity.v1" and "streams" not in data, "capacity is distinct from quality measurements")
    check(data["input_sha256"] == instrumented["input_sha256"] and data["processing_graph_sha256"] == instrumented["processing_graph_sha256"], "same actual PCM and graph required for capacity comparison")
    check(not data["profile"]["instrumented"] and data["profile"]["binary_sha256"] == instrumented["profile"]["binary_sha256"], "same executable with operation clocks disabled")
    check(data["telemetry"]["frame_cpu_us"] is None and data["telemetry"]["node_errors"] == 0, "capacity must not infer frame quantiles and must expose numerical failures")
    check(data["telemetry"]["analysis_frames"] == instrumented["telemetry"]["analysis_frames"], "all methods retain actual analysis coverage without observation callbacks")
    return data


def project_case(runner, directory, measurement):
    project = directory/"packet4096"/"graph.json"
    graph = read(project)["scene_graph"]
    command = [str(runner), "--project", str(project), "--synthetic", "--duration", "2500", "--port", "0",
               "--observe", f"{measurement['telemetry']['shared_pcm_rfft_node']}:0"]
    result = subprocess.run(command, capture_output=True, text=True, timeout=120, encoding="utf-8", errors="replace")
    output = result.stdout+result.stderr
    (directory/"project-roundtrip.log").write_text(output, encoding="utf-8")
    check(result.returncode == 0, "the complete serialized project must load through the same bounded research engine")
    diagnostics = [json.loads(line) for line in output.splitlines() if line.startswith('{"')]
    state = next(row for row in diagnostics if "node_stats" in row)
    stages = {row["node"]: row for row in state["node_stats"]}
    declared = {row["id"]: row for row in graph["nodes"]}
    required = {identity for identity, row in declared.items() if row["kind"] != "Reroute"}
    check(required <= stages.keys() <= declared.keys(), "every physical stage must remain; only declared routing aliases may be lowered")
    check(all(int(row["errors"]) == 0 for row in stages.values()), "project roundtrip must expose and reject numerical failures")
    frames = next(row["id"] for row in graph["nodes"] if row["kind"] == "FrameBuffer")
    fft = stages[measurement["telemetry"]["shared_pcm_rfft_node"]]
    check(int(fft["calls"]) > 0 and int(fft["calls"]) == int(stages[frames]["produced"]), "one real PCM RFFT per complete project frame")
    report = {"graph_nodes": len(declared), "physical_plan_nodes": len(stages), "fft_calls": int(fft["calls"]),
              "lowered_logical_aliases": [{"node": identity, "kind": declared[identity]["kind"]} for identity in declared if identity not in stages],
              "node_errors": 0, "passed": True}
    (directory/"project-roundtrip-report.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")


def discrete_option_cases(runner, directory):
    rejected = [("analysis-fs", "36000.5"), ("analysis-fft", "4096.5"),
                ("analysis-hop", "600.9"), ("packet-samples", "97.5"),
                ("analysis-hop", "4294967296"), ("analysis-rate", "0.000000001")]
    for ordinal, (option, value) in enumerate(rejected):
        destination = directory/f"rejected-discrete-{ordinal}"
        command = [str(runner), "--full-comparison", "--synthetic", "--duration", "1",
                   "--output", str(destination), f"--{option}", value]
        result = subprocess.run(command, capture_output=True, text=True, timeout=30, encoding="utf-8", errors="replace")
        check(result.returncode == 2 and not destination.exists(), f"invalid discrete option {option}={value} must reject before graph execution/artifact creation")
    command = [str(runner), "--comparison-catalog", "--analysis-fs", "36000", "--analysis-fft", "4096",
               "--analysis-hop", "600", "--packet-samples", "4096"]
    result = subprocess.run(command, capture_output=True, text=True, timeout=30, encoding="utf-8", errors="replace")
    check(result.returncode == 0 and json.loads(result.stdout)["schema"] == "rhythm-comparison-catalog.v1", "valid discrete integers retain catalog composition")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--milliseconds", type=int, default=12000)
    parser.add_argument("--capacity", action="store_true", help="Add a distinct compute-only capacity artifact in the coordinator's isolated execution window")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    args.out = Path(tempfile.mkdtemp(prefix="run-", dir=args.out))
    discrete_option_cases(args.runner, args.out)
    wide = run_case(args.runner, args.out, "packet4096", ["--packet-samples", "4096", "--comparison-family", "aubio"], args.milliseconds)
    project_case(args.runner, args.out, wide)
    narrow = run_case(args.runner, args.out, "packet97", ["--packet-samples", "97"], args.milliseconds)
    same_predictions(wide, narrow)
    check(all(row["selected"] == (row["family"] == "aubio") for row in wide["streams"]), "selection must leave every method executing and exported")
    eighty = run_case(args.runner, args.out, "analysis80", ["--analysis-rate", "80"], 2200)
    fractional = run_case(args.runner, args.out, "hop601", ["--analysis-hop", "601"], 2200)
    detrended = run_case(args.runner, args.out, "detrended", ["--comparison-config", str(REPOSITORY/"tests"/"fixtures"/"rhythm-comparison-detrend.json")], 2200)
    check(detrended["configuration"]["librosa"]["detrend"] and detrended["configuration"]["librosa"]["selected_acf_evidence"] == "complex_magnitude", "real CLI control must select accepted detrended evidence")
    check(all(row["configuration"]["detrend"] for row in detrended["catalog"]["methods"] if row["family"] == "librosa"), "every B row must expose its complete actual configuration")
    check(len({wide["profile"]["id"], eighty["profile"]["id"], fractional["profile"]["id"]}) == 3, "different physical analysis clocks require distinct profile identities")
    if args.capacity:
        capacity_case(args.runner, args.out, args.milliseconds, wide)
    report = {"schema": "rhythm-comparison-cli-tests.v1", "passed": True,
              "cases": ["discrete-options", "packet4096", "project-roundtrip", "packet97", "analysis80", "hop601", "detrended"],
              "claims": "actual graph execution, export semantics, packet equivalence and controlled-clock synthetic evaluation; no quality pass threshold or MCU performance claim"}
    (args.out/"test-report.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
    print(json.dumps(report))


if __name__ == "__main__":
    main()
