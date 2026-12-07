"""Convert existing measured artifacts; unavailable full-policy criteria stay unknown.

This adapter neither collects processes nor estimates missing audio-quality scores.
Exact direct-child/prefix facts are retained separately from full-scope metrics.
"""
from copy import deepcopy
from pathlib import Path
from statistics import mean

from evaluate_replay import event_metrics
from ._forecast_checkpoint import streaming_checkpoint_quality
from ._metrics import distribution
from ._model import MeasurementError, exact_count, load_reference, number
from ._streaming_profile import (CONTROLLED_C1, CONTROLLED_FLAG, OWNER_TIMING_FLAG, bind_streaming_graph_refinement,
                              bind_streaming_refinement_argv, streaming_accent_model, streaming_owner_timing,
                              require_uniform_refinement, validate_replay_receiver_acceptances)
from ._selection import validate_policy
from ._policy_resources import CALIBRATION_UNKNOWN

RUN_SCHEMAS = frozenset(("rhythm-measurements.v1", "rhythm-streaming-pcm-evidence.v2",
                         "rhythm-streaming-pcm-capacity.v1"))


def streaming_execution_context(data):
    """Recorded logical executor/packet settings, never command defaults as proof."""
    result = []
    for key, maximum in (("workers", 16), ("packet_samples", 4096)):
        value = data["identity"].get(key)
        if value is not None:
            value = exact_count(value, "artifact " + key)
            if not 1 <= value <= maximum:
                raise MeasurementError("Streaming execution context is outside supported bounds")
        result.append(value)
    return tuple(result)


def capacity_binding(data, policy, scope):
    if data.get("schema") != "rhythm-streaming-pcm-capacity.v1":
        raise MeasurementError("Expected rhythm-streaming-pcm-capacity.v1")
    identity = data["identity"]
    recorded = identity["policy"]
    require_uniform_refinement(recorded)
    actual = {"id": recorded["policy_id"], **{key: recorded[key] for key in
              ("tempo_refinement", "budget_ops", "refinement_period_frames")}}
    validate_policy(actual)
    if actual != policy or identity["profile_id"] != scope["profile_id"] or identity["source_sha256"] != scope["input_sha256"]:
        raise MeasurementError("Actual capacity policy/input/profile differs from the declared candidate")
    if identity["functional_timing_binding"]["source_release_policy"] != scope["release_policy_id"]:
        raise MeasurementError("Actual capacity release policy differs from the declared scope")
    if data.get("consumer_scope") != "prepared_producer_plus_minimal_synchronous_sink":
        raise MeasurementError("Unsupported capacity consumer composition")
    if identity.get("timing_kind") != 2 or not exact_count(identity["workers"], "workers"):
        raise MeasurementError("Capacity artifact is not a corrected streaming prepared execution")
    if not 1 <= exact_count(identity["packet_samples"], "packet_samples") <= 4096:
        raise MeasurementError("Capacity packet geometry is outside the streaming consumer")


def _streaming_value(value):
    if not isinstance(value, dict):
        if type(value) in (int, float):
            raise MeasurementError("Streaming graph numeric parameters require the current typed representation")
        return value
    dtype = value.get("dtype")
    if dtype not in ("uint64", "int64"):
        raise MeasurementError("Streaming geometry requires exact typed integer parameters")
    result = exact_count(value.get("decimal"), "streaming graph parameter")
    if result > (2**64-1 if dtype == "uint64" else 2**63-1):
        raise MeasurementError("Streaming graph integer parameter is out of range")
    return result


def _parameters(node):
    rows = node["parameters"]["values"]
    if len({row["key"] for row in rows}) != len(rows):
        raise MeasurementError("Duplicate streaming graph parameter")
    return {row["key"]: _streaming_value(row["value"]) for row in rows}


def validate_streaming_graph(graph, policy, accent_model=None):
    """Check the existing fixed builder profile, not implement another executor."""
    if (type(graph.get("version")) is not int or graph["version"] != 5 or
            type(graph.get("processing_version")) is not int or graph["processing_version"] != 4):
        raise MeasurementError("Unsupported streaming graph serialization/processing version")
    interval = graph.get("execution_interval", {})
    if (_streaming_value(interval.get("numerator")) != 1 or _streaming_value(interval.get("denominator")) != 60):
        raise MeasurementError("Actual streaming graph execution interval differs from 60 Hz")
    required = {"AudioSource": {"sample_rate": 48000, "output_count": 1},
                "PcmResampler": {"input_rate": 48000, "output_rate": 36000, "mode": "speex_q15", "quality": 5},
                "FrameBuffer": {"size": 4096, "hop_samples": 600},
                "WindowFunction": {"size": 4096, "function": "hann", "periodic": True},
                "RealFourier": {"fft_size": 4096},
                "RhythmFeatures": {"feature_bins": 96, "input_representation": "peak_amplitude"},
                "RhythmAnalyzer": {"sample_rate": 36000, "feature_bins": 96, "feature_rate_fps": 60,
                    "feature_window_samples": 4096, "feature_hop_samples": 600,
                    **{key: policy[key] for key in ("tempo_refinement", "budget_ops", "refinement_period_frames")}}}
    nodes = graph.get("nodes", [])
    if not isinstance(nodes, list) or not nodes or len({node["id"] for node in nodes}) != len(nodes):
        raise MeasurementError("Actual streaming graph has no unambiguous prepared node identities")
    bind_streaming_graph_refinement(graph, policy)
    for kind, expected in required.items():
        found = [node for node in nodes if node.get("kind") == kind]
        if len(found) != 1 or found[0].get("enabled") is not True:
            raise MeasurementError("Actual streaming graph is missing or duplicates required " + kind)
        actual = _parameters(found[0])
        if any(actual.get(key) != value or type(actual.get(key)) is not type(value) for key, value in expected.items()):
            raise MeasurementError("Actual streaming graph geometry/policy differs at " + kind)
        if kind == "RhythmAnalyzer":
            _validate_accent_graph(actual, accent_model)
    calibrated = [_parameters(node) for node in nodes if node.get("kind") == "AmplitudePhase" and node.get("enabled") is True]
    if not any(all(row.get(key) == value and type(row.get(key)) is type(value) for key, value in
                   {"fft_size": 4096, "sample_rate": 36000, "representation": "peak_amplitude", "normalize": True,
                    "positive_half": True, "include_dc": True, "real_endpoints": True}.items()) for row in calibrated):
        raise MeasurementError("Actual streaming graph has no declared calibrated peak-amplitude frontend")


def _validate_accent_graph(parameters, model):
    actual = {key: value for key, value in parameters.items() if key.startswith("accent_")}
    expected = {}
    if model == CONTROLLED_C1:
        expected = {"accent_source_model": CONTROLLED_C1, "accent_channel_count": 2}
        names = ("first", "count", "kind", "provenance", "group")
        for channel, values in enumerate(((0, 1, "Bass", 101, 1), (32, 33, "Hat", 201, 2))):
            expected.update({f"accent_{channel}_{name}": value for name, value in zip(names, values)})
    if actual != expected or any(type(actual[key]) is not type(value) for key, value in expected.items()):
        raise MeasurementError("Actual streaming graph accent routes differ from the recorded source model")


def _arguments(command):
    if not isinstance(command, list) or not command:
        raise MeasurementError("Retained child record needs its actual command")
    return {value: command[index + 1] for index, value in enumerate(command[:-1])
            if isinstance(value, str) and value.startswith("--") and not str(command[index + 1]).startswith("--")}


def _terminal_facts(row, item, data, policy, file_sha256):
    first, last = row["initial_sample"], row["terminal_sample"]
    pid = exact_count(row["pid"], "pid")
    times = last["process_times"]
    if (row.get("exit_code") != 0 or row.get("watchdog_timeout") is not False or
            first["pid"] != pid or last["pid"] != pid or not row.get("creation_matches") or
            exact_count(first["creation_filetime_100ns"], "birth") != exact_count(last["creation_filetime_100ns"], "birth") or
            exact_count(last["creation_filetime_100ns"], "birth") != exact_count(times["created"], "birth") or
            exact_count(times["exited"], "exit") <= exact_count(times["created"], "birth")):
        raise MeasurementError("Retained child PID/birth/terminal binding is incomplete")
    if (row.get("guard_state") != "PASS" or row.get("guard_unknown") != [] or row.get("guard_termination") is not False or
            last.get("ancestry_proof") != {"kind": "direct_Popen_handle"}):
        raise MeasurementError("Retained child ownership guard is not established")
    output = Path(item["resolved_path"]).parent
    argv = _arguments(row["command"])
    expected = {"--streaming-policy-id": policy["id"], "--streaming-tempo-refinement": policy["tempo_refinement"],
                "--streaming-budget-ops": str(policy["budget_ops"]),
                "--streaming-refinement-period-frames": str(policy["refinement_period_frames"])}
    if (Path(row["output"]).resolve() != output or Path(argv["--out"]).resolve() != output or
            any(argv.get(key) != value for key, value in expected.items()) or
            argv.get("--graph") != "streaming-rhythm" or argv.get("--streaming-timing") != "corrected-paced" or
            Path(last["image"]).resolve() != Path(row["command"][0]).resolve()):
        raise MeasurementError("Retained process command differs from its measured policy/output")
    identity = data["identity"]
    capacity = data["schema"] == "rhythm-streaming-pcm-capacity.v1"
    require_uniform_refinement(identity["policy"] if capacity else data["profile"])
    bind_streaming_refinement_argv(row["command"], {})
    if ("--streaming-capacity" in row["command"]) != capacity:
        raise MeasurementError("Retained process observer composition differs from the measured schema")
    if row["command"].count(CONTROLLED_FLAG) != int(streaming_accent_model(data) == CONTROLLED_C1):
        raise MeasurementError("Retained process accent source model differs from its measured profile")
    declaration, _ = streaming_owner_timing(data)
    if row["command"].count(OWNER_TIMING_FLAG) != int(declaration is not None) or argv.get(OWNER_TIMING_FLAG) != declaration:
        raise MeasurementError("Retained process owner timing differs from its measured profile")
    workers = exact_count(argv.get("--dsp-workers", "4"), "command workers")
    packet = exact_count(argv.get("--packet-samples", "256"), "command packet size")
    recorded = streaming_execution_context(data)
    if any(known is not None and actual != known for actual, known in zip((workers, packet), recorded)):
        raise MeasurementError("Retained child worker/packet context differs from the measured workload")
    if (file_sha256(Path(argv["--input"])) != identity["source_sha256"] or
            file_sha256(Path(row["command"][0])) != identity["binary_sha256"]):
        raise MeasurementError("Retained process input/binary identity differs from its measured artifact")
    if data["schema"] == "rhythm-streaming-pcm-capacity.v1" and exact_count(data["process_resources"]["process_id"], "artifact pid") != pid:
        raise MeasurementError("Capacity artifact belongs to another process")
    result = {"process_id": str(pid), "creation_filetime_100ns": str(times["created"]),
              "scope": "direct_child_creation_through_exit", "cpu_ns": None,
              "peak_working_set_bytes": None, "declared_workers": workers, "declared_packet_samples": packet,
              "recorded_workers": recorded[0], "recorded_packet_samples": recorded[1],
              "worker_packet_binding": ("unverified_source_context" if None in recorded else
                                        "actual_capacity_identity" if capacity else "actual_heavy_identity")}
    if last.get("cpu_available") is True:
        total = exact_count(last["total_cpu_ns"], "total CPU")
        if total != exact_count(last["kernel_cpu_ns"], "kernel CPU") + exact_count(last["user_cpu_ns"], "user CPU"):
            raise MeasurementError("Terminal CPU total is inconsistent")
        result["cpu_ns"] = str(total)
    if last.get("memory_available") is True:
        result["peak_working_set_bytes"] = str(exact_count(last["process_memory"]["peak_working_set_bytes"], "OS lifetime peak working set"))
    return result


def measured_facts(item, data, policy, raw_documents, file_sha256):
    if data["schema"] == "rhythm-streaming-pcm-evidence.v2":
        validate_replay_receiver_acceptances(data)
    result = {"run_id": item["run_id"], "measured_document_sha256": item["sha256"],
              "schema": data["schema"], "direct_child": None}
    result["processed_extent"] = {key: str(exact_count(data["run"][key], key)) for key in
        ("intended_source_samples", "decoded_source_samples", "accepted_source_samples",
         "accepted_source_frontier_end", "emitted_target_samples", "complete_analyzer_cohorts")
        if key in data.get("run", {})}
    resources = data.get("process_resources")
    if resources:
        cpu = resources.get("cpu", {})
        result["ingest_through_drain_cpu_ns"] = (str(exact_count(cpu["delta_ns"], "ingest CPU"))
                                                   if cpu.get("availability") == "available" else None)
        result["ingest_cpu_scope"] = cpu.get("boundary_order")
        memory = resources.get("memory", {})
        snapshot = memory.get("after_eof_drain_before_report", {})
        result["peak_working_set_through_snapshot_bytes"] = (str(exact_count(snapshot["lifetime_peak_working_set_bytes"], "snapshot peak"))
            if snapshot.get("availability") == "available" else None)
        result["snapshot_peak_scope"] = memory.get("peak_scope")
    matches = [(source, row) for source, rows in raw_documents for row in rows
               if isinstance(row, dict) and row.get("name") == item["run_id"]]
    if len(matches) > 1:
        raise MeasurementError("Duplicate retained child record for measured run")
    if matches:
        source, row = matches[0]
        result["direct_child"] = _terminal_facts(row, item, data, policy, file_sha256)
        result["direct_child"]["source_document_sha256"] = source["sha256"]
    return result


def streaming_synthetic_quality(item, data, reference_item, reference_data):
    """Score the exported acoustic stream, never substitute it for perceived A3."""
    reference = load_reference(reference_data)
    if reference.provenance.get("audio_sha256") != data["identity"]["source_sha256"]:
        raise MeasurementError("Synthetic reference audio SHA256 differs from the actual measured run")
    if reference_item.get("run_id", item["run_id"]) != item["run_id"]:
        raise MeasurementError("Synthetic quality reference is bound to another measured run")
    semantics = "synthetic_declared_gain_attack_clock.v1"
    if (reference.provenance["semantics"] != semantics or
            data.get("evaluation", {}).get("reference_semantics") != semantics):
        raise MeasurementError("Streaming synthetic scorer requires the declared independent attack-clock reference")
    if len(reference.epochs) != 1:
        raise MeasurementError("Streaming synthetic scorer requires one explicit reference epoch")
    epoch = reference.epochs[0]
    duration = exact_count(data["run"]["accepted_source_samples"], "accepted samples") / data["profile"]["source_rate_hz"]
    if not 0 <= epoch.start_s <= epoch.end_s <= duration + 1e-12:
        raise MeasurementError("Synthetic reference extends beyond the actual processed PCM")
    event_start, event_end = epoch.onsets_extent_s or (epoch.start_s, epoch.end_s)
    complete_event_projection = data["run"].get("complete") is True and data.get("failure_outcomes") == []
    eligible = answered = event_available = 0
    errors, events = [], {}
    missing_ready = False
    for frame in data["frames"]:
        if exact_count(frame["key"]["epoch"], "frame epoch") != epoch.epoch:
            raise MeasurementError("Streaming frame/reference epoch binding differs")
        content = frame["content"]
        if content.get("availability") != "available":
            complete_event_projection = False
            continue
        point = number(content["center_s"], "streaming content center")
        projection_available = frame["projection"].get("musical_payload_available") is True
        if event_start <= point < epoch.end_s:
            complete_event_projection = complete_event_projection and projection_available
            event_available += int(point < event_end and projection_available)
        target = next((segment.bpm for segment in epoch.tempo or ()
                       if segment.start_s <= point < segment.end_s), None)
        if target is not None:
            eligible += 1
            if projection_available and frame["top1"].get("present") is True:
                bpm = number(frame["top1"]["bpm"], "actual primary tempo", 0)
                if not bpm:
                    raise MeasurementError("Present primary tempo must be positive")
                answered += 1
                errors.append(abs(bpm-target))
        if not (projection_available and epoch.start_s <= point < epoch.end_s):
            continue
        event = frame["acoustic_event"]
        if event.get("present") is not True:
            continue
        if event.get("event_coordinate") != "center_reference_already_corrected":
            raise MeasurementError("Streaming acoustic event coordinate is not the exported corrected reference")
        event_time = number(event["corrected_t_obs_s"], "actual acoustic event time")
        if not event_start <= event_time < event_end:
            continue
        event_id = str(exact_count(event["sequence"], "actual acoustic event ID"))
        if event_id in events and events[event_id]["time"] != event_time:
            raise MeasurementError("Retained streaming acoustic event changed time at the same identity")
        if event.get("raw_t_ready_s") is None:
            missing_ready = True
            continue
        events.setdefault(event_id, {"time": event_time, "ready": number(event["raw_t_ready_s"], "reported raw event ready")})
    acoustic = {"predicted": None, "reference": None, "matches": None, "precision": None,
                "recall": None, "f1": None, "tolerance_s": None, "timing_mae_s": None}
    available = False
    tolerance = data.get("evaluation", {}).get("event_tolerance_s")
    if (complete_event_projection and event_available and epoch.onsets_s is not None
            and tolerance is not None and not missing_ready):
        scored = event_metrics(list(events.values()), [{"time": time} for time in epoch.onsets_s],
                               number(tolerance, "recorded event matching tolerance", 0))
        # The existing helper also computes legacy raw-ready deltas. They are
        # deliberately not exported as physical timing/freshness measurements.
        acoustic = {key: scored[key] for key in acoustic}
        available = True
    acoustic["availability"] = "available" if available else "unavailable"
    acoustic["reason"] = None if available else "Incomplete acoustic projection/timing or missing reference/matching tolerance"
    return {"reference_document_sha256": reference_item["sha256"], "reference_semantics": semantics,
            "scope": "same_run_exported_streaming_against_synthetic_clock_not_perceived_A3",
            "tempo": {"eligible_frames": eligible, "answered_frames": answered,
                      "answer_coverage": answered/eligible if eligible else None,
                      "absolute_error_bpm": {**distribution(errors), "mean": mean(errors) if errors else None}},
            "acoustic_events": acoustic,
            "coverage": {"retained_frames": len(data["frames"]), "event_projection_available_frames": event_available}}


def _external_decision_counts(frames):
    alternatives = {"available_frames": 0, "available_empty_frames": 0, "candidate_rows": 0}
    octave = {"available_frames": 0, "unknown_frames": 0, "ambiguous_frames": 0,
              "determined_frames": 0, "chosen_frames": 0}
    missing = 0
    for frame in frames:
        trace = frame.get("decision_trace")
        if trace is None:
            missing += 1
            continue
        actual = trace["alternatives"]
        if (actual.get("port") != 13 or actual.get("columns") !=
                ["mask", "bpm", "period_s", "raw_score", "ioi_support", "acf_support", "phase_support", "phase_penalty", "t_obs"]):
            raise MeasurementError("Alternatives trace differs from its declared public columns")
        if actual.get("availability") not in ("available", "unavailable"):
            raise MeasurementError("Malformed Alternatives availability")
        if actual["availability"] == "available":
            rows = actual["rows"]
            if not isinstance(rows, list) or len(rows) != frame["projection"]["candidate_count"]:
                raise MeasurementError("Alternatives trace differs from its actual candidate count")
            if actual.get("raw_status_code") != 0 or any(not isinstance(row, list) or len(row) != 9 for row in rows):
                raise MeasurementError("Malformed available Alternatives payload")
            for row in rows:
                for value in row:
                    number(value, "actual Alternatives value")
            if frame["projection"].get("musical_payload_available") is True and frame["top1"].get("present") is True:
                if not rows or rows[0][1] != frame["top1"]["bpm"]:
                    raise MeasurementError("Primary tempo differs from the first published Alternative")
            alternatives["available_frames"] += 1
            alternatives["available_empty_frames"] += not rows
            alternatives["candidate_rows"] += len(rows)
        actual = trace["octave"]
        if actual.get("port") != 19 or actual.get("columns") != ["mask", "status", "reason", "chosen_bpm", "gap", "groups"]:
            raise MeasurementError("Octave trace differs from its declared public columns")
        if actual.get("availability") not in ("available", "unavailable"):
            raise MeasurementError("Malformed Octave availability")
        if actual["availability"] == "available":
            values = actual["values"]
            if not isinstance(values, list) or len(values) != 6:
                raise MeasurementError("Octave trace requires its actual six columns")
            if actual.get("raw_status_code") != 0:
                raise MeasurementError("Available Octave has a non-success status")
            for value in values:
                number(value, "actual Octave value")
            status = number(values[1], "actual Octave status")
            if status not in (0, 1, 2):
                raise MeasurementError("Unknown Octave status code")
            mask = number(values[0], "actual Octave presence mask")
            if mask not in (0, 1, 2, 3):
                raise MeasurementError("Malformed Octave presence mask")
            chosen = actual["chosen_bpm"]
            if actual.get("gap") != (values[4] if mask in (2, 3) else None):
                raise MeasurementError("Octave gap differs from its actual presence mask")
            if chosen != (values[3] if mask in (1, 3) else None):
                raise MeasurementError("Octave choice differs from its actual presence mask")
            octave["available_frames"] += 1
            octave[("unknown_frames", "ambiguous_frames", "determined_frames")[int(status)]] += 1
            octave["chosen_frames"] += chosen is not None
    eligible = len(frames)
    octave["determined_coverage"] = (octave["determined_frames"] / eligible
                                     if eligible and not missing and octave["available_frames"] == eligible else None)
    return {"eligible_frames": eligible, "missing_trace_frames": missing,
            "alternatives": alternatives, "octave": octave,
            "source_fields": "frames[].decision_trace; actual rows remain in the SHA-bound measured document"}


def streaming_external_tempo_quality(item, data, reference_item, reference_data):
    """Explicit external clock tempo facts; no onset, A3, forecast or timing claim."""
    reference = load_reference(reference_data)
    if reference.provenance["semantics"] == "synthetic_declared_gain_attack_clock.v1":
        raise MeasurementError("Synthetic references require the synthetic scorer")
    semantics = reference.provenance.get("reference_semantics")
    if not isinstance(semantics, dict):
        raise MeasurementError("External reference requires explicit reference_semantics")
    if reference.provenance.get("audio_sha256") != data["identity"]["source_sha256"]:
        raise MeasurementError("External reference audio SHA256 differs from the measured run")
    if reference_item.get("run_id", item["run_id"]) != item["run_id"]:
        raise MeasurementError("External reference is bound to another measured run")
    if len(reference.epochs) != 1:
        raise MeasurementError("Streaming external reference requires one explicit epoch")
    epoch = reference.epochs[0]
    if epoch.tempo and (not isinstance(semantics.get("tempo"), str) or not semantics["tempo"].strip()):
        raise MeasurementError("External tempo segments require their explicit clock provenance")
    duration = exact_count(data["run"]["accepted_source_samples"], "accepted samples") / data["profile"]["source_rate_hz"]
    if not 0 <= epoch.start_s <= epoch.end_s <= duration + 1e-12:
        raise MeasurementError("External reference exceeds actual processed PCM")
    eligible, errors, octave_errors = [], [], []
    for frame in data["frames"]:
        if exact_count(frame["key"]["epoch"], "frame epoch") != epoch.epoch:
            raise MeasurementError("Streaming frame/reference epoch binding differs")
        if frame["content"].get("availability") != "available":
            continue
        point = number(frame["content"]["center_s"], "streaming content center")
        target = next((segment.bpm for segment in epoch.tempo or ()
                       if segment.start_s <= point < segment.end_s), None)
        if target is None:
            continue
        eligible.append(frame)
        if frame["projection"].get("musical_payload_available") is True and frame["top1"].get("present") is True:
            bpm = number(frame["top1"]["bpm"], "actual primary tempo", 0)
            if not bpm:
                raise MeasurementError("Present primary tempo must be positive")
            errors.append(abs(bpm-target))
            octave_errors.append(min(abs(bpm*factor/target-1) for factor in (.5, 1, 2)))
    decisions = _external_decision_counts(eligible)
    return {"reference_document_sha256": reference_item["sha256"],
            "reference_semantics": reference.provenance["semantics"],
            "reference_tempo_basis": semantics.get("tempo"),
            "time_basis": "retained primary tempo at actual content.center_s vs declared reference; not candidate witness/publication time",
            "scope": "same_run_streaming_tempo_against_explicit_external_clock_not_A3",
            "tempo": {"eligible_frames": len(eligible), "answered_frames": len(errors),
                      "answer_coverage": len(errors)/len(eligible) if eligible else None,
                      "absolute_error_bpm": {**distribution(errors), "mean": mean(errors) if errors else None},
                      "octave_relative_error_mean": mean(octave_errors) if octave_errors else None,
                      "status_determined_coverage": None,
                      "status_reason": "Tempo Estimate.status is not retained; top1 and Octave status are separate"},
            "decision_coverage": decisions, "acoustic_events": None,
            "forecast": None, "perceived_A3": None}


def streaming_reference_quality(item, data, reference_item, reference_data):
    provenance = reference_data.get("provenance", {})
    evaluate = (streaming_synthetic_quality if provenance.get("semantics") == "synthetic_declared_gain_attack_clock.v1"
                else streaming_external_tempo_quality)
    quality = evaluate(item, data, reference_item, reference_data)
    if "forecast_checkpoints" in provenance:
        quality["forecast"] = streaming_checkpoint_quality(data, provenance["forecast_checkpoints"],
                                                        load_reference(reference_data).epochs[0])
    return quality


def validate_checkpoint_references(protocol, run_documents, references):
    streaming_ids = {item["run_id"] for item, data in run_documents if data["schema"] == "rhythm-streaming-pcm-evidence.v2"}
    lock = protocol["scope"].get("forecast_reference_sha256")
    retained = [(item, data) for item, data in references if item.get("run_id") in streaming_ids]
    checkpoints = [(item["run_id"], item["sha256"]) for item, data in retained
                   if "forecast_checkpoints" in data.get("provenance", {})]
    if lock is not None or checkpoints:
        if (lock is None or not streaming_ids or len(retained) != len(streaming_ids) or
                set(checkpoints) != {(run_id, lock) for run_id in streaming_ids}):
            raise MeasurementError("Forecast checkpoints need one reference per Streaming run, with SHA256 locked in the protocol scope")


def produce_metrics(protocol, policy, run_documents, observations, raw_documents, file_sha256, reference_documents=(), completed_resources=None):
    """Use actual values only; no implicit reduction or full-cost certificate."""
    run_ids = {item["run_id"] for item, _ in run_documents}
    if any(source.get("run_id") not in run_ids for source, _ in reference_documents):
        raise MeasurementError("Reference must explicitly bind an actual measured run")
    validate_checkpoint_references(protocol, run_documents, reference_documents)
    facts = [measured_facts(item, data, policy, raw_documents, file_sha256) for item, data in run_documents]
    metrics = deepcopy(observations)
    qualities = []
    for fact, (item, data) in zip(facts, run_documents):
        references = [(source, value) for source, value in reference_documents
                      if source.get("run_id", item["run_id"]) == item["run_id"]]
        if len(references) > 1:
            raise MeasurementError("Duplicate same-run reference")
        fact["quality"] = None
        if references and data["schema"] == "rhythm-streaming-pcm-evidence.v2":
            reference_item, reference_data = references[0]
            fact["quality"] = streaming_reference_quality(item, data, reference_item, reference_data)
            qualities.append((item["run_id"], fact["quality"]))
    # No undeclared aggregation across repetitions or acoustic→perceived-A3 conversion.
    if len(qualities) == 1:
        run_id, quality = qualities[0]
        known = {("primary_tempo_mean_absolute_error", "bpm"): quality["tempo"]["absolute_error_bpm"]["mean"],
                 ("primary_tempo_answer_coverage", "ratio"): quality["tempo"]["answer_coverage"]}
        for requirement in protocol["requirements"]:
            key = requirement["meaning"], requirement["unit"]
            if requirement["group"] == "tempo" and key in known and requirement["id"] not in metrics:
                metrics[requirement["id"]] = {"value": known[key], "unit": requirement["unit"], "meaning": requirement["meaning"],
                    "run_ids": [run_id], "reference_id": quality["reference_document_sha256"],
                    "evaluator_id": file_sha256(Path(__file__))}
    if completed_resources is not None:
        facts.append(deepcopy(completed_resources))
        for requirement in protocol["requirements"]:
            if requirement["group"] == "cpu":
                metrics[requirement["id"]] = {**completed_resources["cpu"],
                    "run_ids": completed_resources["run_ids"], "evaluator_id": completed_resources["evaluator_id"],
                    "applicability": "observed_invocation_only", "invocation_id": completed_resources["invocation_id"]}
    for requirement in protocol["requirements"]:
        metrics.setdefault(requirement["id"], {"value": None, "unit": requirement["unit"],
            "meaning": requirement["meaning"], "reason": "No same-run evaluator/reference or complete declared cost scope is available"})
    unknown = ([CALIBRATION_UNKNOWN] if completed_resources is not None else
               ["full policy cost scope/reduction is not established by direct-child or ingest-only observations"])
    return {"schema": "rhythm-policy-metrics.v1", "scope": deepcopy(protocol["scope"]),
            "policy": deepcopy(policy),
            "measured_document_sha256": {item["run_id"]: item["sha256"] for item, _ in run_documents},
            "metrics": metrics, "available_measurements": facts, "binding_unknown": unknown}
