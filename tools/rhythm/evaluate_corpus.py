"""Evaluate versioned exports or import explicitly mapped existing CSV files."""
import argparse
from copy import deepcopy
import csv
import json
from pathlib import Path

from evaluate_replay import sha256
from measurement import (
    MeasurementError, MetricConfig, evaluate_measurement, load_measurement,
    load_reference, summarize_tracks,
)


def read_json(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def write_json(path: Path, data: dict) -> None:
    with path.open("x", encoding="utf-8", newline="\n") as stream:
        json.dump(data, stream, ensure_ascii=False, indent=2, allow_nan=False)
        stream.write("\n")


def _mapped_value(spec: dict, row: dict, index: int):
    if "column" in spec:
        value = row[spec["column"]]
    elif spec.get("row_index"):
        value = str(spec.get("prefix", "")) + str(index)
    else:
        value = spec["constant"]
    if "values" in spec:
        value = spec["values"][str(value)]
    cast = spec.get("type", "string")
    if value in (None, ""):
        return None
    if cast == "float":
        return float(value) * spec.get("scale", 1)
    if cast == "int":
        return int(value)
    if cast == "bool":
        if value not in (True, False, "0", "1"):
            raise MeasurementError("CSV boolean must be explicitly mapped to 0/1")
        return value in (True, "1")
    if cast == "string":
        return str(value)
    if cast == "json":
        return json.loads(value) if isinstance(value, str) else value
    raise MeasurementError(f"Unknown CSV mapping type {cast}")


def import_mapped_csv(mapping: dict, directory: Path) -> dict:
    """No inferred units, stream identity, confidence semantics, or event kind."""
    if mapping.get("schema") != "rhythm-csv-map.v1":
        raise MeasurementError("Expected rhythm-csv-map.v1")
    measurement = deepcopy(mapping["measurement"])
    streams = {(s["family"], s["variant"]): s for s in measurement["streams"]}
    frames = {(s["family"], s["variant"], f["epoch"], f["sequence"]): f
              for s in streams.values() for f in s["frames"]}
    sources = []
    for table in mapping["tables"]:
        relative = Path(table["path"])
        path = (directory / relative).resolve()
        if relative.is_absolute() or not path.is_relative_to(directory.resolve()):
            raise MeasurementError("CSV source path must remain inside input directory")
        sources.append({"path": relative.as_posix(), "sha256": sha256(path)})
        with path.open(newline="", encoding="utf-8-sig") as source:
            for index, raw in enumerate(csv.DictReader(source)):
                if any(raw.get(k) != v for k, v in table.get("where", {}).items()):
                    continue
                row = {name: _mapped_value(spec, raw, index) for name, spec in table["fields"].items()}
                kind = table["kind"]
                if kind == "timing":
                    if measurement.get("timings") is None:
                        measurement["timings"] = []
                    measurement["timings"].append(row)
                    continue
                identity = row.pop("family"), row.pop("variant")
                if identity not in streams:
                    raise MeasurementError(f"CSV mapped undeclared stream {identity}")
                key = (*identity, row["epoch"], row["sequence"])
                if kind == "frame":
                    if key in frames:
                        raise MeasurementError("CSV mapped duplicate observation")
                    if "confidence_value" in row:
                        value = row.pop("confidence_value")
                        meaning = row.pop("confidence_meaning")
                        row["confidence"] = None if value is None else {"value": value, "meaning": meaning}
                    streams[identity]["frames"].append(row)
                    frames[key] = row
                elif kind in ("onset", "beat"):
                    if key not in frames:
                        raise MeasurementError("CSV event must join an explicit observation epoch/sequence")
                    event = {k: row[k] for k in ("event_id", "t_event_s", "t_obs_s", "t_available_s") if k in row}
                    frames[key].setdefault(kind + "s", []).append(event)
                else:
                    raise MeasurementError(f"Unknown CSV table kind {kind}")
    for stream in streams.values():
        stream["frames"].sort(key=lambda f: (f["epoch"], f["sequence"]))
    measurement["csv_provenance"] = sources
    load_measurement(measurement)
    return measurement


def evaluate_files(measurements: list[Path], references: list[Path], config: MetricConfig) -> dict:
    truths = {}
    for path in references:
        reference = load_reference(read_json(path))
        if reference.track_id in truths:
            raise MeasurementError(f"Duplicate reference track {reference.track_id}")
        truths[reference.track_id] = reference, path
    reports = []
    for path in measurements:
        measurement = load_measurement(read_json(path))
        if measurement.track_id not in truths:
            raise MeasurementError(f"No separate reference for track {measurement.track_id}")
        reference, truth_path = truths[measurement.track_id]
        report = evaluate_measurement(measurement, reference, config)
        implementations = [Path(__file__), Path(__file__).with_name("evaluate_replay.py"),
                           *sorted(Path(__file__).with_name("measurement").glob("*.py"))]
        report["provenance"] = {"measurement_sha256": sha256(path), "groundtruth_sha256": sha256(truth_path),
                                "implementation_sha256": {p.name: sha256(p) for p in implementations}}
        reports.append(report)
    return {"schema": "rhythm-corpus-evaluation.v1", "reports": reports, "summary": summarize_tracks(reports)}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    evaluate = commands.add_parser("evaluate")
    evaluate.add_argument("--measurement", type=Path, action="append", required=True)
    evaluate.add_argument("--reference", type=Path, action="append", required=True)
    evaluate.add_argument("--event-tolerance-s", type=float, default=.070)
    tempo_tolerance = evaluate.add_mutually_exclusive_group()
    tempo_tolerance.add_argument("--tempo-tolerance-bpm", type=float,
                                 help="Absolute tempo tolerance in BPM (default: 2)")
    tempo_tolerance.add_argument("--bpm-relative-tolerance", type=float,
                                 help="Relative tempo tolerance for reproducing existing evaluations")
    evaluate.add_argument("--warmup-s", type=float, default=0)
    evaluate.add_argument("--lock-hold-s", type=float, default=1)
    evaluate.add_argument("--lock-max-gap-s", type=float, default=.1)
    evaluate.add_argument("--out", type=Path, required=True)
    convert = commands.add_parser("import-csv")
    convert.add_argument("--mapping", type=Path, required=True)
    convert.add_argument("--directory", type=Path, required=True)
    convert.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.command == "import-csv":
        result = import_mapped_csv(read_json(args.mapping), args.directory)
    else:
        result = evaluate_files(args.measurement, args.reference,
                                MetricConfig(event_tolerance_s=args.event_tolerance_s,
                                             bpm_relative_tolerance=args.bpm_relative_tolerance,
                                             warmup_s=args.warmup_s, lock_hold_s=args.lock_hold_s,
                                             lock_max_gap_s=args.lock_max_gap_s,
                                             tempo_tolerance_bpm=args.tempo_tolerance_bpm))
    write_json(args.out, result)


if __name__ == "__main__":
    main()
