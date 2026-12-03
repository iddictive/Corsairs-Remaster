#!/usr/bin/env python3
"""CLI entrypoint for the Corsairs Native Metal 4-tier E2E test suite."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

# Support direct execution (`python3 tools/e2e_perf/run_e2e.py`) as well as `-m`
_REPO_ROOT = Path(__file__).resolve().parents[2]
if str(_REPO_ROOT / "tools") not in sys.path:
    sys.path.insert(0, str(_REPO_ROOT / "tools"))

from e2e_perf.runner import run_dry_run, run_live  # noqa: E402


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--self-test",
        action="store_true",
        help="Run safe unittest suite + read-only/isolated dry-run checks (default)",
    )
    mode.add_argument(
        "--dry-run",
        action="store_true",
        help="Alias for --self-test; never launches or rebuilds metal-engine",
    )
    mode.add_argument(
        "--live",
        action="store_true",
        help="Execute live-app E2E workload sessions against metal-engine",
    )
    parser.add_argument(
        "--tier",
        choices=("1", "2", "3", "4", "all"),
        default="all",
        help="Tier to evaluate (default: all)",
    )
    parser.add_argument("--case", dest="case_id", help="Optional single TestCaseSpec ID to run")
    parser.add_argument("--binary", type=Path, help="Optional explicit metal-engine binary path")
    parser.add_argument("--out-dir", type=Path, help="Optional output directory for report.json/report.md")
    parser.add_argument(
        "--no-unittest",
        action="store_true",
        help="Skip unittest discovery inside --self-test / --dry-run",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.live:
        try:
            payload = run_live(
                tier=args.tier,
                case_id=args.case_id,
                binary=args.binary,
                out_dir=args.out_dir,
            )
        except (RuntimeError, FileNotFoundError, ValueError) as exc:
            print(json.dumps({"mode": "live", "performance_acceptance": False, "error": str(exc)}, indent=2))
            return 2
        print(json.dumps(payload, indent=2))
        return 0 if payload["overall_pass"] else 1

    try:
        payload = run_dry_run(
            tier=args.tier,
            case_id=args.case_id,
            run_unittest=not args.no_unittest,
            out_dir=args.out_dir,
        )
    except ValueError as exc:
        print(json.dumps({"mode": "dry-run", "performance_acceptance": False, "error": str(exc)}, indent=2))
        return 2
    print(json.dumps(payload, indent=2))
    return 0 if payload["overall_pass"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
