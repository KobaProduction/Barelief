"""Read-only inventory and evaluator-only groundtruth normalization.

Root bindings are local command arguments; manifests contain only aliases and
relative paths. This command never downloads, tunes, launches, or feeds an analyzer.
"""
import argparse
import csv
import json
import math
from pathlib import Path
import struct

from evaluate_replay import midi_reference, sha256
from evaluate_corpus import read_json, write_json
from gmd_clock_reference import ClockReferenceUnavailable, read_clock_reference
from measurement import MeasurementError, load_reference


SOURCES = {
    "gmd": "https://magenta.tensorflow.org/datasets/groove",
    "musicnet": "https://zenodo.org/records/5120004",
    "artbeat": "https://audiolabs-erlangen.de/resources/MIR/2024-ARTBeaT",
    "giantsteps": "https://github.com/GiantSteps/giantsteps-tempo-dataset",
}
LICENSES = {"gmd": "CC BY 4.0; Google LLC; Gillick et al., ICML 2019",
            "musicnet": "Per-recording Creative Commons/Public Domain; see official recording metadata",
            "artbeat": "CC BY 4.0; Rico Rosenbusch, 2024",
            "giantsteps": "Annotation repository and Beatport previews have separate rights; consult source"}


def resolve_asset(roots: dict[str, Path], asset: dict) -> Path:
    root = roots[asset["root_id"]].resolve()
    relative = Path(asset["path"])
    result = (root / relative).resolve()
    if relative.is_absolute() or not result.is_relative_to(root):
        raise MeasurementError(f"Unsafe asset path for root {asset['root_id']}")
    return result


def _asset(path: Path, root_id: str, root: Path) -> dict:
    path, root = path.resolve(), root.resolve()
    if not path.is_relative_to(root):
        raise MeasurementError("Corpus asset escapes configured root")
    return {"root_id": root_id, "path": path.relative_to(root).as_posix(),
            "bytes": path.stat().st_size, "sha256": sha256(path)}


def _audio_info(path: Path) -> dict:
    # Header inspection only, including MusicNet's IEEE-float WAV (wave rejects it).
    with path.open("rb") as source:
        header = source.read(12)
        if len(header) != 12 or header[:4] != b"RIFF" or header[8:] != b"WAVE":
            return {"status": "unavailable", "reason": "Container metadata needs an external decoder; not inferred"}
        physical = path.stat().st_size
        if struct.unpack_from("<I", header, 4)[0]+8 != physical:
            raise MeasurementError("WAV RIFF length differs from physical EOF")
        fmt, data_bytes = None, None
        while source.tell() < physical:
            chunk = source.read(8)
            if len(chunk) != 8:
                raise MeasurementError("Truncated WAV chunk header")
            size = struct.unpack_from("<I", chunk, 4)[0]
            end = source.tell()+size+(size & 1)
            if end > physical:
                raise MeasurementError("WAV chunk exceeds physical EOF")
            if chunk[:4] == b"fmt ":
                if fmt is not None or size < 16:
                    raise MeasurementError("Duplicate/short WAV fmt chunk")
                fmt = struct.unpack("<HHIIHH", source.read(16))
            elif chunk[:4] == b"data":
                if data_bytes is not None:
                    raise MeasurementError("Duplicate WAV data chunk")
                data_bytes = size
            source.seek(end)
        if fmt is None or data_bytes is None:
            raise MeasurementError("WAV lacks fmt/data")
        encoding, channels, rate, byte_rate, alignment, bits = fmt
        if encoding not in (1, 3):
            return {"status": "unavailable", "reason": "Unsupported WAV encoding; external decoder required"}
        if (not channels or not rate or not alignment or alignment != channels*((bits+7)//8)
                or byte_rate != alignment*rate or data_bytes % alignment):
            raise MeasurementError("Invalid WAV sample geometry")
        samples = data_bytes//alignment
        return {"status": "available", "sample_rate_hz": rate, "channels": channels,
                "samples": samples, "duration_s": samples/rate, "encoding": encoding, "bits_per_sample": bits}


def _protocol_roles(config: dict, roots: dict[str, Path]) -> tuple[dict, set, list]:
    roles, reserved, provenance = {}, set(), []
    for ref in config.get("protocols", []):
        path = resolve_asset(roots, ref)
        protocol = read_json(path)
        provenance.append(_asset(path, ref["root_id"], roots[ref["root_id"]]))
        reserved.update(protocol.get("reserved_performers", []))
        selected = set(protocol.get("initial_development_ids", []))
        for role, rows in protocol.get("roles", {}).items():
            for row in rows:
                if role == "development" and row["id"] in selected:
                    value = "development"
                elif role == "regression_already_observed":
                    value = "regression_observed"
                elif "holdout" in role or "reserved" in role:
                    value = "holdout"
                elif role == "development":
                    continue  # frozen candidate pool is not a tuning license
                else:
                    value = "quarantine"
                old = roles.get(row["id"])
                if old is not None and old != value:
                    raise MeasurementError(f"Conflicting frozen roles for GMD {row['id']}")
                roles[row["id"]] = value
    return roles, reserved, provenance


def _gmd(dataset: dict, base: Path, root: Path, roles: dict, reserved: set, clock_policy: dict | None) -> list[dict]:
    metadata = base / dataset.get("info_path", "info.csv")
    if not metadata.is_file():
        raise MeasurementError(f"GMD info.csv absent at configured dataset {dataset['root_id']}")
    assets, root_id = [], dataset["root_id"]
    with metadata.open(newline="", encoding="utf-8-sig") as stream:
        for row in csv.DictReader(stream):
            audio_candidates = [metadata.parent / row["audio_filename"], metadata.parent / "groove" / row["audio_filename"]]
            audio = next((p for p in audio_candidates if p.is_file()), None)
            if audio is None:
                continue  # full official info.csv is not proof of local payload
            midi = audio.parent / Path(row["midi_filename"]).name
            split, role = row["split"], roles.get(row["id"], "quarantine")
            if role == "development" and (split != "train" or row["drummer"] in reserved):
                raise MeasurementError(f"Development crosses test/reserved boundary: GMD {row['id']}")
            assets.append({"track_id": "gmd:"+row["id"], "source_identity": "gmd:"+row["id"],
                           "adapter": "gmd", "dataset_split": split, "use": role,
                           "audio": _asset(audio, root_id, root), "audio_info": _audio_info(audio),
                           "labels": _asset(midi, root_id, root) if midi.is_file() else None,
                           "metadata": row, "metadata_asset": _asset(metadata, root_id, root),
                           "beat_reference": dataset.get("beat_reference", clock_policy),
                           "groundtruth_semantics": "MIDI note-on attacks and MIDI clock; no independent beat/downbeat annotation"})
    return assets


def _musicnet(dataset: dict, base: Path, root: Path) -> list[dict]:
    assets, root_id = [], dataset["root_id"]
    for split, use in (("train", "development"), ("test", "test")):
        for audio in sorted((base / (split+"_data")).glob("*.wav")):
            labels = base / (split+"_labels") / (audio.stem+".csv")
            assets.append({"track_id": "musicnet:"+audio.stem, "source_identity": "musicnet:"+audio.stem,
                           "adapter": "musicnet", "dataset_split": split, "use": use,
                           "audio": _asset(audio, root_id, root), "audio_info": _audio_info(audio),
                           "labels": _asset(labels, root_id, root) if labels.is_file() else None,
                           "metadata": {"id": audio.stem, "label_sample_rate_hz": 44100},
                           "groundtruth_semantics": "score-aligned note onsets, stress only; not full perceived beat groundtruth"})
    return assets


def _artbeat(dataset: dict, base: Path, root: Path) -> list[dict]:
    index = {}
    index_path = base / dataset.get("reference_index", "references.csv")
    if index_path.is_file():
        with index_path.open(newline="", encoding="utf-8-sig") as stream:
            for row in csv.DictReader(stream):
                if row["audio_filename"] in index:
                    raise MeasurementError("Duplicate ARTBeaT reference index audio")
                if row["kind"] != "groundtruth_json" or not row["provenance"].strip():
                    raise MeasurementError("ARTBeaT index requires explicit groundtruth_json and provenance")
                index[row["audio_filename"]] = row
    assets = []
    for audio in sorted(base.rglob("*_ARTBeaT_*.wav")):
        relative = audio.relative_to(base).as_posix()
        row = index.get(relative)
        label = resolve_asset({"dataset": base}, {"root_id": "dataset", "path": row["path"]}) if row else None
        if label and not label.is_file():
            raise MeasurementError("ARTBeaT explicitly indexed annotation is absent")
        assets.append({"track_id": "artbeat:"+audio.stem.split("_")[0],
                       "source_identity": "artbeat:"+audio.stem.split("_")[0], "adapter": "artbeat",
                       "dataset_split": "unspecified", "use": dataset.get("use", "quarantine"),
                       "audio": _asset(audio, dataset["root_id"], root), "audio_info": _audio_info(audio),
                       "labels": _asset(label, dataset["root_id"], root) if label else None,
                       "metadata": {"annotation_provenance": row["provenance"] if row else None},
                       "groundtruth_semantics": "Explicit reviewed reference only; website PLP outputs/user KDE are not inferred groundtruth"})
    return assets


def _giantsteps(dataset: dict, base: Path, root: Path) -> list[dict]:
    version = dataset.get("annotation_version", "annotations_v2")
    if version not in ("annotations", "annotations_v2"):
        raise MeasurementError("GiantSteps annotation version must be explicit v1/v2 directory")
    assets = []
    for audio in sorted((base / dataset.get("audio_path", "audio")).glob("*")):
        if audio.suffix.lower() not in (".mp3", ".wav", ".flac"):
            continue
        label = base / version / "tempo" / (audio.stem+".bpm")
        assets.append({"track_id": "giantsteps:"+audio.stem, "source_identity": "giantsteps:"+audio.stem,
                       "adapter": "giantsteps", "dataset_split": "unspecified", "use": dataset.get("use", "quarantine"),
                       "audio": _asset(audio, dataset["root_id"], root), "audio_info": _audio_info(audio),
                       "labels": _asset(label, dataset["root_id"], root) if label.is_file() else None,
                       "metadata": {"annotation_version": version},
                       "groundtruth_semantics": "global tempo annotation only; v2 zero means no tempo, no beat/onset labels"})
    return assets


def _deduplicate(entries: list[dict]) -> list[dict]:
    """Union both source identities and byte hashes before assigning a use role."""
    groups, source_group, hash_group = [], {}, {}
    for entry in entries:
        identity, digest = entry["source_identity"], entry["audio"]["sha256"]
        candidates = {i for i in (source_group.get(identity), hash_group.get(digest)) if i is not None}
        if not candidates:
            selected = len(groups)
            groups.append([])
        else:
            selected = min(candidates)
            for other in candidates - {selected}:
                groups[selected].extend(groups[other])
                groups[other] = []
                source_group = {k: selected if v == other else v for k, v in source_group.items()}
                hash_group = {k: selected if v == other else v for k, v in hash_group.items()}
        for old in groups[selected]:
            old_semantics = old["adapter"], old["groundtruth_semantics"], old.get("beat_reference")
            new_semantics = entry["adapter"], entry["groundtruth_semantics"], entry.get("beat_reference")
            if old_semantics != new_semantics:
                raise MeasurementError(f"Duplicate audio has incompatible reference semantics: {old['source_identity']} / {identity}")
            if old["source_identity"] == identity and old["audio"]["sha256"] != digest:
                raise MeasurementError(f"Source identity has differing audio payloads: {identity}")
            if old.get("labels") and entry.get("labels"):
                if old["labels"]["sha256"] != entry["labels"]["sha256"]:
                    raise MeasurementError(f"Duplicate audio has conflicting reference payloads: {identity}")
        groups[selected].append(entry)
        source_group[identity] = hash_group[digest] = selected
    tracks = []
    for group in groups:
        if not group:
            continue
        primary = dict(next((entry for entry in group if entry.get("labels")), group[0]))
        roles = {e["use"] for e in group}
        primary["use"] = next(iter(roles)) if len(roles) == 1 else "quarantine"
        primary["use_conflict"] = sorted(roles) if len(roles) > 1 else None
        primary["aliases"] = [{"source_identity": e["source_identity"], "dataset_split": e["dataset_split"],
                               "use": e["use"], "audio": e["audio"], "labels": e["labels"],
                               "adapter": e["adapter"], "groundtruth_semantics": e["groundtruth_semantics"],
                               "beat_reference": e.get("beat_reference")} for e in group]
        tracks.append(primary)
    return sorted(tracks, key=lambda t: t["track_id"])


def build_manifest(config: dict, roots: dict[str, Path]) -> dict:
    if config.get("schema") != "rhythm-corpus-config.v1":
        raise MeasurementError("Expected rhythm-corpus-config.v1")
    roles, reserved, protocols = _protocol_roles(config, roots)
    entries, datasets = [], []
    for dataset in config["datasets"]:
        root = roots[dataset["root_id"]].resolve()
        base = resolve_asset(roots, {"root_id": dataset["root_id"], "path": dataset.get("path", ".")})
        adapter = dataset["adapter"]
        if not base.is_dir():
            datasets.append({**dataset, "status": "unavailable", "reason": "configured directory absent"})
            continue
        if adapter == "gmd":
            found = _gmd(dataset, base, root, roles, reserved, config.get("gmd_clock_reference"))
        elif adapter == "musicnet":
            found = _musicnet(dataset, base, root)
        elif adapter == "artbeat":
            found = _artbeat(dataset, base, root)
        elif adapter == "giantsteps":
            found = _giantsteps(dataset, base, root)
        else:
            raise MeasurementError(f"Unknown corpus adapter {adapter}")
        entries.extend(found)
        origin = [_asset(p, dataset["root_id"], root) for p in sorted(base.glob("*.json"))]
        datasets.append({**dataset, "status": "available", "available_audio": len(found),
                         "available_labels": sum(e["labels"] is not None for e in found),
                         "source": SOURCES[adapter], "license": LICENSES[adapter], "origin_manifests": origin})
    tracks = _deduplicate(entries)
    return {"schema": "rhythm-corpus-manifest.v1", "datasets": datasets, "protocols": protocols,
            "tracks": tracks, "counts": {"physical_audio_entries": len(entries), "unique_tracks": len(tracks),
                                           "by_use": {role: sum(t["use"] == role for t in tracks)
                                                      for role in sorted({t["use"] for t in tracks})}},
            "deduplication": "source identity and audio SHA256; conflicting uses quarantine whole component",
            "hash_semantics": "local member SHA256 only; no whole upstream archive verification inferred"}


def normalize_groundtruth(track: dict, roots: dict[str, Path], duration_s: float | None = None) -> dict:
    info = track["audio_info"]
    duration = duration_s if duration_s is not None else info.get("duration_s")
    if duration is None or not math.isfinite(duration) or duration <= 0:
        raise MeasurementError("Positive decoded audio duration required for reference normalization")
    audio = resolve_asset(roots, track["audio"])
    if sha256(audio) != track["audio"]["sha256"]:
        raise MeasurementError("Corpus audio hash changed since inventory")
    actual_info = _audio_info(audio)
    if actual_info.get("status") == "available":
        if info != actual_info:
            raise MeasurementError("Corpus audio header geometry differs from inventory")
        if abs(duration-actual_info["duration_s"]) > 1e-9:
            raise MeasurementError("Explicit duration differs from verified WAV EOF")
    labels = track.get("labels")
    path = resolve_asset(roots, labels) if labels else None
    if path is not None and sha256(path) != labels["sha256"]:
        raise MeasurementError("Corpus annotation hash changed since inventory")
    epoch = {"epoch": 0, "start_s": 0, "end_s": duration, "onsets_s": None, "beats_s": None, "tempo": None}
    provenance = {"semantics": track["groundtruth_semantics"], "source": SOURCES[track["adapter"]],
                  "audio_sha256": track["audio"]["sha256"], "labels_sha256": labels["sha256"] if labels else None,
                  "dataset_split": track["dataset_split"], "use": track["use"], "unavailable": []}
    provenance["duration_basis"] = "verified_wav_header" if actual_info.get("status") == "available" else "explicit_decoded_duration"
    if path is not None and track["adapter"] == "musicnet":
        starts = set()
        with path.open(newline="", encoding="utf-8-sig") as stream:
            for row in csv.DictReader(stream):
                start, end = int(row["start_time"]), int(row["end_time"])
                if start < 0 or end < start:
                    raise MeasurementError("MusicNet sample interval is invalid")
                starts.add(start/44100)
        epoch["onsets_s"] = sorted(t for t in starts if t <= duration)
        provenance["label_sample_rate_hz"] = 44100
        provenance["note_beat_fields_used"] = False
    elif path is not None and track["adapter"] == "gmd":
        try:
            notes, _, tempi = midi_reference(path)
            epoch["onsets_s"] = sorted({n["time"] for n in notes if 0 <= n["time"] <= duration})
            epoch["tempo"] = [{"start_s": t["time"], "end_s": min(duration, tempi[i+1]["time"] if i+1 < len(tempi) else duration),
                               "bpm": t["bpm"]} for i, t in enumerate(tempi) if t["time"] < duration]
            if epoch["tempo"] and epoch["tempo"][0]["start_s"] > 0:
                epoch["tempo"].insert(0, {"start_s": 0, "end_s": epoch["tempo"][0]["start_s"], "bpm": 120})
            policy = track.get("beat_reference")
            if policy is not None:
                try:
                    clock = read_clock_reference(path, duration, policy, track["metadata"])
                    epoch["beats_s"], epoch["tempo"] = clock.beats_s, clock.tempo
                    epoch["beats_extent_s"] = [clock.start_s, clock.end_s]
                    offset = clock.provenance["policy"]["midi_tick0_audio_s"]
                    epoch["onsets_s"] = sorted({n["time"]+offset for n in notes if 0 <= n["time"]+offset <= duration})
                    provenance["beat_reference"] = clock.provenance
                    provenance["semantics"] = "MIDI note-on attacks and explicitly declared MIDI clock/click grid; not perceptual beat annotations"
                    provenance["reference_semantics"] = {"onsets": "midi_note_on", "beats": "gmd_midi_clock_grid.v1",
                                                          "beat_unit": clock.provenance["beat_unit"],
                                                          "tempo_unit": clock.provenance["tempo_unit"]}
                except ClockReferenceUnavailable as error:
                    provenance["unavailable"].append(str(error))
                    provenance["beat_reference"] = {"status": "unavailable", "policy": policy, "reason": str(error)}
            else:
                provenance["unavailable"].append("No explicit GMD clock-grid phase/alignment/unit policy supplied")
        except ModuleNotFoundError:
            provenance["unavailable"].append("MIDI normalization requires optional mido environment")
    elif path is not None and track["adapter"] == "giantsteps":
        bpm = float(path.read_text().strip())
        if not math.isfinite(bpm):
            raise MeasurementError("GiantSteps BPM must be finite nonnegative")
        if bpm > 0:
            epoch["tempo"] = [{"start_s": 0, "end_s": duration, "bpm": bpm}]
        elif bpm != 0:
            raise MeasurementError("GiantSteps BPM must be finite nonnegative")
        else:
            provenance["unavailable"].append("GiantSteps zero denotes absent tempo")
    elif path is not None and track["adapter"] == "artbeat":
        result = read_json(path)
        reference = load_reference(result)
        if reference.track_id != track["track_id"] or result["provenance"].get("audio_sha256") != track["audio"]["sha256"]:
            raise MeasurementError("ARTBeaT reviewed reference must bind track_id and audio SHA256")
        result["corpus_provenance"] = provenance
        return result
    if path is None:
        provenance["unavailable"].append("No local annotation payload")
    result = {"schema": "rhythm-groundtruth.v1", "track_id": track["track_id"], "provenance": provenance, "epochs": [epoch]}
    load_reference(result)
    return result


def root_bindings(values: list[str]) -> dict[str, Path]:
    roots = {}
    for value in values:
        name, separator, path = value.partition("=")
        if not separator or not name or name in roots:
            raise MeasurementError("Root bindings must be unique root_id=local_path pairs")
        roots[name] = Path(path).resolve()
    return roots


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    inventory = commands.add_parser("inventory")
    inventory.add_argument("--config", type=Path, required=True)
    normalize = commands.add_parser("normalize")
    normalize.add_argument("--manifest", type=Path, required=True)
    normalize.add_argument("--track-id", required=True)
    normalize.add_argument("--duration-s", type=float)
    for command in (inventory, normalize):
        command.add_argument("--root", action="append", default=[])
        command.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    roots = root_bindings(args.root)
    if args.command == "inventory":
        result = build_manifest(read_json(args.config), roots)
        result["configuration_sha256"] = sha256(args.config)
    else:
        manifest = read_json(args.manifest)
        if manifest.get("schema") != "rhythm-corpus-manifest.v1":
            raise MeasurementError("Expected rhythm-corpus-manifest.v1")
        track = next((t for t in manifest["tracks"] if t["track_id"] == args.track_id), None)
        if track is None:
            raise MeasurementError(f"Track absent from manifest: {args.track_id}")
        result = normalize_groundtruth(track, roots, args.duration_s)
    write_json(args.out, result)


if __name__ == "__main__":
    main()
