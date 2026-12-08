#!/usr/bin/env python3
"""Human-friendly terminal progress bars and quiet subprocess runners for release tools."""
from __future__ import annotations

from collections import deque
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
from typing import Sequence


def _format_duration(seconds: float) -> str:
    total = max(0, int(round(seconds)))
    hours, rem = divmod(total, 3600)
    minutes, secs = divmod(rem, 60)
    if hours:
        return f"{hours:d}:{minutes:02d}:{secs:02d}"
    return f"{minutes:02d}:{secs:02d}"


def format_bytes(num_bytes: float) -> str:
    if num_bytes >= 1024 ** 3:
        return f"{num_bytes / (1024 ** 3):.2f} GiB"
    if num_bytes >= 1024 ** 2:
        return f"{num_bytes / (1024 ** 2):.1f} MiB"
    if num_bytes >= 1024:
        return f"{num_bytes / 1024:.1f} KiB"
    return f"{int(num_bytes)} B"


class ProgressReporter:
    """Renders bounded live progress on TTYs and milestone lines in non-TTY streams."""

    def __init__(
        self,
        label: str,
        *,
        total: float | None = None,
        unit: str = "",
        step: tuple[int, int] | None = None,
    ) -> None:
        self.label = f"[{step[0]}/{step[1]}] {label}" if step else label
        self.total = total if total and total > 0 else None
        self.unit = unit
        self.start = time.monotonic()
        self.is_tty = sys.stdout.isatty() and os.environ.get("TERM", "") != "dumb"
        self._last_draw = 0.0
        self._last_pct_milestone = -10
        self._last_line_len = 0
        self._finished = False
        if not self.is_tty:
            print(f"{self.label}...", flush=True)

    def _bar(self, ratio: float, width: int = 24) -> str:
        ratio = max(0.0, min(1.0, ratio))
        filled = int(round(ratio * width))
        return "[" + "#" * filled + "-" * (width - filled) + "]"

    def _eta(self, current: float, elapsed: float) -> str:
        if not self.total or current <= 0 or elapsed < 1.0:
            return "--:--"
        rate = current / elapsed
        if rate <= 0:
            return "--:--"
        rem = max(0.0, (self.total - current) / rate)
        return _format_duration(rem)

    def update(self, current: float | None = None, *, detail: str = "", force: bool = False) -> None:
        if self._finished:
            return
        now = time.monotonic()
        elapsed = now - self.start
        if self.total and current is not None:
            ratio = max(0.0, min(1.0, current / self.total))
            pct = int(ratio * 100.0)
            if not force:
                if self.is_tty and (now - self._last_draw) < 0.15 and pct < 100:
                    return
                if not self.is_tty and (pct < self._last_pct_milestone + 10) and (now - self._last_draw) < 12.0:
                    return
            self._last_draw = now
            self._last_pct_milestone = (pct // 10) * 10
            eta = self._eta(current, elapsed)
            suffix = f" · {detail}" if detail else ""
            msg = f"{self.label} {self._bar(ratio)} {pct:3d}% ({_format_duration(elapsed)} / ETA {eta}){suffix}"
        else:
            if not force and (now - self._last_draw) < (0.25 if self.is_tty else 10.0):
                return
            self._last_draw = now
            suffix = f" ({detail})" if detail else ""
            msg = f"{self.label} ... {_format_duration(elapsed)}{suffix}"

        if self.is_tty:
            width = max(40, shutil.get_terminal_size((100, 24)).columns - 1)
            clipped = msg[:width]
            pad = max(0, self._last_line_len - len(clipped))
            sys.stdout.write("\r" + clipped + " " * pad)
            sys.stdout.flush()
            self._last_line_len = len(clipped)
        else:
            print("  " + msg, flush=True)

    def finish(self, summary: str = "") -> None:
        if self._finished:
            return
        self._finished = True
        elapsed = _format_duration(time.monotonic() - self.start)
        tail = f" — {summary}" if summary else ""
        line = f"OK {self.label} ({elapsed}){tail}"
        if self.is_tty:
            pad = max(0, self._last_line_len - len(line))
            sys.stdout.write("\r" + line + " " * pad + "\n")
            sys.stdout.flush()
        else:
            print(line, flush=True)


def run_quiet(
    cmd: Sequence[str],
    *,
    label: str = "",
    verbose: bool = False,
    check: bool = True,
) -> subprocess.CompletedProcess[str]:
    """Run a subprocess hiding routine noise unless verbose or failing."""
    if verbose:
        return subprocess.run(list(cmd), check=check, text=True)
    proc = subprocess.run(list(cmd), capture_output=True, text=True)
    if check and proc.returncode != 0:
        detail = "\n".join(part for part in (proc.stdout.strip(), proc.stderr.strip()) if part)
        prefix = f"{label}: " if label else ""
        if detail:
            sys.stderr.write(f"{prefix}command failed ({proc.returncode}): {' '.join(cmd)}\n{detail}\n")
        raise subprocess.CalledProcessError(proc.returncode, cmd, proc.stdout, proc.stderr)
    return proc


def run_hdiutil_with_progress(
    cmd: Sequence[str],
    *,
    label: str,
    step: tuple[int, int] | None = None,
    verbose: bool = False,
) -> None:
    """Run hdiutil with -puppetstrings parsed into a live percentage/ETA bar."""
    if verbose:
        if step:
            print(f"[{step[0]}/{step[1]}] {label}...", flush=True)
        subprocess.run(list(cmd), check=True)
        return

    full_cmd = list(cmd)
    if "-puppetstrings" not in full_cmd:
        full_cmd.append("-puppetstrings")

    reporter = ProgressReporter(label, total=100.0, step=step)
    recent_lines: deque[str] = deque(maxlen=40)
    proc = subprocess.Popen(
        full_cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )
    assert proc.stdout is not None
    percent_re = re.compile(r"PERCENT:([-+]?[0-9]*\.?[0-9]+)")
    for raw in proc.stdout:
        line = raw.strip()
        if not line:
            continue
        m = percent_re.search(line)
        if m:
            pct = float(m.group(1))
            if 0.0 <= pct <= 100.0:
                reporter.update(pct)
            else:
                reporter.update(None, detail="preparing")
        else:
            recent_lines.append(line)
            reporter.update(None)
    code = proc.wait()
    if code != 0:
        reporter.finish("failed")
        if recent_lines:
            sys.stderr.write("\n".join(recent_lines) + "\n")
        raise subprocess.CalledProcessError(code, full_cmd)
    reporter.finish()


def copy_file_with_progress(
    src: Path,
    dst: Path,
    *,
    label: str,
    step: tuple[int, int] | None = None,
) -> None:
    """Copy a large file in chunks while displaying live byte/speed progress."""
    total = src.stat().st_size
    reporter = ProgressReporter(label, total=float(total), step=step)
    copied = 0
    buf_size = 8 * 1024 * 1024
    start = time.monotonic()
    with src.open("rb") as fin, dst.open("wb") as fout:
        while True:
            chunk = fin.read(buf_size)
            if not chunk:
                break
            fout.write(chunk)
            copied += len(chunk)
            elapsed = max(0.001, time.monotonic() - start)
            speed = copied / elapsed
            reporter.update(
                float(copied),
                detail=f"{format_bytes(copied)}/{format_bytes(total)} @ {format_bytes(speed)}/s",
            )
        fout.flush()
        os.fsync(fout.fileno())
    shutil.copystat(src, dst)
    reporter.finish(f"{format_bytes(total)}")
