"""Compare seeded public FrameCutter calls with original scheduler output."""
import json
import os
from pathlib import Path

import numpy as np
from reference_parity import Axis, execute_reference, record_from_json
from mir_originals._commands import verify_exact_argv
from mir_originals._snapshot import verify_snapshot
from mir_originals.run_native_cases import native_environment
from mir_originals.typed_observer import seal_typed_outputs

import registered_driver as essentia


SILENCE_LEVEL = np.float32(1e-10)
EMPTY = np.asarray([], dtype=np.float32)
ENTROPY = "MIR_TEST_ESSENTIA_ENTROPY"


def original_frames(context, case):
    directory, request, capture, outputs = essentia.archived_reference(context, case)
    signal = request["inputs"]["signal"]
    options = request["parameter_args"]
    words = [options[i:i + 4] for i in range(0, len(options), 4)]
    required = ["--parameter", "silentFrames", "string", "noise"]
    essentia.require(words.count(required) == 1
                     and all(len(row) == 4 and row[0] == "--parameter" for row in words),
                     "Original FrameCutter did not use the streaming noise contract")
    presence = essentia.membership(essentia.checked(directory, capture["presence"]))
    essentia.require(presence == [(0, "compute", 0, {"frame": "float32_ragged"})],
                     "Original streaming observer did not publish a typed frame aggregate")
    frames, offsets = record_from_json(outputs["compute"]["frame"]).load(directory)
    pcm = np.fromfile(essentia.checked(directory, signal), dtype="<f4")
    output = [frames[int(a):int(b)] for a, b in zip(offsets[:-1], offsets[1:], strict=True)]
    essentia.require(output and all(values.dtype == np.dtype("<f4") for values in output),
                     "Independent source has no Float32 frames")
    input_paths = essentia.payload_paths(request["inputs"], directory)
    inputs = essentia.input_argv(request["input_args"], input_paths)
    settings = [value for row in words if row != required for value in row]
    return request, capture, (output, pcm), (inputs, settings)


def clock_word(case, request, capture):
    seed = case["entropy_word"]
    essentia.require(type(seed) is int and 0 <= seed <= 2**32 - 1, "Invalid test entropy word")
    expected = {ENTROPY: str(seed)}
    essentia.require(int(request["entropy_word"]) == seed and int(capture["entropy_word"]) == seed
                     and request["test_env"] == capture["execution"]["test_env"] == expected,
                     "Original request or observation differs from the fixture entropy word")
    return seed


def make_command(binary, stem, inputs, settings, plan):
    request = stem.parent / "calls.txt"
    quoted = [json.dumps(word, ensure_ascii=False) for word in inputs]
    lines = [" ".join([action, *quoted]) if action == "compute" else action for action, _ in plan]
    request.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return [str(binary), "sequence", "FrameCutter.native_noise", str(stem), str(request), *settings]


def native_call(directory, stem, index):
    units = {"frame": (Axis("sample", "index"),)}
    records = seal_typed_outputs(stem.with_suffix(".call" + str(index)), units)
    essentia.require(set(records) == {"frame"}, "Native observer emitted an unexpected output")
    record = records["frame"]
    payload = record_from_json(record).load(directory)
    essentia.require(payload.dtype == np.dtype("<f4") and payload.ndim == 1,
                     "Native FrameCutter port is not a Float32 vector")
    return record, payload


def classify_samples(actual, reference, stock):
    if actual.shape != reference.shape:
        return False, None
    if not actual.size:
        return True, 0.
    if stock:
        supported = np.isfinite(actual).all() and np.all(np.abs(actual) <= SILENCE_LEVEL)
        return bool(supported and np.any(actual != 0)), float(np.max(np.abs(actual)))
    error = float(np.max(np.abs(actual.astype(np.float64) - reference)))
    return actual.tobytes() == reference.tobytes(), error


def compare_plan(directory, stem, plan, stock):
    membership = essentia.membership(stem.with_suffix(".presence"))
    expected = [(i, {"compute": "0", "eof": "2"}.get(action, action), 0,
                 {"frame": "float32_vector"} if action == "compute" else {})
                for i, (action, _) in enumerate(plan)]
    entries = []
    for index, (action, reference) in enumerate(plan):
        if action != "compute":
            continue
        record, actual = native_call(directory, stem, index)
        match, error = classify_samples(actual, reference, stock)
        entries.append({"call": index, "record": record, "passed": match,
                        "max_absolute_error" if not stock else "peak_noise": error,
                        "nonzero_samples": int(np.count_nonzero(actual)),
                        "positive_samples": int(np.count_nonzero(actual > 0)),
                        "negative_samples": int(np.count_nonzero(actual < 0))})
    passed = membership == expected and all(item["passed"] for item in entries)
    return {"passed": passed, "membership": membership, "expected_membership": expected, "frames": entries}


def run_plan(context, parent, observer, inputs, settings, plan, seed=None):
    binary = context.binary(observer)
    proof = verify_snapshot(context.snapshot, binary)
    parent.mkdir()
    stem = parent / "native"
    argv = make_command(binary, stem, inputs, settings, plan)
    runtime = Path(os.environ["MIR_EQUIVALENCE_RUNTIME_BIN"])
    env = native_environment([runtime])
    if seed is not None:
        env[ENTROPY] = str(seed)
    current = execute_reference(argv, parent, env, 90).to_json()
    context.write_json(parent / "execution.json", {**current, "test_entropy_word": seed})
    details = {"execution": current, "unique_observer": proof["bound_binary"], "test_entropy_word": seed}
    if current["returncode"] != 0 or current["timed_out"]:
        return {**details, "passed": False}
    verify_exact_argv(proof, current, binary, argv)
    return {**details, **compare_plan(parent, stem, plan, seed is None)}


def complete_plan(frames):
    return [*(("compute", frame) for frame in frames), ("compute", EMPTY), ("eof", None)]


def repeat_plan(reference):
    first = [("compute", row) for row in reference[:3]]
    continuation = [("compute", row) for row in reference[3:6]]
    return [*first, ("reset", None), *continuation, ("recreate", None), *first, ("eof", None)]


def compare(context, case):
    request, capture, (frames, pcm), (inputs, settings) = original_frames(context, case)
    seed = clock_word(case, request, capture)
    context.output.mkdir()
    evidence = {"original": case["original"], "entropy_word": seed,
                "complete": run_plan(context, context.output / "complete", case["observer"],
                                     inputs, settings, complete_plan(frames), seed)}
    if case.get("check_lifecycle"):
        essentia.require(pcm.size and not np.any(pcm) and len(frames) >= 6,
                         "Reset projection requires zero input and six complete source draws")
        evidence["lifecycle"] = run_plan(context, context.output / "lifecycle", case["observer"],
                                         inputs, settings, repeat_plan(frames), seed)
        short = [*(("compute", row) for row in frames[:3]), ("eof", None)]
        evidence["unwrapped"] = run_plan(context, context.output / "unwrapped", case["unwrapped_observer"],
                                         inputs, settings, short)
    compared = [value for value in evidence.values() if isinstance(value, dict) and "passed" in value]
    passed = all(value["passed"] for value in compared)
    outputs = {"frame": {"passed": passed, "source_frame_count": len(frames),
                         "finite_values": sum(row.size for row in frames),
                         "mismatches": sum(not entry["passed"] for value in compared
                                           for entry in value.get("frames",[])),
                         "max_absolute_error": max((item["max_absolute_error"]
                                                    for value in compared for item in value.get("frames",[])
                                                    if item.get("max_absolute_error") is not None), default=None)}}
    return {"status": "PASS" if passed else "FAIL", "outputs": outputs, "evidence": evidence}
