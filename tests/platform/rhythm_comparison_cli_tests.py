"""Actual common-runner integration scenarios; never fabricate measurements."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

REPOSITORY = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY / "tools" / "rhythm"))
from measurement import load_measurement, load_reference, MetricConfig  # noqa: E402
from measurement._aubio_context_timing import aubio_context_timing  # noqa: E402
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


def exact_optional_counter(value):
    check(value is None or (isinstance(value, str) and value.isascii() and value.isdecimal()),
          "resource counters must be exact decimal strings or null")
    return None if value is None else int(value)


def validate_process_cpu(resource):
    cpu = resource["cpu"]
    check(cpu["metric_kind"] == "process_kernel_plus_user_cpu" and cpu["unit"] == "ns", "CPU metric scope and unit")
    first, last, delta = [exact_optional_counter(cpu[key]) for key in ("first_ns", "last_ns", "delta_ns")]
    provider = resource["provider"]["cpu"]
    reason = ("unsupported_platform" if provider == "unsupported" else
              "both_samples_unavailable" if first is None and last is None else
              "first_sample_unavailable" if first is None else
              "last_sample_unavailable" if last is None else
              "counter_decreased" if last < first else None)
    expected = "available" if reason is None else "invalid_counter_order" if reason == "counter_decreased" else "unsupported_or_query_failed"
    check(cpu["availability"] == expected and cpu["reason"] == reason, "deterministic CPU availability semantics")
    check(delta == (last-first if reason is None else None), "independent exact integer CPU subtraction including valid zero")
    check(cpu["boundary_order"] == "memory.before_process > steady.started > optional_causal.begin > cpu.first > process.ingest_and_eof_drain > cpu.last > steady.finished > optional_causal.end_and_stack_queries > memory.after_eof_drain_before_report > report.encoding_and_writes", "frozen processing boundary order")


def validate_process_memory(resource):
    memory = resource["memory"]
    check(memory["unit"] == "bytes" and memory["current_scope"] == "snapshot" and
          memory["peak_scope"] == "process_start_through_snapshot", "memory snapshot and lifetime scopes differ")
    for boundary in ("before_process", "after_eof_drain_before_report"):
        snapshot = memory[boundary]
        values = [exact_optional_counter(snapshot[key]) for key in ("working_set_bytes", "lifetime_peak_working_set_bytes", "private_commit_bytes", "lifetime_peak_private_commit_bytes")]
        if snapshot["availability"] == "available":
            check(snapshot["reason"] is None and all(value is not None for value in values), "valid memory snapshot has all four metrics")
            check(values[0] <= values[1] and values[2] <= values[3], "Windows current resident/commit do not exceed respective lifetime peaks")
        else:
            check(snapshot["availability"] == "unsupported_or_query_failed" and all(value is None for value in values), "one unavailable query nulls every memory metric")
            check(snapshot["reason"] == ("unsupported_platform" if resource["provider"]["memory"] == "unsupported" else "query_failed"), "unsupported/query-failed reasons remain distinct")


def validate_process_resources(data):
    resource = data["process_resources"]
    check(resource["schema"] == "rhythm-process-resources.v1" and resource["platform"] in ("windows", "linux", "other"), "stable process resource schema/platform")
    check(exact_optional_counter(resource["process_id"]) > 0, "actual measured process identity")
    check(resource["graph_peak_ram_complete"] is False and resource["mcu_ram_admissible"] is None, "explicit graph/MCU memory coverage guards")
    validate_process_cpu(resource)
    validate_process_memory(resource)
    if "thread_observation" in data:
        threads, cpu = data["thread_observation"], resource["cpu"]
        check([threads[key] for key in ("process_cpu_first_ns", "process_cpu_last_ns", "process_cpu_delta_ns")] ==
              [cpu[key] for key in ("first_ns", "last_ns", "delta_ns")], "causal report reuses the same Session CPU snapshots")


def validate(path, recorded_method=None):
    data = read(path)
    validate_process_resources(data)
    measurement = load_measurement(data)
    telemetry = data["telemetry"]
    frames = telemetry["analysis_frames"]
    check(data["complete"] and data["processing_status"] == 0, "actual run must complete")
    check(frames > 0, "actual analysis frames required")
    check(len(data["catalog"]["methods"]) == 73, "complete catalog required")
    if recorded_method is None:
        check({s.family for s in measurement.streams} == {"librosa", "aubio", "btrack", "madmom", "essentia"}, "all five families required")
        check(len(measurement.streams) == 73, "all 73 catalog observations required")
    else:
        check([(s.family, s.variant) for s in measurement.streams] == [recorded_method],
              "selected capture must expose exactly the requested stream")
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


def run_case(runner, directory, name, extra, milliseconds, recorded_method=None):
    command = [str(runner), "--full-comparison", "--synthetic", "--duration", str(milliseconds),
               "--output", str(directory/name), *extra]
    result = subprocess.run(command, capture_output=True, text=True, timeout=900, encoding="utf-8", errors="replace")
    (directory/f"{name}.log").write_text(result.stdout+result.stderr, encoding="utf-8")
    check(result.returncode == 0, f"{name} exited {result.returncode}; see scenario log")
    measurement_path = directory/name/"measurements.json"
    data = validate(measurement_path, recorded_method)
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


def capture_selection_cases(runner, directory):
    family, variant = method = ("btrack", "positive-complex-difference")
    mark = ["--comparison-family", family, "--comparison-variant", variant]
    input_options = ["--comparison-serial", "--packet-samples", "4096"]
    baseline = run_case(runner, directory, "capture-all", [*input_options, *mark], 700)
    selected = run_case(runner, directory, "capture-selected", [*input_options, *mark, "--comparison-capture-selected"], 700, method)
    check(selected["catalog"] == baseline["catalog"] and selected["processing_graph_sha256"] == baseline["processing_graph_sha256"],
          "recording selection leaves all catalog routes and the processing graph unchanged")
    check(selected["input_sha256"] == baseline["input_sha256"] and selected["processed_extents"] == baseline["processed_extents"],
          "same PCM content and complete accepted extent")
    check(selected["profile"]["stream_capture"] == {"scope": "selected_method", "family": family, "variant": variant,
                                                    "method_failure_attribution": "recorded_method_only"},
          "persist selective observation scope separately from computation")
    original = next(row for row in baseline["streams"] if (row["family"], row["variant"]) == method)
    actual, = selected["streams"]
    check(actual["selected"] and original["selected"], "marking a method alone keeps it among all 73 streams")
    check({k: v for k, v in actual.items() if k != "frames"} == {k: v for k, v in original.items() if k != "frames"},
          "selected endpoint diagnostics and configuration remain identical")
    def comparable_frame(frame):
        return {key: value for key, value in frame.items() if key != "commit_observed_monotonic_nanoseconds"}
    check([comparable_frame(row) for row in actual["frames"]] == [comparable_frame(row) for row in original["frames"]],
          "the retained stream preserves actual numerical outputs, lineage and accepted PCM frontiers")
    def work(data):
        return [(row["node"], {key: row.get("measured", {}).get(key) for key in ("calls", "produced", "errors")})
                for row in data["telemetry"]["physical_stage_ledger"]]
    check(work(selected) == work(baseline), "the same physical methods still execute with the same invocation/status counts")
    reserved = "known_external_vector_reservation_bytes"
    check(selected["resources"][reserved] < baseline["resources"][reserved],
          "selected capture saves actual charged storage")
    for label, options, expected in (
        ("partial", ["--comparison-family", family], "exact family and variant"),
        ("absent", ["--comparison-family", family, "--comparison-variant", "unknown-variant"], "absent from the catalog"),
        ("capacity", ["--comparison-capacity", *mark], "requires an instrumented run"),
    ):
        output = directory/("capture-invalid-"+label)
        command = [str(runner), "--full-comparison", "--synthetic", "--duration", "700",
                   "--output", str(output), "--comparison-capture-selected", *options]
        result = subprocess.run(command, capture_output=True, timeout=120, text=True, encoding="utf-8", errors="replace")
        (directory/f"capture-invalid-{label}.log").write_text(result.stdout+result.stderr, encoding="utf-8")
        check(result.returncode == 2 and expected in result.stderr and not output.exists(),
              f"invalid {label} recording selection must reject before any artifact or processing")
    report = {"schema": "rhythm-comparison-capture-selection-tests.v1", "passed": True, "recorded_method": method,
              "common_rows": len(actual["frames"]), "catalog_methods": len(selected["catalog"]["methods"]),
              "unfiltered_reserved_bytes": baseline["resources"][reserved], "selected_reserved_bytes": selected["resources"][reserved]}
    return report, baseline


def capacity_case(runner, directory, milliseconds, instrumented):
    command = [str(runner), "--comparison-capacity", "--synthetic", "--duration", str(milliseconds), "--output", str(directory/"capacity")]
    result = subprocess.run(command, capture_output=True, text=True, timeout=900, encoding="utf-8", errors="replace")
    (directory/"capacity.log").write_text(result.stdout+result.stderr, encoding="utf-8")
    check(result.returncode == 0, "actual all-method capacity run must complete")
    data = read(directory/"capacity"/"capacity.json")
    validate_process_resources(data)
    check(data["schema"] == "rhythm-capacity.v1" and "streams" not in data, "capacity is distinct from quality measurements")
    check(data["input_sha256"] == instrumented["input_sha256"] and data["processing_graph_sha256"] == instrumented["processing_graph_sha256"], "same actual PCM and graph required for capacity comparison")
    check(not data["profile"]["instrumented"] and data["profile"]["binary_sha256"] == instrumented["profile"]["binary_sha256"], "same executable with operation clocks disabled")
    check(data["telemetry"]["frame_cpu_us"] is None and data["telemetry"]["node_errors"] == 0, "capacity must not infer frame quantiles and must expose numerical failures")
    check(data["telemetry"]["analysis_frames"] == instrumented["telemetry"]["analysis_frames"], "all methods retain actual analysis coverage without observation callbacks")
    check(data["processed_extents"] == instrumented["processed_extents"] and data["complete"] and data["processing_status"] == 0, "same actual accepted/intended sample extents and successful drain")
    check(data["telemetry"]["operation_samples"] == 0 and "ready_task_trace" not in data and "causal_observation" not in data, "CPU boundary queries do not enable trace arrays, callbacks or operation clocks")
    return data


def accepted_pcm_observations(data):
    observed = data["causal_observation"]
    sources = observed["source_acceptance"]
    packets = {p["ingress_ticket"]: p for p in data["packet_timings"] if p["ingress_accepted"]}
    receipts = {r["ingress_ticket"]: r for r in sources["records"]}
    check(len(sources["records"]) == len(receipts) == len(packets) == sources["known_packets"]
          and receipts.keys() == packets.keys() and sources["truncated_callbacks"] == sources["missing_or_incompatible_packets"] == 0,
          "all actual PCM acceptances bind to exactly one retained RAW ticket")
    for ticket, receipt in receipts.items():
        packet = packets[ticket]
        check((receipt["node"], receipt["port"], receipt["sample_begin"], int(receipt["sample_count"])) ==
              (1, 0, packet["sample_begin"], packet["accepted_sample_count"])
              and int(receipt["source_sequence"]) == packet["packet_sequence"]
              and int(receipt["monotonic_nanoseconds"]) >= int(packet["ingress_offer_monotonic_nanoseconds"]),
              "bound actual owner admission after offer with original packet extent")
    method = next(m for m in data["catalog"]["methods"]
                  if (m["family"], m["variant"]) == ("aubio", "frequency-content"))
    endpoint = next(p for p in method["outputs"] if p["semantic"] == "bpm")
    output = [r for r in observed["deliveries"] if (r["node"], r["port"]) == (endpoint["node"], endpoint["port"])
              and r["status"] == 0 and r["available"]]
    markers = {r["causal_ticket"]: r for r in observed["deliveries"]
               if (r["node"], r["port"]) == (10002, 0) and r["status"] == 0 and r["available"]}
    check(output and len({r["causal_ticket"] for r in output}) == len(output),
          "nonempty current Aubio BPM endpoint deliveries by exact W")
    for row in output:
        source = receipts[row["ingress_ticket"]]
        marker = markers[row["causal_ticket"]]
        fields = ("delivery_epoch", "delivery_revision", "frame_epoch", "frame_graph_revision",
                  "producer_epoch", "generation", "source_sequence")
        check(all(row[field] == source[field] == marker[field] for field in fields)
              and all(row[field] == marker[field] for field in
                      ("ingress_ticket", "causal_frame_sequence", "causal_frame_ticks"))
              and int(row["monotonic_nanoseconds"]) >= int(source["monotonic_nanoseconds"])
              and row["trigger_pcm_acceptance_monotonic_nanoseconds"] == source["monotonic_nanoseconds"],
              "named real W endpoint joins the actual triggering PCM acceptance on the same clock")


def complete_aubio_context_observations(data):
    observed = aubio_context_timing(data)
    check(observed["expected_windows"] == observed["observed_complete"] == observed["observed_all_available"] > 0
          and observed["unobserved_windows"] == 0, "every actual synthetic W has an exact set of 14 available outputs")
    causal = data["causal_observation"]
    scope = causal["aubio_context_timing"]
    windows = observed["rows"]
    owner = scope["owner_node"]
    first, following = [next(row for row in causal["deliveries"]
                            if row["node"] == owner and row["port"] == 13 and row["causal_ticket"] == w["causal_ticket"])
                        for w in windows[:2]]
    check(first["ingress_ticket"] == following["ingress_ticket"] and first["causal_ticket"] != following["causal_ticket"],
          "the adjacent W negative genuinely shares one accepted triggering PCM packet")
    originals = [row for row in causal["deliveries"] if row["node"] == owner]
    for window in windows:
        rows = [r for r in originals if r["causal_ticket"] == window["causal_ticket"]]
        check([r["port"] for r in window["port_status"]] == list(range(14))
              and window["complete_monotonic_ns"] == max(int(r["monotonic_nanoseconds"]) for r in rows),
              "complete callback time is the last actual timestamp in the exact accepted set")

    def replace(port_rows):
        amended = dict(causal, deliveries=[r for r in causal["deliveries"] if r is not first] + port_rows)
        return aubio_context_timing(dict(data, causal_observation=amended))

    for altered in ([], [first, first], [dict(following, causal_ticket=first["causal_ticket"])],
                    [dict(first, producer_ticket=str(int(first["producer_ticket"]) + 1))]):
        result = replace(altered)
        current = next(w for w in result["rows"] if w["causal_ticket"] == first["causal_ticket"])
        check(current["acceptance_to_complete_ns"] is None and current["all_ports_available"] is None
              and result["observed_complete"] == len(windows) - 1 and result["expected_windows"] == len(windows),
              "a missing, duplicate, foreign W or different producer cannot complete a cohort")
    unavailable = dict(first, status=1, available=False, trigger_pcm_acceptance_monotonic_nanoseconds=None)
    result = replace([unavailable])
    current = result["rows"][0]
    check(current["acceptance_to_complete_ns"] == windows[0]["acceptance_to_complete_ns"]
          and current["all_ports_available"] is False and current["port_status"][-1]["status"] == 1
          and result["observed_all_available"] == len(windows) - 1,
          "typed unavailable delivery retains the complete timestamp and its real status")
    truncated = dict(causal, counts=dict(causal["counts"], deliveries_truncated=1))
    result = aubio_context_timing(dict(data, causal_observation=truncated))
    check(result["expected_windows"] == len(windows) and result["observed_complete"] == 0,
          "unlocalizable recorder truncation never yields a complete timing claim")
    marker = next(r for r in causal["deliveries"] if (r["node"], r["port"], r["causal_ticket"]) ==
                  (scope["frame_marker_node"], scope["frame_marker_port"], first["causal_ticket"]))
    bad_marker = dict(marker, sequence=None, causal_frame_sequence=None, timestamp_ticks=None, causal_frame_ticks=None)
    mixed = dict(causal, deliveries=[bad_marker if r is marker else r for r in causal["deliveries"]])
    result = aubio_context_timing(dict(data, causal_observation=mixed))
    check(result["expected_windows"] == len(windows) and all(
          w["complete_monotonic_ns"] is None for w in result["rows"] if w["causal_ticket"] == first["causal_ticket"]),
          "explicitly missing W coordinates cannot establish a shared origin")


def process_resources_case(runner, directory):
    measured = run_case(runner, directory, "resource-measurement", [], 700)
    capacity = capacity_case(runner, directory, 700, measured)
    causal = run_case(runner, directory, "resource-causal",
                      ["--comparison-causal-metrics", "--comparison-aubio-context-timing"], 700)
    check("thread_observation" in causal, "causal boundary counters must be checked against the shared process receipt")
    check("causal_observation" not in measured and "causal_observation" not in capacity,
          "the normal and compute-capacity paths retain no optional admission receipts")
    accepted_pcm_observations(causal)
    complete_aubio_context_observations(causal)
    for data in (measured, capacity, causal):
        validate_process_resources(data)
        telemetry = data["telemetry"]
        check(telemetry["node_errors"] == telemetry["dropped_ready_task_packets"] == telemetry["failed_ready_task_commits"] == 0,
              "processing validity and drop/error/drain receipts remain authoritative")
    report = {"schema": "rhythm-process-resources-tests.v1", "passed": True,
              "input_sha256": measured["input_sha256"], "processing_graph_sha256": measured["processing_graph_sha256"],
              "binary_sha256": measured["profile"]["binary_sha256"], "processed_extents": measured["processed_extents"],
              "claims": "exact process CPU/memory receipts and matched capacity; graph peak RAM, MCU fit and full J quality remain unproven"}
    (directory/"process-resources-report.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
    return report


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


def write_pair_test_wave(path, sample_rate):
    pulse = [round(12000 * math.exp(-28*i/sample_rate) * math.sin(math.tau*440*i/sample_rate))
             for i in range(sample_rate // 2)]
    with wave.open(str(path), "wb") as target:
        target.setparams((1, 2, sample_rate, 0, "NONE", "not compressed"))
        target.writeframes(struct.pack(f"<{len(pulse)}h", *pulse) * 25)


def verify_pair_outputs(data, graph, expected_frames, due_only=False):
    pair = [("aubio", "frequency-content"), ("btrack", "positive-complex-difference")]
    methods = data["catalog"]["methods"]
    check([(m["family"], m["variant"]) for m in methods] == pair, "exact running Aubio/BTrack catalog")
    observed = load_measurement(data).streams
    check([(m.family, m.variant) for m in observed] == pair, "both requested method streams are exported")
    for method in observed:
        rows = method.observations
        check(len(rows) == expected_frames and not any(row.status == "error" for row in rows), "both streams cover each accepted W")
        check(any(row.bpm and row.status == "available" for row in rows), f"live BPM for {method.family}")
        check(any(row.beats for row in rows), f"live beat reports for {method.family}")
    check([(m["outputs"][0]["node"], m["outputs"][0]["port"]) for m in methods] ==
          [(13009, 4), (14053, 1)], "preserve canonical method BPM sources")
    nodes = {item["id"]: item for item in graph["nodes"]}
    check((len(nodes), len(graph["connections"])) == ((54, 75) if due_only else (55, 78)),
          "accepted narrow graph closure with only the private ACF removed")
    roots = {(10002, 0), (11003, 0), (11004, 0), (11007, 0)}
    for method in methods:
        for out in method["outputs"]:
            roots.update((out[prefix + "node"], out[prefix + "port"]) for prefix in ("", "gate_", "snapshot_")
                         if out[prefix + "node"] >= 0)
    declared = {(node_id, port["id"]) for node_id, node in nodes.items() for port in node["outputs"]}
    check(len(roots) == 60 and roots <= declared, "all sixty accepted receiver endpoints exist")
    ledger = {row["node"]: row for row in data["telemetry"]["physical_stage_ledger"]}
    context_inputs = {port["id"] for port in nodes[13009]["inputs"]}
    context_settings = {row["key"]: row["value"] for row in nodes[13009]["parameters"]["values"]}
    check(context_inputs == ({0, 1, 2} if due_only else {0, 1, 2, 3}) and
          context_settings.get("due_only_autocorrelation", False) is due_only, "only Context ACF input changes")
    check({port["id"] for port in nodes[13009]["outputs"]} == set(range(14)), "all fourteen Context outputs remain")
    if due_only:
        check(13032 not in nodes and 13032 not in ledger, "no separate per-window correlation stage prepares or executes")
    else:
        external = [(edge["in_id"], edge["in_index"]) for edge in graph["connections"] if edge["out_id"] == 13032]
        check(external == [(13009, 3)] and ledger[13032]["measured"]["produced"] == expected_frames,
              "private external ACF used once per real window by Context input 3")
    for node, kind in {10001:"PcmResampler", 10002:"FrameBuffer", 10007:"RealFourier",
                       11003:"BroadbandFeatures", 11004:"NoteSpectrum", 11007:"Spectrogram",
                       13009:"ContextBeatSequence", 14053:"AdaptedBTrackBeatDecision"}.items():
        check(nodes[node]["kind"] == ledger[node]["kind"] == kind and ledger[node]["measured"]["calls"] > 0,
              f"required stage {node} performs real work")
    for kind in ("AudioSource", "PcmResampler", "FrameBuffer", "RealFourier", "ContextBeatSequence", "AdaptedBTrackBeatDecision"):
        check(sum(node["kind"] == kind for node in nodes.values()) == 1, f"exact scope has one {kind}")
    check(all(ledger[node]["measured"]["calls"] == expected_frames for node in (10007, 11003, 11004, 11007)),
          "shared PCM FFT and observer stages execute at the full W cadence")
    retained_stages = {f"node/{node}" for node in nodes}
    check(all(invocation["stage_id"] in retained_stages for invocation in data["operation_invocations"]),
          "no invocation executes outside the retained graph")


def run_pair_wav(base, directory, wav, name, extra, due_only):
    destination = directory/name
    result = subprocess.run([*base, "--full-comparison", "--comparison-max-seconds", "12.25", "--output", str(destination),
                             "--comparison-causal-metrics", "--comparison-aubio-context-timing", *extra],
                            capture_output=True, timeout=120)
    (directory/f"{name}.log").write_bytes(result.stdout+result.stderr)
    check(result.returncode == 0, "bounded real WAV pair completes; see pair.log")
    data = read(destination/"measurements.json")
    check(data["complete"] and data["processing_status"] == 0, "both lanes complete through EOF")
    check(data["profile"]["execution_scope"] == "aubio-btrack-pair" and
          data["configuration"]["execution_scope"] == "aubio-btrack-pair", "declare actual execution scope")
    arm = "due-only" if due_only else "every-window"
    check(data["profile"]["aubio_acf_arm"] == data["configuration"]["aubio_acf_arm"] == arm, "declare the resolved ACF arm")
    check(data["input_sha256"] == hashlib.sha256(wav.read_bytes()).hexdigest() and
          data["configuration"]["source_rate_hz"] == 44100, "actual original-rate decoder and hash")
    check(data["processed_extents"] == [{"epoch": 1, "start_s": 0, "end_s": 12.25, "intended_end_s": 12.5}],
          "processed a real prefix beyond twelve seconds")
    packets = data["packet_timings"]
    start = 0
    for packet in packets:
        check(packet["ingress_accepted"] and packet["sample_begin"] == start and
              packet["sample_count"] == packet["accepted_sample_count"], "contiguous actual native-rate packets")
        start += packet["accepted_sample_count"]
    check(start == 540225 and len(packets) == 132 and packets[-1]["sample_count"] == 3649, "exact short final source packet")
    check(data["telemetry"]["analysis_frames"] == 729, "all complete 36 kHz / 4096 / 600 windows")
    verify_pair_outputs(data, read(destination/"graph.json")["scene_graph"], 729, due_only)
    delivered = aubio_context_timing(data)
    check(delivered["expected_windows"] == delivered["observed_complete"] == delivered["observed_all_available"] == 729,
          "all fourteen Context ports retain a real same-owner, same-W callback set")
    return data


def aubio_btrack_pair_case(runner, directory):
    wav = directory/"pair-input.wav"
    write_pair_test_wave(wav, 44100)
    mode, override = "--comparison-aubio-btrack-pair", "--comparison-aubio-acf-every-window"
    common = [str(runner), "--input", str(wav), "--comparison-serial"]
    rejected_scopes = (
        ("missing-mode", [mode]), ("capture-conflict", [mode, "--full-comparison", "--comparison-capture-selected"]),
        ("other-scope", [mode, "--full-comparison", "--whole-input"]), ("override-outside-pair", ["--full-comparison", override]),
    )
    for name, flags in rejected_scopes:
        rejected = directory/name
        result = subprocess.run([*common, *flags, "--output", str(rejected)], capture_output=True, timeout=30)
        check(result.returncode == 2 and not rejected.exists(), f"{name} must reject before artifacts")
    base = [*common, mode]
    automatic = run_pair_wav(base, directory, wav, "pair", [], True)
    external = run_pair_wav(base, directory, wav, "every-window", [override], False)
    same_predictions(automatic, external)
    fallback = run_pair_wav(base, directory, wav, "fallback", ["--grid-refresh", "0.25"], False)
    check(fallback["configuration"]["grid_refresh_seconds"] == .25, "auto retains external ACF on the actual P15 configuration")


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
    parser.add_argument("--milliseconds", type=int, default=12000, help="Audio duration for the optional packet or capacity experiment")
    parser.add_argument("--capacity", action="store_true", help="Add a distinct compute-only capacity artifact in the coordinator's isolated execution window")
    parser.add_argument("--process-resources-only", action="store_true", help="Check a matched short measurement/capacity/causal process resource receipt in an isolated window")
    parser.add_argument("--parallel-scheduler", "--ready-pilot", dest="ready_pilot", action="store_true", help="Compare serial oracle and 1, 2, 4 computing workers on all methods")
    parser.add_argument("--project-roundtrip-only", action="store_true", help="Check the live output and prepared inventory of the wide FullComparison project")
    parser.add_argument("--packet-equivalence-only", action="store_true", help="Check the real 12-second packet4096/97 measurements and Madmom snapshot receipts")
    parser.add_argument("--capture-selection-only", action="store_true", help="Check exact single-method recording on the unchanged graph")
    parser.add_argument("--aubio-btrack-pair-only", action="store_true", help="Check the narrow stock execution on a bounded WAV")
    parser.add_argument("--project", type=Path, help="Use a retained packet4096 graph with --project-roundtrip-only")
    parser.add_argument("--project-fft-node", type=int, help="Shared PCM RFFT node from the retained wide-run measurement")
    args = parser.parse_args()
    if (args.project is None) != (args.project_fft_node is None) or (args.project and not args.project_roundtrip_only):
        parser.error("--project and --project-fft-node require each other and --project-roundtrip-only")
    if args.packet_equivalence_only and (args.milliseconds != 12000 or args.ready_pilot or args.project_roundtrip_only or args.capacity):
        parser.error("--packet-equivalence-only runs only the exact 12000 ms packet4096/97 pair")
    args.out.mkdir(parents=True, exist_ok=True)
    args.out = Path(tempfile.mkdtemp(prefix="run-", dir=args.out))
    if args.aubio_btrack_pair_only:
        aubio_btrack_pair_case(args.runner, args.out)
        return
    if args.capture_selection_only:
        check(not (args.ready_pilot or args.project_roundtrip_only or args.packet_equivalence_only or args.capacity or args.process_resources_only),
              "capture-selection-only has its own focused execution scope")
        report, _ = capture_selection_cases(args.runner, args.out)
        print(json.dumps(report))
        return
    if args.process_resources_only:
        check(not (args.ready_pilot or args.project_roundtrip_only or args.packet_equivalence_only or args.capacity), "resource-only mode is a separate focused execution scope")
        print(json.dumps(process_resources_case(args.runner, args.out)))
        return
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
    selection, baseline = capture_selection_cases(args.runner, args.out)
    project_case(args.runner, args.out, args.out/"capture-all"/"graph.json", baseline["telemetry"]["shared_pcm_rfft_node"])
    eighty = run_case(args.runner, args.out, "analysis80", ["--comparison-serial", "--analysis-rate", "80", "--comparison-family", "aubio"], 2200)
    check(all(row["selected"] == (row["family"] == "aubio") for row in eighty["streams"]),
          "marking a family retains every stream while selecting only that family")
    fractional = run_case(args.runner, args.out, "hop601", ["--comparison-serial", "--analysis-hop", "601"], 2200)
    detrended = run_case(args.runner, args.out, "detrended", ["--comparison-workers", "4", "--comparison-config", str(REPOSITORY/"tests"/"fixtures"/"rhythm-comparison-detrend.json")], 2200)
    check(detrended["configuration"]["librosa"]["detrend"] and detrended["configuration"]["librosa"]["selected_acf_evidence"] == "complex_magnitude", "real CLI control must select accepted detrended evidence")
    check(all(row["configuration"]["detrend"] for row in detrended["catalog"]["methods"] if row["family"] == "librosa"), "every B row must expose its complete actual configuration")
    check(len({baseline["profile"]["id"], eighty["profile"]["id"], fractional["profile"]["id"]}) == 3, "different physical analysis clocks require distinct profile identities")
    check(not baseline["ready_task_trace"], "serial capture uses the synchronous Core path")
    check(detrended["profile"]["compute_workers"] == 4, "worker-mode export reports the requested computing budget")
    trace = check_generic_trace(detrended, 4)
    if args.capacity:
        wide = run_wide(args.runner, args.out, args.milliseconds)
        capacity_case(args.runner, args.out, args.milliseconds, wide)
    report = {"schema": "rhythm-comparison-cli-tests.v1", "passed": True,
              "cases": ["discrete-options", "capture-selection", "project-roundtrip", "analysis80", "hop601", "detrended"],
              "capture_selection": selection, "scheduler_trace": trace,
              "claims": "actual CLI parsing, recording and project export, scheduler trace and controlled-clock evaluation"}
    (args.out/"test-report.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
    print(json.dumps(report))


if __name__ == "__main__":
    main()
