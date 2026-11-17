"""Join numerical receipts to a MIR variant inventory without changing their scope."""

from collections import Counter
from functools import lru_cache
import hashlib
import json
import locale
from pathlib import Path
import re
import xml.etree.ElementTree as xml

from run_audit import digest, exact, member, read_json
from variant_matrix import require


def object_identity(row):
    raw = json.dumps(row, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()
    return hashlib.sha256(raw).hexdigest()


def production_inventory(files):
    evidence = {"producer-receipt.json"}
    return {path: value for path, value in files.items()
            if path not in evidence and not path.startswith(("bin/", "tests/", ".build-evidence/"))}


@lru_cache(maxsize=None)
def checked_snapshot(path, expected):
    manifest = read_json(exact(Path(path), expected)["path"])
    files = manifest["files"]
    require(isinstance(files, dict) and "CMakeLists.txt" in files, "Receipt has no complete source closure")
    require(object_identity(files) == manifest["snapshot_sha256"], "Receipt source inventory changed")
    return files


@lru_cache(maxsize=None)
def exact_immutable(path, expected):
    return exact(path,expected)


def snapshot_files(reference):
    return checked_snapshot(reference["path"], reference["sha256"])


def changed_production(bundle, former, current):
    left,right=production_inventory(former),production_inventory(current)
    expected={name for name in left.keys() | right.keys() if left.get(name)!=right.get(name)}
    closure = bundle.get("reviewed_source_delta",{})
    for name in expected:
        record=closure.get(name)
        if not record or record["before"]!=left.get(name) or record["after"]!=right.get(name):
            return None
    return [closure[name] for name in sorted(expected)]


def unchanged_observation(case, changes):
    if changes is None:
        return False
    for change in changes:
        if case["kind"] not in change["kinds"]:
            continue
        if case["mode"]=="corrected-source" and case.get("original_build",{}).get("sha256")==change.get("corrected_reference"):
            continue
        if case["id"] not in change["unchanged_cases"]:
            return False
    return True


def proof_path(reference):
    return Path(exact(Path(reference["path"]), reference["sha256"])["path"])


def metric_records(record, path=()):
    if isinstance(record, list):
        for index, value in enumerate(record):
            yield from metric_records(value, (*path, str(index)))
    if not isinstance(record, dict):
        return
    if "passed" in record and ("max_absolute_error" in record or "mismatches" in record):
        yield {"field_path": "/".join(path), **{key: record[key] for key in ("passed", "policy",
              "max_absolute_error", "mismatches", "nonfinite_mismatches", "finite_values",
              "first_index", "dtype", "shape") if key in record}}
    for key, value in record.items():
        yield from metric_records(value, (*path, key))


def comparison_at_boundary(row, boundary):
    result = row["comparison"]
    if boundary == "prepared_graph":
        evidence = result.get("evidence", {})
        if "actual_prepared_graph" not in evidence or not result.get("same_original_operands"):
            return None
        return evidence["actual_prepared_graph"]
    if boundary == "source_stage" and "native_source_kernel" in result.get("evidence", {}):
        return result["evidence"]["native_source_kernel"]
    return result


def fields_in_result(result, expected):
    if result is None:
        return False
    return set(expected) <= set(result.get("outputs", {}))


def same_case(current, former):
    if current == former:
        return True
    if not current or current["mode"]!="offline_pipeline":
        return False
    # The archive relocation adds a namespace used to validate historical
    # argv. It does not modify either producer, operand, policy, or field.
    adjusted=json.loads(json.dumps(current))
    origin=adjusted["original"]["sealed_expectations"]
    if not origin.pop("historical_workspace",None):
        return False
    return adjusted==former


def binary_records(evidence):
    if not isinstance(evidence, dict):
        return
    if "argv" in evidence:
        for key in ("binary_sha256", "native_binary_sha256"):
            if key in evidence:
                yield evidence["argv"], evidence[key]
    for value in evidence.values():
        if isinstance(value, dict):
            yield from binary_records(value)


def observer_proof(result, expected, sha, ancestors):
    evidence = result.get("evidence", {})
    if set(evidence) >= {"path","sha256"} and Path(evidence["path"]).suffix == ".json":
        evidence = read_json(proof_path(evidence))
    for member in ("comparison","comparison_receipt"):
        cited=evidence.get(member,{})
        if set(cited)>={"path","sha256"}:
            evidence=read_json(proof_path(cited))
    for argv, fingerprint in binary_records(evidence):
        if argv and Path(argv[0]).name == expected and fingerprint == sha:
            executable = Path(argv[0])
            if not executable.is_file():
                continue
            saved = evidence.get("saved_receipt")
            if saved:
                proof_path(saved)
            return {"argv": argv, "binary": exact_immutable(executable, sha), "raw": saved}
    # Historical typed stage reports bind their already-verified response through
    # an outer receipt. Resolve that binding separately, never infer it from argv.
    for reference in ancestors:
        receipt=read_json(proof_path(reference))
        recorded=receipt.get("argv",[])
        argv=evidence.get("argv",[])
        if "--exe-sha256" not in recorded or recorded[recorded.index("--exe-sha256")+1]!=sha:
            continue
        if argv and Path(argv[0]).name==expected and receipt["exit"]==0 and evidence["returncode"]==0:
            native_directory=Path(argv[-1]).parent
            exact(Path(argv[-1]),evidence["request"])
            exact(native_directory/"result.cbor",evidence["result"])
            exact(native_directory/"stderr.log",evidence["stderr"])
            return {"argv":argv,"binary":exact_immutable(Path(argv[0]),sha),"raw":reference}
    return None


def composed_observer_proof(result, expected, sha):
    evidence=result["evidence"]
    stages=[evidence[key]["binding"]["execution"] for key in ("native_stage_one","native_stage_two")]
    bound=[]
    for stage in stages:
        argv=stage["argv"]
        if stage["returncode"] or stage["binary_sha256"]!=sha or Path(argv[0]).name!=expected:
            return None
        bound.append({"argv":argv,"binary":exact_immutable(Path(argv[0]),sha)})
    link=evidence["actual_stage_link"]["record"]
    require(Path(stages[1]["argv"][-1]).resolve()==Path(link["path"]).resolve(),
            "Composed second stage did not consume the actual first-stage output")
    return {"stages":bound,"actual_stage_link":proof_path(link).as_posix(),"stage_link_sha256":link["sha256"]}


def case_report(root, bundle, entry):
    from variant_matrix import cases

    path = proof_path(entry["summary"])
    original_record = read_json(path)
    record = original_record["families"][entry["family"]] if "family" in entry else original_record
    snapshot = snapshot_files(entry["snapshot"])
    current = snapshot_files(bundle["current_snapshot"])
    changes=changed_production(bundle,snapshot,current)
    relative = entry["manifest"]
    historic_path = proof_path(entry["case_manifest"])
    key = "tests/dsp/oracles/mir/" + relative
    actual_snapshot = record.get("source_snapshot")
    if actual_snapshot:
        require(actual_snapshot["sha256"] == entry["snapshot"]["sha256"],
                f"Comparison report names a different source snapshot: {relative}")
    bound_manifest = record.get("case_manifest", record.get("manifest", entry.get("frozen_manifest_binding",{})))
    require(bound_manifest.get("sha256") == entry["case_manifest"]["sha256"],
            f"Comparison report does not bind its case manifest: {relative}")
    if actual_snapshot:
        require(snapshot.get(key) == entry["case_manifest"]["sha256"],
                f"Receipt case manifest is not bound by its source closure: {relative}")
    old_rows, new_rows = cases(historic_path), cases(member(root, relative))
    known = set()
    for observed in record["results"]:
        case_id = observed["id"]
        require(case_id in old_rows and case_id not in known, f"Invalid or duplicate result row: {case_id}")
        known.add(case_id)
        baseline = old_rows[case_id]
        current_case = new_rows.get(case_id)
        if not same_case(current_case,baseline) or not unchanged_observation(baseline,changes):
            continue
        require(observed["kind"] == baseline["kind"] and observed["source_pin"] == baseline["source_pin"],
                f"Numerical evidence points to the wrong public method: {case_id}")
        for boundary in ("registry","source_stage","prepared_graph","composed"):
            if (baseline["mode"]=="offline_pipeline") != (boundary=="composed"):
                continue
            result = comparison_at_boundary(observed,boundary)
            if result is None:
                continue
            observer = baseline.get("graph_observer",baseline["observer"]) if boundary=="prepared_graph" else baseline["observer"]
            filename = "bin/" + observer
            if filename not in snapshot:
                continue
            history=[record["original_terminal_receipt"]] if "original_terminal_receipt" in record else []
            execution = (composed_observer_proof(result,observer,snapshot[filename]) if boundary=="composed"
                         and result["status"]=="PASS" else observer_proof(result,observer,snapshot[filename],history))
            if not execution:
                continue
            proof = {**entry["summary"], "case_manifest_sha256": digest(historic_path), "execution": execution,
                     "observer_sha256": snapshot[filename], "snapshot_sha256": entry["snapshot"]["sha256"],
                     "scoped_source_delta":[change["identity"] for change in changes]}
            yield (relative, case_id, boundary), (observed, proof)


def ctest_log(report, name, raw, command):
    root = xml.parse(proof_path(report)).getroot()
    matches = [row for row in root.iter("testcase") if row.get("name") == name]
    require(len(matches) == 1, f"Expected one CTest result for {name}")
    match = matches[0]
    require(match.get("status") == "run" and match.find("failure") is None
            and match.find("skipped") is None, f"CTest {name} did not pass")
    capture_file=proof_path(raw)
    try:
        text=capture_file.read_text(encoding="utf-8")
    except UnicodeDecodeError:
        text=capture_file.read_text(encoding=locale.getencoding(),errors="replace")
    title=re.escape(name)
    capture=re.findall(r"(?m)^\d+/\d+ Testing: "+title+r"\n(.*?)(?=^\d+/\d+ Testing:|\Z)",text,re.S)
    require(len(capture)==1 and "Test Passed." in capture[0],f"Full CTest log lacks {name}")
    require(all('"'+part.replace("\\","/")+'"' in capture[0].replace("\\","/") for part in command),
            f"Full CTest log command differs: {name}")
    return capture[0].splitlines()


def live_output_lines(lines):
    markers,metrics = {}, {}
    for line in lines:
        parts=line.strip().split()
        if len(parts) < 3:
            continue
        tag,kind,*values=parts
        if tag=="PASS":
            require(kind not in markers, f"Repeated named CTest witness {kind}")
            markers[kind]=values
        if tag=="METRIC":
            field,count,error=values
            values=metrics.setdefault(kind,{})
            require(field not in values, f"Repeated live CTest field {kind}/{field}")
            values[field]={"passed":True,"finite_values":int(count),"max_absolute_error":float(error),
                           "mismatches":0,"policy":"exact" if field=="last_sample" else "Float32 abs 2e-6 + rel 1e-5"}
    return markers,metrics


def live_test_receipts(bundle, test):
    closure = snapshot_files(test["snapshot"])
    current = snapshot_files(bundle["current_snapshot"])
    changes=changed_production(bundle,closure,current)
    require(changes is not None and all(not set(change["kinds"]).intersection(test["expected_witnesses"]) for change in changes),
            "Live CTest production closure differs")
    binary = proof_path(test["binary"])
    require(closure["bin/" + binary.name] == test["binary"]["sha256"],"Live CTest observer identity differs")
    proof_path(test["original"])
    proof_path(test["registration"])
    recorded = read_json(proof_path(test["registration"]))["tests"]
    witnesses = [entry["command"] for entry in recorded if entry["name"]==test["test"]]
    require(len(witnesses)==1 and witnesses[0][0]==test["executed_path"]
            and Path(test["executed_path"]).name==binary.name,"Named CTest argv differs")
    require(Path(witnesses[0][1]).resolve()==Path(test["original"]["path"]).resolve(),"Live Aubio DLL argv differs")
    require(read_json(proof_path(test["terminal"]))["exit"]==0,"Live CTest terminal differs")
    marks,metrics=live_output_lines(ctest_log(test["junit"],test["test"],test["log"],witnesses[0]))
    require(set(marks)==set(test["expected_witnesses"]),"Per-kind CTest witness membership differs")
    for kind in marks:
        yield (test["test"],kind), {"status":"PASS","fields":metrics.get(kind,{}),"comparison":test,
                                  "metrics":list(metric_records(metrics.get(kind,{})))}


def read_bundles(paths, checkout, manifests):
    observed = {}
    live = {}
    receipts = []
    for path in paths:
        bundle = read_json(path)
        require(bundle["format"] == "mir-variant-evidence-bindings-v1", f"Unknown receipt bundle: {path}")
        fingerprint = bundle["current_snapshot"]
        inventory = snapshot_files(fingerprint)
        actual = production_inventory(inventory)
        for name, expected in actual.items():
            exact(member(checkout, name), expected)
        receipts.append(exact(path, digest(path)))
        for entry in bundle["comparisons"]:
            for key, observation in case_report(manifests, bundle, entry):
                observed.setdefault(key, []).append(observation)
        for entry in bundle.get("ctest",[]):
            for key, observation in live_test_receipts(bundle,entry):
                live.setdefault(key, []).append(observation)
    return observed, live, receipts


def accepted_receipts(variant, check, observed, live):
    if "manifest" not in check:
        for receipt in live.get((check["test"],check["witness"]),()):
            if set(receipt["fields"]) == set(check["fields"]):
                yield receipt
        return
    key = (check["manifest"], check["case"], variant["boundary"])
    for row, proof in observed.get(key, ()):
        result = comparison_at_boundary(row, variant["boundary"])
        if result is None or result["status"] == "PASS" and not fields_in_result(result, check["fields"]):
            continue
        status = result["status"]
        if status == "PASS" and row["comparison"].get("registry_link_required"):
            actual = result["evidence"]
            status = "PASS" if same_input_registry(observed, actual) else "PARTIAL"
        yield {"status": status, "comparison": proof, "id": check["case"],
               "source_mode": check["source_mode"], "original_status":check["original_status"],
               "metrics": list(metric_records(result))}


def same_input_registry(observed, bridge):
    case=bridge["source_registry_case"]
    key=case["manifest"],case["id"],"registry"
    for observation,_ in observed.get(key,()):
        comp=observation["comparison"]
        operands=comp.get("evidence",{}).get("request_sha256",comp.get("evidence",{}).get("request",{}))
        if isinstance(operands,dict):
            operands=operands.get("sha256")
        if comp["status"]=="PASS" and operands==bridge["request_sha256"]:
            return True
    return False


def check_disposition(evidences):
    if not evidences:
        return "UNOBSERVED"
    return evidences[-1]["status"]


def variant_disposition(rows):
    statuses = Counter(row["status"] for row in rows)
    if statuses["FAIL"]:
        return "FAIL"
    if statuses["BLOCKED"]:
        return "BLOCKED"
    if rows and statuses["PASS"] == len(rows):
        return "PASS"
    return "PARTIAL" if statuses["PASS"] or statuses["PARTIAL"] else "UNOBSERVED"


def incorporate_receipts(paths, checkout, manifests, variants):
    observed, live, proof = read_bundles(paths, checkout, manifests)
    for variant in variants:
        checks = []
        for check in variant["checks"]:
            evidences = list(accepted_receipts(variant, check, observed, live))
            checks.append({"check":check,"status":check_disposition(evidences),"receipts":evidences})
        status = variant_disposition(checks)
        variant["numerical_status"] = "PARTIAL" if variant["gap"] and status == "PASS" else status
        variant["numerical_evidence"] = checks
    return proof


def cell(value):
    return str(value).replace("|", "\\|").replace("\n", " ")


def markdown_report(report):
    head = ["# MIR public variants", "",
            "Evidence rows use the same inventory that checks public registration and source-test presence.", "",
            "| Public ID | Variant | Boundary | Source test | CTest | Numerical receipt | Required behavior | Open evidence |",
            "| --- | --- | --- | --- | --- | --- | --- | --- |"]
    for row in report["results"]:
        fields = ("kind", "variant", "boundary", "source_test_presence", "test_registration", "numerical_status", "contract","gap")
        head.append("| " + " | ".join(cell(row[key] or "") for key in fields) + " |")
    return "\n".join(head) + "\n"
