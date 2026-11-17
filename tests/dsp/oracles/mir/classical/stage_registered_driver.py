"""Independent public Rubber Band curve and Aubio peakpicker stage captures."""
import os
from pathlib import Path
import subprocess

import stage_cbor as shared
from reference_parity import CaptureError
from mir_originals.run_native_cases import native_environment

ARCHIVE = "mir-f-classical-public-gap-v1"
MANIFEST_SHA256 = "58041d4e0ca301bfedb1a7241ec8a4dfcbe940ffe21e53be970b1f43574b86d6"
CODEC = "tests/platform/mir_reference_cli_tests.py"


def action(method, inputs, call, transport, shared):
    name = call["event"]
    if name in ("reset","recreate"):
        shared.check(not call["inputs"], "Lifecycle action unexpectedly carries input")
        return [name]
    if name == "eof":
        shared.check(not call["inputs"], "EOF unexpectedly carries input")
        return ["end_of_stream",[],None]
    shared.check(name == "continue" and set(inputs) == set(call["inputs"]), f"{method} named inputs differ")
    return ["continue", [[key,shared.wire_value(inputs[key],value,transport)] for key,value in call["inputs"].items()], None]


def assertions(thunks, message):
    if not all(thunks):
        raise ValueError(message)


def encode(reference, transport, shared):
    kind = reference["kind"]
    settings = [[key,[tag,transport.F32(value) if tag == "float32" else value]]
                for key,(tag,value) in sorted(reference["settings"].items())]
    actions = [action(kind,reference["input_types"],row,transport,shared) for row in reference["calls"]]
    document = ["mir_reference_request",1,kind,settings,actions]
    return transport.encode(document),settings,actions


def compare_step(actual, expected, action_name, request, policies, transport, shared):
    assertions((actual[0] == action_name,actual[1] == [action_name,"ok","",""]),f"Wrong {action_name} lifecycle status")
    shared.compare_outputs(actual,expected["outputs"],request["output_types"],policies,transport)
    fields = transport.all_outputs(actual)
    for name,value in expected["outputs"].items():
        if policies[name].get("exact_nonzero"):
            shared.check((value != 0) == (fields[name][1] != 0),f"Exact {name} presence differs")


def compare(result, request, expected, settings, actions, transport, shared):
    prefix,version,defaults,schema,echo,steps,status = transport.decode(result.stdout)
    assertions((prefix == "mir_reference_result",version == 1,
                defaults[0] == schema[0] == request["kind"],echo == settings,
                len(steps) == len(actions),status == [actions[-1][0],"ok","",""]), "Wrong registered response")
    for actual,source,action_row in zip(steps,expected["calls"],actions,strict=True):
        compare_step(actual,source,action_row[0],request,expected["policies"],transport,shared)


def fixture(root, case, entry):
    files = [shared.checked(root, entry[name]) for name in ("request", "expected", "original_proof")]
    request, expected, proof = map(shared.read, files)
    shared.check(request["id"] == expected["id"] == entry["id"] == case["id"], "F fixture identity differs")
    shared.check(request["kind"] == entry["kind"] == case["kind"], "F fixture method differs")
    shared.check(set(request["output_types"]) == set(expected["policies"]) == set(case["expected_fields"]),
                 "F fixture typed field or policy membership differs")
    shared.check(case["original"] == {"path": ARCHIVE + "/" + entry["original_proof"]["path"],
                                     "sha256": entry["original_proof"]["sha256"]}, "F original reference differs")
    shared.check(all(a["event"] == b["event"] for a, b in zip(request["calls"], expected["calls"], strict=True)),
                 "F fixture action order differs")
    if "original" in proof:
        shared.check(proof["original"]["source_revision"] == case["source_pin"], "F original source pin differs")
    else:
        shared.check(proof["pin"]["sha256"] == case["original_pin_sha256"], "F Aubio original source pin differs")
    return request, expected


def compare_saved(result, case, request, expected, settings, actions, transport, evidence):
    try:
        shared.check(result.returncode == 0, f"Native exit {result.returncode}")
        compare(result, request, expected, settings, actions, transport, shared)
    except (ValueError, TypeError, KeyError, IndexError) as error:
        return {"status": "FAIL", "evidence": evidence, "outputs": {}, "reason": str(error)}
    outputs = {name: {"dtype": request["output_types"][name], "policy": expected["policies"][name]}
               for name in case["expected_fields"]}
    return {"status": "PASS", "outputs": outputs, "evidence": evidence}


def run_capture(context, case, entry, request, expected, binary, binary_sha, transport, environment):
    directory = context.output / case["id"]
    directory.mkdir()
    data = directory / "request.cbor"
    wire, settings, actions = encode(request, transport, shared)
    data.write_bytes(wire)
    argv = [str(binary), "--run", str(data)]
    evidence = {"argv": argv, "request_sha256": shared.sha256(data), "binary_sha256": binary_sha,
                "original_proof": entry["original_proof"]}
    try:
        result = shared.execute(binary, binary_sha, environment, data, argv)
        evidence["timed_out"] = False
    except subprocess.TimeoutExpired as error:
        result = subprocess.CompletedProcess(argv, -1, error.stdout or b"", error.stderr or b"")
        evidence["timed_out"] = True
    result_path, stderr_path = directory / "result.cbor", directory / "stderr.log"
    result_path.write_bytes(result.stdout)
    stderr_path.write_bytes(result.stderr)
    evidence.update(returncode=result.returncode, result=shared.sha256(result_path), stderr=shared.sha256(stderr_path))
    context.write_json(directory / "execution.json", evidence)
    return compare_saved(result, case, request, expected, settings, actions, transport, evidence)


def compare_batch(context, cases):
    root = context.oracle_root / ARCHIVE
    manifest = shared.checked(root, {"path": "manifest.json", "sha256": MANIFEST_SHA256})
    package = shared.read(manifest)
    shared.checked(root, package["inventory"])
    entries = {row["id"]: row for row in package["cases"]}
    shared.check(len(entries) == len(package["cases"]), "Duplicate classical stage fixture")
    binary = context.binary(cases[0]["observer"])
    transport = shared.codec(context.snapshot.parent / CODEC)
    binary_sha = shared.sha256(binary)
    runtime = Path(os.environ["MIR_EQUIVALENCE_RUNTIME_BIN"]).resolve(strict=True)
    environment = native_environment([binary.parent, runtime])
    results = {}
    for case in cases:
        try:
            shared.check(case["observer"] == binary.name, "Fixture observer differs")
            entry = entries[case["id"]]
            request, expected = fixture(root, case, entry)
            results[case["id"]] = run_capture(context, case, entry, request, expected,
                                              binary, binary_sha, transport, environment)
        except (CaptureError, OSError, ValueError, KeyError, TypeError) as error:
            results[case["id"]] = {"status": "BLOCKED", "outputs": {}, "blocker": str(error)}
    return results
