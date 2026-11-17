"""Capture new finite Essentia fixtures with the sealed upstream observer.

Use explicitly to create archival input/output records. Normal parity tests
read those records and run the current native observer only.
"""
from argparse import ArgumentParser
from pathlib import Path
import struct
import sys

FIXTURES = Path(__file__).with_name("new_fixtures.json")
BUILD = ("mir-retired-worktrees-2026-11-16/oracles/.agent-workspace/"
         "mir-original-builds/essentia-full-v1/")
BUILD_SHA = "83cf14cb0bf353f9494f83c3ab07172a3e737e017a2e8935e6bdb3aff9aaf0f9"
BINARY_SHA = "45b0ab6c76db12b3d6fa29cff2e124fabb5277fc2d710cc20be66b1ac5df0408"
PIN = "23ae7baddecfc3227ba23ad69fa11f73ac5293a4"


def array(path, fmt, values):
    path.write_bytes(struct.pack("<" + fmt * len(values), *values))
    return ref(path)


def ref(path):
    from reference_parity import digest
    return {"path": path.name, "sha256": digest(path)}


def input_port(root, name, item):
    kind, values = item["kind"], item["values"]
    file = root / ("input-" + name + ".bin")
    if kind == "matrix":
        offsets = [0]
        for row in values:
            offsets.append(offsets[-1] + len(row))
        entries = array(file, "f", [value for row in values for value in row])
        boundaries = array(file.with_suffix(".offsets"), "Q", offsets)
        record = {"kind": kind, "values": entries, "offsets": boundaries, "rows": len(values)}
        return record, ["--matrix", name, str(file), str(file.with_suffix(".offsets"))]
    if kind == "complexvector":
        contents, fmt = [part for value in values for part in value], "f"
    else:
        contents, fmt = values, {"vector": "f", "intvector": "i"}[kind]
    record = {"kind": kind, **array(file, fmt, contents), "shape": [len(values)]}
    return record, ["--" + kind, name, str(file)]


def parameters(root, settings):
    result, files = [], {}
    for name, (kind, value) in settings.items():
        if kind == "realvector":
            path = root / ("setting-" + name + ".bin")
            files[name] = array(path, "f", value)
            value = str(path)
        elif kind == "bool":
            value = str(value).lower()
        result.extend(["--parameter", name, kind, str(value)])
    return result, files


def output_records(prefix, expected):
    from reference_parity import Axis
    from mir_originals.typed_observer import seal_typed_outputs

    axes, rows = {}, {}
    for line in prefix.with_suffix(".typed_outputs").read_text(encoding="utf-8").splitlines():
        name, kind, _, *dimensions = line.split()
        if kind == "tensor":
            axes[name] = tuple(Axis("item_" + str(i), "source") for i in range(int(dimensions[0])))
        else:
            axes[name] = (Axis("value", "source"),)
            rows[name] = Axis("row", "index")
    if set(axes) != set(expected):
        raise ValueError("Original output fields do not match fixture")
    return seal_typed_outputs(prefix, axes, rows)


def source_defined(fixture):
    method = fixture.get("source_method", fixture["method"])
    if method in {"PitchYinProbabilistic", "PitchYinProbabilities"}:
        raise ValueError("Original pYIN stage with unsafe correlation/threshold index cannot execute")
    if method == "MultiPitchKlapuri" and fixture["inputs"]["signal"]["values"]:
        raise ValueError("Original Klapuri may reach unsafe DC conversion")
    return method


def field_policies(fixture):
    exact = {"FrameBuffer", "FrameCutter", "FrameCutter.native_noise", "Viterbi", "MultiPitchKlapuri"}
    if fixture["method"] in exact:
        tolerance = {"mode": "exact"}
    elif fixture["method"] == "Spectrum":
        tolerance = {"mode": "absolute_relative", "absolute": 2e-5, "relative": 2e-5,
                     "rationale": "Fixed finite short Float32 Fourier magnitude budget, set before native execution"}
    else:
        tolerance = {"mode": "absolute_relative", "absolute": 2e-6, "relative": 1e-5,
                     "rationale": "Existing non-FFT Float32 stage budget, set before native execution"}
    return {name: tolerance for name in fixture["outputs"]}


def capture(fixture, root, build, binary, environment):
    from reference_parity import digest, execute_reference
    from mir_originals._contracts import config_digest
    from run_audit import write_json

    source_method = source_defined(fixture)
    root.mkdir()
    prefix = root / "original"
    inputs, args = {}, []
    for name, item in fixture["inputs"].items():
        inputs[name], words = input_port(root, name, item)
        args.extend(words)
    settings = fixture["parameters"]
    options, setting_files = parameters(root, settings)
    argv = [str(binary), source_method, str(prefix), *args, *options]
    proof = {"manifest_path": str(build), "manifest_sha256": BUILD_SHA}
    request = {
        "format": "mir-f-full-source-case-v1", "name": fixture["name"], "library": "essentia", "revision": PIN,
        "method": source_method, "parameters": settings, "inputs": inputs, "input_args": args,
        "parameter_args": options, "parameter_files": setting_files, "sequence": None, "sequence_file": None, "expected_outputs": fixture["outputs"],
        "policies": field_policies(fixture), "runner": "registry",
        "source_proof": proof, "policy_before_native_residuals": True, "original_argv": argv,
        "settings_sha256": config_digest(settings), "fixture_source": ref(FIXTURES), "capture_program": ref(Path(__file__)),
    }
    request_file = root / "case.json"
    write_json(request_file, request)
    run = execute_reference(argv, root, environment, 20).to_json()
    write_json(root / "execution.json", run)
    success = run["returncode"] == 0 and run["timed_out"] is False and run["binary_sha256"] == BINARY_SHA
    result = {
        "format": "mir-f-full-original-capture-v1", "role": "original", "case_sha256": digest(request_file),
        "settings_sha256": request["settings_sha256"], "status": "available" if success else "failed",
        "execution": run, "source_proof": proof, "outputs": {}, "presence": None,
    }
    if success:
        result["outputs"]["compute"] = output_records(prefix, fixture["outputs"])
        result["presence"] = ref(prefix.with_suffix(".presence"))
    write_json(root / "original.json", result)
    return {"name": fixture["name"], "status": result["status"], "case": ref(request_file),
            "original": ref(root / "original.json")}


def main():
    parser = ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--oracle-root", required=True, type=Path)
    parser.add_argument("--runner-dir", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--case")
    args = parser.parse_args()
    sys.path.insert(0, str(args.runner_dir.resolve()))
    from run_audit import exact, import_tools, read_json, write_json

    oracle_root = args.oracle_root.resolve()
    import_tools(oracle_root)
    build = oracle_root / BUILD / "attested-build.json"
    binary = oracle_root / BUILD / "essentia-original.exe"
    exact(build, BUILD_SHA)
    exact(binary, BINARY_SHA)
    proof = read_json(build)
    if proof["revision"] != PIN or not proof["complete"] or proof["binary"]["sha256"] != BINARY_SHA:
        raise ValueError("Original proof is not the expected pinned build")
    authority = Path(proof["source_authority"]["path"])
    exact(authority, proof["source_authority"]["sha256"])
    source = read_json(authority)
    if source["revision"] != PIN or source["tree_sha1"] != proof["source_authority"]["tree_sha1"]:
        raise ValueError("Original upstream tree does not match pinned source attestation")
    for name, expected in proof["sources"].items():
        if source["files"][Path(name).as_posix()]["sha256"] != expected:
            raise ValueError("Object source absent from pinned upstream tree: " + name)
        exact(Path(proof["source_root"]) / name, expected)
    store = oracle_root / BUILD / "../../mir-original-artifacts/sha256"
    observer = proof["observer"]
    for expected in {observer["sha256"], *observer["headers"].values()}:
        exact(store.resolve() / expected, expected)
    compiler = Path(proof["compiler"]["path"])
    exact(compiler, proof["compiler"]["sha256"])
    from mir_originals.run_native_cases import native_environment
    environment = native_environment([compiler.parent])
    fixtures = [row for row in read_json(FIXTURES)["cases"] if args.case is None or row["name"] == args.case]
    if not fixtures:
        raise ValueError("Unknown defined-domain fixture")
    output = args.output.resolve()
    output.mkdir()
    results = [capture(row, output / row["name"], build, binary, environment) for row in fixtures]
    write_json(output / "summary.json", {"pin": PIN, "fixtures": ref(FIXTURES), "results": results})
    return int(any(row["status"] != "available" for row in results))


if __name__ == "__main__":
    raise SystemExit(main())
