"""Render the measured comparison errors for each named MIR operation."""
from collections import defaultdict
from pathlib import Path
import math


def measures(field, value):
    if not isinstance(value, dict):
        return
    if "passed" in value:
        yield field, value
    for name, child in value.items():
        if isinstance(child, dict):
            yield from measures(f"{field}.{name}", child)


def measurement_rows(rows):
    for row in rows:
        comparison = row["comparison"]
        metrics = comparison_metrics(comparison)
        for name, value in metrics.items():
            for field, record in measures(name, value):
                if "max_absolute_error" in record or "mismatches" in record:
                    yield row["id"], field, record


def comparison_metrics(comparison):
    evidence = comparison.get("evidence", {})
    for key in ("comparison", "fields"):
        if isinstance(evidence.get(key), dict):
            return evidence[key]
    return comparison.get("outputs", {})


def render_error_table(axis, measurements):
    axis.axis("off")
    grid = []
    for case, field, record in measurements:
        error = record.get("max_absolute_error")
        formatted = "-" if error is None else f"{error:.9g}"
        grid.append([case, field, formatted, str(record.get("mismatches", "–")),
                     str(record.get("nonfinite_mismatches", "–"))])
    if not grid:
        axis.text(.02, .85, "No comparable numeric samples were recorded.", transform=axis.transAxes)
        return
    table = axis.table(cellText=grid,
                       colLabels=["Fixture", "Output", "Max absolute error", "Mismatches", "Nonfinite"],
                       cellLoc="left", colLoc="left", loc="center", colWidths=[.38, .26, .16, .10, .10])
    table.auto_set_font_size(False)
    table.set_fontsize(8)
    table.scale(1, 1.22)


def render_error_axis(axis, measurements):
    finite = [(field, record["max_absolute_error"])
              for _, field, record in measurements
              if isinstance(record.get("max_absolute_error"), (float, int))
              and math.isfinite(record["max_absolute_error"])]
    if not finite:
        axis.axis("off")
        return
    bars = sorted(finite, key=lambda item: item[1], reverse=True)[:12]
    axis.barh([name for name, _ in bars][::-1], [value for _, value in bars][::-1], color="#246b94")
    axis.set_xlabel("Maximum absolute error in original units (largest 12 measurements)")
    if all(value == 0 for _, value in bars):
        axis.text(.98, .08, "All displayed errors are exactly zero",
                  transform=axis.transAxes, ha="right", va="bottom")
        axis.set_xlim(0, 1)
        axis.set_xticks([0])


def plot_results(report, destination: Path):
    import matplotlib

    matplotlib.use("Agg", force=True)
    from matplotlib.backends.backend_pdf import PdfPages
    import matplotlib.pyplot as plt

    groups = defaultdict(list)
    for item in report["results"]:
        groups[item["kind"]].append(item)
    with PdfPages(destination) as pdf:
        for kind, rows in groups.items():
            metrics = list(measurement_rows(rows))
            for start in range(0, max(len(metrics), 1), 22):
                segment = metrics[start:start + 22]
                figure, axes = plt.subplots(2, 1, figsize=(12, 9),
                                            gridspec_kw={"height_ratios": [1, 2]})
                statuses = ", ".join(f'{row["id"]}: {row["status"]}' for row in rows)
                figure.suptitle(kind, fontsize=15, x=.02, ha="left")
                figure.text(.02, .925, statuses[:250], fontsize=8, wrap=True)
                render_error_axis(axes[0], segment)
                render_error_table(axes[1], segment)
                figure.tight_layout(rect=(.02, .02, .98, .90))
                pdf.savefig(figure, bbox_inches="tight")
                plt.close(figure)



def plot_overview(report, destination: Path):
    """Compact review of the saved observations without launching a producer."""
    import matplotlib

    matplotlib.use("Agg", force=True)
    from matplotlib.backends.backend_pdf import PdfPages
    import matplotlib.pyplot as plt

    with PdfPages(destination, metadata={"Title": "MIR pinned source comparisons"}) as pdf:
        overview_page(plt, pdf, report)
        for library, rows in report["numeric_groups"].items():
            family_page(plt, pdf, library, rows)


def overview_page(plt, pdf, report):
    groups = report["public_library_coverage"]
    names = list(groups)
    figure, ax = plt.subplots(figsize=(12, 6))
    passed = [groups[name]["positive"] for name in names]
    pending = [groups[name]["total"] - groups[name]["positive"] for name in names]
    ax.barh(names, passed, label="Numeric evidence", color="#246b94")
    ax.barh(names, pending, left=passed, label="Blocked", color="#bf4f34")
    ax.invert_yaxis()
    ax.set_xlabel("Public registered identifiers")
    ax.set_title("MIR: pinned-original evidence by library")
    ax.legend(loc="lower right")
    figure.text(.11, .035, report["scope_caption"], fontsize=8)
    figure.tight_layout(rect=(0, .075, 1, 1))
    pdf.savefig(figure)
    plt.close(figure)


def family_page(plt, pdf, library, rows):
    measurements = list(measurement_rows(rows))
    available = [item for item in measurements if item[2].get("max_absolute_error") is not None]
    ranked = sorted(available, key=lambda entry: entry[2]["max_absolute_error"], reverse=True)
    segment = ranked[:12] if available else measurements[:12]
    figure, axes = plt.subplots(2, 1, figsize=(12, 7), gridspec_kw={"height_ratios": [1, 2]})
    figure.suptitle(library, x=.04, ha="left", fontsize=16)
    passed = sum(row["status"] == "PASS" for row in rows)
    caption = f"{passed}/{len(rows)} fixtures pass. Showing up to 12 recorded measurements."
    figure.text(.04, .90, caption, fontsize=9)
    render_error_axis(axes[0], segment)
    render_error_table(axes[1], segment)
    figure.tight_layout(rect=(.03, .02, .99, .86))
    pdf.savefig(figure)
    plt.close(figure)
