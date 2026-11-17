"""Compare each Essentia registration with its sealed upstream observation."""
import json
import os
from pathlib import Path

import numpy as np
from reference_parity import Axis, CaptureError, RaggedRecord, StringRecord, Tolerance
from reference_parity import compare_value, digest, execute_reference, read_json, record_from_json
from mir_originals._commands import verify_exact_argv
from mir_originals._snapshot import verify_snapshot
from mir_originals.run_native_cases import native_environment
from mir_originals.typed_observer import seal_typed_outputs


def require(condition, message):
    if not condition:
        raise CaptureError(message)


def checked(root, artifact):
    path = (root / artifact["path"]).resolve()
    require(path.is_relative_to(root.resolve()), f"Artifact leaves archive: {path}")
    require(digest(path) == artifact["sha256"], f"Changed artifact: {path}")
    return path


def payload_paths(record, root):
    if isinstance(record, dict) and "path" in record and "sha256" in record:
        path = checked(root, record)
        return {path.name: path}
    result = {}
    children = record.values() if isinstance(record, dict) else record if isinstance(record, list) else ()
    for child in children:
        for name, path in payload_paths(child, root).items():
            require(name not in result or result[name] == path, f"Ambiguous archive member: {name}")
            result[name] = path
    return result


def input_argv(arguments, files):
    return [str(files.get(Path(word).name, word)) if Path(word).is_absolute() else word for word in arguments]


def derived_input(path, expected):
    if not path.exists():
        path.write_bytes(expected)
    require(path.read_bytes() == expected, f"Derived input differs: {path}")


def full_argv(binary, method, request, directory, prefix):
    settings = input_argv(request["parameter_args"], payload_paths(request.get("parameter_files", {}), directory))
    if request["sequence"] is None:
        paths = payload_paths(request["inputs"], directory)
        return [str(binary), method, str(prefix), *input_argv(request["input_args"], paths), *settings]
    sequence = checked(directory, request["sequence_file"])
    rows = []
    for call in request["sequence"]:
        values = input_argv(call["args"], payload_paths(call["inputs"], directory))
        rows.append(" ".join([call["action"], *(json.dumps(value, ensure_ascii=False) for value in values)]))
    require(len(sequence.read_text(encoding="utf-8").splitlines()) == len(rows), "Original ordered call count changed")
    calls = prefix.parent / "calls.txt"
    derived_input(calls, ("\n".join(rows) + "\n").encode().replace(b"\n", os.linesep.encode()))
    return [str(binary), "sequence", method, str(prefix), str(calls), *settings]


def seal(prefix, reference):
    axes = {}
    rows = {}
    for name, item in reference.items():
        record = record_from_json(item)
        if isinstance(record, StringRecord):
            record = record.data
        if isinstance(record, RaggedRecord):
            rows[name] = record.row_axis
            record = record.values
        axes[name] = record.axes
    return seal_typed_outputs(prefix, axes, rows)


def payload(record, root):
    value = record_from_json(record)
    loaded = value.load(root)
    return loaded[0] if isinstance(value, RaggedRecord) else loaded


def compare_fields(actual, reference, native_root, original_root, policies, exact_masks):
    require(set(actual) == set(reference) == set(policies), "Different output field inventory")
    results = {}
    for name, expected in reference.items():
        policy = Tolerance(**policies[name])
        observed = actual[name]
        left, right = (payload(observed, native_root), payload(expected, original_root))
        outcome = compare_value(observed, native_root, expected, original_root, policy)
        if isinstance(left, np.ndarray) and isinstance(right, np.ndarray) and left.dtype.kind == right.dtype.kind == "f":
            if policy.mode == "exact":
                outcome["bits_match"] = left.tobytes() == right.tobytes()
                outcome["passed"] &= outcome["bits_match"]
            elif exact_masks:
                outcome["zero_and_sign_match"] = bool(
                    np.array_equal(left == 0, right == 0) and np.array_equal(np.signbit(left), np.signbit(right))
                )
                outcome["passed"] &= outcome["zero_and_sign_match"]
        results[name] = outcome
    return results


TYPES = ("float32", "int32", "bool", "utf8", "float32_vector", "float32_ragged",
         "int32_vector", "utf8_vector", "complex32_vector")


def membership(path):
    result = []
    for line in path.read_text(encoding="utf-8").splitlines():
        number, action, status, count, *fields = line.split()
        named = dict(word.split(":", 1) for word in fields)
        require(len(fields) == len(named) == int(count), "Missing or duplicate output membership")
        typed = {name: TYPES[int(value)] if value.isdigit() else value for name, value in named.items()}
        result.append((int(number), action, int(status), typed))
    return result


def assert_membership(request, original, native):
    calls = request["sequence"]
    actions = ["compute"] if calls is None else [call["action"] for call in calls]
    if calls is None and native[-1:] == [(len(actions), "2", 0, {})]:
        native = native[:-1]
    if len(original) != len(native) or len(actions) != len(native):
        return False
    for index, (expected, actual, action) in enumerate(zip(original, native, actions)):
        if expected[0] != index or actual[0] != index or expected[2:] != actual[2:] or actual[2] != 0:
            return False
        if action == "compute" and (expected[1] != "compute" or actual[1] not in ("0", "1", "compute")):
            return False
        if action == "eof" and (expected[1] != "transport_close_no_source_API" or actual[1] != "2"):
            return False
        if action in ("reset", "recreate") and (expected[1] != action or actual[1] != action):
            return False
    return True


def legacy_argv(binary, request, raw, directory, prefix):
    source = raw["execution"]["argv"]
    method = request["identity"]["method"]
    arguments = input_argv(source[3:], payload_paths(request["inputs"], directory))
    if method == "FFT":
        arguments = ["frame" if word == "frameReal" else word for word in arguments]
    if method == "FFTC":
        paths = payload_paths(request["inputs"], directory)
        real = paths[Path(request["inputs"]["frameReal"]["path"]).name].read_bytes()
        imag = paths[Path(request["inputs"]["frameImag"]["path"]).name].read_bytes()
        require(len(real) == len(imag), "Complex component shape mismatch")
        frame = prefix.parent / "frame.complex32"
        derived_input(frame, b"".join(r + i for r, i in zip(
            (real[n:n + 4] for n in range(0, len(real), 4)),
            (imag[n:n + 4] for n in range(0, len(imag), 4)))))
        full = request["settings"]["parameters"].get("negativeFrequencies", ["bool", False])[1]
        arguments = ["--complexvector", "frame", str(frame), "--parameter", "negativeFrequencies", "bool", str(full).lower()]
    return [str(binary), method, str(prefix), *arguments]


def archived_reference(context, case):
    original = checked(context.oracle_root, case["original"])
    request_path = checked(context.oracle_root, case["request"])
    build_path = checked(context.oracle_root, case["source_build"])
    binary_path = checked(context.oracle_root, case["source_binary"])
    raw, request, build = (read_json(path) for path in (original, request_path, build_path))
    directory = original.parent
    run = raw["execution"]
    require(raw["status"] == "available" and run["returncode"] == 0 and run["timed_out"] is False, "Original capture unsuccessful")
    require(build["complete"] and build["revision"] == case["source_pin"], "Original build pin changed")
    require(run["binary_sha256"] == build["binary"]["sha256"] == case["source_binary"]["sha256"], "Original executable identity changed")
    require(Path(run["argv"][0]).name == binary_path.name and Path(build["binary"]["path"]).name == binary_path.name, "Different original executable name")
    require(raw["source_proof"]["manifest_sha256"] == case["source_build"]["sha256"], "Original build binding changed")
    require(raw["settings_sha256"] == request["settings_sha256"], "Original settings binding changed")
    if case["format"] == "full":
        require(request["revision"] == case["source_pin"] and request["method"] == case.get("source_method", case["method"]), "Original method/pin changed")
        require(raw["case_sha256"] == case["request"]["sha256"] and run["argv"] == request["original_argv"], "Original request/whole argv changed")
        require(request["source_proof"] == raw["source_proof"] and request["policy_before_native_residuals"], "Original source or policy binding changed")
        for path in case.get("authorities", []):
            checked(context.oracle_root, path)
        for call in [request, *(request["sequence"] or [])]:
            payload_paths(call["inputs"], directory)
        outputs = raw["outputs"]
    else:
        require(raw["identity"] == request["identity"] and request["identity"]["revision"] == case["source_pin"]
                and request["identity"]["method"] == case["method"], "Original stage identity changed")
        require(raw["inputs"] == request["inputs"] and run["argv"][1] == case["method"], "Original stage invocation changed")
        outputs = {"compute": raw["outputs"]}
    for fields in outputs.values():
        require(set(fields) == set(case["expected_fields"]), "Original output field contract changed")
        payload_paths(fields, directory)
    if request.get("noise_gate"):
        gate = read_json(checked(context.oracle_root, case["noise_gate"]))["cases"][request["noise_gate"]]
        require(gate["input_records"]["signal"]["sha256"] == request["inputs"]["audio"]["sha256"]
                and gate["frame_count"] > 2
                and gate["minimum_source_observed_frame_power"] > gate["sealed_pre_native_power_gate"] == 1e-5,
                "KeyExtractor input has no controlled source-noise gate")
        require(gate["parameters"] == {name: ["int", int(request["parameters"].get(name, ["int", 4096])[1])]
                                        for name in ("frameSize", "hopSize")}, "KeyExtractor gate uses different geometry")
    return directory, request, raw, outputs


def observation_arguments(case, directory, request, raw, prefix, binary):
    original_groups = None
    if case["format"] == "full":
        argv = full_argv(binary, case["method"], request, directory, prefix)
        policies = request["policies"]
        original_groups = membership(checked(directory, raw["presence"]))
    else:
        argv = legacy_argv(binary, request, raw, directory, prefix)
        policies = {field["name"]: field["tolerance"] for field in request["outputs"]}
    return argv, policies, original_groups


def compare_observation(context, case, reference, binary, arguments, run):
    directory, request, raw, expected = reference
    argv, policies, original_groups = arguments
    prefix = context.output / "native"
    native_snapshot = verify_snapshot(context.snapshot, binary)
    require(list(run["argv"]) == argv and run["binary_sha256"] == native_snapshot["bound_binary"]["sha256"],
            "Native invocation or executable identity changed")
    if run["returncode"] != 0 or run["timed_out"]:
        return {"status": "FAIL", "evidence": {"original": case["original"], "native_execution": run}, "outputs": {}}
    proof = verify_exact_argv(native_snapshot, run, binary, argv)
    native_groups = membership(prefix.with_suffix(".presence"))
    if case["format"] == "full":
        presence = assert_membership(request, original_groups, native_groups)
    else:
        presence = len(native_groups) in (1, 2) and native_groups[0][0:3] in ((0, "1", 0), (0, "0", 0))
        if len(native_groups) == 2:
            presence &= native_groups[1] == (1, "2", 0, {})
    outputs = {name: {} for name in case["expected_fields"]}
    comparisons = {}
    for call, records in expected.items():
        actual = seal(prefix if call == "compute" else prefix.with_suffix(".call" + call), records)
        comparisons[call] = compare_fields(actual, records, context.output, directory, policies,
                                           request.get("exact_nonzero_and_sign_masks", False))
        for name in records:
            outputs[name][call] = actual[name]
    passed = presence and bool(comparisons) and all(
        comparison["passed"] for call in comparisons.values() for comparison in call.values())
    return {"status": "PASS" if passed else "FAIL", "outputs": outputs, "evidence": {
        "original": case["original"], "request": case["request"], "original_build": case["source_build"],
        "native_binary": proof["bound_binary"], "native_execution": run, "matching_membership": presence,
        "comparison": comparisons, "policies": policies}}



def compare(context, case):
    if case["mode"] in ("missing", "withdrawn-source-ub"):
        return {"status": "BLOCKED", "blocker": case["blocker"], "outputs": {}}
    reference = archived_reference(context, case)
    directory, request, raw, _ = reference
    context.output.mkdir()
    binary = context.binary(case["observer"])
    arguments = observation_arguments(case, directory, request, raw, context.output / "native", binary)
    runtime = os.environ.get("MIR_EQUIVALENCE_RUNTIME_BIN")
    environment = native_environment([Path(runtime)] if runtime else [])
    run = execute_reference(arguments[0], context.output, environment, 120).to_json()
    context.write_json(context.output / "native-execution.json", run)
    return compare_observation(context, case, reference, binary, arguments, run)
