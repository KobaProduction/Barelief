"""Defined-domain, independent numerical fixtures for the D Registry routes."""

from dataclasses import asdict
from hashlib import sha256
import json
import os
from pathlib import Path, PureWindowsPath
from types import ModuleType, SimpleNamespace


F_HANDOFF_SHA = "12c8ff5401599e851b78806060ed7e628b436ff8d31bf008a27ac92284d6bf8a"
D_COMPARATOR_SHA = "1a413de42ec621a3038cbc4c00bd506e560c9a465ab9332aab64371a4bbddee5"
D_BASE_POLICIES_SHA = "e36d4b14c932ef4c7aca40b4da07eff2abf3cd0613b2499b3caceb0a7e609e0e"
OLD_ROOT = Path("C:/Users/Koba/.codex/worktrees")
OLD_D = OLD_ROOT / "mir-native-librosa-fmp/shared-frontend-source/.agent-workspace/mir-d"
OLD_F = OLD_ROOT / "mir-native-oracles/shared-frontend-source"
OBSERVER = "mir_d_runtime_observer.exe"


def digest(path):
    return sha256(Path(path).read_bytes()).hexdigest()


def read(path):
    return json.loads(Path(path).read_bytes())


def checked(path, expected):
    if digest(path) != expected:
        raise ValueError(f"SHA-256 mismatch: {path}")
    return Path(path)


def ref(path):
    return {"path": str(path), "sha256": digest(path)}


def contained(root, relative):
    root = root.resolve(strict=True)
    path = (root / relative).resolve(strict=True)
    if not path.is_relative_to(root):
        raise ValueError(f"Archive path leaves declared root: {relative}")
    return path


def load_d_comparator(root):
    f_package = root / "mir-f-proof-fixes-handoff-v5"
    tools = f_package / "sources"
    handoff = read(checked(f_package / "handoff.json", F_HANDOFF_SHA))
    for relative, expected in handoff["files"].items():
        checked(contained(tools, relative), expected)
    path = root / ("mir-retired-worktrees-2026-11-16/validation-sources/librosa-fmp/"
                   "tests/mir_librosa/compare_variants.py")
    code = checked(path, D_COMPARATOR_SHA).read_bytes()
    module = ModuleType("sealed_d_comparator")
    module.__file__ = str(path)
    exec(compile(code, str(path), "exec"), module.__dict__)
    module.attach(tools)
    return module


class OracleArchive:
    def __init__(self, root):
        self.root = Path(root).resolve(strict=True)
        archive = self.root / "mir-retired-worktrees-2026-11-16"
        self.d_work = archive / "librosa-fmp/.agent-workspace/mir-d"
        self.f_work = archive / "oracles/.agent-workspace"
        self.f_sources = archive / "validation-sources/oracles"
        self.relocated = {}
        self.historical_workspace = None

    def declared_file(self, record):
        return checked(contained(self.root, record["path"]), record["sha256"])

    def verify_ref(self, record):
        logical = Path(record["path"])
        roots = (
            (OLD_D, self.d_work),
            (OLD_F / ".agent-workspace", self.f_work),
            (OLD_F / "tests", self.f_sources / "tests"),
        )
        if self.historical_workspace is not None:
            roots += ((self.historical_workspace, self.root),)
        for before, current in roots:
            if logical.is_relative_to(before):
                actual = checked(contained(current, logical.relative_to(before)), record["sha256"])
                self.relocated[record["path"]] = ref(actual)
                return actual
        if logical.is_absolute() and logical.is_relative_to(self.root):
            return checked(contained(self.root, logical.relative_to(self.root)), record["sha256"])
        raise ValueError(f"Original reference outside declared archive: {logical}")


def verify_archived_policy(archive, manifest_path, policy, authority):
    try:
        return checked(contained(manifest_path.parent, policy["path"]), policy["sha256"])
    except FileNotFoundError:
        backup = authority.get("policy_backup")
        if backup is None or backup["sha256"] != policy["sha256"]:
            raise
        return archive.declared_file(backup)


def archived_source(archive, case):
    authority = case["authority"]
    receipt = archive.declared_file(authority["execution"])
    process = read(receipt)
    historic = authority.get("historical_workspace")
    logical_output = OLD_D / authority["cohort"]
    if historic is not None:
        cohort = Path(authority["cohort"])
        workspace = Path(historic)
        if not workspace.is_absolute() or cohort.anchor or ".." in cohort.parts:
            raise ValueError("Invalid relocated source generation namespace")
        archive.historical_workspace = workspace
        logical_output = workspace / cohort
    execution = process["execution"]
    source = process["producer"]
    manifest_path = archive.verify_ref(process["input_manifest"])
    producer = archive.verify_ref({"path": source["preserved_source"], "sha256": source["sha256"]})
    launcher = archive.verify_ref({"path": execution["argv"][0], "sha256": execution["binary_sha256"]})
    argv = [execution["argv"][0], source["path"], "--cases", process["input_manifest"]["path"],
            "--source", process["source_root"], "--tools", process["tools_root"],
            "--output", str(logical_output)]
    prefix = authority.get("complete_prefix")
    if execution["argv"] != argv or execution["timed_out"] or execution["returncode"] != int(bool(prefix)):
        raise ValueError("Original process is not the sealed historical invocation")
    if prefix:
        seal = read(archive.declared_file(prefix))
        if archive.verify_ref(seal["failed_process"]) != receipt or seal["original_manifest"] != process["input_manifest"]:
            raise ValueError("Original completed prefix has incorrect producer authority")
        members = [{"case_id": item["case_id"], **item["record"]} for item in seal["completed"]]
    else:
        summary_file = archive.verify_ref(process["summary"])
        summary = read(summary_file)
        if summary["inputs_manifest"] != process["input_manifest"] or summary["producer"] != {
            "path": source["path"], "sha256": source["sha256"]
        }:
            raise ValueError("Original capture summary has different inputs or producer")
        checked(summary_file.parent / "environment.json", summary["environment_sha256"])
        checked(summary_file.parent / "imported-code.json", summary["imported_code_sha256"])
        members = summary["cases"]
    matching = [item for item in members if item["case_id"] == case["id"]]
    if len(matching) != 1 or archive.verify_ref(matching[0]) != archive.declared_file(case["original"]):
        raise ValueError("The case is not in the verified original capture")
    input_manifest = read(manifest_path)
    policy = input_manifest["policies"]
    verified_policy = verify_archived_policy(archive, manifest_path, policy, authority)
    logical_policy = PureWindowsPath(process["input_manifest"]["path"]).parent / policy["path"]
    return matching[0], {
        "policy": {"historical_path": str(logical_policy), "verified_file": ref(verified_policy)},
        "record": process, "receipt": ref(receipt), "manifest": input_manifest,
        "completed_failed_prefix": bool(prefix), "producer_history": ref(producer),
        "verified_physical_launcher": ref(launcher),
    }


def verify_variant(comparator, archive, case):
    row, proof = archived_source(archive, case)
    original, configured, spec, raw = comparator.verify_original(row, proof)
    if configured != archive.declared_file(case["configuration"]) or spec["kind"] != case["kind"]:
        raise ValueError("Registered case points to a different source configuration")
    if raw.get("error_class") != case.get("source_error_class"):
        raise ValueError("Pinned source error class differs")
    if raw["source_authority"]["revision"] != case["source_pin"] or raw["status"] != case["original_status"]:
        raise ValueError("Original pin or outcome differs from test contract")
    policies = {name: asdict(value) for name, value in comparator.policy(spec, archive.d_work).items()}
    if policies != case["policies"] or raw.get("source_output_types", {}) != case["expected_fields"]:
        raise ValueError("Independent output contract or frozen policy differs")
    for record in case["exact_additional_checks"].get("source_stage_decisions", {}).values():
        archive.declared_file(record)
    proof["archive_relocations"] = dict(archive.relocated)
    return row, proof, original, configured, spec, raw


def process_environment():
    env = {key: os.environ[key] for key in ("SystemRoot", "WINDIR", "TEMP", "TMP") if key in os.environ}
    system_root = env.get("SystemRoot") or env.get("WINDIR")
    env["PATH"] = str(Path(system_root) / "System32") if system_root else os.defpath
    return env


def native_environment():
    env = process_environment()
    runtime = Path(os.environ.get("MIR_EQUIVALENCE_RUNTIME_BIN", ""))
    if not runtime.is_absolute() or not runtime.is_dir():
        raise ValueError("Set MIR_EQUIVALENCE_RUNTIME_BIN to the observer toolchain runtime directory")
    env["PATH"] = os.pathsep.join((str(runtime.resolve()), env["PATH"]))
    return env


def current_observer(context, case, comparator):
    binary = context.binary(case["observer"])
    return binary, comparator.snapshots.verify_snapshot(context.snapshot, binary)


def read_text_record(record):
    path = checked(record["path"], record["sha256"])
    return path.read_text(encoding="utf-8").splitlines()[0].split()


def logical_variant_outputs(case, record):
    planes_by_field = {}
    for name, expected in case["expected_fields"].items():
        complex_dtype = expected["dtype"] in {"complex64", "complex128"}
        planes_by_field[name] = (f"{name}_real", f"{name}_imag") if complex_dtype else (name,)
    outputs = record["outputs"]
    expected_planes = {plane for names in planes_by_field.values() for plane in names}
    if set(outputs) != expected_planes:
        if record["status"] == "PASS":
            raise ValueError("Passing archived result lacks the exact declared output planes")
        return outputs
    logical = {}
    for name, names in planes_by_field.items():
        if len(names) == 1:
            logical[name] = outputs[names[0]]
        else:
            real, imag = (outputs[plane] for plane in names)
            logical[name] = {"passed": real["passed"] and imag["passed"], "real": real, "imag": imag}
    return logical


def exact_variant_outputs(comparator, case, record, original_file, original):
    requested = case["exact_additional_checks"]
    support = requested.get("quantized_nonzero_support", [])
    fill = requested.get("unvoiced_fill")
    if not support and fill is None:
        return {}
    actual_ref = record["native_outputs"]["records"]
    actual_file = checked(actual_ref["path"], actual_ref["sha256"])
    actual = read(actual_file)
    source = original["outputs"]
    load = comparator.parity.TensorRecord.from_json
    extra = {}
    for name in support:
        left = load(actual[name]).load(actual_file.parent)
        right = load(source[name]).load(original_file.parent)
        extra[name + "_exact_nonzero_support"] = {
            "passed": bool(comparator.np.array_equal(left != 0, right != 0)),
            "semantic": "Exact zeros/nonzeros of source hard threshold or CENS quantization output",
        }
    if fill is not None:
        voiced = load(source["voiced_flag"]).load(original_file.parent)
        f0 = load(actual["f0"]).load(actual_file.parent)
        count = int(comparator.np.count_nonzero(~voiced))
        extra["f0_exact_unvoiced_fill"] = {
            "passed": count > 0 and bool(comparator.np.all(f0[~voiced] == fill)),
            "unvoiced_values": count,
            "fill": fill,
        }
    return extra


def compare_variant(context, case, comparator, archive):
    row, proof, original_file, _, _, original = verify_variant(comparator, archive, case)
    binary, _ = current_observer(context, case, comparator)
    if binary.resolve() != (context.snapshot.parent / "bin" / OBSERVER).resolve():
        raise ValueError("Existing D comparator must use the current sealed Registry observer")
    args = SimpleNamespace(work=archive.d_work, snapshot=context.snapshot, output=context.output)
    run = comparator.compare_case(row, proof, args, native_environment())
    record = read(checked(run["path"], run["sha256"]))
    evidence = {"comparison": run, "snapshot": ref(context.snapshot)}
    if run["status"] == "PASS" and case["original_status"] == "source_rejection":
        status = read_text_record(record["native_status"])
        evidence["source_error_class"] = status[1]
    exact = dict(record["exact_decisions"])
    if "native_outputs" in record:
        exact.update(exact_variant_outputs(comparator, case, record, original_file, original))
    passed = run["status"] == "PASS" and all(item["passed"] for item in exact.values())
    return {
        "status": "PASS" if passed else "FAIL", "evidence": evidence,
        "outputs": logical_variant_outputs(case, record), "exact_decisions": exact,
    }


def verify_pin(archive, authority, pin):
    path = archive.verify_ref(authority)
    spec = read(path)
    if spec["revision"] != pin:
        raise ValueError("Original dependency revision differs")
    for relative, item in spec["files"].items():
        checked(contained(path.parent, relative), item["sha256"])
    return path


def f_source_settings(row):
    raw = {}
    for name, item in row["settings"].items():
        if name not in {"input_dtype", "input_source"}:
            raw[name] = item["value"]
    return raw


def verify_f_batch(comparator, archive, case):
    path = archive.declared_file(case["original"])
    source = read(path)
    summary_path = archive.declared_file(case["authority"]["summary"])
    summary = read(summary_path)
    rows = [row for row in summary["cases"] if row["case_id"] == case["id"]]
    if len(rows) != 1 or archive.verify_ref(rows[0]) != path or source["status"] != "available":
        raise ValueError("Case is absent from the independent F capture")
    kind = f"mir.{source['library']}.{source['method'].split('.')[-1]}"
    if kind != case["kind"] or source["revision"] != case["source_pin"]:
        raise ValueError("Wrong original operation or source pin")
    if source["source_authority"] != summary["source_authority"]:
        raise ValueError("Original source identity differs from the sealed summary")
    verify_pin(archive, source["source_authority"], case["source_pin"])
    history = case["authority"]["producer_history"]
    if history["sha256"] != summary["producer"]["sha256"]:
        raise ValueError("Retained original producer does not match historical source bytes")
    archive.declared_file(history)
    environment = archive.verify_ref(source["environment"])
    if digest(environment) != summary["environment_sha256"]:
        raise ValueError("Captured original environment differs from the sealed summary")
    checked(path.parent.parent / "imported-code.json", summary["imported_code_sha256"])
    inputs = {name: {"dtype": record["dtype"], "real": record} for name, record in source["inputs"].items()}
    if case["settings"].get("input_source", {}).get("value") not in {None, *inputs}:
        raise ValueError("Registry input route does not match the original source argument")
    if case.get("input_records", {}) != inputs or source["settings"] != f_source_settings(case):
        raise ValueError("Registry configuration differs from the original source call")
    for expected in list(source["inputs"].values()) + list(source["outputs"].values()):
        comparator.parity.record_from_json(expected).load(path.parent)
    return path, source, inputs


def compare_records(comparator, prefix, expected, original_root, policies):
    records, logical = comparator.native_records(prefix)
    if set(records) != set(expected):
        raise ValueError("Actual output membership differs from independent expected fields")
    result = {name: comparator.parity.compare_value(
        records[name], prefix.parent, original, original_root,
        comparator.parity.Tolerance(**policies[name])) for name, original in expected.items()}
    return result, logical, comparator.inventory_receipt(prefix, records)


def compare_f_batch(context, case, comparator, archive):
    expected_file, source, inputs = verify_f_batch(comparator, archive, case)
    binary, snapshot = current_observer(context, case, comparator)
    target = context.output / case["id"]
    target.mkdir()
    config = {"kind": case["kind"], "settings": case["settings"], "inputs": inputs}
    comparator.parity.write_json(target / "configuration.json", config)
    comparator.parity.write_json(target / "pre-native-policy.json", case["policies"])
    prefix = target / "native"
    execution, binding = comparator.run_native(binary, config, expected_file, prefix, snapshot, native_environment())
    evidence = {"native": binding, "original": ref(expected_file), "source_authority": case["authority"],
                "configuration": ref(target / "configuration.json"), "policy": ref(target / "pre-native-policy.json")}
    if execution.returncode != 0:
        return {"status": "FAIL", "evidence": evidence, "outputs": {}}
    outputs, types, payloads = compare_records(comparator, prefix, source["outputs"], expected_file.parent, case["policies"])
    records = read(checked(payloads["records"]["path"], payloads["records"]["sha256"]))
    exact = comparator.sparse_decisions(records, target, source, expected_file, source["method"])
    passed = types == case["expected_fields"] and all(field["passed"] for field in [*outputs.values(), *exact.values()])
    evidence.update(logical_types=types, payloads=payloads)
    return {"status": "PASS" if passed else "FAIL", "evidence": evidence, "outputs": outputs, "exact_decisions": exact}


def open_archive(context):
    archive = OracleArchive(context.oracle_root)
    comparator = load_d_comparator(archive.root)
    comparator.verify_ref = archive.verify_ref
    checked(archive.d_work / "variant-inputs-librosa-v1/pre-output-policy.json", D_BASE_POLICIES_SHA)
    return archive, comparator


def compare_registered_case(context, case, archive, comparator):
    mode = case["driver_case"]
    if mode == "archived_variant":
        return compare_variant(context, case, comparator, archive)
    if mode in {"f_chord_templates", "f_batch"}:
        return compare_f_batch(context, case, comparator, archive)
    if mode == "cqt_chord_pipeline":
        return compare_pipeline(context, case, comparator, archive)
    raise ValueError(f"Unknown D test driver variant: {mode}")


def compare(context, case):
    archive, comparator = open_archive(context)
    return compare_registered_case(context, case, archive, comparator)


def compare_batch(context, cases):
    archive, comparator = open_archive(context)
    results = {}
    case_errors = (OSError, KeyError, ValueError, TypeError, comparator.parity.CaptureError)
    for case in cases:
        archive.relocated.clear()
        try:
            results[case["id"]] = compare_registered_case(context, case, archive, comparator)
        except case_errors as error:
            results[case["id"]] = {
                "status":"BLOCKED", "blocker":str(error), "evidence":{}, "outputs":{},
            }
    return results


def historical_pipeline_path(workspace, relative):
    base = PureWindowsPath(workspace)
    path = PureWindowsPath(relative)
    if not base.is_absolute() or path.anchor or ".." in path.parts:
        raise ValueError("Malformed historic pipeline path")
    return str(base / path)


def original_stage_two(case, archive, comparator, seed):
    original = case["original"]
    expected_root = contained(archive.root, original["path"])
    frozen = original["sealed_expectations"]
    receipt_file = archive.declared_file(frozen["execution"])
    capture_file = archive.declared_file(frozen["capture"])
    if receipt_file.parent != expected_root or capture_file.parent != expected_root:
        raise ValueError("Frozen stage-two artifacts resolve outside the declared expected directory")
    receipt = read(receipt_file)
    capture = read(capture_file)
    workspace = frozen["historical_workspace"]
    historical_capture = historical_pipeline_path(workspace, frozen["capture"]["path"])
    if receipt["capture"] != {**frozen["capture"], "path": historical_capture}:
        raise ValueError("Successful source invocation does not bind those exact expected bytes")
    execution = receipt["execution"]
    archive.declared_file(original["launcher"])
    archive.declared_file(frozen["producer"])
    manifest = archive.declared_file(frozen["recipe"])
    launcher = historical_pipeline_path(workspace, original["launcher"]["path"])
    producer = historical_pipeline_path(workspace, frozen["producer"]["path"])
    if receipt["producer"] != {**frozen["producer"], "path": producer} or receipt["manifest_sha256"] != frozen["recipe"]["sha256"]:
        raise ValueError("Successful source invocation has different sealed code or fixture input")
    original_recipe = read(manifest)["cases"][0]
    if original_recipe["stages"] != case["stages"] or original_recipe["connection"] != case["connection"]:
        raise ValueError("Composed test does not match the independent generation recipe")
    expected_argv = [launcher, "-B", producer, "--worker", "--oracle-root", workspace,
                     "--manifest", historical_pipeline_path(workspace, frozen["recipe"]["path"]),
                     "--output", historical_pipeline_path(workspace, original["path"])]
    if execution["argv"] != expected_argv or receipt["expected_argv"] != expected_argv:
        raise ValueError("Independent pipeline producer arguments changed")
    if execution["returncode"] or execution["timed_out"] or execution["binary_sha256"] != original["launcher"]["sha256"]:
        raise ValueError("Independent pipeline executable or successful terminal state differs")
    if capture["operation"] != case["stages"][1]["kind"] or capture["settings"] != case["stages"][1]["settings"]:
        raise ValueError("Independent second stage applied different source settings")
    if capture["upstream_chroma"] != seed or capture["source_pin"] != case["stages"][1]["source_pin"]:
        raise ValueError("Independent second stage was not driven by the exact archived source chroma")
    if capture["source_authority"] != case["original"]["source_authority"]:
        raise ValueError("Independent pipeline source does not match the declared libfmp authority")
    verify_pin(archive, capture["source_authority"], case["stages"][1]["source_pin"])
    for record in capture["outputs"].values():
        comparator.parity.record_from_json(record).load(expected_root)
    return capture, capture_file


def native_stage(comparator, snapshot, binary, configuration, case_path, directory):
    directory.mkdir()
    comparator.parity.write_json(directory / "configuration.json", configuration)
    prefix = directory / "native"
    execution, binding = comparator.run_native(binary, configuration, case_path, prefix, snapshot, native_environment())
    if execution.returncode:
        raise ValueError(f"Native pipeline stage failed: {configuration['kind']}, {binding['execution']}")
    return prefix, binding


def compare_pipeline(context, case, comparator, archive):
    upstream, downstream = case["stages"]
    _, source_proof, original, input_case, configuration, first_expected = \
        verify_variant(comparator, archive, upstream)
    expected, expected_file = original_stage_two(
        case, archive, comparator, first_expected["outputs"]["chroma"])
    binary, snapshot = current_observer(context, case, comparator)
    target = context.output / case["id"]
    target.mkdir()

    stage1 = target / "chroma"
    first, first_binding = native_stage(comparator, snapshot, binary, configuration, input_case, stage1)
    first_checks, first_types, first_payload = compare_records(
        comparator, first, first_expected["outputs"], original.parent, upstream["policies"])
    if first_types != upstream["expected_fields"]:
        return {"status":"FAIL","evidence":{"first":first_binding,"actual_types":first_types,
                                            "expected_types":upstream["expected_fields"]},"outputs":first_checks}

    native_records, _ = comparator.native_records(first)
    actual_chroma = native_records["chroma"]
    actual_chroma["path"] = str(contained(stage1, actual_chroma["path"]))
    second_configuration = {"kind":downstream["kind"],"settings":downstream["settings"],
                            "inputs":{"X":{"dtype":"float32-le","real":actual_chroma}}}
    stage2 = target / "chords"
    second, second_binding = native_stage(
        comparator, snapshot, binary, second_configuration, stage2 / "configuration.json", stage2)
    second_checks, second_types, second_payload = compare_records(
        comparator, second, expected["outputs"], expected_file.parent, downstream["policies"])
    checks = {**{"chroma."+name: result for name, result in first_checks.items()},
              **{"chords."+name: result for name, result in second_checks.items()}}
    status = "PASS" if all(result["passed"] for result in checks.values()) and \
        second_types == downstream["expected_fields"] else "FAIL"
    return {
        "status":status, "outputs":checks,
        "evidence":{"source_stage_one":{"expected":ref(original),"process":source_proof["receipt"]},
                    "source_stage_two":ref(expected_file),
                    "native_stage_one":{"binding":first_binding,"payloads":first_payload,"types":first_types},
                    "native_stage_two":{"binding":second_binding,"payloads":second_payload,"types":second_types},
                    "actual_stage_link":{"output":"chroma","input":"X","record":actual_chroma}},
    }
