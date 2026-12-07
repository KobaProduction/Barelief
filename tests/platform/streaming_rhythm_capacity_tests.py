"""Validate bounded paced producer/minimal-sink receipts, without a speedup claim."""
from __future__ import annotations

import argparse
import json
import platform
from pathlib import Path
import subprocess
import tempfile
import time
import wave

from streaming_rhythm_pcm_tests import (
    check, integer, small_integer, read, sha256, synthesize, prefix_wav, analytical_graph,
    PROFILE_ID, RELEASE_POLICY, SOURCE_RATE, WINDOW, HOP,
)


def check_concurrent_writer(command, out, owner):
    lease = out / ".barelief-streaming-replay.lock"
    deadline = time.monotonic() + 15
    while not lease.exists() and owner.poll() is None and time.monotonic() < deadline:
        time.sleep(.01)
    check(lease.exists(), "the paced producer claims its directory before publishing")
    contender = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
    check(contender.returncode != 0, "a competing producer cannot publish into the owner's result directory")
    check(any(reason in contender.stderr for reason in ("Cannot claim replay output directory", "Replay output directory must be empty")),
          "the second producer is refused by the output lease or the first producer's committed artifacts")


def invoke(runner, wav, out, packet, workers, extra=(), check_peer=False):
    check(not out.exists(), "each actual producer starts with a fresh output directory")
    command = [str(runner), "--graph", "streaming-rhythm", "--input", str(wav),
               "--out", str(out), "--packet-samples", str(packet), "--dsp-workers", str(workers),
               "--streaming-timing", "corrected-paced", "--streaming-capacity", *extra]
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          text=True, encoding="utf-8", errors="replace") as process:
        try:
            if check_peer:
                check_concurrent_writer(command, out, process)
            stdout, stderr = process.communicate(timeout=120)
        except subprocess.TimeoutExpired:
            process.kill()  # This exact caller-owned process object only.
            stdout, stderr = process.communicate()
            out.parent.joinpath(out.name + ".log").write_text(stdout + stderr, encoding="utf-8")
            raise AssertionError("actual capacity producer exceeded its original120s watchdog")
        finally:
            if process.poll() is None:
                process.kill()
        result = {"returncode": process.returncode, "pid": process.pid, "command": command}
    out.parent.joinpath(out.name + ".log").write_text(stdout + stderr, encoding="utf-8")
    check(not (out / ".barelief-streaming-replay.lock").exists(), "the producer releases its output lease")
    return result


def output_counters(run, frames):
    rows = run["output_callbacks"]
    check(isinstance(rows, list) and len(rows) == 20, "all20 counters retained")
    for port, row in enumerate(rows):
        check(small_integer(row["port"], "output port", 19) == port, "counter port order is exact")
        values = {key: integer(row[key], key) for key in ("total", "available", "unavailable", "error")}
        check(values["total"] == frames and values["error"] == 0, "every completed cohort has exactly20 callbacks")
        check(sum(values[key] for key in ("available", "unavailable", "error")) == values["total"],
              "callback buckets are exhaustive and disjoint")


def memory_snapshot(snapshot, location):
    fields = ("working_set_bytes", "private_commit_bytes", "lifetime_peak_working_set_bytes",
              "lifetime_peak_private_commit_bytes")
    check(snapshot["availability"] in ("available", "unsupported_or_query_failed"), f"{location}: named availability")
    if snapshot["availability"] == "available":
        values = {key: integer(snapshot[key], location + "." + key) for key in fields}
        check(snapshot["reason"] is None, f"{location}: available is not unknown")
        check(values["lifetime_peak_working_set_bytes"] >= values["working_set_bytes"] and
              values["lifetime_peak_private_commit_bytes"] >= values["private_commit_bytes"],
              f"{location}: lifetime peaks bound the current snapshots")
    else:
        check(all(snapshot[key] is None for key in fields) and isinstance(snapshot["reason"], str)
              and bool(snapshot["reason"]), f"{location}: unavailable values stay absent")


def resources(data, process_id):
    resource = data["process_resources"]
    check(resource["schema"] == "rhythm-process-resources.v1", "same accepted resource helper schema")
    check(integer(resource["process_id"], "process_id") == process_id, "resource receipt belongs to actual producer PID")
    cpu = resource["cpu"]
    check(cpu["metric_kind"] == "process_kernel_plus_user_cpu" and cpu["unit"] == "ns", "named process CPU scope")
    check(cpu["availability"] in ("available", "unsupported_or_query_failed", "invalid_counter_order"),
          "CPU availability is an accepted helper category")
    first = None if cpu["first_ns"] is None else integer(cpu["first_ns"], "first_ns")
    last = None if cpu["last_ns"] is None else integer(cpu["last_ns"], "last_ns")
    if cpu["availability"] == "available":
        check(first is not None and last is not None and cpu["reason"] is None and last >= first and
              integer(cpu["delta_ns"], "delta_ns") == last-first, "exact integer CPU delta including valid0")
    else:
        check(cpu["delta_ns"] is None, "an unavailable/invalid CPU delta is absent, never fabricated0")
        if cpu["availability"] == "invalid_counter_order":
            check(first is not None and last is not None and last < first and cpu["reason"] == "counter_decreased",
                  "invalid order preserves its known endpoints and named reason")
        else:
            reason = cpu["reason"]
            if reason == "unsupported_platform":
                check(resource["provider"]["cpu"] == "unsupported", "unsupported provider is explicit")
            elif reason == "both_samples_unavailable":
                check(first is None and last is None, "both CPU endpoints absent")
            elif reason == "first_sample_unavailable":
                check(first is None and last is not None, "known last endpoint remains present")
            elif reason == "last_sample_unavailable":
                check(first is not None and last is None, "known first endpoint, including0, remains present")
            else:
                check(False, "unknown process CPU failure category")
    memory = resource["memory"]
    check(memory["unit"] == "bytes" and memory["current_scope"] == "snapshot" and
          memory["peak_scope"] == "process_start_through_snapshot", "snapshot and process-lifetime scopes stay distinct")
    for key in ("before_process", "after_eof_drain_before_report"):
        memory_snapshot(memory[key], key)
    check(resource["graph_peak_ram_complete"] is False and resource["mcu_ram_admissible"] is None,
          "process snapshots never certify complete graph or MCU RAM")


def validate(runner, wav, out, packet, workers, process_id, *, require_cohort):
    data = read(out/"streaming-pcm-capacity.json")
    check(data["schema"] == "rhythm-streaming-pcm-capacity.v1", "capacity receipt schema")
    identity = data["identity"]
    for field, path in (("source_sha256", wav), ("graph_sha256", out/"graph.json"), ("binary_sha256", runner)):
        check(identity[field] == sha256(path), f"actual {field}")
    check(identity["profile_id"] == PROFILE_ID and small_integer(identity["timing_kind"], "timing_kind", 2) == 2, "corrected streaming profile")
    check(small_integer(identity["packet_samples"], "packet_samples", 4096) == packet and
          small_integer(identity["workers"], "workers", 16) == workers, "actual requested scheduling")
    binding = identity["functional_timing_binding"]
    check(binding["source_release_policy"] == RELEASE_POLICY and small_integer(binding["mapping_flags"], "mapping_flags", 8191) == 8191,
          "same explicit source release/mapping policy")
    for key in ("provider_id", "provider_epoch", "source_domain_id", "source_epoch", "mapping_ref", "replay_clock_origin_ns"):
        integer(binding[key], key)
    check(all(isinstance(binding[key], str) and binding[key] for key in ("provider_scope", "clock_meaning")),
          "functional clock meaning is explicit, not inferred from resource counters")
    policy = data["observer_policy"]
    for key in ("heavy_evidence", "frame_history", "payload_digest", "kernel_self_timing", "execution_samples",
                "runtime_retry_diagnostics", "optional_task_trace"):
        check(policy[key] is False, f"{key} observer-off")
    for key in ("functional_timing", "functional_ledger", "streaming_outcome_summary"):
        check(policy[key] is True, f"{key} still enabled and paid")
    check(not (out/"streaming-pcm-evidence.json").exists(), "no fabricated heavy evidence artifact")
    run = data["run"]
    check(run["complete"] is True and run["processing_status"] == "complete" and not run["incomplete_reasons"],
          "processing/drain/coverage completion required")
    with wave.open(str(wav), "rb") as audio:
        check(audio.getframerate() == SOURCE_RATE and audio.getnchannels() == 1 and
              audio.getsampwidth() == 2 and audio.getcomptype() == "NONE", "existing mono source fixture contract")
        source_samples = audio.getnframes()
    counts = [integer(run[key], key) for key in ("intended_source_samples", "decoded_source_samples",
              "accepted_source_samples", "accepted_source_frontier_end")]
    check(all(value == source_samples for value in counts),
          "actual WAV count binds intended/decoded/accepted and contiguous frontier; all0 cannot pass")
    emitted = integer(run["emitted_target_samples"], "emitted")
    expected = 0 if emitted < WINDOW else 1 + (emitted-WINDOW)//HOP
    frames = integer(run["complete_analyzer_cohorts"], "cohorts")
    check(frames == expected and run["outcome_coverage"] is True, "actual frontend output frame extent and outcome coverage")
    check(not require_cohort or frames > 0, "nonshort fixture must really exercise analyzer/cohort sinks")
    output_counters(run, frames)
    check(integer(run["streaming_no_delivery_misses"], "no_delivery") == 0 and
          integer(run["streaming_refused_before_update"], "refused") == 0, "healthy run has no hidden misses/refusals")
    scheduler = data["scheduler"]
    check(all(integer(scheduler[key], key) == 0 for key in
              ("active_ingress", "active_tasks", "failed", "cancelled", "stale", "dropped_packets", "dropped_samples",
               "streaming_no_delivery", "streaming_refused", "streaming_unobserved", "streaming_controls")), "healthy actual drain")
    packets = (source_samples + packet - 1) // packet
    check(all(integer(scheduler[key], key) == packets for key in ("accepted", "terminal")),
          "every admitted source packet has exactly one terminal receipt")
    storage = data["storage"]
    check(storage["heavy_observer_constructed"] is False and integer(storage["heavy_observer_heap_bytes"], "observer heap") == 0,
          "observer is absent; inline containing Session remains charged")
    capacity = integer(storage["functional_ledger_capacity"], "ledger capacity")
    record_bytes = integer(storage["functional_ledger_record_bytes"], "ledger record")
    check(capacity == max(2, workers), "source ledger capacity follows the worker bound with a two-slot floor")
    check(record_bytes > 0 and integer(storage["functional_ledger_reserved_bytes"], "ledger bytes") >=
          capacity*record_bytes, "positive explicitly paid functional ledger reservation")
    check(storage["total_graph_peak_bytes"] is None and storage["graph_peak_ram_complete"] is False,
          "no full-RAM claim from partial buffer inventory")
    resources(data, process_id)
    summary = read(out/"summary.json")
    check(summary["schema"] == "rhythm-streaming-pcm-run.v2" and
          summary["observer_policy"] == "capacity_minimal_all20" and summary["profile_id"] == PROFILE_ID,
          "honest run summary")
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="run-", dir=args.out))
    runner = args.runner.resolve()
    wav = root/"silence.wav"
    synthesize(wav, 1, [], initial_phase_s=.25)
    receipts = []
    geometry = None
    for packet, workers in ((4096, 1), (97, 4)):
        out = root/f"packet-{packet}"
        actual = invoke(runner, wav, out, packet, workers, check_peer=packet == 4096)
        check(actual["returncode"] == 0, "actual fresh-process capacity runner")
        data = validate(runner, wav, out, packet, workers, actual["pid"], require_cohort=True)
        current = analytical_graph(read(out/"graph.json"))
        check(geometry is None or current == geometry, "packet and worker choice preserve the fixed analytical graph")
        geometry = current
        receipts.append({"path": str((out/"streaming-pcm-capacity.json").resolve()), "sha256": sha256(out/"streaming-pcm-capacity.json"),
                         "complete_analyzer_cohorts": data["run"]["complete_analyzer_cohorts"],
                         "producer_pid": actual["pid"], "command": actual["command"]})
    short = root/"short.wav"
    prefix_wav(wav, short, 1)
    out = root/"short"
    actual = invoke(runner, short, out, 4096, 1)
    check(actual["returncode"] == 0, "real short EOF")
    short_data = validate(runner, short, out, 4096, 1, actual["pid"], require_cohort=False)
    check(integer(short_data["run"]["complete_analyzer_cohorts"], "short cohorts") == 0, "no synthetic padded window")
    receipts.append({"path": str((out/"streaming-pcm-capacity.json").resolve()),
                     "sha256": sha256(out/"streaming-pcm-capacity.json"), "producer_pid": actual["pid"],
                     "command": actual["command"], "complete_analyzer_cohorts": "0"})
    invalid = root/"invalid"
    rejected = invoke(runner, wav, invalid, 4096, 1, ("--runtime-stats",))
    check(rejected["returncode"] != 0, "invalid observer policy refuses")
    if (invalid/"streaming-pcm-capacity.json").exists():
        partial = read(invalid/"streaming-pcm-capacity.json")
        check(partial["schema"] == "rhythm-streaming-pcm-capacity.v1" and partial["run"]["complete"] is False and
              partial["run"]["processing_status"] != "complete" and partial["run"]["incomplete_reasons"],
              "an honest partial refusal cannot masquerade as a complete run")
    report = {"schema": "rhythm-streaming-capacity-validation.v1", "passed": True, "receipts": receipts,
              "driver_host": platform.platform(), "driver_python": platform.python_version(),
              "software_package_identity": None, "software_package_identity_reason": "not_a_loaded_dependency_inventory",
              "scope": "paced_prepared_producer_plus_minimal_synchronous_sink",
              "limitations": "reported minimal20counter/identity/process-resource contract only; no hiddenRAW/materialization/noallocation or controlled-clock full20parity proof from JSON, no maximum throughput, fullJ/quality, hardMmax, generalconsumer/teardown/switch or MCU acceptance"}
    (root/"validation.json").write_text(json.dumps(report, indent=2, allow_nan=False)+"\n", encoding="utf-8")
    print(json.dumps({"passed": True, "report": str((root/"validation.json").resolve())}))


if __name__ == "__main__":
    main()
