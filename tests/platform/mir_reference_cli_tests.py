# SPDX-License-Identifier: AGPL-3.0-or-later
"""Test the production executable and independently inspect its CBOR results."""

import io
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


class F32(float):
    """Force a CBOR Float32 in fixtures and preserve its width in assertions."""


def header(kind, size):
    if size < 24:
        return bytes([kind * 32 + size])
    for tag, code in [(24, "B"), (25, "H"), (26, "I"), (27, "Q")]:
        if size < 1 << (struct.calcsize(code) * 8):
            return bytes([kind * 32 + tag]) + struct.pack(">" + code, size)
    raise ValueError(size)


def encode(value):
    if value is None:
        return b"\xf6"
    if type(value) is bool:
        return b"\xf5" if value else b"\xf4"
    if type(value) is int:
        return header(0, value) if value >= 0 else header(1, -1 - value)
    if type(value) is F32:
        return b"\xfa" + struct.pack(">f", value)
    if type(value) is float:
        return b"\xfb" + struct.pack(">d", value)
    if isinstance(value, str):
        text = value.encode("utf-8")
        return header(3, len(text)) + text
    if isinstance(value, list):
        return header(4, len(value)) + b"".join(map(encode, value))
    raise TypeError(type(value))


def decode_length(stream, marker):
    if marker < 24:
        return marker
    code = {24: "B", 25: "H", 26: "I", 27: "Q"}[marker]
    return struct.unpack(">" + code, stream.read(struct.calcsize(code)))[0]


def indefinite_array(stream):
    decoded = []
    while True:
        first = stream.read(1)
        assert first, "unterminated result array"
        if first == b"\xff":
            return decoded
        decoded.append(decode_item(stream, first[0]))


def decode_item(stream, token):
    if token == 0x9F:
        return indefinite_array(stream)
    if token in (0xF4, 0xF5, 0xF6):
        return {0xF4: False, 0xF5: True, 0xF6: None}[token]
    if token == 0xFA:
        return F32(struct.unpack(">f", stream.read(4))[0])
    if token == 0xFB:
        return struct.unpack(">d", stream.read(8))[0]
    kind, marker = divmod(token, 32)
    size = decode_length(stream, marker)
    if kind == 0:
        return size
    if kind == 1:
        return -1 - size
    if kind == 3:
        return stream.read(size).decode("utf-8")
    if kind == 4:
        return [decode_item(stream, stream.read(1)[0]) for _ in range(size)]
    raise ValueError(f"unexpected result token {token:#x}")


def decode(payload):
    stream = io.BytesIO(payload)
    result = decode_item(stream, stream.read(1)[0])
    assert stream.read(1) == b""
    return result


def invoke(exe, *args, expected=0):
    passed = subprocess.run([str(exe), *map(str, args)], capture_output=True, timeout=120)
    assert passed.returncode == expected, (args, passed.returncode, passed.stderr)
    return passed


def run_case(exe, directory, kind, settings, actions, *, save=False, expected=0):
    request = directory / "request.cbor"
    request.write_bytes(encode(["mir_reference_request", 1, kind, settings, actions]))
    if save:
        result_file = directory / "result.cbor"
        call = invoke(exe, "--run", request, "--output", result_file, expected=expected)
        assert call.stdout == b""
        response = decode(result_file.read_bytes())
    else:
        response = decode(invoke(exe, "--run", request, expected=expected).stdout)
    assert response[:2] == ["mir_reference_result", 1]
    return response[2:]


def all_outputs(step):
    return {name: [kind, payload, axes] for name, (kind, payload), axes in step[3]}


def test_catalogue_and_description(exe):
    catalogue = invoke(exe, "--catalogue").stdout.decode("utf-8").splitlines()
    assert catalogue[0] == "kind\tlibrary\tsource_name\trevision\tcold_mode\tnative_reset\tprepared_registration"
    kind = "mir.librosa.hpss"
    assert any(line.startswith(kind + "\tlibrosa\tdecompose.hpss\t") for line in catalogue[1:])
    document = decode(invoke(exe, "--describe", kind).stdout)
    assert document[:2] == ["mir_reference_description", 1]
    desc = document[2]
    assert desc[:4] == [kind, "librosa", "decompose.hpss", "51a1c911c2305eba3411f9f80137d5b09d8f139f"]
    assert desc[7] == [["S", "float32_tensor", ["float32_tensor"]]]
    assert document[3] == ["describe", "ok", "", ""]


def test_complex_nd(exe, directory):
    shape = [2, 3, 4]
    signal = [[F32(4), F32(-2)]] * 24
    stamp = ["голос", 2**64 - 1, 7, 8, 2**53 + 1, 11, 12, -(2**63),
             True, True, -4, 24, 25, True, [5, 44100], False]
    settings = [["input_dtype", ["utf8", "complex64"]], ["kernel_size", ["int32", 1]]]
    inputs = [["S", ["complex32_tensor", [shape, signal]]]]
    defaults, configured, explicit, steps, status = run_case(
        exe, directory, "mir.librosa.hpss", settings, [["batch_complete", inputs, stamp]], save=True
    )
    assert defaults[7][0][1] == "float32_tensor"
    assert configured[7][0][1] == configured[8][0][1] == "complex32_tensor"
    assert explicit == settings
    assert steps[0][2] == stamp and status == ["batch_complete", "ok", "", ""]
    outputs = all_outputs(steps[0])
    for name in ("harmonic", "percussive"):
        kind, (actual_shape, terms), axes = outputs[name]
        assert kind == "complex32_tensor" and actual_shape == shape and len(terms) == 24
        assert terms == [[2, -1]] * 24 and all(type(part) is F32 for term in terms for part in term)
        assert isinstance(axes, list)


def test_ragged_and_none(exe, directory):
    settings = [["instrument", ["float32", F32(1)]], ["mode", ["float32", F32(0)]]]
    inputs = [["request", ["none", None]]]
    _, _, _, steps, status = run_case(
        exe, directory, "mir.silvet.templates", settings, [["batch_complete", inputs, None]]
    )
    models = all_outputs(steps[0])["models"]
    assert models[0] == "float32_ragged" and len(models[1]) == 88
    assert all(row and all(type(value) is F32 for value in row) for row in models[1])
    assert status[1] == "ok"
    _, _, _, steps, status = run_case(
        exe, directory, "mir.silvet.templates", settings, [["batch_complete", [], None]], expected=1
    )
    assert steps[0][3] == [] and status[:2] == ["batch_complete", "invalid_argument"]

    column = [["column", ["float64_vector", [1.0] * 109]]]
    _, schema, _, steps, status = run_case(
        exe, directory, "mir.silvet.em", settings, [["batch_complete", column, None]]
    )
    assert ["shifts", "none", ["none"]] in schema[8]
    assert all_outputs(steps[0])["shifts"] == ["none", None, []] and status[1] == "ok"


def tone_block(offset):
    def value(index):
        time = (offset + index) / 44100
        return F32(sum(
            (0.05 + 0.01 * math.sin(time * (tone + 1))) * math.sin(math.tau * tone * 82.41 * time)
            for tone in range(1, 9)
        ))
    return [value(i) for i in range(1024)]


def tuning_action(index):
    return ["continue", [
        ["pcm", ["float32_vector", tone_block(index * 2048)]],
        ["timestampSec", ["int32", -1]],
        ["timestampNsec", ["int32", -5 - index]],
    ], None]


def test_reset_eof_events(exe, directory):
    kind = "mir.nnls_chroma.tuning_pcm"
    settings = [["sampleRate", ["float32", F32(44100)]], ["block", ["int64", 1024]], ["step", ["int64", 2048]]]
    actions = [tuning_action(0), ["reset"], tuning_action(1), ["end_of_stream", [], None]]
    _, schema, _, steps, status = run_case(exe, directory, kind, settings, actions)
    assert schema[4:6] == ["continuing_source", "delegate_only"]
    assert [step[0] for step in steps] == ["continue", "reset", "continue", "end_of_stream"]
    assert all(step[1][1] == "ok" for step in steps) and status[1] == "ok"
    assert steps[1][2:] == [None, []]
    live_kind, live_groups, _ = all_outputs(steps[2])["features"]
    assert live_kind == "event_groups"
    live = dict(live_groups)[1][0]
    assert live[0] is not None and live[1] is None
    tail_kind, tail_groups, _ = all_outputs(steps[3])["features"]
    assert tail_kind == "event_groups"
    timestamp, duration, hz, label = dict(tail_groups)[0][0]
    assert timestamp == [0, 0] and duration == live[0] and type(hz[0]) is F32 and label.endswith(" Hz")


def test_recreated_batch(exe, directory):
    settings = [["ext_minor", ["utf8", "м"]], ["nonchord", ["bool", True]]]
    action = ["batch_complete", [], None]
    _, _, _, steps, status = run_case(
        exe, directory, "mir.libfmp.get_chord_labels", settings, [action, ["recreate"], action]
    )
    labels = all_outputs(steps[0])["chord_labels"]
    assert labels[0] == "utf8_vector" and labels[1][12:] == [
        major + "м" for major in labels[1][:12]
    ] + ["N"]
    assert all_outputs(steps[2])["chord_labels"] == labels and status[1] == "ok"


def test_request_errors(exe, directory):
    kind = "mir.librosa.hpss"
    _, _, _, steps, status = run_case(
        exe, directory, kind, [],
        [["reset"], ["batch_complete", [["S", ["float32_tensor", [[1], [0.0]]]]], None]], expected=1
    )
    assert steps == [] and status[:2] == ["request", "invalid_argument"]
    parsed = decode(invoke(exe, "--describe", "mir.nobody.unknown", expected=1).stdout)
    assert parsed[2] is None and parsed[3][:2] == ["describe", "unknown_kind"]


def test_export_replacement(exe, directory):
    request = directory / "export-request.cbor"
    request.write_bytes(encode([
        "mir_reference_request", 1, "mir.libfmp.get_chord_labels", [], [["batch_complete", [], None]]
    ]))
    result = directory / "export-result.cbor"
    result.write_bytes(b"previous report")
    invoke(exe, "--run", request, "--output", result)
    assert decode(result.read_bytes())[-1][1] == "ok"

    blocked = directory / "existing-directory"
    blocked.mkdir()
    retained = blocked / "retained.bin"
    retained.write_bytes(b"keep")
    result = invoke(exe, "--run", request, "--output", blocked, expected=1)
    assert b"output_error" in result.stderr and retained.read_bytes() == b"keep"
    assert not list(directory.glob(".mir-reference-*"))
    original = request.read_bytes()
    invoke(exe, "--run", request, "--output", request, expected=1)
    assert request.read_bytes() == original


SCENARIOS = {
    "complex-nd": test_complex_nd,
    "ragged-and-none": test_ragged_and_none,
    "reset-eof-events": test_reset_eof_events,
    "recreated-batch": test_recreated_batch,
    "request-errors": test_request_errors,
    "export-replacement": test_export_replacement,
}


def main():
    exe = Path(sys.argv[1]).resolve()
    scenario = sys.argv[2]
    if scenario == "catalogue-and-description":
        test_catalogue_and_description(exe)
        return
    with tempfile.TemporaryDirectory(prefix="mir-cli-") as temp:
        SCENARIOS[scenario](exe, Path(temp))


if __name__ == "__main__":
    main()
