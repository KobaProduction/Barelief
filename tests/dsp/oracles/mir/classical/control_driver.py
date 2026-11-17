"""Use the public CLI with pinned Aubio control and LibXtract state receipts."""
from collections import defaultdict
from functools import lru_cache
from pathlib import Path
import subprocess

import stage_cbor as shared
import stage_registered_driver as stage
import registered_comparisons as old


AUBIO = "mir-f-aubio-variant-parity-v2"
AUBIO_MANIFEST = "fce286b38be8108bbc8e0ae3efa378d788cf24ff037ec2bdaf6382773a5d4e3e"
RESULT_POLICY = {"mode":"continuous","absolute":2e-10,"relative":1e-8,"exact_nonzero":True}


@lru_cache(maxsize=None)
def aubio_archive(root):
    manifest = shared.checked(root,{"path":"manifest.json","sha256":AUBIO_MANIFEST})
    return {row["id"]:row for row in shared.read(manifest)["cases"]}


def aubio_source(context, case, codec):
    root=context.oracle_root/AUBIO
    row=aubio_archive(root)[case["id"]]
    request,expected=[shared.read(shared.checked(root,row[key])) for key in ("request","expected")]
    proof=shared.checked(root,row["original_proof"])
    shared.check(row["kind"]==request["kind"]==case["kind"] and request["id"]==expected["id"]==case["id"],
                 "Aubio control fixture identity")
    shared.check(case["original"]["sha256"]==shared.sha256(proof),"Aubio source proof reference differs")
    encoded,settings,actions=stage.encode(request,codec,shared)
    return encoded,settings,actions,request,expected


def xtract_source(context,case,codec):
    root=context.oracle_root
    source=shared.read(shared.checked(root,case["source_receipt"]))
    shared.check(source["source_pin"]==case["source_pin"],"LibXtract pin differs")
    row,=(r for r in source["cases"] if r["id"]==case["id"])
    shared.check({k:v for k,v in case.items() if k!="source_receipt"}==row,"LibXtract observed row differs")
    for name in ("dll","source_build","source_authority","producer"):
        shared.checked(root,source[name])
    request=shared.read(shared.checked(root,case["request"]))
    expected=shared.read(shared.checked(root,case["original"]))
    for record in (request,expected):
        record["calls"]=record.pop("actions")
    request["input_types"]={"data":"Float64Vector","argv":"Float64Vector"}
    request["output_types"]={"result":"Float64","status":"Int32"}
    request["settings"]={k:["bool" if type(v) is bool else "int32",v] for k,v in request["settings"].items()}
    expected["policies"]={"result":RESULT_POLICY,"status":{"mode":"exact"}}
    encoded,settings,actions=stage.encode(request,codec,shared)
    return encoded,settings,actions,request,expected


def metrics(case, request, expected, captured, codec):
    steps=codec.decode(captured.stdout)[5]
    errors=defaultdict(list)
    for actual,reference in zip(steps,expected["calls"],strict=True):
        observed=codec.all_outputs(actual)
        for field,value in reference["outputs"].items():
            errors[field].append(abs(float(observed[field][1])-value))
    return {name:{"passed":True,"mismatches":0,"finite_values":len(errors[name]),
                  "max_absolute_error":max(errors[name],default=0),"dtype":request["output_types"][name],
                  "policy":expected["policies"][name]} for name in case["expected_fields"]}


def compare(context, case):
    stock = case["kind"].startswith("mir.aubio.")
    binary=context.binary(case["observer"])
    codec=shared.codec(context.snapshot.parent/stage.CODEC)
    producer=aubio_source if stock else xtract_source
    encoded,settings,actions,request,expected=producer(context,case,codec)
    context.output.mkdir()
    data=context.output/"request.cbor"
    data.write_bytes(encoded)
    binary_sha=shared.sha256(binary)
    env=old.source.native_environment([binary.parent,old.runtime_directory()])
    argv=[str(binary),"--run",str(data)]
    try:
        captured=shared.execute(binary,binary_sha,env,data,argv)
    except subprocess.TimeoutExpired as error:
        captured=subprocess.CompletedProcess(argv,-1,error.stdout or b"",error.stderr or b"")
    stdout,stderr=context.output/"output.cbor",context.output/"stderr.log"
    stdout.write_bytes(captured.stdout)
    stderr.write_bytes(captured.stderr)
    evidence={"argv":argv,"binary_sha256":binary_sha,"original":case["original"],
              "request_sha256":shared.sha256(data),"returncode":captured.returncode,
              "result_sha256":shared.sha256(stdout),"stderr_sha256":shared.sha256(stderr)}
    context.write_json(context.output/"execution.json",evidence)
    try:
        shared.check(captured.returncode==0,"Native CLI controls failed")
        stage.compare(captured,request,expected,settings,actions,codec,shared)
        outputs=metrics(case,request,expected,captured,codec)
    except (ValueError,TypeError,KeyError,IndexError) as error:
        return {"status":"FAIL","outputs":{},"evidence":evidence,"reason":str(error)}
    return {"status":"PASS","outputs":outputs,"evidence":evidence}
