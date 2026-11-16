"""Explicit GMD MIDI-clock reference adapter; never derives phase from notes."""
from bisect import bisect_right
from dataclasses import dataclass
from fractions import Fraction
import math
from pathlib import Path

from measurement import MeasurementError


@dataclass(frozen=True)
class ClockReference:
    beats_s: list[float]
    tempo: list[dict]
    start_s: float
    end_s: float
    provenance: dict


class ClockReferenceUnavailable(MeasurementError):
    """The declared clock origin/unit cannot be established for this MIDI."""


def _policy(policy: dict) -> tuple[str, float, float]:
    if policy.get("kind") != "gmd_midi_clock_grid.v1" or policy.get("phase_origin") != "midi_tick_zero":
        raise ClockReferenceUnavailable("GMD clock grid requires explicit MIDI tick-zero phase origin")
    unit = policy.get("beat_unit")
    if unit not in ("quarter_note", "metronome_click"):
        raise ClockReferenceUnavailable("GMD clock grid requires quarter_note or metronome_click unit")
    offset, tolerance = policy.get("midi_tick0_audio_s"), policy.get("alignment_tolerance_s")
    for name, value in (("midi_tick0_audio_s", offset), ("alignment_tolerance_s", tolerance)):
        if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value) or value < 0:
            raise ClockReferenceUnavailable(f"GMD clock grid requires explicit finite nonnegative {name}")
    if policy.get("alignment_basis") != "publisher_aligned_midi_audio":
        raise ClockReferenceUnavailable("GMD clock grid requires a declared publisher alignment assumption")
    if tolerance < .002:
        raise ClockReferenceUnavailable("Declared tolerance cannot claim tighter alignment than the publisher's 2 ms bound")
    if not isinstance(policy.get("review_basis"), str) or not policy["review_basis"].strip():
        raise ClockReferenceUnavailable("GMD clock grid requires explicit review_basis")
    return unit, float(offset), float(tolerance)


def _metadata(path: Path) -> tuple[int, int, dict, dict]:
    import mido  # existing optional MIDI evaluator environment

    midi = mido.MidiFile(path)
    if midi.type == 2 or midi.ticks_per_beat <= 0:
        raise ClockReferenceUnavailable("GMD clock grid requires synchronous PPQ MIDI")
    tick, tempi, signatures = 0, {}, {}
    for message in mido.merge_tracks(midi.tracks):
        if not isinstance(message.time, int) or message.time < 0:
            raise ClockReferenceUnavailable("MIDI delta ticks must be nonnegative integers")
        tick += message.time
        if message.type == "set_tempo":
            if message.tempo <= 0 or (tick in tempi and tempi[tick] != message.tempo):
                raise ClockReferenceUnavailable("Conflicting or nonpositive MIDI tempo")
            tempi[tick] = message.tempo
        elif message.type == "time_signature":
            signature = (message.numerator, message.denominator, message.clocks_per_click,
                         message.notated_32nd_notes_per_beat)
            if (signature[0] <= 0 or signature[1] <= 0 or signature[1] & (signature[1]-1)
                    or signature[2] <= 0 or signature[3] != 8
                    or (tick in signatures and signatures[tick] != signature)):
                raise ClockReferenceUnavailable("Conflicting or unsupported MIDI time-signature/click metadata")
            signatures[tick] = signature
    if 0 not in tempi or 0 not in signatures:
        raise ClockReferenceUnavailable("Explicit tempo and time-signature/click metadata at MIDI tick zero required")
    return midi.ticks_per_beat, tick, tempi, signatures


def read_clock_reference(path: Path, duration_s: float, policy: dict, metadata: dict) -> ClockReference:
    unit, offset, tolerance = _policy(policy)
    ppq, end_tick, tempi, signatures = _metadata(path)
    quarter_bpm = 60000000/tempi[0]
    if metadata.get("bpm") is not None:
        expected = float(metadata["bpm"])
        if not math.isfinite(expected) or abs(quarter_bpm-expected) > .01:
            raise ClockReferenceUnavailable("GMD metadata BPM disagrees with tick-zero MIDI quarter-note tempo")
    numerator, denominator, _, _ = signatures[0]
    if metadata.get("time_signature") is not None:
        if metadata["time_signature"] != f"{numerator}-{denominator}":
            raise ClockReferenceUnavailable("GMD metadata time signature disagrees with MIDI tick zero")
    tempo_ticks, signature_ticks = sorted(tempi), sorted(signatures)
    seconds = {0: 0.0}
    for previous, tick in zip(tempo_ticks, tempo_ticks[1:]):
        seconds[tick] = seconds[previous] + (tick-previous)*tempi[previous]/(ppq*1000000)

    def audio_time(tick: int | Fraction) -> float:
        index = tempo_ticks[bisect_right(tempo_ticks, tick)-1]
        return offset + seconds[index] + float(tick-index)*tempi[index]/(ppq*1000000)

    start_s, end_s = offset, min(duration_s, audio_time(end_tick))
    if not math.isfinite(duration_s) or end_s <= start_s:
        raise ClockReferenceUnavailable("No positive intersection of MIDI timeline and decoded audio")
    beats = []
    for index, begin_tick in enumerate(signature_ticks):
        stop_tick = signature_ticks[index+1] if index+1 < len(signature_ticks) else end_tick
        click = signatures[begin_tick][2] if unit == "metronome_click" else 24
        step = Fraction(ppq*click, 24)
        if index:
            previous_tick = signature_ticks[index-1]
            previous_click = signatures[previous_tick][2] if unit == "metronome_click" else 24
            if Fraction(begin_tick-previous_tick, 1) % Fraction(ppq*previous_click, 24):
                raise ClockReferenceUnavailable("Time-signature/click change is off the preceding click grid; phase ambiguous")
        tick = Fraction(begin_tick, 1)
        while tick < stop_tick:
            time_s = audio_time(tick)
            if time_s >= end_s:
                break
            beats.append(time_s)
            if len(beats) > 2000000:
                raise ClockReferenceUnavailable("Clock-grid reference exceeds offline event bound")
            tick += step
    boundaries = sorted(set(tempo_ticks) | set(signature_ticks) | {end_tick})
    segments = []
    for tick, stop_tick in zip(boundaries, boundaries[1:]):
        begin, end = audio_time(tick), min(end_s, audio_time(stop_tick))
        if begin >= end:
            continue
        tempo_tick = tempo_ticks[bisect_right(tempo_ticks, tick)-1]
        signature_tick = signature_ticks[bisect_right(signature_ticks, tick)-1]
        click = signatures[signature_tick][2] if unit == "metronome_click" else 24
        segments.append({"start_s": begin, "end_s": end, "bpm": 60000000/tempi[tempo_tick]*24/click})
    provenance = {
        "kind": "gmd_midi_clock_grid.v1", "perceptual_annotation": False,
        "policy": policy, "ppq": ppq, "midi_end_tick": end_tick,
        "valid_span_s": [start_s, end_s], "end_exclusive": True,
        "alignment": {"basis": "publisher_aligned_midi_audio", "tolerance_s": tolerance,
                      "verification": "declared publisher assumption; waveform alignment not remeasured",
                      "source": "https://magenta.tensorflow.org/datasets/groove"},
        "phase": "MIDI tick zero is declared click phase; never inferred from first note or note density",
        "beat_unit": unit, "tempo_unit": unit+"_per_minute",
        "tempo_map": [{"tick": t, "audio_s": audio_time(t), "microseconds_per_quarter": tempi[t]} for t in tempo_ticks],
        "time_signature_map": [{"tick": t, "audio_s": audio_time(t), "numerator": signatures[t][0],
                                "denominator": signatures[t][1], "clocks_per_click": signatures[t][2],
                                "notated_32nd_notes_per_quarter": signatures[t][3]} for t in signature_ticks],
        "limitations": "Clock/tactus agreement only, including silent grid positions; no perceived beat/downbeat claim",
    }
    return ClockReference(beats, segments, start_s, end_s, provenance)
