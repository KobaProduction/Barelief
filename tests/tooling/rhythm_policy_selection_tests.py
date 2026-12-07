"""Mechanical finite-policy oracles, not fabricated audio-quality evidence."""
from copy import deepcopy
from fractions import Fraction
from hashlib import sha256 as sha256_bytes
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

TOOLS = Path(__file__).parents[2] / "tools/rhythm"
sys.path.insert(0, str(TOOLS))

from evaluate_replay import sha256
from measurement import MeasurementError
from measurement._forecast_checkpoint import _Update, _at_checkpoint, _frame_update, _held_state
from measurement._streaming_profile import ADAPTIVE_FAMILY, ADAPTIVE_FLAG, CONTEXTUAL_ACCENT_FLAG
from measurement._streaming_profile import bind_streaming_refinement, bind_streaming_refinement_argv
from measurement._selection import REQUIRED_GROUPS, select_policy
from measurement._policy_resources import COST_SCOPE, CALIBRATION_UNKNOWN
from measurement._policy_metrics import streaming_synthetic_quality, streaming_reference_quality, produce_metrics, streaming_execution_context, _terminal_facts
from select_policy import STREAMING_GEOMETRY, SUPPORTED_PROFILE, SUPPORTED_RELEASE, load_candidate, runner_command


def policy(name, mode="refine-when-needed", budget=30000, period=1):
    return {"id": name, "tempo_refinement": mode, "budget_ops": budget, "refinement_period_frames": period}


def streaming_graph_fixture(chosen, controlled=False):
    # Metadata decoder oracle only; the platform regression uses the actual C++ graph.
    rows = [("AudioSource", {"sample_rate": 48000, "output_count": 1}),
            ("PcmResampler", {"input_rate": 48000, "output_rate": 36000, "mode": "speex_q15", "quality": 5}),
            ("FrameBuffer", {"size": 4096, "hop_samples": 600}),
            ("WindowFunction", {"size": 4096, "function": "hann", "periodic": True}),
            ("RealFourier", {"fft_size": 4096}),
            ("RhythmFeatures", {"feature_bins": 96, "input_representation": "peak_amplitude"}),
            ("AmplitudePhase", {"fft_size": 4096, "sample_rate": 36000, "representation": "peak_amplitude",
                                "normalize": True, "positive_half": True, "include_dc": True, "real_endpoints": True}),
            ("RhythmAnalyzer", {"sample_rate": 36000, "feature_bins": 96, "feature_rate_fps": 60,
                                "feature_window_samples": 4096, "feature_hop_samples": 600,
                                **{key: chosen[key] for key in ("tempo_refinement", "budget_ops", "refinement_period_frames")}})]
    if controlled:
        rows[-1][1].update(accent_source_model="controlled-signatures.v1", accent_channel_count=2,
                           accent_0_first=0, accent_0_count=1, accent_0_kind="Bass", accent_0_provenance=101, accent_0_group=1,
                           accent_1_first=32, accent_1_count=33, accent_1_kind="Hat", accent_1_provenance=201, accent_1_group=2)
    rows[-1][1].update({"adaptive_"+key: value for key, value in chosen.get("adaptive_refinement", {}).items()})
    def value(number):
        return {"dtype": "uint64", "decimal": str(number)} if type(number) is int else number
    return {"version": 5, "processing_version": 4,
            "execution_interval": {"numerator": {"dtype": "int64", "decimal": "1"},
                                   "denominator": {"dtype": "uint64", "decimal": "60"}},
            "nodes": [{"id": index, "kind": kind, "enabled": True,
                       "parameters": {"values": [{"key": key, "value": value(number)} for key, number in parameters.items()]}}
                      for index, (kind, parameters) in enumerate(rows)]}


def stock_timing_fixture(origin):
    return {"availability": "available", "meaning": "declared_replay_source_clock_not_ADC_or_UTC_synchronization",
            "provider_id": "1", "provider_epoch": "1", "source_domain_id": "1", "source_epoch": "1",
            "mapping_ref": "1", "mapping_flags": 8191, "monotonic_origin_ns": origin, "valid_ns_begin": origin,
            "valid_ns_end": "18446744073709551615", "source_origin_sample": "0", "source_origin_s": 0,
            "affine_rate": 1, "offset_error_s": 0, "drift_error": 0, "coordinate_error_s": 0,
            "primitive_leases_s": [None]*8, "required_lead_s": None, "visibility_lag_bound_s": None,
            "visibility_boundary": 0, "source_boundary": 1}


def owner_timing_fixture(origin, ioi=9):
    leases = [9, ioi, 9, 9, 9, 9, 9, 9]
    declaration = json.dumps([leases, .17, 0], separators=(",", ":"))
    return {**stock_timing_fixture(origin), "primitive_leases_s": leases, "required_lead_s": .17,
            "visibility_lag_bound_s": 0, "visibility_boundary": 1,
            "caller_owner_timing": {"declaration": declaration, "sha256": sha256_bytes(declaration.encode()).hexdigest()}}


def protocol():
    meanings = {"phenomenal_accents": "perceived_phenomenal_accents", "cpu": "complete_process_cpu",
                "physical_ram": "observed_process_lifetime_peak_working_set"}
    requirements = [{"id": group, "group": group, "meaning": meanings.get(group, "fixture:" + group),
                     "unit": "ns" if group == "cpu" else "byte" if group == "physical_ram" else "ratio",
                     "maximum": "9007199254740994" if group == "cpu" else 1000 if group == "physical_ram" else 1}
                    for group in sorted(REQUIRED_GROUPS)]
    return {"schema": "rhythm-policy-protocol.v1", "policy_family": "uniform_streaming.v1",
            "scope": {"workload_id": "mechanical-only", "profile_id": SUPPORTED_PROFILE, "input_sha256": "a"*64,
                      "release_policy_id": SUPPORTED_RELEASE, "consumer_scope_id": "consumers", "cost_scope_id": "all-phases-pids"},
            "policies": [policy("first"), policy("second", period=2)],
            "requirements": requirements, "cpu_interval_procedure_id": "fixture-paired-interval"}


def evidence(spec, which):
    run = which + ":run"
    return {"schema": "rhythm-policy-evidence.v1", "policy": deepcopy(next(p for p in spec["policies"] if p["id"] == which)),
            "scope": deepcopy(spec["scope"]), "run_ids": [run],
            "graph_sha256": "b"*64,
            "observations": {r["id"]: {"value": "9007199254740993" if r["group"] == "cpu" else 0,
                                      "unit": r["unit"], "meaning": r["meaning"], "run_ids": [run],
                                      "evaluator_id": "mechanical-fixture", "reference_id": "fixture-not-corpus"}
                             for r in spec["requirements"]}}


def interval(spec, left, right, low, high):
    return {"left": left, "right": right, "lower_ns": low, "upper_ns": high,
            "procedure_id": spec["cpu_interval_procedure_id"], "scope": deepcopy(spec["scope"]),
            "run_pairs": [[left + ":run", right + ":run"]]}


def external_clock_fixture():
    item = {"run_id": "external", "sha256": "b"*64}
    reference_item = {"run_id": "external", "sha256": "c"*64}
    reference = {"schema": "rhythm-groundtruth.v1", "track_id": "external-clock",
                 "provenance": {"semantics": "declared external project clock", "audio_sha256": "a"*64,
                                "reference_semantics": {"tempo": "explicit source tempo markers"}},
                 "epochs": [{"epoch": 1, "start_s": 0, "end_s": 3, "onsets_s": None, "beats_s": None,
                             "tempo": [{"start_s": 0, "end_s": 2, "bpm": 120},
                                       {"start_s": 2, "end_s": 3, "bpm": 110}]}]}
    frames = []
    for index, bpm in enumerate((60, None, 110)):
        alternatives = [] if bpm is None else [[1, bpm, 60/bpm, .5, .2, .4, .1, .05, .25]]
        octave = [3 if index == 2 else 0, index, 0 if index != 1 else 9, 110 if index == 2 else 0, 0, 0]
        frames.append({"key": {"epoch": "1"}, "content": {"availability": "available", "center_s": index+.5},
                       "top1": {"present": bpm is not None, "bpm": bpm},
                       "projection": {"musical_payload_available": True, "candidate_count": len(alternatives)},
                       "decision_trace": {
                           "alternatives": {"port": 13, "availability": "available", "raw_status_code": 0,
                                            "columns": ["mask", "bpm", "period_s", "raw_score", "ioi_support", "acf_support", "phase_support", "phase_penalty", "t_obs"],
                                            "rows": alternatives},
                           "octave": {"port": 19, "availability": "available", "raw_status_code": 0,
                                      "columns": ["mask", "status", "reason", "chosen_bpm", "gap", "groups"],
                                      "values": octave, "chosen_bpm": 110 if index == 2 else None,
                                      "gap": 0 if index == 2 else None}}})
    actual = {"schema": "rhythm-streaming-pcm-evidence.v2", "identity": {"source_sha256": "a"*64},
              "run": {"accepted_source_samples": "144000"}, "profile": {"source_rate_hz": 48000}, "frames": frames}
    return item, actual, reference_item, reference


def forecast_checkpoint_fixture():
    # Frozen independent 120 BPM truth and one owner action opportunity.
    item, actual, reference_item, reference = external_clock_fixture()
    epoch = reference["epochs"][0]
    epoch.update(end_s=4.5, beats_s=[4.0])
    reference["provenance"]["forecast_checkpoints"] = {
        "consumer_boundary": "OwnerCohortLinearization", "match_tolerance_samples": 0,
        "opportunities": [{"action_sample": 183840, "truth_sample": 192000}],
    }
    actual["identity"].update(prepared_context_generation="1", monotonic_provider="std.chrono.steady_clock.nanoseconds")
    actual["timing_binding"] = owner_timing_fixture("1000000000")
    actual["storage"] = {"observer_enabled": True}
    actual["profile"]["streaming_timing_kind"] = 2
    actual["run"] = {"accepted_source_samples": "216000", "complete": True}
    actual["failure_outcomes"] = []

    def frame(original, invocation, visible, owner_ns, timely, target):
        frame = deepcopy(original)
        frame["key"].update(prepared_context_generation="1", producer_invocation=str(invocation))
        frame["outcome"] = {"header": {"key_presence_mask": 15, "prepared_context_generation": "1",
                                      "producer_invocation": str(invocation), "disposition": 1,
                                      "analysis_version": str(invocation), "kernel_profile": "2"}}
        frame["streaming_control"] = 0
        frame["publication"] = {"owner_linearization_ns": str(owner_ns), "owner_mapping_ref": "1",
                                "first_selected_callback_ns": str(owner_ns+1), "last_selected_callback_ns": str(owner_ns+2),
                                "first_accepted_source_frontier_end": "172800"}
        frame["projection"].update(complete_port_mask=255, legacy_complete_port_mask=4095)
        state_columns = ["mask", "bpm", "period_s", "grid_period_s", "grid_phase_s", "next_beat_s", "bpm_per_s",
                         "raw_support", "periodicity", "last_acf_t_obs", "activity", "onset_contrast",
                         "forecast_target_nominal_s", "forecast_previous_tick_nominal_s",
                         "publication_lower_s", "publication_upper_s", "forecast_target_lower_s",
                         "forecast_target_upper_s", "forecast_previous_tick_lower_s", "forecast_previous_tick_upper_s",
                         "forecast_required_lead_s", "forecast_lead_lower_s", "forecast_lead_upper_s",
                         "forecast_nominal_lead_s", "visibility_lag_bound_s", "publication_mapping_error_s"]
        mask = (15 << 13) | (3 << 11) | ((1 << 4) if timely else 0)
        state_values = [mask, 0, 0, 0, 0, target if timely else 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        *visible, target, target, 3.5, 3.5, .17, 0, 0, 0, 0, 0]
        grid_columns = ["mask", "status", "reason", "score", "t_obs", "t_ready", "age_s", "t_pub",
                        "support_lower_s", "support_upper_s", "source_data_ready_s", "input_materialized_s",
                        "ready_lower_s", "ready_upper_s", "age_lower_s", "age_upper_s", "expiry_lower_s",
                        "expiry_upper_s", "timing_status", "timing_reason", "expiry_scope"]
        grid_values = [(3 << 13) | (3 << 5), 2, 0, 0, 0, 0, 0, 0, 3.55, 3.6,
                       0, 0, 0, 0, 0, 0, 4.10, 4.10, 1, 0, 1]
        def payload(port, columns, values):
            return {"port": port, "availability": "available", "raw_status_code": 0,
                    "columns": columns, "values": values}
        frame["decision_trace"].update({
            "state": payload(16, state_columns, state_values),
            "grid_estimate": {**payload(12, grid_columns, grid_values), "row": 2},
            "forecast": payload(18, ["forecast_disposition", "forecast_reason",
                                     "forecast_horizon_kind", "forecast_horizon_certificate"],
                                ["1", "0", "1", "1"] if timely else ["2", "10", "1", "0"]),
        })
        return frame

    saved = actual["frames"]
    actual["frames"] = [
        frame(saved[0], 1, (3.70, 3.71), 4705000000, True, 4),
        frame(saved[1], 2, (3.85, 3.86), 4855000000, False, 4),
        frame(saved[2], 3, (3.9, 3.91), 4905000000, False, 4),
    ]
    return item, actual, reference_item, reference


def receiver_checkpoint_fixture():
    item, actual, reference_item, reference = forecast_checkpoint_fixture()
    actual["identity"]["source_clock_epoch"] = "1"
    contract = reference["provenance"]["forecast_checkpoints"]
    contract.update(consumer_boundary="ReplayReceiverAcceptance", required_lead_samples=8640)
    for frame, observed in zip(actual["frames"], (4820000000, 4856000000, 4906000000)):
        frame["projection"]["available_port_mask"] = 255
        frame["feature_dependency"] = {"ingress_ticket": "73", "accepted_source_end": "172800"}
        publication = frame["publication"]
        publication["last_accepted_source_frontier_end"] = "172800"
        header = frame["outcome"]["header"]
        receipt = {key: header[key] for key in (
            "prepared_context_generation", "producer_invocation", "analysis_version", "kernel_profile")}
        publication["replay_receiver_acceptance"] = dict(
            receipt, monotonic_ns=str(observed), provider_epoch="1", mapping_ref="1", source_epoch="1",
            ingress_ticket="73", accepted_source_frontier_end="172800")
    return item, actual, reference_item, reference


def completed_fixture(root, controlled=False, adaptive=False):
    """Mechanical receipt validator fixture, never measured CPU/quality evidence."""
    def write(path, value):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(value), encoding="utf-8")
        return path
    def reference(path):
        return {"path": str(path), "sha256": sha256(path)}
    spec = protocol()
    spec["policies"] = [spec["policies"][0]]
    spec["scope"]["cost_scope_id"] = COST_SCOPE
    spec["scope"]["consumer_scope_id"] = "rhythm-streaming-pcm-evidence.v2"
    wav, binary = root/"input.wav", root/"rhythm_replay.exe"
    wav.write_bytes(b"mechanical receipt input, not audio")
    binary.write_bytes(b"mechanical streaming identity, never executed")
    spec["scope"]["input_sha256"] = sha256(wav)
    chosen = spec["policies"][0]
    if adaptive:
        spec["policy_family"] = ADAPTIVE_FAMILY
        chosen["adaptive_refinement"] = {"maximum_period_frames": 8, "stable_frames": 1}
    basis = deepcopy(spec)
    basis["scope"]["cost_scope_id"] = "original-diagnostic-prefix"
    write(root/"basis.json", basis)
    graph = streaming_graph_fixture(chosen, controlled)
    for phase in ("producer", "apply"):
        write(root/(phase+"-streaming/graph.json"), graph)
    identity = {"source_sha256": sha256(wav), "binary_sha256": sha256(binary),
                "graph_sha256": sha256(root/"producer-streaming/graph.json"), "workers": 2,
                "packet_samples": 97, "source_clock_epoch": "1", "prepared_context_generation": "1", "source_clock_domain": "mechanical-local",
                "monotonic_provider": "std.chrono.steady_clock.nanoseconds"}
    profile = {"id": SUPPORTED_PROFILE, "source_release_policy": SUPPORTED_RELEASE,
               **STREAMING_GEOMETRY, "streaming_timing_kind": 2, "policy_id": chosen["id"], **{key: chosen[key] for key in
               ("tempo_refinement", "budget_ops", "refinement_period_frames")}}
    if controlled:
        profile.update(accent_source_model="controlled-signatures.v1", external_accents=True, effective_onset_channels=2,
                       configured_onset_channels=0)
    if adaptive:
        profile["adaptive_refinement"] = chosen["adaptive_refinement"]
    run = {"complete": True, "intended_source_samples": "1000", "accepted_source_samples": "1000",
           "accepted_source_frontier_end": "1000", "emitted_target_samples": "750"}
    documents = []
    for phase, origin in (("producer", "42001"), ("apply", "52001")):
        path = write(root/(phase+"-streaming/streaming-pcm-evidence.json"), {"schema": "rhythm-streaming-pcm-evidence.v2",
                     "identity": identity, "profile": profile, "run": run, "storage": {"observer_enabled": True},
                     "frames": [{"mechanical_extent_fixture": True}] if adaptive else [],
                     "timing_binding": stock_timing_fixture(origin), "mechanical_fixture_phase": phase})
        documents.append({**reference(path), "run_id": "first:"+phase})
    documents.append(reference(root/"producer-streaming/graph.json"))
    setup = {"python": sys.executable, "binary": str(binary), "binary_sha256": sha256(binary),
             "input": str(wav), "protocol": str(root/"basis.json"), "selector": str(TOOLS/"select_policy.py"),
             "producer_command": [str(binary), "--graph", "streaming-rhythm", "--streaming-timing", "corrected-paced",
                 "--streaming-policy-id", "first", "--streaming-tempo-refinement", "refine-when-needed", "--streaming-budget-ops", "30000",
                 "--streaming-refinement-period-frames", "1", "--dsp-workers", "2", "--packet-samples", "97",
                 "--input", str(wav), "--out", str(root/"producer-streaming")]}
    if controlled:
        setup["producer_command"].append("--streaming-controlled-c1")
    if adaptive:
        setup["producer_command"] += [ADAPTIVE_FLAG, "[8,1]"]
    write(root/"setup.json", setup)
    body = "mechanical retained controller identity fixture"
    import hashlib
    write(root/"source.json", {"controller_body": {"sha256": hashlib.sha256(body.encode()).hexdigest()},
          "setup_sha256": sha256(root/"setup.json"), "streaming_source_identity": "f"*64,
          "streaming_source_manifest": str(root/"streaming-source.json")})
    write(root/"streaming-source.json", {"source_identity": "f"*64})
    selection = {"schema": "rhythm-policy-selection.v1", "scope": basis["scope"], "policy_family": spec["policy_family"],
                 "assessment_status": "Uncertified", "selected_policy": None, "diagnostic_policy": chosen,
                 "streaming_workers": 2, "streaming_packet_samples": 97, "streaming_binary_sha256": sha256(binary),
                 "execution_graph_sha256": identity["graph_sha256"], "execution": {"runner_returncode": 0, "binding_status": "verified"}}
    if controlled:
        selection.update(streaming_accent_source_model="controlled-signatures.v1", streaming_replay_timing="corrected-paced",
                         streaming_replay_graph_bound=True)
    if adaptive:
        applied = list(setup["producer_command"])
        applied[applied.index("--out")+1] = str(root/"apply-streaming")
        selection.update(execution_argv=applied, adaptive_source_origin_ns="42001", streaming_replay_timing="corrected-paced",
                         streaming_replay_graph_bound=True)
    write(root/"selection.json", selection)
    base_ns = time.time_ns()-20_000_000_000
    filetime = lambda seconds: (base_ns+int(seconds*1_000_000_000)+11644473600000000000)//100
    rows = []
    for pid, parent, image, begin, end, cpu, peak in [(10, 99, "python.exe", 0, 9, 200000000, 20),
            (11, 10, "rhythm_replay.exe", 1, 3, 3000000000, 100),
            (12, 10, "python.exe", 4, 8, 400000000, 80), (13, 12, "rhythm_replay.exe", 5, 7, 4000000000, 110)]:
        born = filetime(begin)
        proof = {"kind": "direct_Popen_handle"} if pid == 10 else {"kind": "parent_creation_exit_bounds",
                 "handle_parent_pid": parent, "child_creation": born, "parent_creation": filetime(4 if parent == 12 else 0)}
        rows.append({"pid": pid, "parent_pid": parent, "image": image, "creation_filetime_100ns": str(born),
                     "process_times": {"created": born, "exited": filetime(end)}, "cpu_available": True,
                     "kernel_cpu_ns": "0", "user_cpu_ns": str(cpu), "total_cpu_ns": str(cpu),
                     "memory_available": True, "process_memory": {"peak_working_set_bytes": str(peak)}, "ancestry_proof": proof})
    write(root/"owned.json", rows)
    (root/"samples.jsonl").write_text("\n".join(json.dumps(row) for row in rows)+"\n", encoding="utf-8")
    write(root/"receipt.json", {"state": "TERMINAL", "exit_code": 0, "name": "fixture", "launched_pid": 10,
          "ctest_pid": 10, "controller_pid": 99, "observation_protocol": "handle_parent_lifetime_v2",
          "command": [sys.executable, "-c", body, str(root/"setup.json")],
          "owned_processes_sha256": sha256(root/"owned.json"), "samples_sha256": sha256(root/"samples.jsonl")})
    write(root/"guard.json", {"state": "PASS", "unknown": [], "owned_orphans_found": [],
          "termination_performed": False, "stage": "fixture", "excluded_invalid_parent_chains": [],
          "discovery_classifications": [], "known_own_descendants": [{"pid": row["pid"],
          "state": "owned_terminal", "creation_filetime_100ns": row["creation_filetime_100ns"]} for row in rows]})
    for phase, seconds in [("producer", 2), ("apply", 6)]:
        for name in ("streaming-pcm-evidence.json", "graph.json"):
            os.utime(root/(phase+"-streaming"+"/"+name), ns=(base_ns+seconds*1_000_000_000,)*2)
    os.utime(root/"selection.json", ns=(base_ns+7_500_000_000,)*2)
    resource = {"cost_scope_id": COST_SCOPE, "producer_run_id": "first:producer", "apply_run_id": "first:apply"}
    for key, name in [("receipt", "receipt.json"), ("owned_processes", "owned.json"), ("samples", "samples.jsonl"),
                      ("guard", "guard.json"), ("setup", "setup.json"), ("source_manifest", "source.json"),
                      ("streaming_source_manifest", "streaming-source.json"), ("selection", "selection.json"), ("basis_protocol", "basis.json")]:
        resource[key] = reference(root/name)
    candidate = {"schema": "rhythm-policy-candidate.v1", "policy": chosen, "documents": documents,
                 "completed_resources": resource}
    write(root/"candidate.json", candidate)
    write(root/"protocol.json", spec)
    return spec, candidate


def refresh_completed_fixture(root, candidate):
    """Rebind edited mechanical inputs so negatives exercise semantics, not stale SHA."""
    resource = candidate["completed_resources"]
    receipt_path = Path(resource["receipt"]["path"])
    receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
    for key in ("owned_processes", "samples"):
        receipt[key+"_sha256"] = sha256(Path(resource[key]["path"]))
    receipt_path.write_text(json.dumps(receipt), encoding="utf-8")
    for ref in resource.values():
        if isinstance(ref, dict) and "path" in ref:
            ref["sha256"] = sha256(Path(ref["path"]))
    for ref in candidate["documents"]:
        ref["sha256"] = sha256(Path(ref["path"]))
    (root/"candidate.json").write_text(json.dumps(candidate), encoding="utf-8")


class SelectionTests(unittest.TestCase):
    def test_contextual_accent_invocation_is_outside_existing_streaming_protocols(self):
        chosen = policy("uniform")
        bind_streaming_refinement(chosen, chosen)
        bind_streaming_refinement_argv(["runner"], chosen)
        with self.assertRaisesRegex(MeasurementError, "Postdurational accent execution"):
            bind_streaming_refinement(dict(chosen, contextual_accent_model="postdurational-median3.v1"), chosen)
        for flag in (CONTEXTUAL_ACCENT_FLAG, CONTEXTUAL_ACCENT_FLAG + "=true"):
            with self.assertRaisesRegex(MeasurementError, "Postdurational accent argv"):
                bind_streaming_refinement_argv(["runner", flag], chosen)
    def test_strict_pair_dominance_and_tie_use_predeclared_order_not_noisy_minimum(self):
        spec = protocol()
        spec["policies"][0]["tempo_refinement"] = "refine-when-ready"
        rows = [evidence(spec, "second"), evidence(spec, "first")]
        strict = select_policy(spec, rows, [interval(spec, "second", "first", -4, -1)])
        self.assertEqual(strict["selected_policy"]["id"], "second")
        self.assertEqual(strict["winner_status"], "EmpiricalStrictWinner")
        tie = select_policy(spec, rows, [interval(spec, "second", "first", -2, 1)])
        self.assertEqual(tie["selected_policy"]["id"], "first")
        self.assertEqual(tie["selected_policy"]["tempo_refinement"], "refine-when-ready")
        self.assertEqual(tie["tie_candidates"], ["first", "second"])
        self.assertEqual(tie["winner_status"], "Unknown")

    def test_violation_overrides_unknown_and_all_violations_only_gives_no_feasible(self):
        spec = protocol()
        first, second = evidence(spec, "first"), evidence(spec, "second")
        first["observations"].pop("phenomenal_accents")
        first["observations"]["physical_ram"]["value"] = 1001
        second["observations"]["physical_ram"]["value"] = 1001
        result = select_policy(spec, [first, second])
        self.assertEqual(result["assessment_status"], "NoFeasibleCandidate")
        self.assertIsNone(result["selected_policy"])
        result = select_policy(spec, [first])
        self.assertEqual(result["assessment_status"], "Uncertified")
        self.assertEqual(result["assessments"][0]["status"], "Infeasible")
        self.assertEqual(result["assessments"][1]["status"], "Uncertified")

    def test_missing_group_and_zero_are_distinct_and_exact_large_integer_limit(self):
        spec = protocol()
        first = evidence(spec, "first")
        first["observations"]["cpu"]["value"] = "9007199254740995"
        result = select_policy(spec, [first])
        self.assertEqual(result["assessments"][0]["violations"], ["cpu"])
        spec["requirements"] = [r for r in spec["requirements"] if r["group"] != "phenomenal_accents"]
        first = evidence(spec, "first")
        result = select_policy(spec, [first])
        self.assertIn("missing requirement group: phenomenal_accents", result["assessments"][0]["unknown"])
        self.assertEqual(result["assessments"][0]["checks"]["physical_ram"]["status"], "Pass")

    def test_invalid_settings_bindings_manual_pass_and_proxy_meanings_reject(self):
        mutations = [lambda s, e: s["policies"][0].update(refinement_period_frames=0),
                     lambda s, e: s.update(policy_family="adaptive_streaming.v1"),
                     lambda s, e: s["policies"][1].update(mode="refine-when-ready"),
                     lambda s, e: e["scope"].update(profile_id="different"),
                     lambda s, e: e["observations"]["tempo"].update(value=True),
                     lambda s, e: e["observations"]["tempo"].update(run_ids=["other:run"]),
                     lambda s, e: next(r for r in s["requirements"] if r["group"] == "phenomenal_accents").update(meaning="acoustic_onsets")]
        for mutate in mutations:
            spec = protocol()
            row = evidence(spec, "first")
            mutate(spec, row)
            with self.subTest(mutation=mutate), self.assertRaises(MeasurementError):
                select_policy(spec, [row])

    def test_cycles_and_foreign_pair_evidence_do_not_create_a_winner(self):
        spec = protocol()
        spec["policies"].append(policy("third", period=4))
        rows = [evidence(spec, p["id"]) for p in spec["policies"]]
        pairs = [interval(spec, "first", "second", -4, -1), interval(spec, "second", "third", -4, -1),
                 interval(spec, "third", "first", -4, -1)]
        result = select_policy(spec, rows, pairs)
        self.assertEqual(result["assessment_status"], "AssessmentInvalid")
        self.assertIsNone(result["selected_policy"])
        pairs[0]["run_pairs"] = [["other", "second:run"]]
        with self.assertRaises(MeasurementError):
            select_policy(spec, rows, pairs)

    def test_selected_policy_reaches_existing_runner_options_and_unknown_never_runs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            pcm = root / "input.wav"
            pcm.write_bytes(b"mechanical argv fixture, not an audio-quality experiment")
            binary = root / "runner.exe"
            binary.write_bytes(b"mechanical binary binding fixture")
            spec = protocol()
            spec["scope"]["input_sha256"] = sha256(pcm)
            selected = select_policy(spec, [evidence(spec, "first"), evidence(spec, "second")])
            execution = dict(streaming_replay_graph_bound=True, streaming_replay_timing="corrected-paced",
                             streaming_binary_sha256=sha256(binary), streaming_workers=4, streaming_packet_samples=4096)
            selected.update(execution)
            command = runner_command(selected, binary, pcm, root / "out")
            self.assertEqual(command[1:9], ["--graph", "streaming-rhythm", "--streaming-timing", "corrected-paced",
                                            "--streaming-policy-id", "first", "--streaming-tempo-refinement", "refine-when-needed"])
            self.assertEqual(command[9:13], ["--streaming-budget-ops", "30000", "--streaming-refinement-period-frames", "1"])
            unknown = select_policy(spec, [])
            unknown["diagnostic_policy"] = spec["policies"][1]
            with self.assertRaises(MeasurementError):
                runner_command(unknown, binary, pcm, root / "out")
            with self.assertRaises(MeasurementError):
                runner_command(unknown, binary, pcm, root / "out", diagnostic=True)
            unknown.update(execution)
            diagnostic = runner_command(unknown, binary, pcm, root / "out", diagnostic=True)
            self.assertEqual(diagnostic[6], "second")
            self.assertEqual(diagnostic[12], "2")
            unknown.update(streaming_workers=2, streaming_packet_samples=97)
            with self.assertRaises(MeasurementError):
                runner_command(unknown, binary, pcm, root/"different-packet", diagnostic=True)
            inherited = runner_command(unknown, binary, pcm, root/"same-context", diagnostic=True, packet_samples=97)
            self.assertEqual(inherited[inherited.index("--dsp-workers")+1], "2")
            self.assertEqual(inherited[inherited.index("--packet-samples")+1], "97")
            pcm.write_bytes(b"different input")
            with self.assertRaises(MeasurementError):
                runner_command(selected, binary, pcm, root / "out")

    def test_linked_midi_note_ons_cannot_supply_a_perceived_accent_observation(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            spec = protocol()
            spec["requirements"] = [r for r in spec["requirements"] if r["group"] in ("phenomenal_accents", "tempo")]
            chosen = spec["policies"][0]
            def put(name, value):
                path = root / name
                path.write_text(json.dumps(value), encoding="utf-8")
                return path

            graph = put("graph.json", streaming_graph_fixture(chosen))
            source = put("streaming.json", {"schema": "rhythm-streaming-pcm-evidence.v2",
                "profile": {"id": SUPPORTED_PROFILE, "source_release_policy": SUPPORTED_RELEASE,
                            "policy_id": chosen["id"], "streaming_timing_kind": 2, **STREAMING_GEOMETRY,
                            **{key: chosen[key] for key in ("tempo_refinement", "budget_ops", "refinement_period_frames")}},
                "identity": {"source_sha256": spec["scope"]["input_sha256"], "graph_sha256": sha256(graph),
                             "monotonic_provider": "std.chrono.steady_clock.nanoseconds", "workers": 1,
                             "packet_samples": 4096},
                "run": {"complete": True}, "timing_binding": stock_timing_fixture("20001")})
            reference = put("reference.json", {"schema": "rhythm-groundtruth.v1", "track_id": "midi-fixture",
                "provenance": {"semantics": "nominal source MIDI events", "audio_sha256": spec["scope"]["input_sha256"],
                               "reference_semantics": {"onsets": "midi_note_on", "tempo": "source MIDI tempo"}},
                "epochs": [{"epoch": 1, "start_s": 0, "end_s": 1, "onsets_s": [.4],
                            "tempo": [{"start_s": 0, "end_s": 1, "bpm": 120}]}]})
            spec_path = put("protocol.json", spec)
            values = evidence(spec, "first")["observations"]
            values["tempo"]["reference_id"] = sha256(reference)
            for name, reference_id, expected in (("midi", sha256(reference), "Unknown"),
                                                  ("midi-hex", sha256(reference).upper(), "Unknown"),
                                                  ("external", "independent-external-listener-evaluation", "Pass")):
                with self.subTest(reference=name):
                    values["phenomenal_accents"]["reference_id"] = reference_id
                    metrics = put("metrics.json", {"schema": "rhythm-policy-metrics.v1", "scope": spec["scope"],
                        "policy": chosen, "measured_document_sha256": {"first:run": sha256(source)}, "metrics": values})
                    candidate = put("candidate.json", {"schema": "rhythm-policy-candidate.v1", "policy": chosen,
                        "documents": [{"path": p.name, "sha256": sha256(p), "run_id": "first:run"}
                                      for p in (graph, source, reference, metrics)]})
                    output = root / f"{name}-selection.json"
                    run = subprocess.run([sys.executable, str(TOOLS / "select_policy.py"), "--protocol", str(spec_path),
                                          "--candidate", str(candidate), "--out", str(output)], capture_output=True, text=True)
                    self.assertEqual(run.returncode, 0, run.stderr)
                    result = json.loads(output.read_text(encoding="utf-8"))
                    assessment = result["assessments"][0]
                    self.assertEqual(assessment["checks"]["tempo"]["status"], "Pass")
                    self.assertEqual(assessment["checks"]["phenomenal_accents"]["status"], expected)
                    if expected == "Unknown":
                        self.assertIn("A3 observation is linked to MIDI note-on groundtruth", assessment["unknown"])

    def test_typed_numeric_documents_reach_public_cli_runner_and_reject_wrong_execution_scope(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            pcm = root / "input.wav"
            pcm.write_bytes(b"mechanical consumer fixture, no audio-quality claim")
            spec = protocol()
            spec["scope"]["input_sha256"] = sha256(pcm)
            streaming = {"schema": "rhythm-streaming-pcm-evidence.v2",
                      "profile": {"id": SUPPORTED_PROFILE, "source_release_policy": SUPPORTED_RELEASE,
                                  "source_rate_hz": 48000, "target_rate_hz": 36000, "fft_size": 4096,
                                  "hop_samples": 600, "feature_rate_hz": 60, "feature_count": 96,
                                  "representation": "peak_amplitude", "center_convention": "periodic_hann_interval_center",
                                  "end_convention": "exclusive", "policy_id": "first", "tempo_refinement": "refine-when-needed", "streaming_timing_kind": 2,
                                  "budget_ops": 30000, "refinement_period_frames": 1},
                      "identity": {"source_sha256": sha256(pcm), "workers": 2, "packet_samples": 97,
                                   "monotonic_provider": "std.chrono.steady_clock.nanoseconds"},
                      "timing_binding": stock_timing_fixture("20001"),
                      "run": {"complete": True}}
            measured = root / "streaming.json"
            metrics = {"schema": "rhythm-policy-metrics.v1", "scope": spec["scope"], "policy": spec["policies"][0],
                       "measured_document_sha256": {},
                       "metrics": evidence(spec, "first")["observations"]}
            metric_path = root / "metrics.json"
            candidate = {"schema": "rhythm-policy-candidate.v1", "policy": spec["policies"][0],
                         "documents": []}
            candidate_path, spec_path, response = root / "candidate.json", root / "protocol.json", root / "response.json"
            spec_path.write_text(json.dumps(spec), encoding="utf-8")
            graph_path = root / "graph.json"
            calls, stub = root / "calls.jsonl", root / "stub.py"
            stub.write_text("import json,sys\nfrom pathlib import Path\n"
                            f"response=Path({str(response)!r})\ncalls=Path({str(calls)!r})\ngraph=Path({str(graph_path)!r})\n"
                            "args=sys.argv[1:]\n"
                            "with calls.open('a', encoding='utf-8') as log: log.write(json.dumps(args)+'\\n')\n"
                            "out=Path(args[args.index('--out')+1]);out.mkdir()\n"
                            "(out/'streaming-pcm-evidence.json').write_text(response.read_text(encoding='utf-8'),encoding='utf-8')\n"
                            "(out/'graph.json').write_bytes(graph.read_bytes())\n",
                            encoding="utf-8")
            launcher = root / ("runner.cmd" if os.name == "nt" else "runner")
            if os.name == "nt":
                launcher.write_text(f'@"{sys.executable}" "{stub}" %*\n', encoding="utf-8")
            else:
                import shlex
                launcher.write_text(f'#!/bin/sh\nexec {shlex.quote(sys.executable)} {shlex.quote(str(stub))} "$@"\n', encoding="utf-8")
                launcher.chmod(0o700)
            streaming["identity"]["binary_sha256"] = sha256(launcher)

            def rebind_source(document, graph):
                graph_path.write_text(json.dumps(graph), encoding="utf-8")
                document["identity"]["graph_sha256"] = sha256(graph_path)
                measured.write_text(json.dumps(document), encoding="utf-8")
                metrics["measured_document_sha256"]["first:run"] = sha256(measured)
                metric_path.write_text(json.dumps(metrics), encoding="utf-8")
                candidate["documents"] = [{"path": p.name, "sha256": sha256(p), "run_id": "first:run"}
                                          for p in (measured, metric_path, graph_path)]
                candidate_path.write_text(json.dumps(candidate), encoding="utf-8")

            default_graph = streaming_graph_fixture(spec["policies"][0])
            rebind_source(streaming, default_graph)
            response.write_text(json.dumps(streaming), encoding="utf-8")
            command = [sys.executable, str(TOOLS / "select_policy.py"), "--protocol", str(spec_path),
                       "--candidate", str(candidate_path), "--runner", str(launcher), "--input", str(pcm)]
            selected = root / "selected.json"
            refused = subprocess.run(command + ["--out", str(root/"unproven-cost.json"), "--run-out", str(root/"unproven-apply")],
                                     capture_output=True, text=True, timeout=15)
            self.assertEqual(refused.returncode, 2, refused.stderr)
            self.assertFalse(calls.exists(), "unbound caller resource numbers cannot authorize execution")
            command.append("--run-diagnostic")
            done = subprocess.run(command + ["--out", str(selected), "--run-out", str(root / "actual")],
                                  capture_output=True, text=True, timeout=15)
            self.assertEqual(done.returncode, 0, done.stderr)
            result = json.loads(selected.read_text(encoding="utf-8"))
            self.assertIsNone(result["selected_policy"])
            self.assertEqual(result["diagnostic_policy"]["id"], "first")
            self.assertEqual(result["execution"]["binding_status"], "verified")
            actual_args = json.loads(calls.read_text(encoding="utf-8").splitlines()[0])
            self.assertNotIn("--streaming-controlled-c1", actual_args)
            self.assertEqual(actual_args[actual_args.index("--streaming-policy-id")+1], "first")
            self.assertEqual(actual_args[actual_args.index("--streaming-refinement-period-frames")+1], "1")
            self.assertEqual(actual_args[actual_args.index("--dsp-workers")+1], "2")
            self.assertEqual(actual_args[actual_args.index("--packet-samples")+1], "97")
            wrong_scope = deepcopy(spec)
            wrong_scope["scope"]["profile_id"] = "different-profile"
            spec_path.write_text(json.dumps(wrong_scope), encoding="utf-8")
            failed = subprocess.run(command + ["--out", str(root / "wrong-scope.json"), "--run-out", str(root / "wrong-scope")],
                                    capture_output=True, text=True, timeout=15)
            self.assertNotEqual(failed.returncode, 0)
            self.assertEqual(len(calls.read_text(encoding="utf-8").splitlines()), 1)
            self.assertFalse((root / "wrong-scope.json").exists())
            spec_path.write_text(json.dumps(spec), encoding="utf-8")
            adaptive_profile = deepcopy(streaming)
            adaptive_profile["profile"]["adaptive_refinement"] = {"maximum_period_frames": 1, "stable_frames": 1}
            adaptive_graph = deepcopy(default_graph)
            analyzer, = (node for node in adaptive_graph["nodes"] if node["kind"] == "RhythmAnalyzer")
            analyzer["parameters"]["values"].extend(
                {"key": key, "value": {"dtype": "uint64", "decimal": "1"}}
                for key in ("adaptive_maximum_period_frames", "adaptive_stable_frames"))
            calls_before = calls.read_text(encoding="utf-8")
            for name, run, graph in (("adaptive-profile", adaptive_profile, default_graph),
                                      ("adaptive-graph", deepcopy(streaming), adaptive_graph)):
                rebind_source(run, graph)
                rejected = subprocess.run(command + ["--out", str(root/(name+".json")), "--run-out", str(root/name)],
                                          capture_output=True, text=True, timeout=15)
                self.assertNotEqual(rejected.returncode, 0)
                self.assertIn("Adaptive refinement", rejected.stderr)
                self.assertEqual(calls.read_text(encoding="utf-8"), calls_before)
            rebind_source(streaming, default_graph)
            for name in ("geometry", "graph", "schema", "workers", "packet", "missing_context"):
                wrong = deepcopy(streaming)
                if name == "geometry":
                    wrong["profile"]["target_rate_hz"] = 36001
                elif name == "schema":
                    wrong["schema"] = "rhythm-streaming-pcm-evidence.v3"
                elif name == "workers":
                    wrong["identity"]["workers"] = 4
                elif name == "packet":
                    wrong["identity"]["packet_samples"] = 4096
                elif name == "missing_context":
                    del wrong["identity"]["workers"]
                else:
                    wrong["identity"]["graph_sha256"] = "c"*64
                response.write_text(json.dumps(wrong), encoding="utf-8")
                result_path = root / (name+"-result.json")
                failed = subprocess.run(command + ["--out", str(result_path), "--run-out", str(root / name)],
                                        capture_output=True, text=True, timeout=15)
                self.assertNotEqual(failed.returncode, 0)
                self.assertFalse(result_path.exists())

            controlled = deepcopy(streaming)
            controlled["profile"].update(accent_source_model="controlled-signatures.v1", external_accents=True,
                                         effective_onset_channels=2, configured_onset_channels=0)
            controlled["storage"] = {"observer_enabled": True}
            controlled_graph = streaming_graph_fixture(spec["policies"][0], controlled=True)
            rebind_source(controlled, controlled_graph)
            apply_controlled = deepcopy(controlled)
            apply_controlled["timing_binding"] = stock_timing_fixture("30001")
            response.write_text(json.dumps(apply_controlled), encoding="utf-8")
            done = subprocess.run(command + ["--out", str(root/"controlled.json"), "--run-out", str(root/"controlled")],
                                  capture_output=True, text=True, timeout=15)
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertIn("--streaming-controlled-c1", json.loads(calls.read_text(encoding="utf-8").splitlines()[-1]))
            actual_result = json.loads((root/"controlled.json").read_text(encoding="utf-8"))
            self.assertEqual(actual_result["streaming_accent_source_model"], "controlled-signatures.v1")
            calls_before = calls.read_text(encoding="utf-8")
            for name in ("wrong-routes", "unspecified-timing", "private-timing", "missing-observer"):
                source = deepcopy(controlled)
                if name == "unspecified-timing":
                    source.pop("timing_binding")
                elif name == "private-timing":
                    source["timing_binding"].update(required_lead_s=.17, primitive_leases_s=[9.0]*8)
                elif name == "missing-observer":
                    source["storage"]["observer_enabled"] = False
                rebind_source(source, default_graph if name == "wrong-routes" else controlled_graph)
                failed = subprocess.run(command + ["--out", str(root/(name+".json")), "--run-out", str(root/name)],
                                        capture_output=True, text=True, timeout=15)
                self.assertNotEqual(failed.returncode, 0, name)
                self.assertFalse((root/(name+".json")).exists())
            self.assertEqual(calls.read_text(encoding="utf-8"), calls_before)
            rebind_source(controlled, controlled_graph)
            for name in ("returned-model", "returned-timing", "returned-observer"):
                wrong = deepcopy(apply_controlled)
                if name == "returned-model":
                    wrong["profile"].pop("accent_source_model")
                    wrong["profile"].update(external_accents=False, effective_onset_channels=1)
                elif name == "returned-timing":
                    wrong["timing_binding"]["visibility_boundary"] = 1
                else:
                    wrong.pop("storage")
                response.write_text(json.dumps(wrong), encoding="utf-8")
                failed = subprocess.run(command + ["--out", str(root/(name+".json")), "--run-out", str(root/name)],
                                        capture_output=True, text=True, timeout=15)
                message = ("requires the measured heavy observer" if name == "returned-observer" else
                           "Executed accent model or timing policy differs")
                self.assertIn(message, failed.stderr)
                self.assertFalse((root/(name+".json")).exists())

            controlled["timing_binding"] = owner_timing_fixture("40001")
            rebind_source(controlled, controlled_graph)
            applied = deepcopy(controlled)
            applied["timing_binding"] = owner_timing_fixture("50001")
            response.write_text(json.dumps(applied), encoding="utf-8")
            done = subprocess.run(command + ["--out", str(root/"owner.json"), "--run-out", str(root/"owner")],
                                  capture_output=True, text=True, timeout=15)
            self.assertEqual(done.returncode, 0, done.stderr)
            binding = controlled["timing_binding"]["caller_owner_timing"]
            args = json.loads(calls.read_text(encoding="utf-8").splitlines()[-1])
            self.assertEqual(args[args.index("--streaming-owner-timing")+1], binding["declaration"])
            owner_result = json.loads((root/"owner.json").read_text(encoding="utf-8"))
            self.assertEqual(owner_result["streaming_owner_timing_sha256"], binding["sha256"])
            calls_before = calls.read_text(encoding="utf-8")
            for name in ("owner-bad-digest", "owner-applied-slots-mismatch", "owner-invalid-boolean"):
                wrong = deepcopy(controlled)
                request = wrong["timing_binding"]["caller_owner_timing"]
                if name == "owner-bad-digest":
                    request["sha256"] = "0" * 64
                elif name == "owner-applied-slots-mismatch":
                    wrong["timing_binding"]["visibility_lag_bound_s"] = .01
                else:
                    request["declaration"] = request["declaration"].replace("0.17", "true")
                    request["sha256"] = sha256_bytes(request["declaration"].encode()).hexdigest()
                rebind_source(wrong, controlled_graph)
                failed = subprocess.run(command + ["--out", str(root/(name+".json")), "--run-out", str(root/name)],
                                        capture_output=True, text=True, timeout=15)
                self.assertNotEqual(failed.returncode, 0, name)
                self.assertFalse((root/(name+".json")).exists())
            self.assertEqual(calls.read_text(encoding="utf-8"), calls_before)
            rebind_source(controlled, controlled_graph)
            applied["timing_binding"] = owner_timing_fixture("50001", ioi=None)
            response.write_text(json.dumps(applied), encoding="utf-8")
            failed = subprocess.run(command + ["--out", str(root/"different-owner.json"), "--run-out", str(root/"different-owner")],
                                    capture_output=True, text=True, timeout=15)
            self.assertIn("Executed owner timing declaration differs", failed.stderr)
            self.assertFalse((root/"different-owner.json").exists())

    def test_streaming_execution_context_missing_bounds_and_mixed_runs_are_not_defaulted(self):
        self.assertEqual(streaming_execution_context({"identity": {}}), (None, None))
        for workers, packet in ((True, 97), (2, True), (0, 97), (17, 97), (2, 0), (2, 4097)):
            with self.subTest(workers=workers, packet=packet), self.assertRaises(MeasurementError):
                streaming_execution_context({"identity": {"workers": workers, "packet_samples": packet}})
        spec = protocol()
        chosen = spec["policies"][0]
        streaming = {"schema": "rhythm-streaming-pcm-evidence.v2",
                  "profile": {"id": SUPPORTED_PROFILE, "source_release_policy": SUPPORTED_RELEASE,
                              **STREAMING_GEOMETRY, "policy_id": chosen["id"],
                              **{k: chosen[k] for k in ("tempo_refinement", "budget_ops", "refinement_period_frames")}},
                  "identity": {"source_sha256": spec["scope"]["input_sha256"], "graph_sha256": "b"*64},
                  "run": {"complete": True}}
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            measured = root/"streaming.json"
            measured.write_text(json.dumps(streaming), encoding="utf-8")
            candidate = {"schema": "rhythm-policy-candidate.v1", "policy": chosen,
                         "documents": [{"path": measured.name, "sha256": sha256(measured), "run_id": "old"}]}
            path = root/"candidate.json"
            path.write_text(json.dumps(candidate), encoding="utf-8")
            accepted = load_candidate(path, spec)
            self.assertIsNone(accepted["streaming_workers"])
            self.assertIsNone(accepted["streaming_packet_samples"])
            self.assertIn("actual worker/packet execution context is not recorded", accepted["binding_unknown"])
            candidate["documents"] = []
            for name, workers in (("one", 1), ("four", 4)):
                current = deepcopy(streaming)
                current["identity"].update(workers=workers, packet_samples=4096)
                target = root/(name+".json")
                target.write_text(json.dumps(current), encoding="utf-8")
                candidate["documents"].append({"path": target.name, "sha256": sha256(target), "run_id": name})
            path.write_text(json.dumps(candidate), encoding="utf-8")
            with self.assertRaises(MeasurementError):
                load_candidate(path, spec)

    def test_actual_legacy_measurement_cannot_claim_full_quality_or_full_cost(self):
        spec = protocol()
        spec["policies"][0]["tempo_refinement"] = "preliminary-only"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            measured = {"schema": "rhythm-measurements.v1", "run_id": "first:run", "track_id": "fixture",
                        "configuration_id": "first", "configuration": {"streaming_policy": spec["policies"][0]},
                        "input_sha256": "a"*64, "profile": {"id": SUPPORTED_PROFILE, "sample_rate_hz": 36000,
                        "fft_size": 4096, "hop_samples": 600, "window": "hann", "resampler": "fixture"},
                        "processed_extents": [{"epoch": 0, "start_s": 0, "end_s": 1, "intended_end_s": 1}],
                        "streams": [], "timings": None, "prepared_buffers": None}
            measurement_path = root / "measurement.json"
            measurement_path.write_text(json.dumps(measured), encoding="utf-8")
            manifest = {"schema": "rhythm-policy-candidate.v1", "policy": spec["policies"][0],
                        "documents": [{"path": measurement_path.name, "sha256": sha256(measurement_path), "run_id": "first:run"}]}
            candidate_path = root / "candidate.json"
            candidate_path.write_text(json.dumps(manifest), encoding="utf-8")
            candidate = load_candidate(candidate_path, spec)
            self.assertEqual(select_policy(spec, [candidate])["assessment_status"], "Uncertified")
            spec_path, out = root / "protocol.json", root / "selection.json"
            spec_path.write_text(json.dumps(spec), encoding="utf-8")
            done = subprocess.run([sys.executable, str(TOOLS / "select_policy.py"), "--protocol", str(spec_path),
                                   "--candidate", str(candidate_path), "--diagnostic-policy-id", "first", "--out", str(out)],
                                  capture_output=True, text=True, timeout=10)
            self.assertEqual(done.returncode, 0, done.stderr)
            result = json.loads(out.read_text(encoding="utf-8"))
            self.assertIsNone(result["selected_policy"])
            self.assertEqual(result["diagnostic_policy"]["id"], "first")
            self.assertEqual(result["diagnostic_policy"]["tempo_refinement"], "preliminary-only")
            manifest["documents"][0]["sha256"] = "0"*64
            candidate_path.write_text(json.dumps(manifest), encoding="utf-8")
            with self.assertRaises(MeasurementError):
                load_candidate(candidate_path, spec)


    def test_actual_numeric_adapter_keeps_child_prefix_and_full_scope_distinct(self):
        spec = protocol()
        spec["policies"] = [policy("first", budget=40000, period=2)]
        chosen = spec["policies"][0]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            wav, binary, graph_path = root / "input.wav", root / "runner.exe", root / "graph.json"
            wav.write_bytes(b"mechanical source identity; not audio-quality evidence")
            binary.write_bytes(b"mechanical binary identity; never executed")
            graph_path.write_text(json.dumps(streaming_graph_fixture(chosen)), encoding="utf-8")
            spec["scope"]["input_sha256"] = sha256(wav)
            recorded_policy = {"policy_id": chosen["id"], **{key: chosen[key] for key in
                               ("tempo_refinement", "budget_ops", "refinement_period_frames")}}
            cap = {"schema": "rhythm-streaming-pcm-capacity.v1", "consumer_scope": "prepared_producer_plus_minimal_synchronous_sink",
                   "identity": {"policy": recorded_policy, "profile_id": SUPPORTED_PROFILE, "source_sha256": sha256(wav),
                                "binary_sha256": sha256(binary), "graph_sha256": sha256(graph_path), "workers": 4,
                                "packet_samples": 4096, "timing_kind": 2,
                                "functional_timing_binding": {"source_release_policy": SUPPORTED_RELEASE}},
                   "run": {"complete": True, "intended_source_samples": "1000", "accepted_source_samples": "1000",
                           "accepted_source_frontier_end": "1000", "emitted_target_samples": "750"},
                   "process_resources": {"process_id": "42", "cpu": {"availability": "available", "delta_ns": "7", "boundary_order": "ingest through drain"},
                       "memory": {"peak_scope": "process_start_through_snapshot", "after_eof_drain_before_report":
                                  {"availability": "available", "lifetime_peak_working_set_bytes": "123"}}}}
            cap_path, raw_path = root / "capacity.json", root / "retained.json"
            cap_path.write_text(json.dumps(cap), encoding="utf-8")
            argv = [str(binary), "--graph", "streaming-rhythm", "--streaming-timing", "corrected-paced", "--streaming-capacity",
                    "--streaming-policy-id", "first", "--streaming-tempo-refinement", "refine-when-needed", "--streaming-budget-ops", "40000",
                    "--streaming-refinement-period-frames", "2", "--dsp-workers", "4", "--packet-samples", "4096",
                    "--input", str(wav), "--out", str(root)]
            retained = [{"name": "first:run", "pid": 42, "exit_code": 0, "watchdog_timeout": False,
                         "creation_matches": True, "command": argv, "output": str(root), "guard_state": "PASS",
                         "guard_unknown": [], "guard_termination": False,
                         "initial_sample": {"pid": 42, "creation_filetime_100ns": "100"},
                         "terminal_sample": {"pid": 42, "creation_filetime_100ns": "100", "process_times": {"created": 100, "exited": 200},
                             "ancestry_proof": {"kind": "direct_Popen_handle"}, "image": str(binary),
                             "cpu_available": True, "kernel_cpu_ns": "2", "user_cpu_ns": "9", "total_cpu_ns": "11",
                             "memory_available": True, "process_memory": {"peak_working_set_bytes": "456"}}}]
            raw_path.write_text(json.dumps(retained), encoding="utf-8")
            candidate = {"schema": "rhythm-policy-candidate.v1", "policy": chosen, "documents": [
                {"path": cap_path.name, "sha256": sha256(cap_path), "run_id": "first:run"},
                {"path": graph_path.name, "sha256": sha256(graph_path)},
                {"path": raw_path.name, "sha256": sha256(raw_path)}]}
            candidate_path, metrics_path = root / "candidate.json", root / "metrics.json"
            candidate_path.write_text(json.dumps(candidate), encoding="utf-8")
            assessed = load_candidate(candidate_path, spec, metrics_path)
            produced = assessed["produced_metrics"]
            self.assertFalse(metrics_path.exists(), "loading stages numbers in memory until whole CLI validation")
            fact = produced["available_measurements"][0]
            self.assertEqual(fact["processed_extent"]["accepted_source_samples"], "1000")
            self.assertEqual(fact["ingest_through_drain_cpu_ns"], "7")
            self.assertEqual(fact["direct_child"]["cpu_ns"], "11")
            self.assertEqual(fact["peak_working_set_through_snapshot_bytes"], "123")
            self.assertEqual(fact["direct_child"]["peak_working_set_bytes"], "456")
            heavy = deepcopy(cap)
            heavy["schema"] = "rhythm-streaming-pcm-evidence.v2"
            heavy["profile"] = {}
            child = deepcopy(retained[0])
            child["command"].remove("--streaming-capacity")
            source_item = {"resolved_path": str(cap_path), "run_id": "first:run"}
            bound = _terminal_facts(child, source_item, heavy, chosen, sha256)
            self.assertEqual(bound["worker_packet_binding"], "actual_heavy_identity")
            for adaptive_argv in (["--streaming-adaptive-refinement", "[1,1]"], ["--streaming-adaptive-refinement=[1,1]"]):
                unsupported_child = deepcopy(child)
                unsupported_child["command"].extend(adaptive_argv)
                with self.assertRaisesRegex(MeasurementError, "Adaptive refinement argv"):
                    _terminal_facts(unsupported_child, source_item, heavy, chosen, sha256)
            wrong_child = deepcopy(child)
            wrong_child["command"][wrong_child["command"].index("--dsp-workers")+1] = "8"
            with self.assertRaises(MeasurementError):
                _terminal_facts(wrong_child, source_item, heavy, chosen, sha256)
            del heavy["identity"]["workers"]
            unknown = _terminal_facts(child, source_item, heavy, chosen, sha256)
            self.assertEqual(unknown["worker_packet_binding"], "unverified_source_context")
            self.assertIsNone(unknown["recorded_workers"])
            partial_packet = deepcopy(heavy)
            partial_packet["identity"]["packet_samples"] = 97
            with self.assertRaises(MeasurementError):
                _terminal_facts(child, source_item, partial_packet, chosen, sha256)
            partial_workers = deepcopy(heavy)
            partial_workers["identity"]["workers"] = 1
            del partial_workers["identity"]["packet_samples"]
            with self.assertRaises(MeasurementError):
                _terminal_facts(child, source_item, partial_workers, chosen, sha256)

            self.assertIsNone(produced["metrics"]["cpu"]["value"])
            self.assertEqual(select_policy(spec, [assessed])["assessment_status"], "Uncertified")
            original_graph = streaming_graph_fixture(chosen)
            malformed_graphs = [deepcopy(original_graph) for _ in range(3)]
            malformed_graphs[0]["nodes"] = []
            malformed_graphs[1]["processing_version"] = 3
            malformed_graphs[2]["nodes"][2]["parameters"]["values"][0]["value"]["decimal"] = "2048"
            for bad in malformed_graphs:
                graph_path.write_text(json.dumps(bad), encoding="utf-8")
                cap["identity"]["graph_sha256"] = sha256(graph_path)
                cap_path.write_text(json.dumps(cap), encoding="utf-8")
                candidate["documents"][0]["sha256"] = sha256(cap_path)
                candidate["documents"][1]["sha256"] = sha256(graph_path)
                candidate_path.write_text(json.dumps(candidate), encoding="utf-8")
                with self.assertRaises(MeasurementError):
                    load_candidate(candidate_path, spec, metrics_path)
            graph_path.write_text(json.dumps(original_graph), encoding="utf-8")
            cap["identity"]["graph_sha256"] = sha256(graph_path)
            cap_path.write_text(json.dumps(cap), encoding="utf-8")
            candidate["documents"][0]["sha256"] = sha256(cap_path)
            candidate["documents"][1]["sha256"] = sha256(graph_path)
            for flag, changed in (("--streaming-capacity", None), ("--dsp-workers", "8"), ("--packet-samples", "256")):
                bad = deepcopy(retained)
                command = bad[0]["command"]
                if changed is None:
                    command.remove(flag)
                else:
                    command[command.index(flag)+1] = changed
                raw_path.write_text(json.dumps(bad), encoding="utf-8")
                candidate["documents"][2]["sha256"] = sha256(raw_path)
                candidate_path.write_text(json.dumps(candidate), encoding="utf-8")
                with self.assertRaises(MeasurementError):
                    load_candidate(candidate_path, spec, metrics_path)
            retained[0]["terminal_sample"]["pid"] = 43
            raw_path.write_text(json.dumps(retained), encoding="utf-8")
            candidate["documents"][2]["sha256"] = sha256(raw_path)
            candidate_path.write_text(json.dumps(candidate), encoding="utf-8")
            with self.assertRaises(MeasurementError):
                load_candidate(candidate_path, spec, metrics_path)

    def test_numerical_adapter_does_not_merge_heavy_quality_and_capacity_cost_runs(self):
        spec = protocol()
        chosen = spec["policies"][0]
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            common = {"source_sha256": spec["scope"]["input_sha256"], "graph_sha256": "b"*64}
            heavy = {"schema": "rhythm-streaming-pcm-evidence.v2", "identity": common, "run": {"complete": True},
                     "profile": {"id": SUPPORTED_PROFILE, "source_release_policy": SUPPORTED_RELEASE, **STREAMING_GEOMETRY,
                                 "policy_id": chosen["id"], **{key: chosen[key] for key in ("tempo_refinement", "budget_ops", "refinement_period_frames")}}}
            capacity = {"schema": "rhythm-streaming-pcm-capacity.v1", "consumer_scope": "prepared_producer_plus_minimal_synchronous_sink",
                        "run": {"complete": True}, "identity": {**common, "profile_id": SUPPORTED_PROFILE, "workers": 4,
                            "packet_samples": 4096, "timing_kind": 2,
                            "functional_timing_binding": {"source_release_policy": SUPPORTED_RELEASE},
                            "policy": {"policy_id": chosen["id"], **{key: chosen[key] for key in ("tempo_refinement", "budget_ops", "refinement_period_frames")}}}}
            documents = []
            for name, value in (("heavy", heavy), ("capacity", capacity)):
                path = root / (name + ".json")
                path.write_text(json.dumps(value), encoding="utf-8")
                documents.append({"path": path.name, "sha256": sha256(path), "run_id": name})
            candidate = root / "candidate.json"
            candidate.write_text(json.dumps({"schema": "rhythm-policy-candidate.v1", "policy": chosen, "documents": documents}), encoding="utf-8")
            with self.assertRaises(MeasurementError):
                load_candidate(candidate, spec, root / "metrics.json")


    def test_same_run_synthetic_quality_reuses_actual_numbers_without_perceived_a3_claim(self):
        item = {"run_id": "measured", "sha256": "b"*64}
        reference_item = {"run_id": "measured", "sha256": "c"*64}
        semantics = "synthetic_declared_gain_attack_clock.v1"
        reference = {"schema": "rhythm-groundtruth.v1", "track_id": "independent-clock",
                     "provenance": {"semantics": semantics, "audio_sha256": "a"*64},
                     "epochs": [{"epoch": 1, "start_s": 0, "end_s": 1, "onsets_s": [.2, .7],
                                 "onsets_extent_s": [0, 1], "tempo": [{"start_s": 0, "end_s": 1, "bpm": 120}]}]}
        frame = {"key": {"epoch": "1"}, "content": {"availability": "available", "center_s": .25},
                 "projection": {"musical_payload_available": True}, "top1": {"present": True, "bpm": 100},
                 "acoustic_event": {"present": True, "event_coordinate": "center_reference_already_corrected",
                                    "sequence": "0", "corrected_t_obs_s": .2, "raw_t_ready_s": .3}}
        later = deepcopy(frame)
        later["content"]["center_s"] = .75
        later["top1"] = {"present": False}
        later["acoustic_event"] = {"present": False}
        actual = {"identity": {"source_sha256": "a"*64}, "run": {"accepted_source_samples": "48000", "complete": True},
                  "profile": {"source_rate_hz": 48000}, "evaluation": {"reference_semantics": semantics, "event_tolerance_s": .07},
                  "frames": [frame, later], "failure_outcomes": []}
        quality = streaming_synthetic_quality(item, actual, reference_item, reference)
        self.assertEqual(quality["tempo"]["absolute_error_bpm"]["mean"], 20)
        self.assertEqual(quality["tempo"]["answer_coverage"], .5)
        self.assertEqual(quality["acoustic_events"]["precision"], 1)
        self.assertEqual(quality["acoustic_events"]["recall"], .5)
        self.assertAlmostEqual(quality["acoustic_events"]["f1"], 2/3)
        self.assertIn("not_perceived_A3", quality["scope"])
        self.assertNotIn("availability_latency_p95_s", quality["acoustic_events"])
        absent = deepcopy(actual)
        for value in absent["frames"]:
            value["top1"] = {"present": False}
            value["acoustic_event"] = {"present": False}
        empty = streaming_synthetic_quality(item, absent, reference_item, reference)
        self.assertIsNone(empty["tempo"]["absolute_error_bpm"]["mean"])
        self.assertIsNone(empty["acoustic_events"]["precision"])
        self.assertEqual(empty["acoustic_events"]["recall"], 0)
        self.assertEqual(empty["acoustic_events"]["f1"], 0)
        for value in absent["frames"]:
            value["projection"]["musical_payload_available"] = False
        unavailable = streaming_synthetic_quality(item, absent, reference_item, reference)
        self.assertIsNone(unavailable["acoustic_events"]["f1"])
        self.assertEqual(unavailable["acoustic_events"]["availability"], "unavailable")

    def test_streaming_synthetic_acoustic_extent_preserves_unknown_and_delayed_in_span_events(self):
        semantics = "synthetic_declared_gain_attack_clock.v1"
        item = {"run_id": "same-run", "sha256": "b"*64}
        reference_item = {"run_id": "same-run", "sha256": "c"*64}
        epoch = {"epoch": 1, "start_s": 0, "end_s": 1, "onsets_extent_s": [.25, .75], "onsets_s": []}
        reference = {"schema": "rhythm-groundtruth.v1", "track_id": "declared-clock-fixture",
                     "provenance": {"semantics": semantics, "audio_sha256": "a"*64}, "epochs": [epoch]}
        actual = {"identity": {"source_sha256": "a"*64}, "run": {"accepted_source_samples": "48000", "complete": True},
                  "profile": {"source_rate_hz": 48000}, "evaluation": {"reference_semantics": semantics, "event_tolerance_s": .07},
                  "frames": [], "failure_outcomes": []}

        def frame(center, available, onset=None, ready=None, sequence="0"):
            acoustic = {"present": False} if onset is None else {
                "present": True, "event_coordinate": "center_reference_already_corrected", "sequence": sequence,
                "corrected_t_obs_s": onset, "raw_t_ready_s": ready}
            return {"key": {"epoch": "1"}, "content": {"availability": "available", "center_s": center},
                    "projection": {"musical_payload_available": available}, "acoustic_event": acoustic}

        def assess():
            return streaming_reference_quality(item, actual, reference_item, reference)["acoustic_events"]

        before = frame(.24, True, .24, .245)
        missing = frame(.375, False)
        known = frame(.5, True)
        for label, rows in (("exterior-only", [before, missing]), ("partial", [before, missing, known])):
            with self.subTest(coverage=label):
                actual["frames"] = rows
                score = assess()
                self.assertEqual(score["availability"], "unavailable")
                self.assertIsNone(score["predicted"])

        before["acoustic_event"]["raw_t_ready_s"] = None
        for label, earlier in (("exterior event with missing ready", before), ("unavailable before annotation", frame(.24, False))):
            with self.subTest(coverage=label):
                actual["frames"] = [earlier, known, frame(.875, True)]
                empty = assess()
                self.assertEqual((empty["availability"], empty["predicted"], empty["reference"], empty["f1"]),
                                 ("available", 0, 0, None))
        with self.subTest(coverage="unavailable after annotation may hide a delayed event"):
            actual["frames"] = [before, known, frame(.875, False)]
            unknown = assess()
            self.assertEqual((unknown["availability"], unknown["predicted"], unknown["reference"]),
                             ("unavailable", None, None))
        actual["frames"] = [before, known, frame(.875, True)]
        epoch["onsets_s"] = None
        self.assertEqual(assess()["availability"], "unavailable")

        epoch["onsets_s"] = [.25, .625]
        lower = frame(.5, True, .25, .55, sequence="1")
        endpoint = frame(.75, True, .75, sequence="2")
        delayed = frame(.875, True, .625, .9, sequence="3")
        actual["frames"] = [before, lower, endpoint, delayed]
        with self.subTest(coverage="lower endpoint included and a delayed in-span event matched"):
            scored = assess()
            self.assertEqual((scored["availability"], scored["predicted"], scored["matches"], scored["f1"]),
                             ("available", 2, 2, 1))
        complete = {**actual, "frames": [frame(.24, True, .24, .245), lower, frame(.75, True, .75, .8, sequence="2"), delayed]}
        for reason, changes in (("incomplete run", {"run": {**actual["run"], "complete": False}}),
                                ("failed cohort", {"failure_outcomes": [{"header": {"disposition": 3}}]}),
                                ("unlocatable cohort", {"frames": [{**before, "content": {"availability": "unavailable"}},
                                                                   *complete["frames"][1:]]})):
            with self.subTest(coverage=reason):
                unavailable = streaming_reference_quality(item, {**complete, **changes}, reference_item, reference)["acoustic_events"]
                self.assertEqual(unavailable["availability"], "unavailable")
        delayed["acoustic_event"]["raw_t_ready_s"] = None
        self.assertEqual(assess()["availability"], "unavailable")
        wrong = deepcopy(reference)
        wrong["provenance"]["audio_sha256"] = "d"*64
        with self.assertRaises(MeasurementError):
            streaming_synthetic_quality(item, actual, reference_item, wrong)

    def test_external_tempo_is_source_bound_and_distinct_from_octave_determination(self):
        item, actual, reference_item, reference = external_clock_fixture()
        quality = streaming_reference_quality(item, actual, reference_item, reference)
        self.assertEqual(quality["tempo"]["absolute_error_bpm"]["mean"], 30)
        self.assertEqual(quality["tempo"]["answer_coverage"], 2/3)
        self.assertEqual(quality["tempo"]["octave_relative_error_mean"], 0)
        self.assertIsNone(quality["tempo"]["status_determined_coverage"])
        decisions = quality["decision_coverage"]
        self.assertEqual(decisions["alternatives"]["available_empty_frames"], 1)
        self.assertEqual(decisions["alternatives"]["candidate_rows"], 2)
        self.assertEqual(decisions["octave"]["determined_coverage"], 1/3)
        self.assertEqual([decisions["octave"][name] for name in
                          ("unknown_frames", "ambiguous_frames", "determined_frames", "chosen_frames")], [1, 1, 1, 1])
        self.assertIsNone(quality["acoustic_events"])
        self.assertIsNone(quality["forecast"])
        self.assertIsNone(quality["perceived_A3"])
        exact = deepcopy(actual)
        exact["frames"][0]["top1"]["bpm"] = 120
        exact["frames"][0]["decision_trace"]["alternatives"]["rows"][0][1:3] = [120, .5]
        self.assertEqual(streaming_reference_quality(item, exact, reference_item, reference)["tempo"]["absolute_error_bpm"]["mean"], 0)
        missing = deepcopy(actual)
        for frame in missing["frames"]:
            frame["top1"]["present"] = False
        tempo = streaming_reference_quality(item, missing, reference_item, reference)["tempo"]
        self.assertEqual(tempo["answer_coverage"], 0)
        self.assertIsNone(tempo["absolute_error_bpm"]["mean"])
        beats_only = deepcopy(reference)
        beats_only["epochs"][0]["tempo"] = None
        beats_only["epochs"][0]["beats_s"] = [0, .5, 1, 1.5, 2, 2.5]
        beats_only["provenance"]["reference_semantics"] = {"beats": "annotated beats; no tempo derived"}
        tempo = streaming_reference_quality(item, actual, reference_item, beats_only)["tempo"]
        self.assertEqual(tempo["eligible_frames"], 0)
        self.assertIsNone(tempo["answer_coverage"])
        self.assertIsNone(tempo["absolute_error_bpm"]["mean"])
        no_trace = deepcopy(actual)
        del no_trace["frames"][0]["decision_trace"]
        decisions = streaming_reference_quality(item, no_trace, reference_item, reference)["decision_coverage"]
        self.assertEqual(decisions["missing_trace_frames"], 1)
        self.assertIsNone(decisions["octave"]["determined_coverage"])

    def test_external_reference_and_trace_corruption_reject_without_synthetic_fallback(self):
        item, actual, reference_item, reference = external_clock_fixture()
        for fault in ("audio", "epoch", "extent", "semantics", "tempo_basis"):
            wrong = deepcopy(reference)
            if fault == "audio": wrong["provenance"]["audio_sha256"] = "d"*64
            if fault == "epoch": wrong["epochs"][0]["epoch"] = 2
            if fault == "extent": wrong["epochs"][0]["end_s"] = 4
            if fault == "semantics": del wrong["provenance"]["reference_semantics"]
            if fault == "tempo_basis": wrong["provenance"]["reference_semantics"]["tempo"] = None
            with self.subTest(fault=fault), self.assertRaises(MeasurementError):
                streaming_reference_quality(item, actual, reference_item, wrong)
        with self.assertRaises(MeasurementError):
            streaming_reference_quality(item, actual, {**reference_item, "run_id": "foreign"}, reference)
        with self.assertRaises(MeasurementError):
            produce_metrics({"requirements": []}, {}, [(item, actual)], {}, [], lambda _: "x", [({**reference_item, "run_id": "foreign"}, reference)])
        malformed_synthetic = deepcopy(reference)
        malformed_synthetic["provenance"]["semantics"] = "synthetic_declared_gain_attack_clock.v1"
        with self.assertRaises(MeasurementError):
            streaming_reference_quality(item, actual, reference_item, malformed_synthetic)
        for fault in ("columns", "count", "status", "choice", "gap", "primary"):
            wrong = deepcopy(actual)
            trace = wrong["frames"][0]["decision_trace"]
            if fault == "columns": trace["alternatives"]["columns"][1] = "foreign"
            if fault == "count": trace["alternatives"]["rows"] = []
            if fault == "status": trace["octave"]["values"][1] = 3
            if fault == "choice": trace["octave"]["chosen_bpm"] = 120
            if fault == "gap": trace["octave"]["gap"] = 0
            if fault == "primary": trace["alternatives"]["rows"][0][1] = 120
            with self.subTest(fault=fault), self.assertRaises(MeasurementError):
                streaming_reference_quality(item, wrong, reference_item, reference)

    def test_owner_checkpoint_uses_visible_state_and_held_freshness(self):
        item, actual, reference_item, reference = forecast_checkpoint_fixture()
        def result(data):
            return streaming_reference_quality(item, data, reference_item, reference)["forecast"]["opportunities"][0]
        self.assertEqual(result(actual), {"action_sample": 183840, "truth_sample": 192000,
                                         "status": "Qualified", "reason": None, "match": True,
                                         "target_bounds_s": [4, 4], "nominal_error_s": 0.0,
                                         "observed_version": {"prepared_context_generation": "1", "producer_invocation": "1",
                                                              "analysis_version": "1", "kernel_profile": "2"},
                                         "held_age_bounds_s": [float(Fraction(383, 100)-Fraction(t)) for t in (3.6, 3.55)]})
        before_cut = deepcopy(actual)
        frame = before_cut["frames"][1]
        frame["publication"].update(owner_linearization_ns="4805000000",
                                    first_selected_callback_ns="4805000001",
                                    last_selected_callback_ns="4805000002")
        frame["decision_trace"]["state"]["values"][14:18] = [3.80, 3.81, 3.95, 3.95]
        self.assertEqual(result(before_cut)["reason"], "published_late")
        unavailable = deepcopy(before_cut)
        trace = unavailable["frames"][1]["decision_trace"]
        trace["forecast"]["values"] = ["0", "1", "0", "0"]
        trace["grid_estimate"]["values"][1] = 0
        self.assertEqual(result(unavailable)["reason"], "published_unavailable")
        uncertain = deepcopy(before_cut)
        trace = uncertain["frames"][1]["decision_trace"]
        trace["state"]["values"][14:16] = [3.80, 3.84]
        self.assertEqual(result(uncertain)["reason"], "visibility_straddles_checkpoint")
        for expiry, reason in (([3.82, 3.84], "expiry_straddles_checkpoint"), ([3.81, 3.82], "held_grid_expired")):
            aged = deepcopy(actual)
            aged["frames"][0]["decision_trace"]["grid_estimate"]["values"][16:18] = expiry
            with self.subTest(expiry=expiry):
                self.assertEqual(result(aged)["reason"], reason)
        no_bracket = {**actual, "frames": actual["frames"][:1]}
        self.assertEqual(result(no_bracket)["reason"], "capture_does_not_bracket_checkpoint")
        corrupted = deepcopy(actual)
        corrupted["frames"][2]["publication"].update(owner_linearization_ns="4805000000",
                                                     first_selected_callback_ns="4805000001",
                                                     last_selected_callback_ns="4805000002")
        corrupted["frames"][2]["decision_trace"]["state"]["values"][14:16] = [3.80, 3.81]
        with self.assertRaisesRegex(MeasurementError, "delivery order"):
            result(corrupted)

    def test_owner_checkpoint_preserves_refused_and_retired_but_not_current_invalidation(self):
        item, actual, reference_item, reference = forecast_checkpoint_fixture()
        first, after = [_frame_update(actual, frame, 1, 1) for frame in actual["frames"][:2]]
        cut = Fraction(383, 100)
        for context, when, reason, expected in (
            (1, (3.8, 3.81), "refused_before_update", "Qualified"),
            (2, None, "no_delivery_invalidated", "Qualified"),
            (1, (3.8, 3.81), "no_delivery_invalidated", "Unavailable"),
            (1, (3.8, 3.81), "control_reset", "Unavailable"),
            (1, None, "no_delivery_invalidated", "Uncertified"),
        ):
            delivery = _Update(context, when, reason)
            held = _held_state([first, delivery, after], 1, cut)
            with self.subTest(context=context, when=when, reason=reason):
                self.assertEqual(_at_checkpoint(held, cut, 183840, Fraction(4), Fraction(0))["status"], expected)
        for disposition, flags in ((3, 2048), (3, 0), (4, 2048)):
            actual["failure_outcomes"] = [{"header": {"disposition": disposition, "prepared_context_generation": "1", "flags": flags}}]
            with self.subTest(disposition=disposition, flags=flags):
                outcome = streaming_reference_quality(item, actual, reference_item, reference)["forecast"]
                self.assertEqual((outcome["eligible"], outcome["qualified"], outcome["uncertified"]), (1, 0, 1))
                self.assertEqual(outcome["opportunities"][0]["reason"], "unbounded_invalidating_outcome")
        actual["failure_outcomes"] = []
        del actual["frames"][0]["decision_trace"]["grid_estimate"]
        outcome = streaming_reference_quality(item, actual, reference_item, reference)["forecast"]
        self.assertEqual(outcome["opportunities"][0]["reason"], "missing_complete_grid_proof")

    def test_checkpoint_matching_has_strict_predeclared_cell_edges(self):
        item, actual, reference_item, reference = forecast_checkpoint_fixture()
        contract = reference["provenance"]["forecast_checkpoints"]
        contract["match_tolerance_samples"] = 12000
        contract["opportunities"].append({"action_sample": 207840, "truth_sample": 216000})
        reference["epochs"][0]["beats_s"].append(4.5)
        state = actual["frames"][0]["decision_trace"]["state"]["values"]
        state[5], state[16:18] = 4.25, [4.25, 4.25]
        observed = streaming_reference_quality(item, actual, reference_item, reference)["forecast"]
        self.assertEqual((observed["eligible"], observed["matched"]), (2, 0))
        self.assertIs(observed["opportunities"][0]["match"], False)
        reference["epochs"][0]["beats_s"].remove(4.5)
        with self.assertRaisesRegex(MeasurementError, "labelled tick"):
            streaming_reference_quality(item, actual, reference_item, reference)

    def test_checkpoint_reference_digest_must_match_the_locked_selector_scope(self):
        item, actual, reference_item, reference = forecast_checkpoint_fixture()
        spec = {"scope": {}, "requirements": []}
        def produce():
            return produce_metrics(spec, policy("refine-when-needed"), [(item, actual)], {}, [], lambda _: "x",
                                   [(reference_item, reference)])
        with self.assertRaisesRegex(MeasurementError, "locked in the protocol scope"):
            produce()
        spec["scope"]["forecast_reference_sha256"] = reference_item["sha256"]
        report = produce()
        self.assertEqual(report["available_measurements"][0]["quality"]["forecast"]["matched"], 1)
        self.assertEqual(report["metrics"], {})
        with self.assertRaisesRegex(MeasurementError, "locked in the protocol scope"):
            produce_metrics(spec, policy("refine-when-needed"), [(item, actual)], {}, [], lambda _: "x")
        del reference["provenance"]["forecast_checkpoints"]
        with self.assertRaisesRegex(MeasurementError, "locked in the protocol scope"):
            produce()

    def test_explicit_forecast_scope_cannot_be_empty(self):
        item, actual, reference_item, reference = forecast_checkpoint_fixture()
        reference["provenance"]["forecast_checkpoints"]["opportunities"] = []
        with self.assertRaisesRegex(MeasurementError, "nonempty ordered forecast opportunities"):
            streaming_reference_quality(item, actual, reference_item, reference)
        del reference["provenance"]["forecast_checkpoints"]
        self.assertIsNone(streaming_reference_quality(item, actual, reference_item, reference)["forecast"])

    def test_replay_receiver_receipt_is_validated_without_retiming_owner(self):
        item, actual, reference_item, reference = forecast_checkpoint_fixture()
        spec = {"scope": {"forecast_reference_sha256": reference_item["sha256"]}, "requirements": []}
        def produce():
            return produce_metrics(spec, policy("refine-when-needed"), [(item, actual)], {}, [], lambda _: "x",
                                   [(reference_item, reference)])["available_measurements"][0]["quality"]["forecast"]
        owner = produce()
        actual["identity"]["source_clock_epoch"] = "1"
        frame = actual["frames"][0]
        frame["projection"]["available_port_mask"] = 255
        frame["feature_dependency"] = {"ingress_ticket": "73", "accepted_source_end": "172800"}
        publication = frame["publication"]
        publication["last_accepted_source_frontier_end"] = "172800"
        receipt = {"monotonic_ns": "4831000000", "provider_epoch": "1", "mapping_ref": "1",
                   "source_epoch": "1", "ingress_ticket": "73", "accepted_source_frontier_end": "172800"}
        header = frame["outcome"]["header"]
        receipt.update({key: header[key] for key in (
            "prepared_context_generation", "producer_invocation", "analysis_version", "kernel_profile")})
        publication["replay_receiver_acceptance"] = receipt
        self.assertEqual(produce(), owner)  # Actual receiver arrival is later than the owner action cut.
        for field, corrupt in (("analysis_version", "2"), ("ingress_ticket", "74"), ("provider_epoch", "2"),
                               ("monotonic_ns", "4705000001"), ("accepted_source_frontier_end", "216001")):
            with self.subTest(field=field), self.assertRaisesRegex(MeasurementError, "Replay receiver acceptance"):
                publication["replay_receiver_acceptance"] = {**receipt, field: corrupt}
                produce()
        publication["replay_receiver_acceptance"] = receipt
        header["disposition"] = 2
        with self.assertRaisesRegex(MeasurementError, "conflicts with the issued availability"):
            produce()

    def test_receiver_checkpoint_uses_exact_receipt_and_independent_lead(self):
        item, actual, reference_item, reference = receiver_checkpoint_fixture()
        spec = {"scope": {"forecast_reference_sha256": reference_item["sha256"]}, "requirements": []}
        def result(data=actual):
            report = produce_metrics(spec, policy("refine-when-needed"), [(item, data)], {}, [], lambda _: "x",
                                     [(reference_item, reference)])["available_measurements"][0]["quality"]["forecast"]
            self.assertEqual(report["consumer_boundary"], "ReplayReceiverAcceptance")
            self.assertEqual(report["causal_frontier"], "accepted_source_frontier_at_replay_receiver")
            return report["opportunities"][0]
        held = result()
        self.assertEqual((held["status"], held["match"], held["observed_version"]["analysis_version"]),
                         ("Qualified", True, "1"))  # Exactly .18 s at receipt; only .17 s at the cut.
        first = actual["frames"][0]
        first["publication"]["replay_receiver_acceptance"]["monotonic_ns"] = "4831000000"
        self.assertEqual(result()["reason"], "no_visible_publication")  # The owner was ready before cut.
        contract = reference["provenance"]["forecast_checkpoints"]
        contract["opportunities"][0]["action_sample"] = 184320  # 3.84 s
        observed = result()
        self.assertEqual((observed["status"], observed["reason"]), ("Unavailable", "receiver_lead_late"))
        first["decision_trace"]["state"]["values"][17] = 4.125
        self.assertEqual(result()["reason"], "receiver_lead_uncertified")
        first["decision_trace"]["state"]["values"][17] = 4.0
        first["decision_trace"]["grid_estimate"]["values"][16:18] = [3.8125, 3.8125]
        self.assertEqual(result()["reason"], "receiver_grid_expired")
        del contract["required_lead_samples"]
        with self.assertRaisesRegex(MeasurementError, "declared consumer boundary"):
            result()

    def test_receiver_checkpoint_retires_only_on_observed_unavailable(self):
        item, actual, reference_item, reference = receiver_checkpoint_fixture()
        def result(data=actual):
            return streaming_reference_quality(item, data, reference_item, reference)["forecast"]["opportunities"][0]
        newer = actual["frames"][1]
        newer["outcome"]["header"]["disposition"] = 2
        newer["projection"].update(available_port_mask=0, legacy_available_port_mask=0)
        publication = newer["publication"]
        publication["owner_linearization_ns"] = None
        publication["first_selected_callback_ns"] = "4825000000"
        publication["last_selected_callback_ns"] = "4826000000"
        self.assertEqual(result()["status"], "Qualified")
        contract = reference["provenance"]["forecast_checkpoints"]
        contract["opportunities"][0]["action_sample"] = 185280  # 3.86 s
        unavailable = result()
        self.assertEqual((unavailable["status"], unavailable["reason"], unavailable["observed_version"]["analysis_version"]),
                         ("Unavailable", "receiver_issued_unavailable", "2"))
        missing = deepcopy(actual)
        del missing["frames"][1]["publication"]["replay_receiver_acceptance"]
        self.assertEqual(result(missing)["reason"], "unbounded_visibility")
        actual["failure_outcomes"] = [{"header": {"prepared_context_generation": "2", "disposition": 3, "flags": 64}}]
        self.assertEqual(result(), unavailable)  # Terminal outcome of another, retired context.
        actual["failure_outcomes"][0]["header"].update(prepared_context_generation="1", flags=2048)
        self.assertEqual(result()["reason"], "unbounded_invalidating_outcome")
        actual["failure_outcomes"] = []
        contract["opportunities"][0]["action_sample"] = 189600  # 3.95 s, after last receipt
        self.assertEqual(result()["reason"], "capture_does_not_bracket_checkpoint")

    def test_receiver_checkpoint_rejects_regressed_raw_frontier(self):
        item, actual, reference_item, reference = receiver_checkpoint_fixture()
        publication = actual["frames"][0]["publication"]
        publication["replay_receiver_acceptance"]["accepted_source_frontier_end"] = "173000"
        with self.assertRaisesRegex(MeasurementError, "regresses the accepted RAW frontier"):
            streaming_reference_quality(item, actual, reference_item, reference)

    def test_bad_whole_inputs_publish_no_partial_numerical_documents_or_child(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            wav, wrong_wav, binary = root / "input.wav", root / "wrong.wav", root / "runner.exe"
            wav.write_bytes(b"actual bound input")
            wrong_wav.write_bytes(b"another input")
            binary.write_bytes(b"not executed")
            spec = protocol()
            spec["scope"]["input_sha256"] = sha256(wav)
            measured = {"schema": "rhythm-measurements.v1", "run_id": "first:run", "track_id": "fixture",
                        "configuration_id": "first", "configuration": {"streaming_policy": spec["policies"][0]},
                        "input_sha256": sha256(wav), "profile": {"id": SUPPORTED_PROFILE, "sample_rate_hz": 36000,
                        "fft_size": 4096, "hop_samples": 600, "window": "hann", "resampler": "fixture"},
                        "processed_extents": [{"epoch": 0, "start_s": 0, "end_s": 1, "intended_end_s": 1}],
                        "streams": [], "timings": None, "prepared_buffers": None}
            measurement_path = root / "measurement.json"
            measurement_path.write_text(json.dumps(measured), encoding="utf-8")
            candidate = root / "candidate.json"
            candidate.write_text(json.dumps({"schema": "rhythm-policy-candidate.v1", "policy": spec["policies"][0],
                "documents": [{"path": measurement_path.name, "sha256": sha256(measurement_path), "run_id": "first:run"}]}), encoding="utf-8")
            bad_candidate = root / "bad-candidate.json"
            bad_candidate.write_text(json.dumps({"schema": "future"}), encoding="utf-8")
            for index, cause in enumerate(("schema", "family", "later_candidate", "execution_input")):
                configuration = deepcopy(spec)
                if cause == "schema":
                    configuration["schema"] = "future"
                if cause == "family":
                    configuration["policy_family"] = "future"
                protocol_path = root / f"protocol-{index}.json"
                protocol_path.write_text(json.dumps(configuration), encoding="utf-8")
                emitted, output, child_output = root / f"metrics-{index}", root / f"selection-{index}.json", root / f"child-{index}"
                command = [sys.executable, str(TOOLS / "select_policy.py"), "--protocol", str(protocol_path),
                           "--candidate", str(candidate), "--emit-metrics", str(emitted), "--out", str(output),
                           "--runner", str(binary), "--input", str(wrong_wav if cause == "execution_input" else wav), "--run-out", str(child_output)]
                if cause == "later_candidate":
                    command += ["--candidate", str(bad_candidate)]
                done = subprocess.run(command, capture_output=True, text=True, timeout=10)
                self.assertNotEqual(done.returncode, 0, cause)
                self.assertFalse(emitted.exists(), cause)
                self.assertFalse(output.exists(), cause)
                self.assertFalse(child_output.exists(), cause)


    def test_completed_cost_reaches_typed_port_and_public_cli_without_future_admission(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            spec, candidate = completed_fixture(root)
            row = load_candidate(root/"candidate.json", spec, root/"staged.json")
            self.assertEqual(row["produced_metrics"]["metrics"]["cpu"]["value"], "7600000000")
            self.assertIsNone(row["produced_metrics"]["metrics"]["physical_ram"]["value"])
            cost = row["produced_metrics"]["available_measurements"][-1]
            self.assertEqual(cost["covered_process_WS_envelope"], {"lower": "110", "upper": "210", "unit": "byte"})
            self.assertEqual(cost["applicability"], "observed_invocation_only")
            self.assertIn(CALIBRATION_UNKNOWN, row["binding_unknown"])
            command = [sys.executable, str(TOOLS/"select_policy.py"), "--protocol", str(root/"protocol.json"),
                       "--candidate", str(root/"candidate.json"), "--emit-metrics", str(root/"metrics"),
                       "--out", str(root/"result.json"), "--runner", str(root/"rhythm_replay.exe"),
                       "--input", str(root/"input.wav"), "--run-out", str(root/"must-not-run")]
            done = subprocess.run(command, capture_output=True, text=True, timeout=15)
            self.assertEqual(done.returncode, 2, done.stderr)
            result = json.loads((root/"result.json").read_text(encoding="utf-8"))
            self.assertEqual(result["assessment_status"], "Uncertified")
            self.assertIsNone(result["selected_policy"])
            self.assertFalse((root/"must-not-run").exists())
            emitted = json.loads((root/"metrics/candidate-000.metrics.json").read_text(encoding="utf-8"))
            self.assertEqual(emitted["metrics"]["cpu"]["value"], "7600000000")

    def test_adaptive_diagnostic_roundtrip_is_explicit_and_unselected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            spec, candidate = completed_fixture(root, controlled=True, adaptive=True)
            spec = json.loads((root/"basis.json").read_text(encoding="utf-8"))
            del candidate["completed_resources"]
            candidate["documents"].pop(1)
            graph = root/"producer-streaming/graph.json"
            response = root/"apply-streaming/streaming-pcm-evidence.json"
            calls, stub = root/"calls.jsonl", root/"stub.py"
            stub.write_text("import json,sys,shutil\nfrom pathlib import Path\n"
                            f"calls=Path({str(calls)!r})\n"
                            "args=sys.argv[1:]\n"
                            "with calls.open('a', encoding='utf-8') as log: log.write(json.dumps(args)+'\\n')\n"
                            "out=Path(args[args.index('--out')+1]);out.mkdir()\n"
                            f"shutil.copyfile({str(response)!r},out/'streaming-pcm-evidence.json')\n"
                            f"shutil.copyfile({str(graph)!r},out/'graph.json')\n", encoding="utf-8")
            binary = root/("runner.cmd" if os.name == "nt" else "runner")
            if os.name == "nt":
                binary.write_text(f'@"{sys.executable}" "{stub}" %*\n', encoding="utf-8")
            else:
                import shlex
                binary.write_text(f'#!/bin/sh\nexec {shlex.quote(sys.executable)} {shlex.quote(str(stub))} "$@"\n', encoding="utf-8")
                binary.chmod(0o700)
            for path in (root/"producer-streaming/streaming-pcm-evidence.json", response):
                raw = json.loads(path.read_text(encoding="utf-8"))
                raw["identity"]["binary_sha256"] = sha256(binary)
                path.write_text(json.dumps(raw), encoding="utf-8")
            doc = candidate["documents"][0]
            doc["sha256"] = sha256(Path(doc["path"]))
            (root/"candidate.json").write_text(json.dumps(candidate), encoding="utf-8")
            command = [sys.executable, str(TOOLS/"select_policy.py"), "--protocol", str(root/"basis.json"),
                       "--candidate", str(root/"candidate.json"), "--runner", str(binary), "--input", str(root/"input.wav")]
            for suffix in ([], ["--run-diagnostic", "--diagnostic-policy-id", "other"],
                           ["--run-diagnostic", "--candidate", str(root/"candidate.json")]):
                bad = subprocess.run(command+suffix+["--out", str(root/"bad.json"), "--run-out", str(root/"bad")],
                                     capture_output=True, text=True, timeout=15)
                self.assertNotEqual(bad.returncode, 0)
                self.assertFalse(calls.exists())
            command += ["--run-diagnostic"]
            result_path = root/"selected.json"
            done = subprocess.run(command+["--out", str(result_path), "--run-out", str(root/"accepted")],
                                  capture_output=True, text=True, timeout=15)
            self.assertEqual(done.returncode, 0, done.stderr)
            result = json.loads(result_path.read_text(encoding="utf-8"))
            self.assertEqual(result["assessment_status"], "Uncertified")
            self.assertIsNone(result["selected_policy"])
            self.assertEqual(result["diagnostic_policy"], spec["policies"][0])
            launched = json.loads(calls.read_text(encoding="utf-8").splitlines()[0])
            self.assertEqual(result["execution_argv"][1:], launched)
            self.assertEqual(launched[launched.index(ADAPTIVE_FLAG)+1], "[8,1]")
            with self.assertRaises(MeasurementError):
                select_policy(spec, [])
            raw = json.loads(response.read_text(encoding="utf-8"))
            raw["profile"]["adaptive_refinement"]["stable_frames"] = 2
            response.write_text(json.dumps(raw), encoding="utf-8")
            failed = subprocess.run(command+["--out", str(root/"mismatch.json"), "--run-out", str(root/"mismatch")],
                                    capture_output=True, text=True, timeout=15)
            self.assertNotEqual(failed.returncode, 0)
            self.assertIn("adaptive refinement differs", failed.stderr)
            self.assertFalse((root/"mismatch.json").exists())

    def test_completed_adaptive_cost_binds_both_argv_and_fresh_origin(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            spec, candidate = completed_fixture(root, controlled=True, adaptive=True)
            row = load_candidate(root/"candidate.json", spec, root/"staged.json")
            cost = row["produced_metrics"]["available_measurements"][-1]
            self.assertEqual(cost["policy"], spec["policies"][0])
            self.assertEqual(cost["cpu"]["value"], "7600000000")
            self.assertIsNone(cost["exact_physical_ram_bytes"])
        cases = (("setup.json", "producer_command", "missing"), ("setup.json", "producer_command", "duplicate"),
                 ("selection.json", "execution_argv", "changed"), ("selection.json", "execution_argv", "missing"),
                 ("apply-streaming/streaming-pcm-evidence.json", "timing_binding", "old-origin"))
        for file, field, kind in cases:
            with self.subTest(path=file, kind=kind), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                spec, candidate = completed_fixture(root, controlled=True, adaptive=True)
                path = root/file
                modified = path.stat().st_mtime_ns
                value = json.loads(path.read_text(encoding="utf-8"))
                if kind == "old-origin":
                    value[field]["monotonic_origin_ns"] = value[field]["valid_ns_begin"] = "42001"
                else:
                    command = value[field]
                    index = command.index(ADAPTIVE_FLAG)
                    if kind == "missing":
                        del command[index:index+2]
                    elif kind == "duplicate":
                        command.append(ADAPTIVE_FLAG+"=[8,1]")
                    else:
                        command[index+1] = "[8,2]"
                path.write_text(json.dumps(value), encoding="utf-8")
                os.utime(path, ns=(modified, modified))
                if file == "setup.json":
                    source = root/"source.json"
                    manifest = json.loads(source.read_text(encoding="utf-8"))
                    manifest["setup_sha256"] = sha256(path)
                    source.write_text(json.dumps(manifest), encoding="utf-8")
                refresh_completed_fixture(root, candidate)
                with self.assertRaisesRegex(MeasurementError, "adaptive (refinement argv|apply requires a fresh)"):
                    load_candidate(root/"candidate.json", spec)

    def test_completed_cost_rejects_foreign_missing_and_partial_bindings(self):
        cases = ("scope", "run", "body", "source", "worker", "packet", "input", "binary", "phase",
                 "parent", "life_order", "partial", "missing_cpu", "regressed_cpu", "duplicate_conflict", "artifact_time", "missing_identity",
                 "regressed_memory", "regressed_memory_samples", "guard_foreign", "guard_missing", "guard_birth",
                 "external_parent", "sample_foreign", "sample_birth", "sample_parent", "sample_missing")
        for name in cases:
            with self.subTest(case=name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                spec, candidate = completed_fixture(root)
                resource = candidate["completed_resources"]
                owned = json.loads((root/"owned.json").read_text(encoding="utf-8"))
                if name == "scope": resource["cost_scope_id"] = "foreign"
                elif name == "run": resource["apply_run_id"] = "foreign"
                elif name == "body":
                    value = json.loads((root/"receipt.json").read_text(encoding="utf-8"))
                    value["command"][2] += " altered"
                    (root/"receipt.json").write_text(json.dumps(value), encoding="utf-8")
                elif name == "source":
                    value = json.loads((root/"streaming-source.json").read_text(encoding="utf-8"))
                    value["source_identity"] = "e"*64
                    (root/"streaming-source.json").write_text(json.dumps(value), encoding="utf-8")
                elif name in ("worker", "packet", "input", "binary", "partial"):
                    path = root/"apply-streaming/streaming-pcm-evidence.json"
                    value = json.loads(path.read_text(encoding="utf-8"))
                    if name == "partial": value["run"]["complete"] = False
                    else: value["identity"][{"worker": "workers", "packet": "packet_samples", "input": "source_sha256", "binary": "binary_sha256"}[name]] = 3 if name == "worker" else 99 if name == "packet" else "c"*64
                    path.write_text(json.dumps(value), encoding="utf-8")
                elif name == "phase": owned.pop()
                elif name == "parent": owned[1]["ancestry_proof"]["handle_parent_pid"] = 999
                elif name == "life_order": owned[1]["process_times"]["exited"] = owned[2]["process_times"]["created"]+1
                elif name == "missing_cpu": owned[0]["cpu_available"] = False
                elif name == "regressed_cpu": owned[0].update(total_cpu_ns="0", kernel_cpu_ns="0", user_cpu_ns="0")
                elif name == "duplicate_conflict":
                    other = deepcopy(owned[0]); other.update(total_cpu_ns="1", user_cpu_ns="1"); owned.append(other)
                elif name == "artifact_time": os.utime(root/"apply-streaming/streaming-pcm-evidence.json", ns=(time.time_ns(),)*2)
                elif name == "regressed_memory": owned[-1]["process_memory"]["peak_working_set_bytes"] = "1"
                elif name.startswith("guard_"):
                    value = json.loads((root/"guard.json").read_text(encoding="utf-8"))
                    if name == "guard_foreign": value["known_own_descendants"][0]["pid"] = 999
                    elif name == "guard_missing": value["known_own_descendants"].pop()
                    else: value["known_own_descendants"][0]["creation_filetime_100ns"] = "1"
                    (root/"guard.json").write_text(json.dumps(value), encoding="utf-8")
                elif name == "external_parent":
                    value = json.loads((root/"receipt.json").read_text(encoding="utf-8"))
                    value["controller_pid"] = 100
                    (root/"receipt.json").write_text(json.dumps(value), encoding="utf-8")
                elif name.startswith("sample_") or name == "regressed_memory_samples":
                    samples = [json.loads(row) for row in (root/"samples.jsonl").read_text(encoding="utf-8").splitlines()]
                    if name == "sample_foreign":
                        other = deepcopy(samples[0]); other["pid"] = 999; samples.append(other)
                    elif name == "sample_birth": samples[0]["creation_filetime_100ns"] = "1"
                    elif name == "sample_parent": samples[0]["parent_pid"] = 999
                    elif name == "sample_missing": samples = [row for row in samples if row["pid"] != 13]
                    else:
                        other = deepcopy(samples[0]); other["process_memory"]["peak_working_set_bytes"] = "1"; samples.append(other)
                    (root/"samples.jsonl").write_text("\n".join(json.dumps(row) for row in samples)+"\n", encoding="utf-8")
                else: del resource["streaming_source_manifest"]
                (root/"owned.json").write_text(json.dumps(owned), encoding="utf-8")
                refresh_completed_fixture(root, candidate)
                with self.assertRaises((MeasurementError, KeyError)):
                    load_candidate(root/"candidate.json", spec, root/"metrics.json")
                self.assertFalse((root/"metrics.json").exists())

    def test_completed_controlled_cost_needs_its_producer_flag_and_replay_timing(self):
        for mismatch in (None, "command", "timing", "selection"):
            with self.subTest(mismatch=mismatch), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                spec, candidate = completed_fixture(root, controlled=True)
                if mismatch is None:
                    row = load_candidate(root/"candidate.json", spec, root/"metrics.json")
                    self.assertEqual(row["produced_metrics"]["metrics"]["cpu"]["value"], "7600000000")
                    continue
                if mismatch == "command":
                    setup_path = root/"setup.json"
                    setup = json.loads(setup_path.read_text(encoding="utf-8"))
                    setup["producer_command"].remove("--streaming-controlled-c1")
                    setup_path.write_text(json.dumps(setup), encoding="utf-8")
                    path = root/"source.json"
                    document = json.loads(path.read_text(encoding="utf-8"))
                    document["setup_sha256"] = sha256(setup_path)
                elif mismatch == "timing":
                    path = root/"apply-streaming/streaming-pcm-evidence.json"
                    document = json.loads(path.read_text(encoding="utf-8"))
                    document["timing_binding"]["required_lead_s"] = .17
                else:
                    path = root/"selection.json"
                    document = json.loads(path.read_text(encoding="utf-8"))
                    document.pop("streaming_accent_source_model")
                path.write_text(json.dumps(document), encoding="utf-8")
                refresh_completed_fixture(root, candidate)
                with self.assertRaises(MeasurementError):
                    load_candidate(root/"candidate.json", spec, root/"metrics.json")

    def test_completed_duplicate_is_once_missing_memory_unknown_and_provenance_cannot_be_stripped(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            spec, candidate = completed_fixture(root)
            rows = json.loads((root/"owned.json").read_text(encoding="utf-8"))
            rows.append(deepcopy(rows[0]))
            rows[2]["memory_available"] = False
            guard = json.loads((root/"guard.json").read_text(encoding="utf-8"))
            guard["known_own_descendants"][1] = {"pid": 11, "state": "not_openable", "error": 87}
            (root/"guard.json").write_text(json.dumps(guard), encoding="utf-8")
            (root/"owned.json").write_text(json.dumps(rows), encoding="utf-8")
            refresh_completed_fixture(root, candidate)
            row = load_candidate(root/"candidate.json", spec, root/"metrics.json")
            produced = row["produced_metrics"]
            self.assertEqual(produced["metrics"]["cpu"]["value"], "7600000000")
            self.assertIsNone(produced["available_measurements"][-1]["covered_process_WS_envelope"])
            manual = deepcopy(produced)
            manual["binding_unknown"] = []
            manual.pop("available_measurements")
            (root/"manual.json").write_text(json.dumps(manual), encoding="utf-8")
            kept = deepcopy(candidate)
            kept["documents"].append({"path": str(root/"manual.json"), "sha256": sha256(root/"manual.json")})
            (root/"candidate.json").write_text(json.dumps(kept), encoding="utf-8")
            self.assertIn(CALIBRATION_UNKNOWN, load_candidate(root/"candidate.json", spec)["binding_unknown"])
            manual["metrics"] = {r["id"]: {"value": "7600000000" if r["group"] == "cpu" else 0,
                "unit": r["unit"], "meaning": r["meaning"], "run_ids": ["first:producer", "first:apply"],
                "evaluator_id": "mechanical-fixture", "reference_id": "mechanical-not-quality"} for r in spec["requirements"]}
            (root/"manual.json").write_text(json.dumps(manual), encoding="utf-8")
            del candidate["completed_resources"]
            candidate["documents"].append({"path": str(root/"manual.json"), "sha256": sha256(root/"manual.json")})
            (root/"candidate.json").write_text(json.dumps(candidate), encoding="utf-8")
            stripped = load_candidate(root/"candidate.json", spec)
            self.assertIn("streaming resource observation lacks source-bound completed resource evidence", stripped["binding_unknown"])
            self.assertEqual(select_policy(spec, [stripped])["assessment_status"], "Uncertified")


if __name__ == "__main__":
    unittest.main()
