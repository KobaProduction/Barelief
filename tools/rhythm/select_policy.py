"""Select a cold streaming policy from source-bound offline numerical evidence.

No analyzer is run here. Streaming options consume selected_policy only when
assessment_status is Feasible. Current legacy exports cover a strict subset of
full J/cost and therefore normally produce Uncertified, not a fabricated winner.
"""
import argparse
from copy import deepcopy
from pathlib import Path
import subprocess

from evaluate_corpus import read_json, write_json
from evaluate_replay import sha256
from measurement import MeasurementError, load_measurement
from measurement._selection import adaptive_diagnostic_policy, select_policy, validate_policy
from measurement._policy_metrics import (RUN_SCHEMAS, capacity_binding, produce_metrics, validate_streaming_graph,
                                         streaming_execution_context, validate_checkpoint_references)
from measurement._policy_metrics import exact_count
from measurement._policy_resources import bind_completed_resources, CALIBRATION_UNKNOWN, require_complete_streaming_extent
from measurement._streaming_profile import (
    ADAPTIVE_FAMILY, ADAPTIVE_FLAG, ADAPTIVE_KEY, CONTROLLED_C1, CONTROLLED_FLAG, OWNER_TIMING_FLAG, STOCK_TIMING,
    adaptive_argument, bind_streaming_refinement, streaming_accent_model, streaming_owner_timing, streaming_replay_timing,
    owner_timing_fields,
)

SUPPORTED_PROFILE = "streaming-r4.shared-peak96.36k4096h600.corrected-paced.v2"
SUPPORTED_RELEASE = "integer_ceil_source_packet_end_from_preparation_origin"
STREAMING_GEOMETRY = {"source_rate_hz": 48000, "target_rate_hz": 36000, "fft_size": 4096,
                   "hop_samples": 600, "feature_rate_hz": 60, "feature_count": 96,
                   "representation": "peak_amplitude", "center_convention": "periodic_hann_interval_center",
                   "end_convention": "exclusive"}


def _supported_scope(scope):
    if scope.get("profile_id") != SUPPORTED_PROFILE or scope.get("release_policy_id") != SUPPORTED_RELEASE:
        raise MeasurementError("Existing StreamingRhythm consumer supports only the fixed corrected-paced 48k-to-36k/N4096/H600 profile/release")
    if "geometry" in scope and scope["geometry"] != STREAMING_GEOMETRY:
        raise MeasurementError("Declared streaming geometry differs from the supported prepared profile")


def _streaming_binding(data, policy, scope):
    if data.get("schema") != "rhythm-streaming-pcm-evidence.v2":
        raise MeasurementError("Expected rhythm-streaming-pcm-evidence.v2")
    _supported_scope(scope)
    profile = data["profile"]
    bind_streaming_refinement(profile, policy)
    if ADAPTIVE_KEY in policy and (data.get("storage", {}).get("observer_enabled") is not True or
            streaming_replay_timing(data) != STOCK_TIMING):
        raise MeasurementError("Adaptive refinement requires actual corrected-paced heavy Streaming evidence")
    if ADAPTIVE_KEY in policy:
        require_complete_streaming_extent(data, require_frames=True)
    if profile.get("id") != SUPPORTED_PROFILE or profile.get("source_release_policy") != SUPPORTED_RELEASE:
        raise MeasurementError("Actual streaming profile/release differs from the selected scope")
    if any(profile.get(key) != value for key, value in STREAMING_GEOMETRY.items()):
        raise MeasurementError("Actual streaming geometry differs from the selected prepared profile")
    actual = {key: profile.get(key) for key in ("tempo_refinement", "budget_ops", "refinement_period_frames")}
    expected = {key: policy[key] for key in actual}
    if actual != expected or profile.get("policy_id") != policy["id"]:
        raise MeasurementError("Actual streaming policy identity/settings differ from the selected candidate")
    if data["identity"].get("source_sha256") != scope["input_sha256"]:
        raise MeasurementError("Actual streaming input differs from the selected scope")
    streaming_execution_context(data)


def _document(item, base):
    path = (base / item["path"]).resolve()
    if sha256(path) != item["sha256"]:
        raise MeasurementError("Candidate source document SHA256 mismatch")
    return read_json(path)


def _bind_run(data, item, policy, scope):
    schema = data.get("schema")
    if ADAPTIVE_KEY in policy and schema != "rhythm-streaming-pcm-evidence.v2":
        raise MeasurementError("Adaptive diagnostics require heavy Streaming run documents")
    unknown, violations = [], []
    if schema == "rhythm-measurements.v1":
        value = load_measurement(data)
        actual_input, profile_id = value.input_sha256, value.profile.get("id")
        actual_policy = (value.configuration or {}).get("streaming_policy")
        if actual_policy != policy:
            unknown.append("actual streaming_policy configuration is not recorded")
        if any(e.end_s != e.intended_end_s for e in value.extents):
            violations.append("incomplete processed extent")
        if value.run_id != item["run_id"]:
            raise MeasurementError("Measurement run ID mismatch")
    elif schema == "rhythm-streaming-pcm-evidence.v2":
        actual_input = data["identity"]["source_sha256"]
        profile = data["profile"]
        profile_id = profile["id"]
        _streaming_binding(data, policy, scope)
        if data["run"].get("complete") is not True:
            violations.append("streaming processing incomplete")
        if profile.get("source_release_policy") != scope["release_policy_id"]:
            raise MeasurementError("Streaming release policy mismatch")
    elif schema == "rhythm-streaming-pcm-capacity.v1":
        _supported_scope(scope)
        capacity_binding(data, policy, scope)
        actual_input, profile_id = data["identity"]["source_sha256"], data["identity"]["profile_id"]
        if data["run"].get("complete") is not True:
            violations.append("streaming processing incomplete")
    else:
        raise MeasurementError("Unsupported measured-run schema")
    if schema in ("rhythm-streaming-pcm-evidence.v2", "rhythm-streaming-pcm-capacity.v1") and None in streaming_execution_context(data):
        unknown.append("actual worker/packet execution context is not recorded")
    if actual_input != scope["input_sha256"] or profile_id != scope["profile_id"]:
        raise MeasurementError("Actual measured input/profile differs from the declared finite scope")
    return unknown, violations


def _legacy_metrics(data, requirements):
    result = {}
    for key, spec in requirements.items():
        if spec["group"] != "tempo" or spec["meaning"] != "strict_primary_tempo_accuracy" or spec["unit"] != "ratio":
            continue
        streams = [s for s in data["streams"] if s["family"] == spec.get("family") and s["variant"] == spec.get("variant")]
        if len(streams) != 1:
            continue
        value = streams[0].get("tempo", {}).get("strict_accuracy")
        if value is not None:
            result[key] = {"value": value, "unit": "ratio", "meaning": spec["meaning"],
                           "run_ids": [data["run_id"]], "reference_id": data["reference_identity"],
                           "evaluator_id": data["provenance"]["implementation_sha256"]["_metrics.py"]}
    return result


def _adaptive_source_origin(manifest, run_documents, actual_graphs, violations):
    count = 2 if manifest.get("completed_resources") is not None else 1
    if len(run_documents) != count or len(actual_graphs) != 1 or violations:
        raise MeasurementError("Adaptive diagnostics require complete bound producer and, only for completed cost, apply evidence")
    return run_documents[0][1]["timing_binding"]["monotonic_origin_ns"]


def _exclude_linked_midi_accent_observations(observations, requirements, references):
    midi_references = set()
    for item, document in references:
        provenance = document.get("provenance")
        semantics = provenance.get("reference_semantics") if isinstance(provenance, dict) else None
        if isinstance(semantics, dict) and semantics.get("onsets") == "midi_note_on":
            midi_references.add(item["sha256"])
    excluded = False
    reason = "A3 observation is linked to MIDI note-on groundtruth"
    for key, requirement in requirements.items():
        if requirement["group"] != "phenomenal_accents":
            continue
        observation = observations.get(key)
        if not isinstance(observation, dict) or observation.get("value") is None:
            continue
        reference_id = observation.get("reference_id")
        if isinstance(reference_id, str) and reference_id.lower() in midi_references:
            observations[key] = {**observation, "value": None, "reason": reason}
            excluded = True
    return [reason] if excluded else []


def load_candidate(path, protocol, emit_metrics=None):
    """Adapt actual source documents. Numeric full-J ports remain explicit.

    rhythm-policy-metrics.v1 is the finite assessment input port, not a new DSP
    pipeline. Its producer must independently evaluate all declared references,
    consumers, phases/PIDs and paired uncertainty; this loader cannot prove those
    scientific premises merely from metadata. Boolean manual PASS is unsupported.
    """
    manifest = read_json(path)
    if manifest.get("schema") != "rhythm-policy-candidate.v1":
        raise MeasurementError("Expected rhythm-policy-candidate.v1")
    adaptive = protocol.get("policy_family") == ADAPTIVE_FAMILY
    policy = validate_policy(manifest["policy"], adaptive=adaptive)
    if adaptive and policy != adaptive_diagnostic_policy(protocol):
        raise MeasurementError("Adaptive candidate differs from the sole pinned diagnostic policy")
    sources = manifest["documents"]
    documents = [({**item, "resolved_path": str((path.parent / item["path"]).resolve())},
                  _document(item, path.parent)) for item in sources]
    runs, unknown, violations, observations, graphs = {}, [], [], {}, set()
    run_documents, streaming_schemas = [], set()
    binaries, execution_contexts, replay_profiles = set(), set(), set()
    produced = None
    for item, data in documents:
        if not isinstance(data, dict) or data.get("schema") not in RUN_SCHEMAS:
            continue
        run_id = item["run_id"]
        if run_id in runs:
            raise MeasurementError("Duplicate measured run ID in candidate")
        missing, failed = _bind_run(data, item, policy, protocol["scope"])
        runs[run_id] = item["sha256"]
        run_documents.append((item, data))
        if data.get("schema") in ("rhythm-streaming-pcm-evidence.v2", "rhythm-streaming-pcm-capacity.v1"):
            graphs.add(data["identity"]["graph_sha256"])
            streaming_schemas.add(data["schema"])
            execution_contexts.add(streaming_execution_context(data))
            replay_profiles.add((streaming_accent_model(data), streaming_replay_timing(data), *streaming_owner_timing(data)))
            if data["identity"].get("binary_sha256"):
                binaries.add(data["identity"]["binary_sha256"])
        unknown += missing
        violations += failed
    requirements = {r["id"]: r for r in protocol["requirements"]}
    streaming_run_ids = {item["run_id"] for item, data in run_documents if data.get("schema") != "rhythm-measurements.v1"}
    for item, data in documents:
        if isinstance(data, list) or (isinstance(data, dict) and "nodes" in data and "processing_version" in data):
            continue
        schema = data.get("schema")
        if schema == "rhythm-evaluation.v2":
            run_id = data["run_id"]
            if streaming_run_ids and run_id not in streaming_run_ids:
                raise MeasurementError("Streaming candidate quality must come from the same actual measured run")
            if run_id not in runs or data["provenance"]["measurement_sha256"] != runs[run_id]:
                raise MeasurementError("Evaluation does not bind its actual measured run")
            if data.get("input_sha256") != protocol["scope"]["input_sha256"] or data["profile"]["id"] != protocol["scope"]["profile_id"]:
                raise MeasurementError("Evaluation input/profile mismatch")
            metrics = _legacy_metrics(data, requirements)
        elif schema == "rhythm-policy-metrics.v1":
            if emit_metrics is not None:
                raise MeasurementError("Automatic numerical production cannot accept caller-supplied policy metrics")
            if data.get("scope") != protocol["scope"] or data.get("policy") != policy:
                raise MeasurementError("Numerical full-policy assessment uses different settings/scope")
            bindings = data.get("measured_document_sha256")
            if bindings != runs:
                raise MeasurementError("Numerical assessment must bind all actual measured documents")
            metrics = data.get("metrics", {})
            unknown += data.get("binding_unknown", [])
        elif schema in RUN_SCHEMAS or schema == "rhythm-groundtruth.v1":
            continue
        else:
            raise MeasurementError("Unsupported candidate document schema")
        if set(metrics) & set(observations):
            raise MeasurementError("Duplicate numerical evidence for a requirement")
        observations.update(metrics)
    if len(streaming_schemas) > 1:
        raise MeasurementError("Capacity observer-off and heavy-observer runs cannot share one candidate assessment")
    if len(binaries) > 1:
        raise MeasurementError("Candidate streaming runs use different deployed binaries")
    if len(execution_contexts) > 1:
        raise MeasurementError("Candidate streaming runs use different or unproven worker/packet execution contexts")
    if len(replay_profiles) > 1:
        raise MeasurementError("Candidate streaming runs use different accent models or timing policies")
    accent_model, replay_timing, owner_declaration, owner_digest = next(iter(replay_profiles), (None,)*4)
    actual_graphs = {item["sha256"] for item, data in documents if isinstance(data, dict) and
                     "nodes" in data and "processing_version" in data}
    if actual_graphs and actual_graphs != graphs:
        raise MeasurementError("Source graph document differs from the actual measured streaming graph")
    if "rhythm-streaming-pcm-capacity.v1" in streaming_schemas and actual_graphs != graphs:
        raise MeasurementError("Capacity candidates require their actual fixed-profile graph document")
    for item, data in documents:
        if item["sha256"] in actual_graphs and streaming_schemas:
            validate_streaming_graph(data, policy, accent_model)
    adaptive_origin = _adaptive_source_origin(manifest, run_documents, actual_graphs, violations) if adaptive else None
    references = [(item, data) for item, data in documents if isinstance(data, dict) and data.get("schema") == "rhythm-groundtruth.v1"]
    unknown += _exclude_linked_midi_accent_observations(observations, requirements, references)
    if emit_metrics is None:
        validate_checkpoint_references(protocol, run_documents, references)
    completed = bind_completed_resources(manifest.get("completed_resources"), path.parent,
                                         protocol, policy, run_documents, sha256)
    if completed is not None:
        unknown.append(CALIBRATION_UNKNOWN)
    for requirement in protocol["requirements"]:
        value = observations.get(requirement["id"], {}).get("value")
        if not streaming_schemas or value is None or requirement["group"] not in ("cpu", "physical_ram"):
            continue
        if completed is None:
            unknown.append("streaming resource observation lacks source-bound completed resource evidence")
        elif requirement["group"] == "physical_ram":
            raise MeasurementError("Completed process working-set envelope is not an exact physical-RAM value")
        elif exact_count(value, "observed CPU") != exact_count(completed["cpu"]["value"], "completed CPU"):
            raise MeasurementError("Numerical CPU differs from its completed calibration invocation")
    if emit_metrics is not None:
        if not runs:
            raise MeasurementError("Automatic metrics require an actual measured run")
        if streaming_schemas and actual_graphs != graphs:
            raise MeasurementError("Automatic streaming metrics require the actual bound graph document")
        for _, data in run_documents:
            if data.get("schema") == "rhythm-measurements.v1":
                continue
            for field in ("source_sha256", "graph_sha256", "binary_sha256"):
                digest = data["identity"].get(field)
                if not isinstance(digest, str) or len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest):
                    raise MeasurementError("Automatic streaming metrics require actual input/graph/binary SHA256 bindings")
        raw_documents = [(item, data) for item, data in documents if isinstance(data, list)]
        produced = produce_metrics(protocol, policy, run_documents, observations, raw_documents, sha256, references, completed)
        observations = produced["metrics"]
        unknown += produced["binding_unknown"]
    if not runs:
        unknown.append("no actual measured run")
    if len(graphs) != 1:
        unknown.append("one actual streaming graph identity is not established")
    if accent_model == CONTROLLED_C1 and not actual_graphs:
        unknown.append("controlled accent routes lack the actual graph document")
    elif owner_declaration is not None and not actual_graphs:
        unknown.append("streaming owner timing lacks the actual graph document")
    if (accent_model == CONTROLLED_C1 or owner_declaration is not None) and replay_timing is None:
        unknown.append("streaming evidence lacks the supported replay clock binding")
    return {"schema": "rhythm-policy-evidence.v1", "policy": policy,
            "scope": deepcopy(protocol["scope"]), "run_ids": list(runs),
            "observations": observations, "binding_unknown": unknown,
            "graph_sha256": next(iter(graphs)) if len(graphs) == 1 else None,
            "streaming_artifact_schema": next(iter(streaming_schemas)) if len(streaming_schemas) == 1 else None,
            "streaming_workers": next(iter(execution_contexts))[0] if execution_contexts else None,
            "streaming_packet_samples": next(iter(execution_contexts))[1] if execution_contexts else None,
            "streaming_binary_sha256": next(iter(binaries)) if len(binaries) == 1 else None,
            "streaming_accent_source_model": accent_model,
            "streaming_replay_timing": replay_timing,
            "streaming_owner_timing_declaration": owner_declaration,
            "streaming_owner_timing_sha256": owner_digest,
            "streaming_replay_graph_bound": bool(actual_graphs),
            **({"adaptive_source_origin_ns": adaptive_origin} if adaptive else {}),
            "produced_metrics": produced,
            "execution_violations": violations}


def publish_result(args, result, evidence):
    """Publish only after whole input/execution validation; preserve existing files."""
    writes = []
    if args.emit_metrics is not None:
        writes += [(args.emit_metrics / f"candidate-{index:03d}.metrics.json", row["produced_metrics"])
                   for index, row in enumerate(evidence)]
    writes.append((args.out, result))
    validate_output_paths([path for path, _ in writes])
    for path, data in writes:
        path.parent.mkdir(parents=True, exist_ok=True)
        write_json(path, data)


def validate_output_paths(paths):
    resolved = [path.resolve() for path in paths]
    if len(set(resolved)) != len(resolved) or any(path.exists() for path in resolved):
        raise MeasurementError("Numerical/result outputs must be distinct fresh files")


def runner_command(selection, runner, input_path, output_path, diagnostic=False, packet_samples=4096):
    """Use the existing PCM runner/owner preparation, with no second DSP path."""
    family = selection.get("policy_family")
    adaptive = family == ADAPTIVE_FAMILY
    if family not in ("uniform_streaming.v1", ADAPTIVE_FAMILY):
        raise MeasurementError("Unsupported policy family for the streaming consumer")
    if adaptive and (not diagnostic or selection.get("selected_policy") is not None or
            selection.get("selected_graph_sha256") is not None or selection.get("assessment_status") != "Uncertified" or
            selection.get("streaming_artifact_schema") != "rhythm-streaming-pcm-evidence.v2"):
        raise MeasurementError("Adaptive refinement can execute only as the pinned heavy diagnostic")
    _supported_scope(selection["scope"])
    if diagnostic:
        policy = selection.get("diagnostic_policy")
        if policy is None:
            raise MeasurementError("Diagnostic execution needs an explicit diagnostic policy")
    else:
        policy = selection.get("selected_policy")
        if selection.get("assessment_status") != "Feasible" or policy is None:
            raise MeasurementError("No admissible selected policy; diagnostic fallback is never implicit")
        graph = selection.get("selected_graph_sha256")
        if not isinstance(graph, str) or len(graph) != 64 or any(c not in "0123456789abcdef" for c in graph):
            raise MeasurementError("Selected execution requires the actual assessed streaming graph identity")
    policy = validate_policy(policy, adaptive=adaptive)
    if selection.get("streaming_replay_timing") != STOCK_TIMING or selection.get("streaming_replay_graph_bound") is not True:
        raise MeasurementError("Execution requires a bound streaming graph and the supported replay timing policy")
    accent_model = selection.get("streaming_accent_source_model")
    if accent_model is not None and (accent_model != CONTROLLED_C1 or
            selection.get("streaming_artifact_schema") != "rhythm-streaming-pcm-evidence.v2"):
        raise MeasurementError("Execution accent model is outside the heavy replay profile")
    if sha256(input_path) != selection["scope"]["input_sha256"]:
        raise MeasurementError("Execution input differs from the declared finite assessment scope")
    if not selection.get("streaming_binary_sha256") or sha256(runner) != selection["streaming_binary_sha256"]:
        raise MeasurementError("Execution binary differs from the actual assessed streaming binary")
    if isinstance(packet_samples, bool) or not isinstance(packet_samples, int) or not 1 <= packet_samples <= 4096:
        raise MeasurementError("packet_samples must be 1..4096")
    context = streaming_execution_context({"identity": {"workers": selection.get("streaming_workers"),
                                                      "packet_samples": selection.get("streaming_packet_samples")}})
    if None in context:
        raise MeasurementError("Execution requires the actual assessed worker/packet context")
    if packet_samples != context[1]:
        raise MeasurementError("Execution packet size differs from the actual assessed workload")
    command = [str(runner), "--graph", "streaming-rhythm", "--streaming-timing", STOCK_TIMING,
            "--streaming-policy-id", policy["id"], "--streaming-tempo-refinement", policy["tempo_refinement"],
            "--streaming-budget-ops", str(policy["budget_ops"]),
            "--streaming-refinement-period-frames", str(policy["refinement_period_frames"]),
            "--input", str(input_path), "--out", str(output_path), "--packet-samples", str(packet_samples),
            "--dsp-workers", str(context[0])]
    if selection.get("streaming_artifact_schema") == "rhythm-streaming-pcm-capacity.v1":
        command.append("--streaming-capacity")
    if adaptive:
        command.extend((ADAPTIVE_FLAG, adaptive_argument(policy)))
    if accent_model == CONTROLLED_C1:
        command.append(CONTROLLED_FLAG)
    declaration, digest = (selection.get("streaming_owner_timing_declaration"), selection.get("streaming_owner_timing_sha256"))
    if declaration is not None or digest is not None:
        if selection.get("streaming_artifact_schema") != "rhythm-streaming-pcm-evidence.v2":
            raise MeasurementError("Streaming owner timing needs the heavy runner")
        owner_timing_fields(declaration, digest)
        command.extend((OWNER_TIMING_FLAG, declaration))
    return command


def _validate_comparison(evidence):
    if not any(row["streaming_accent_source_model"] == CONTROLLED_C1 or row["streaming_owner_timing_declaration"] is not None for row in evidence):
        return
    facets = ("streaming_accent_source_model", "streaming_replay_timing", "streaming_owner_timing_sha256", "streaming_artifact_schema",
              "streaming_workers", "streaming_packet_samples", "streaming_binary_sha256")
    contexts = {tuple(row[field] for field in facets) for row in evidence}
    if len(contexts) != 1:
        raise MeasurementError("Streaming comparison needs equivalent source, timing, observer and execution profiles")


def _verify_execution(result, actual, output, policy, packet):
    if result["streaming_artifact_schema"] == "rhythm-streaming-pcm-capacity.v1":
        capacity_binding(actual, policy, result["scope"])
    else:
        _streaming_binding(actual, policy, result["scope"])
    if streaming_execution_context(actual) != (result["streaming_workers"], packet):
        raise MeasurementError("Executed worker/packet context differs from the assessed source")
    if actual["run"].get("complete") is not True:
        raise MeasurementError("Selected streaming execution did not complete")
    if actual["identity"].get("binary_sha256") != result["streaming_binary_sha256"]:
        raise MeasurementError("Executed binary identity differs from the assessed source")
    graph = output / "graph.json"
    if (actual["identity"]["graph_sha256"] != result["execution_graph_sha256"] or
            sha256(graph) != result["execution_graph_sha256"]):
        raise MeasurementError("Executed graph differs from the assessed selected configuration")
    if (streaming_accent_model(actual) != result["streaming_accent_source_model"] or
            streaming_replay_timing(actual) != result["streaming_replay_timing"]):
        raise MeasurementError("Executed accent model or timing policy differs from the assessed source")
    if streaming_owner_timing(actual) != (result["streaming_owner_timing_declaration"], result["streaming_owner_timing_sha256"]):
        raise MeasurementError("Executed owner timing declaration differs from the assessed source")
    if (ADAPTIVE_KEY in policy and int(actual["timing_binding"]["monotonic_origin_ns"]) <=
            int(result["adaptive_source_origin_ns"])):
        raise MeasurementError("Executed adaptive apply requires a fresh later replay clock origin")


def _adaptive_result(protocol, evidence, diagnostic_id):
    policy = adaptive_diagnostic_policy(protocol)
    if (diagnostic_id is not None and diagnostic_id != policy["id"]) or len(evidence) != 1 or len(evidence[0]["run_ids"]) != 1:
        raise MeasurementError("Adaptive execution requires the sole pinned producer candidate")
    return {"schema": "rhythm-policy-selection.v1", "policy_family": ADAPTIVE_FAMILY,
            "assessment_status": "Uncertified", "scope": deepcopy(protocol["scope"]),
            "selected_policy": None, "selected_graph_sha256": None, "selection_basis": None,
            "winner_status": "Unknown", "tie_candidates": [], "assessments": [], "dominance_edges": [],
            "diagnostic_policy": policy, "adaptive_source_origin_ns": evidence[0]["adaptive_source_origin_ns"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--protocol", type=Path, required=True)
    parser.add_argument("--candidate", type=Path, action="append", default=[])
    parser.add_argument("--emit-metrics", type=Path, help="Emit actual source-derived rhythm-policy-metrics.v1 documents")
    parser.add_argument("--paired-cpu-intervals", type=Path)
    parser.add_argument("--diagnostic-policy-id")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--runner", type=Path)
    parser.add_argument("--input", type=Path)
    parser.add_argument("--run-out", type=Path)
    parser.add_argument("--packet-samples", type=int)
    parser.add_argument("--run-diagnostic", action="store_true")
    args = parser.parse_args()
    protocol = read_json(args.protocol)
    adaptive = protocol.get("policy_family") == ADAPTIVE_FAMILY
    if adaptive and (not args.run_diagnostic or args.runner is None or args.paired_cpu_intervals is not None or len(args.candidate) != 1):
        raise MeasurementError("Adaptive execution requires --run-diagnostic and one explicitly pinned candidate")
    evidence = [load_candidate(path, protocol, None if args.emit_metrics is None else
                args.emit_metrics / f"candidate-{index:03d}.metrics.json") for index, path in enumerate(args.candidate)]
    _validate_comparison(evidence)
    paired = [] if args.paired_cpu_intervals is None else read_json(args.paired_cpu_intervals)["intervals"]
    result = _adaptive_result(protocol, evidence, args.diagnostic_policy_id) if adaptive else select_policy(protocol, evidence, paired)
    if not adaptive and args.diagnostic_policy_id is not None:
        matches = [p for p in protocol["policies"] if p["id"] == args.diagnostic_policy_id]
        if len(matches) != 1:
            raise MeasurementError("Diagnostic policy ID is outside the frozen finite family")
        result["diagnostic_policy"] = validate_policy(matches[0])
    elif not adaptive and args.run_diagnostic:
        actual = {row["policy"]["id"] for row in evidence if row.get("streaming_artifact_schema") and
                  row.get("graph_sha256") and row["run_ids"] and not row["execution_violations"]}
        result["diagnostic_policy"] = next((validate_policy(policy) for policy in protocol["policies"]
                                             if policy["id"] in actual), None)
        if result["diagnostic_policy"] is None:
            raise MeasurementError("Automatic diagnostic execution requires an actual bound streaming candidate")
    execution_policy = result["diagnostic_policy"] if args.run_diagnostic else result["selected_policy"]
    if execution_policy is not None:
        bound = next((row for row in evidence if row["policy"]["id"] == execution_policy["id"]), None)
        if bound is not None:
            for key in ("streaming_artifact_schema", "streaming_workers", "streaming_packet_samples", "streaming_binary_sha256",
                        "streaming_accent_source_model", "streaming_replay_timing", "streaming_replay_graph_bound",
                        "streaming_owner_timing_declaration", "streaming_owner_timing_sha256"):
                result[key] = bound[key]
            result["execution_graph_sha256"] = bound["graph_sha256"]
    command = None
    output_paths = [args.out]
    if args.emit_metrics is not None:
        output_paths += [args.emit_metrics / f"candidate-{index:03d}.metrics.json" for index in range(len(evidence))]
    validate_output_paths(output_paths)
    if args.runner is not None:
        if args.input is None or args.run_out is None:
            raise MeasurementError("--runner requires --input and --run-out")
        _supported_scope(result["scope"])
        if not args.runner.is_file() or sha256(args.input) != result["scope"]["input_sha256"]:
            raise MeasurementError("Execution runner/input does not match the actual finite input scope")
        if not args.run_diagnostic and result["assessment_status"] != "Feasible":
            result["execution"] = {"runner_returncode": None, "binding_status": "refused_unadmissible"}
            publish_result(args, result, evidence)
            return 2
        packet = args.packet_samples if args.packet_samples is not None else result.get("streaming_packet_samples") or 4096
        command = runner_command(result, args.runner, args.input, args.run_out, args.run_diagnostic, packet)
    elif args.input is not None or args.run_out is not None or args.run_diagnostic:
        raise MeasurementError("Execution options require --runner")
    if command is None:
        publish_result(args, result, evidence)
        return 0
    done = subprocess.run(command, check=False)
    if done.returncode == 0:
        capacity = result.get("streaming_artifact_schema") == "rhythm-streaming-pcm-capacity.v1"
        actual = read_json(args.run_out / ("streaming-pcm-capacity.json" if capacity else "streaming-pcm-evidence.json"))
        policy = result["diagnostic_policy"] if args.run_diagnostic else result["selected_policy"]
        _verify_execution(result, actual, args.run_out, policy, packet)
        if adaptive:
            result["execution_argv"] = command
    result["execution"] = {"runner_returncode": done.returncode,
                           "binding_status": "verified" if done.returncode == 0 else "not_verified"}
    publish_result(args, result, evidence)
    return done.returncode


if __name__ == "__main__":
    raise SystemExit(main())
