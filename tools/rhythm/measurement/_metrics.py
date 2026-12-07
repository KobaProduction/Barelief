"""Pure evaluation of exported measurements, independent of any CLI/executor."""
from collections import defaultdict
from dataclasses import asdict
import hashlib
import json
from statistics import mean

from evaluate_replay import optimal_matches, percentile
from ._model import (
    Event, Extent, Measurement, MeasurementError, MetricConfig, Reference,
    ReferenceEpoch, Stream, TempoSegment,
)


def distribution(values: list[float], deadline: float | None = None) -> dict:
    result = {"status": "available" if values else "unavailable", "count": len(values),
              "p50": percentile(values, .50), "p95": percentile(values, .95),
              "p99": percentile(values, .99), "max": max(values) if values else None}
    if deadline is not None:
        result.update({"threshold": deadline, "above_threshold": sum(v > deadline for v in values)})
    return result


def _identity(value: object) -> str:
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":"),
                                     ensure_ascii=False, allow_nan=False).encode("utf-8")).hexdigest()


def _selected_events(stream: Stream, epoch: int, kind: str, extent: Extent) -> tuple[list[Event] | None, tuple]:
    frames = [f for f in stream.observations if f.epoch == epoch and getattr(f, kind) is not None]
    if not frames or stream.event_policy[kind] == "unsupported":
        return None, (extent.start_s, extent.end_s)
    if stream.event_policy[kind] == "latest_snapshot":
        last = frames[-1]
        return list(getattr(last, kind)), last.snapshot_extent_s
    events = {}
    for frame in frames:
        for event in getattr(frame, kind):
            previous = events.get(event.event_id)
            if previous and event.t_event_s != previous.t_event_s:
                raise MeasurementError(f"Incremental event {event.event_id} changed time within epoch {epoch}")
            if previous is None:
                events[event.event_id] = event  # retain actual first availability
    return list(events.values()), (extent.start_s, extent.end_s)


def _event_epoch(stream: Stream, extent: Extent, reference: ReferenceEpoch | None,
                 kind: str, config: MetricConfig) -> dict:
    predicted, span = _selected_events(stream, extent.epoch, kind, extent)
    labels = None if reference is None else getattr(reference, kind + "_s")
    start, end = max(span[0], extent.start_s + config.warmup_s), span[1]
    end_inclusive = True
    if reference:
        start, end = max(start, reference.start_s), min(end, reference.end_s)
        reference_span = getattr(reference, kind+"_extent_s")
        if reference_span is not None:
            start, end = max(start, reference_span[0]), min(end, reference_span[1])
            end_inclusive = end < reference_span[1]
    if predicted is None or labels is None or end < start or (end == start and not end_inclusive):
        return {"epoch": extent.epoch, "status": "unavailable", "reason": "missing predictions, reference, or scored extent"}
    def within(value: float) -> bool:
        return start <= value and (value <= end if end_inclusive else value < end)

    predicted = sorted((e for e in predicted if within(e.t_event_s)), key=lambda e: e.t_event_s)
    labels = [t for t in labels if within(t)]
    pairs = optimal_matches([e.t_event_s for e in predicted], labels, config.event_tolerance_s)
    matched = len(pairs)
    return {"epoch": extent.epoch, "status": "available", "scored_extent_s": [start, end],
            "scored_end_inclusive": end_inclusive,
            "tolerance_s": config.event_tolerance_s, "predicted": len(predicted), "reference": len(labels),
            "matches": matched, "precision": matched / len(predicted) if predicted else None,
            "recall": matched / len(labels) if labels else None,
            "f1": 2 * matched / (len(predicted) + len(labels)) if predicted or labels else None,
            "timing_error_s": distribution([abs(predicted[i].t_event_s-labels[j]) for i, j in pairs]),
            "availability_vs_reference_s": distribution([predicted[i].t_available_s-labels[j] for i, j in pairs]),
            "availability_vs_event_s": distribution([e.t_available_s-e.t_event_s for e in predicted]),
            "observation_vs_event_s": distribution([e.t_obs_s-e.t_event_s for e in predicted])}


def _event_metrics(stream: Stream, extents: tuple, references: dict, kind: str, config: MetricConfig) -> dict:
    epochs = [_event_epoch(stream, e, references.get(e.epoch), kind, config) for e in extents]
    available = [e for e in epochs if e["status"] == "available"]
    if not available:
        return {"status": "unavailable", "epochs": epochs, "f1": None}
    matched, predicted, reference = (sum(e[k] for e in available) for k in ("matches", "predicted", "reference"))
    return {"status": "available", "epochs": epochs, "matches": matched,
            "predicted": predicted, "reference": reference,
            "precision": matched / predicted if predicted else None,
            "recall": matched / reference if reference else None,
            "f1": 2*matched / (predicted+reference) if predicted+reference else None}


def _within(bpm: float, reference: float, tolerance: float) -> bool:
    return abs(bpm-reference) <= tolerance*reference + 1e-12


def _tempo_within(bpm: float, reference: float, config: MetricConfig) -> bool:
    if config.tempo_tolerance_bpm is not None:
        return abs(bpm-reference) <= config.tempo_tolerance_bpm
    return _within(bpm, reference, config.bpm_relative_tolerance)


def _lock(stream: Stream, extent: Extent, segment: TempoSegment, config: MetricConfig) -> dict:
    frames = [f for f in stream.observations if f.epoch == extent.epoch
              and segment.start_s <= f.t_obs_s < min(segment.end_s, extent.end_s + 1e-12)]
    first, previous = None, None
    for f in frames:
        if previous is not None and (f.sequence != previous.sequence+1
                                     or f.t_obs_s-previous.t_obs_s > config.lock_max_gap_s+1e-12):
            first = None
        previous = f
        correct = f.bpm is not None and _tempo_within(f.bpm, segment.bpm, config)
        if not correct:
            first = None
            continue
        if first is None:
            first = f
        if f.t_obs_s-first.t_obs_s >= config.lock_hold_s - 1e-12:
            return {"status": "available", "segment_start_s": segment.start_s,
                    "first_correct_observation_delay_s": first.t_obs_s-segment.start_s,
                    "confirmed_observation_delay_s": f.t_obs_s-segment.start_s,
                    "confirmed_availability_delay_s": f.t_available_s-segment.start_s}
    return {"status": "unavailable", "segment_start_s": segment.start_s,
            "reason": "no sustained strict-tempo answer within processed segment"}


def _tempo_metrics(stream: Stream, extents: tuple, references: dict, config: MetricConfig) -> dict:
    eligible = answered = strict = octave = half = double = 0
    errors, availability, locks = [], [], []
    if not stream.tempo_supported:
        return {"status": "unavailable", "reason": "tempo unsupported by declared stream", "answer_coverage": None,
                "strict_accuracy": None, "octave_tolerant_accuracy": None}
    for extent in extents:
        reference = references.get(extent.epoch)
        if reference is None or reference.tempo is None:
            continue
        segments = reference.tempo
        for index, segment in enumerate(segments):
            locks.append({"epoch": extent.epoch, "kind": "startup" if index == 0 else "relock",
                          **_lock(stream, extent, segment, config)})
        for f in stream.observations:
            if f.epoch != extent.epoch or f.t_obs_s < extent.start_s + config.warmup_s:
                continue
            target = next((t.bpm for t in segments if t.start_s <= f.t_obs_s < t.end_s), None)
            if target is None:
                continue
            eligible += 1
            if f.bpm is None:
                continue
            answered += 1
            correct = _tempo_within(f.bpm, target, config)
            half_correct = not correct and _tempo_within(f.bpm, target*.5, config)
            double_correct = not correct and _tempo_within(f.bpm, target*2, config)
            strict += correct
            half += half_correct
            double += double_correct
            octave += correct or half_correct or double_correct
            errors.append(abs(f.bpm-target))
            availability.append(f.t_available_s-f.t_obs_s)
    return {"status": "available" if eligible else "unavailable", "eligible_frames": eligible,
            "answered_frames": answered, "answer_coverage": answered/eligible if eligible else None,
            "strict_accuracy": strict/answered if answered else None,
            "octave_tolerant_accuracy": octave/answered if answered else None,
            "half_errors": half, "double_errors": double,
            "strict_correct_frames": strict, "bpm_absolute_error": distribution(errors),
            "availability_vs_observation_s": distribution(availability),
            "lock_hold_s": config.lock_hold_s, "lock_max_gap_s": config.lock_max_gap_s, "startup_relock": locks}


def _profiling(measurement: Measurement, config: MetricConfig) -> dict:
    stages, self_frames = defaultdict(list), defaultdict(float)
    for t in measurement.timings or ():
        key = (t.scope, t.family, t.variant, t.stage_id, t.kind)
        stages[key].append(t.cost_us)
        if t.kind == "self":
            self_frames[t.epoch, t.sequence] += t.cost_us
    stage_rows = [{"scope": k[0], "family": k[1], "variant": k[2], "stage_id": k[3], "kind": k[4],
                   "cost_us": distribution(v, config.deadline_us)} for k, v in sorted(stages.items(), key=str)]
    buffers = measurement.prepared_buffers
    owned = [b for b in buffers or () if b.owned]
    return {"timing_status": "available" if measurement.timings else "unavailable", "stages": stage_rows,
            "recorded_self_cost_per_frame_us": distribution(list(self_frames.values()), config.deadline_us),
            "self_cost_coverage": "recorded stages only; no unreported stage cost inferred",
            "memory": {"status": "available" if buffers is not None else "unavailable",
                       "owned_prepared_bytes": sum(b.bytes for b in owned) if buffers is not None else None,
                       "borrowed_views_excluded": sum(not b.owned for b in buffers or ()),
                       "owned_by_scope": {scope: sum(b.bytes for b in owned if b.scope == scope)
                                          for scope in ("shared_frontend", "family", "graph")},
                       "buffers": [asdict(b) for b in buffers or ()]}}


def evaluate_measurement(measurement: Measurement, reference: Reference, config: MetricConfig = MetricConfig()) -> dict:
    if measurement.track_id != reference.track_id:
        raise MeasurementError("Measurement/reference track_id mismatch")
    if reference.provenance.get("audio_sha256") is not None:
        if measurement.input_sha256 != reference.provenance["audio_sha256"]:
            raise MeasurementError("Measurement/reference audio SHA256 mismatch or missing measured input hash")
    references = {e.epoch: e for e in reference.epochs}
    streams = []
    for s in measurement.streams:
        streams.append({"family": s.family, "variant": s.variant, "declared_status": s.declared_status,
                        "reason": s.reason, "observed_frames": len(s.observations),
                        "status_counts": {state: sum(f.status == state for f in s.observations)
                                          for state in ("available", "no_result", "unavailable", "error")},
                        "tempo": _tempo_metrics(s, measurement.extents, references, config),
                        "onsets": _event_metrics(s, measurement.extents, references, "onsets", config),
                        "beats": _event_metrics(s, measurement.extents, references, "beats", config)})
    contracts = [{"family": s.family, "variant": s.variant, "declared_status": s.declared_status,
                  "tempo_supported": s.tempo_supported, "event_policy": s.event_policy}
                 for s in sorted(measurement.streams, key=lambda s: (s.family, s.variant))]
    semantics = reference.provenance.get("reference_semantics", {"semantics": reference.provenance["semantics"]})
    return {"schema": "rhythm-evaluation.v2", "run_id": measurement.run_id, "track_id": measurement.track_id,
            "input_sha256": measurement.input_sha256,
            "configuration_id": measurement.configuration_id, "configuration": measurement.configuration,
            "stream_contracts": contracts, "profile": measurement.profile,
            "reference_identity": _identity(asdict(reference)), "reference_semantics": semantics,
            "reference_partition": {name: reference.provenance[name] for name in ("dataset_split", "use")
                                    if name in reference.provenance},
            "protocol": {key: value for key, value in asdict(config).items() if value is not None},
            "reference_provenance": reference.provenance,
            "processed_extents": [{**asdict(e), "complete": e.end_s == e.intended_end_s,
                                   "coverage": (e.end_s-e.start_s)/(e.intended_end_s-e.start_s)
                                   if e.intended_end_s > e.start_s else None} for e in measurement.extents],
            "streams": streams, "profiling": _profiling(measurement, config)}


def summarize_tracks(reports: list[dict]) -> dict:
    """Average repeated runs within track, then macro-average independent tracks."""
    groups = defaultdict(lambda: defaultdict(list))
    seen = set()
    profiles, configurations, inputs = {}, {}, {}
    protocol_identity = None
    for report in reports:
        profile_identity = _identity(report["profile"])
        profile_id = report["profile"]["id"]
        if profile_id in profiles and profiles[profile_id] != profile_identity:
            raise MeasurementError(f"Profile identity collision: {profile_id} has different geometry/window/resampler/metadata")
        profiles[profile_id] = profile_identity
        configuration_identity = _identity({"profile": report["profile"], "configuration": report["configuration"],
                                             "stream_contracts": report["stream_contracts"]})
        configuration_id = report["configuration_id"]
        if configuration_id in configurations and configurations[configuration_id] != configuration_identity:
            raise MeasurementError(f"Configuration identity collision: {configuration_id} has different declared execution semantics")
        configurations[configuration_id] = configuration_identity
        protocol = _identity(report["protocol"])
        if protocol_identity is not None and protocol != protocol_identity:
            raise MeasurementError("Metric protocol identity collision: cannot aggregate different scoring protocols")
        protocol_identity = protocol
        input_identity = report["input_sha256"], report["reference_identity"]
        track_id = report["track_id"]
        if track_id in inputs and inputs[track_id] != input_identity:
            raise MeasurementError(f"Track input/reference identity collision: {track_id}")
        inputs[track_id] = input_identity
        run_key = report["track_id"], report["run_id"]
        if run_key in seen:
            raise MeasurementError(f"Repeated report for track/run {run_key}")
        seen.add(run_key)
        for stream in report["streams"]:
            key = (report["configuration_id"], report["profile"]["id"], stream["family"], stream["variant"],
                   json.dumps(report["reference_semantics"], sort_keys=True, separators=(",", ":")),
                   json.dumps(report["reference_partition"], sort_keys=True, separators=(",", ":")))
            groups[key][report["track_id"]].append(stream)
    summaries = []
    for key, tracks in sorted(groups.items()):
        rows = []
        for track, runs in sorted(tracks.items()):
            metrics = {}
            for owner, name in (("tempo", "strict_accuracy"), ("tempo", "octave_tolerant_accuracy"),
                                ("tempo", "answer_coverage"), ("onsets", "f1"), ("beats", "f1")):
                values = [r[owner][name] for r in runs if r[owner].get(name) is not None]
                metrics[owner+"."+name] = mean(values) if values else None
            rows.append({"track_id": track, "runs": len(runs), "metrics": metrics})
        macro = {}
        for name in rows[0]["metrics"]:
            values = [r["metrics"][name] for r in rows if r["metrics"][name] is not None]
            macro[name] = {"mean": mean(values) if values else None, "available_tracks": len(values)}
        summaries.append({"configuration_id": key[0], "profile_id": key[1], "family": key[2], "variant": key[3],
                          "reference_semantics": json.loads(key[4]), "profile_identity": profiles[key[1]],
                          "reference_partition": json.loads(key[5]),
                          "configuration_identity": configurations[key[0]], "protocol_identity": protocol_identity,
                          "tracks": rows, "track_count": len(rows), "macro": macro})
    return {"schema": "rhythm-track-summary.v1", "aggregation": "run mean within track, then track macro mean",
            "groups": summaries}
