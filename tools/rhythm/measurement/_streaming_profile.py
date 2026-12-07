"""The Streaming profiles that the existing replay command can reproduce."""
from hashlib import sha256
import json
import math

from ._model import MeasurementError, exact_count


CONTROLLED_C1 = "controlled-signatures.v1"
CONTROLLED_FLAG = "--streaming-controlled-c1"
STOCK_TIMING = "corrected-paced"
OWNER_TIMING_FLAG = "--streaming-owner-timing"
ADAPTIVE_FAMILY = "adaptive_streaming_diagnostic.v1"
ADAPTIVE_FLAG = "--streaming-adaptive-refinement"
CONTEXTUAL_ACCENT_FLAG = "--streaming-postdurational-accents"
ADAPTIVE_KEY = "adaptive_refinement"
_ADAPTIVE_PAIR = ("maximum_period_frames", "stable_frames")
_ADAPTIVE_FIELDS = frozenset((ADAPTIVE_KEY, *("adaptive_" + key for key in _ADAPTIVE_PAIR)))
_UINT64_MAX = str(2**64 - 1)
_MAPPING = {"provider_id": "1", "provider_epoch": "1", "source_domain_id": "1",
            "source_epoch": "1", "mapping_ref": "1", "mapping_flags": 8191}
_REPLAY_MAPPING = {
    **_MAPPING, "availability": "available",
    "meaning": "declared_replay_source_clock_not_ADC_or_UTC_synchronization",
    "valid_ns_end": _UINT64_MAX, "source_origin_sample": "0", "source_origin_s": 0,
    "affine_rate": 1, "offset_error_s": 0, "drift_error": 0, "coordinate_error_s": 0,
    "source_boundary": 1,
}
_STOCK_AUTHORITY = {"primitive_leases_s": [None] * 8, "required_lead_s": None,
                    "visibility_lag_bound_s": None, "visibility_boundary": 0}
_STOCK_CAPACITY = {
    **_MAPPING, "provider_scope": "process_pinned_std_chrono_steady_clock",
    "clock_meaning": "declared_replay_schedule_not_ADC_or_UTC",
}


def require_uniform_refinement(settings):
    if _ADAPTIVE_FIELDS.intersection(settings):
        raise MeasurementError("Adaptive refinement is outside the Uniform Streaming policy contract")


def adaptive_refinement(value):
    if not isinstance(value, dict) or set(value) != set(_ADAPTIVE_PAIR) or any(type(v) is not int for v in value.values()):
        raise MeasurementError("Adaptive refinement requires its exact positive integer pair")
    if value["maximum_period_frames"] not in (1, 2, 4, 8) or not 1 <= value["stable_frames"] <= 0xffffffff:
        raise MeasurementError("Adaptive refinement pair is outside the supported bounds")
    return value


def bind_streaming_refinement(settings, policy):
    if "contextual_accent_model" in settings:
        raise MeasurementError("Postdurational accent execution is outside the current Streaming policy protocols")
    if ADAPTIVE_KEY not in policy:
        require_uniform_refinement(settings)
    elif (any(key in settings for key in _ADAPTIVE_FIELDS - {ADAPTIVE_KEY}) or
            adaptive_refinement(settings.get(ADAPTIVE_KEY)) != policy[ADAPTIVE_KEY]):
        raise MeasurementError("Actual Streaming adaptive refinement differs from the declared pair")
    elif any(type(settings.get(key)) is not type(policy[key]) or settings[key] != policy[key]
             for key in ("tempo_refinement", "budget_ops", "refinement_period_frames")):
        raise MeasurementError("Actual Streaming adaptive refinement differs from the declared base settings")


def adaptive_argument(policy):
    pair = adaptive_refinement(policy[ADAPTIVE_KEY])
    return json.dumps([pair[key] for key in _ADAPTIVE_PAIR], separators=(",", ":"))


def bind_streaming_refinement_argv(command, policy):
    arguments = []
    for index, arg in enumerate(command[1:], 1):
        key, equals, value = arg.partition("=") if isinstance(arg, str) else (None, None, None)
        if key == CONTEXTUAL_ACCENT_FLAG:
            raise MeasurementError("Postdurational accent argv is outside the current Streaming policy protocols")
        if key == ADAPTIVE_FLAG:
            arguments.append(value if equals else command[index+1] if index+1 < len(command) else None)
    if ADAPTIVE_KEY not in policy and arguments:
        raise MeasurementError("Adaptive refinement argv is outside the Uniform Streaming policy contract")
    if ADAPTIVE_KEY in policy and arguments != [adaptive_argument(policy)]:
        raise MeasurementError("Streaming adaptive refinement argv differs from the declared pair")


def bind_streaming_graph_refinement(graph, policy):
    rows = [row for node in graph["nodes"] if node.get("kind") == "RhythmAnalyzer"
            for row in node["parameters"]["values"] if row["key"] in _ADAPTIVE_FIELDS]
    if ADAPTIVE_KEY not in policy:
        require_uniform_refinement(row["key"] for row in rows)
        return
    expected = {"adaptive_" + key: {"dtype": "uint64", "decimal": str(value)}
                for key, value in adaptive_refinement(policy[ADAPTIVE_KEY]).items()}
    if len(rows) != len(expected) or {row["key"]: row["value"] for row in rows} != expected:
        raise MeasurementError("Streaming adaptive refinement graph differs from the declared typed pair")


def streaming_accent_model(data: dict) -> str | None:
    capacity = data.get("schema") == "rhythm-streaming-pcm-capacity.v1"
    profile = data["identity"]["policy"] if capacity else data["profile"]
    model = profile.get("accent_source_model")
    if model is not None and (capacity or model != CONTROLLED_C1):
        raise MeasurementError("Streaming accent source model is outside the replay profile")
    typed = model == CONTROLLED_C1
    metadata = {"external_accents": typed, "effective_onset_channels": 2 if typed else 1}
    if typed:
        metadata["configured_onset_channels"] = 0
        if data.get("storage", {}).get("observer_enabled") is not True:
            raise MeasurementError("Controlled accent replay requires the measured heavy observer")
    if any((typed or key in profile) and
           (type(profile.get(key)) is not type(value) or profile[key] != value)
           for key, value in metadata.items()):
        raise MeasurementError("Streaming accent model and recorded detector views differ")
    return model


def _stock_fields(actual, expected):
    return isinstance(actual, dict) and all(
        key in actual and not isinstance(actual[key], bool) and actual[key] == value
        for key, value in expected.items())


def _clock_origin(value):
    return (isinstance(value, str) and value.isascii() and value.isdecimal() and
            len(value) <= len(_UINT64_MAX) and 0 < int(value) < int(_UINT64_MAX))


def _seconds(value):
    try:
        return type(value) in (float, int) and math.isfinite(value) and value >= 0
    except OverflowError:
        return False


def owner_timing_fields(declaration: str, digest: str) -> dict:
    if not isinstance(declaration, str) or not declaration.isascii() or sha256(declaration.encode("utf-8")).hexdigest() != digest:
        raise MeasurementError("Streaming owner timing declaration SHA256 mismatch")
    try:
        fields = json.loads(declaration)
    except ValueError as error:
        raise MeasurementError("Invalid Streaming owner timing declaration") from error
    if not isinstance(fields, list) or len(fields) != 3:
        raise MeasurementError("Streaming owner timing requires leases, required lead and owner visibility lag")
    leases, lead, lag = fields
    if (not isinstance(leases, list) or len(leases) != 8 or any(value is not None and not _seconds(value) for value in leases)
            or not _seconds(lead) or not _seconds(lag)):
        raise MeasurementError("Streaming owner timing seconds must be finite and nonnegative; only leases can be absent")
    return {"primitive_leases_s": [None if value is None else float(value) for value in leases],
            "required_lead_s": float(lead), "visibility_lag_bound_s": float(lag), "visibility_boundary": 1}


def streaming_owner_timing(data: dict) -> tuple[str | None, str | None]:
    timing = data.get("timing_binding", {})
    if not isinstance(timing, dict) or "caller_owner_timing" not in timing:
        return None, None
    binding = timing["caller_owner_timing"]
    if (data.get("schema") != "rhythm-streaming-pcm-evidence.v2" or
            data.get("storage", {}).get("observer_enabled") is not True or
            not isinstance(binding, dict) or set(binding) != {"declaration", "sha256"}):
        raise MeasurementError("Streaming owner timing requires its declared heavy replay evidence")
    declaration, digest = binding["declaration"], binding["sha256"]
    fields = owner_timing_fields(declaration, digest)
    actual_leases = timing.get("primitive_leases_s")
    if (not isinstance(actual_leases, list) or any(value is not None and not _seconds(value) for value in actual_leases)
            or not _stock_fields(timing, fields)):
        raise MeasurementError("Streaming owner timing declaration differs from the applied policy")
    return declaration, digest


def streaming_replay_timing(data: dict) -> str | None:
    """Recognize the real replay mapping independently of the fresh process origin."""
    identity = data["identity"]
    if data.get("schema") == "rhythm-streaming-pcm-capacity.v1":
        timing = identity.get("functional_timing_binding")
        if _stock_fields(timing, _STOCK_CAPACITY) and _clock_origin(timing.get("replay_clock_origin_ns")):
            return STOCK_TIMING
    else:
        timing = data.get("timing_binding")
        declaration, _ = streaming_owner_timing(data)
        if (identity.get("monotonic_provider") == "std.chrono.steady_clock.nanoseconds" and
                data["profile"].get("streaming_timing_kind") == 2 and _stock_fields(timing, _REPLAY_MAPPING) and
                (declaration is not None or _stock_fields(timing, _STOCK_AUTHORITY)) and
                _clock_origin(timing.get("monotonic_origin_ns")) and
                timing["monotonic_origin_ns"] == timing.get("valid_ns_begin")):
            return STOCK_TIMING
    return None


_RECEIVER_KEY = ("prepared_context_generation", "producer_invocation", "analysis_version", "kernel_profile")


def _receiver_identity(data, frame, receipt):
    binding, identity = data["timing_binding"], data["identity"]
    header = (frame.get("outcome") or {}).get("header", {})
    key, projection, dependency = frame["key"], frame["projection"], frame["feature_dependency"]
    if (header.get("key_presence_mask") != 15 or header.get("disposition") not in (1, 2) or
            frame.get("streaming_control") != 0 or
            (projection.get("complete_port_mask"), projection.get("legacy_complete_port_mask")) != (255, 4095)):
        raise MeasurementError("Replay receiver acceptance requires a complete issued cohort")
    unavailable = header["disposition"] == 2
    if (projection.get("available_port_mask") != (0 if unavailable else 255) or
            (unavailable and projection.get("legacy_available_port_mask") != 0)):
        raise MeasurementError("Replay receiver acceptance conflicts with the issued availability")
    expected = {field: header.get(field) for field in _RECEIVER_KEY}
    expected.update(source_epoch=key.get("epoch"), ingress_ticket=dependency.get("ingress_ticket"),
                    provider_epoch=binding["provider_epoch"], mapping_ref=binding["mapping_ref"])
    if (any(not value or receipt.get(field) != value or not exact_count(value, field)
            for field, value in expected.items()) or
            expected["source_epoch"] != identity.get("source_clock_epoch") or
            expected["prepared_context_generation"] != key.get("prepared_context_generation") or
            expected["prepared_context_generation"] != identity.get("prepared_context_generation") or
            expected["producer_invocation"] != key.get("producer_invocation") or expected["kernel_profile"] != "2"):
        raise MeasurementError("Replay receiver acceptance differs from the issued cohort identity")


def validate_replay_receiver_acceptances(data):
    """Check optional recorder receipts without changing owner checkpoint authority."""
    previous_ns = None
    previous_invocation = 0
    previous_frontier = 0
    for frame in data.get("frames", ()):
        publication = frame.get("publication", {})
        if "replay_receiver_acceptance" not in publication:
            continue
        receipt = publication["replay_receiver_acceptance"]
        if (not isinstance(receipt, dict) or data["run"].get("complete") is not True or
                (previous_ns is None and streaming_replay_timing(data) is None)):
            raise MeasurementError("Replay receiver acceptance has no complete bound replay capture")
        _receiver_identity(data, frame, receipt)
        binding = data["timing_binding"]
        observed = exact_count(receipt.get("monotonic_ns"), "receiver acceptance time")
        first = exact_count(publication.get("first_selected_callback_ns"), "first structured callback")
        last = exact_count(publication.get("last_selected_callback_ns"), "last structured callback")
        lower = exact_count(binding["valid_ns_begin"], "receiver clock start")
        upper = exact_count(binding["valid_ns_end"], "receiver clock end")
        invocation = exact_count(receipt["producer_invocation"], "receiver invocation")
        if not (lower <= first <= last <= observed <= upper and invocation > previous_invocation and
                (previous_ns is None or previous_ns <= first)):
            raise MeasurementError("Replay receiver acceptance is outside its callback order or clock binding")
        owner = publication.get("owner_linearization_ns")
        if owner is not None and not lower <= exact_count(owner, "owner clock") <= first:
            raise MeasurementError("Replay receiver acceptance precedes owner publication")
        frontier = exact_count(receipt.get("accepted_source_frontier_end"), "receiver RAW frontier")
        trigger_end = exact_count(frame["feature_dependency"].get("accepted_source_end"), "trigger RAW end")
        callback_frontier = exact_count(publication.get("last_accepted_source_frontier_end"), "callback RAW frontier")
        accepted = exact_count(data["run"].get("accepted_source_samples"), "accepted RAW extent")
        if not 0 < trigger_end <= callback_frontier <= frontier <= accepted:
            raise MeasurementError("Replay receiver acceptance is outside its accepted RAW extent")
        if frontier < previous_frontier:
            raise MeasurementError("Replay receiver acceptance regresses the accepted RAW frontier")
        previous_ns, previous_invocation, previous_frontier = observed, invocation, frontier
