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
    check(len(measurement.streams) == len(data["catalog"]["methods"]) == 73, "all 73 catalog observations required")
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


def trace_identity(event):
    return tuple(event[key] for key in ("graph_revision", "epoch", "producer_epoch", "generation",
                                        "sequence", "source_sequence", "timestamp_ticks"))


def invocation_frames(data, node):
    frames = {}
    for row in data["operation_invocations"]:
        if row["stage_id"] != f"node/{node}" or row["analysis_sequence"] is None:
            continue
        key = tuple(row[field] for field in ("graph_revision", "epoch", "producer_epoch", "generation",
                                             "publication_sequence", "source_sequence", "timestamp_ticks"))
        check(key not in frames, "one attributed operation invocation per exact publication identity")
        frames[key] = row["analysis_sequence"]
    return frames


def correlate_fft(data, events, tasks):
    telemetry = data["telemetry"]
    node = telemetry["shared_pcm_rfft_node"]
    fft_invocations = invocation_frames(data, node)
    task_invocations = invocation_frames(data, telemetry["ready_task_node"])
    fft = {}
    for event in events:
        check(event["node"] == node, "trace comes from the shared PCM RFFT")
        identity = trace_identity(event)
        check(identity in fft_invocations,
              "kernel edge matches an actual analysis frame invocation")
        fft.setdefault(identity, []).append(
            (event["phase"], int(event["monotonic_nanoseconds"])))
    check(len(fft) == telemetry["analysis_frames"], "one actual shared RFFT per analysis frame")
    fft_intervals = {}
    for identity, rows in fft.items():
        check([phase for phase, _ in rows] == ["fft_enter", "fft_exit"], "paired FFT kernel edges carry one frame identity")
        check(rows[0][1] <= rows[1][1], "FFT kernel interval is ordered")
        fft_intervals[fft_invocations[identity]] = (identity[:4], rows[0][1], rows[1][1])
    check(len(fft_intervals) == len(fft), "each FFT pair belongs to one distinct analysis frame")
    check(all(identity in task_invocations for identity in tasks),
          "each ready task belongs to its actual triggering analysis frame")
    return {identity: fft_intervals[ordinal + 1] for identity, ordinal in task_invocations.items()
            if identity in tasks and ordinal + 1 in fft_intervals
            and fft_intervals[ordinal + 1][0] == identity[:4]}


def check_ready_trace(data, threads):
    telemetry = data["telemetry"]
    node = telemetry["ready_task_node"]
    check(data["profile"]["ready_task_workers"] == threads - 1, "one shared DSP thread budget")
    check(node is not None and telemetry["dropped_ready_task_packets"] == 0, "offline ready mode waits instead of dropping")
    check(telemetry["failed_ready_task_commits"] == 0, "all deferred computations committed successfully")
    tasks = {}
    committed = []
    fft_events = []
    for event in data["ready_task_trace"]:
        phase = event["phase"]
        if phase in ("fft_enter", "fft_exit"):
            fft_events.append(event)
            continue
        check(event["node"] == node and event["port"] == 0, "only the explicit independent tempogram may be offloaded")
        identity = trace_identity(event)
        tasks.setdefault(identity, []).append((phase, int(event["monotonic_nanoseconds"])))
        if phase == "commit":
            committed.append(identity)
    check(len(tasks) >= 2 and committed == list(tasks), "all ready snapshots are committed in submission order at EOF")
    for rows in tasks.values():
        check([phase for phase, _ in rows] == ["ready", "start", "finish", "commit"], "ready trace captures one complete task lifecycle")
        check([time for _, time in rows] == sorted(time for _, time in rows), "task clocks are monotonic")
    return tasks, correlate_fft(data, fft_events, tasks)


def selected_tempogram(data):
    return next(stream for stream in data["streams"]
                if (stream["family"], stream["variant"]) == ("librosa", "fourier-tempogram"))


def check_pilot_parity(sequential, parallel):
    check(parallel["processing_graph_sha256"] == sequential["processing_graph_sha256"],
          "ready pilot compares the same admitted processing graph")
    same_predictions(sequential, parallel)
    baseline, comparison = selected_tempogram(sequential), selected_tempogram(parallel)
    check(comparison["diagnostics"] == baseline["diagnostics"], "selected tempogram port diagnostics are equivalent")
    for before, after in zip(baseline["frames"], comparison["frames"]):
        for key in ("observation_lineage", "publication_lineage", "published_this_frame", "last_publication_s"):
            check(before[key] == after[key], f"ordered ready commits preserve tempogram {key}")


def controlled_overlap(runner, directory, options, baseline):
    extra = [*options, "--comparison-threads", "2", "--comparison-controlled-overlap"]
    data = run_case(runner, directory, "ready-controlled", extra, 700)
    check_pilot_parity(baseline, data)
    tasks, next_fft = check_ready_trace(data, 2)
    check(len(next_fft) == len(tasks), "every controlled-run batch has its own next FFT")
    evidence = data["controlled_overlap"]
    check(data["profile"]["controlled_overlap"] and evidence["witnessed"] and not evidence["timed_out"],
          "controlled witness records both genuine numerical checkpoints")
    selected = [identity for identity in tasks if identity[4] == evidence["task_sequence"]]
    check(len(selected) == 1 and selected[0] in next_fft, "controlled task has one actual next FFT on its own lineage")
    identity = selected[0]
    _, fft_entry, fft_exit = next_fft[identity]
    completed_first = int(evidence["first_row_completed_nanoseconds"])
    completed_last = int(evidence["last_row_completed_nanoseconds"])
    check(tasks[identity][1][1] <= completed_first < fft_entry < fft_exit < completed_last <= tasks[identity][2][1],
          "in-progress worker performs genuine tempogram rows on both sides of the exact actual FFT for frame N+1")
    controlled_timeout(runner, directory, extra)


def controlled_timeout(runner, directory, extra):
    # This input reaches analysis frame 13 but ends before the next FFT.
    target = directory / "ready-controlled-timeout"
    command = [str(runner), "--full-comparison", "--synthetic", "--duration", "323",
               "--output", str(target), *extra]
    result = subprocess.run(command, capture_output=True, text=True, timeout=45, encoding="utf-8", errors="replace")
    (directory / "ready-controlled-timeout.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    check(result.returncode == 3, "missing successor must fail the diagnostic and exit")
    data = read(target / "measurements.json")
    evidence = data["controlled_overlap"]
    check(not data["complete"] and data["processing_status"] == 0 and evidence["timed_out"] and not evidence["witnessed"],
          "controlled timeout is a proof failure, while bounded numerical drain succeeds")
    check(data["telemetry"]["analysis_frames"] == evidence["task_sequence"] == 13
          and int(evidence["first_row_completed_nanoseconds"]) > 0,
          "EOF timer actually released a worker active at the numerical checkpoint")
    tasks, next_fft = check_ready_trace(data, 2)
    check(all(identity[4] != evidence["task_sequence"] for identity in next_fft) and len(tasks) == 2,
          "no successor was available and both deferred jobs still committed")


def ready_pilot(runner, directory):
    # Keep the shared PCM fixture and analysis cadence, while stressing the
    # selected Fourier batch with a 2,049-sample onset-grid window.
    config = directory / "ready-overlap-config.json"
    config.write_text(json.dumps({"schema": "rhythm-comparison-config.v1",
                                  "librosa": {"history_seconds": 4, "tempogram_seconds": 34.14}}),
                      encoding="utf-8")
    options = ["--comparison-config", str(config)]
    sequential = run_case(runner, directory, "ready-sequential", [*options, "--comparison-threads", "1"], 700)
    check(not sequential["ready_task_trace"] and sequential["controlled_overlap"] is None,
          "one thread is the original sequential path")
    natural = {}
    for threads in (2, 4):
        parallel = run_case(runner, directory, f"ready-{threads}", [*options, "--comparison-threads", str(threads)], 700)
        check(parallel["controlled_overlap"] is None, "natural trace does not coordinate dispatcher and worker")
        check_pilot_parity(sequential, parallel)
        tasks, next_fft = check_ready_trace(parallel, threads)
        check(len(next_fft) == len(tasks), "every natural-run batch has its own next FFT")
        natural[threads] = [max(0, min(end, tasks[identity][2][1]) - max(start, tasks[identity][1][1]))
                            for identity, (_, start, end) in next_fft.items()]
    (directory / "natural-overlap-ns.json").write_text(json.dumps(natural, indent=2) + "\n", encoding="utf-8")
    controlled_overlap(runner, directory, options, sequential)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--milliseconds", type=int, default=12000)
    parser.add_argument("--capacity", action="store_true", help="Add a distinct compute-only capacity artifact in the coordinator's isolated execution window")
    parser.add_argument("--ready-pilot", action="store_true", help="Compare 1, 2 and 4 total DSP threads on the same short input")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    args.out = Path(tempfile.mkdtemp(prefix="run-", dir=args.out))
    if args.ready_pilot:
        ready_pilot(args.runner, args.out)
        print(json.dumps({"schema": "rhythm-ready-pilot-tests.v1", "passed": True, "threads": [1, 2, 4]}))
        return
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
