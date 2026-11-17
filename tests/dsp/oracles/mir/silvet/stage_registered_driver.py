"""Durable adapter for the independent Silvet/Chordino stage archive."""
import os
from pathlib import Path
import subprocess

from reference_parity import CaptureError
from stage_cbor import check, checked, codec, compare_response, execute, read, request_bytes, sha256, source_rows
from run_audit import member

ARCHIVE = "mir-e-stage-parity-v1"
MANIFEST = "ce31c913ffaa5239329fef73bfa62b60871613d16ff98bab8d76e5b311915d50"
CODEC = "tests/platform/mir_reference_cli_tests.py"


def source(root, case, originals, archive=ARCHIVE):
    row = originals[case["id"]]
    check(row["kind"] == case["kind"] and row["source_pin"] == case["source_pin"], "Source method or pin differs")
    original = row["original_stdout"]
    check(case["original"] == {"path": archive + "/" + original["path"], "sha256": original["sha256"]},
          "Registered source reference differs from the sealed original bytes")
    request, expected = source_rows(root, row)
    check(set(case["expected_fields"]) == set(request["output_types"]), "Declared typed output fields differ")
    return request, expected, row


def runtime_environment(binary):
    runtime = Path(os.environ["MIR_EQUIVALENCE_RUNTIME_BIN"]).resolve(strict=True)
    env = {key: os.environ[key] for key in ("SystemRoot", "WINDIR", "TEMP", "TMP") if key in os.environ}
    env["PATH"] = os.pathsep.join((str(binary.parent), str(runtime), str(Path(env["SystemRoot"]) / "System32"),
                                 env["SystemRoot"]))
    return env


def save_capture(directory, result):
    response, stderr = directory / "result.cbor", directory / "stderr.log"
    response.write_bytes(result.stdout)
    stderr.write_bytes(result.stderr)
    return {"result": sha256(response), "stderr": sha256(stderr), "returncode": result.returncode,
            "timed_out": False}


def compare_saved(result, case, request, expected, actions, transport, evidence):
    try:
        check(result.returncode == 0, f"Native exit {result.returncode}")
        compare_response(result.stdout, request, expected, actions, transport)
    except (ValueError, TypeError, KeyError, IndexError) as error:
        return {"status": "FAIL", "outputs": {}, "reason": str(error), "evidence": evidence}
    outputs = {name: {"dtype": request["output_types"][name], "policy": expected["policies"][name],
                      "call_indices": [i for i, call in enumerate(expected["calls"]) if name in call["outputs"]]}
               for name in case["expected_fields"]}
    return {"status": "PASS", "outputs": outputs, "evidence": evidence}


def compare_case(context, case, archive, binary, binary_sha, transport, environment):
    bundle, originals, name = archive
    request, expected, row = source(bundle, case, originals, name)
    directory = context.output / case["id"]
    directory.mkdir()
    input_path = directory / "request.cbor"
    encoded, actions = request_bytes(request, transport)
    input_path.write_bytes(encoded)
    argv = [str(binary), "--run", str(input_path)]
    evidence = {"argv": argv, "original": row["original_stdout"], "original_execution": row["original_execution"],
                "native_binary_sha256": binary_sha, "request_sha256": sha256(input_path)}
    try:
        result = execute(binary, binary_sha, environment, input_path, argv)
    except subprocess.TimeoutExpired as error:
        result = subprocess.CompletedProcess(argv, -1, error.stdout or b"", error.stderr or b"")
        evidence.update(save_capture(directory, result), timed_out=True)
        context.write_json(directory / "execution.json", evidence)
        return {"status": "FAIL", "outputs": {}, "reason": "Native process timed out", "evidence": evidence}
    evidence.update(save_capture(directory, result))
    context.write_json(directory / "execution.json", evidence)
    return compare_saved(result, case, request, expected, actions, transport, evidence)


def source_archive(root, name, digest):
    bundle = member(root, name)
    manifest = checked(bundle, {"path": "manifest.json", "sha256": digest})
    rows = read(manifest)["cases"]
    originals = {row["id"]: row for row in rows}
    check(len(originals) == len(rows), "Duplicate original stage identity")
    return bundle, originals, name


def compare_batch(context, cases):
    binary = context.binary(cases[0]["observer"])
    binary_sha = sha256(binary)
    transport = codec(context.snapshot.parent / CODEC)
    environment = runtime_environment(binary)
    outcomes = {}
    archives = {}
    for case in cases:
        try:
            check(case["observer"] == binary.name, "Unequal stage observer closure")
            reference = case.get("archive", {"path": ARCHIVE, "manifest_sha256": MANIFEST})
            key = (reference["path"], reference["manifest_sha256"])
            if key not in archives:
                archives[key] = source_archive(context.oracle_root, *key)
            outcomes[case["id"]] = compare_case(context, case, archives[key], binary,
                                                 binary_sha, transport, environment)
        except (CaptureError, OSError, ValueError, KeyError, TypeError) as error:
            outcomes[case["id"]] = {"status": "BLOCKED", "outputs": {}, "blocker": str(error)}
    return outcomes
