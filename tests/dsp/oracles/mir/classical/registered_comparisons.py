"""Classical original comparison driver for the existing F proof and observers."""
from pathlib import Path, PureWindowsPath
import json

from mir_originals import _classical_invocation as invocation
from mir_originals import run_classical_native_cases as source
from mir_originals._snapshot import verify_snapshot

ARCHIVE = "mir-retired-worktrees-2026-11-16"
TOOLS = "mir-f-proof-fixes-handoff-v5"


def delegate(function, replacements):
    from types import FunctionType

    variables = function.__globals__.copy()
    variables.update(replacements)
    bound = FunctionType(function.__code__, variables, function.__name__, function.__defaults__, function.__closure__)
    bound.__kwdefaults__ = function.__kwdefaults__
    return bound


class Archive:
    def __init__(self, root):
        self.root = root / ARCHIVE
        self.proof_sources = root / TOOLS / "sources"
        provenance = source.read_json(root / TOOLS / "handoff.json")
        self.historical = PureWindowsPath(provenance["managed_root"])
        self.relocated = {}
        self.verified_builds = {}

    def path(self, value):
        logical = PureWindowsPath(value)
        if not logical.is_relative_to(self.historical):
            return Path(value)
        parts = logical.relative_to(self.historical).parts
        if not parts or ".." in parts:
            raise ValueError(f"Invalid archived path: {value}")
        if parts[0] == ".agent-workspace":
            target = self.root / "oracles" / Path(*parts)
        elif parts[0] == "tests":
            target = self.root / "validation-sources/oracles" / Path(*parts)
        else:
            raise ValueError(f"Unknown archived producer namespace: {value}")
        target = target.resolve()
        if not target.is_relative_to(self.root.resolve()):
            raise ValueError(f"Archived producer path escapes its root: {value}")
        self.relocated[str(logical)] = target
        return target

    def artifact(self, logical, expected):
        raw = self.path(logical)
        if not raw.is_file() or source.digest(raw) != expected:
            raw = self.root / "oracles/.agent-workspace/mir-original-artifacts/sha256" / expected
        if not raw.is_file():
            historical = PureWindowsPath(logical)
            if historical.is_relative_to(self.historical / "tests/mir_originals"):
                relative = historical.relative_to(self.historical)
                named = (self.proof_sources / Path(*relative.parts)).resolve()
                if named.is_relative_to(self.proof_sources.resolve()):
                    raw = named
        if source.digest(raw) != expected:
            raise ValueError(f"Archived observer source identity changed: {logical}")
        self.relocated[str(logical)] = raw
        return {"historical_path": str(logical), "sealed_source": raw.as_posix(), "sha256": expected}

    def reference(self, record):
        physical = (self.root / record["relative"]).resolve()
        if not physical.is_relative_to(self.root.resolve()) or source.digest(physical) != record["sha256"]:
            raise ValueError(f"Original reference mismatch: {physical}")
        return physical

    def evidence(self):
        return {k: {"physical": p.as_posix(), "sha256": source.digest(p)}
                for k, p in self.relocated.items() if p.is_file()}

    def original_build(self, path, pin):
        identity = (path, pin, source.digest(path))
        if identity not in self.verified_builds:
            self.verified_builds[identity] = self.verify_build(path, pin)
        return self.verified_builds[identity]

    def verify_build(self, path, pin):
        build = delegate(source.source_build, {"Path": self.path, "resolve_source_artifact": self.artifact})
        return build(path, pin)

    def verify_reused_builds(self):
        for (path, pin, expected), proof in self.verified_builds.items():
            if source.digest(path) != expected or self.verify_build(path, pin) != proof:
                raise ValueError(f"Original producer build changed during audit: {path}")

    def comparator(self):
        read = delegate(source.verify_original, {"Path": self.path, "source_build": self.original_build})
        invoke = delegate(invocation.verify_classical_invocation, {"Path": self.path})
        return delegate(source.compare_case, {"verify_original": read, "verify_classical_invocation": invoke})


def runtime_directory():
    import os
    import shutil

    compiler = os.environ.get("MIR_EQUIVALENCE_RUNTIME_BIN")
    if not compiler:
        compiler = shutil.which("g++")
        if compiler:
            compiler = str(Path(compiler).parent)
    if not compiler or not Path(compiler).is_dir():
        raise ValueError("Set MIR_EQUIVALENCE_RUNTIME_BIN to the observer toolchain runtime directory")
    return Path(compiler).resolve()


def result(context, comparator, case, original, summary, binary, target, execution, proof):
    report = comparator(case["library"], original, summary, binary, target,
                        case["source_pin"], execution, proof)
    evidence = target / "comparison.json"
    return {"status": report["status"],
            "outputs": report["outputs"],
            "evidence": {"path": evidence.as_posix(), "sha256": source.digest(evidence)},
            "observed_kinds": case.get("observed_kinds", [case["kind"]]),
            **({"blocker": report["blocker"]} if "blocker" in report else {})}


def single_case(context, archive, comparator, chosen, env, *, graph=False):
    observer = chosen["graph_observer"] if graph else chosen["observer"]
    binary = context.binary(observer)
    proof = verify_snapshot(context.snapshot, binary)
    original = archive.reference(chosen["original"])
    summary = archive.reference(chosen["summary"])
    output = context.output / "graph" if graph else context.output
    target = output / chosen["id"]
    target.mkdir()
    argv = invocation.classical_command(chosen["library"], source.read_json(original), original, target, binary)
    execution = source.execute_reference(argv, target, env(binary), 30)
    context.write_json(target / "execution.json", execution.to_json())
    return result(context, comparator, chosen, original, summary, binary, target, execution, proof)


def libxtract_rows(archive, summary, root):
    source_summary = source.read_json(summary)
    for index, row in enumerate(source_summary["cases"]):
        original = archive.path(row["path"])
        if source.digest(original) != row["sha256"]:
            raise ValueError(f"Original LibXtract input order member changed: {original}")
        target = root / (str(index) + "-" + original.parent.name)
        target.mkdir()
        raw = source.read_json(original)
        method, *operands = invocation.libxtract_entry(raw, original, target)
        if not method.replace("_", "").isalnum():
            raise ValueError(f"Invalid LibXtract operation: {method}")
        yield original, target, " ".join([method, *(json.dumps(value, ensure_ascii=False) for value in operands)])


def libxtract_batch(context, archive, comparator, cases, env):
    summary = archive.reference(cases[0]["summary"])
    binary = context.binary(cases[0]["observer"])
    proof = verify_snapshot(context.snapshot, binary)
    inputs = list(libxtract_rows(archive, summary, context.output))
    request = context.output / "libxtract-batch.txt"
    request.write_text("\n".join(row[2] for row in inputs) + "\n", encoding="utf-8")
    execution = source.execute_reference([str(binary), "batch", str(request)], context.output, env(binary), 180)
    context.write_json(context.output / "libxtract-execution.json", execution.to_json())
    by_input = {original: target for original, target, _ in inputs}
    outcomes = {}
    for case in cases:
        original = archive.reference(case["original"])
        if archive.reference(case["summary"]) != summary or case["observer"] != cases[0]["observer"]:
            raise ValueError("Unequal LibXtract batch closure")
        outcomes[case["id"]] = result(context, comparator, case, original, summary, binary,
                                      by_input[original], execution, proof)
    return outcomes


def blocked(error):
    return {"status": "BLOCKED", "blocker": str(error), "outputs": {}}


def compare_case_paths(context, archive, comparator, case, env):
    try:
        if "original_observer" in case:
            return compare_rubber_float(context, archive, case, env)
        primary = single_case(context, archive, comparator, case, env)
    except (OSError, KeyError, TypeError, ValueError, source.CaptureError) as error:
        primary = blocked(error)
    if "graph_observer" not in case:
        return primary
    try:
        graph = single_case(context, archive, comparator, case, env, graph=True)
    except (OSError, KeyError, TypeError, ValueError, source.CaptureError) as error:
        graph = blocked(error)
    status = "BLOCKED" if "BLOCKED" in {primary["status"], graph["status"]} else (
        "FAIL" if "FAIL" in {primary["status"], graph["status"]} else "PASS")
    return {"status": status, "outputs": graph["outputs"],
            "evidence": {"native_source_kernel": primary, "actual_prepared_graph": graph},
            "same_original_operands": case["original"]}


def compare_batch(context, cases):
    archive = Archive(context.oracle_root)
    comparator = archive.comparator()
    runtime = runtime_directory()

    def env(binary):
        return source.native_environment([binary.parent, runtime])

    libxtract = [case for case in cases if case["library"] == "libxtract"]
    try:
        outcomes = libxtract_batch(context, archive, comparator, libxtract, env) if libxtract else {}
    except (OSError, KeyError, TypeError, ValueError, source.CaptureError) as error:
        outcomes = {case["id"]: blocked(error) for case in libxtract}
    if any("graph_observer" in case for case in cases):
        (context.output / "graph").mkdir()
    for case in cases:
        if case["library"] != "libxtract":
            outcomes[case["id"]] = compare_case_paths(context, archive, comparator, case, env)
    archive.verify_reused_builds()
    context.write_json(context.output / "archived-paths.json", archive.evidence())
    return outcomes

def rubber_source_pin(context):
    root = context.oracle_root / ARCHIVE / "oracles/.agent-workspace/mir-original-sources/rubber_band-e4296ac8"
    pin = root / "PIN.json"
    expected = "8a5e8903afffe3d0fc1f9ef121c82e860cdaa6dc04b46b02288c0d2dc84bc94e"
    if source.digest(pin) != expected:
        raise ValueError("Rubber Band Float32 source authority changed")
    data = source.read_json(pin)
    for name, record in data["files"].items():
        if source.digest(root / name) != record["sha256"]:
            raise ValueError(f"Original Rubber Band dependency changed: {name}")
    return {"path": pin.as_posix(), "sha256": expected, "revision": data["revision"]}


def run_rubber_side(context, case, original, target, observer, env):
    binary = context.binary(observer)
    proof = verify_snapshot(context.snapshot, binary)
    raw = source.read_json(original)
    argv = invocation.classical_command("rubber_band", raw, original, target, binary)
    execution = source.execute_reference(argv, target, env(binary), 30)
    context.write_json(target / "execution.json", execution.to_json())
    bound = invocation.verify_classical_invocation("rubber_band", raw, original,
                                                    original, target, binary, execution.to_json(), proof)
    axes, row_axes = source.axes_for("rubber_band", raw)
    outputs = source.seal_typed_outputs(target / "native", axes, row_axes)
    return outputs, {"execution": execution.to_json(), "binding": bound["bound_binary"]}


def compare_rubber_float(context, archive, case, env):
    authority = rubber_source_pin(context)
    if authority["revision"] != case["source_pin"]:
        raise ValueError("Rubber Band Float32 fixture revision mismatch")
    operand = archive.reference(case["original"])
    original_case = source.read_json(operand)
    from reference_parity import record_from_json
    for item in original_case["inputs"].values():
        record_from_json(item).load(operand.parent)
    target = context.output / case["id"]
    original_dir, native_dir = target / "independent", target / "native"
    original_dir.mkdir(parents=True)
    native_dir.mkdir()
    expected, source_process = run_rubber_side(context, case, operand, original_dir, case["original_observer"], env)
    actual, native_process = run_rubber_side(context, case, operand, native_dir, case["observer"], env)
    fields = set(case["expected_fields"])
    if set(expected) != fields or set(actual) != fields:
        raise ValueError("Rubber Band Float32 complete typed output sets differ")
    contract = source.output_contract("rubber_band", original_case)
    outputs = {name: source.compare_value(actual[name], native_dir, expected[name], original_dir,
                                          contract[name].tolerance) for name in sorted(fields)}
    return {"status": "PASS" if all(x["passed"] for x in outputs.values()) else "FAIL",
            "outputs": outputs,
            "evidence": {"pinned_source": authority, "native": native_process, "original": source_process,
                         "operand": case["original"], "native_records": actual, "original_records": expected}}
