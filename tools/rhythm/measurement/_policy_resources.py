"""Bind completed retained process evidence to an offline calibration observation.

This adapter neither measures processes nor predicts the cost of a new apply.
The candidate owns references to existing receipts; no claimed totals are trusted.
"""
from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path

from ._model import MeasurementError
from ._streaming_profile import (
    ADAPTIVE_FAMILY, ADAPTIVE_KEY, CONTROLLED_C1, CONTROLLED_FLAG, OWNER_TIMING_FLAG, STOCK_TIMING,
    bind_streaming_graph_refinement, bind_streaming_refinement, bind_streaming_refinement_argv,
    streaming_accent_model, streaming_owner_timing, streaming_replay_timing,
)
from ._selection import adaptive_diagnostic_policy, validate_policy

COST_SCOPE = "mandatory_controller_source_selector_apply_lifetimes.v1"
CALIBRATION_UNKNOWN = "completed-flow cost is observed invocation only, not a preexecution cost bound"
STREAMING_SCHEMA = "rhythm-streaming-pcm-evidence.v2"


def _count(value, name):
    if isinstance(value, bool) or not isinstance(value, (str, int)) or not str(value).isascii() or not str(value).isdigit():
        raise MeasurementError(f"{name} requires an exact nonnegative integer")
    return int(value)


def _digest(value):
    if not isinstance(value, str) or len(value) != 64 or any(c not in "0123456789abcdef" for c in value):
        raise MeasurementError("Completed resource identity requires SHA256")
    return value


def _file(reference, base, file_sha256, expected=None):
    path = (base / reference["path"]).resolve()
    if expected is not None and path != Path(expected).resolve():
        raise MeasurementError("Completed resource document path differs from its executed invocation")
    if reference.get("sha256") != file_sha256(path):
        raise MeasurementError("Completed resource document SHA256 mismatch")
    return path


def _read(reference, base, file_sha256, expected=None, lines=False):
    path = _file(reference, base, file_sha256, expected)
    text = path.read_text(encoding="utf-8")
    return path, [json.loads(row) for row in text.splitlines() if row] if lines else json.loads(text)


def _arguments(command):
    result = {}
    for index, value in enumerate(command):
        if not isinstance(value, str) or not value.startswith("--"):
            continue
        if value in result:
            raise MeasurementError("Duplicate executed streaming option")
        result[value] = command[index + 1] if index + 1 < len(command) else None
    return result


def _terminal_rows(rows, samples):
    unique, births = {}, {}
    for row in rows:
        pid, birth = _count(row["pid"], "PID"), _count(row["creation_filetime_100ns"], "birth")
        times = row["process_times"]
        if not birth or _count(times["created"], "creation") != birth or _count(times["exited"], "exit") <= birth:
            raise MeasurementError("Completed resources need terminal PID/birth lifetimes")
        if pid in births and births[pid] != birth:
            raise MeasurementError("Reused PID in completed resources")
        births[pid] = birth
        if row.get("cpu_available") is not True:
            raise MeasurementError("Completed process CPU is unavailable")
        total = _count(row["total_cpu_ns"], "CPU")
        if total != _count(row["kernel_cpu_ns"], "kernel CPU") + _count(row["user_cpu_ns"], "user CPU"):
            raise MeasurementError("Completed process CPU counters disagree")
        if pid in unique and unique[pid] != row:
            raise MeasurementError("Conflicting duplicate PID/birth counters")
        unique[pid] = row
    for pid, row in unique.items():
        prior, prior_peak = 0, 0
        for sample in samples:
            if sample["pid"] != pid:
                continue
            if _count(sample["creation_filetime_100ns"], "sample birth") != births[pid]:
                raise MeasurementError("Process sample belongs to another birth")
            if sample.get("cpu_available") is True:
                current = _count(sample["total_cpu_ns"], "sample CPU")
                if current < prior or current > _count(row["total_cpu_ns"], "terminal CPU"):
                    raise MeasurementError("Completed process CPU counter regressed")
                prior = current
            if row.get("memory_available") is True and sample.get("memory_available") is True:
                peak = _count(sample["process_memory"]["peak_working_set_bytes"], "sample PeakWS")
                if peak < prior_peak or peak > _count(row["process_memory"]["peak_working_set_bytes"], "terminal PeakWS"):
                    raise MeasurementError("Completed process lifetime PeakWS regressed")
                prior_peak = peak
    return unique


def _sidecars(rows, samples, receipt, guard):
    root = rows.get(receipt["launched_pid"])
    if root is None or root["parent_pid"] != receipt.get("controller_pid"):
        raise MeasurementError("Charged controller has another external launcher parent")
    guarded = {}
    for row in guard.get("known_own_descendants", []):
        pid = row["pid"]
        if pid not in rows or (pid in guarded and guarded[pid] != row):
            raise MeasurementError("Ownership guard contains a foreign/conflicting PID")
        actual = rows[pid]
        if row.get("state") == "owned_terminal":
            if _count(row["creation_filetime_100ns"], "guard birth") != _count(actual["creation_filetime_100ns"], "birth"):
                raise MeasurementError("Ownership guard has another process birth")
        elif row.get("state") == "not_openable" and row.get("error") in (87, 1168):
            # Retained terminal row and the validated ancestry prove the old identity;
            # this guard query does not make an unrelated reused PID chargeable.
            if "creation_filetime_100ns" in row and row["creation_filetime_100ns"] != actual["creation_filetime_100ns"]:
                raise MeasurementError("Unavailable guard query contradicts the retained birth")
        else:
            raise MeasurementError("Ownership guard has no supported terminal proof")
        guarded[pid] = row
    if set(guarded) != set(rows) or guard.get("excluded_invalid_parent_chains") or guard.get("discovery_classifications"):
        raise MeasurementError("Ownership guard does not cover the complete charged PID set")
    covered = set()
    for sample in samples:
        pid = sample["pid"]
        if pid not in rows:
            raise MeasurementError("Resource sample contains an unaccounted process")
        actual = rows[pid]
        if (_count(sample["creation_filetime_100ns"], "sample birth") != _count(actual["creation_filetime_100ns"], "birth") or
                sample.get("parent_pid") != actual["parent_pid"] or sample.get("image", "").lower() != actual["image"].lower()):
            raise MeasurementError("Resource sample identity/parent/image differs from its charged process")
        covered.add(pid)
    if covered != set(rows):
        raise MeasurementError("Resource samples do not cover every mandatory process")


def _roles(rows, receipt):
    pid = receipt["launched_pid"]
    if receipt.get("ctest_pid", pid) != pid or pid not in rows or len(rows) != 4:
        raise MeasurementError("Completed cost requires controller and exactly three mandatory child roles")
    controller = rows[pid]
    children = [row for row in rows.values() if row["parent_pid"] == pid]
    sources = [row for row in children if row["image"].lower() == "rhythm_replay.exe"]
    selectors = [row for row in children if row["image"].lower() == "python.exe"]
    if len(children) != 2 or len(sources) != 1 or len(selectors) != 1:
        raise MeasurementError("Incomplete mandatory controller/source/selector roles")
    apply = [row for row in rows.values() if row["parent_pid"] == selectors[0]["pid"]]
    if len(apply) != 1 or apply[0]["image"].lower() != "rhythm_replay.exe":
        raise MeasurementError("Missing mandatory Streaming apply process")
    result = {"controller": controller, "producer": sources[0], "selector": selectors[0], "apply": apply[0]}
    for role, row in result.items():
        proof = row["ancestry_proof"]
        if role == "controller":
            if proof != {"kind": "direct_Popen_handle"}:
                raise MeasurementError("Controller has no retained launch handle")
            continue
        parent = rows[row["parent_pid"]]
        child_times, parent_times = row["process_times"], parent["process_times"]
        if (proof.get("kind") != "parent_creation_exit_bounds" or proof.get("handle_parent_pid") != parent["pid"] or
                proof.get("child_creation") != child_times["created"] or proof.get("parent_creation") != parent_times["created"] or
                not parent_times["created"] <= child_times["created"] < child_times["exited"] <= parent_times["exited"]):
            raise MeasurementError("Mandatory child has an unproven parent/birth lifetime")
        discovery_exit = _count(proof.get("parent_exit_at_discovery", 0), "discovery parent exit")
        if discovery_exit and not parent_times["created"] <= child_times["created"] <= discovery_exit <= parent_times["exited"]:
            raise MeasurementError("Discovery parent exit does not cover the child")
    if not result["producer"]["process_times"]["exited"] < result["selector"]["process_times"]["created"]:
        raise MeasurementError("Source and selector lifetime order is unproven")
    return result


def _artifact_lifetime(path, row):
    modified = path.stat().st_mtime_ns + 11644473600000000000
    if not row["process_times"]["created"] * 100 <= modified <= row["process_times"]["exited"] * 100:
        raise MeasurementError("Streaming artifact metadata is outside its corresponding child lifetime")


def require_complete_streaming_extent(data, require_frames=False):
    identity, extent = data["identity"], data["run"]
    intended = _count(extent["intended_source_samples"], "intended extent")
    if (not _count(identity["source_clock_epoch"], "source epoch") or
            not isinstance(identity.get("source_clock_domain"), str) or not identity["source_clock_domain"] or
            not _count(identity["prepared_context_generation"], "prepared context") or not intended or
            _count(extent["accepted_source_samples"], "accepted extent") != intended or
            _count(extent["accepted_source_frontier_end"], "source frontier") != intended or
            not _count(extent["emitted_target_samples"], "target extent")):
        raise MeasurementError("Streaming evidence has no complete positive epoch/source extent")
    if require_frames and (not isinstance(data.get("frames"), list) or not data["frames"]):
        raise MeasurementError("Adaptive evidence has no analyzer frames")


def _streaming_pair(spec, run_documents, policy, protocol):
    if protocol["scope"]["consumer_scope_id"] != STREAMING_SCHEMA:
        raise MeasurementError("Completed cost uses another mandatory consumer scope")
    ids = [spec["producer_run_id"], spec["apply_run_id"]]
    if len(set(ids)) != 2:
        raise MeasurementError("Completed cost needs two distinct streaming invocation IDs")
    by_id = {item["run_id"]: (item, data) for item, data in run_documents}
    if set(by_id) != set(ids):
        raise MeasurementError("Completed cost must bind exactly the candidate's source and apply runs")
    pair = [by_id[key] for key in ids]
    for item, data in pair:
        if data.get("schema") != STREAMING_SCHEMA or not data["run"].get("complete"):
            raise MeasurementError("Completed heavy flow cannot use partial or other-consumer observations")
        bind_streaming_refinement(data["profile"], policy)
        if data["profile"].get("streaming_timing_kind") != 2 or data["storage"].get("observer_enabled") is not True:
            raise MeasurementError("Completed cost needs actual paced heavy-observer evidence")
        _digest(data["identity"]["binary_sha256"])
        if data["profile"]["policy_id"] != policy["id"] or data["identity"]["source_sha256"] != protocol["scope"]["input_sha256"]:
            raise MeasurementError("Completed cost belongs to another candidate/input")
    first, second = pair[0][1], pair[1][1]
    if any(streaming_replay_timing(data) != STOCK_TIMING for data in (first, second)):
        raise MeasurementError("Completed producer/apply do not use the supported replay clock")
    if streaming_owner_timing(first) != streaming_owner_timing(second):
        raise MeasurementError("Completed producer/apply owner timing declarations differ")
    if ADAPTIVE_KEY in policy and int(second["timing_binding"]["monotonic_origin_ns"]) <= int(first["timing_binding"]["monotonic_origin_ns"]):
        raise MeasurementError("Completed adaptive apply requires a fresh later replay clock origin")
    require_complete_streaming_extent(first, require_frames=ADAPTIVE_KEY in policy)
    if ADAPTIVE_KEY in policy:
        require_complete_streaming_extent(second, require_frames=True)
    if (pair[0][0]["sha256"] == pair[1][0]["sha256"] or first["identity"] != second["identity"] or
            first["profile"] != second["profile"] or first["run"] != second["run"] or first["storage"] != second["storage"]):
        raise MeasurementError("Completed source/apply scope, epoch, execution context or extent differs")
    return pair


def _adaptive_apply_argv(selection, setup, output, policy, expected, controlled, declaration):
    command = selection.get("execution_argv")
    if not isinstance(command, list) or not command or not all(isinstance(arg, str) for arg in command):
        raise MeasurementError("Completed adaptive apply needs the selector's actual executed argv")
    bind_streaming_refinement_argv(command, policy)
    args = _arguments(command)
    if (any(args.get(key) != value for key, value in expected.items()) or
            Path(command[0]).resolve() != Path(setup["binary"]).resolve() or
            Path(args.get("--input", "")).resolve() != Path(setup["input"]).resolve() or
            Path(args.get("--out", "")).resolve() != output/"apply-streaming" or "--streaming-capacity" in args or
            (CONTROLLED_FLAG in args) != controlled or args.get(OWNER_TIMING_FLAG) != declaration):
        raise MeasurementError("Completed adaptive apply argv differs from its pinned heavy execution")


def _execution(spec, refs, base, file_sha256, policy, protocol, pair, roles):
    receipt, setup, source, streaming_source, selection, basis = [refs[key] for key in
        ("receipt", "setup", "source_manifest", "streaming_source_manifest", "selection", "basis_protocol")]
    command = receipt["command"]
    if (len(command) != 4 or command[1] != "-c" or Path(command[0]).resolve() != Path(setup["python"]).resolve() or
            sha256(command[2].encode("utf-8")).hexdigest() != source["controller_body"]["sha256"] or
            Path(command[3]).resolve() != (base / spec["setup"]["path"]).resolve() or
            source["setup_sha256"] != spec["setup"]["sha256"]):
        raise MeasurementError("Completed controller command/body/setup binding differs")
    if (roles["controller"]["image"].lower() != Path(command[0]).name.lower() or
            Path(setup["selector"]).resolve() != Path(__file__).resolve().parents[1] / "select_policy.py"):
        raise MeasurementError("Completed flow did not use the normal controller/selector entry point")
    if (source["streaming_source_identity"] != streaming_source["source_identity"] or
            Path(source["streaming_source_manifest"]).resolve() != (base / spec["streaming_source_manifest"]["path"]).resolve()):
        raise MeasurementError("Completed resource source identity differs")
    _digest(streaming_source["source_identity"])
    actual_scope = deepcopy(basis["scope"])
    actual_scope["cost_scope_id"] = COST_SCOPE
    if (actual_scope != protocol["scope"] or basis["policies"] != protocol["policies"] or
            basis.get("policy_family") != protocol.get("policy_family")):
        raise MeasurementError("Completed calibration basis uses another workload/protocol scope")
    if Path(setup["protocol"]).resolve() != (base / spec["basis_protocol"]["path"]).resolve():
        raise MeasurementError("Completed calibration protocol path differs")
    args = _arguments(setup["producer_command"])
    bind_streaming_refinement_argv(setup["producer_command"], policy)
    first = pair[0][1]
    expected = {"--graph": "streaming-rhythm", "--streaming-timing": "corrected-paced", "--streaming-policy-id": policy["id"],
                "--streaming-tempo-refinement": policy["tempo_refinement"], "--streaming-budget-ops": str(policy["budget_ops"]),
                "--streaming-refinement-period-frames": str(policy["refinement_period_frames"]),
                "--dsp-workers": str(first["identity"]["workers"]), "--packet-samples": str(first["identity"]["packet_samples"])}
    if any(args.get(key) != value for key, value in expected.items()) or "--streaming-capacity" in args:
        raise MeasurementError("Completed producer argv differs from its heavy policy/execution context")
    controlled = streaming_accent_model(first) == CONTROLLED_C1
    if (CONTROLLED_FLAG in args) != controlled:
        raise MeasurementError("Completed producer argv differs from its inspected accent model")
    declaration, digest = streaming_owner_timing(first)
    if args.get(OWNER_TIMING_FLAG) != declaration:
        raise MeasurementError("Completed producer argv differs from its inspected owner timing")
    if (setup["binary_sha256"] != first["identity"]["binary_sha256"] or
            file_sha256(Path(args["--input"])) != first["identity"]["source_sha256"] or
            Path(setup["input"]).resolve() != Path(args["--input"]).resolve() or
            Path(setup["binary"]).resolve() != Path(setup["producer_command"][0]).resolve()):
        raise MeasurementError("Completed input/binary identity differs")
    output = Path(args["--out"]).resolve().parent
    expected_paths = [output / "producer-streaming/streaming-pcm-evidence.json", output / "apply-streaming/streaming-pcm-evidence.json"]
    for (item, _), path, role in zip(pair, expected_paths, ("producer", "apply")):
        if Path(item["resolved_path"]).resolve() != path:
            raise MeasurementError("Completed cost references another run's streaming output path")
        _artifact_lifetime(path, roles[role])
        graph = path.parent / "graph.json"
        if file_sha256(graph) != first["identity"]["graph_sha256"]:
            raise MeasurementError("Completed streaming graph artifact differs from its identity")
        bind_streaming_graph_refinement(json.loads(graph.read_text(encoding="utf-8")), policy)
        _artifact_lifetime(graph, roles[role])
    if ((base / spec["selection"]["path"]).resolve() != output / "selection.json" or
            selection.get("schema") != "rhythm-policy-selection.v1" or selection.get("selected_policy") is not None or
            selection.get("scope") != basis["scope"] or selection.get("policy_family") != protocol["policy_family"] or
            selection.get("assessment_status") != "Uncertified" or selection.get("diagnostic_policy") != policy or
            selection.get("execution") != {"runner_returncode": 0, "binding_status": "verified"} or
            selection.get("streaming_workers") != first["identity"]["workers"] or
            selection.get("streaming_packet_samples") != first["identity"]["packet_samples"] or
            selection.get("streaming_binary_sha256") != first["identity"]["binary_sha256"] or
            selection.get("execution_graph_sha256") != first["identity"]["graph_sha256"]):
        raise MeasurementError("Completed diagnostic apply/result binding differs")
    if (selection.get("streaming_accent_source_model") != streaming_accent_model(first) or
            (ADAPTIVE_KEY in policy or controlled or "streaming_replay_timing" in selection) and
            (selection.get("streaming_replay_timing") != STOCK_TIMING or
             selection.get("streaming_replay_graph_bound") is not True)):
        raise MeasurementError("Completed diagnostic apply/result replay profile differs")
    if (selection.get("streaming_owner_timing_declaration"), selection.get("streaming_owner_timing_sha256")) != (declaration, digest):
        raise MeasurementError("Completed diagnostic apply/result owner timing differs")
    if ADAPTIVE_KEY in policy:
        if (selection.get("selected_graph_sha256") is not None or
                selection.get("adaptive_source_origin_ns") != first["timing_binding"]["monotonic_origin_ns"] or
                Path(args["--out"]).resolve() != output/"producer-streaming"):
            raise MeasurementError("Completed adaptive diagnostic differs from its pinned source execution")
        _adaptive_apply_argv(selection, setup, output, policy, expected, controlled, declaration)
        reference = basis["scope"].get("forecast_reference_sha256")
        if reference is not None and file_sha256(Path(setup["reference"])) != reference:
            raise MeasurementError("Completed adaptive forecast reference differs from its pinned digest")
    _artifact_lifetime(output / "selection.json", roles["selector"])


def bind_completed_resources(spec, base, protocol, policy, run_documents, file_sha256):
    """Recompute an ex-post observation; never authorize a current/future apply."""
    if spec is None:
        return None
    if not isinstance(spec, dict):
        raise MeasurementError("Completed resources must be an explicit reference object")
    if protocol.get("policy_family") == ADAPTIVE_FAMILY:
        if policy != adaptive_diagnostic_policy(protocol):
            raise MeasurementError("Completed adaptive cost differs from the sole pinned policy")
    elif protocol.get("policy_family") == "uniform_streaming.v1":
        validate_policy(policy)
    else:
        raise MeasurementError("Unsupported completed-cost policy family")
    if spec.get("cost_scope_id") != COST_SCOPE or protocol["scope"]["cost_scope_id"] != COST_SCOPE:
        raise MeasurementError("Completed resource scope is not the named four-PID lifetime scope")
    keys = ("receipt", "owned_processes", "samples", "guard", "setup", "source_manifest",
            "streaming_source_manifest", "selection", "basis_protocol")
    if not all(key in spec for key in (*keys, "producer_run_id", "apply_run_id")):
        raise MeasurementError("Completed resource identity/coverage references are missing")
    refs = {key: _read(spec[key], base, file_sha256, lines=key == "samples")[1] for key in keys}
    receipt, guard = refs["receipt"], refs["guard"]
    if (receipt.get("state") != "TERMINAL" or receipt.get("exit_code") != 0 or
            receipt.get("observation_protocol") != "handle_parent_lifetime_v2" or
            guard.get("state") != "PASS" or guard.get("unknown") != [] or guard.get("owned_orphans_found") != [] or
            guard.get("termination_performed") is not False or guard.get("stage") != receipt["name"] or
            receipt.get("owned_processes_sha256") != spec["owned_processes"]["sha256"] or
            receipt.get("samples_sha256") != spec["samples"]["sha256"]):
        raise MeasurementError("Completed resource terminal/ownership/hash coverage is incomplete")
    rows = _terminal_rows(refs["owned_processes"], refs["samples"])
    _sidecars(rows, refs["samples"], receipt, guard)
    roles = _roles(rows, receipt)
    pair = _streaming_pair(spec, run_documents, policy, protocol)
    _execution(spec, refs, base, file_sha256, policy, protocol, pair, roles)
    cpu = sum(_count(row["total_cpu_ns"], "CPU") for row in rows.values())
    memory = None
    if all(row.get("memory_available") is True for row in rows.values()):
        peak = {role: _count(row["process_memory"]["peak_working_set_bytes"], "lifetime PeakWS") for role, row in roles.items()}
        memory = {"lower": str(max(peak.values())),
                  "upper": str(peak["controller"] + max(peak["producer"], peak["selector"] + peak["apply"])), "unit": "byte"}
    return {"kind": "completed_process_tree_calibration", "applicability": "observed_invocation_only",
            "cost_scope_id": COST_SCOPE, "invocation_id": "completed:" + spec["receipt"]["sha256"],
            "run_ids": [spec["producer_run_id"], spec["apply_run_id"]],
            "cpu": {"value": str(cpu), "unit": "ns", "meaning": "complete_process_cpu"},
            "covered_process_WS_envelope": memory, "exact_physical_ram_bytes": None,
            "ram_scope": "four charged process lifetimes; overlap-aware working-set envelope, not exact simultaneous or physical shared-page aggregate",
            "streaming_source_identity": refs["streaming_source_manifest"]["source_identity"],
            "streaming_identity": deepcopy(pair[0][1]["identity"]), "policy": deepcopy(policy),
            "roles": {key: {"pid": row["pid"], "birth": row["creation_filetime_100ns"], "exit": str(row["process_times"]["exited"])} for key, row in roles.items()},
            "references": deepcopy(spec), "evaluator_id": file_sha256(Path(__file__)),
            "binding_unknown": CALIBRATION_UNKNOWN}
