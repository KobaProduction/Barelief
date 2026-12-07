"""Verify the absent and warm-disabled streaming BTrack graph contract."""
import argparse
import subprocess
import tempfile
from pathlib import Path

from streaming_rhythm_pcm_tests import check, integer, read, sha256, synthesize


def invoke(runner, input_path, output, mode, *extra):
    command = [str(runner), "--streaming-btrack-grid", mode,
               "--input", str(input_path), "--output", str(output),
               "--packet-samples", "256", "--dsp-workers", "1",
               "--streaming-owner-timing", "[[9,9,9,9,9,9,9,9],0.17,0]", *extra]
    return subprocess.run(command, capture_output=True, timeout=20, text=True, encoding="utf-8", errors="replace")


def accepted(runner, input_path, output, mode):
    result = invoke(runner, input_path, output, mode)
    check(result.returncode == 0, f"{mode}: {result.stdout}{result.stderr}")
    path = output/"streaming-pcm-evidence.json"
    raw = read(path)
    runtime = read(output/"streaming-runtime-stats.json")
    check(raw["streaming_btrack_grid"] == mode, "explicit owner composition mode retained")
    check(runtime["raw_artifact_sha256"] == sha256(path), "prepared requirements bind the issued report")
    check(all(integer(runtime["prepared_graph_memory"][key], key) > 0
              for key in ("state_bytes", "buffer_bytes", "scratch_bytes")), "three prepared memory components")
    check(raw["run"]["complete"] and raw["contextual_accents"]["complete_issued_delivery"] and
          not raw["failure_outcomes"] and "selected_tempo" not in raw, "same complete streaming and contextual roles")
    for frame in raw["frames"]:
        receipt = frame["publication"]["replay_receiver_acceptance"]
        check(frame["projection"]["complete_port_mask"] == 255 and
              frame["projection"]["legacy_complete_port_mask"] == 4095 and
              receipt["ingress_ticket"] == frame["feature_dependency"]["ingress_ticket"],
              "each real cohort has all twenty ports and its accepted RAW receiver")
    timing = raw["timing_binding"]
    check(timing["caller_owner_timing"]["declaration"] == "[[9,9,9,9,9,9,9,9],0.17,0]" and
          timing["primitive_leases_s"] == [9]*8 and timing["required_lead_s"] == .17,
          "same explicit timing authority")
    check(read(output/"summary.json")["policy"]["pcm_energy_selection"] ==
          {"requested": "per-block", "effective": "per-block", "unavailable_reason": None}, "default remains per-block")
    return raw, read(output/"graph.json")


def managed_policy(runner, wav, output):
    managed = output/"hold-and-recalculate"
    result = invoke(runner, wav, managed, "on", "--streaming-btrack-tempo", "--streaming-beat-phase-update", "hold-and-recalculate")
    check(result.returncode == 0, f"Hold-and-recalculate streaming composition: {result.stdout}{result.stderr}")
    raw = read(managed/"streaming-pcm-evidence.json")
    selection = read(managed/"summary.json")["policy"]["pcm_energy_selection"]
    check(selection == {"requested": "hold-and-recalculate", "effective": "hold-and-recalculate", "unavailable_reason": None} and
          raw["run"]["complete"] and raw["contextual_accents"]["complete_issued_delivery"] and raw["selected_tempo"]["records"],
          "explicit hold-and-recalculate reaches real streaming and selected-tempo receiver on the same supported route")
    invalid = output/"invalid-policy"
    result = invoke(runner, wav, invalid, "on", "--streaming-beat-phase-update", "other")
    check(result.returncode == 2 and not invalid.exists(), "unknown policy is refused before output")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="run-", dir=args.out))
    wav = output/"short-streaming.wav"
    synthesize(wav, 1, [(0, 120)], initial_phase_s=.25)
    absent, base = accepted(args.runner, wav, output/"absent", "absent")
    warm, branch = accepted(args.runner, wav, output/"off", "off")
    common = {node["id"] for node in base["nodes"]}
    extra = {node["id"] for node in branch["nodes"] if node["id"] not in common}
    check(extra == set(range(14048,14054)) and base["nodes"] == [node for node in branch["nodes"] if node["id"] in common],
          "warm adds only the six BTrack branch stages")
    check(base["connections"] == [edge for edge in branch["connections"] if edge["in_id"] not in extra],
          "common streaming routes are identical")
    check(absent["profile"] == warm["profile"] and absent["run"] == warm["run"] and
          absent["identity"]["binary_sha256"] == warm["identity"]["binary_sha256"], "same runner and input declaration")
    check([f["projection"]["musical_fingerprint_sha256"] for f in absent["frames"]] ==
          [f["projection"]["musical_fingerprint_sha256"] for f in warm["frames"]],
          "absence keeps the complete streaming musical content")
    invalid = output/"invalid"
    rejected = invoke(args.runner, wav, invalid, "absent", "--streaming-btrack-tempo")
    check(rejected.returncode == 2 and not invalid.exists(), "BTrack tempo requires a prepared BTrack branch")
    managed_policy(args.runner, wav, output)
    print(output)


if __name__ == "__main__":
    main()
