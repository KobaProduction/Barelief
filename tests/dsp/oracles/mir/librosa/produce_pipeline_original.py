"""Create the independent source stage for the CQT→chord numerical fixture."""

import argparse
import importlib
from pathlib import Path
import sys

from registered_comparisons import OracleArchive, contained, digest, load_d_comparator, process_environment, read, ref, verify_pin


def options():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--worker", action="store_true")
    for key in ("oracle-root", "manifest", "output"):
        parser.add_argument("--"+key, type=Path, required=True)
    return parser.parse_args()


def run_expected_source(archive, case, output, comparator):
    upstream, downstream = case["stages"]
    original = archive.declared_file(upstream["original"])
    independent_input = read(original)["outputs"]["chroma"]
    source_chroma = comparator.parity.TensorRecord.from_json(independent_input).load(original.parent)
    authority = case["original"]["source_authority"]
    pin_path = verify_pin(archive, authority, downstream["source_pin"])
    sys.path.insert(0, str(pin_path.parent))
    module = importlib.import_module("libfmp.c5.c5s2_chord_rec_template")
    if not Path(module.__file__).resolve().is_relative_to(pin_path.parent):
        raise ValueError("libfmp test import did not resolve to pinned source checkout")
    settings = downstream["settings"]
    first, second = module.chord_recognition_template(
        source_chroma, norm_sim=settings["norm_sim"]["value"], nonchord=settings["nonchord"]["value"])
    from mir_originals.run_python_originals import record
    output.mkdir()
    values = {"chord_sim":record(output, "output-chord_sim", first),
              "chord_max":record(output, "output-chord_max", second)}
    comparator.parity.write_json(output/"capture.json", {
        "operation":downstream["kind"],"settings":downstream["settings"],"source_pin":downstream["source_pin"],
        "source_authority":authority,"source_module":ref(Path(module.__file__)),
        "upstream_chroma":independent_input,"outputs":values,
    })


def main():
    args = options()
    archive = OracleArchive(args.oracle_root)
    manifest = args.manifest.resolve(strict=True)
    case = read(manifest)["cases"][0]
    output = args.output.resolve()
    if output != (archive.root / case["original"]["path"]).resolve() or output.exists():
        raise ValueError("Use the declared fresh independent expected output directory")
    comparator = load_d_comparator(archive.root)
    if args.worker:
        run_expected_source(archive, case, output, comparator)
        return 0
    launcher = archive.declared_file(case["original"]["launcher"])
    output.parent.mkdir(parents=True, exist_ok=True)
    args_list = [str(launcher), "-B", str(Path(__file__).resolve()), "--worker",
                 "--oracle-root", str(archive.root), "--manifest", str(manifest), "--output", str(output)]
    execution = comparator.parity.execute_reference(args_list, output.parent, process_environment(), 120)
    if execution.returncode or execution.timed_out:
        comparator.parity.write_json(output.parent / "failed-source-execution.json", execution.to_json())
        return 1
    if list(execution.argv) != args_list or execution.binary_sha256 != digest(launcher):
        raise ValueError("Independent pipeline source runner did not execute the declared environment/argv")
    comparator.parity.write_json(output/"execution.json", {
        "execution":execution.to_json(),"expected_argv":args_list,"producer":ref(Path(__file__)),
        "manifest_sha256":digest(manifest),"capture":ref(contained(output, "capture.json")),
    })
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
