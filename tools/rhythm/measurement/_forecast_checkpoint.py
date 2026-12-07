"""Offline forecast assessment at independently declared action deadlines."""

from dataclasses import dataclass
from fractions import Fraction

from ._model import MeasurementError, exact_count, integer, number
from ._streaming_profile import streaming_owner_timing, streaming_replay_timing, validate_replay_receiver_acceptances

_OWNER_BOUNDARY = "OwnerCohortLinearization"
_RECEIVER_BOUNDARY = "ReplayReceiverAcceptance"
_TIMELY = (1, 0, 1, 1)  # disposition, reason, horizon kind, horizon certificate
_LIVE_PUBLIC_INVALIDATED = 2048
_CONTEXT_RETIRED = 64


@dataclass(frozen=True)
class _Forecast:
    target: tuple[float, float]
    previous: tuple[float, float]
    support: tuple[float, float]
    expiry: tuple[float, float]
    nominal: float
    source_frontier: int


@dataclass(frozen=True)
class _Update:
    context: int
    visibility: tuple[float | Fraction, float | Fraction] | None
    reason: str
    forecast: _Forecast | None = None
    version: tuple[int, int, int] | None = None


def _slice(trace, name, port, columns, fields, row=None):
    observed = trace.get(name)
    if observed is None or observed.get("availability") == "unavailable":
        return None
    names = observed.get("columns")
    values = observed.get("values")
    if (observed.get("port") != port or observed.get("row") != row or
            observed.get("availability") != "available" or observed.get("raw_status_code") != 0 or
            not isinstance(names, list) or not isinstance(values, list) or
            len(names) != columns or len(values) != columns or
            any(names[index] != expected for index, expected in fields.items())):
        raise MeasurementError("Unexpected public payload for " + name)
    return values


def _bounds(values, column, mask, presence):
    if mask & presence != presence:
        return None
    lower = number(values[column], "bound lower")
    upper = number(values[column+1], "bound upper")
    if upper < lower:
        raise MeasurementError("Inverted published time bounds")
    return lower, upper


def _mask(value):
    measured = number(value, "published presence mask", 0)
    if not measured.is_integer() or measured >= 2**32:
        raise MeasurementError("Invalid published presence mask")
    return int(measured)


def _state(frame):
    return _slice(frame.get("decision_trace") or {}, "state", 16, 26, {
        0: "mask", 5: "next_beat_s", 14: "publication_lower_s", 15: "publication_upper_s",
        16: "forecast_target_lower_s", 17: "forecast_target_upper_s",
        18: "forecast_previous_tick_lower_s", 19: "forecast_previous_tick_upper_s",
    })


def _visibility(data, frame, state):
    if state is None:
        return None
    bounds = _bounds(state, 14, _mask(state[0]), 3 << 11)
    publication = frame["publication"]
    binding = data["timing_binding"]
    if (bounds is None or publication.get("owner_linearization_ns") is None or
            publication.get("owner_mapping_ref") != binding["mapping_ref"]):
        return None
    owner = exact_count(publication["owner_linearization_ns"], "owner clock")
    first = exact_count(publication["first_selected_callback_ns"], "first cohort callback")
    last = exact_count(publication["last_selected_callback_ns"], "last cohort callback")
    origin = exact_count(binding["monotonic_origin_ns"], "owner clock origin")
    if not origin <= owner <= first <= last <= exact_count(binding["valid_ns_end"], "mapping bound"):
        raise MeasurementError("Owner receipt does not precede its complete delivery")
    mapped_owner = Fraction(owner-origin, 10**9)
    lag = Fraction(number(binding["visibility_lag_bound_s"], "owner visibility lag", 0))
    if not bounds[0] <= mapped_owner <= mapped_owner+lag <= bounds[1]:
        raise MeasurementError("Published visibility excludes the declared owner interval")
    return bounds


def _forecast(frame, state, frontier):
    trace = frame.get("decision_trace") or {}
    diagnostics = _slice(trace, "forecast", 18, 4, {
        0: "forecast_disposition", 1: "forecast_reason",
        2: "forecast_horizon_kind", 3: "forecast_horizon_certificate",
    })
    if state is None or diagnostics is None:
        return "missing_public_forecast", None
    mask = _mask(state[0])
    disposition = tuple(exact_count(value, "forecast diagnostics") for value in diagnostics)
    if disposition != _TIMELY:
        if mask & (1 << 4):
            raise MeasurementError("Non-timely cohort publishes a qualified forecast")
        return ("published_late" if disposition[:2] == (2, 10) else
                "published_unavailable" if disposition[0] == 0 else "published_uncertified"), None
    grid = _slice(trace, "grid_estimate", 12, 21, {
        0: "mask", 1: "status", 8: "support_lower_s", 9: "support_upper_s",
        16: "expiry_lower_s", 17: "expiry_upper_s", 18: "timing_status", 20: "expiry_scope",
    }, row=2)
    if grid is None or not mask & (1 << 4) or (grid[1], grid[18], grid[20]) != (2, 1, 1):
        return "missing_complete_grid_proof", None
    support = _bounds(grid, 8, _mask(grid[0]), 3 << 5)
    expiry = _bounds(grid, 16, _mask(grid[0]), 3 << 13)
    target = _bounds(state, 16, mask, 3 << 13)
    previous = _bounds(state, 18, mask, 3 << 15)
    if None in (target, previous, support, expiry, frontier):
        return "missing_complete_grid_proof", None
    nominal = number(state[5], "qualified next beat")
    if not target[0] <= nominal <= target[1]:
        raise MeasurementError("Qualified nominal forecast is outside its target bounds")
    return "timely", _Forecast(target, previous, support, expiry, nominal,
                               exact_count(frontier, "source frontier at delivery"))


def _frame_update(data, frame, context, epoch):
    key = frame["key"]
    if (exact_count(key["prepared_context_generation"], "frame context") != context or
            exact_count(key["epoch"], "frame epoch") != epoch):
        raise MeasurementError("Checkpoint frame differs from the declared clock/context")
    projection = frame["projection"]
    if (projection.get("complete_port_mask"), projection.get("legacy_complete_port_mask")) != (255, 4095):
        return _Update(context, None, "incomplete_cohort")
    control = integer(frame["streaming_control"], "Streaming control disposition")
    if control:
        # The current capture has no owner visibility tuple for control-only delivery.
        return _Update(context, None, "control_reset")
    header = frame.get("outcome", {}).get("header", {}) if frame.get("outcome") is not None else {}
    if header.get("key_presence_mask") != 15:
        return _Update(context, None, "missing_outcome")
    invocation, analysis, profile = (exact_count(header[field], "outcome " + field)
                                     for field in ("producer_invocation", "analysis_version", "kernel_profile"))
    if (exact_count(header["prepared_context_generation"], "outcome context") != context or
            invocation != exact_count(key["producer_invocation"], "frame invocation") or not analysis or profile != 2):
        return _Update(context, None, "missing_outcome")
    if header["disposition"] != 1:
        return _Update(context, None, "issued_unavailable")
    state = _state(frame)
    when = _visibility(data, frame, state)
    reason, prediction = _forecast(frame, state, frame["publication"].get("first_accepted_source_frontier_end"))
    if prediction and prediction.source_frontier > exact_count(data["run"]["accepted_source_samples"], "accepted samples"):
        raise MeasurementError("Observed callback frontier exceeds the accepted input extent")
    return _Update(context, when, reason, prediction, (invocation, analysis, profile))


def _receiver_proof_reason(prediction, received, lead):
    if received > prediction.expiry[1]:
        return "receiver_grid_expired"
    if prediction.support[1] > received or received > prediction.expiry[0]:
        return "receiver_support_or_expiry_unproved"
    if received >= prediction.target[1]:
        return "receiver_target_passed"
    if not prediction.previous[1] <= received < prediction.target[0]:
        return "receiver_horizon_uncertified"
    if Fraction(prediction.target[1])-received < lead:
        return "receiver_lead_late"
    if Fraction(prediction.target[0])-received < lead:
        return "receiver_lead_uncertified"
    return None


def _receiver_update(data, frame, context, epoch, origin, lead, owner):
    key = frame["key"]
    if (exact_count(key["prepared_context_generation"], "frame context") != context or
            exact_count(key["epoch"], "frame epoch") != epoch):
        raise MeasurementError("Checkpoint frame differs from the declared clock/context")
    receipt = frame["publication"].get("replay_receiver_acceptance")
    if receipt is None:
        return _Update(context, None, "receiver_receipt_unbound")
    # The validated stock clock maps monotonically to source seconds with zero error.
    received = Fraction(exact_count(receipt["monotonic_ns"], "receiver acceptance time")-origin, 10**9)
    when = (received, received)
    version = tuple(exact_count(receipt[field], "receiver " + field)
                    for field in ("producer_invocation", "analysis_version", "kernel_profile"))
    if frame["outcome"]["header"]["disposition"] == 2:
        return _Update(context, when, "receiver_issued_unavailable", version=version)
    state = _state(frame)
    reason, prediction = _forecast(frame, state, receipt["accepted_source_frontier_end"])
    if prediction is None:
        return _Update(context, when, reason, version=version)
    if owner is None or _visibility(data, frame, state) is None:
        return _Update(context, when, "owner_forecast_proof_unbound", version=version)
    reason = _receiver_proof_reason(prediction, received, lead)
    return _Update(context, when, reason or "timely", prediction if reason is None else None, version)


def _validate_delivery_order(frames):
    last_invocation, last_callback, last_owner, last_version = 0, 0, 0, 0
    for frame in frames:
        receipt = frame["publication"]
        if (frame["key"].get("producer_invocation") is None or
                any(receipt.get(field) is None for field in ("first_selected_callback_ns", "last_selected_callback_ns"))):
            return False
        invocation = exact_count(frame["key"]["producer_invocation"], "frame invocation")
        if invocation <= last_invocation:
            raise MeasurementError("Forecast capture is not in complete cohort delivery order")
        last_invocation = invocation
        first = exact_count(receipt["first_selected_callback_ns"], "first cohort callback")
        last = exact_count(receipt["last_selected_callback_ns"], "last cohort callback")
        if not last_callback <= first <= last:
            raise MeasurementError("Complete cohort callback intervals are out of delivery order")
        last_callback = last
        if receipt.get("owner_linearization_ns") is not None:
            owner = exact_count(receipt["owner_linearization_ns"], "owner clock")
            if not last_owner <= owner <= first:
                raise MeasurementError("Complete cohort owner clocks are out of delivery order")
            last_owner = owner
        if frame.get("outcome") is not None:
            version = exact_count(frame["outcome"]["header"]["analysis_version"], "outcome analysis version")
            if version <= last_version:
                raise MeasurementError("Complete cohort analysis versions are repeated or out of order")
            last_version = version
    return True


def _affecting_failure(failure, context):
    header = failure["header"]
    flags = integer(header["flags"], "failure flags")
    disposition = integer(header["disposition"], "failure outcome")
    if exact_count(header["prepared_context_generation"], "failure context") != context:
        return not (flags & _CONTEXT_RETIRED)
    # Only a consistent refusal proves unchanged public state. A partial
    # NoDelivery header without the invalidation flag cannot preserve it.
    return disposition != 4 or bool(flags & _LIVE_PUBLIC_INVALIDATED)


def _held_state(updates, context, cut):
    """Apply ordered complete deliveries with conservative interval comparisons."""
    state = _Update(context, None, "no_visible_publication")
    for update in updates:
        if update.context != context or update.reason == "refused_before_update":
            continue
        if update.visibility is None:
            state = _Update(context, None, "unbounded_visibility")
        elif update.visibility[0] > cut:
            return state
        elif update.visibility[1] > cut:
            state = _Update(context, None, "visibility_straddles_checkpoint")
        else:
            state = update
    # A finite prefix ending before the cut cannot prove continued state.
    return _Update(context, None, "capture_does_not_bracket_checkpoint")


def _at_checkpoint(update, cut, deadline_sample, truth, tolerance):
    prediction = update.forecast
    if prediction is None:
        status = "Unavailable" if update.reason in (
            "published_unavailable", "published_late", "no_delivery_invalidated", "control_reset",
            "receiver_issued_unavailable", "receiver_grid_expired", "receiver_target_passed", "receiver_lead_late",
        ) else "Uncertified"
        return {"status": status, "reason": update.reason}
    if prediction.source_frontier > deadline_sample or prediction.support[1] > cut:
        return {"status": "Uncertified", "reason": "unproved_causal_support"}
    if cut > prediction.expiry[1]:
        return {"status": "Unavailable", "reason": "held_grid_expired"}
    if cut > prediction.expiry[0]:
        return {"status": "Uncertified", "reason": "expiry_straddles_checkpoint"}
    if cut >= prediction.target[1]:
        return {"status": "Unavailable", "reason": "held_target_passed"}
    if not prediction.previous[1] <= cut < prediction.target[0]:
        return {"status": "Uncertified", "reason": "horizon_straddles_checkpoint"}
    target = prediction.target
    if tolerance:
        outside = target[1] <= truth-tolerance or target[0] >= truth+tolerance
        inside = truth-tolerance < target[0] and target[1] < truth+tolerance
    else:
        outside = target[1] < truth or target[0] > truth
        inside = target[0] == truth == target[1]
    return {"status": "Qualified", "reason": None,
            "match": True if inside else False if outside else None,
            "target_bounds_s": list(target),
            "nominal_error_s": float(Fraction(prediction.nominal)-truth),
            "held_age_bounds_s": [float(cut-Fraction(value)) for value in reversed(prediction.support)]}


def _opportunities(contract, epoch, sample_rate):
    boundary = contract.get("consumer_boundary") if isinstance(contract, dict) else None
    fields = {"consumer_boundary", "match_tolerance_samples", "opportunities"}
    if boundary == _RECEIVER_BOUNDARY:
        fields.add("required_lead_samples")
    if boundary not in (_OWNER_BOUNDARY, _RECEIVER_BOUNDARY) or set(contract) != fields or epoch.beats_s is None:
        raise MeasurementError("Forecast checkpoints require a declared consumer boundary, tolerance and independent beat labels")
    tolerance = integer(contract["match_tolerance_samples"], "forecast matching tolerance")
    rows = contract["opportunities"]
    if not isinstance(rows, list) or not rows:
        raise MeasurementError("Expected nonempty ordered forecast opportunities")
    previous = None
    for row in rows:
        if not isinstance(row, dict) or set(row) != {"action_sample", "truth_sample"}:
            raise MeasurementError("Forecast opportunity requires separate exact action and truth samples")
        action, truth = (integer(row[name], "forecast " + name) for name in ("action_sample", "truth_sample"))
        if (not epoch.start_s <= action/sample_rate < truth/sample_rate <= epoch.end_s or
                truth/sample_rate not in epoch.beats_s or
                previous is not None and (truth-previous[1] < 2*tolerance or
                                          truth <= previous[1] or action <= previous[0])):
            raise MeasurementError("Checkpoint must precede its labelled tick in distinct ordered matching cells")
        previous = action, truth
        yield previous


def streaming_checkpoint_quality(data, contract, epoch):
    """Bind the hold at the declared boundary and cut to the latest known cohort."""
    rate = integer(data["profile"]["source_rate_hz"], "source rate")
    if not rate:
        raise MeasurementError("Checkpoint source rate must be positive")
    opportunities = list(_opportunities(contract, epoch, rate))
    boundary = contract["consumer_boundary"]
    receiver = boundary == _RECEIVER_BOUNDARY
    lead = Fraction(integer(contract["required_lead_samples"], "receiver required lead samples"), rate) if receiver else None
    identity = data["identity"]
    context = exact_count(identity.get("prepared_context_generation"), "prepared context")
    owner, _ = streaming_owner_timing(data)
    missing = None
    if (receiver and rate != 48000) or (not receiver and owner is None) or streaming_replay_timing(data) is None:
        missing = "receiver_visibility_unbound" if receiver else "owner_visibility_unbound"
    elif any(_affecting_failure(failure, context) for failure in data["failure_outcomes"]):
        # Failure receipts have no owner clock in this capture; list position is not a timestamp.
        missing = "unbounded_invalidating_outcome"
    elif data["run"].get("complete") is not True:
        missing = "incomplete_capture"
    elif not _validate_delivery_order(data["frames"]):
        missing = "missing_delivery_order"
    updates = []
    if not missing:
        if receiver:
            validate_replay_receiver_acceptances(data)
            origin = exact_count(data["timing_binding"]["monotonic_origin_ns"], "receiver clock origin")
            updates = [_receiver_update(data, frame, context, epoch.epoch, origin, lead, owner) for frame in data["frames"]]
        else:
            updates = [_frame_update(data, frame, context, epoch.epoch) for frame in data["frames"]]
    rows = []
    tolerance = Fraction(contract["match_tolerance_samples"], rate)
    for deadline, truth in opportunities:
        cut = Fraction(deadline, rate)
        update = _Update(context, None, missing) if missing else _held_state(updates, context, cut)
        assessed = _at_checkpoint(update, cut, deadline, Fraction(truth, rate), tolerance)
        if update.version is not None:
            names = ("prepared_context_generation", "producer_invocation", "analysis_version", "kernel_profile")
            assessed["observed_version"] = dict(zip(names, map(str, (context, *update.version))))
        rows.append({"action_sample": deadline, "truth_sample": truth, **assessed})
    return {"consumer_boundary": boundary, "matching": "exact_or_strict_absolute_source_sample_error",
            "causal_frontier": ("accepted_source_frontier_at_replay_receiver" if receiver else "first_selected_callback_upper_bound_for_owner"),
            **({"required_lead_samples": contract["required_lead_samples"]} if receiver else {}),
            "eligible": len(rows),
            "qualified": sum(row["status"] == "Qualified" for row in rows),
            "matched": sum(row.get("match") is True for row in rows),
            "unavailable": sum(row["status"] == "Unavailable" for row in rows),
            "uncertified": sum(row["status"] == "Uncertified" for row in rows),
            "opportunities": rows}
