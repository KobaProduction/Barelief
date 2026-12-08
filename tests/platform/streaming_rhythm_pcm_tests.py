"""Exercise the shipped streaming PCM bridge; evaluate immutable actual receipts."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from fractions import Fraction
import hashlib
import json
import math
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile
import wave

REPOSITORY = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY / "tools" / "rhythm"))
from compare_beat_graphs import synthesize  # noqa: E402
from evaluate_replay import optimal_matches  # noqa: E402

PROFILE_ID = "streaming-r4.shared-peak96.36k4096h600.corrected-paced.v2"
RELEASE_POLICY = "integer_ceil_source_packet_end_from_preparation_origin"
SEED = 20261201
SOURCE_RATE = 48000
TARGET_RATE = 36000
WINDOW = 4096
HOP = 600
TEMPO_TOLERANCE = .04
EVENT_TOLERANCE = .070
EXPECTED_PROFILE = {
    "id": PROFILE_ID, "source_rate_hz": SOURCE_RATE, "target_rate_hz": TARGET_RATE,
    "fft_size": WINDOW, "hop_samples": HOP, "feature_rate_hz": 60, "feature_count": 96,
    "representation": "peak_amplitude", "center_convention": "periodic_hann_interval_center",
    "end_convention": "exclusive", "streaming_timing_kind": 2,
    "configured_onset_channels": 0, "effective_onset_channels": 1, "external_accents": False,
    "source_release_policy": RELEASE_POLICY, "tempo_refinement": "refine-when-needed", "budget_ops": 30000,
    "policy_id": "", "refinement_period_frames": 1,
}
UNSIGNED = re.compile(r"(0|[1-9][0-9]*)\Z")
SIGNED = re.compile(r"(0|-?[1-9][0-9]*)\Z")
SHA256 = re.compile(r"[0-9a-f]{64}\Z")


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def integer(value, location, signed=False):
    pattern = SIGNED if signed else UNSIGNED
    check(isinstance(value, str) and pattern.fullmatch(value) is not None,
          f"{location}: exact decimal string required, received {value!r}")
    result = int(value)
    check(-(1 << 63) <= result <= (1 << 63)-1 if signed else result <= (1 << 64)-1,
          f"{location}: integer representation exceeds its declared primitive range")
    return result


def small_integer(value, location, maximum):
    check(isinstance(value, int) and not isinstance(value, bool) and 0 <= value <= maximum,
          f"{location}: bounded unsigned JSON integer required")
    return value


def finite(value, location):
    check(isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value),
          f"{location}: finite seconds/value required")
    return value


def near(actual, expected, location):
    finite(actual, location)
    tolerance = 8*sys.float_info.epsilon*max(1., abs(expected))
    check(abs(actual-expected) <= tolerance,
          f"{location}: expected {expected:.17g}, received {actual:.17g}")


def not_after(actual, limit, location):
    finite(actual, location)
    finite(limit, location)
    tolerance = 8*sys.float_info.epsilon*max(1., abs(limit))
    check(actual <= limit+tolerance, f"{location}: {actual:.17g} exceeds {limit:.17g}")


def available(record, location):
    check(record["availability"] == "available" and record["reason"] is None,
          f"{location}: required receipt unavailable: {record}")


def parameter(node, key):
    values = {row["key"]: row["value"] for row in node["parameters"]["values"]}
    check(key in values, f"{node['kind']}: explicit cold parameter {key} required")
    value = values[key]
    return float(value["decimal"]) if isinstance(value, dict) and "decimal" in value else value


def analytical_graph(graph):
    """Keep the complete fixed4096-ingress export, including contracts and bindings."""
    by_kind = {}
    for node in graph["nodes"]:
        by_kind.setdefault(node["kind"], []).append(node)
    for kind in ("RealFourier", "FrameBuffer", "WindowFunction", "RhythmFeatures", "RhythmAnalyzer", "PcmResampler"):
        check(len(by_kind.get(kind, [])) == 1, f"exactly one existing {kind} required")
    check(not by_kind.get("Spectrogram"), "direct streaming route must not add mandatory 512x96 History")
    settings = {
        "FrameBuffer": {"size": WINDOW, "hop_samples": HOP},
        "WindowFunction": {"size": WINDOW, "function": "hann", "periodic": True},
        "RealFourier": {"fft_size": WINDOW},
        "RhythmFeatures": {"input_representation": "peak_amplitude", "feature_bins": 96},
        "RhythmAnalyzer": {"sample_rate": TARGET_RATE, "feature_rate_fps": 60,
                           "feature_window_samples": WINDOW, "feature_hop_samples": HOP,
                           "budget_ops": 30000, "tempo_refinement": "refine-when-needed"},
        "PcmResampler": {"output_rate": TARGET_RATE, "quality": 5, "mode": "speex_q15"},
    }
    for kind, expected in settings.items():
        for key, value in expected.items():
            check(parameter(by_kind[kind][0], key) == value, f"frozen analytical setting {kind}.{key}")
    check(isinstance(graph["connections"], list), "bare exported numeric graph has connections")
    return graph


def validate_storage(data):
    storage = data["storage"]
    check(storage["parity_schema"] == "rhythm-projection-parity.v2", "canonical physical-payload parity schema")
    check(storage["musical_parity_schema"] == "rhythm-musical-candidates-events.v1" and
          "excluding physical ready" in storage["musical_parity_scope"],
          "musical digest declares its bounded observable scope")
    for key in ("frame_capacity", "frame_record_bytes", "frame_reserved_bytes",
                "cohort_numeric_capacity_bytes", "cohort_metadata_reserved_bytes",
                "ingress_ledger_capacity", "ingress_record_bytes", "ingress_reserved_bytes",
                "observer_owner_object_bytes", "observer_impl_object_bytes",
                "observer_known_object_and_arrays_bytes", "settings_source_domain_capacity",
                "failure_outcome_capacity", "failure_outcome_reserved_bytes",
                "timing_frame_capacity", "timing_frame_record_bytes", "timing_frame_reserved_bytes",
                "decision_frame_capacity", "decision_frame_record_bytes", "decision_frame_reserved_bytes"):
        small_integer(storage[key], f"storage.{key}", (1 << 53)-1)
    check(storage["frame_capacity"] == 1456 and 0 < storage["frame_record_bytes"] <= 512,
          "fixed frame capacity and the retained <=512-byte owning record bound")
    check(storage["frame_reserved_bytes"] == storage["frame_capacity"]*storage["frame_record_bytes"],
          "actual frame reservation is capacity times actual sizeof record")
    check(storage["timing_frame_capacity"] == storage["frame_capacity"] and
          0 < storage["timing_frame_record_bytes"] <= 320 and
          storage["timing_frame_reserved_bytes"] == storage["timing_frame_capacity"]*storage["timing_frame_record_bytes"],
          "separate bounded timing records charge their actual positive sizeof and full cold reservation")
    check(storage["timing_frame_owner"] == "observer" and
          storage["timing_frame_accounting"] == "separate_paid_array_not_contained_in_frame_records",
          "timing supplements are separately owned storage, never hidden inside the original record allowance")
    check(storage["decision_frame_capacity"] == storage["frame_capacity"] and
          storage["decision_frame_record_bytes"] > 0 and
          storage["decision_frame_reserved_bytes"] == storage["decision_frame_capacity"]*storage["decision_frame_record_bytes"],
          "separate owned decision records charge the full cold reservation")
    check(storage["cohort_numeric_capacity_bytes"] == 23624 and
          storage["cohort_metadata_reserved_bytes"] > 0 and storage["observer_enabled"] is True,
          "one bounded owning eight-port scratch and explicit metadata reservation")
    check(0 < storage["ingress_record_bytes"] <= 32 and storage["ingress_ledger_capacity"] > 0 and
          storage["ingress_reserved_bytes"] >= storage["ingress_ledger_capacity"]*storage["ingress_record_bytes"],
          "bounded scheduler-capacity ledger with actual owning reservation")
    check(storage["ingress_ledger_owner"] == "functional_session",
          "functional ingress ledger ownership is independent of the optional evidence observer")
    check(storage["failure_outcome_reserved_bytes"] == storage["failure_outcome_capacity"]*128 and
          len(data["failure_outcomes"]) <= storage["failure_outcome_capacity"],
          "bounded failure storage charges actual 128-byte copied outcome receipts separately")
    extra_reserved = 0
    for key in ("contextual_accents", "pcm_energy_phase"):
        if key in data:
            reserved = data[key]["reserved_bytes"]
            small_integer(reserved, f"{key}.reserved_bytes", (1 << 53)-1)
            check(reserved > 0, f"enabled {key} evidence has a positive reservation")
            extra_reserved += reserved
    known = (storage["observer_owner_object_bytes"]+storage["observer_impl_object_bytes"]+
             storage["frame_reserved_bytes"]+storage["timing_frame_reserved_bytes"]+
             storage["decision_frame_reserved_bytes"]+storage["failure_outcome_reserved_bytes"]+extra_reserved)
    cohort = storage["cohort_numeric_capacity_bytes"]+storage["cohort_metadata_reserved_bytes"]
    check(storage["observer_owner_object_bytes"] > 0 and storage["observer_impl_object_bytes"] >= cohort and
          storage["observer_known_object_and_arrays_bytes"] == known,
          "observer total includes every owned reservation and excludes the external ledger and contained cohort")
    check(storage["settings_source_domain_capacity"] >= len(data["identity"]["source_clock_domain"].encode("utf-8")),
          "source-domain capacity stays a diagnostic and is not assumed to be allocated heap")
    for key in ("settings_source_domain_extra_heap_bytes", "opaque_hash_backend_bytes",
                "allocator_overhead_bytes", "stack_peak_bytes"):
        check(storage[key] is None, f"storage.{key}: unknown ownership must stay null")
    check(storage["complete_process_ram"] is False and isinstance(storage["accounting_scope"], str) and
          storage["accounting_scope"], "explicit accounting scope does not claim complete process RAM")
    check(len(data["frames"]) <= storage["frame_capacity"], "no frame truncation or hot record growth")
    return storage


def validate_timing_binding(data):
    binding = data["timing_binding"]
    check(binding["availability"] == "available" and
          binding["meaning"] == "declared_replay_source_clock_not_ADC_or_UTC_synchronization",
          "corrected profile declares its replay clock rather than claiming external clock synchronization")
    for name in ("provider_id", "provider_epoch", "source_domain_id", "source_epoch", "mapping_ref"):
        integer(binding[name], f"timing_binding.{name}")
    origin = integer(binding["monotonic_origin_ns"], "replay clock origin")
    begin = integer(binding["valid_ns_begin"], "mapping validity begin")
    end = integer(binding["valid_ns_end"], "mapping validity end")
    flags = small_integer(binding["mapping_flags"], "mapping flags", 8191)
    check(flags == 8191 and begin <= origin <= end,
          "known provider/source epochs, sample origin, affine mapping, errors and validity enclose the prepared origin")
    check(integer(binding["source_origin_sample"], "source sample origin", signed=True) == 0 and
          finite(binding["source_origin_s"], "source time origin") == 0 and
          finite(binding["affine_rate"], "replay affine rate") == 1,
          "fixed source schedule starts at media zero on the same provider clock")
    for name in ("offset_error_s", "drift_error", "coordinate_error_s"):
        check(finite(binding[name], f"mapping.{name}") == 0,
              "zero declared mapping error is definitional for this same-provider replay schedule")
    check(binding["primitive_leases_s"] == [None]*8 and binding["required_lead_s"] is None and
          binding["visibility_lag_bound_s"] is None, "bridge profile does not invent freshness or lead leases")
    check(small_integer(binding["source_boundary"], "source boundary", 2) == 1,
          "source readiness boundary is actual source-offer entry")
    small_integer(binding["visibility_boundary"], "visibility boundary", 3)
    check(binding["source_epoch"] == data["identity"]["source_clock_epoch"], "mapping/source epoch identity")
    return {"origin": origin, "begin": begin, "end": end,
            "mapping_ref": integer(binding["mapping_ref"], "mapping reference")}


def graph_owners(graph):
    sources = [node for node in graph["nodes"] if node["kind"] == "AudioSource"]
    analyzers = [node for node in graph["nodes"] if node["kind"] == "RhythmAnalyzer"]
    check(len(sources) == 1 and len(analyzers) == 1, "one explicit source/analyzer owner namespace")
    return tuple(small_integer(node["id"], "graph owner node", (1 << 32)-1)
                 for node in (sources[0], analyzers[0]))


def validate_outcome(row, index, context, owners):
    check(small_integer(row["streaming_control"], "streaming control", 255) == 0,
          "normal PCM observations cannot be reclassified as reset/control markers")
    outcome = row["outcome"]
    check(isinstance(outcome, dict), "every corrected cohort has its actual copied streaming outcome")
    header, outer = outcome["header"], outcome["outer"]
    check(small_integer(header["key_presence_mask"], "outcome key mask", 15) == 15,
          "accepted outcome has all four exact key fields")
    values = {name: integer(header[name], f"outcome.{name}") for name in
              ("prepared_context_generation", "producer_invocation", "analysis_version", "kernel_profile")}
    check(values["prepared_context_generation"] == context and
          values["producer_invocation"] == integer(row["key"]["producer_invocation"], "stored producer invocation"),
          "outcome K matches the stored frame and prepared owner namespace")
    check(values["analysis_version"] == index+1 and values["kernel_profile"] == 2,
          "one accepted analysis version per frame and the actual corrected app kernel profile")
    check(small_integer(header["disposition"], "outcome disposition", 255) == 1 and
          small_integer(header["status_code"], "outcome status", (1 << 32)-1) == 0 and
          small_integer(header["reason"], "outcome streaming reason", (1 << 16)-1) == 0,
          "healthy available cohort has an Issued/ok outcome without a streaming failure")
    flags = small_integer(header["flags"], "streaming outcome flags", 4095)
    check(flags & 1843 == 1843 and flags & 2252 == 0,
          "accepted/issued/no-rollback/observer/ownership/sealed/completion flags, without suppression or invalidation")
    for name in ("epoch", "producer_epoch", "generation", "graph_revision", "sequence", "source_sequence"):
        check(integer(outer[f"frame_{name}"], f"outer.frame_{name}") == integer(row["key"][name], f"key.{name}"),
              "outer FrameStamp is the stored cohort identity")
    check(small_integer(outer["identity_mask"], "outer identity mask", 31) == 31,
          "copied outer identity contains FrameStamp, DeliveryStamp and source/analyzer endpoints")
    check(tuple(small_integer(outer[name], name, (1 << 32)-1) for name in
                ("source_node_id", "analyzer_node_id")) == owners and
          small_integer(outer["source_port_id"], "source port", (1 << 16)-1) == 0,
          "outcome belongs to the actual graph source/analyzer and source data port")
    return tuple(integer(outer[name], name) for name in ("delivery_graph_revision", "delivery_epoch"))


def validate_raw_evaluation(data):
    evaluation = data["evaluation"]
    check(evaluation["availability"] == "unavailable" and evaluation["reason"] == "no_reference_labels",
          "runner receives no target BPM/phase/reference labels")
    check(evaluation["candidate_relative_tolerance"] == TEMPO_TOLERANCE and
          evaluation["event_tolerance_s"] == EVENT_TOLERANCE and
          evaluation["quality_claim"] == "bridge_functional_only", "declared fixed benchmark convention")
    required_null = ("candidate_target_bpm", "selected_final_frame_sequences",
                     "candidate_top1_pass", "late_acoustic_event_pass")
    check(all(key in evaluation and evaluation[key] is None for key in required_null),
          "product artifact contains no reference-derived target or verdict")
    metadata = {"availability", "reason", "candidate_relative_tolerance", "event_tolerance_s",
                "quality_claim", "reference_semantics"}
    check(all(value is None for key, value in evaluation.items() if key not in metadata),
          "reference-derived product evaluation fields must stay null")


def validate_frame(row, index, context, epoch, binding, source_samples):
    prefix = f"frame {index}"
    key = row["key"]
    available(key, f"{prefix}.key")
    for name in ("epoch", "producer_epoch", "generation", "graph_revision", "sequence",
                 "source_sequence", "producer_invocation", "prepared_context_generation"):
        integer(key[name], f"{prefix}.key.{name}")
    check(integer(key["producer_invocation"], prefix) > 0, "available cohort has an actual producing runtime invocation")
    check(integer(key["prepared_context_generation"], prefix) == context and
          integer(key["epoch"], prefix) == epoch, "single prepared context/source epoch per finite PCM run")
    window = row["window"]
    available(window, f"{prefix}.window")
    begin = integer(window["target_sample_begin"], prefix, signed=True)
    count = integer(window["target_sample_count"], prefix)
    ticks = integer(window["stamp_ticks"], prefix, signed=True)
    numerator = integer(window["tick_numerator"], prefix, signed=True)
    denominator = integer(window["tick_denominator"], prefix)
    delay_n = integer(window["nominal_delay_numerator"], prefix, signed=True)
    delay_d = integer(window["nominal_delay_denominator"], prefix)
    check(begin == index*HOP and count == WINDOW and denominator > 0 and delay_d > 0,
          "exact complete-window schedule starts at zero and advances by H600")
    check(window["frequency_dependent_latency"] is False, "frozen Speex profile has scalar nominal content delay")
    near(ticks*numerator/denominator, begin/TARGET_RATE, f"{prefix}.independent target-window stamp origin")
    content = row["content"]
    available(content, f"{prefix}.content")
    delay = delay_n/delay_d
    near(content["start_s"], begin/TARGET_RATE-delay, f"{prefix}.content.start")
    near(content["center_s"], (begin+WINDOW/2)/TARGET_RATE-delay, f"{prefix}.content.interval center")
    near(content["end_exclusive_s"], (begin+WINDOW)/TARGET_RATE-delay, f"{prefix}.content.exclusive end")
    near(row["raw_projection_obs_s"], content["center_s"], f"{prefix}.corrected Evidence center reference")
    dependency = row["feature_dependency"]
    available(dependency, f"{prefix}.dependency")
    check(dependency["scope"] == "triggering_feature_window", "ledger does not claim complete historical evidence readiness")
    check(integer(dependency["ingress_ticket"], prefix) > 0, "actual accepted runtime ingress ticket required")
    dependency_end = integer(dependency["accepted_source_end"], prefix)
    check(0 < dependency_end <= source_samples, "feature dependency belongs to the actual accepted finite source")
    window_end = Fraction(begin+count, TARGET_RATE)-Fraction(delay_n, delay_d)
    check(window_end <= Fraction(dependency_end, SOURCE_RATE),
          "accepted 48k source prefix covers the corrected window end in the same declared coordinate; not a per-role readiness proof")
    offer_ns = integer(dependency["offer_monotonic_ns"], prefix)
    due = binding["origin"]+(dependency_end*1_000_000_000+SOURCE_RATE-1)//SOURCE_RATE
    check(offer_ns >= due, "actual source offer occurs no earlier than the fixed integer-ceil packet release")
    near(dependency["available_source_s"], dependency_end/SOURCE_RATE, f"{prefix}.dependency source frontier")
    publication = row["publication"]
    available(publication, f"{prefix}.publication")
    first_ns = integer(publication["first_selected_callback_ns"], prefix)
    last_ns = integer(publication["last_selected_callback_ns"], prefix)
    owner_ns = integer(publication["owner_linearization_ns"], f"{prefix}.owner publication")
    check(integer(publication["owner_mapping_ref"], prefix) == binding["mapping_ref"] and
          publication["clock_alignment"] == "declared_replay_source_clock" and
          publication["clock_alignment_reason"] == "same_pinned_provider_and_explicit_release_schedule",
          "actual owner receipt uses the prepared same-provider replay mapping")
    first_end = integer(publication["first_accepted_source_frontier_end"], prefix)
    last_end = integer(publication["last_accepted_source_frontier_end"], prefix)
    check(binding["begin"] <= offer_ns <= owner_ns <= binding["end"] and owner_ns <= first_ns <= last_ns and
          dependency_end <= first_end <= last_end <= source_samples,
          "actual offer, owner linearization and diagnostic callback receipts preserve causal order")
    near(publication["first_source_frontier_s"], first_end/SOURCE_RATE, f"{prefix}.first source frontier")
    near(publication["last_source_frontier_s"], last_end/SOURCE_RATE, f"{prefix}.last source frontier")
    projection = row["projection"]
    for name in ("complete_port_mask", "available_port_mask"):
        small_integer(projection[name], f"{prefix}.{name}", 255)
    for status in projection["raw_status_codes"]:
        small_integer(status, f"{prefix}.raw status", (1 << 32)-1)
    for shape in projection["actual_shapes"]:
        check(len(shape) == 2, "each numeric actual shape has exactly two stored extents")
        for extent in shape:
            small_integer(extent, f"{prefix}.actual extent", 256)
    small_integer(projection["streaming_timing_kind"], f"{prefix}.timing kind", (1 << 32)-1)
    check(projection["complete_port_mask"] == 255 and projection["available_port_mask"] == 255,
          "eight observed and available ports form one accepted cohort")
    check(projection["status_codes"] == ["ok"]*8 and projection["raw_status_codes"] == [0]*8,
          "valid PCM has successful selected-port status, including available-empty tables")
    candidates = small_integer(projection["candidate_count"], prefix, 42)
    events = small_integer(projection["event_count"], prefix, 1)
    check(projection["actual_shapes"] == [[6, 21], [candidates, 9], [events, 8], [events, 1],
                                           [26, 1], [2, 9], [95, 1], [6, 1]],
          "all eight actual primitive payload shapes, without stale retired rows")
    digest = projection["payload_fingerprint_sha256"]
    check(projection["streaming_timing_kind"] == 2 and isinstance(digest, str) and
          SHA256.fullmatch(digest) is not None,
          "corrected physical-payload fingerprint is present, without cross-run equality assumptions")
    check(projection["musical_payload_available"] is True and
          isinstance(projection["musical_fingerprint_sha256"], str) and
          SHA256.fullmatch(projection["musical_fingerprint_sha256"]) is not None,
          "available musical subset has its canonical digest")
    check(small_integer(projection["legacy_complete_port_mask"], "legacy completeness", 4095) == 4095,
          "all twelve legacy outputs were observed in the same finalized cohort")
    legacy_mask = small_integer(projection["legacy_available_port_mask"], "legacy availability", 4095)
    check(len(projection["legacy_values"]) == len(projection["legacy_raw_status_codes"]) == 12,
          "all legacy values and statuses are present")
    for port, (value, status) in enumerate(zip(projection["legacy_values"], projection["legacy_raw_status_codes"])):
        check(small_integer(status, "legacy status", (1 << 32)-1) in (0, 1), "healthy legacy output is ok or typed unavailable")
        if legacy_mask & (1 << port):
            check(status == 0, "available legacy value has successful status")
            finite(value, f"{prefix}.legacy.{port}")
        else:
            check(value is None, "unavailable legacy value is null, not a stale or fabricated zero")
    top1 = row["top1"]
    check(top1["present"] is bool(candidates), "top1 presence agrees with actual candidate count")
    for name in ("bpm", "raw_score", "ioi_support", "acf_support"):
        if candidates:
            finite(top1[name], f"{prefix}.top1.{name}")
        else:
            check(top1[name] is None, "absent top1 values are null, not phantom zero")
    event = row["acoustic_event"]
    check(event["event_coordinate"] == "center_reference_already_corrected", "event content coordinate is explicit")
    check(event["present"] is bool(events), "single built-in event presence agrees with actual event count")
    if not events:
        check(all(value is None for name, value in event.items() if name not in ("present", "event_coordinate")),
              "absent acoustic event retains no old fields")
    else:
        integer(event["sequence"], prefix)
        for name in ("raw_t_obs_s", "corrected_t_obs_s", "raw_t_ready_s", "strength"):
            finite(event[name], f"{prefix}.event.{name}")
        near(event["corrected_t_obs_s"], event["raw_t_obs_s"], f"{prefix}.event center is corrected exactly once")
        owner_s = (owner_ns-binding["origin"])/1_000_000_000
        not_after(event["raw_t_obs_s"], event["raw_t_ready_s"], f"{prefix}.event ready follows attack")
        not_after(event["raw_t_ready_s"], owner_s, f"{prefix}.event completion precedes owner publication")
        for name, maximum in (("kind", 4), ("provenance", (1 << 32)-1),
                              ("group", (1 << 32)-1), ("source_channels", (1 << 16)-1)):
            small_integer(event[name], f"{prefix}.event.{name}", maximum)
        check(isinstance(event["evidence_omitted"], bool), "event omission flag is explicit")


def validate_artifact(data, raw, wav, runner):
    check(data["schema"] == "rhythm-streaming-pcm-evidence.v2", "corrected streaming evidence schema")
    for key, expected in EXPECTED_PROFILE.items():
        check(data["profile"][key] == expected, f"explicit frozen profile.{key}")
        if isinstance(expected, bool):
            check(isinstance(data["profile"][key], bool), f"profile.{key}: explicit boolean required")
        elif isinstance(expected, int):
            small_integer(data["profile"][key], f"profile.{key}", (1 << 32)-1)
    identity = data["identity"]
    check(identity["source_sha256"] == sha256(wav) and identity["binary_sha256"] == sha256(runner) and
          identity["graph_sha256"] == sha256(raw.parent/"graph.json"), "actual WAV/EXE/exported graph provenance")
    check(identity["source_clock_domain"] and identity["monotonic_provider"], "separate declared source and publication clocks")
    context = integer(identity["prepared_context_generation"], "identity context")
    epoch = integer(identity["source_clock_epoch"], "identity source epoch")
    binding = validate_timing_binding(data)
    graph = analytical_graph(read(raw.parent/"graph.json"))
    owners = graph_owners(graph)
    run = data["run"]
    with wave.open(str(wav), "rb") as audio:
        source_samples = audio.getnframes()
        check(audio.getframerate() == SOURCE_RATE and audio.getnchannels() == 1, "controlled mono48k source")
    check(integer(run["intended_source_samples"], "intended") == source_samples and
          integer(run["accepted_source_samples"], "accepted") == source_samples and
          integer(run["accepted_source_frontier_end"], "accepted source frontier") == source_samples,
          "finite WAV is fully accepted without discarded/truncated samples")
    check(run["complete"] is True and run["incomplete_reasons"] == [], "all cohorts, ledger roots and EOF drain complete")
    check(data["failure_outcomes"] == [], "healthy finite PCM has no hidden failed/refused/NoDelivery outcomes")
    emitted = integer(run["emitted_target_samples"], "actual emitted target")
    expected_frames = 0 if emitted < WINDOW else 1+(emitted-WINDOW)//HOP
    check(len(data["frames"]) == expected_frames, "actual SRC output count determines exact full-window count, without EOF padding")
    validate_storage(data)
    validate_raw_evaluation(data)
    deliveries = []
    invocations = []
    for index, row in enumerate(data["frames"]):
        validate_frame(row, index, context, epoch, binding, source_samples)
        deliveries.append(validate_outcome(row, index, context, owners))
        invocations.append(integer(row["key"]["producer_invocation"], "producer invocation"))
    check(all(first < second for first, second in zip(invocations, invocations[1:])),
          "actual streaming producer invocations increase without conflating them with root ingress tickets")
    check(not deliveries or all(delivery == deliveries[0] for delivery in deliveries),
          "one prepared run retains its actual DeliveryStamp namespace, including valid zero identities")
    names = ("epoch", "producer_epoch", "generation", "graph_revision", "sequence", "source_sequence",
             "producer_invocation", "prepared_context_generation")
    keys = [tuple(row["key"][name] for name in names)+
            (row["outcome"]["header"]["analysis_version"], row["outcome"]["header"]["kernel_profile"])
            for row in data["frames"]]
    check(len(set(keys)) == len(keys), "no repeated/stale cohort key")
    return graph


def validate_summary(summary, data, raw, wav, packet):
    check(summary["schema"] == "rhythm-streaming-pcm-run.v2" and summary["profile_id"] == PROFILE_ID and
          summary["streaming_timing_profile"] == "corrected-paced" and
          summary["source_release_policy"] == RELEASE_POLICY, "summary identifies the actual corrected-paced invocation")
    check(integer(summary["replay_clock_origin_ns"], "summary replay origin") ==
          integer(data["timing_binding"]["monotonic_origin_ns"], "evidence replay origin"),
          "summary and actual evidence retain the same pinned preparation origin")
    check(Path(summary["input"]).resolve() == wav.resolve() and summary["input_sha256"] == sha256(wav) and
          summary["graph_sha256"] == sha256(raw.parent/"graph.json"), "summary binds actual input and exported graph")
    check(small_integer(summary["input_samples"], "summary input samples", (1 << 53)-1) ==
          integer(data["run"]["intended_source_samples"], "evidence intended samples") and
          small_integer(summary["source_rate"], "summary source rate", (1 << 32)-1) == SOURCE_RATE and
          small_integer(summary["packet_samples"], "summary packet size", (1 << 32)-1) == packet,
          "summary preserves the actual finite input geometry and requested packetization")
    check(small_integer(summary["analysis_frames"], "summary analysis frames", (1 << 53)-1) == len(data["frames"]),
          "summary counts actual complete corrected cohorts")
    check(summary["channel_policy"] == "mean" and summary["labels_supplied_to_analyzer"] is False and
          summary["quality_claim"] == "bridge_functional_only", "no reference labels or expanded quality claim enter the runner")


def raw_parity(row):
    """Only the declared observable musical subset; never hidden full RAW state."""
    window = dict(row["window"])
    projection = row["projection"]
    check(projection["musical_payload_available"] is True, "musical parity cannot compare unavailable payloads")
    event = {name: value for name, value in row["acoustic_event"].items() if name != "raw_t_ready_s"}
    return {"window": window, "raw_projection_obs_s": row["raw_projection_obs_s"],
            "candidate_count": projection["candidate_count"], "event_count": projection["event_count"],
            "musical_fingerprint_sha256": projection["musical_fingerprint_sha256"],
            "top1": row["top1"], "acoustic_event_without_physical_ready": event}


def evaluate_positive(data, target, attacks):
    frames = data["frames"]
    check(len(frames) >= 3, "positive PCM must produce at least three complete frames")
    final = frames[-3:]
    selected = [row["key"]["sequence"] for row in final]
    for row in final:
        top1 = row["top1"]
        check(top1["present"] and abs(top1["bpm"]-target)/target <= TEMPO_TOLERANCE and
              top1["raw_score"] > 0 and top1["ioi_support"] > 0 and top1["acf_support"] > 0,
              f"final frame {row['key']['sequence']}: top1 target {target} with positive streaming IOI/ACF support, received {top1}")
    events = [row["acoustic_event"] for row in frames if row["acoustic_event"]["present"]]
    check(events, "positive PCM must produce actual built-in acoustic events")
    check(len({event["sequence"] for event in events}) == len(events), "one streaming event identity cannot repeat as stale output")
    predicted = sorted(event["corrected_t_obs_s"] for event in events)
    reference = sorted(attacks)
    pairs = optimal_matches(predicted, reference, EVENT_TOLERANCE)
    late = [(first, second) for first, second in pairs if 8 <= predicted[first] < 12]
    check(late, "at least one late acoustic event in [8,12) must match a declared attack one-to-one within70ms")
    count = len(pairs)
    errors = [predicted[first]-reference[second] for first, second in pairs]
    metrics = {"predicted": len(predicted), "reference": len(reference), "matches": count,
               "precision": count/len(predicted), "recall": count/len(reference),
               "f1": 2*count/(len(predicted)+len(reference)),
               "timing_mae_s": sum(map(abs, errors))/count if count else None,
               "late_matches": len(late)}
    return {"reference_semantics": "synthetic_declared_gain_attack_clock.v1",
            "candidate_target_bpm": target, "candidate_relative_tolerance": TEMPO_TOLERANCE,
            "event_tolerance_s": EVENT_TOLERANCE, "selected_final_frame_sequences": selected,
            "candidate_top1_pass": True, "late_acoustic_event_pass": True,
            "event_metrics": metrics, "quality_claim": "bridge_functional_only"}


def run_case(runner, output, wav, packet):
    destination = output/f"{wav.stem}-packet{packet}"
    command = [str(runner), "--graph", "streaming-rhythm", "--input", str(wav),
               "--out", str(destination), "--packet-samples", str(packet), "--streaming-timing", "corrected-paced"]
    log = output/f"{destination.name}.log"
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=120,
                                encoding="utf-8", errors="replace")
    except subprocess.TimeoutExpired as error:
        parts = (error.stdout or "", error.stderr or "")
        log.write_text("".join(part.decode("utf-8", errors="replace") if isinstance(part, bytes)
                               else part for part in parts), encoding="utf-8")
        raise AssertionError(f"StreamingRhythm exceeded its fixed120s watchdog: {destination}") from error
    log.write_text(result.stdout+result.stderr, encoding="utf-8")
    check(result.returncode == 0, f"actual StreamingRhythm runner failed ({result.returncode}): {destination}")
    raw = destination/"streaming-pcm-evidence.json"
    data = read(raw)
    signature = validate_artifact(data, raw, wav, runner)
    validate_summary(read(destination/"summary.json"), data, raw, wav, packet)
    return data, signature, raw


def prefix_wav(source, destination, samples):
    with wave.open(str(source), "rb") as audio:
        parameters = audio.getparams()
        payload = audio.readframes(samples)
    check(len(payload) == samples*parameters.nchannels*parameters.sampwidth,
          "short EOF fixture copies exact existing generated PCM, without a new waveform formula")
    with wave.open(str(destination), "wb") as audio:
        audio.setparams(parameters)
        audio.writeframes(payload)


def tempo_cases():
    rng = random.Random(SEED)
    cases = [(tempo, rng.choice((.125, .250, .375))) for tempo in (90, 120, 150)]
    rng.shuffle(cases)
    return cases


def positive_report(result, target, phase, attacks):
    data, _, raw = result
    return {"case": f"{target}bpm", "target_bpm": target,
            "phase_s": phase, "reference_attacks_s": attacks,
            "raw_artifact": str(raw.resolve()), "raw_artifact_sha256": sha256(raw),
            "evaluation": evaluate_positive(data, target, attacks)}


def silence_case(runner, output):
    wav = output/"streaming-silence.wav"
    synthesize(wav, 12, [], initial_phase_s=.25)
    data, _, raw = run_case(runner, output, wav, 4096)
    check(data["frames"] and all(row["projection"]["candidate_count"] == 0 and
          row["projection"]["event_count"] == 0 for row in data["frames"]),
          "every actual silence frame has zero candidates and acoustic events")
    return {"case": "silence", "raw_artifact": str(raw.resolve()),
            "raw_artifact_sha256": sha256(raw), "all_actual_frames_empty": True}


def short_cases(runner, output, wav):
    results = []
    for samples in (1, 4096):
        short = output/f"streaming-short-{samples}.wav"
        prefix_wav(wav, short, samples)
        short_data, _, short_raw = run_case(runner, output, short, 4096)
        check(integer(short_data["run"]["emitted_target_samples"], "short target") < WINDOW and
              short_data["frames"] == [], "short EOF never pads target PCM to invent a complete analysis window")
        results.append({"case": short.stem, "raw_artifact": str(short_raw.resolve()),
                        "raw_artifact_sha256": sha256(short_raw), "expected_full_frames": 0})
    return results


def compare_packets(baseline, other_runs, attacks):
    base, signature, base_raw = baseline
    base_rows = [raw_parity(row) for row in base["frames"]]
    base_hash = sha256(base_raw)
    parity = []
    for packet, run in other_runs.items():
        data, other_signature, raw = run.result()
        check(signature == other_signature, "fixed4096-ingress packet partitions retain the complete graph, contracts, clocks and configuration bindings")
        check(all(data["profile"][key] == base["profile"][key] for key in EXPECTED_PROFILE),
              "packet partitions retain the same frozen analytical profile")
        check(data["run"]["emitted_target_samples"] == base["run"]["emitted_target_samples"] and
              [raw_parity(row) for row in data["frames"]] == base_rows,
               "packet1/97/600/4096 preserve exact windows and the available musical subset, excluding real clock fields")
        evaluation = evaluate_positive(data, 120, attacks)
        parity.append({"packet_samples": packet, "raw_artifact": str(raw.resolve()),
                       "raw_artifact_sha256": sha256(raw),
                       "baseline_raw_artifact_sha256": base_hash, "evaluation": evaluation,
                       "claims": "musical candidates/event IDs/Octave/Events except physical ready plus window/top1 parity; full RAW invariance belongs to kernel tests; actual lineage/clocks checked within each run"})
    return parity


def packet_cases(runner, output, wav, phase, attacks):
    # Independent real-time releases can overlap. CTest reserves three slots.
    with ThreadPoolExecutor(max_workers=3) as executor:
        reference = executor.submit(run_case, runner, output, wav, 4096)
        others = {packet: executor.submit(run_case, runner, output, wav, packet)
                  for packet in (1, 97, 600)}
        baseline = reference.result()
        parity = compare_packets(baseline, others, attacks)
    return positive_report(baseline, 120, phase, attacks), parity


def run_selected(runner, output, case):
    results, parity, order = [], [], []
    for target, phase in tempo_cases():
        if case not in ("all", f"tempo{target}") and not (target == 120 and case in ("packets", "short")):
            continue
        wav = output/f"streaming-{target}bpm.wav"
        attacks = synthesize(wav, 12, [(0, target)], initial_phase_s=phase)
        if case == "short":
            results.extend(short_cases(runner, output, wav))
            continue
        if target == 120:
            positive, parity = packet_cases(runner, output, wav, phase, attacks)
        else:
            positive = positive_report(run_case(runner, output, wav, 4096), target, phase, attacks)
        results.append(positive)
        order.append(target)
    if case in ("all", "silence"):
        results.append(silence_case(runner, output))
    if case == "all":
        results.extend(short_cases(runner, output, output/"streaming-120bpm.wav"))
    return results, parity, order


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--case", choices=("all", "tempo90", "tempo150", "silence", "short", "packets"), default="all")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="run-", dir=args.out))
    results, parity, order = run_selected(args.runner.resolve(), output, args.case)
    report = {"schema": "rhythm-streaming-pcm-validation.v2", "seed": SEED, "profile_id": PROFILE_ID,
              "case_order": order, "positive_and_silence_cases": results,
              "packet_parity": parity, "passed": True, "quality_claim": "bridge_functional_only",
              "payload_parity_scope": "musical subset canonical SHA256 evidence, not full physical payload/hidden RAW equality or a formal no-collision theorem",
              "limitations": "actual offer/owner/callback chronology only; per-role materialization/provider ownership/origin-before-prepare require kernel/runtime/composition proof, not a hash; no Timely/Determined guarantee with Unknown leases, perceived A3/full J, full cost or MCU-memory acceptance"}
    (output/"validation.json").write_text(json.dumps(report, indent=2, allow_nan=False)+"\n", encoding="utf-8")
    print(json.dumps({"passed": True, "report": str((output/"validation.json").resolve())}))


if __name__ == "__main__":
    main()
