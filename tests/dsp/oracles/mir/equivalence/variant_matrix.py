"""Inventory of public MIR variants and their exact comparison evidence."""

import argparse
import csv
from functools import lru_cache
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from run_audit import CASE_ID, digest, exact, member, read_json, validate_row, write_json


FORMAT = "mir-variant-inventory-v1"
COHORTS = {"classical", "essentia", "librosa", "silvet"}
BOUNDARIES = {"registry", "source_stage", "prepared_graph", "composed"}
BLOCKED_MODES = {"missing", "withdrawn-source-ub"}
DECLARATION_SURFACES = ("libs/mir_classical_ports/bindings", "libs/mir_classical_ports/graph",
                        "adapters/desktop/mir_native_execution", "adapters/desktop/mir_librosa_native",
                        "adapters/desktop/mir_libfmp_native", "adapters/desktop/mir_silvet_chordino",
                        "libs/mir_reference_ports/src/essentia/support")
LEGACY_MANIFEST_NAMES = {
    "essentia/variant_cases.json": "essentia_variants",
    "essentia/variant_adversarial_cases.json": "essentia_adversarial_variants",
    "librosa/registered_libfmp_cases.json": "libfmp",
    "librosa/offline_pipeline.json": "cqt_template_pipeline",
    "silvet/registered_cases.json": "silvet",
    "silvet/stage_registered_cases.json": "silvet_stages",
    "silvet/stage_variant_cases.json": "silvet_stage_variants",
    "silvet/stage_variant_extra_cases.json": "silvet_stage_extra_variants",
}


def require(condition, explanation):
    if not condition:
        raise ValueError(explanation)


def argv_output(argv):
    result = subprocess.run(argv, stdin=subprocess.DEVNULL, capture_output=True, check=True, timeout=90)
    return result.stdout.decode("utf-8-sig")


def catalogue(text):
    columns = ["kind", "library", "source_name", "revision", "cold_mode", "native_reset", "prepared_registration"]
    reader = csv.DictReader(text.splitlines(), delimiter="\t")
    require(reader.fieldnames == columns, "Unexpected public catalogue port")
    rows = list(reader)
    entries = {row["kind"]: row for row in rows}
    require(len(entries) == len(rows) and entries, "Empty or duplicate public catalogue")
    require(all(set(entry) == set(columns) and all(entry.values()) for entry in rows),
            "Malformed registered method descriptor")
    return entries


def parse_variants(path):
    data = read_json(path)
    require(data["format"] == FORMAT, f"Unexpected inventory format: {path}")
    for kind, method in data["registrations"].items():
        variants = method["variants"]
        ids = [entry["id"] for entry in variants]
        require(variants and len(ids) == len(set(ids)), f"Missing or duplicate variants of {kind}")
        for row in variants:
            require(CASE_ID.fullmatch(row["id"]) and row["id"] not in {".", ".."},
                    f"Invalid variant ID on {kind}")
            require(row["boundary"] in BOUNDARIES and isinstance(row["contract"], str) and row["contract"].strip(),
                    f"Missing execution boundary or variant behavior for {kind}/{row['id']}")
            require(row["authority"] and len(set(row["authority"])) == len(row["authority"]),
                    f"Missing or repeated source authorities for {kind}/{row['id']}")
        yield kind, variants


def read_inventories(directory):
    entries = {}
    for family in sorted(COHORTS):
        path = member(directory, family + "/variant_inventory.json")
        for kind, variants in parse_variants(path):
            require(kind not in entries, f"Multiple inventories own {kind}")
            entries[kind] = variants
    return entries


def check_authorities(root, entries, lock):
    authority = {path for variants in entries.values() for row in variants for path in row["authority"]}
    authority.update(declaration_files(root))
    expected = lock["files"]
    require(set(expected) == authority, f"Source authority roster differs: {sorted(authority ^ set(expected))}")
    for path, sha in expected.items():
        exact(member(root, path), sha)


def declaration_files(root):
    for surface in DECLARATION_SURFACES:
        for path in member(root, surface).rglob("*"):
            if path.name == "CMakeLists.txt" or path.suffix in {".h",".hpp",".cpp",".cmake"}:
                yield path.relative_to(root).as_posix()


@lru_cache(maxsize=None)
def cases(path):
    manifest = read_json(path)
    rows = manifest["cases"]
    for row in rows:
        validate_row(row)
    entries = {row["id"]: row for row in rows}
    require(len(entries) == len(rows), f"Repeated case ID: {path}")
    return entries


@lru_cache(maxsize=None)
def verify_original(root, path, expected):
    return exact(member(root,path),expected)


def original_reference(root, case):
    source = case["original"]
    if "relative" in source:
        return verify_original(root,"mir-retired-worktrees-2026-11-16/" + source["relative"],source["sha256"])
    if "sealed_expectations" in source:
        source = source["sealed_expectations"]["capture"]
    return verify_original(root,source["path"],source["sha256"])


def expected_case(directory, check):
    path = member(directory, check["manifest"])
    case = cases(path).get(check["id"])
    require(case is not None, f"Case {check['id']} is absent from {check['manifest']}")
    require(case["mode"] not in BLOCKED_MODES, f"Case {check['id']} has no runnable source comparison")
    return case


def relation_matches(kind, variant, check, case):
    fields = set(check.get("fields", case["expected_fields"]))
    require((fields or case.get("original_status") == "source_rejection") and fields <= set(case["expected_fields"]),
            f"Invalid field scope for {check['id']}")
    relation = check.get("relation", "direct")
    supported = case["kind"] == kind
    if relation == "embedded_stage":
        supported = kind in case.get("observed_kinds", []) and "fields" in check
    require(supported, f"{check['id']} does not observe {kind} through this boundary")
    if variant["boundary"] == "prepared_graph":
        require("graph_observer" in case or case.get("mode") == "same-input-prepared-graph",
                f"{check['id']} does not invoke the actual prepared operation")
    if variant["boundary"] == "composed":
        require(case.get("mode") in {"offline-composition","offline_pipeline"} or check.get("pipeline_contract"),
                f"{check['id']} lacks a declared composed route")
    return fields


def registration(directory, check, tests):
    location = member(directory, check["manifest"])
    cohort = LEGACY_MANIFEST_NAMES.get(check["manifest"]) or read_json(location).get("cohort")
    if not cohort and check["manifest"] == "librosa/registered_cases.json":
        cohort = "librosa"
    test = "mir_equivalence_" + cohort
    argv = tests.get(test, ())
    if "--manifest" not in argv:
        return test, False
    matched = Path(argv[argv.index("--manifest") + 1]).resolve() == location
    return test, matched


def verify_check(root, kind, variant, check, tests, oracle_root):
    if "manifest" in check:
        case = expected_case(root, check)
        fields = relation_matches(kind, variant, check, case)
        test, registered = registration(root, check, tests)
        return {"case": check["id"], "manifest": check["manifest"], "fields": sorted(fields),
                "source_pin": case["source_pin"], "source_mode": case["mode"], "test": test,
                "registered": registered, "original_status":case.get("original_status"),
                "original": original_reference(oracle_root,case) if oracle_root else None}
    require(check.get("witness") == kind, f"CTest does not name its expected public witness: {kind}")
    return {"test": check["test"], "witness": check["witness"], "fields": check.get("fields", []),
            "registered": bool(tests.get(check["test"]))}


def make_rows(root, catalogue_rows, inventories, tests, oracle_root):
    require(catalogue_rows.keys() == inventories.keys(),
            f"Unowned public methods: {sorted(catalogue_rows.keys()-inventories.keys())}; "
            f"stale methods: {sorted(inventories.keys()-catalogue_rows.keys())}")
    for kind, public in catalogue_rows.items():
        variants = inventories[kind]
        boundaries = {row["boundary"] for row in variants}
        require("registry" in boundaries, f"{kind} has no independent public Registry path")
        prepared = public["prepared_registration"] == "registered"
        require(prepared == ("prepared_graph" in boundaries), f"Prepared boundary differs from {kind} catalogue")
        for row in variants:
            checks = [verify_check(root, kind, row, check, tests, oracle_root) for check in row["cases"]]
            gap = row.get("gap")
            require(checks or gap, f"Variant has neither a runnable check nor an explained gap: {kind}/{row['id']}")
            yield {"kind": kind, "variant": row["id"], "boundary": row["boundary"], "contract": row["contract"],
                   "catalogue": public, "source_test_presence": "PRESENT" if checks else "MISSING",
                   "test_registration": "REGISTERED" if checks and all(check["registered"] for check in checks)
                   else "UNREGISTERED",
                   "checks": checks, "gap": gap}


def configuration(args):
    exe = None
    if args.catalogue_command:
        exe = args.catalogue_command.resolve()
        text = argv_output([str(exe), "--catalogue"])
    else:
        text = args.catalogue_capture.read_text(encoding="utf-8-sig")
    runtime = catalogue(text)
    baseline = catalogue(args.catalogue_lock.read_text(encoding="utf-8-sig"))
    require(runtime == baseline, "Actual Registry catalogue differs from reviewed typed catalogue lock")
    tests = {}
    if args.ctest_json:
        tests = {entry["name"]: entry.get("command", []) for entry in read_json(args.ctest_json)["tests"]}
    if args.ctest:
        require(args.build_dir, "CTest enumeration needs the active build directory")
        receipt = enumerate_ctest(args.ctest, args.build_dir)
        tests = {entry["name"]: entry.get("command", []) for entry in receipt["tests"]}
    return runtime, tests, exe


def enumerate_ctest(command, build_dir):
    # CTest's own log lives below --test-dir even in enumeration mode. Reuse
    # its generated registration byte-for-byte in an isolated directory.
    with tempfile.TemporaryDirectory(prefix="mir-ctest-inventory-") as scratch:
        stage = Path(scratch)
        for path in build_dir.rglob("CTestTestfile.cmake"):
            destination = stage / path.relative_to(build_dir)
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, destination)
        require((stage/"CTestTestfile.cmake").is_file(), "Build directory has no CTest registration")
        return json.loads(argv_output([str(command), "--test-dir", scratch, "--show-only=json-v1"]))


def report(args, output):
    from variant_matrix_results import incorporate_receipts, markdown_report

    root = args.checkout.resolve()
    family = member(root, "tests/dsp/oracles/mir")
    entries = read_inventories(family)
    check_authorities(root, entries, read_json(args.authority_lock))
    current, tests, exe = configuration(args)
    rows = list(make_rows(family, current, entries, tests, args.oracle_root))
    proof = incorporate_receipts(args.receipts, root, family, rows)
    result = {"format": "mir-variant-matrix-report-v1", "methods": len(current), "variant_rows": len(rows),
              "catalogue_sha256": digest(args.catalogue_lock), "authority_sha256": digest(args.authority_lock),
              "actual_catalogue_binary": exact(exe, digest(exe)) if exe else None, "results": rows,
              "receipts": proof, "missing_source_tests": sum(row["source_test_presence"] == "MISSING" for row in rows),
              "missing_ctest_registration": sum(row["test_registration"] == "UNREGISTERED" for row in rows),
              "without_numeric_pass": sum(row["numerical_status"] != "PASS" for row in rows)}
    write_json(output / "matrix.json", result)
    with (output / "matrix.md").open("x", encoding="utf-8") as stream:
        stream.write(markdown_report(result))
    print(f'{result["methods"]} registrations, {result["variant_rows"]} declared variants, '
          f'{result["missing_source_tests"]} missing test, {result["without_numeric_pass"]} without PASS',
          flush=True)
    if result["missing_source_tests"] and not args.allow_source_gaps:
        raise ValueError("Required supported variant lacks a runnable source test")
    if args.require_registration and result["missing_ctest_registration"]:
        raise ValueError("Required supported variant lacks its current registered CTest selector")
    if args.require_numerical and result["without_numeric_pass"]:
        raise ValueError("Required supported variant lacks a passing numerical receipt")


def run(args):
    if args.output:
        args.output.mkdir(parents=True, exist_ok=False)
        return report(args, args.output)
    args.output_root.mkdir(parents=True, exist_ok=True)
    return report(args, Path(tempfile.mkdtemp(prefix="variant-matrix-", dir=args.output_root)))


def parse():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for word in ("checkout", "authority-lock", "catalogue-lock"):
        parser.add_argument("--" + word, required=True, type=Path)
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument("--output", type=Path)
    output.add_argument("--output-root", type=Path)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--catalogue-command", type=Path)
    group.add_argument("--catalogue-capture", type=Path)
    tests = parser.add_mutually_exclusive_group()
    tests.add_argument("--ctest", type=Path)
    tests.add_argument("--ctest-json", type=Path)
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--oracle-root", type=Path)
    parser.add_argument("--receipts", type=Path, action="append", default=[])
    parser.add_argument("--allow-source-gaps", action="store_true")
    parser.add_argument("--require-numerical", action="store_true")
    parser.add_argument("--require-registration", action="store_true")
    return parser.parse_args()


if __name__ == "__main__":
    try:
        run(parse())
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        raise SystemExit(str(error)) from error
