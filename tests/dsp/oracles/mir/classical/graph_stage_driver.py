"""Replay pinned public stage operands through Registry and actual prepared GraphExecutor."""
from importlib.util import module_from_spec, spec_from_file_location
import os
from pathlib import Path
import subprocess

import stage_cbor as shared
import stage_registered_driver as classical


def silvet_driver():
    path = Path(__file__).resolve().parent.parent / "silvet/stage_registered_driver.py"
    spec = spec_from_file_location("mir_silvet_stage_registered_driver", path)
    driver = module_from_spec(spec)
    spec.loader.exec_module(driver)
    return driver


def silvet_source(context, case):
    driver = silvet_driver()
    root = context.oracle_root / driver.ARCHIVE
    manifest = shared.checked(root, {"path": "manifest.json", "sha256": driver.MANIFEST})
    rows = {row["id"]: row for row in shared.read(manifest)["cases"]}
    request, expected, _ = driver.source(root, case, rows)
    return request, expected


def source_operand(context, case, transport):
    if case["kind"] == "mir.aubio.peakpicker":
        root = context.oracle_root / classical.ARCHIVE
        reference = shared.checked(root, {"path": "manifest.json", "sha256": classical.MANIFEST_SHA256})
        entry, = (row for row in shared.read(reference)["cases"] if row["id"] == case["id"])
        request, expected = classical.fixture(root, case, entry)
        encoded, _, actions = classical.encode(request, transport, shared)
        events = [row[0] for row in actions]
        return encoded, events, events.count("continue"), expected["policies"]
    shared.check(case["kind"] == "mir.silvet.compressor", "Unsupported prepared source stage")
    request, expected = silvet_source(context, case)
    encoded, actions = shared.request_bytes(request, transport)
    samples = sum(len(call["inputs"].get("samples",[])) for call in request["calls"])
    return encoded, actions, samples, expected["policies"]


def capture(context, case):
    binary = context.binary(case["observer"])
    transport = shared.codec(context.snapshot.parent / classical.CODEC)
    encoded, actions, packets, policies = source_operand(context, case, transport)
    directory = context.output
    directory.mkdir()
    request = directory / "request.cbor"
    request.write_bytes(encoded)
    binary_sha = shared.sha256(binary)
    runtime = Path(os.environ["MIR_EQUIVALENCE_RUNTIME_BIN"]).resolve(strict=True)
    env = classical.native_environment([binary.parent, runtime])
    argv = [str(binary), str(request)]
    try:
        result = shared.execute(binary, binary_sha, env, request, argv)
    except subprocess.TimeoutExpired as error:
        result = subprocess.CompletedProcess(argv, -1, error.stdout or b"", error.stderr or b"")
    stdout, stderr = directory / "stdout.log", directory / "stderr.log"
    stdout.write_bytes(result.stdout)
    stderr.write_bytes(result.stderr)
    evidence = {"argv": argv, "binary_sha256": binary_sha, "request_sha256": shared.sha256(request),
                "stdout_sha256": shared.sha256(stdout), "stderr_sha256": shared.sha256(stderr),
                "result": result.returncode, "source_operand": case["original"], "source_registry_case": case["upstream"]}
    context.write_json(directory / "execution.json", evidence)
    if result.returncode:
        return {"status": "FAIL", "outputs": {}, "evidence": evidence}
    frames = actions.count("continue")
    expected = f"PASS {case['kind']} original_calls={frames} graph_packets={packets}"
    expected += f" restarts={actions.count('reset') + actions.count('recreate')}"
    expected += f" registry_eof={int('end_of_stream' in actions)}"
    shared.check(result.stdout.decode().strip() == expected, "Prepared route receipt differs")
    outputs = {name: {"policy": policies[name], "same_registry_values": True, "graph_packets": packets,
                      "original_calls": frames}
               for name in case["expected_fields"]}
    return {"status": "PASS", "outputs": outputs, "evidence": evidence}


def compare(context, case):
    comparison = capture(context, case)
    return {**comparison, "same_original_operands": case["original"],
            "evidence": {"actual_prepared_graph": comparison}, "registry_link_required": True}
