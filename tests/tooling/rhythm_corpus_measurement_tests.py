"""Corpus boundaries, measurement semantics, and real CLI fixture round trip."""
from copy import deepcopy
import csv
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import wave

TOOLS = Path(__file__).parents[2] / "tools/rhythm"
sys.path.insert(0, str(TOOLS))

from corpus_manifest import build_manifest, normalize_groundtruth, resolve_asset
from gmd_clock_reference import ClockReferenceUnavailable, read_clock_reference
from evaluate_corpus import import_mapped_csv
from measurement import (
    MeasurementError, MetricConfig, evaluate_measurement, load_measurement,
    load_reference, summarize_tracks,
)


def measurement() -> dict:
    return {"schema": "rhythm-measurements.v1", "run_id": "run", "track_id": "track",
            "configuration_id": "config", "profile": {"id": "profile", "sample_rate_hz": 36000,
                "fft_size": 4096, "hop_samples": 600, "window": "periodic_hann", "resampler": "SpeexQ15 quality5"},
            "processed_extents": [{"epoch": 0, "start_s": 0, "end_s": 10, "intended_end_s": 10}],
            "streams": [{"family": "family", "variant": "variant", "declared_status": "supported",
                         "tempo_supported": True, "event_policy": {"onsets": "incremental", "beats": "incremental"}, "frames": []}],
            "timings": None, "prepared_buffers": None}


def reference() -> dict:
    return {"schema": "rhythm-groundtruth.v1", "track_id": "track",
            "provenance": {"semantics": "controlled fixture"},
            "epochs": [{"epoch": 0, "start_s": 0, "end_s": 10, "onsets_s": [1, 2], "beats_s": [1, 2],
                        "tempo": [{"start_s": 0, "end_s": 10, "bpm": 120}]}]}


def frame(sequence: int, time: float, bpm: float | None = 120, events=None) -> dict:
    return {"epoch": 0, "sequence": sequence, "t_obs_s": time, "t_available_s": time+.1,
            "status": "available" if bpm is not None else "no_result", "bpm": bpm,
            "onsets": events, "beats": events}


def report(data: dict, truth: dict | None = None, config: MetricConfig = MetricConfig()) -> dict:
    return evaluate_measurement(load_measurement(data), load_reference(truth or reference()), config)


class MeasurementTests(unittest.TestCase):
    def test_same_profile_or_configuration_id_cannot_hide_geometry_or_settings(self):
        for case in ("profile", "configuration", "settings"):
            a, b = measurement(), measurement()
            b["run_id"] = "second"
            if case in ("profile", "configuration"):
                b["profile"].update(sample_rate_hz=48000, fft_size=2048, hop_samples=240)
            if case == "configuration":
                b["profile"]["id"] = "different-profile"
            if case == "settings":
                a["configuration"], b["configuration"] = {"context_s": 8}, {"context_s": 16}
            with self.subTest(case=case), self.assertRaises(MeasurementError):
                summarize_tracks([report(a), report(b)])

    def test_protocol_reference_and_input_identity_are_checked_before_run_mean(self):
        a, b = measurement(), measurement()
        b["run_id"] = "second"
        changed_reference = reference()
        changed_reference["epochs"][0]["beats_s"] = [1.1, 2]
        cases = [[report(a), report(b, config=MetricConfig(event_tolerance_s=.09))],
                 [report(a), report(b, config=MetricConfig(bpm_relative_tolerance=.02))],
                 [report(a), report(b, changed_reference)]]
        b["input_sha256"] = "a"*64
        cases.append([report(a), report(b)])
        for reports in cases:
            with self.assertRaises(MeasurementError):
                summarize_tracks(reports)

    def test_different_reference_semantics_form_explicit_comparison_cohorts(self):
        a, b, truth_b = measurement(), measurement(), reference()
        b["track_id"] = truth_b["track_id"] = "other-track"
        truth_b["provenance"]["semantics"] = "different typed reference interpretation"
        summary = summarize_tracks([report(a), report(b, truth_b)])
        self.assertEqual(len(summary["groups"]), 2)
        self.assertEqual([g["track_count"] for g in summary["groups"]], [1, 1])

    def test_development_and_observed_test_roles_remain_separate_summary_partitions(self):
        a, b, truth_a, truth_b = measurement(), measurement(), reference(), reference()
        b["track_id"] = truth_b["track_id"] = "observed-test"
        truth_a["provenance"].update(dataset_split="train", use="development")
        truth_b["provenance"].update(dataset_split="test", use="regression_observed")
        groups = summarize_tracks([report(a, truth_a), report(b, truth_b)])["groups"]
        self.assertEqual(len(groups), 2)
        self.assertEqual({g["reference_partition"]["use"] for g in groups}, {"development", "regression_observed"})

    def test_reference_valid_span_excludes_unannotated_audio_from_beat_scoring(self):
        data, truth = measurement(), reference()
        truth["epochs"][0]["beats_extent_s"] = [.5, 2.5]
        data["streams"][0]["frames"] = [frame(0, 4, events=[
            {"event_id": str(i), "t_event_s": t} for i, t in enumerate((.1, 1, 2, 2.5, 3))])]
        result = report(data, truth)["streams"][0]["beats"]
        self.assertEqual(result["f1"], 1)
        self.assertEqual(result["epochs"][0]["scored_extent_s"], [.5, 2.5])
        self.assertFalse(result["epochs"][0]["scored_end_inclusive"])
        truth["epochs"][0]["beats_s"].append(2.5)
        with self.assertRaises(MeasurementError):
            load_reference(truth)
    def test_absolute_bpm_boundaries_also_control_sustained_lock(self):
        truth = reference()
        truth["epochs"][0]["tempo"][0]["bpm"] = 140
        cases = ((138, True), (140, True), (142, True), (138.46153259277344, True),
                 (137.99, False), (142.01, False), (math.nextafter(142, math.inf), False))
        for bpm, correct in cases:
            with self.subTest(bpm=bpm):
                data = measurement()
                data["streams"][0]["frames"] = [frame(0, 0, bpm), frame(1, .1, bpm)]
                measured = report(data, truth, MetricConfig(lock_hold_s=.1))["streams"][0]["tempo"]
                self.assertEqual(measured["strict_correct_frames"], 2 if correct else 0)
                self.assertEqual(measured["startup_relock"][0]["status"], "available" if correct else "unavailable")

    def test_zero_and_invalid_absolute_tolerances(self):
        data = measurement()
        data["streams"][0]["frames"] = [frame(0, 0, 120), frame(1, .1, math.nextafter(120, math.inf))]
        self.assertEqual(report(data, config=MetricConfig(tempo_tolerance_bpm=0))["streams"][0]["tempo"]["strict_correct_frames"], 1)
        for tolerance in (-1, float("inf"), float("nan")):
            with self.subTest(tolerance=tolerance), self.assertRaises(MeasurementError):
                MetricConfig(tempo_tolerance_bpm=tolerance)

    def test_strict_octave_coverage_and_raw_confidence(self):
        data = measurement()
        data["streams"][0]["frames"] = [frame(i, i+1, bpm) for i, bpm in enumerate((120, 60, 240, None))]
        data["streams"][0]["frames"][0]["confidence"] = {"value": -9.5, "meaning": "raw log score"}
        loaded = load_measurement(data)
        self.assertEqual(loaded.streams[0].observations[0].confidence["value"], -9.5)
        result = report(data)["streams"][0]["tempo"]
        self.assertEqual(result["strict_accuracy"], 1/3)
        self.assertEqual(result["octave_tolerant_accuracy"], 1)
        self.assertEqual(result["answer_coverage"], .75)
        self.assertEqual((result["half_errors"], result["double_errors"]), (1, 1))

    def test_future_tempo_is_not_read_at_availability(self):
        data, truth = measurement(), reference()
        truth["epochs"][0]["tempo"] = [{"start_s": 0, "end_s": 4, "bpm": 120}, {"start_s": 4, "end_s": 10, "bpm": 90}]
        data["streams"][0]["frames"] = [frame(0, 3.95)]
        self.assertEqual(report(data, truth)["streams"][0]["tempo"]["strict_accuracy"], 1)

    def test_corpus_reference_requires_matching_input_hash(self):
        data, truth = measurement(), reference()
        truth["provenance"]["audio_sha256"] = "a"*64
        with self.assertRaises(MeasurementError):
            report(data, truth)
        data["input_sha256"] = "a"*64
        self.assertEqual(report(data, truth)["input_sha256"], "a"*64)

    def test_one_to_one_70ms_inclusive_and_duplicate_false_positive(self):
        data = measurement()
        events = [{"event_id": "a", "t_event_s": .93}, {"event_id": "b", "t_event_s": .93}]
        data["streams"][0]["frames"] = [frame(0, 2, events=events)]
        result = report(data)["streams"][0]["beats"]
        self.assertEqual((result["matches"], result["precision"], result["recall"]), (1, .5, .5))

    def test_absent_references_unavailable_but_successful_empty_events_score_zero(self):
        data, truth = measurement(), reference()
        data["streams"][0]["frames"] = [frame(0, 3, events=[])]
        truth["epochs"][0]["beats_s"] = None
        result = report(data, truth)["streams"][0]
        self.assertEqual(result["onsets"]["f1"], 0)
        self.assertEqual(result["beats"]["status"], "unavailable")
        self.assertIsNone(result["beats"]["f1"])

    def test_incremental_dedup_retains_first_availability(self):
        data = measurement()
        event = {"event_id": "a", "t_event_s": 1}
        data["streams"][0]["frames"] = [frame(0, 1, events=[event]), frame(1, 2, events=[event])]
        result = report(data)["streams"][0]["onsets"]["epochs"][0]
        self.assertEqual(result["predicted"], 1)
        self.assertAlmostEqual(result["availability_vs_event_s"]["max"], .1)
        data["streams"][0]["frames"][1]["onsets"] = [{"event_id": "a", "t_event_s": 1.1}]
        with self.assertRaises(MeasurementError):
            report(data)

    def test_snapshot_replaces_earlier_path_and_scores_only_snapshot_extent(self):
        data = measurement()
        data["streams"][0]["event_policy"]["beats"] = "latest_snapshot"
        first = frame(0, 2, events=[{"event_id": "old", "t_event_s": 1}])
        first["snapshot_extent_s"] = [0, 2]
        last = frame(1, 3, events=[])
        last["snapshot_extent_s"] = [1.5, 3]
        last["beats"] = [{"event_id": "new", "t_event_s": 2}]
        data["streams"][0]["frames"] = [first, last]
        result = report(data)["streams"][0]["beats"]
        self.assertEqual((result["predicted"], result["reference"], result["f1"]), (1, 1, 1))
        self.assertEqual(result["epochs"][0]["scored_extent_s"], [1.5, 3])

    def test_epoch_identity_never_merges_same_event_id(self):
        data, truth = measurement(), reference()
        data["processed_extents"].append({"epoch": 1, "start_s": 0, "end_s": 10, "intended_end_s": 10})
        truth["epochs"].append({**truth["epochs"][0], "epoch": 1})
        event = {"event_id": "same", "t_event_s": 1}
        a, b = frame(0, 2, events=[event]), frame(0, 2, events=[event])
        b["epoch"] = 1
        data["streams"][0]["frames"] = [a, b]
        self.assertEqual(report(data, truth)["streams"][0]["onsets"]["predicted"], 2)

    def test_self_and_inclusive_not_summed_shared_charged_once_and_borrowed_excluded(self):
        data = measurement()
        base = {"epoch": 0, "sequence": 0, "scope": "shared_frontend", "kind": "self", "family": None, "variant": None}
        data["timings"] = [{**base, "stage_id": "fft", "cost_us": 10},
                           {**base, "stage_id": "frontend", "kind": "inclusive", "cost_us": 100},
                           {**base, "stage_id": "tracker", "scope": "family", "family": "family", "variant": "variant", "cost_us": 15000}]
        data["prepared_buffers"] = [{"buffer_id": "owned", "owned": True, "bytes": 100, "scope": "shared_frontend"},
                                    {"buffer_id": "view", "owned": False, "bytes": 100, "scope": "graph"}]
        result = report(data)["profiling"]
        self.assertEqual(result["recorded_self_cost_per_frame_us"]["max"], 15010)
        self.assertEqual(result["recorded_self_cost_per_frame_us"]["above_threshold"], 1)
        self.assertEqual(result["memory"]["owned_prepared_bytes"], 100)
        self.assertEqual(result["memory"]["borrowed_views_excluded"], 1)
        data["timings"].append(deepcopy(data["timings"][0]))
        with self.assertRaises(MeasurementError):
            load_measurement(data)

    def test_empty_timing_and_memory_are_not_fabricated(self):
        result = report(measurement())["profiling"]
        self.assertEqual(result["timing_status"], "unavailable")
        self.assertIsNone(result["memory"]["owned_prepared_bytes"])

    def test_analysis_frame_kernel_sum_is_graph_only_and_never_added_to_self(self):
        data = measurement()
        timing = {"epoch": 0, "sequence": 0, "stage_id": "analysis-frame", "scope": "graph",
                  "kind": "kernel_elapsed_sum", "cost_us": 15000}
        data["timings"] = [timing, {**timing, "stage_id": "fft", "kind": "self", "cost_us": 10}]
        profiling = report(data)["profiling"]
        self.assertEqual(profiling["recorded_self_cost_per_frame_us"]["max"], 10)
        self.assertTrue(any(row["kind"] == "kernel_elapsed_sum" for row in profiling["stages"]))
        for changes in ({"stage_id": "fft"}, {"scope": "shared_frontend"}, {"kind": "worker_time"}):
            with self.subTest(changes=changes), self.assertRaises(MeasurementError):
                load_measurement({**data, "timings": [{**timing, **changes}]})

    def test_same_physical_stage_cannot_be_recharged_under_family_scope(self):
        data = measurement()
        base = {"epoch": 0, "sequence": 0, "stage_id": "physical-fft", "kind": "self", "cost_us": 1}
        data["timings"] = [{**base, "scope": "shared_frontend"},
                           {**base, "scope": "family", "family": "family", "variant": "variant"}]
        with self.assertRaises(MeasurementError):
            load_measurement(data)

    def test_startup_relock_uses_observation_hold_and_actual_publication(self):
        data, truth = measurement(), reference()
        truth["epochs"][0]["tempo"] = [{"start_s": 0, "end_s": 4, "bpm": 120}, {"start_s": 4, "end_s": 10, "bpm": 90}]
        data["streams"][0]["frames"] = [frame(i, t, bpm) for i, (t, bpm) in enumerate(
            ((.5, 120), (1.5, 120), (4.1, 120), (4.5, 90), (5.5, 90)))]
        locks = report(data, truth, MetricConfig(lock_max_gap_s=1.01))["streams"][0]["tempo"]["startup_relock"]
        self.assertEqual([x["kind"] for x in locks], ["startup", "relock"])
        self.assertAlmostEqual(locks[0]["confirmed_availability_delay_s"], 1.6)
        self.assertAlmostEqual(locks[1]["confirmed_observation_delay_s"], 1.5)

    def test_missing_frames_cannot_imply_sustained_tempo_lock(self):
        data = measurement()
        data["streams"][0]["frames"] = [frame(0, 1), frame(1, 3)]
        result = report(data)["streams"][0]["tempo"]["startup_relock"][0]
        self.assertEqual(result["status"], "unavailable")

    def test_missing_or_disabled_variant_is_visible_and_partial_eof_has_coverage(self):
        data = measurement()
        data["streams"].append({"family": "other", "variant": "missing", "declared_status": "config_disabled",
                                "reason": "explicit fixture coverage", "tempo_supported": False,
                                "event_policy": {"onsets": "unsupported", "beats": "unsupported"}, "frames": []})
        data["processed_extents"][0]["end_s"] = 5
        result = report(data)
        self.assertEqual(result["streams"][1]["declared_status"], "config_disabled")
        self.assertFalse(result["processed_extents"][0]["complete"])
        self.assertEqual(result["processed_extents"][0]["coverage"], .5)

    def test_track_macro_does_not_treat_frames_or_repeat_runs_as_songs(self):
        reports = []
        for track, run, bpm, count in (("a", "a1", 120, 100), ("a", "a2", 120, 1), ("b", "b1", 60, 1)):
            data, truth = measurement(), reference()
            data["track_id"] = truth["track_id"] = track
            data["run_id"] = run
            data["streams"][0]["frames"] = [frame(i, 1+i*.01, bpm) for i in range(count)]
            reports.append(report(data, truth))
        summary = summarize_tracks(reports)["groups"][0]
        self.assertEqual(summary["track_count"], 2)
        self.assertEqual(summary["macro"]["tempo.strict_accuracy"]["mean"], .5)

    def test_invalid_times_status_confidence_and_future_version_rejected(self):
        mutations = [lambda d: d.update(schema="rhythm-measurements.v2"),
                     lambda d: d["streams"][0]["frames"][0].update(t_available_s=.5),
                     lambda d: d["streams"][0]["frames"][0].update(bpm=float("nan")),
                     lambda d: d["streams"][0]["frames"][0].update(confidence={"value": 1, "meaning": ""}),
                     lambda d: d["streams"][0]["frames"][0].update(status="no_result")]
        for mutate in mutations:
            data = measurement()
            data["streams"][0]["frames"] = [frame(0, 1)]
            mutate(data)
            with self.assertRaises(MeasurementError):
                load_measurement(data)


def write_wav(path: Path, float_format: bool = False, seconds: float = 1) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if float_format:
        fmt = struct.pack("<HHIIHH", 3, 1, 44100, 176400, 4, 32)
        data_bytes = round(seconds*44100)*4
        body = b"fmt " + struct.pack("<I", 16) + fmt + b"data" + struct.pack("<I", data_bytes) + bytes(data_bytes)
        path.write_bytes(b"RIFF" + struct.pack("<I", len(body)+4) + b"WAVE" + body)
    else:
        with wave.open(str(path), "wb") as audio:
            audio.setparams((1, 2, 44100, round(seconds*44100), "NONE", "not compressed"))
            audio.writeframes(bytes(round(seconds*44100)*2))


class CorpusTests(unittest.TestCase):
    def test_cross_adapter_reference_conflict_rejected_direct_and_through_unlabeled_alias(self):
        for transitive in (False, True):
            with self.subTest(transitive=transitive), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                write_wav(root/"gmd/1.wav")
                write_wav(root/"music/test_data/1.wav")
                (root/"gmd/1.mid").write_bytes(b"different MIDI semantics")
                (root/"gmd/info.csv").write_text("drummer,id,split,audio_filename,midi_filename\ndr1,id,test,1.wav,1.mid\n")
                (root/"music/test_labels").mkdir()
                (root/"music/test_labels/1.csv").write_text("start_time,end_time\n1,2\n")
                datasets = [{"adapter": "gmd", "root_id": "local", "path": "gmd"},
                            {"adapter": "musicnet", "root_id": "local", "path": "music"}]
                if transitive:
                    write_wav(root/"unlabeled/1.wav")
                    (root/"unlabeled/info.csv").write_text("drummer,id,split,audio_filename,midi_filename\ndr1,other-id,test,1.wav,absent.mid\n")
                    datasets.insert(0, {"adapter": "gmd", "root_id": "local", "path": "unlabeled"})
                with self.assertRaisesRegex(MeasurementError, "incompatible reference semantics"):
                    build_manifest({"schema": "rhythm-corpus-config.v1", "datasets": datasets}, {"local": root})

    def test_same_adapter_clock_policy_conflict_cannot_disappear_behind_audio_hash(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            write_wav(root/"1.wav")
            (root/"info.csv").write_text("drummer,id,split,audio_filename,midi_filename\ndr1,id,test,1.wav,absent.mid\n")
            datasets = [{"adapter": "gmd", "root_id": "local", "beat_reference": {"beat_unit": unit}}
                        for unit in ("quarter_note", "metronome_click")]
            with self.assertRaisesRegex(MeasurementError, "incompatible reference semantics"):
                build_manifest({"schema": "rhythm-corpus-config.v1", "datasets": datasets}, {"local": root})
    def test_musicnet_float_wav_note_onsets_only_and_split_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            write_wav(root/"test_data/1.wav", True)
            (root/"test_labels").mkdir()
            (root/"test_labels/1.csv").write_text("start_time,end_time,instrument,note,start_beat,end_beat,note_value\n4410,8820,1,60,4,0.25,Sixteenth\n4410,9000,1,64,4,0.25,Sixteenth\n")
            manifest = build_manifest({"schema": "rhythm-corpus-config.v1", "datasets": [{"adapter": "musicnet", "root_id": "local"}]}, {"local": root})
            track = manifest["tracks"][0]
            result = normalize_groundtruth(track, {"local": root})
            self.assertEqual(track["use"], "test")
            self.assertEqual(track["audio_info"]["encoding"], 3)
            self.assertEqual(result["epochs"][0]["onsets_s"], [.1])
            self.assertIsNone(result["epochs"][0]["beats_s"])
            self.assertIsNone(result["epochs"][0]["tempo"])
            self.assertNotIn(str(root), json.dumps(manifest))

    def test_gmd_inventory_uses_existing_payload_and_deduplicates_aliases(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            write_wav(root/"groove/drummer/session/1.wav")
            (root/"groove/drummer/session/1.mid").write_bytes(b"fixture-not-decoded")
            (root/"info.csv").write_text("drummer,id,split,audio_filename,midi_filename\ndr1,drummer/session/1,test,drummer/session/1.wav,drummer/session/1.mid\ndr1,absent,train,absent.wav,absent.mid\n")
            (root/"protocol.json").write_text(json.dumps({"roles": {"regression_already_observed": [{"id": "drummer/session/1"}]}}))
            dataset = {"adapter": "gmd", "root_id": "local"}
            config = {"schema": "rhythm-corpus-config.v1", "datasets": [dataset, dataset],
                      "protocols": [{"root_id": "local", "path": "protocol.json"}]}
            result = build_manifest(config, {"local": root})
            self.assertEqual(result["counts"]["physical_audio_entries"], 2)
            self.assertEqual(result["counts"]["unique_tracks"], 1)
            self.assertEqual(result["tracks"][0]["use"], "regression_observed")
            self.assertEqual(len(result["tracks"][0]["aliases"]), 2)

    def test_reserved_gmd_cannot_enter_development(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            write_wav(root/"1.wav")
            (root/"info.csv").write_text("drummer,id,split,audio_filename,midi_filename\ndr7,id,train,1.wav,1.mid\n")
            (root/"p.json").write_text(json.dumps({"roles": {"development": [{"id": "id"}]}, "reserved_performers": ["dr7"], "initial_development_ids": ["id"]}))
            config = {"schema": "rhythm-corpus-config.v1", "datasets": [{"adapter": "gmd", "root_id": "local"}], "protocols": [{"root_id": "local", "path": "p.json"}]}
            with self.assertRaises(MeasurementError):
                build_manifest(config, {"local": root})

    def test_hash_dedup_quarantines_development_test_leakage(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for split in ("train", "test"):
                write_wav(root/(split+"_data")/(split+".wav"))
            result = build_manifest({"schema": "rhythm-corpus-config.v1", "datasets": [{"adapter": "musicnet", "root_id": "local"}]}, {"local": root})
            self.assertEqual(result["counts"]["unique_tracks"], 1)
            self.assertEqual(result["tracks"][0]["use"], "quarantine")
            self.assertEqual(result["tracks"][0]["use_conflict"], ["development", "test"])

    def test_giantsteps_v2_zero_and_explicit_artbeat_reference_are_optional(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            write_wav(root/"audio/5377710.LOFI.wav")
            (root/"annotations_v2/tempo").mkdir(parents=True)
            (root/"annotations_v2/tempo/5377710.LOFI.bpm").write_text("0.0")
            config = {"schema": "rhythm-corpus-config.v1", "datasets": [{"adapter": "giantsteps", "root_id": "local"}]}
            track = build_manifest(config, {"local": root})["tracks"][0]
            self.assertIsNone(normalize_groundtruth(track, {"local": root})["epochs"][0]["tempo"])
            write_wav(root/"05_ARTBeaT_TempoA_75to150.wav")
            config["datasets"][0]["adapter"] = "artbeat"
            track = build_manifest(config, {"local": root})["tracks"][0]
            self.assertIsNone(track["labels"])
            self.assertIsNone(normalize_groundtruth(track, {"local": root})["epochs"][0]["beats_s"])

    def test_root_traversal_and_modified_annotation_fail(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with self.assertRaises(MeasurementError):
                resolve_asset({"local": root}, {"root_id": "local", "path": "../escape"})
            write_wav(root/"test_data/1.wav")
            (root/"test_labels").mkdir()
            (root/"test_labels/1.csv").write_text("start_time,end_time\n1,2\n")
            manifest = build_manifest({"schema": "rhythm-corpus-config.v1", "datasets": [{"adapter": "musicnet", "root_id": "local"}]}, {"local": root})
            (root/"test_labels/1.csv").write_text("changed")
            with self.assertRaises(MeasurementError):
                normalize_groundtruth(manifest["tracks"][0], {"local": root})


class ClockReferenceTests(unittest.TestCase):
    def setUp(self):
        try:
            import mido
        except ModuleNotFoundError:
            self.skipTest("Optional pinned mido evaluator environment required for MIDI-clock adapter")
        self.mido = mido
        self.policy = json.loads((TOOLS/"corpus_config.example.json").read_text())["gmd_clock_reference"]

    def midi(self, path, end_tick=2880, changes=(), notes=(285, 473), signature=(4, 4, 24)):
        mido = self.mido
        events = [(0, mido.MetaMessage("set_tempo", tempo=500000)),
                  (0, mido.MetaMessage("time_signature", numerator=signature[0], denominator=signature[1], clocks_per_click=signature[2]))]
        events.extend((tick, mido.Message("note_on", note=36, velocity=100)) for tick in notes)
        events.extend(changes)
        events.append((end_tick, mido.MetaMessage("end_of_track")))
        midi = mido.MidiFile(ticks_per_beat=480)
        track, previous = mido.MidiTrack(), 0
        for tick, message in sorted(events, key=lambda event: event[0]):
            track.append(message.copy(time=tick-previous))
            previous = tick
        midi.tracks.append(track)
        midi.save(path)

    def test_clock_phase_uses_tick_zero_not_first_note_and_eof_is_exclusive(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/"clock.mid"
            self.midi(path)
            result = read_clock_reference(path, 2, self.policy, {"bpm": "120", "time_signature": "4-4"})
        self.assertEqual(result.beats_s, [0, .5, 1, 1.5])
        self.assertEqual(result.provenance["midi_end_tick"], 2880)
        self.assertFalse(result.provenance["perceptual_annotation"])
        self.assertEqual(result.end_s, 2)

    def test_tempo_change_integrates_ticks_instead_of_restarting_grid_at_tempo_change(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/"clock.mid"
            self.midi(path, end_tick=1440, changes=[(720, self.mido.MetaMessage("set_tempo", tempo=1000000))])
            result = read_clock_reference(path, 3, self.policy, {})
        self.assertEqual(result.beats_s, [0, .5, 1.25])
        self.assertEqual(result.tempo, [{"start_s": 0, "end_s": .75, "bpm": 120},
                                        {"start_s": .75, "end_s": 2.25, "bpm": 60}])

    def test_six_eight_click_unit_is_dotted_quarter_and_quarter_unit_remains_distinct(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/"clock.mid"
            self.midi(path, end_tick=1920, signature=(6, 8, 36))
            clicks = read_clock_reference(path, 3, self.policy, {"bpm": 120, "time_signature": "6-8"})
            quarters = read_clock_reference(path, 3, {**self.policy, "beat_unit": "quarter_note"}, {})
        self.assertEqual(clicks.beats_s, [0, .75, 1.5])
        self.assertEqual(clicks.tempo[0]["bpm"], 80)
        self.assertEqual(quarters.beats_s, [0, .5, 1, 1.5])
        self.assertEqual(quarters.tempo[0]["bpm"], 120)

    def test_explicit_audio_origin_and_silent_midi_do_not_depend_on_notes(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/"clock.mid"
            self.midi(path, end_tick=960, notes=())
            result = read_clock_reference(path, 3, {**self.policy, "midi_tick0_audio_s": .125}, {})
        self.assertEqual(result.beats_s, [.125, .625])
        self.assertEqual((result.start_s, result.end_s), (.125, 1.125))

    def test_meter_click_change_on_existing_grid_changes_unit_without_changing_audio_clock(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/"clock.mid"
            self.midi(path, end_tick=1920, changes=[(960, self.mido.MetaMessage("time_signature", numerator=6, denominator=8, clocks_per_click=36))])
            result = read_clock_reference(path, 3, self.policy, {})
        self.assertEqual(result.beats_s, [0, .5, 1, 1.75])
        self.assertEqual([t["bpm"] for t in result.tempo], [120, 80])

    def test_metadata_and_ambiguous_origin_or_click_changes_are_unavailable(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/"clock.mid"
            self.midi(path)
            for policy, metadata in (({**self.policy, "phase_origin": "first_note"}, {}),
                                     ({**self.policy, "alignment_tolerance_s": .001}, {}),
                                     (self.policy, {"bpm": 90}), (self.policy, {"time_signature": "3-4"})):
                with self.assertRaises(ClockReferenceUnavailable):
                    read_clock_reference(path, 3, policy, metadata)
            self.midi(path, changes=[(720, self.mido.MetaMessage("time_signature", numerator=6, denominator=8, clocks_per_click=36))])
            with self.assertRaisesRegex(ClockReferenceUnavailable, "phase ambiguous"):
                read_clock_reference(path, 3, self.policy, {})
            # A file without explicit tick-zero signature cannot silently assume 4/4.
            midi = self.mido.MidiFile(path)
            midi.tracks[0] = self.mido.MidiTrack(m for m in midi.tracks[0] if m.type != "time_signature")
            midi.save(path)
            with self.assertRaisesRegex(ClockReferenceUnavailable, "tick zero required"):
                read_clock_reference(path, 3, self.policy, {})

    def test_normalizer_hash_origin_span_and_public_cli_beat_evaluation_roundtrip(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            write_wav(root/"1.wav", seconds=3)
            self.midi(root/"1.mid")
            (root/"info.csv").write_text("drummer,id,split,audio_filename,midi_filename,bpm,time_signature\ndr1,fixture,train,1.wav,1.mid,120,4-4\n")
            config = {"schema": "rhythm-corpus-config.v1", "gmd_clock_reference": self.policy,
                      "datasets": [{"adapter": "gmd", "root_id": "local"}]}
            manifest = build_manifest(config, {"local": root})
            track = manifest["tracks"][0]
            truth = normalize_groundtruth(track, {"local": root})
            self.assertGreater(truth["epochs"][0]["onsets_s"][0], 0)
            self.assertEqual(truth["epochs"][0]["beats_s"], [0, .5, 1, 1.5, 2, 2.5])
            with self.assertRaisesRegex(MeasurementError, "WAV EOF"):
                normalize_groundtruth(track, {"local": root}, 4)
            (root/"manifest.json").write_text(json.dumps(manifest))
            subprocess.run([sys.executable, str(TOOLS/"corpus_manifest.py"), "normalize", "--manifest", str(root/"manifest.json"),
                            "--track-id", track["track_id"], "--root", f"local={root}", "--out", str(root/"truth.json")], check=True, capture_output=True)
            data = measurement()
            data.update(track_id=track["track_id"], input_sha256=track["audio"]["sha256"])
            data["processed_extents"][0].update(end_s=3, intended_end_s=3)
            stream = data["streams"][0]
            stream["event_policy"] = {"onsets": "unsupported", "beats": "latest_snapshot"}
            stream["frames"] = [{"epoch": 0, "sequence": 0, "t_obs_s": 3, "t_available_s": 3, "status": "available",
                                  "bpm": 120, "snapshot_extent_s": [0, 3], "beats": [
                                      {"event_id": str(i), "t_event_s": t} for i, t in enumerate(truth["epochs"][0]["beats_s"])]}]
            (root/"measurement.json").write_text(json.dumps(data))
            subprocess.run([sys.executable, str(TOOLS/"evaluate_corpus.py"), "evaluate", "--measurement", str(root/"measurement.json"),
                            "--reference", str(root/"truth.json"), "--out", str(root/"evaluation.json")], check=True, capture_output=True)
            evaluated = json.loads((root/"evaluation.json").read_text())
            self.assertEqual(evaluated["reports"][0]["streams"][0]["beats"]["f1"], 1)
            self.assertEqual(evaluated["reports"][0]["streams"][0]["beats"]["epochs"][0]["scored_extent_s"], [0, 3])
            (root/"1.mid").write_bytes((root/"1.mid").read_bytes()+b"changed")
            with self.assertRaisesRegex(MeasurementError, "annotation hash changed"):
                normalize_groundtruth(track, {"local": root})


class CliTests(unittest.TestCase):
    def test_tempo_tolerance_modes_keep_beat_tolerance_independent(self):
        a, truth = measurement(), reference()
        truth["epochs"][0]["tempo"][0]["bpm"] = 140
        bpms = (137.99, 138, 140, 142, 142.01, 138.46153259277344, 68, 72, 278, 282)
        a["streams"][0]["frames"] = [frame(i, .5 + i*.7, bpm) for i, bpm in enumerate(bpms)]
        a["streams"][0]["frames"][1]["beats"] = [{"event_id": "near-beat", "t_event_s": 1.06}]
        cases = (
            ("default", [], {"tempo_tolerance_bpm": 2.0}, (4, 2, 2, 1)),
            ("custom", ["--tempo-tolerance-bpm", "3", "--event-tolerance-s", ".04"], {"tempo_tolerance_bpm": 3.0}, (6, 2, 2, 0)),
            ("relative", ["--bpm-relative-tolerance", ".02"], {"bpm_relative_tolerance": .02}, (6, 0, 2, 1)),
        )
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name, value in (("measurement", a), ("reference", truth)):
                (root/(name+".json")).write_text(json.dumps(value))
            command = [sys.executable, str(TOOLS/"evaluate_corpus.py"), "evaluate",
                       "--measurement", str(root/"measurement.json"), "--reference", str(root/"reference.json")]
            for name, flags, expected_protocol, expected_counts in cases:
                with self.subTest(mode=name):
                    output = root/(name+".json")
                    subprocess.run([*command, "--out", str(output), *flags], check=True, capture_output=True)
                    result = json.loads(output.read_text())["reports"][0]
                    protocol = result["protocol"]
                    self.assertEqual({key: value for key, value in protocol.items()
                                      if key in ("tempo_tolerance_bpm", "bpm_relative_tolerance")}, expected_protocol)
                    self.assertEqual(protocol["event_tolerance_s"], .04 if name == "custom" else .07)
                    stream = result["streams"][0]
                    tempo = stream["tempo"]
                    self.assertEqual((tempo["strict_correct_frames"], tempo["half_errors"], tempo["double_errors"],
                                      stream["beats"]["matches"]), expected_counts)
            output = root/"conflict.json"
            refused = subprocess.run([*command, "--out", str(output), "--tempo-tolerance-bpm", "2",
                                      "--bpm-relative-tolerance", ".02"], capture_output=True)
            self.assertEqual(refused.returncode, 2)
            self.assertFalse(output.exists())

    def test_public_cli_rejects_same_ids_with_different_actual_geometry(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            a, b = measurement(), measurement()
            b["run_id"] = "second"
            b["profile"].update(sample_rate_hz=48000, fft_size=2048, hop_samples=240)
            for name, value in (("a", a), ("b", b), ("reference", reference())):
                (root/(name+".json")).write_text(json.dumps(value))
            result = subprocess.run([sys.executable, str(TOOLS/"evaluate_corpus.py"), "evaluate",
                                     "--measurement", str(root/"a.json"), "--measurement", str(root/"b.json"),
                                     "--reference", str(root/"reference.json"), "--out", str(root/"output.json")],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("Profile identity collision", result.stderr)
            self.assertFalse((root/"output.json").exists())
    def test_shipped_legacy_mapping_uses_real_headers_and_single_channel_charge(self):
        mapping = json.loads((TOOLS/"replay_observations_map.example.json").read_text())
        mapping["measurement"]["track_id"] = "track"
        mapping["measurement"]["processed_extents"][0].update(end_s=10, intended_end_s=10)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root/"observations.csv").write_text(
                "stream,frame,t_obs,available_source_time,channel,flux,contrast,threshold,level,above_one,process_us,upstream_latency_s,pending_t_obs\n"
                "compact_float,1,1.1,1.2,0,1,1,1,1,0,120,0,-1\n"
                "compact_float,1,1.1,1.2,1,1,1,1,1,0,120,0,-1\n")
            (root/"events.csv").write_text(
                "stream,frame,channel,t_obs,t_ready,strength,positive_mass\n"
                "compact_float,1,0,1,1.2,1,1\ncompact_float,1,1,1,1.2,1,1\n")
            converted = import_mapped_csv(mapping, root)
        loaded = load_measurement(converted)
        self.assertEqual(len(loaded.timings), 1)
        self.assertEqual(len(loaded.streams[0].observations[0].onsets), 1)
        self.assertAlmostEqual(loaded.streams[0].observations[0].onsets[0].t_obs_s, 1.1)
        result = report(converted)["streams"][0]
        self.assertEqual(result["tempo"]["status"], "unavailable")

    def test_existing_csv_explicit_mapping_and_timing_units(self):
        data = measurement()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root/"observations.csv").write_text("stream,frame,t_obs,t_ready,process_us\ncompact_float,1,1,1.2,15001\n")
            constant = lambda x: {"constant": x}
            common = {"family": constant("family"), "variant": constant("variant"), "epoch": {"constant": 0, "type": "int"},
                      "sequence": {"column": "frame", "type": "int"}}
            mapping = {"schema": "rhythm-csv-map.v1", "measurement": data, "tables": [
                {"path": "observations.csv", "kind": "frame", "where": {"stream": "compact_float"}, "fields": {
                    **common, "t_obs_s": {"column": "t_obs", "type": "float"}, "t_available_s": {"column": "t_ready", "type": "float"},
                    "status": constant("available"), "bpm": constant(None)}},
                {"path": "observations.csv", "kind": "timing", "fields": {**common, "scope": constant("family"),
                    "kind": constant("self"), "stage_id": constant("detector"), "cost_us": {"column": "process_us", "type": "float"}}}]}
            converted = import_mapped_csv(mapping, root)
        result = report(converted)
        self.assertEqual(result["profiling"]["recorded_self_cost_per_frame_us"]["above_threshold"], 1)
        self.assertEqual(result["streams"][0]["tempo"]["answer_coverage"], 0)

    def test_eight_tone_fixture_actual_entrypoint_and_json_report(self):
        with tempfile.TemporaryDirectory() as directory:
            fixture = Path(directory)/"fixture"
            subprocess.run([sys.executable, str(TOOLS/"make_measurement_fixture.py"), "--out", str(fixture)], check=True, capture_output=True)
            output = Path(directory)/"evaluation.json"
            subprocess.run([sys.executable, str(TOOLS/"evaluate_corpus.py"), "evaluate", "--measurement", str(fixture/"measurement.json"),
                            "--reference", str(fixture/"groundtruth.json"), "--out", str(output)], check=True, capture_output=True)
            result = json.loads(output.read_text())
            stream = result["reports"][0]["streams"][0]
            self.assertEqual((stream["onsets"]["f1"], stream["beats"]["f1"]), (1, 1))
            self.assertEqual(result["summary"]["groups"][0]["track_count"], 1)
            with wave.open(str(fixture/"eight-tones.wav"), "rb") as audio:
                self.assertEqual(audio.getnframes(), 12*48000)
                audio.setpos(6*48000)
                self.assertEqual(audio.readframes(48000), bytes(48000*2))


if __name__ == "__main__":
    unittest.main()
