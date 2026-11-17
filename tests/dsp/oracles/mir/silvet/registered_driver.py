"""Same-input Silvet and Chordino typed event comparisons at the PCM boundary."""
import os
from pathlib import Path

from reference_parity import Tolerance, compare_value, digest, execute_reference, read_json
from mir_originals.run_native_cases import native_environment
from mir_originals._commands import verify_exact_argv
from mir_originals._snapshot import verify_snapshot
from mir_originals.run_vamp_originals import output_axes
from mir_originals.typed_observer import seal_typed_outputs
from presence_contract import validate_presence
from proof_adapter import PINS, expected_command, require, successful, validate_outputs


def checked(root, artifact):
    path = (root / artifact["path"]).resolve()
    require(path.is_relative_to(root.resolve()), f"Artifact leaves archive: {path}")
    require(digest(path) == artifact["sha256"], f"Changed artifact: {path}")
    return path


def reference(context, case):
    original = checked(context.oracle_root, case["original"])
    raw = read_json(original)
    library = raw["library"]
    require(library == case["library"] and case["source_pin"] == PINS[library][1], "Unexpected source family/pin")
    require(raw["status"] == "ORIGINAL_OUTPUTS" and raw["case_id"] == case["id"], "Wrong or unsuccessful original case")
    require(raw["settings"]["variant"] == case["variant"], "Original PCM profile differs")
    summary = read_json(checked(context.oracle_root, case["source_summary"]))
    rows = [row for row in summary["cases"] if row["case_id"] == case["id"]]
    require(len(rows) == 1 and rows[0]["sha256"] == case["original"]["sha256"]
            and rows[0]["status"] == raw["status"], "Original case not bound to sealed summary")
    build = read_json(checked(context.oracle_root, case["source_build"]))
    binary = checked(context.oracle_root, case["source_binary"])
    require(build["complete"] and build["library"] == library
            and build["source_authorities"]["plugin"]["revision"] == case["source_pin"], "Wrong original source closure")
    require(raw["build_proof"]["sha256"] == case["source_build"]["sha256"], "Original build attestation changed")
    execution = raw["execution"]
    successful(execution)
    require(execution["binary_sha256"] == build["binary"]["sha256"] == case["source_binary"]["sha256"]
            and Path(build["binary"]["path"]).name == binary.name, "Original source binary differs")
    old_case = Path(rows[0]["path"])
    require(execution["argv"] == expected_command(build["binary"]["path"], raw, old_case.parent, "original"),
            "Original whole command differs from sealed input/settings")
    validate_outputs(raw, original.parent, True)
    validate_presence(raw["outputs"], original.parent)
    require(set(raw["outputs"]) == set(case["expected_fields"]), "Unexpected original field set")
    return original.parent, raw


def compare(context, case):
    if case["mode"] == "missing":
        return {"status": "BLOCKED", "blocker": case["blocker"], "outputs": {}}
    original_root, raw = reference(context, case)
    policy_path = checked(context.oracle_root, case["policy"])
    policies = read_json(policy_path)
    require(set(policies) == set(case["expected_fields"]), "Incomplete predeclared output policies")
    for field, value in policies.items():
        policy = Tolerance(**value)
        require(policy.mode == "exact" or field.endswith("_values"), "Categorical or time field uses numeric tolerance")
    context.output.mkdir()
    binary = context.binary(case["observer"])
    proof = verify_snapshot(context.snapshot, binary)
    argv = expected_command(binary, raw, context.output, "native")
    argv[4] = str(original_root / raw["inputs"]["pcm"]["path"])
    execution = execute_reference(argv, context.output, native_environment([Path(os.environ['MIR_NATIVE_RUNTIME_BIN'])] if 'MIR_NATIVE_RUNTIME_BIN' in os.environ else []), 120).to_json()
    context.write_json(context.output / "native-execution.json", execution)
    evidence = {"original": case["original"], "original_build": case["source_build"], "policy": case["policy"],
                "native_execution": execution}
    if execution["returncode"] != 0 or execution["timed_out"]:
        return {"status": "FAIL", "outputs": {}, "evidence": evidence}
    binding = verify_exact_argv(proof, execution, binary, argv)
    axes, row_axes = output_axes(context.output / "native")
    outputs = seal_typed_outputs(context.output / "native", axes, row_axes)
    validate_presence(outputs, context.output)
    evidence["native_binary"] = binding["bound_binary"]
    evidence["fields"] = {name: compare_value(outputs[name], context.output, original, original_root,
                                              Tolerance(**policies[name]))
                          for name, original in raw["outputs"].items()}
    status = "PASS" if all(field["passed"] for field in evidence["fields"].values()) else "FAIL"
    return {"status": status, "outputs": outputs, "evidence": evidence}
