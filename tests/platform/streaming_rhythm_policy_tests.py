"""Exercise actual StreamingRhythm cold policy consumption, without quality claims."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import wave

from streaming_rhythm_pcm_tests import check, integer, near, parameter, read, sha256, synthesize


def invoke(runner, wav, output, arguments, *, graph="streaming-rhythm", workers=4, packet_samples=4096):
    command = [str(runner), "--graph", graph,
               "--input", str(wav), "--out", str(output), "--packet-samples", str(packet_samples),
               "--dsp-workers", str(workers)]
    if graph == "streaming-rhythm" and "--streaming-timing" not in arguments:
        command += ["--streaming-timing", "corrected-paced"]
    result = subprocess.run(command+arguments, capture_output=True, text=True, timeout=120,
                            encoding="utf-8", errors="replace")
    output.parent.joinpath(output.name+".log").write_text(result.stdout+result.stderr, encoding="utf-8")
    return result


def check_refinement_trace(raw):
    completed = 0
    for frame in raw["frames"]:
        trace = frame["decision_trace"]["refinement"]
        projection = frame["projection"]
        check(trace["port"] == 18 and trace["columns"] == [
            "acf_pair_units", "possible_acf_pair_units", "heavy_executed", "schedule"],
            "refinement trace is the exact streaming diagnostics socket slice")
        check(trace["raw_status_code"] == projection["raw_status_codes"][6],
              "refinement availability has the same p18 status as its owning cohort")
        if not projection["available_port_mask"] & 64:
            check(trace["availability"] == "unavailable" and trace["values"] is None,
                  "unavailable p18 cannot fabricate refinement evidence")
            continue
        check(trace["availability"] == "available", "available p18 retains its refinement diagnostics")
        charged, possible, heavy, schedule = map(lambda value: integer(value, "p18 refinement"), trace["values"])
        check(heavy in (0, 1) and 0 <= schedule <= 6 and charged == projection["legacy_values"][9],
              "typed refinement accounting agrees with the legacy charge")
        check(charged == (possible if heavy else 0) and (not heavy or (possible > 0 and schedule == 2)),
              "a completed conditional ACF charges its pair units only after successful calculation")
        completed += heavy
    check(completed > 0, "refinement trace witnesses actual completed ACF work")


def actual_policy(runner, wav, output):
    policy = {"policy_id": "integration.refine-when-needed.q2", "tempo_refinement": "refine-when-needed", "budget_ops": 40000,
              "refinement_period_frames": 2}
    result = invoke(runner, wav, output,
                    ["--streaming-policy-id", policy["policy_id"], "--streaming-tempo-refinement", policy["tempo_refinement"],
                     "--streaming-beat-phase-update", "auto",
                     "--streaming-budget-ops", str(policy["budget_ops"]),
                     "--streaming-refinement-period-frames", str(policy["refinement_period_frames"])],
                    workers=2, packet_samples=97)
    check(result.returncode == 0, f"actual selected streaming policy failed: {result.stdout}{result.stderr}")
    raw = read(output/"streaming-pcm-evidence.json")
    check(raw["schema"] == "rhythm-streaming-pcm-evidence.v2" and raw["run"]["complete"],
          "selected policy completes the actual prepared StreamingRhythm graph")
    check(raw["frames"], "selected policy reaches real analyzer cohorts")
    check_refinement_trace(raw)
    for frame in raw["frames"]:
        publication = frame["publication"]
        receipt = publication["replay_receiver_acceptance"]
        header = frame["outcome"]["header"]
        check(all(receipt[key] == header[key] for key in (
            "prepared_context_generation", "producer_invocation", "analysis_version", "kernel_profile")),
            "the normal replay receiver accepts its own complete K")
        check(int(publication["last_selected_callback_ns"]) <= int(receipt["monotonic_ns"]) and
              int(frame["feature_dependency"]["accepted_source_end"]) <= int(receipt["accepted_source_frontier_end"]) and
              receipt["ingress_ticket"] == frame["feature_dependency"]["ingress_ticket"],
              "bound receiver time follows structured delivery and has the actual accepted RAW trigger")
    timing = raw["timing_binding"]
    check("caller_owner_timing" not in timing and timing["primitive_leases_s"] == [None]*8 and
          timing["required_lead_s"] is None and timing["visibility_boundary"] == 0,
          "omitted caller timing keeps all stock authority absent")
    check(all(raw["profile"][key] == value for key, value in policy.items()),
          "actual evidence binds the requested policy identity and parameters")
    summary_policy = dict(policy, beat_phase_update="auto", pcm_energy_selection={
        "requested": "auto", "effective": None,
        "unavailable_reason": "compatible_refinement_cadence_required",
    })
    check(read(output/"summary.json")["policy"] == summary_policy,
          "summary retains the actual cold policy and refuses automatic PCM energy for this cadence")
    identity = raw["identity"]
    check(identity["workers"] == 2 and identity["packet_samples"] == 97,
          "actual heavy producer records nondefault resolved worker/packet execution context")
    check(identity["source_sha256"] == sha256(wav) and identity["binary_sha256"] == sha256(runner)
          and identity["graph_sha256"] == sha256(output/"graph.json"), "real input, binary and graph bindings")
    graph = read(output/"graph.json")
    analyzers = [node for node in graph["nodes"] if node["kind"] == "RhythmAnalyzer"]
    check(len(analyzers) == 1, "policy reuses exactly one existing Analyzer")
    for key in ("tempo_refinement", "budget_ops", "refinement_period_frames"):
        check(parameter(analyzers[0], key) == policy[key], f"prepared graph consumes explicit {key}")
    check("adaptive_refinement" not in raw["profile"] and not any(
        row["key"].startswith("adaptive_") for row in analyzers[0]["parameters"]["values"]),
        "omitting Adaptive keeps the prior Uniform report and graph shape")
    check("source_file_samples" not in raw["run"] and raw["profile"]["source_rate_hz"] == 48000,
          "stock corrected replay keeps its original source extent and rate contract")
    return {"policy": policy, "raw_artifact": str((output/"streaming-pcm-evidence.json").resolve()),
            "graph_sha256": identity["graph_sha256"], "analysis_frames": len(raw["frames"])}


def adaptive_policy(runner, wav, output):
    pair = {"maximum_period_frames": 8, "stable_frames": 1}
    result = invoke(runner, wav, output, ["--streaming-adaptive-refinement", "[8,1]"], workers=1)
    check(result.returncode == 0, f"Adaptive streaming CLI failed: {result.stdout}{result.stderr}")
    raw = read(output/"streaming-pcm-evidence.json")
    check_refinement_trace(raw)
    check(raw["run"]["complete"] and raw["frames"] and
          raw["profile"]["adaptive_refinement"] == read(output/"summary.json")["policy"]["adaptive_refinement"] == pair,
          "Adaptive reaches a complete streaming invocation with the same cold pair in both reports")
    check("caller_owner_timing" not in raw["timing_binding"] and raw["profile"]["refinement_period_frames"] == 1,
          "Opt-in preserves stock caller timing and the prescribed base period")
    graph = output/"graph.json"
    analyzer, = (node for node in read(graph)["nodes"] if node["kind"] == "RhythmAnalyzer")
    values = {row["key"]: row["value"] for row in analyzer["parameters"]["values"]}
    check(all(values["adaptive_"+key] == {"dtype": "uint64", "decimal": str(value)} for key, value in pair.items())
          and sha256(graph) == raw["identity"]["graph_sha256"], "Adaptive pair is typed and graph-SHA bound")
    return {"graph_sha256": sha256(graph), "adaptive_refinement": pair, "analysis_frames": len(raw["frames"])}


def invalid_policies(runner, wav, output):
    declared = "[[9,9,9,9,9,9,9,9],0.17,0]"
    cases = (["--streaming-refinement-period-frames", "0"],
             ["--streaming-tempo-refinement", "refine-when-ready", "--streaming-refinement-period-frames", "2"],
             ["--streaming-tempo-refinement", "unknown"], ["--streaming-budget-ops", "4294967296"],
             ["--streaming-owner-timing", "[[9],0.17,0]"],
             ["--streaming-owner-timing", "[[9,9,9,9,9,9,9,9],true,0]"],
             ["--streaming-owner-timing", "[[9,9,9,9,9,9,9,9],0.17,0,1]"],
             ["--streaming-owner-timing", declared, "--streaming-owner-timing", declared],
             ["--streaming-owner-timing", declared, "--streaming-capacity"],
             ["--streaming-owner-timing", declared, "--streaming-timing", "diagnostic-unpaced"])
    for index, arguments in enumerate(cases):
        destination = output/f"invalid-{index}"
        result = invoke(runner, wav, destination, list(arguments))
        check(result.returncode != 0, f"invalid cold policy was accepted: {arguments}")
        check(not (destination/"streaming-pcm-evidence.json").exists(),
              "invalid policy cannot produce a successful evidence artifact")
    destination = output/"foreign-graph-default-budget"
    result = invoke(runner, wav, destination, ["--streaming-budget-ops", "30000"], graph="replay")
    check(result.returncode != 0, "explicit default streaming budget requires the StreamingRhythm graph")
    check(not destination.exists(), "foreign-graph streaming flags reject before output preparation")


def invalid_adaptive_policies(runner, wav, output):
    flag = "--streaming-adaptive-refinement"
    valid = [flag, "[8,1]"]
    cases = [[flag, pair] for pair in ("[8]", "[2,1,1]", "[3,1]", "[0,0]", "[8,4294967296]", "[8,1.0]", "[true,1]")]
    cases += [valid+list(extra) for extra in ((flag, "[1,2]"), ("--streaming-tempo-refinement", "refine-when-ready"),
              ("--streaming-refinement-period-frames", "2"), ("--streaming-timing", "diagnostic-unpaced"), ("--streaming-capacity",))]
    for index, (graph, arguments) in enumerate([("streaming-rhythm", args) for args in cases]+[("replay", valid)]):
        destination = output/f"invalid-adaptive-{index}"
        result = invoke(runner, wav, destination, arguments, graph=graph)
        check(result.returncode != 0 and not destination.exists(), f"invalid Adaptive policy prepared output: {arguments}")


def retired_streaming_names_are_rejected(runner, wav, output):
    cases = [("native-shared", []),
             ("streaming-rhythm", ["--native-mode", "gated"]),
             ("streaming-rhythm", ["--native-pcm-energy-policy", "fixed"])]
    cases += [("streaming-rhythm", ["--streaming-tempo-refinement", value])
              for value in ("fixed-light", "fixed-full", "gated")]
    cases += [("streaming-rhythm", ["--streaming-beat-phase-update", value])
              for value in ("fixed", "managed")]
    for index, (graph, arguments) in enumerate(cases):
        destination = output/f"retired-name-{index}"
        result = invoke(runner, wav, destination, arguments, graph=graph)
        check(result.returncode != 0 and not destination.exists(),
              f"retired rhythm CLI names prepared output: {graph} {arguments}")


def actual_diagnostic_prefix(runner, output):
    source_rate, prefix, source_frames = 44100, 8820, 24*44100+1
    wav = output/"stereo diagnostic prefix.wav"
    with wave.open(str(wav), "wb") as audio:
        audio.setparams((2, 2, source_rate, source_frames, "NONE", "not compressed"))
        audio.writeframes(bytes(prefix*4)+b"\xff\x7f\xff\x7f"*(source_frames-prefix))
    digest = sha256(wav)
    diagnostic = ["--streaming-timing", "diagnostic-unpaced"]
    flag = "--streaming-source-prefix-samples"
    bounded = [flag, str(prefix)]
    destination = output/"source-prefix"
    result = invoke(runner, wav, destination, diagnostic+bounded, workers=1)
    check(result.returncode == 0, f"Streaming diagnostic prefix failed: {result.stdout}{result.stderr}")
    raw = read(destination/"streaming-pcm-evidence.json")
    summary = read(destination/"summary.json")
    profile, run = raw["profile"], raw["run"]
    check(profile["id"].endswith(".diagnostic-source-prefix.v1") and profile["id"] == summary["profile_id"] and
          profile["source_rate_hz"] == summary["source_rate"] == source_rate and
          profile["target_rate_hz"] == 36000 and profile["streaming_timing_kind"] == 1 and
          raw["timing_binding"]["availability"] == "unavailable",
          "prefix retains actual clocks and remains outside corrected authority")
    check(run["complete"] and run["source_file_samples"] == str(source_frames) and
          run["intended_source_samples"] == run["accepted_source_samples"] ==
          run["accepted_source_frontier_end"] == str(prefix) and summary["input_samples"] == prefix,
          "a short final source packet ends exactly at the requested prefix")
    check(raw["identity"]["source_sha256"] == summary["input_sha256"] == digest == sha256(wav) and
          summary["channel_policy"] == "mean" and summary["labels_supplied_to_analyzer"] is False,
          "ordinary replay records and preserves the exact original file")
    graph_path = destination/"graph.json"
    nodes = read(graph_path)["nodes"]
    source, = (node for node in nodes if node["kind"] == "AudioSource")
    resampler, = (node for node in nodes if node["kind"] == "PcmResampler")
    check(parameter(source, "sample_rate") == parameter(resampler, "input_rate") == source_rate and
          parameter(resampler, "output_rate") == 36000 and parameter(resampler, "mode") == "speex_q15" and
          parameter(resampler, "quality") == 5 and sha256(graph_path) == raw["identity"]["graph_sha256"],
          "the reported graph uses the existing direct input-rate converter")
    frames = raw["frames"]
    check(run["emitted_target_samples"] == "7200" and
          [int(row["window"]["target_sample_begin"]) for row in frames] == list(range(0, 3600, 600)) and
          not any(row["top1"]["present"] or row["acoustic_event"]["present"] for row in frames),
          "only complete windows of the silent prefix reach the Analyzer")
    for row in frames:
        dependency, publication = row["feature_dependency"], row["publication"]
        check("replay_receiver_acceptance" not in publication,
              "unpaced structured-only evidence has no corrected receiver clock")
        end = int(dependency["accepted_source_end"])
        check(0 < end <= prefix and row["projection"]["complete_port_mask"] == 255,
              "each public result has bounded source lineage and its eight structured ports")
        near(dependency["available_source_s"], end/source_rate, "RAW dependency seconds")
        for boundary in ("first", "last"):
            frontier = int(publication[f"{boundary}_accepted_source_frontier_end"])
            check(end <= frontier <= prefix, f"{boundary} observation frontier is within the accepted prefix")
            near(publication[f"{boundary}_source_frontier_s"], frontier/source_rate, "RAW publication seconds")
    invalid = ((diagnostic, "streaming-rhythm"), (bounded, "streaming-rhythm"),
               (diagnostic+[flag, str(source_frames)], "streaming-rhythm"),
               (diagnostic+[flag, str(source_frames+1)], "streaming-rhythm"),
               (diagnostic+[flag, "0"], "streaming-rhythm"),
               (diagnostic+bounded+bounded, "streaming-rhythm"), (bounded, "replay"))
    for index, (arguments, graph) in enumerate(invalid):
        rejected = output/f"source-prefix-invalid-{index}"
        result = invoke(runner, wav, rejected, arguments, graph=graph)
        check(result.returncode != 0 and not rejected.exists(),
              f"invalid prefix cannot prepare output: {graph} {arguments}")
    return {"source_frames": source_frames, "prefix_frames": prefix,
            "analysis_frames": len(frames), "raw_artifact_sha256": sha256(destination/"streaming-pcm-evidence.json")}


def selector_documents(wav, measured, directory, attacks):
    raw_path = Path(measured["raw_artifact"])
    raw = read(raw_path)
    profile = raw["profile"]
    policy = {"id": profile["policy_id"],
              **{key: profile[key] for key in ("tempo_refinement", "budget_ops", "refinement_period_frames")}}
    geometry = ("source_rate_hz", "target_rate_hz", "fft_size", "hop_samples", "feature_rate_hz",
                "feature_count", "representation", "center_convention", "end_convention")
    protocol = {"schema": "rhythm-policy-protocol.v1", "policy_family": "uniform_streaming.v1",
                "scope": {"workload_id": wav.name, "profile_id": profile["id"],
                          "input_sha256": raw["identity"]["source_sha256"],
                          "release_policy_id": profile["source_release_policy"],
                          "consumer_scope_id": raw["schema"], "cost_scope_id": "unmeasured_whole_process",
                          "geometry": {key: profile[key] for key in geometry}},
                "policies": [policy], "requirements": [],
                "cpu_interval_procedure_id": "no_paired_interval_derived"}
    run_id = "actual:" + sha256(raw_path)
    candidate = {"schema": "rhythm-policy-candidate.v1", "policy": policy,
                 "documents": [{"path": str(path.resolve()), "sha256": sha256(path), "run_id": run_id}
                               for path in (raw_path, raw_path.with_name("graph.json"))]}
    directory.mkdir()
    duration = int(raw["run"]["intended_source_samples"])/profile["source_rate_hz"]
    reference = {"schema": "rhythm-groundtruth.v1", "track_id": wav.name,
                 "provenance": {"semantics": raw["evaluation"]["reference_semantics"],
                                "audio_sha256": sha256(wav), "generator": "compare_beat_graphs.synthesize"},
                 "epochs": [{"epoch": int(raw["frames"][0]["key"]["epoch"]),
                             "start_s": 0, "end_s": duration, "onsets_s": attacks,
                             "onsets_extent_s": [0, duration],
                             "tempo": [{"start_s": 0, "end_s": duration, "bpm": 120}]}]}
    reference_path = directory/"reference.json"
    reference_path.write_text(json.dumps(reference, indent=2)+"\n", encoding="utf-8")
    candidate["documents"].append({"path": str(reference_path.resolve()),
                                    "sha256": sha256(reference_path), "run_id": run_id})
    protocol_path, candidate_path = directory/"protocol.json", directory/"candidate.json"
    protocol_path.write_text(json.dumps(protocol, indent=2)+"\n", encoding="utf-8")
    candidate_path.write_text(json.dumps(candidate, indent=2)+"\n", encoding="utf-8")
    return protocol_path, candidate_path, policy, run_id, raw


def invoke_selector(runner, wav, protocol, candidate, directory, diagnostic=False):
    destination = directory/"streaming"
    result_path = directory/"selection.json"
    command = [sys.executable, str(Path(__file__).parents[2]/"tools/rhythm/select_policy.py"),
               "--protocol", str(protocol), "--candidate", str(candidate),
               "--emit-metrics", str(directory/"metrics"), "--out", str(result_path),
               "--runner", str(runner), "--input", str(wav), "--run-out", str(destination)]
    if diagnostic:
        command.append("--run-diagnostic")
    directory.mkdir()
    result = subprocess.run(command, capture_output=True, text=True, timeout=120,
                            encoding="utf-8", errors="replace")
    (directory/"selector.log").write_text(result.stdout+result.stderr, encoding="utf-8")
    return result, result_path, destination


def actual_selector(runner, wav, measured, directory, attacks):
    protocol, candidate, policy, run_id, original = selector_documents(wav, measured, directory, attacks)
    refused, refused_path, refused_streaming = invoke_selector(runner, wav, protocol, candidate, directory/"refused")
    check(refused.returncode == 2, f"uncalibrated actual candidate must refuse certified execution: {refused.stderr}")
    refusal = read(refused_path)
    check(refusal["assessment_status"] == "Uncertified" and refusal["selected_policy"] is None,
          "missing full-J/cost evidence cannot manufacture a feasible policy")
    check(refusal["execution"]["binding_status"] == "refused_unadmissible" and not refused_streaming.exists(),
          "default uncertified assessment starts no streaming child")
    metrics_path = refused_path.parent/"metrics/candidate-000.metrics.json"
    metrics = read(metrics_path)
    check(metrics["schema"] == "rhythm-policy-metrics.v1" and metrics["policy"] == policy,
          "the existing numerical port is automatically emitted from actual policy settings")
    check(metrics["measured_document_sha256"][run_id] == sha256(Path(measured["raw_artifact"])),
          "numerical input binds the actual measured document")
    extent = metrics["available_measurements"][0]["processed_extent"]
    check(extent["accepted_source_samples"] == original["run"]["accepted_source_samples"]
          and int(extent["accepted_source_samples"]) > 0,
          "the producer transfers actual numerical processed extent without fabricated scores")
    quality = metrics["available_measurements"][0]["quality"]
    check(quality["reference_document_sha256"] == sha256(directory/"reference.json")
          and quality["scope"] == "same_run_exported_streaming_against_synthetic_clock_not_perceived_A3",
          "partial numerical quality binds this run and its independent synthetic attack-clock oracle")
    tempo = quality["tempo"]
    check(tempo["eligible_frames"] > 0 and tempo["answered_frames"] > 0
          and isinstance(tempo["absolute_error_bpm"]["mean"], (int, float))
          and not isinstance(tempo["absolute_error_bpm"]["mean"], bool)
          and math.isfinite(tempo["absolute_error_bpm"]["mean"])
          and tempo["absolute_error_bpm"]["mean"] >= 0,
          "the numerical port contains actual available tempo error, without inventing full-J quality")
    events = quality["acoustic_events"]
    exported = len({(frame["key"]["epoch"], frame["acoustic_event"]["sequence"])
                    for frame in original["frames"] if frame["acoustic_event"]["present"]})
    check(events["predicted"] == exported and events["reference"] == len(attacks) and exported > 0,
          "event comparison uses actual exported events and synthesize labels, not callback counts")
    check(all(isinstance(events[key], (int, float)) and not isinstance(events[key], bool)
              and math.isfinite(events[key]) and 0 <= events[key] <= 1
              for key in ("precision", "recall", "f1")),
          "real acoustic precision/recall/F1 are numerical ratios; their bounds are not quality thresholds")
    coverage = quality["coverage"]
    check(coverage["retained_frames"] == len(original["frames"])
          and 0 < coverage["event_projection_available_frames"] <= coverage["retained_frames"],
          "availability coverage is bound to the same actual retained frame extent")
    executed, selection_path, streaming = invoke_selector(runner, wav, protocol, candidate,
                                                       directory/"diagnostic", diagnostic=True)
    check(executed.returncode == 0, f"automatic streaming diagnostic execution failed: {executed.stdout}{executed.stderr}")
    selection = read(selection_path)
    check(selection["selected_policy"] is None and selection["assessment_status"] == "Uncertified"
          and selection["diagnostic_policy"] == policy and selection["winner_status"] == "Unknown",
          "automatic diagnostic policy remains separate from a certified selection")
    check(selection["execution"]["binding_status"] == "verified", "real StreamingRhythm execution is post-bound")
    actual = read(streaming/"streaming-pcm-evidence.json")
    check(actual["run"]["complete"] and actual["frames"], "automatic diagnostic consumes real PCM/analyzer frames")
    check(actual["profile"]["policy_id"] == policy["id"]
          and all(actual["profile"][key] == policy[key]
                  for key in ("tempo_refinement", "budget_ops", "refinement_period_frames")),
          "nondefault q2/B40000 reaches StreamingRhythm only through the emitted candidate/selector result")
    check(actual["identity"] == original["identity"], "diagnostic reuses the assessed real input/binary/graph and worker/packet context")
    check(actual["identity"]["workers"] == 2 and actual["identity"]["packet_samples"] == 97,
          "existing selector inherits both nondefault execution settings without manual apply flags")
    damaged = json.loads(json.dumps(original))
    damaged["identity"]["source_sha256"] = "0"*64
    damaged_path = directory/"wrong-input-evidence.json"
    damaged_path.write_text(json.dumps(damaged), encoding="utf-8")
    broken = read(candidate)
    broken["documents"][0].update(path=str(damaged_path.resolve()), sha256=sha256(damaged_path))
    broken_path = directory/"wrong-input-candidate.json"
    broken_path.write_text(json.dumps(broken), encoding="utf-8")
    rejected, _, rejected_streaming = invoke_selector(runner, wav, protocol, broken_path,
                                                 directory/"bad-binding", diagnostic=True)
    check(rejected.returncode != 0 and not rejected_streaming.exists(),
          "actual input-binding corruption refuses before even explicit diagnostic execution")
    return {"selection": str(selection_path), "metrics": str(metrics_path),
            "derived_policy": policy, "certified": False, "actual_graph_sha256": actual["identity"]["graph_sha256"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="run-", dir=args.out))
    wav = output/"policy.wav"
    attacks = synthesize(wav, 4, [(0, 120)], initial_phase_s=.25)
    result = actual_policy(args.runner.resolve(), wav, output/"selected")
    adaptive = adaptive_policy(args.runner.resolve(), wav, output/"adaptive")
    invalid_policies(args.runner.resolve(), wav, output)
    invalid_adaptive_policies(args.runner.resolve(), wav, output)
    retired_streaming_names_are_rejected(args.runner.resolve(), wav, output)
    prefix = actual_diagnostic_prefix(args.runner.resolve(), output)
    selection = actual_selector(args.runner.resolve(), wav, result, output/"selector", attacks)
    report = {"passed": True, "actual_consumption": result, "adaptive_consumption": adaptive,
              "actual_diagnostic_prefix": prefix, "actual_measurement_selection": selection,
              "scope": "actual measurement-to-selector diagnostic consumption; not certified full J, CPU gain or RAM acceptance"}
    (output/"validation.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
    print(json.dumps({"passed": True, "report": str(output/"validation.json")}))


if __name__ == "__main__":
    main()
