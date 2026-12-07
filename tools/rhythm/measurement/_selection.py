"""Cold finite-policy selection; numerical evidence is not an analyzer or ground truth.

The caller supplies independently computed, source-bound numeric observations.
This module checks hard limits without compensation. Missing full-J or full-cost
observations remain Uncertified. Selection applies only to the declared scope.
"""
from copy import deepcopy
from decimal import Decimal, InvalidOperation

from ._model import MeasurementError, identifier, integer
from ._streaming_profile import ADAPTIVE_FAMILY, ADAPTIVE_KEY, adaptive_refinement

REQUIRED_GROUPS = frozenset((
    "tempo", "alternatives", "anchored_grid", "future_beat", "phenomenal_accents",
    "transitions", "support", "age", "availability_reasons", "cpu", "physical_ram",
))
POLICY_FIELDS = frozenset(("id", "tempo_refinement", "budget_ops", "refinement_period_frames"))


def _decimal(value, name):
    if isinstance(value, bool) or not isinstance(value, (str, int, float)):
        raise MeasurementError(f"{name} must be a finite decimal")
    try:
        result = Decimal(str(value))
    except InvalidOperation as error:
        raise MeasurementError(f"{name} must be a finite decimal") from error
    if not result.is_finite():
        raise MeasurementError(f"{name} must be finite")
    return result


def validate_policy(row, adaptive=False):
    fields = POLICY_FIELDS | {ADAPTIVE_KEY} if adaptive else POLICY_FIELDS
    if not isinstance(row, dict) or set(row) != fields:
        raise MeasurementError("Policy fields differ from the declared refinement family")
    identifier(row["id"], "policy.id")
    if row["tempo_refinement"] not in ("preliminary-only", "refine-when-ready", "refine-when-needed"):
        raise MeasurementError("Unknown tempo refinement mode")
    budget = integer(row["budget_ops"], "policy.budget_ops")
    period = integer(row["refinement_period_frames"], "policy.refinement_period_frames")
    if budget > 0xffffffff or not 1 <= period <= 0xffffffff:
        raise MeasurementError("Streaming settings are outside UInt32/positive-period bounds")
    if period != 1 and row["tempo_refinement"] != "refine-when-needed":
        raise MeasurementError("Only refine-when-needed accepts a non-unit refinement period")
    if adaptive:
        if period != 1 or row["tempo_refinement"] != "refine-when-needed":
            raise MeasurementError("Adaptive refinement requires refine-when-needed and base period one")
        adaptive_refinement(row[ADAPTIVE_KEY])
    return deepcopy(row)


def _requirements(protocol):
    rows = protocol["requirements"]
    if not isinstance(rows, list):
        raise MeasurementError("requirements must be an explicit list")
    result = {}
    for row in rows:
        key = identifier(row["id"], "requirement.id")
        if key in result or row["group"] not in REQUIRED_GROUPS:
            raise MeasurementError("Duplicate requirement or unknown full-J/resource group")
        for field in ("unit", "meaning"):
            identifier(row[field], "requirement." + field)
        fixed_meanings = {"phenomenal_accents": "perceived_phenomenal_accents",
                          "cpu": "complete_process_cpu",
                          "physical_ram": "observed_process_lifetime_peak_working_set"}
        if row["group"] in fixed_meanings and row["meaning"] != fixed_meanings[row["group"]]:
            raise MeasurementError("Acoustic proxies/partial cost/commit are not the required full-J or physical-peak meaning")
        if row["group"] in ("cpu", "physical_ram") and row["unit"] != ("ns" if row["group"] == "cpu" else "byte"):
            raise MeasurementError("CPU and physical-memory units must be ns and byte")
        bounds = [field for field in ("minimum", "maximum") if row.get(field) is not None]
        if not bounds:
            raise MeasurementError("Every configured requirement needs an explicit numerical bound")
        for field in bounds:
            limit = _decimal(row[field], "requirement." + field)
            if row["group"] in ("cpu", "physical_ram") and (isinstance(row[field], float) or limit < 0 or limit != limit.to_integral_value()):
                raise MeasurementError("Resource limits require exact nonnegative integers")
        if len(bounds) == 2 and _decimal(row["minimum"], "minimum") > _decimal(row["maximum"], "maximum"):
            raise MeasurementError("Requirement minimum exceeds maximum")
        result[key] = row
    return result


def _protocol(protocol, family="uniform_streaming.v1"):
    if protocol.get("schema") != "rhythm-policy-protocol.v1":
        raise MeasurementError("Expected rhythm-policy-protocol.v1")
    if protocol.get("policy_family") != family:
        raise MeasurementError("Protocol differs from the required policy family")
    scope = protocol["scope"]
    for field in ("workload_id", "profile_id", "release_policy_id", "consumer_scope_id", "cost_scope_id"):
        identifier(scope[field], "scope." + field)
    if not isinstance(scope.get("input_sha256"), str) or len(scope["input_sha256"]) != 64:
        raise MeasurementError("Scope requires its actual finite input/manifest SHA256")
    if any(c not in "0123456789abcdef" for c in scope["input_sha256"]):
        raise MeasurementError("Invalid scope SHA256")
    policies = [validate_policy(row, adaptive=family == ADAPTIVE_FAMILY) for row in protocol["policies"]]
    if not policies or len({p["id"] for p in policies}) != len(policies):
        raise MeasurementError("A nonempty ordered finite family of unique policies is required")
    identifier(protocol["cpu_interval_procedure_id"], "cpu_interval_procedure_id")
    return policies, _requirements(protocol)


def adaptive_diagnostic_policy(protocol):
    policies, _ = _protocol(protocol, ADAPTIVE_FAMILY)
    if len(policies) != 1 or protocol["scope"]["consumer_scope_id"] != "rhythm-streaming-pcm-evidence.v2":
        raise MeasurementError("Adaptive diagnostics require one pinned policy with the heavy Streaming consumer")
    return policies[0]


def _observation(requirement, row, run_ids):
    if row is None or row.get("value") is None:
        return "Unknown", "missing numerical observation"
    if row.get("unit") != requirement["unit"] or row.get("meaning") != requirement["meaning"]:
        raise MeasurementError("Observation unit/meaning does not match the predeclared requirement")
    sources = row.get("run_ids")
    if not isinstance(sources, list) or not sources or len(set(sources)) != len(sources) or not set(sources) <= run_ids:
        raise MeasurementError("Every numeric observation must bind its actual measured run IDs")
    identifier(row.get("evaluator_id"), "observation.evaluator_id")
    if requirement["group"] not in ("cpu", "physical_ram"):
        identifier(row.get("reference_id"), "observation.reference_id")
    value = _decimal(row["value"], "observation.value")
    if requirement["group"] in ("cpu", "physical_ram") and (isinstance(row["value"], float) or value < 0 or value != value.to_integral_value()):
        raise MeasurementError("Resource observations require nonnegative exact integers")
    low, high = requirement.get("minimum"), requirement.get("maximum")
    failed = (low is not None and value < _decimal(low, "minimum")) or (high is not None and value > _decimal(high, "maximum"))
    return ("Fail", "hard numerical limit violated") if failed else ("Pass", None)


def _assess(policy, row, requirements, scope):
    if row is None:
        return {"id": policy["id"], "status": "Uncertified", "unknown": ["candidate evidence missing"], "violations": [], "checks": {}}, set()
    if row.get("schema") != "rhythm-policy-evidence.v1" or row.get("policy") != policy or row.get("scope") != scope:
        raise MeasurementError("Candidate policy/scope does not match the frozen protocol")
    run_ids = row.get("run_ids")
    if not isinstance(run_ids, list) or len(set(run_ids)) != len(run_ids):
        raise MeasurementError("Candidate evidence needs unique measured run IDs")
    for value in run_ids:
        identifier(value, "run_id")
    observations = row.get("observations", {})
    if not isinstance(observations, dict) or not set(observations) <= set(requirements):
        raise MeasurementError("Observation has no predeclared numerical requirement")
    checks = {key: _observation(spec, observations.get(key), set(run_ids)) for key, spec in requirements.items()}
    unknown = ["missing requirement group: " + group for group in sorted(REQUIRED_GROUPS - {r["group"] for r in requirements.values()})]
    unknown += [key for key, (state, _) in checks.items() if state == "Unknown"]
    unknown += row.get("binding_unknown", [])
    if not run_ids:
        unknown.append("no actual measured run")
    violations = [key for key, (state, _) in checks.items() if state == "Fail"]
    violations += row.get("execution_violations", [])
    status = "Infeasible" if violations else "Uncertified" if unknown else "Feasible"
    return {"id": policy["id"], "status": status, "unknown": unknown, "violations": violations,
            "checks": {key: {"status": state, "reason": why} for key, (state, why) in checks.items()}}, set(run_ids)


def _dominance(protocol, paired, feasible, runs):
    edges, seen = set(), set()
    for row in paired:
        left, right = row["left"], row["right"]
        if left == right or left not in runs or right not in runs or (left, right) in seen:
            raise MeasurementError("Duplicate/unknown/self paired CPU comparison")
        seen.add((left, right))
        if row.get("procedure_id") != protocol["cpu_interval_procedure_id"] or row.get("scope") != protocol["scope"]:
            raise MeasurementError("Paired CPU evidence uses a different procedure/scope")
        pairs = row.get("run_pairs")
        if not isinstance(pairs, list) or not pairs or len({tuple(p) for p in pairs}) != len(pairs):
            raise MeasurementError("Paired CPU evidence must bind unique actual run pairs")
        if any(not isinstance(p, (list, tuple)) or len(p) != 2 or p[0] not in runs[left] or p[1] not in runs[right] for p in pairs):
            raise MeasurementError("Paired CPU evidence refers to another measured run")
        if len(pairs) != len(runs[left]) or len(pairs) != len(runs[right]) or {p[0] for p in pairs} != runs[left] or {p[1] for p in pairs} != runs[right]:
            raise MeasurementError("Paired CPU evidence must cover each measured repetition once")
        lower, upper = _decimal(row["lower_ns"], "lower_ns"), _decimal(row["upper_ns"], "upper_ns")
        if lower > upper:
            raise MeasurementError("Paired CPU interval is reversed")
        if left in feasible and right in feasible:
            if upper < 0:
                edges.add((left, right))
            elif lower > 0:
                edges.add((right, left))
    return edges


def _cyclic(nodes, edges):
    remaining = set(nodes)
    while remaining:
        roots = {n for n in remaining if not any(b == n and a in remaining for a, b in edges)}
        if not roots:
            return True
        remaining -= roots
    return False


def select_policy(protocol, evidence, paired_cpu_intervals=()):
    """Return a cold setting or explicit absence; never execute/probe DSP here.

    This is numerical assessment logic. An upstream evaluator remains responsible
    for reference semantics, declared cost/consumer/phase completeness and the
    validity of the predeclared paired interval procedure. IDs bind that evidence;
    their presence is not independent proof of scientific quality.
    """
    policies, requirements = _protocol(protocol)
    by_id = {}
    for row in evidence:
        key = row.get("policy", {}).get("id")
        if key not in {p["id"] for p in policies} or key in by_id:
            raise MeasurementError("Duplicate or undeclared candidate evidence")
        by_id[key] = row
    assessments, runs = [], {}
    for policy in policies:
        result, run_ids = _assess(policy, by_id.get(policy["id"]), requirements, protocol["scope"])
        assessments.append(result)
        runs[policy["id"]] = run_ids
    if sum(len(values) for values in runs.values()) != len(set().union(*runs.values())):
        raise MeasurementError("A measured run cannot be relabelled as another policy")
    feasible = {r["id"] for r in assessments if r["status"] == "Feasible"}
    edges = _dominance(protocol, paired_cpu_intervals, feasible, runs)
    invalid = _cyclic(feasible, edges)
    eligible = [p for p in policies if p["id"] in feasible and not any(b == p["id"] for _, b in edges)]
    selected = None if invalid or not eligible else eligible[0]
    if invalid:
        status = "AssessmentInvalid"
    elif selected:
        status = "Feasible"
    elif all(r["status"] == "Infeasible" for r in assessments):
        status = "NoFeasibleCandidate"
    else:
        status = "Uncertified"
    all_assessed = all(r["status"] != "Uncertified" for r in assessments)
    strict_winner = bool(selected and all_assessed and all(other == selected["id"] or (selected["id"], other) in edges for other in feasible))
    return {"schema": "rhythm-policy-selection.v1", "policy_family": "uniform_streaming.v1", "assessment_status": status,
            "scope": deepcopy(protocol["scope"]), "selected_policy": deepcopy(selected),
            "selection_basis": "paired_cpu_dominance" if strict_winner else "predeclared_order_of_nondominated" if selected else None,
            "winner_status": "EmpiricalStrictWinner" if strict_winner else "Unknown",
            "selected_graph_sha256": by_id.get(selected["id"], {}).get("graph_sha256") if selected else None,
            "tie_candidates": [p["id"] for p in eligible], "assessments": assessments,
            "dominance_edges": [list(edge) for edge in sorted(edges)],
            "diagnostic_policy": None}
