#!/usr/bin/env python3
"""
-------------------------------------------------------------
 GameDiary PPSSPP — Coverage Quality Gate Verifier
-------------------------------------------------------------
 Parses lcov tracefiles and enforces quality gates for production
 PPSSPP tracker modules.
"""

import sys
import os
import re
import argparse

EXPECTED_MODULES = [
    "clock_filter.c",
    "clock_provider.c",
    "game_detector.c",
    "journal_consolidator.c",
    "journal_engine.c",
    "journal_migrator.c",
    "journal_serialization.c",
    "persistence_manager.c",
    "recovery_manager.c",
    "rollback_reconciler.c",
    "session_manager.c",
    "tracker_core.c"
]

def parse_coverage_info(info_path):
    if not os.path.exists(info_path):
        print(f"Error: Coverage file not found at {info_path}")
        return None

    with open(info_path, "r", encoding="utf-8", errors="replace") as f:
        content = f.read()

    records = content.split("end_of_record")
    modules = {}

    for r in records:
        sf_match = re.search(r"SF:(.*)", r)
        if not sf_match:
            continue
        filepath = sf_match.group(1).strip()
        filename = os.path.basename(filepath)

        # Lines
        da_matches = re.findall(r"^DA:(\d+),(\d+)", r, re.M)
        total_lines = len(da_matches)
        hit_lines = sum(1 for _, count in da_matches if int(count) > 0)

        # Functions
        fnf_match = re.search(r"FNF:(\d+)", r)
        fnh_match = re.search(r"FNH:(\d+)", r)
        total_fn = int(fnf_match.group(1)) if fnf_match else 0
        hit_fn = int(fnh_match.group(1)) if fnh_match else 0

        # Branches
        brf_matches = re.findall(r"^BRDA:\d+,\d+,\d+,(-|\d+)", r, re.M)
        total_br = len(brf_matches)
        hit_br = sum(1 for count in brf_matches if count != "-" and int(count) > 0)

        modules[filename] = {
            "total_lines": total_lines,
            "hit_lines": hit_lines,
            "line_pct": (hit_lines / total_lines * 100.0) if total_lines > 0 else 100.0,
            "total_fn": total_fn,
            "hit_fn": hit_fn,
            "fn_pct": (hit_fn / total_fn * 100.0) if total_fn > 0 else 100.0,
            "total_br": total_br,
            "hit_br": hit_br,
            "br_pct": (hit_br / total_br * 100.0) if total_br > 0 else 100.0,
        }

    return modules

def main():
    parser = argparse.ArgumentParser(description="PPSSPP Tracker Coverage Quality Gate")
    parser.add_argument("--info", default="ppsspp/tests/coverage_ppsspp.info", help="Path to lcov info file")
    parser.add_argument("--min-line", type=float, default=95.0, help="Minimum overall line coverage percentage")
    parser.add_argument("--min-func", type=float, default=100.0, help="Minimum overall function coverage percentage")
    parser.add_argument("--min-branch", type=float, default=75.0, help="Minimum overall branch coverage percentage")
    args = parser.parse_args()

    print("=====================================================================")
    print("      GameDiary PPSSPP — Coverage Quality Gate Audit")
    print("=====================================================================")

    modules = parse_coverage_info(args.info)
    if not modules:
        sys.exit(1)

    total_lines = sum(m["total_lines"] for m in modules.values())
    total_hit_lines = sum(m["hit_lines"] for m in modules.values())
    overall_line_pct = (total_hit_lines / total_lines * 100.0) if total_lines > 0 else 0.0

    total_fn = sum(m["total_fn"] for m in modules.values())
    total_hit_fn = sum(m["hit_fn"] for m in modules.values())
    overall_fn_pct = (total_hit_fn / total_fn * 100.0) if total_fn > 0 else 0.0

    total_br = sum(m["total_br"] for m in modules.values())
    total_hit_br = sum(m["hit_br"] for m in modules.values())
    overall_br_pct = (total_hit_br / total_br * 100.0) if total_br > 0 else 0.0

    print(f"{'Module':<26} | {'Lines':<14} | {'Functions':<12} | {'Branches':<12}")
    print("-" * 72)
    for name in sorted(modules.keys()):
        m = modules[name]
        l_str = f"{m['hit_lines']}/{m['total_lines']} ({m['line_pct']:.1f}%)"
        f_str = f"{m['hit_fn']}/{m['total_fn']} ({m['fn_pct']:.1f}%)"
        b_str = f"{m['hit_br']}/{m['total_br']} ({m['br_pct']:.1f}%)"
        print(f"{name:<26} | {l_str:<14} | {f_str:<12} | {b_str:<12}")

    print("=" * 72)
    print(f"{'OVERALL TOTALS':<26} | "
          f"{total_hit_lines}/{total_lines} ({overall_line_pct:.2f}%) | "
          f"{total_hit_fn}/{total_fn} ({overall_fn_pct:.2f}%) | "
          f"{total_hit_br}/{total_br} ({overall_br_pct:.2f}%)")
    print("=" * 72)

    # Validate all expected production modules are audited
    missing = [mod for mod in EXPECTED_MODULES if mod not in modules]
    if missing:
        print(f"[FAIL] Missing coverage data for expected modules: {missing}")
        sys.exit(1)

    failed = False
    if overall_line_pct < args.min_line:
        print(f"[FAIL] Overall line coverage {overall_line_pct:.2f}% is below required {args.min_line:.1f}%")
        failed = True
    else:
        print(f"[PASS] Line coverage requirement met ({overall_line_pct:.2f}% >= {args.min_line:.1f}%)")

    if overall_fn_pct < args.min_func:
        print(f"[FAIL] Function coverage {overall_fn_pct:.2f}% is below required {args.min_func:.1f}%")
        failed = True
    else:
        print(f"[PASS] Function coverage requirement met ({overall_fn_pct:.2f}% >= {args.min_func:.1f}%)")

    if overall_br_pct < args.min_branch:
        print(f"[FAIL] Branch coverage {overall_br_pct:.2f}% is below required {args.min_branch:.1f}%")
        failed = True
    else:
        print(f"[PASS] Branch coverage requirement met ({overall_br_pct:.2f}% >= {args.min_branch:.1f}%)")

    if failed:
        print("QUALITY GATE FAILED!")
        sys.exit(1)

    print("QUALITY GATE PASSED: Line, Function, and Branch requirements met across all modules!")
    sys.exit(0)

if __name__ == "__main__":
    main()
