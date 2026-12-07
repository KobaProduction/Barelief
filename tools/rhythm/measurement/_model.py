"""Versioned measurement/reference boundary, with explicit audio-time units."""
from dataclasses import dataclass
import math
from typing import Any


class MeasurementError(ValueError):
    """Invalid or semantically ambiguous external measurement."""


def number(value: Any, name: str, minimum: float | None = None) -> float:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise MeasurementError(f"{name} must be a finite number")
    result = float(value)
    if not math.isfinite(result) or (minimum is not None and result < minimum):
        raise MeasurementError(f"{name} is nonfinite or below {minimum}")
    return result


def identifier(value: Any, name: str) -> str:
    if not isinstance(value, str) or not value.strip():
        raise MeasurementError(f"{name} must be a nonempty string")
    return value


def integer(value: Any, name: str) -> int:
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        raise MeasurementError(f"{name} must be a nonnegative integer")
    return value


def exact_count(value, name):
    if isinstance(value, bool) or not isinstance(value, (str, int)):
        raise MeasurementError(name + " must be an exact nonnegative integer")
    if isinstance(value, str) and (not value or not value.isascii() or not value.isdecimal()):
        raise MeasurementError(name + " must be an exact nonnegative integer")
    result = int(value)
    if result < 0:
        raise MeasurementError(name + " must be nonnegative")
    return result


@dataclass(frozen=True)
class MetricConfig:
    event_tolerance_s: float = .070
    bpm_relative_tolerance: float | None = None
    warmup_s: float = 0.0
    lock_hold_s: float = 1.0
    deadline_us: float = 15000.0
    lock_max_gap_s: float = .1
    tempo_tolerance_bpm: float | None = None

    def __post_init__(self) -> None:
        if self.bpm_relative_tolerance is None and self.tempo_tolerance_bpm is None:
            object.__setattr__(self, "tempo_tolerance_bpm", 2.0)
        if self.bpm_relative_tolerance is not None and self.tempo_tolerance_bpm is not None:
            raise MeasurementError("Specify only one BPM tolerance mode")
        for name, value in vars(self).items():
            if value is not None or name not in ("tempo_tolerance_bpm", "bpm_relative_tolerance"):
                number(value, name, 0)
        if self.bpm_relative_tolerance is not None and self.bpm_relative_tolerance >= .5:
            raise MeasurementError("Relative BPM tolerance must be below .5 to separate octaves")


@dataclass(frozen=True)
class Extent:
    epoch: int
    start_s: float
    end_s: float
    intended_end_s: float


@dataclass(frozen=True)
class Event:
    event_id: str
    t_event_s: float
    t_obs_s: float
    t_available_s: float


@dataclass(frozen=True)
class Observation:
    epoch: int
    sequence: int
    t_obs_s: float
    t_available_s: float
    status: str
    bpm: float | None
    confidence: dict | None
    onsets: tuple[Event, ...] | None
    beats: tuple[Event, ...] | None
    snapshot_extent_s: tuple[float, float] | None


@dataclass(frozen=True)
class Stream:
    family: str
    variant: str
    declared_status: str
    reason: str | None
    tempo_supported: bool
    event_policy: dict[str, str]
    observations: tuple[Observation, ...]


@dataclass(frozen=True)
class Timing:
    epoch: int
    sequence: int
    stage_id: str
    scope: str
    kind: str
    cost_us: float
    family: str | None
    variant: str | None


@dataclass(frozen=True)
class PreparedBuffer:
    buffer_id: str
    bytes: int
    owned: bool
    scope: str
    family: str | None
    variant: str | None


@dataclass(frozen=True)
class Measurement:
    run_id: str
    track_id: str
    input_sha256: str | None
    configuration_id: str
    configuration: dict | None
    profile: dict
    extents: tuple[Extent, ...]
    streams: tuple[Stream, ...]
    timings: tuple[Timing, ...] | None
    prepared_buffers: tuple[PreparedBuffer, ...] | None


@dataclass(frozen=True)
class TempoSegment:
    start_s: float
    end_s: float
    bpm: float


@dataclass(frozen=True)
class ReferenceEpoch:
    epoch: int
    start_s: float
    end_s: float
    onsets_s: tuple[float, ...] | None
    beats_s: tuple[float, ...] | None
    tempo: tuple[TempoSegment, ...] | None
    onsets_extent_s: tuple[float, float] | None
    beats_extent_s: tuple[float, float] | None


@dataclass(frozen=True)
class Reference:
    track_id: str
    provenance: dict
    epochs: tuple[ReferenceEpoch, ...]


def _extent(row: dict) -> Extent:
    result = Extent(integer(row["epoch"], "epoch"), number(row["start_s"], "start_s", 0),
                    number(row["end_s"], "end_s", 0),
                    number(row["intended_end_s"], "intended_end_s", 0))
    if not result.start_s <= result.end_s <= result.intended_end_s:
        raise MeasurementError("Extent must satisfy start <= processed end <= intended end")
    return result


def _events(rows: list | None, frame: dict, extent: Extent) -> tuple[Event, ...] | None:
    if rows is None:
        return None
    events = []
    for row in rows:
        event = Event(identifier(row["event_id"], "event_id"),
                      number(row["t_event_s"], "t_event_s"),
                      number(row.get("t_obs_s", frame["t_obs_s"]), "event.t_obs_s"),
                      number(row.get("t_available_s", frame["t_available_s"]), "event.t_available_s"))
        if not (extent.start_s <= event.t_event_s <= event.t_available_s <= frame["t_available_s"]
                and extent.start_s <= event.t_obs_s <= min(event.t_available_s, frame["t_obs_s"])):
            raise MeasurementError("Event is outside its epoch or available before observation")
        events.append(event)
    if len({e.event_id for e in events}) != len(events):
        raise MeasurementError("Duplicate event_id within one publication")
    return tuple(events)


def _observation(row: dict, extents: dict[int, Extent]) -> Observation:
    epoch, sequence = integer(row["epoch"], "epoch"), integer(row["sequence"], "sequence")
    if epoch not in extents:
        raise MeasurementError(f"Observation has undeclared epoch {epoch}")
    extent = extents[epoch]
    obs, ready = number(row["t_obs_s"], "t_obs_s"), number(row["t_available_s"], "t_available_s")
    if not (extent.start_s <= obs <= ready <= extent.end_s):
        raise MeasurementError("Observation must satisfy epoch start <= observation <= availability <= end")
    publication_ready = row.get("t_publication_available_s")
    if publication_ready is not None:
        publication_ready = number(publication_ready, "t_publication_available_s")
        if not extent.start_s <= publication_ready <= ready or (row.get("published_this_frame") and publication_ready < obs):
            raise MeasurementError("Actual publication availability is outside the observation frontier")
    status = row["status"]
    if status not in ("available", "no_result", "unavailable", "error"):
        raise MeasurementError(f"Unknown observation status {status}")
    if status == "error":
        identifier(row.get("reason"), "error.reason")
    bpm = None if row.get("bpm") is None else number(row["bpm"], "bpm", 0)
    if bpm is not None and (bpm == 0 or status != "available"):
        raise MeasurementError("Only available observations may publish positive BPM")
    confidence = row.get("confidence")
    if confidence is not None:
        number(confidence["value"], "confidence.value")
        identifier(confidence.get("meaning"), "confidence.meaning")
    onsets, beats = _events(row.get("onsets"), row, extent), _events(row.get("beats"), row, extent)
    if status in ("unavailable", "error") and (onsets is not None or beats is not None):
        raise MeasurementError("Unavailable/error output cannot publish an event list")
    snapshot = row.get("snapshot_extent_s")
    if snapshot is not None:
        if len(snapshot) != 2:
            raise MeasurementError("snapshot_extent_s requires start/end")
        snapshot = tuple(number(v, "snapshot_extent_s") for v in snapshot)
        if not extent.start_s <= snapshot[0] <= snapshot[1] <= ready:
            raise MeasurementError("Snapshot extent is outside available epoch")
    return Observation(epoch, sequence, obs, ready, status, bpm, confidence, onsets, beats, snapshot)


def _stream(row: dict, extents: dict[int, Extent]) -> Stream:
    state = row["declared_status"]
    if state not in ("supported", "unsupported", "config_disabled"):
        raise MeasurementError(f"Unknown declared variant status {state}")
    if state != "supported":
        identifier(row.get("reason"), "variant.reason")
        if row.get("frames"):
            raise MeasurementError("Unsupported/config_disabled variant has frames")
    policy = row["event_policy"]
    tempo_supported = row["tempo_supported"]
    if not isinstance(tempo_supported, bool):
        raise MeasurementError("tempo_supported must be boolean")
    if set(policy) != {"onsets", "beats"} or any(
            p not in ("incremental", "latest_snapshot", "unsupported") for p in policy.values()):
        raise MeasurementError("Explicit onsets/beats event policies are required")
    frames = tuple(_observation(f, extents) for f in row.get("frames", []))
    previous = {}
    for f in frames:
        old = previous.get(f.epoch)
        if old and (f.sequence <= old.sequence or f.t_obs_s < old.t_obs_s
                    or f.t_available_s < old.t_available_s):
            raise MeasurementError(f"Frames must be unique and monotone within each epoch: {row['family']}/{row['variant']} "
                                   f"epoch {f.epoch}, sequence {old.sequence} to {f.sequence}, observation {old.t_obs_s} to {f.t_obs_s}, "
                                   f"availability {old.t_available_s} to {f.t_available_s}")
        for kind in ("onsets", "beats"):
            if policy[kind] == "unsupported" and getattr(f, kind) is not None:
                raise MeasurementError(f"Unsupported {kind} published a list")
            if policy[kind] == "latest_snapshot" and getattr(f, kind) is not None:
                if f.snapshot_extent_s is None:
                    raise MeasurementError("Snapshot event list requires snapshot_extent_s")
                if any(not f.snapshot_extent_s[0] <= e.t_event_s <= f.snapshot_extent_s[1]
                       for e in getattr(f, kind)):
                    raise MeasurementError("Snapshot event outside declared snapshot extent")
        if not tempo_supported and f.bpm is not None:
            raise MeasurementError("Tempo-unsupported stream published BPM")
        previous[f.epoch] = f
    return Stream(identifier(row["family"], "family"), identifier(row["variant"], "variant"),
                  state, row.get("reason"), tempo_supported, policy, frames)


def _timing(row: dict, extents: dict[int, Extent], streams: set) -> Timing:
    epoch, sequence = integer(row["epoch"], "epoch"), integer(row["sequence"], "sequence")
    scope, kind = row["scope"], row["kind"]
    family, variant = row.get("family"), row.get("variant")
    stage = identifier(row["stage_id"], "stage_id")
    kernel_sum = kind == "kernel_elapsed_sum" and scope == "graph" and stage == "analysis-frame"
    if epoch not in extents or scope not in ("shared_frontend", "family", "graph") or not (kernel_sum or kind in ("self", "inclusive")):
        raise MeasurementError("Timing has invalid epoch/scope/kind")
    if scope == "family" and (family, variant) not in streams:
        raise MeasurementError("Family timing has undeclared family/variant")
    if scope != "family" and (family is not None or variant is not None):
        raise MeasurementError("Shared/graph timing must not be repeated under a family")
    return Timing(epoch, sequence, stage, scope, kind,
                  number(row["cost_us"], "cost_us", 0), family, variant)


def load_measurement(data: dict) -> Measurement:
    if data.get("schema") != "rhythm-measurements.v1":
        raise MeasurementError("Expected rhythm-measurements.v1")
    input_hash = data.get("input_sha256")
    if input_hash is not None and (not isinstance(input_hash, str) or len(input_hash) != 64
                                   or any(c not in "0123456789abcdef" for c in input_hash)):
        raise MeasurementError("input_sha256 must be a lowercase SHA256 hex digest")
    profile = data["profile"]
    configuration = data.get("configuration")
    if configuration is not None and not isinstance(configuration, dict):
        raise MeasurementError("Optional configuration must contain the actual configuration object")
    identifier(profile["id"], "profile.id")
    for name in ("sample_rate_hz", "fft_size", "hop_samples"):
        if integer(profile[name], name) == 0:
            raise MeasurementError(f"profile.{name} must be positive")
    identifier(profile["window"], "profile.window")
    identifier(profile["resampler"], "profile.resampler")
    extents = tuple(_extent(e) for e in data["processed_extents"])
    by_epoch = {e.epoch: e for e in extents}
    if not extents or len(by_epoch) != len(extents):
        raise MeasurementError("Nonempty unique processed epochs required")
    streams = tuple(_stream(s, by_epoch) for s in data["streams"])
    identities = {(s.family, s.variant) for s in streams}
    if len(identities) != len(streams):
        raise MeasurementError("Duplicate family/variant stream")
    timings = None if data.get("timings") is None else tuple(_timing(t, by_epoch, identities) for t in data["timings"])
    if timings is not None:
        keys = {(t.epoch, t.sequence, t.stage_id, t.kind) for t in timings}
        if len(keys) != len(timings):
            raise MeasurementError("Duplicate timing charge for physical stage/frame")
    buffers = None
    if data.get("prepared_buffers") is not None:
        buffers = tuple(PreparedBuffer(identifier(b["buffer_id"], "buffer_id"), integer(b["bytes"], "bytes"),
                                       b["owned"], b["scope"], b.get("family"), b.get("variant"))
                        for b in data["prepared_buffers"])
        if len({b.buffer_id for b in buffers}) != len(buffers):
            raise MeasurementError("Duplicate prepared buffer ownership identity")
        for b in buffers:
            if not isinstance(b.owned, bool) or b.scope not in ("shared_frontend", "family", "graph"):
                raise MeasurementError("Invalid buffer owned/scope")
            if b.scope == "family" and (b.family, b.variant) not in identities:
                raise MeasurementError("Buffer has undeclared family/variant")
            if b.scope != "family" and (b.family is not None or b.variant is not None):
                raise MeasurementError("Shared buffer cannot be charged to a family")
    return Measurement(identifier(data["run_id"], "run_id"), identifier(data["track_id"], "track_id"), input_hash,
                       identifier(data["configuration_id"], "configuration_id"), configuration, profile, extents,
                       streams, timings, buffers)


def _reference_events(values: list | None, start: float, end: float, end_exclusive: bool = False) -> tuple[float, ...] | None:
    if values is None:
        return None
    result = tuple(number(v, "reference event") for v in values)
    if (list(result) != sorted(set(result)) or any(not start <= v <= end for v in result)
            or (end_exclusive and any(v == end for v in result))):
        raise MeasurementError("Reference events must be sorted, unique and inside epoch")
    return result


def load_reference(data: dict) -> Reference:
    if data.get("schema") != "rhythm-groundtruth.v1":
        raise MeasurementError("Expected rhythm-groundtruth.v1")
    provenance = data["provenance"]
    identifier(provenance["semantics"], "provenance.semantics")
    epochs = []
    for row in data["epochs"]:
        start, end = number(row["start_s"], "start_s", 0), number(row["end_s"], "end_s", 0)
        if end < start:
            raise MeasurementError("Reference end precedes start")
        tempo = None
        if row.get("tempo") is not None:
            tempo = tuple(TempoSegment(number(t["start_s"], "tempo.start_s", start),
                                       number(t["end_s"], "tempo.end_s", start), number(t["bpm"], "tempo.bpm", 0))
                          for t in row["tempo"])
            for i, t in enumerate(tempo):
                if t.bpm == 0 or not start <= t.start_s < t.end_s <= end or (i and t.start_s < tempo[i-1].end_s):
                    raise MeasurementError("Invalid, overlapping or unordered tempo segments")
        spans = {}
        for kind in ("onsets", "beats"):
            span = row.get(kind+"_extent_s")
            if span is not None:
                if not isinstance(span, (list, tuple)) or len(span) != 2:
                    raise MeasurementError("Reference event extent requires start/end")
                span = tuple(number(v, "reference event extent") for v in span)
                if not start <= span[0] <= span[1] <= end:
                    raise MeasurementError("Reference event extent is outside epoch")
            spans[kind] = span
        epochs.append(ReferenceEpoch(integer(row["epoch"], "epoch"), start, end,
                                     _reference_events(row.get("onsets_s"), *(spans["onsets"] or (start, end)), end_exclusive=spans["onsets"] is not None),
                                     _reference_events(row.get("beats_s"), *(spans["beats"] or (start, end)), end_exclusive=spans["beats"] is not None), tempo,
                                     spans["onsets"], spans["beats"]))
    if len({e.epoch for e in epochs}) != len(epochs):
        raise MeasurementError("Duplicate reference epoch")
    return Reference(identifier(data["track_id"], "track_id"), provenance, tuple(epochs))
