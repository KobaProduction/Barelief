"""Compare public Registry ports with unchanged, pinned classical observations."""
from functools import cached_property
import os
from pathlib import Path
import subprocess

import numpy as np

import registered_comparisons as archived
import stage_cbor as shared
from mir_originals._classical_contracts import output_contract
from reference_parity import record_from_json
from reference_parity._compare import _compare_arrays


CODEC = "tests/platform/mir_reference_cli_tests.py"


class Case:
    def __init__(self, archive, case, transport):
        self.case = case
        self.raw_path = archive.reference(case["original"])
        summary = archive.reference(case["summary"])
        read = archived.delegate(archived.source.verify_original, {"Path": archive.path, "source_build": archive.original_build})
        self.raw, self.proof = read(self.raw_path, summary, case["source_pin"])
        self.transport = transport
        self.library = case["library"]
        self.reference = dict(child_outputs(self.library, self.raw))
        self.contracts = output_contract(self.library, self.raw)
        self.independent32=None
        self.window=None
        self.output_root=self.raw_path.parent

    def use_gist_window(self,context):
        reference=self.case.get("gist_window")
        if not reference:
            return
        path=shared.checked(context.oracle_root,reference)
        row=shared.read(path)
        build=shared.read(shared.checked(context.oracle_root,row["build"]))
        for name in ("base","pin","observer","binary","compile","link"):
            shared.checked(context.oracle_root,build[name])
        for item in build["upstream_objects"]+build["headers"]+list(row["outputs"].values()):
            shared.checked(context.oracle_root,item)
        call=shared.read(shared.checked(context.oracle_root,row["execution"]))
        operand=shared.checked(context.oracle_root,row["operand"])
        shared.check(call["returncode"]==0 and row["id"]==self.case["id"] and row["base"]["sha256"]==self.case["original"]["sha256"],
                     "Gist independent source fixture identity")
        expected=[str(shared.checked(context.oracle_root,build["binary"])),row["precision"],"1024","44100",
                  str(operand),str(path.parent/"original"),str(row["window"])]
        shared.check(call["argv"]==expected,"Gist independent source command")
        axes,rows=archived.source.axes_for("gist",self.raw)
        self.raw["outputs"]=archived.source.seal_typed_outputs(path.parent/"original",axes,rows)
        self.output_root=path.parent
        self.window=row["window"]
        self.proof={"input":self.proof,"independent_source":reference}

    def use_classifier32(self, context):
        reference=self.case.get("independent_classifier32")
        if not reference:
            return
        capture=shared.checked(context.oracle_root,reference)
        description=shared.read(capture)
        pin=archived.rubber_source_pin(context)
        execution=description["original_execution"]
        original_binary=description["original_binary"]
        shared.check(description["operand"]==self.case["original"] and description["pinned_source"]==pin,
                     "Classifier Float32 independent operands or pin")
        shared.check(execution["binary_sha256"]==original_binary["sha256"] and execution["returncode"]==0,
                     "Classifier Float32 original call")
        shared.check(shared.sha256(Path(execution["argv"][0]))==original_binary["sha256"],
                     "Classifier Float32 independent executable differs")
        source_args=archived.invocation.classical_command(
            "rubber_band",self.raw,self.raw_path,Path(execution["argv"][-1]).parent,Path(execution["argv"][0]))
        shared.check(source_args==execution["argv"],"Classifier Float32 independent command differs")
        self.independent32=(description["classification"],capture.parent)
        self.proof={"input":self.proof,"independent_source":reference}

    def input(self, name):
        return record_from_json(self.raw["inputs"][name]).load(self.raw_path.parent)

    def output(self, name, column):
        item,root=self.independent32 or (self.raw["outputs"][name],self.output_root)
        raw = record_from_json(item).load(root)
        if isinstance(raw, tuple):
            values, offsets = raw
            spans = np.diff(offsets)
            if not len(spans) or not np.all(spans == spans[0]):
                raise ValueError(f"{name}: fixed-width Registry view requires exactly equal original spans")
            raw = values.reshape(len(spans), int(spans[0]))
        if column is not None:
            return raw[:, column]
        return raw

    @cached_property
    def request(self):
        settings, rows = request_rows(self, self.raw["settings"])
        return self.transport.encode(["mir_reference_request", 1, self.case["kind"], settings, rows]), rows


def child_outputs(library, raw):
    if library == "aubio" and "frames" in raw["outputs"]:
        if raw["method"] == "aubio_pitch":
            return (("pitch", ("frames", 0)), ("confidence", ("confidence", None)))
        if raw["method"] == "aubio_notes":
            return tuple((name, ("frames", column)) for column,name in enumerate(("note_on","velocity","note_off")))
        raise ValueError("Aubio onset archive does not observe every public port")
    if library == "rubber_band":
        return (("classification", ("classification", None)),)
    return tuple(("magnitude" if name == "magnitudeSpectrum" else name, (name, None)) for name in raw["outputs"])


def pack(name, values, transport):
    dtype = {"float32": "float32", "float64": "float64"}[values.dtype.name]
    return [name, shared.wire_value(dtype.title() + "Vector", values.tolist(), transport)]


def f32_settings(**settings):
    return [[name, ["uint32", amount]] for name,amount in sorted(settings.items())]


def pcm_rows(case, n):
    samples = case.input("pcm").reshape(-1,n)
    return [[pack("pcm", row, case.transport)] for row in samples]


def spectral_rows(case):
    magnitude, phase=case.input("norm"),case.input("phas")
    return [[pack("magnitude", mag, case.transport), pack("phase", phas, case.transport)] for mag,phas in zip(magnitude,phase,strict=True)]


def request_rows(case, settings):
    if case.library == "aubio":
        n,hop,rate = settings["buf_size"],settings.get("hop_size",256),settings.get("samplerate",48000)
        ready = f32_settings(frame_size=n, hop_size=hop, sample_rate=rate)
        rows = pcm_rows(case,hop) if "pcm" in case.raw["inputs"] else spectral_rows(case)
    elif case.library == "gist":
        ready = [[key,["int32",value]] for key,value in (("frame_size",settings["N"]),("sample_rate",settings["sample_rate"]))]
        if case.window is not None:
            ready.append(["window_type",["int32",case.window]])
        rows = pcm_rows(case,settings["N"])
    elif case.library == "libxtract":
        args = case.input("argv") if "argv" in case.raw["inputs"] else np.empty(0, dtype=np.float64)
        ready = [["initialize_wavelet",["bool",True]],["spectrum_size",["int32",1024]]]
        return ready, [["batch_complete",[pack("data",case.input("data"),case.transport),pack("argv",args,case.transport)],None]]
    else:
        return rubber_rows(case,settings)
    return ready, [["continue", row, None] for row in rows] + [["end_of_stream",[],None]]


def rubber_rows(case, settings):
    n=settings["N"]//2+1
    names={"bin_count":n,"horizontal_filter_length":settings["horizontalFilterLength"],
           "horizontal_filter_lag":settings["horizontalFilterLag"],"vertical_filter_length":settings["verticalFilterLength"]}
    ready=[[name,["int32",value]] for name,value in names.items()]
    ready.extend([["harmonic_threshold",["float64",float(settings["harmonicThreshold"])]],
                  ["percussive_threshold",["float64",float(settings["percussiveThreshold"])]]])
    data=case.input("magnitudes")
    if case.independent32:
        data=data.astype(np.float32)
    rows=[["continue",[pack("magnitude", row,case.transport)],None] for row in data.reshape(-1,n)]
    return sorted(ready), rows + [["reset"], rows[0], ["end_of_stream",[],None]]


def compare_fields(case, steps, field, source, column):
    original = np.asarray(case.output(source,column))
    rule = case.contracts[source]
    policy = rule.tolerance if column is None or rule.role != "per_column" else rule.columns[column].tolerance
    values = [case.transport.all_outputs(step)[field] for step in steps]
    dtype = {"float32":"float32", "float64":"float64","int32":"int32"}[original.dtype.name]
    lane = original.ndim>(0 if case.library=="libxtract" else 1)
    tag = dtype + ("_vector" if lane else "")
    if any(value[0] != tag for value in values):
        raise ValueError(f"{field}: output dtype/shape tag differs")
    actual = np.asarray([value[1] for value in values],dtype=original.dtype)
    if case.library=="libxtract":
        actual=actual[0]
    if actual.shape != original.shape:
        raise ValueError(f"{field}: actual shape {actual.shape} differs from {original.shape}")
    result = _compare_arrays(actual,original,policy).to_json()
    kind = case.case["kind"]
    if field in {"pitch","note_on","note_off"} or field == "result" and kind.endswith(("_f0",".f0",".hps")):
        result["exact_zero_mask"] = bool(np.array_equal(actual==0,original==0))
        result["passed"] = result["passed"] and result["exact_zero_mask"]
    if field == "result" and kind.endswith((".peak_spectrum",".harmonic_spectrum")):
        onset = len(original)//2
        result["exact_nonzero_frequencies"] = bool(np.array_equal(actual[onset:]!=0,original[onset:]!=0))
        result["passed"] = result["passed"] and result["exact_nonzero_frequencies"]
    result["dtype"] = tag
    result["shape"] = list(actual.shape)
    return result


def compare_response(case, raw):
    desc, schema, settings, steps, status=case.transport.decode(raw)[2:]
    _, actions=case.request
    shared.check(desc[0]==schema[0]==case.case["kind"] and len(steps)==len(actions),"Typed Registry lifecycle")
    shared.check(status==[actions[-1][0],"ok","",""],"Typed Registry terminal status")
    shared.check(all(step[1]==[action[0],"ok","",""] for step,action in zip(steps,actions,strict=True)),
                 "Typed Registry step status")
    shared.check(all(not step[3] for step,action in zip(steps,actions,strict=True)
                     if action[0] not in ("continue","batch_complete")), "Unexpected lifecycle output")
    data=[step for step,action in zip(steps,actions,strict=True) if action[0] in ("continue","batch_complete")]
    shared.check(all(set(case.transport.all_outputs(step))==set(case.reference) for step in data),"Public output names differ")
    shared.check(set(case.reference) == set(case.case["expected_fields"]), "Manifest scopes different public fields")
    return {field:compare_fields(case,data,field,*reference) for field,reference in case.reference.items()}


def run(context, case, binary, environment):
    request=context.output/"request.cbor"
    context.output.mkdir()
    request.write_bytes(case.request[0])
    argv=[str(binary),"--run",str(request)]
    binary_sha=shared.sha256(binary)
    try:
        execution=shared.execute(binary,binary_sha,environment,request,argv)
    except subprocess.TimeoutExpired as error:
        execution=subprocess.CompletedProcess(argv,-1,error.stdout or b"",error.stderr or b"")
    result,stderr=context.output/"result.cbor",context.output/"stderr.log"
    result.write_bytes(execution.stdout)
    stderr.write_bytes(execution.stderr)
    evidence={"argv":argv,"binary_sha256":binary_sha,"request_sha256":shared.sha256(request),
              "result_sha256":shared.sha256(result),"stderr_sha256":shared.sha256(stderr),
              "returncode":execution.returncode,"original":case.proof}
    context.write_json(context.output/"execution.json",evidence)
    if execution.returncode:
        return {"status":"FAIL","outputs":{},"evidence":evidence}
    try:
        comparison=compare_response(case,execution.stdout)
    except (IndexError,KeyError,TypeError,ValueError) as error:
        return {"status":"FAIL","outputs":{},"evidence":evidence,"reason":str(error)}
    status="PASS" if all(row["passed"] for row in comparison.values()) else "FAIL"
    return {"status":status,"outputs":comparison,"evidence":evidence}


def compare(context, row):
    archive=archived.Archive(context.oracle_root)
    binary=context.binary(row["observer"])
    codec=shared.codec(context.snapshot.parent/CODEC)
    environment=archived.source.native_environment([binary.parent,Path(os.environ["MIR_EQUIVALENCE_RUNTIME_BIN"])])
    source=Case(archive,row,codec)
    source.use_classifier32(context)
    source.use_gist_window(context)
    return run(context,source,binary,environment)
