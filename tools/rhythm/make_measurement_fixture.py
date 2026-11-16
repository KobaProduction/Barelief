"""Generate eight changing tones and fabricated exports for metric self-checks.

This is a serialization/evaluator fixture, never recognition-quality evidence.
The existing eight-tone synthesizer is reused without playback.
"""
from array import array
import argparse
from pathlib import Path
import sys
import wave

from compare_beat_graphs import RATE, synthesize
from evaluate_corpus import write_json
from evaluate_replay import sha256


def make_fixture(directory: Path) -> tuple[dict, dict]:
    directory.mkdir(parents=True, exist_ok=False)
    audio_path = directory / "eight-tones.wav"
    events = synthesize(audio_path, 12, [(0, 120), (4, 90)])
    with wave.open(str(audio_path), "rb") as source:
        params, pcm = source.getparams(), array("h", source.readframes(source.getnframes()))
    # Exact-zero interval tests a successful silent region, no rendered music.
    pcm[6*RATE:7*RATE] = array("h", [0]) * RATE
    with wave.open(str(audio_path), "wb") as destination:
        destination.setparams(params)
        destination.writeframes(pcm.tobytes())
    events = [t for t in events if not 6 <= t < 7]
    epochs = [{"epoch": epoch, "start_s": begin, "end_s": end,
               "onsets_s": [t for t in events if begin <= t < end],
               "beats_s": [t for t in events if begin <= t < end],
               "tempo": [{"start_s": max(begin, start), "end_s": min(end, stop), "bpm": bpm}
                         for start, stop, bpm in ((0, 4, 120), (4, 12, 90))
                         if max(begin, start) < min(end, stop)]}
              for epoch, begin, end in ((0, 0, 8), (1, 8, 12))]
    reference = {"schema": "rhythm-groundtruth.v1", "track_id": "fixture:eight-tones",
                 "provenance": {"semantics": "controlled synthetic attacks; artificial metric beats, no musical-beat claim",
                                "audio_sha256": sha256(audio_path), "silence_s": [6, 7],
                                "discontinuities_s": [8], "eof_s": 12}, "epochs": epochs}
    frames = []
    for epoch in epochs:
        pending = iter(epoch["onsets_s"])
        next_event = next(pending, None)
        for sequence in range(round((epoch["end_s"]-epoch["start_s"])*60)):
            obs = epoch["start_s"] + (sequence+1)/60
            ready = min(epoch["end_s"], obs+.01)
            published = []
            while next_event is not None and next_event <= obs:
                published.append({"event_id": f"attack-{next_event:.9f}", "t_event_s": next_event})
                next_event = next(pending, None)
            frames.append({"epoch": epoch["epoch"], "sequence": sequence, "t_obs_s": obs,
                           "t_available_s": ready, "status": "available", "bpm": 120 if obs < 4 else 90,
                           "confidence": {"value": 7, "meaning": "arbitrary fixture score; unnormalized"},
                           "onsets": published, "beats": published})
    measurement = {"schema": "rhythm-measurements.v1", "run_id": "fixture-run", "track_id": reference["track_id"],
                   "input_sha256": sha256(audio_path),
                   "configuration_id": "fabricated-metric-fixture-v1",
                   "origin": "fabricated export only; no DSP/recognition/performance claim",
                   "profile": {"id": "declared-shape-fixture", "sample_rate_hz": 36000,
                               "fft_size": 4096, "hop_samples": 600, "window": "periodic_hann",
                               "resampler": "not executed; metric fixture"},
                   "processed_extents": [{"epoch": e["epoch"], "start_s": e["start_s"], "end_s": e["end_s"],
                                          "intended_end_s": e["end_s"]} for e in epochs],
                   "streams": [{"family": "fixture", "variant": "perfect-events",
                                "declared_status": "supported", "tempo_supported": True,
                                "event_policy": {"onsets": "incremental", "beats": "incremental"},
                                "frames": frames}], "timings": None, "prepared_buffers": None}
    write_json(directory / "groundtruth.json", reference)
    write_json(directory / "measurement.json", measurement)
    return measurement, reference


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if sys.byteorder != "little":
        raise RuntimeError("Fixture WAV mutation currently requires little-endian host")
    make_fixture(args.out)


if __name__ == "__main__":
    main()
