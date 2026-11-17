"""Typed request, provenance and comparison helpers for the stage fixtures."""
import hashlib
import importlib.util
import json
import math
from pathlib import Path
import struct
import subprocess
import sys

CODEC_SHA256 = "07ea65b9abb70b0ecd012b9bc0f802cc6eaab3662369eaba31b45d6afe5f7c76"
TYPES = {"Float32": "float32", "Float64": "float64", "Int32": "int32", "UInt32": "uint32", "Utf8": "utf8", "None": "none",
         "Float32Vector": "float32_vector", "Float64Vector": "float64_vector", "Int32Vector": "int32_vector",
         "Utf8Vector": "utf8_vector", "Float32Matrix": "float32_ragged", "Float64Matrix": "float64_ragged",
         "Int32Matrix": "int32_ragged", "EventGroups": "event_groups"}
STREAMS = {"compressor", "cqt", "em", "resampler", "log_spectrum", "pipeline", "chordino", "tuning"}
INTEGER_SETTINGS = {"type", "sampleRate", "sourceRate", "targetRate", "block", "step"}


def check(condition, reason):
    if not condition:
        raise ValueError(reason)


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def checked(root, row):
    path = (root / row["path"]).resolve(strict=True)
    check(path.is_relative_to(root), f"Artifact left archive: {path}")
    check(sha256(path) == row["sha256"], f"Artifact changed: {path}")
    return path


def read(path):
    return json.loads(path.read_bytes())


def codec(path):
    check(sha256(path) == CODEC_SHA256, "CBOR transport helper differs from registered source")
    spec = importlib.util.spec_from_file_location("mir_reference_cli_tests", path)
    module = importlib.util.module_from_spec(spec)
    sys.dont_write_bytecode = True
    spec.loader.exec_module(module)
    return module


def rounded32(value):
    return struct.unpack(">f", struct.pack(">f", value))[0]


def map_floats(value, convert):
    if isinstance(value, list):
        return [map_floats(part, convert) for part in value]
    return convert(value)


def wire_value(kind, value, transport):
    tag = TYPES[kind]
    if tag.startswith("float32"):
        value = map_floats(value, transport.F32)
    if tag.startswith("float64"):
        value = map_floats(value, float)
    return [tag, value]


def setting(kind, name, value, transport):
    if type(value) is bool:
        return [name, ["bool", value]]
    if name in {"snr", "bandwidth"}:
        return [name, ["float64", float(value)]]
    if name in INTEGER_SETTINGS and not (name == "sampleRate" and kind.startswith("mir.nnls_chroma.")):
        return [name, ["int64", int(value)]]
    return [name, ["float32", transport.F32(rounded32(value))]]


def action(method, inputs, call, transport):
    event = call["event"]
    if event == "reset":
        return ["reset"]
    if event == "eof":
        return ["end_of_stream", [], None]
    check(event == "continue", f"Unexpected source action {event}")
    tag = "continue" if method.rsplit(".", 1)[1] in STREAMS else "batch_complete"
    return [tag, [[name, wire_value(inputs[name], value, transport)] for name, value in call["inputs"].items()], None]


def request_bytes(request, transport):
    method = request["kind"]
    settings = [setting(method, key, value, transport) for key, value in request["settings"].items()]
    actions = [action(method, request["input_types"], call, transport) for call in request["calls"]]
    return transport.encode(["mir_reference_request", 1, method, settings, actions]), [row[0] for row in actions]


def compare_value(actual, expected, policy, scalar, transport, location):
    if isinstance(expected, list):
        check(type(actual) is list and len(actual) == len(expected), f"{location} shape differs")
        for index, (observed, reference) in enumerate(zip(actual, expected)):
            compare_value(observed, reference, policy, scalar, transport, f"{location}[{index}]")
        return
    check(type(actual) is scalar, f"{location} value type differs")
    if scalar is transport.F32:
        expected = rounded32(expected)
    if policy["mode"] == "exact":
        check(actual == expected, f"{location} {actual!r} differs from {expected!r}")
        return
    check(policy["mode"] == "continuous" and math.isfinite(actual) and math.isfinite(expected),
          f"{location} invalid numerical policy or value")
    limit = policy["absolute"] + policy["relative"] * abs(expected)
    check(abs(actual - expected) <= limit, f"{location} {actual!r} differs from {expected!r} at limit {limit}")


def compare_groups(actual, expected, policy, transport, location):
    check(type(actual) is list and len(actual) == len(expected), f"{location} group presence differs")
    for group, reference in zip(actual, expected):
        check(len(group) == 2 and type(group[0]) is int and group[0] == reference[0], f"{location} group ID differs")
        check(len(group[1]) == len(reference[1]), f"{location}[{group[0]}] row count differs")
        for item, origin in zip(group[1], reference[1]):
            timestamp = origin[1] if origin[0] else None
            duration = origin[3] if origin[2] else None
            check(len(item) == 4 and item[0] == timestamp and item[1] == duration and item[3] == origin[5],
                  f"{location}[{group[0]}] timestamp, duration, presence or label differs")
            for time in item[:2]:
                check(time is None or all(type(part) is int for part in time), f"{location} time dtype differs")
            compare_value(item[2], origin[4], policy["values"], transport.F32, transport, location)


def compare_outputs(actual, expected, types, policies, transport):
    rows = transport.all_outputs(actual)
    check(len(rows) == len(actual[3]) and set(rows) == set(expected), "Output port set differs")
    for name, value in expected.items():
        tag, payload, axes = rows[name]
        check(tag == TYPES[types[name]] and axes == [], f"{name} dtype or axes differ")
        if tag == "event_groups":
            compare_groups(payload, value, policies[name], transport, name)
            continue
        scalar = (transport.F32 if tag.startswith("float32") else float if tag.startswith("float64")
                  else int if tag.startswith(("int32","uint32")) else str if tag.startswith("utf8") else type(None))
        compare_value(payload, value, policies[name], scalar, transport, name)


def compare_response(payload, request, expected, actions, transport):
    response = transport.decode(payload)
    check(response[:2] == ["mir_reference_result", 1] and len(response) == 7, "Unexpected runner response")
    defaults, configured, settings, steps, status = response[2:]
    check(defaults[0] == configured[0] == request["kind"], "Native descriptor kind differs")
    check(settings == [setting(request["kind"], k, v, transport) for k, v in sorted(request["settings"].items())],
          "Native settings differ from explicit request")
    check(status == [actions[-1], "ok", "", ""] and len(steps) == len(actions), "Native lifecycle failed")
    for index, (step, action_name, origin) in enumerate(zip(steps, actions, expected["calls"])):
        check(step[0] == action_name and step[1] == [action_name, "ok", "", ""], f"Action {index} status differs")
        try:
            compare_outputs(step, origin["outputs"], request["output_types"], expected["policies"], transport)
        except ValueError as error:
            raise ValueError(f"Action {index} ({action_name}): {error}") from error


def source_rows(root, row):
    request = read(checked(root, row["request"]))
    expected = read(checked(root, row["expected"]))
    original = read(checked(root, row["original_stdout"]))
    profile = read(checked(root, row["profile"]))
    provenance = read(checked(root, row["original_execution"]))
    case = next(item for item in profile if item["id"] == row["id"])
    check(request["id"] == expected["id"] == row["id"] == case["id"], "Original case identities differ")
    check(request["kind"] == row["kind"] == case["kind"] and request["settings"] == case["settings"]
          and request["input_types"] == case["inputs"] and request["output_types"] == case["outputs"], "Public profile differs")
    check(expected["policies"] == case["policies"], "Predeclared field policies differ")
    check(request["calls"] == [{k: item[k] for k in ("event", "inputs")} for item in original],
          "Native request differs from original inputs/order")
    check(expected["calls"] == [{k: item[k] for k in ("event", "outputs")} for item in original],
          "Expected values differ from original output bytes")
    check(provenance["returncode"] == 0 and Path(provenance["argv"][0]).name == Path(row["original_binary"]["path"]).name and provenance["argv"][1:] == [row["producer_arg"]], "Original command differs")
    for key, member in {"stdout":"original_stdout", "stderr":"original_stderr", "build":"original_build",
                        "profile":"profile", "producer":"original_binary"}.items():
        checked(root, row[member])
        check(provenance[key]["sha256"] == row[member]["sha256"], f"Original execution identity differs for {key}")
    return request, expected


def execute(exe, native_hash, environment, request_path, command):
    check(sha256(exe) == native_hash, "Native executable bytes changed")
    result = subprocess.run(command, cwd=request_path.parent, env=environment, capture_output=True, timeout=60)
    check(sha256(exe) == native_hash, "Native executable changed during execution")
    return result
