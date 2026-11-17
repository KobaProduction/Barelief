"""Run addressable MIR source comparisons from a SHA-bound observer snapshot."""
from __future__ import annotations

import argparse
from collections import Counter
from dataclasses import dataclass, replace
from hashlib import file_digest
from importlib.util import module_from_spec, spec_from_file_location
import json
from pathlib import Path
import re
import sys
import tempfile

TOOL_PACKAGE = "mir-f-proof-fixes-handoff-v5"
TOOL_HANDOFF_SHA = "12c8ff5401599e851b78806060ed7e628b436ff8d31bf008a27ac92284d6bf8a"
CASE_ID = re.compile(r"[A-Za-z0-9_.-]+\Z")
STATUS = {"PASS", "FAIL", "BLOCKED"}


def digest(path):
    with Path(path).open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()


def read_json(path):
    return json.loads(Path(path).read_bytes())


def write_json(path, data):
    with Path(path).open("x", encoding="utf-8") as stream:
        json.dump(data, stream, indent=2, allow_nan=False)
        stream.write("\n")


def member(directory, relative):
    directory = Path(directory).resolve()
    target = (directory / relative).resolve()
    if not target.is_relative_to(directory) or target == directory:
        raise ValueError(f"Path escapes its evidence directory: {relative}")
    return target


def exact(path, expected):
    actual = digest(path)
    if actual != expected:
        raise ValueError(f"SHA-256 mismatch: {path}")
    return {"path": Path(path).as_posix(), "sha256": actual}


def import_tools(oracle_root):
    package = oracle_root / TOOL_PACKAGE
    handoff = package / "handoff.json"
    exact(handoff, TOOL_HANDOFF_SHA)
    for name, expected in read_json(handoff)["files"].items():
        exact(member(package / "sources", name), expected)
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(package / "sources/tests/tools"))


@dataclass(frozen=True)
class AuditContext:
    oracle_root: Path
    snapshot: Path
    output: Path

    def binary(self, observer):
        if Path(observer).name != observer or not observer.endswith(".exe"):
            raise ValueError(f"Observer must name a snapshot member: {observer}")
        binary = member(self.snapshot.parent, "bin/" + observer)
        from mir_originals._snapshot import verify_snapshot

        verify_snapshot(self.snapshot, binary)
        return binary

    def write_json(self, path, data):
        write_json(path, data)


def validate_row(case):
    identity = case["id"]
    if not isinstance(identity, str) or not CASE_ID.fullmatch(identity) or identity in {".", ".."}:
        raise ValueError(f"Invalid case ID: {identity}")
    for key in ("kind", "observer", "source_pin", "mode"):
        if not isinstance(case[key], str) or not case[key]:
            raise ValueError(f"{identity} is missing required {key}")
    expected = case["expected_fields"]
    rejected = case.get("original_status") == "source_rejection"
    if not isinstance(expected, (dict, list)) or len(set(expected)) != len(expected) or bool(expected) == rejected:
        raise ValueError(f"{identity} has invalid expected_fields")
    if rejected and (not isinstance(case.get("source_error_class"), str) or not case["source_error_class"]):
        raise ValueError(f"{identity} lacks an exact source rejection class")
    if not case["original"]:
        raise ValueError(f"{identity} has no original reference")


def load_manifest(path, requested):
    manifest = read_json(path)
    cases = manifest["cases"]
    for case in cases:
        validate_row(case)
    if not cases or len({case["id"] for case in cases}) != len(cases):
        raise ValueError("Case IDs must be unique within the cohort")
    selection = {case["id"] for case in cases}
    if requested and not set(requested) <= selection:
        raise ValueError(f"Unknown comparison case: {set(requested) - selection}")
    chosen = [case for case in cases if not requested or case["id"] in requested]
    return manifest, chosen


def load_driver(path, name):
    file = member(path.parent, name)
    if file.suffix != ".py":
        raise ValueError("Comparison driver must be a Python source module")
    sys.path.insert(0, str(file.parent))
    spec = spec_from_file_location("mir_equivalence_family_driver", file)
    module = module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module, exact(file, digest(file))


def execute_one(context, driver, case):
    from reference_parity import CaptureError

    path = member(context.output, case["id"])
    try:
        return driver.compare(replace(context, output=path), case)
    except (OSError, KeyError, TypeError, ValueError, CaptureError) as exc:
        return {"status": "BLOCKED", "blocker": str(exc), "outputs": {}}


def execute(context, driver, cases):
    if hasattr(driver, "compare_batch"):
        results = driver.compare_batch(context, cases)
        if set(results) != {case["id"] for case in cases}:
            raise ValueError("Batch result IDs do not exactly match the selected inputs")
        return results
    results = {}
    for case in cases:
        identity = case["id"]
        result = execute_one(context, driver, case)
        row = result_row(case, result)
        write_json(context.output / (identity + ".comparison.json"), row)
        print(row["status"], row["kind"], identity, flush=True)
        results[identity] = result
    return results


def result_row(case, result):
    status = result["status"]
    if status not in STATUS:
        raise ValueError(f"Unexpected comparison status: {status}")
    if status == "PASS":
        if set(result["outputs"]) != set(case["expected_fields"]):
            raise ValueError(f"{case['id']} passed with missing or unexpected output fields")
        if not result.get("evidence"):
            raise ValueError(f"{case['id']} passed without bound evidence")
        if case.get("original_status") == "source_rejection":
            if result["evidence"].get("source_error_class") != case["source_error_class"]:
                raise ValueError(f"{case['id']} passed without the declared source rejection class")
    return {"id": case["id"], "kind": case["kind"], "source_pin": case["source_pin"],
            "mode": case["mode"], "status": status, "comparison": result}


def output_directory(args, cohort):
    if args.output is not None:
        target = args.output.resolve()
        target.mkdir(parents=True, exist_ok=False)
        return target
    parent = args.output_root.resolve()
    parent.mkdir(parents=True, exist_ok=True)
    if not isinstance(cohort, str) or not CASE_ID.fullmatch(cohort) or cohort in {".", ".."}:
        raise ValueError(f"Invalid cohort output prefix: {cohort}")
    return Path(tempfile.mkdtemp(prefix=cohort + "-", dir=parent))


def verify_checkout(snapshot, checkout):
    if checkout is None:
        return
    from mir_originals._snapshot import verify_snapshot

    checked = verify_snapshot(snapshot)
    inventory = checked["author_snapshot"]["files"]
    if not isinstance(inventory, dict) or "CMakeLists.txt" not in inventory:
        raise ValueError("Current-checkout audit requires a full current source snapshot")
    metadata = {"producer-receipt.json"}
    for name, expected in inventory.items():
        if name not in metadata and not name.startswith(("bin/", ".build-evidence/")):
            exact(member(checkout, name), expected)


def run(args):
    manifest_path = args.manifest.resolve()
    manifest, cases = load_manifest(manifest_path, args.case)
    cohort = manifest.get("cohort") or args.cohort
    if not cohort:
        raise ValueError("Use a declared manifest cohort or supply --cohort")
    target = output_directory(args, cohort)
    context = AuditContext(args.oracle_root.resolve(), args.snapshot.resolve(), target)
    import_tools(context.oracle_root)
    from snapshot_identity import verified_snapshot

    with verified_snapshot(context.snapshot):
        verify_checkout(context.snapshot, args.checkout)
        driver, driver_proof = load_driver(manifest_path, manifest["driver"])
        results = execute(context, driver, cases)
        verify_checkout(context.snapshot, args.checkout)
    rows = [result_row(case, results[case["id"]]) for case in cases]
    totals = Counter(row["status"] for row in rows)
    if hasattr(driver, "compare_batch"):
        for row in rows:
            print(row["status"], row["kind"], row["id"], flush=True)
    report = {
        "format": "mir-equivalence-audit-v1", "cohort": cohort,
        "source_snapshot": exact(context.snapshot, digest(context.snapshot)),
        "case_manifest": exact(manifest_path, digest(manifest_path)), "driver": driver_proof,
        "excluded": manifest.get("excluded", []), "results": rows, "counts": dict(totals),
    }
    if args.plots:
        from plot_audit import plot_results

        plot = context.output / "numeric-comparisons.pdf"
        plot_results(report, plot)
        report["graphic_comparison"] = exact(plot, digest(plot))
    write_json(context.output / "summary.json", report)
    print(context.output / "summary.json", flush=True)
    return 0 if totals["PASS"] == len(rows) else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for name in ("manifest", "oracle-root", "snapshot"):
        parser.add_argument("--" + name, type=Path, required=True)
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument("--output", type=Path)
    output.add_argument("--output-root", type=Path)
    parser.add_argument("--checkout", type=Path)
    parser.add_argument("--plots", action="store_true")
    parser.add_argument("--case", action="append")
    parser.add_argument("--cohort", help="Name for a manifest without a declared cohort")
    return run(parser.parse_args())


if __name__ == "__main__":
    raise SystemExit(main())
