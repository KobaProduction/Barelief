"""Reduce the optional ContextBeatSequence owner callbacks in a comparison report."""

from collections import defaultdict


_PORTS = list(range(14))
_SESSION = ("delivery_epoch", "delivery_revision", "frame_epoch", "frame_graph_revision",
            "producer_epoch", "generation", "source_sequence")
_WINDOW = ("ingress_ticket", "causal_frame_sequence", "causal_frame_ticks", "sequence", "timestamp_ticks")


def _counter(value):
    if isinstance(value, str) and value.isascii() and value.isdecimal() and not value.startswith("0"):
        return int(value)
    return None


def _available(row):
    status = row.get("status")
    return type(status) is int and status == 0 and row.get("available") is True


def _index(rows, key):
    indexed = defaultdict(list)
    for row in rows:
        indexed[row.get(key)].append(row)
    return indexed


def _one(index, key):
    same = index.get(key, [])
    return same[0] if len(same) == 1 else None


def _matched(fields, first, second):
    return all(key in first and key in second and first[key] == second[key] for key in fields)


def _source_start(marker, accepted, packets):
    ticket = marker.get("ingress_ticket")
    source, packet = _one(accepted, ticket), _one(packets, ticket)
    if not _counter(ticket) or source is None or packet is None or not _matched(_SESSION, source, marker):
        return None
    if (source.get("node"), source.get("port")) != (1, 0) or packet.get("ingress_accepted") is not True:
        return None
    count = _counter(source.get("sample_count"))
    begin = source.get("sample_begin")
    if (not count or type(begin) is not int or begin < 0 or count != packet.get("accepted_sample_count")
            or begin != packet.get("sample_begin") or _counter(source.get("sequence")) != packet.get("packet_sequence")):
        return None
    accepted_at = _counter(source.get("monotonic_nanoseconds"))
    offered = _counter(packet.get("ingress_offer_monotonic_nanoseconds"))
    marked = _counter(marker.get("monotonic_nanoseconds"))
    if not all((accepted_at, offered, marked)) or not offered <= accepted_at <= marked:
        return None
    return accepted_at if marker.get("trigger_pcm_acceptance_monotonic_nanoseconds") == str(accepted_at) else None


def _record(window, markers, outputs, accepted, packets):
    result = {"causal_ticket": window, "complete_monotonic_ns": None, "acceptance_to_complete_ns": None,
              "all_ports_available": None, "port_status": None}
    marker = _one(markers, window)
    if marker is None or not _available(marker) or not _counter(marker.get("producer_ticket")):
        return dict(result, reason="unproved_window_marker")
    result.update(window_sequence=marker.get("causal_frame_sequence"), window_ticks=marker.get("causal_frame_ticks"),
                  frame_epoch=marker.get("frame_epoch"), ingress_ticket=marker.get("ingress_ticket"))
    if (not all(_counter(marker.get(k)) for k in _SESSION) or not _counter(marker.get("causal_frame_sequence"))
            or type(marker.get("causal_frame_ticks")) is not int
            or marker.get("sequence") != marker.get("causal_frame_sequence")
            or marker.get("timestamp_ticks") != marker.get("causal_frame_ticks")):
        return dict(result, reason="unproved_window_marker")
    rows = _index(outputs.get(window, []), "port")
    if set(rows) != set(_PORTS) or any(type(port) is not int or len(row) != 1 for port, row in rows.items()):
        return dict(result, reason="missing_or_duplicate_port")
    observed = [rows[port][0] for port in _PORTS]
    producer = _counter(observed[0].get("producer_ticket"))
    if not producer or any(r.get("producer_ticket") != str(producer) or
                           not _matched(_SESSION + _WINDOW, r, marker) for r in observed):
        return dict(result, reason="unproved_context_origin")
    if any(type(r.get("status")) is not int or type(r.get("available")) is not bool for r in observed):
        return dict(result, reason="missing_port_status")
    timestamp = _counter(marker.get("monotonic_nanoseconds"))
    times = [_counter(r.get("monotonic_nanoseconds")) for r in observed]
    if not timestamp or any(t is None or t < timestamp for t in times):
        return dict(result, reason="unproved_callback_order")
    accepted_at = _source_start(marker, accepted, packets)
    if accepted_at is None or any(_available(r) and
                                  r.get("trigger_pcm_acceptance_monotonic_nanoseconds") != str(accepted_at) for r in observed):
        return dict(result, reason="unproved_trigger_acceptance")
    end = max(times)
    return dict(result, complete_monotonic_ns=end, acceptance_to_complete_ns=end - accepted_at,
                all_ports_available=all(map(_available, observed)),
                port_status=[{"port": r["port"], "status": r["status"], "available": r["available"]} for r in observed])


def _unique_windows(markers):
    identities = set()
    for window in markers:
        marker = _one(markers, window)
        if marker is None:
            continue
        fields = _SESSION[:-1] + ("causal_frame_sequence", "causal_frame_ticks")
        key = tuple(marker.get(field) for field in fields)
        if None in key or key in identities:
            return False
        identities.add(key)
    return True


def aubio_context_timing(report):
    """Measure triggering PCM admission to a complete named Context output set."""
    expected = report["telemetry"]["analysis_frames"]
    result = {"expected_windows": expected, "observed_complete": 0, "observed_all_available": 0,
              "unobserved_windows": expected, "rows": []}
    causal = report.get("causal_observation", {})
    scope = causal.get("aubio_context_timing")
    if scope is None:
        return dict(result, reason="timing_scope_not_recorded")
    if (scope.get("family"), scope.get("variant"), scope.get("required_ports")) != ("aubio", "frequency-content", _PORTS):
        return dict(result, reason="invalid_context_scope")
    if (report.get("complete") is not True or causal["counts"]["deliveries_truncated"] or scope["unbound_callbacks"]
            or causal["source_acceptance"]["truncated_callbacks"]):
        return dict(result, reason="incomplete_context_capture")
    owner = scope["owner_node"]
    marker_id = (scope["frame_marker_node"], scope["frame_marker_port"])
    if type(owner) is not int or type(marker_id[0]) is not int or owner <= 0 or marker_id[0] <= 0 or marker_id[0] == owner:
        return dict(result, reason="invalid_context_scope")
    markers = _index((r for r in causal["deliveries"] if (r.get("node"), r.get("port")) == marker_id), "causal_ticket")
    outputs = _index((r for r in causal["deliveries"] if r.get("node") == owner), "causal_ticket")
    if (len(markers) > expected or any(_counter(k) is None for k in markers) or
            not _unique_windows(markers) or (outputs.keys() - markers.keys())):
        return dict(result, reason="unbound_observed_window")
    accepted = _index(causal["source_acceptance"]["records"], "ingress_ticket")
    packets = _index(report["packet_timings"], "ingress_ticket")
    rows = [_record(w, markers, outputs, accepted, packets) for w in sorted(markers, key=int)]
    complete = sum(r["complete_monotonic_ns"] is not None for r in rows)
    ready = sum(r["all_ports_available"] is True for r in rows)
    return dict(result, rows=rows, observed_complete=complete, observed_all_available=ready,
                unobserved_windows=expected - complete)
