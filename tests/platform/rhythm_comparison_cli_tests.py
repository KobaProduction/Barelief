"""Actual common-runner integration scenarios; never fabricate measurements."""
import argparse
import hashlib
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

SAMPLE_RATE_OUTPUT = 65534
PROJECT_PACKETS = 3
PROJECT_PACKET_SAMPLES = 4096
# The retained wide run delivers nine complete 4096/600 windows after 48→36 kHz resampling.
PROJECT_FRAMES = 9
PROJECT_WATCHDOG_MS = 60000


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
            location = f"{a['family']}/{a['variant']} epoch {x['epoch']} observation {x['sequence']}"
            for key in ("status", "t_obs_s", "bpm", "snapshot_extent_s", "confidence"):
                check(x.get(key) == y.get(key), f"{location} exact {key}: {x.get(key)!r} != {y.get(key)!r}")
            for kind in ("onsets", "beats"):
                first = None if x.get(kind) is None else [(e["event_id"], e["t_event_s"]) for e in x[kind]]
                second = None if y.get(kind) is None else [(e["event_id"], e["t_event_s"]) for e in y[kind]]
                if first != second:
                    mismatch = next((pair for pair in zip(first or (), second or ()) if pair[0] != pair[1]), None)
                    lengths = tuple(None if events is None else len(events) for events in (first, second))
                    raise AssertionError(f"{location} exact {kind} mismatch: counts={lengths}, first differing event={mismatch}")


def madmom_peak_receipts(measurement):
    stream = next(row for row in measurement["streams"]
                  if (row["family"], row["variant"]) == ("madmom", "activation-peaks"))
    physical = next(row for row in stream["diagnostics"] if row["key"] == "onsets")
    published = {row["sequence"]: row for row in stream["frames"] if row["published_this_frame"]}
    # The exact C21 narrow run published this window and retained 12 peak indices
    # before the muted interval. The wide run computed the same number of
    # physical snapshots but dropped this one at the capture boundary.
    expected_indices = list(range(26, 357, 30))
    profile = measurement["profile"]
    expected_seconds = [index*profile["hop_samples"]/profile["sample_rate_hz"] for index in expected_indices]
    row = published.get(396)
    check(row is not None and row["status"] == "available" and row["snapshot_geometry"]["frames"] == 397
          and row["snapshot_geometry"]["history_origin_s"] == 0, "the previous missing Madmom refresh must be available on its original window")
    check([event["t_event_s"] for event in row["onsets"]] == expected_seconds,
          "Madmom observation 396 must retain the exact archived reference peak coordinates")
    check(len(published) == physical["publications"] == 60 and physical["unavailable"] == physical["errors"] == 0,
          "each real Madmom snapshot publication must have exactly one available capture receipt")
    check(all(r["status"] == "available" and r["publication_lineage"] and isinstance(r.get("onsets"), list)
              for r in published.values()), "each Madmom snapshot exposes its actual lineage and event payload")
    return {"published_observations": list(published), "reference_observation": 396, "reference_peaks_s": expected_seconds}


def run_wide(runner, directory, milliseconds):
    return run_case(runner, directory, "packet4096", ["--packet-samples", "4096", "--comparison-family", "aubio"], milliseconds)


def check_packet_equivalence(runner, directory, milliseconds, wide):
    narrow = run_case(runner, directory, "packet97", ["--packet-samples", "97"], milliseconds)
    same_predictions(wide, narrow)
    check(all(row["selected"] == (row["family"] == "aubio") for row in wide["streams"]),
          "selection must leave every method executing and exported")
    if milliseconds == 12000:
        first, second = madmom_peak_receipts(wide), madmom_peak_receipts(narrow)
        check(first == second, "both packet modes must export every Madmom snapshot at the same observation")
        return first
    return None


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


def prefixed_row(output, prefix):
    for line in output.splitlines():
        if line.startswith(prefix):
            return json.loads(line[len(prefix):])
    raise AssertionError(f"Missing {prefix!r} receipt in project-roundtrip.log")


def project_execution(runner, directory, project, frame_node, fft_node, fft_output):
    endpoint = f"{fft_node}:0"
    command = [str(runner), "--project", str(project), "--synthetic", "--duration", str(PROJECT_WATCHDOG_MS),
               "--project-pcm-packets", str(PROJECT_PACKETS), "--project-frame-proof", f"{frame_node}:{PROJECT_FRAMES}",
               "--dsp-workers", "4", "--port", "0", "--observe", endpoint]
    result = subprocess.run(command, capture_output=True, text=True, timeout=120, encoding="utf-8", errors="replace")
    output = result.stdout+result.stderr
    (directory/"project-roundtrip.log").write_text(output, encoding="utf-8")
    receipt = prefixed_row(output, "Finite project PCM ")
    probe = prefixed_row(output, "Observed output ")
    pcm = prefixed_row(output, "Observed native PCM ")
    check(result.returncode == 0 and receipt["reason"] is None,
          f"serialized project exited {result.returncode} with finite PCM receipt {receipt} and probe {probe}")
    scheduler = receipt["scheduler"]
    check(receipt["expected_packets"] == receipt["submitted_packets"] == int(scheduler["pcm_settled_packets"]) == PROJECT_PACKETS
          and receipt["packet_samples"] == PROJECT_PACKET_SAMPLES, "exact native PCM packet budget must be submitted and settled")
    zero = ("pcm_pending_packets", "pcm_dropped_samples", "failed", "cancelled", "stale", "rejected", "dropped_samples", "dropped_packets")
    check(not scheduler["admission_closed"] and all(int(scheduler[key]) == 0 for key in zero)
          and int(scheduler["accepted"]) >= int(scheduler["terminal"]) > 0, "the finite PCM must settle without loss or failed work")
    expected_shape = [int(axis["maximum"]["decimal"]) for axis in fft_output["contract"]["shape"]["extents"]]
    check(probe["enabled"] and probe["endpoint"] == endpoint and probe["nonempty"] == probe["available"] == PROJECT_FRAMES
          and probe["last_shape"] == expected_shape and isinstance(probe["first_value"], (int, float))
          and math.isfinite(probe["first_value"]), "the actual delivered RFFT observer must have the declared nonempty finite payload")
    diagnostics = [json.loads(line) for line in output.splitlines() if line.startswith('{"')]
    state = next(row for row in diagnostics if "prepared_stages" in row and int(row["prepared_stage_graph_revision"]) > 0)
    queues = state["pcm_packet_queues"]
    check(len(queues) == 1 and int(queues[0]["accepted_samples"]) == PROJECT_PACKETS*PROJECT_PACKET_SAMPLES
          and int(queues[0]["discontinuities"]) == 1
          and all(int(queues[0][key]) == 0 for key in ("queued_samples", "queued_packets", "dropped_samples", "overflow_packets")),
          "the one native source must retain every sample and only its initial discontinuity")
    ready = state["ready_tasks"]
    check(ready["compute_workers"] == 4 and int(ready["failed_deferred_commits"]) == int(ready["dropped_pcm_packets"]) == 0,
          "the committed physical-stage snapshot must belong to the real four-worker run")
    check(int(state["queues"]["transport_frame_drops"]) == 0, "the native and RFFT tap deliveries must retain their complete payloads")
    return state, receipt, probe, pcm


def project_lineage(state, clock_frame, probe, pcm):
    parameters = {row["key"]: int(row["value"]["decimal"]) for row in clock_frame["parameters"]["values"]}
    frames = probe["lineage"]
    check(pcm["continuous"] and frames["continuous"] and frames["count"] == PROJECT_FRAMES and pcm["count"] == PROJECT_PACKETS,
          "actual source and observer receipts must have one contiguous sequence and sample grid")
    check(int(frames["graph_revision"]) == int(pcm["graph_revision"]) == int(state["prepared_stage_graph_revision"]) > 0
          and frames["epoch"] == pcm["epoch"], "causal receipts and physical counters must belong to the same applied graph")
    check(all(int(frames["first"][key]) == int(pcm["first"][key]) > 0 for key in ("producer_epoch", "generation")),
          "the observed windows must retain their actual native PCM producer")
    check(pcm["first"]["sample_begin"] == frames["first"]["sample_begin"] == 0
          and pcm["last"]["sample_begin"] == (PROJECT_PACKETS-1)*PROJECT_PACKET_SAMPLES
          and int(pcm["first"]["sample_count"]) == int(pcm["sample_step"]) == PROJECT_PACKET_SAMPLES,
          "native PCM receipts must exactly cover the generated physical prefix")
    check(int(frames["first"]["sample_count"]) == parameters["size"]
          and int(frames["sample_step"]) == parameters["hop_samples"]
          and frames["last"]["sample_begin"] == (PROJECT_FRAMES-1)*parameters["hop_samples"]
          and int(frames["first"]["source_sequence"]) == 2 and int(frames["last"]["source_sequence"]) == PROJECT_PACKETS,
          "all nine complete FFT windows must use the declared frame grid and final native input packet")


def project_case(runner, directory, project, fft_node):
    graph = read(project)["scene_graph"]
    declared = {row["id"]: row for row in graph["nodes"]}
    check(declared[fft_node]["kind"] == "RealFourier", "the serialized observed node is the real RFFT")
    fft_output = next(row for row in declared[fft_node]["outputs"] if row["id"] == 0)
    frame = next(row for row in graph["nodes"] if row["kind"] == "FrameBuffer")
    state, receipt, probe, pcm = project_execution(runner, directory, project, frame["id"], fft_node, fft_output)
    project_lineage(state, frame, probe, pcm)
    stages = {row["node"]: row for row in state["node_stats"]}
    prepared = {row["node"]: row for row in state["prepared_stages"]}
    aliases = {identity for identity, row in declared.items() if row["kind"] == "Reroute"}
    metadata_outputs = {(identity, port["id"]) for identity, row in declared.items()
                        for port in row["outputs"] if port["id"] == SAMPLE_RATE_OUTPUT}
    lowered_metadata = {}
    check(len(prepared) == len(state["prepared_stages"]), "there is one inventory row per actual prepared stage")
    check(declared.keys() - prepared.keys() == aliases, "every physical stage remains and logical routing aliases are lowered")
    for identity, row in prepared.items():
        if identity in declared:
            check(row["kind"] == declared[identity]["kind"] and row["origin"] == "configured"
                  and "metadata_output" not in row, f"prepared stage {identity} retains its declared origin and operation")
        else:
            check(row["origin"] == "metadata_literal" and row["kind"] == "Number",
                  f"the default project has no undeclared physical stage except lowered metadata literals: {row}")
            output = row["metadata_output"]
            endpoint = (output["node"], output["port"])
            check(endpoint in metadata_outputs and endpoint not in lowered_metadata,
                  f"prepared metadata literal {identity} must be the sole replacement of a declared sample-rate output")
            lowered_metadata[endpoint] = identity
    check(lowered_metadata.keys() == metadata_outputs and metadata_outputs,
          "each declared sample-rate output is backed by exactly one actual prepared literal")
    check(stages.keys() == prepared.keys(), "actual quiescent counters seed the live report for every prepared stage")
    check(all(isinstance(row.get("counters_current"), bool) for row in stages.values()),
          "live prepared-stage inventory marks the freshness of real committed counters")
    check(all(int(row["errors"]) == 0 for row in stages.values()), "project roundtrip must expose and reject numerical failures")
    fft, frame_counts = stages[fft_node], stages[frame["id"]]
    check(fft["counters_current"] and frame_counts["counters_current"]
          and int(fft["calls"]) == int(frame_counts["produced"]) == PROJECT_FRAMES,
          "one real PCM RFFT per complete project frame, from current counters")
    report = {"project_sha256": hashlib.sha256(project.read_bytes()).hexdigest(), "graph_nodes": len(declared),
              "physical_plan_nodes": len(prepared), "fft_calls": int(fft["calls"]),
              "cached_counter_nodes": [identity for identity, row in stages.items() if not row["counters_current"]],
              "lowered_logical_aliases": [{"node": identity, "kind": declared[identity]["kind"]} for identity in sorted(aliases)],
              "lowered_metadata_literals": [{"node": identity, "metadata_output": {"node": endpoint[0], "port": endpoint[1]}}
                                            for endpoint, identity in sorted(lowered_metadata.items())],
              "pcm_receipt": receipt, "native_pcm": pcm, "observer": probe, "node_errors": 0, "passed": True}
    (directory/"project-roundtrip-report.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")


def discrete_option_cases(runner, directory):
    rejected = [("analysis-fs", "36000.5"), ("analysis-fft", "4096.5"),
                ("analysis-hop", "600.9"), ("packet-samples", "97.5"),
                ("analysis-hop", "4294967296"), ("analysis-rate", "0.000000001"),
                ("comparison-workers", "0"), ("comparison-workers", "17"), ("comparison-workers", "1.5")]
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


def check_generic_trace(data, workers):
    tasks = {}
    for event in data["ready_task_trace"]:
        phase = event["phase"]
        if phase not in ("ready", "start", "finish", "commit", "discard"):
            continue
        key = (event["node"], event["task_ticket"], event["slot_generation"])
        tasks.setdefault(key, []).append(event)
    check(tasks, "generic graph must expose actual prepared tasks")
    intervals = []
    for identity, events in tasks.items():
        check([event["phase"] for event in events] == ["ready", "start", "finish", "commit"],
              f"every accepted task acknowledges once: {identity}")
        times = [int(event["monotonic_nanoseconds"]) for event in events]
        check(times == sorted(times), "task ownership phases preserve publication order")
        workspaces = {event["workspace_id"] for event in events}
        check(all(event["execution_capability_known"] and event["backend_participants"] == 1
                  and event["workspace_policy"] in ("per_invocation", "exclusive_node") for event in events),
              "every worker task uses an admitted single-participant execution capability")
        check(len(workspaces) == 1 and int(events[1]["workspace_id"]) > 0,
              "task phases retain the same actual prepared workspace identity")
        causal = events[1]["causal_ticket"] if events[1]["causal_scope"] == "analysis_window" else None
        intervals.append((times[1], times[2], identity[0], causal,
                          events[1]["workspace_id"], events[1]["workspace_policy"], events[1]["independent_invocations"]))
    positive = [item for item in intervals if item[1] > item[0]]
    check(positive, "trace contains measured computing intervals")
    sweep = sorted([(item[0], 1) for item in positive] + [(item[1], -1) for item in positive])
    active = maximum = 0
    for _, change in sweep:
        active += change
        maximum = max(maximum, active)
    check(maximum <= workers, "actual simultaneous kernels respect computing budget")
    per_node, per_workspace = {}, {}
    for interval in intervals:
        per_node.setdefault(interval[2], []).append(interval)
        per_workspace.setdefault(interval[4], []).append(interval)
    for workspace, values in per_workspace.items():
        values.sort()
        check(all(left[1] <= right[0] for left, right in zip(values, values[1:])),
              f"one writer per actual prepared workspace: {workspace}")
    for node, values in per_node.items():
        policies = {(value[5], value[6]) for value in values}
        check(len(policies) == 1, f"node capability is stable: {node}")
        policy, independent = next(iter(policies))
        if policy == "per_invocation" and independent:
            continue
        values.sort()
        check(all(left[1] <= right[0] for left, right in zip(values, values[1:])),
              f"exclusive prepared node workspace has one writer: {node}")
    cross_frame, live = 0, []
    for interval in sorted(intervals):
        live = [previous for previous in live if previous[1] > interval[0]]
        if interval[1] > interval[0]:
            cross_frame += sum(previous[3] is not None and interval[3] is not None
                               and previous[3] != interval[3] for previous in live)
            live.append(interval)
    check(workers == 1 or cross_frame > 0, "generic graph exhibits natural cross-frame kernel interval overlap")
    return {"compute_workers": workers, "tasks": len(tasks), "max_computing": maximum, "cross_frame_interval_overlaps": cross_frame}


def ready_pilot(runner, directory):
    sequential = run_case(runner, directory, "scheduler-serial", ["--comparison-serial"], 700)
    check(not sequential["ready_task_trace"], "serial oracle uses synchronous Core path")
    natural = []
    for workers in (1, 2, 4):
        parallel = run_case(runner, directory, f"scheduler-{workers}",
                            ["--comparison-workers", str(workers)], 700)
        same_predictions(sequential, parallel)
        check(parallel["profile"]["compute_workers"] == workers,
              "runner reports computing workers separately from coordinator")
        for baseline, actual in zip(sequential["streams"], parallel["streams"]):
            for before, after in zip(baseline["frames"], actual["frames"]):
                for key in ("observation_lineage", "publication_lineage", "published_this_frame", "last_publication_s"):
                    check(before[key] == after[key],
                          f"{baseline['family']}/{baseline['variant']} observation {before['sequence']} worker {workers} "
                          f"exact {key}: {before[key]!r} != {after[key]!r}")
                check(after["t_available_s"] >= after["t_obs_s"],
                      "delayed availability cannot precede its signal observation")
        natural.append(check_generic_trace(parallel, workers))
    (directory / "scheduler-trace-summary.json").write_text(json.dumps(natural, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--milliseconds", type=int, default=12000)
    parser.add_argument("--capacity", action="store_true", help="Add a distinct compute-only capacity artifact in the coordinator's isolated execution window")
    parser.add_argument("--parallel-scheduler", "--ready-pilot", dest="ready_pilot", action="store_true", help="Compare serial oracle and 1, 2, 4 computing workers on all methods")
    parser.add_argument("--project-roundtrip-only", action="store_true", help="Check the live output and prepared inventory of the wide FullComparison project")
    parser.add_argument("--packet-equivalence-only", action="store_true", help="Check the real 12-second packet4096/97 measurements and Madmom snapshot receipts")
    parser.add_argument("--project", type=Path, help="Use a retained packet4096 graph with --project-roundtrip-only")
    parser.add_argument("--project-fft-node", type=int, help="Shared PCM RFFT node from the retained wide-run measurement")
    args = parser.parse_args()
    if (args.project is None) != (args.project_fft_node is None) or (args.project and not args.project_roundtrip_only):
        parser.error("--project and --project-fft-node require each other and --project-roundtrip-only")
    if args.packet_equivalence_only and (args.milliseconds != 12000 or args.ready_pilot or args.project_roundtrip_only or args.capacity):
        parser.error("--packet-equivalence-only runs only the exact 12000 ms packet4096/97 pair")
    args.out.mkdir(parents=True, exist_ok=True)
    args.out = Path(tempfile.mkdtemp(prefix="run-", dir=args.out))
    if args.project_roundtrip_only:
        project, fft_node = args.project, args.project_fft_node
        if project is None:
            short = run_case(args.runner, args.out, "packet4096", ["--packet-samples", "4096", "--comparison-family", "aubio"], 700)
            project, fft_node = args.out/"packet4096"/"graph.json", short["telemetry"]["shared_pcm_rfft_node"]
        project_case(args.runner, args.out, project, fft_node)
        print((args.out/"project-roundtrip-report.json").read_text(encoding="utf-8"))
        return
    if args.ready_pilot:
        ready_pilot(args.runner, args.out)
        print(json.dumps({"schema": "rhythm-parallel-scheduler-tests.v1", "passed": True, "compute_workers": [1, 2, 4]}))
        return
    if args.packet_equivalence_only:
        wide = run_wide(args.runner, args.out, args.milliseconds)
        peaks = check_packet_equivalence(args.runner, args.out, args.milliseconds, wide)
        report = {"schema": "rhythm-packet-equivalence-tests.v1", "passed": True, "packet_samples": [4096, 97],
                  "input_sha256": wide["input_sha256"], "madmom_activation_peaks": peaks}
        evidence = json.dumps(report, indent=2)+"\n"
        (args.out/"packet-equivalence-report.json").write_text(evidence, encoding="utf-8")
        print(evidence, end="")
        return
    discrete_option_cases(args.runner, args.out)
    wide = run_wide(args.runner, args.out, args.milliseconds)
    project_case(args.runner, args.out, args.out/"packet4096"/"graph.json", wide["telemetry"]["shared_pcm_rfft_node"])
    check_packet_equivalence(args.runner, args.out, args.milliseconds, wide)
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
