#!/usr/bin/env python3
"""APSIS — frame-work budget checker for sdmc:/apsis/frames.csv runs.

THE CONTRACT
------------
The 3DS display refreshes every 16.71 ms (FRAME_MS in source/debug/metrics.c).
A frame whose WALL time lands near double that missed a vsync, and the player
saw a stutter — the failure this whole project is designed to avoid. But wall
time alone cannot say whether a frame was late: a frame that finishes its work
early spends the rest of its period parked in gspWaitForVSync, and that
wait_ms is deliberate pacing against the display, NOT idle waste. A fast
frame and a slow frame can therefore both read ~16.7 ms of wall.

The budget question is asked about WORK time instead — everything the frame
did that was not waiting for the display (metricsEndFrame derives it as dt
minus wait_ms). The design target from PLAN.md is <= 13.00 ms of work per
frame (BUDGET_MS), leaving ~3.7 ms of the 16.71 ms period in reserve, because
the frames that cause drops live in the p99 tail, not the mean. This tool
reads one or more frames.csv logs written by metrics.c, prints per-column
distribution statistics, flags every frame whose work_ms exceeds the budget,
and exits non-zero if any did.

USAGE
-----
    python3 tools/frame_stats.py [--budget MS] [--scene LABEL] FRAMES_CSV [FRAMES_CSV ...]

Exit status: 0 = every frame within budget; 1 = at least one frame over (or a
log carrying zero data rows — absence of data validates nothing, see the red-
check lesson in metricsSampleMemory); 2 = malformed or unreadable input.

DETERMINISM
-----------
Same bytes in, same characters out. Percentiles are nearest-rank, so a
reported figure is always an actual observed frame time rather than an
interpolation between two; columns print in header order, files in argv
order, and nothing consults the clock, the locale or the environment.
"""

import argparse
import csv
import math
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Sequence

# MUST match the fprintf header in metricsLogOpen (source/debug/metrics.c).
BUDGET_COLUMN = "work_ms"
FRAME_COLUMN = "frame"  # an index, not a measurement: excluded from the stats table
REFRESH_MS = 16.71  # FRAME_MS — printed for context only, never compared against


class InputError(Exception):
    """A frames.csv this tool refuses to guess about."""


@dataclass(frozen=True)
class Log:
    path: Path
    header: tuple[str, ...]
    # One entry per data row: its 1-based file line (so an offending frame can
    # be pointed at in the raw log) and its numeric cells.
    rows: tuple[tuple[int, dict[str, float]], ...]


@dataclass(frozen=True)
class ColumnStats:
    name: str
    count: int
    mean: float
    p50: float
    p95: float
    p99: float
    max: float


def load_log(path: Path) -> Log:
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as exc:
        raise InputError(f"{path}: cannot read ({exc})") from exc

    reader = csv.reader(lines)
    try:
        header = next(reader)
    except StopIteration:
        raise InputError(f"{path}: empty file, not even a header") from None

    missing = [c for c in (BUDGET_COLUMN, FRAME_COLUMN) if c not in header]
    if missing:
        raise InputError(
            f"{path}: header lacks {', '.join(repr(c) for c in missing)} "
            f"(got: {','.join(header)}) — is this really a metrics.c frames.csv?"
        )

    rows = []
    for lineno, fields in enumerate(reader, start=2):  # header consumed line 1
        if not fields:
            continue
        if len(fields) != len(header):
            raise InputError(
                f"{path}: line {lineno} has {len(fields)} fields, header has {len(header)}"
            )
        row = {}
        for name, cell in zip(header, fields):
            try:
                value = float(cell)
            except ValueError:
                raise InputError(
                    f"{path}: line {lineno} column {name!r} is not numeric: {cell!r}"
                ) from None
            if not math.isfinite(value):
                raise InputError(
                    f"{path}: line {lineno} column {name!r} is {cell!r}; "
                    "a NaN or inf frame time poisons every statistic downstream"
                )
            row[name] = value
        rows.append((lineno, row))
    return Log(path=path, header=tuple(header), rows=tuple(rows))


def _percentile(ordered: Sequence[float], pct: float) -> float:
    rank = math.ceil(pct / 100.0 * len(ordered))
    return ordered[rank - 1]


def _stats(name: str, values: Sequence[float]) -> ColumnStats:
    ordered = sorted(values)
    return ColumnStats(
        name=name,
        count=len(values),
        mean=sum(values) / len(values),
        p50=_percentile(ordered, 50),
        p95=_percentile(ordered, 95),
        p99=_percentile(ordered, 99),
        max=ordered[-1],
    )


STAT_HEADINGS = ("count", "mean", "p50", "p95", "p99", "max")


def _render_table(measured: Sequence[tuple[str, Sequence[float]]]) -> str:
    rows = []
    for name, values in measured:
        s = _stats(name, values)
        fmt = (lambda v: f"{v:.0f}") if all(v.is_integer() for v in values) else (
            lambda v: f"{v:.3f}"
        )
        rows.append([
            name, str(s.count),
            fmt(s.mean), fmt(s.p50), fmt(s.p95), fmt(s.p99), fmt(s.max),
        ])
    table = [["column", *STAT_HEADINGS], *rows]
    widths = [max(len(row[i]) for row in table) for i in range(len(table[0]))]
    head = "  ".join(h.ljust(w) for h, w in zip(table[0], widths))
    body = "\n".join("  ".join(c.rjust(w) for c, w in zip(r, widths)) for r in rows)
    return f"{head}\n{body}"


def _render_log(log: Log, budget: float) -> tuple[str, bool]:
    lines = [f"--- {log.path} ---"]

    if not log.rows:
        lines.append("no data rows — a header alone cannot validate anything")
        lines.append(f"FAIL - 0 frames checked against the {budget:.2f} ms work budget")
        return "\n".join(lines), True

    measured = [
        (name, [row[name] for _, row in log.rows])
        for name in log.header if name != FRAME_COLUMN
    ]
    lines.append(_render_table(measured))

    over = [(lineno, row) for lineno, row in log.rows if row[BUDGET_COLUMN] > budget]
    lines.append("")
    shown = over[:8]
    for lineno, row in shown:
        lines.append(
            f"  over budget: frame #{row[FRAME_COLUMN]:.0f} (line {lineno}): "
            f"work_ms {row[BUDGET_COLUMN]:.3f}"
        )
    if len(over) > len(shown):
        lines.append(f"  ... and {len(over) - len(shown)} more")

    if over:
        lines.append(
            f"FAIL - {len(over)} of {len(log.rows)} frames exceed the "
            f"{budget:.2f} ms work budget"
        )
    else:
        lines.append(
            f"PASS - all {len(log.rows)} frames within the {budget:.2f} ms work budget"
        )
    return "\n".join(lines), bool(over)


def parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Per-column frame-time statistics and work-budget check for "
            "sdmc:/apsis/frames.csv logs written by source/debug/metrics.c."
        )
    )
    parser.add_argument(
        "csv", nargs="+", type=Path, metavar="FRAMES_CSV",
        help="one or more frames.csv files",
    )
    parser.add_argument(
        "--budget", type=float, default=13.0, metavar="MS",
        help="work_ms ceiling in ms (default: 13.0 = PLAN.md BUDGET_MS)",
    )
    parser.add_argument("--scene", help="label annotating the report (e.g. scene under test)")
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv)

    banner = "APSIS frame-work budget check"
    if args.scene:
        banner += f" - scene: {args.scene}"

    try:
        logs = [load_log(p) for p in args.csv]
    except InputError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    print(banner)
    print(f"contract: work_ms <= {args.budget:.2f} ms of the {REFRESH_MS:.2f} ms refresh")
    print()

    budget_breached = False
    total_frames = 0
    blocks = []
    for log in logs:
        block, failed = _render_log(log, args.budget)
        blocks.append(block)
        budget_breached |= failed
        total_frames += len(log.rows)

    print("\n\n".join(blocks))
    if len(logs) > 1:
        verdict = "FAIL" if budget_breached else "PASS"
        print(f"\noverall: {verdict} - {len(logs)} file(s), {total_frames} frame(s)")
    return 1 if budget_breached else 0


if __name__ == "__main__":
    sys.exit(main())
