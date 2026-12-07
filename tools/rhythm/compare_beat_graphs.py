"""Replay Barelief beat graphs on identical, independently labelled PCM."""
from __future__ import annotations

import argparse
from array import array
import csv
import json
import math
from pathlib import Path
import platform
from statistics import median
import subprocess
import sys
import wave

from evaluate_replay import event_metrics, midi_reference, percentile, sha256

RATE = 48000
PACKET = 512
BEAT_TOLERANCE = .070
TEMPO_TOLERANCE = .04
GRAPHS = ("reference-beat", "compact-reference-beat", "matched-mel-beat")
ESSENTIA = {
    "essentia-matched-complex": "complex",
    "essentia-matched-spectrum": "full",
    "essentia-compact-float": "compact-float",
    "essentia-compact-spectrogram": "compact-u8",
    "essentia-compact-aubio-flux": "compact-aubio-flux",
}
MATCHED = {
    "aubio": {
        "aubio-flux-full-magnitude": "full-aubio-flux",
        "aubio-flux-broadband48": "broadband48-aubio-flux",
    },
    "essentia": {
        "essentia-flux-full-magnitude": "full-flux",
        "essentia-flux-broadband48": "broadband48-flux",
    },
}
TONES = (110, 251, 503, 997, 1999, 4001, 6007, 10007)
SCENARIOS = {
    "90bpm": (12, [(0, 90)], 0),
    "120bpm": (12, [(0, 120)], 0),
    "150bpm": (12, [(0, 150)], 0),
    "change": (24, [(0, 90), (12, 150)], 0),
    "packet-loss": (12, [(0, 120)], 750 * PACKET),
    "silence": (12, [], 0),
}


def synthesize(path, seconds, tempi, *, initial_phase_s=.25):
    if not math.isfinite(initial_phase_s) or initial_phase_s < 0:
        raise ValueError("Initial beat phase must be finite and nonnegative")
    pcm = array("h", [0]) * (seconds * RATE)
    labels = []
    for index, (begin, bpm) in enumerate(tempi):
        end = tempi[index + 1][0] if index + 1 < len(tempi) else seconds
        beat = begin + initial_phase_s
        while beat < end:
            sample = round(beat * RATE)
            labels.append(sample / RATE)
            for offset in range(min(2880, len(pcm) - sample)):
                envelope = .085 * math.exp(-offset / 288)
                t = (sample + offset) / RATE
                value = envelope * sum(math.sin(math.tau * (hz * t + .06 * math.sin(t))) for hz in TONES)
                pcm[sample + offset] = round(32767 * value)
            beat += 60 / bpm
    if sys.byteorder != "little":
        pcm.byteswap()
    with wave.open(str(path), "wb") as audio:
        audio.setparams((1, 2, RATE, len(pcm), "NONE", "not compressed"))
        audio.writeframes(pcm.tobytes())
    return labels


def read_csv(directory, name):
    with (directory / (name + ".csv")).open(newline="") as source:
        return [{key: float(value) for key, value in row.items()} for row in csv.DictReader(source)]


def target_bpm(tempi, time):
    return next((bpm for begin, bpm in reversed(tempi) if time >= begin), 0)


def stable_tempo_times(rows, tempi):
    stable = []
    for index, (begin, expected) in enumerate(tempi):
        end = tempi[index + 1][0] if index + 1 < len(tempi) else math.inf
        run = 0
        stable_at = None
        for row in rows:
            if not begin <= row["t_ready"] < end:
                continue
            correct = abs(row["bpm"] / expected - 1) <= TEMPO_TOLERANCE
            run = run + 1 if correct else 0
            if run == 3:
                stable_at = row["t_ready"]
                break
        stable.append(stable_at)
    return stable


def tempo_metrics(rows, tempi):
    accepted = [row["bpm"] for row in rows if row["bpm"] > 0]
    acc1 = acc2 = half = double = 0
    errors = []
    for row in rows:
        expected = target_bpm(tempi, row["t_ready"])
        if not expected:
            continue
        ratio = row["bpm"] / expected
        near = lambda factor: abs(ratio / factor - 1) <= TEMPO_TOLERANCE
        correct = near(1)
        acc1 += correct
        acc2 += any(near(factor) for factor in (1 / 3, .5, 1, 2, 3))
        half += near(.5)
        double += near(2)
        if ratio > 0:
            errors.append(abs(row["bpm"] - expected))
    count = len(rows)
    stable = stable_tempo_times(rows, tempi)
    return {
        "snapshots": count, "accepted_fraction": len(accepted) / count if count else None,
        "median_bpm": median(accepted) if accepted else None,
        "absolute_error_bpm_mean": sum(errors) / len(errors) if errors else None,
        "acc1": acc1 / count if tempi and count else None,
        "acc2": acc2 / count if tempi and count else None,
        "half_tempo_count": half, "double_tempo_count": double, "first_3_correct_s": next((time for time in stable if time is not None), None),
        "first_3_correct_by_segment_s": stable,
        "final_bpm": rows[-1]["bpm"] if rows else None,
    }


def peaks(onsets):
    """Score the continuous onset envelope with one fixed, external peak rule."""
    candidates = [row for before, row, after in zip(onsets, onsets[1:], onsets[2:])
                  if row["onset"] > 0 and before["onset"] < row["onset"] >= after["onset"]]
    selected = []
    for row in candidates:
        if not selected or row["t_center"] - selected[-1]["t_center"] >= .100:
            selected.append(row)
        elif row["onset"] > selected[-1]["onset"]:
            selected[-1] = row
    return [{"time": row["t_center"], "ready": row["t_ready"]} for row in selected]


def validate_blocks(summary, onsets, tempo, beats):
    block = summary["context_frames"]
    expected = []
    filled = 0
    for row in onsets:
        if row["discontinuity"]:
            filled = 0
        filled += 1
        if filled == block:
            expected.append(row["frame"])
            filled = 0
    if [row["frame"] for row in tempo] != expected:
        raise ValueError("Beat snapshots differ from the complete eight-second contexts")
    for beat in beats:
        snapshot = int(beat["snapshot"]) - 1
        if not 0 <= snapshot < len(expected) or not expected[snapshot] - block < beat["frame"] <= expected[snapshot]:
            raise ValueError("Beat time lies outside its corresponding context")


def score(directory, labels, tempi, attacks):
    summary = json.loads((directory / "summary.json").read_text())
    onsets, tempo, beats = (read_csv(directory, name) for name in ("onsets", "tempo", "beats"))
    if summary.get("context_frames"):
        validate_blocks(summary, onsets, tempo, beats)
        if not tempi and (beats or any(row["bpm"] for row in tempo)):
            raise ValueError("Silent Essentia replay emitted a beat or a positive BPM")
    final = tempo[-1] if tempo else None
    grid = []
    coverage = []
    if final:
        end = int(final["frame"])
        capacity = int(summary.get("context_frames") or int(summary["analysis_rate"] * 8) + 1)
        coverage = [max(0, onsets[max(0, end + 1 - capacity)]["t_center"]), onsets[end]["t_center"]]
        grid = [{"time": row["t_center"], "ready": row["t_ready"]}
                for row in beats if row["snapshot"] == final["snapshot"] and row["t_center"] >= 0]
    final_labels = [beat for beat in labels if coverage and coverage[0] <= beat <= coverage[1]]
    boundaries = [row for row in onsets if row["discontinuity"]]
    after_gap = None
    if len(boundaries) > 1:
        # Score both the nominal window and the contiguous data after restart.
        start = boundaries[-1]["t_center"]
        after_gap = event_metrics([row for row in grid if row["time"] >= start],
                                  [{"time": t} for t in final_labels if t >= start], BEAT_TOLERANCE)
    first = {}
    for row in beats:
        if row["t_center"] >= 0:
            first.setdefault(row["frame"], {"time": row["t_center"], "ready": row["t_ready"]})
    first_events = event_metrics(list(first.values()), [{"time": t} for t in labels], BEAT_TOLERANCE)
    return {
        "tempo": tempo_metrics(tempo, tempi),
        "final_grid_coverage_s": coverage,
        "final_grid": event_metrics(grid, [{"time": t} for t in final_labels], BEAT_TOLERANCE),
        "final_grid_after_last_gap": after_gap,
        "all_distinct_grid_estimates": first_events,
        "first_grid_event_s": min((event["ready"] for event in first.values()), default=None),
        "onset_peaks": event_metrics(peaks(onsets), attacks, BEAT_TOLERANCE),
        "nonzero_onset_fraction": sum(row["onset"] > 0 for row in onsets) / len(onsets) if onsets else None,
        "onset_ready_minus_center_p95_s": percentile([row["t_ready"] - row["t_center"] for row in onsets], .95),
        "observed_discontinuities": [row["t_ready"] for row in boundaries],
        "runtime": summary,
    }


def synthetic_cases(output):
    for name, (seconds, tempi, drop) in SCENARIOS.items():
        path = output / (name + ".wav")
        labels = synthesize(path, seconds, tempi)
        yield name, path, drop, labels, tempi, [{"time": t} for t in labels], {"dataset": "synthetic"}


def gmd_cases(roots, splits):
    seen = set()
    for root in roots:
        samples = root / "groove" if (root / "groove").is_dir() else root
        with (root / "info.csv").open(newline="", encoding="utf-8") as metadata:
            for row in csv.DictReader(metadata):
                if row["split"] not in splits or row["beat_type"] != "beat" or row["time_signature"] != "4-4":
                    continue
                audio = samples / row["audio_filename"]
                midi = samples / row["midi_filename"]
                if not audio.is_file() or not midi.is_file() or row["id"] in seen:
                    continue
                _, attacks, tempo_map = midi_reference(midi)
                (tempo,) = tempo_map
                if tempo["time"] != 0 or abs(tempo["bpm"] - float(row["bpm"])) > .01:
                    raise ValueError(f"Expected constant MIDI tempo from time zero: {midi}")
                period = 60 / tempo["bpm"]
                beats = [i * period for i in range(math.ceil(float(row["duration"]) / period))]
                name = "gmd-" + row["id"].replace("/", "-")
                seen.add(row["id"])
                evidence = {"dataset": "Groove MIDI Dataset 1.0.0, Google LLC, CC BY 4.0",
                            "source": "https://magenta.tensorflow.org/datasets/groove",
                            "metadata": row, "midi_sha256": sha256(midi)}
                yield name, audio, 0, beats, [(0, tempo["bpm"])], attacks, evidence
    if roots and not seen:
        raise ValueError("No local GMD WAV/MIDI pairs with 4/4 metre in the selected splits")


def replay_case(args, case):
    name, path, drop, labels, tempi, attacks, evidence = case
    fixture = {"tempo_labels": tempi, "beat_labels_s": labels, "graphs": {}, "source": evidence}
    legacy = [(graph, [str(args.replay.resolve()), "--graph", graph]) for graph in GRAPHS] if args.replay else []
    spectrum_modes = MATCHED[args.matched] if args.matched else ESSENTIA
    essentia = [(graph, [str(args.essentia.resolve()), "--spectrum-beat", mode])
                for graph, mode in spectrum_modes.items()] if args.essentia else []
    spectrum_intervals = None
    for graph, command in legacy + essentia:
        directory = args.out / name / graph
        out_flag = "--output" if graph in spectrum_modes else "--out"
        subprocess.run(command + ["--input", str(path), out_flag, str(directory),
                                  "--drop-sample", str(drop)], check=True)
        if graph in spectrum_modes:
            fields = ("t_center", "t_ready", "sample_begin", "sample_count", "discontinuity")
            intervals = [tuple(row[field] for field in fields) for row in read_csv(directory, "onsets")]
            if spectrum_intervals is not None and intervals != spectrum_intervals:
                raise ValueError("Spectrum comparison changed the STFT frame intervals")
            spectrum_intervals = intervals
        fixture["graphs"][graph] = score(directory, labels, tempi, attacks)
    return name, fixture


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--replay", type=Path, help="Built rhythm_replay executable")
    parser.add_argument("--essentia", type=Path, help="Built rhythm_reference_runner executable")
    parser.add_argument("--out", required=True, type=Path, help="New experiment directory")
    parser.add_argument("--gmd", type=Path, action="append", default=[], help="Local GMD root with info.csv and WAV/MIDI pairs")
    parser.add_argument("--gmd-split", action="append", choices=("train", "validation", "test"),
                        help="Include a GMD split (repeatable, defaults to test)")
    parser.add_argument("--matched", choices=MATCHED,
                        help="Compare full and 48-band magnitudes with one fixed Flux detector and Degara")
    args = parser.parse_args()
    if args.matched and (not args.essentia or args.replay):
        parser.error("--matched requires --essentia and runs only the matched pair")
    if not (args.replay or args.essentia):
        parser.error("Provide --replay or --essentia")
    args.out.mkdir(parents=True)
    results = {"pc": platform.platform(), "synthetic_pcm_rate": RATE, "packet_samples": PACKET,
               "scenarios": dict(replay_case(args, case) for case in synthetic_cases(args.out)),
               "gmd": dict(replay_case(args, case) for case in gmd_cases(args.gmd, args.gmd_split or ("test",)))}
    (args.out / "comparison.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
