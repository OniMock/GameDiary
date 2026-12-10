#!/usr/bin/env python3
"""
-------------------------------------------------------------
 GameDiary PPSSPP — Coverage Quality Gate Verifier
-------------------------------------------------------------
 Parses LCOV tracefiles with semantic record merging and enforces
 exhaustive two-tier coverage quality gates for PPSSPP modules.
"""

import argparse
import os
import posixpath
import re
import sys
from typing import Dict, FrozenSet, List, Optional, Set, Tuple

TIER1_MODULES: FrozenSet[str] = frozenset({
    "clock_filter.c",
    "clock_provider.c",
    "game_detector.c",
    "icon_capture.c",
    "input_combo.c",
    "journal_consolidator.c",
    "journal_engine.c",
    "journal_migrator.c",
    "journal_serialization.c",
    "osd_notification.c",
    "persistence_manager.c",
    "plugin_config.c",
    "real_clock.c",
    "recovery_manager.c",
    "rollback_reconciler.c",
    "session_manager.c",
    "tracker_core.c",
    "tracker_db.c",
})

TIER2_THRESHOLDS: Dict[str, Dict[str, float]] = {
    "main.c": {"min_line": 68.0, "min_func": 100.0, "min_branch": 49.0},
    "ppsspp_emu_api.h": {"min_line": 100.0, "min_func": 100.0, "min_branch": 50.0},
}

TIER1_INDIVIDUAL_FLOOR: Dict[str, float] = {
    "min_line": 92.0,
    "min_func": 100.0,
    "min_branch": 65.0,
}

FORBIDDEN_EXACT_NAMES: FrozenSet[str] = frozenset({
    "mock_pspkernel.h",
    "mock_pspkernel.c",
    "test_runner.c",
})


class LcovParseError(ValueError):
    """Raised when an LCOV tracefile contains malformed or inconsistent records."""


def normalize_lcov_path(raw_path: str) -> Tuple[str, str]:
    """Normalize Windows/POSIX, absolute/relative LCOV SF paths to (norm_path, basename)."""
    cleaned = raw_path.strip().replace("\\", "/")
    if not cleaned:
        raise LcovParseError("Empty SF: path encountered")
    # Strip Windows drive prefix (e.g. D:/) for consistent POSIX normalization
    drive = ""
    if len(cleaned) >= 2 and cleaned[1] == ":" and cleaned[0].isalpha():
        drive = cleaned[:2]
        cleaned = cleaned[2:]
    norm = posixpath.normpath(cleaned)
    if norm in ("", ".", "/"):
        raise LcovParseError(f"Invalid SF: path '{raw_path}'")
    base = posixpath.basename(norm)
    if not base or base in (".", ".."):
        raise LcovParseError(f"Invalid basename in SF: path '{raw_path}'")
    return f"{drive}{norm}", base


def is_forbidden_test_or_mock(norm_path: str, basename: str) -> bool:
    """Return True if path belongs to test infrastructure or mocks."""
    lower_path = norm_path.lower()
    lower_base = basename.lower()
    if lower_base in FORBIDDEN_EXACT_NAMES:
        return True
    if lower_base.startswith("test_") or lower_base.startswith("mock_"):
        return True
    parts = [p for p in lower_path.split("/") if p]
    if "tests" in parts or "mock_include" in parts:
        return True
    return False


def _paths_compatible(path_a: str, path_b: str) -> bool:
    """Check whether two normalized paths plausibly refer to the same source file."""
    if path_a == path_b:
        return True
    base_a = posixpath.basename(path_a)
    base_b = posixpath.basename(path_b)
    if base_a != base_b:
        return False
    # Allow relative vs absolute variants as long as parent dir doesn't conflict
    dir_a = posixpath.dirname(path_a).lstrip("./")
    dir_b = posixpath.dirname(path_b).lstrip("./")
    if not dir_a or not dir_b:
        return True
    return dir_a.endswith(dir_b) or dir_b.endswith(dir_a)


def _merge_record_into(target: dict, rec: dict, norm_path: str) -> None:
    """
    Merge duplicate SF records semantically using union-by-identity and max hit count.
    Prevents artificial inflation from summing duplicate execution counts while
    preserving the highest observed coverage per line, function, and branch.
    """
    if not _paths_compatible(target["path"], norm_path):
        raise LcovParseError(
            f"Conflicting paths for module '{posixpath.basename(norm_path)}': "
            f"'{target['path']}' vs '{norm_path}'"
        )

    for ln, cnt in rec["lines"].items():
        target["lines"][ln] = max(target["lines"].get(ln, 0), cnt)

    for fn_name, cnt in rec["funcs"].items():
        target["funcs"][fn_name] = max(target["funcs"].get(fn_name, 0), cnt)

    for br_key, taken in rec["branches"].items():
        prev = target["branches"].get(br_key)
        if prev is None:
            target["branches"][br_key] = taken
        elif taken is not None:
            target["branches"][br_key] = taken if prev is None else max(prev, taken)

    # Track fallback FNF/FNH only when explicit FN/FNDA/FNA records are absent
    if not rec["funcs"] and rec["fnf_summary"] is not None:
        if target["fnf_summary"] is None:
            target["fnf_summary"] = rec["fnf_summary"]
            target["fnh_summary"] = rec["fnh_summary"] or 0
        elif target["fnf_summary"] != rec["fnf_summary"]:
            raise LcovParseError(
                f"Inconsistent FNF summary in duplicate record for '{norm_path}': "
                f"{target['fnf_summary']} vs {rec['fnf_summary']}"
            )
        else:
            target["fnh_summary"] = max(target["fnh_summary"], rec["fnh_summary"] or 0)


def parse_lcov_text(content: str) -> Dict[str, dict]:
    """Parse LCOV tracefile content into normalized per-module coverage dictionaries."""
    if not content or not content.strip():
        raise LcovParseError("LCOV tracefile is empty")

    raw_modules: Dict[str, dict] = {}
    cur: Optional[dict] = None
    saw_end_of_record = False

    for line_no, raw_line in enumerate(content.splitlines(), 1):
        line = raw_line.strip()
        if not line or line.startswith("#") or line.startswith("TN:"):
            continue

        if line.startswith("SF:"):
            if cur is not None:
                raise LcovParseError(f"Line {line_no}: unexpected SF: before end_of_record")
            norm_path, basename = normalize_lcov_path(line[3:])
            cur = {
                "path": norm_path,
                "basename": basename,
                "lines": {},
                "funcs": {},
                "fn_ids": {},
                "branches": {},
                "fnf_summary": None,
                "fnh_summary": None,
                "lf_summary": None,
                "lh_summary": None,
                "brf_summary": None,
                "brh_summary": None,
            }
            continue

        if line == "end_of_record":
            if cur is None:
                raise LcovParseError(f"Line {line_no}: unexpected end_of_record without active SF:")
            saw_end_of_record = True
            # Validate summary consistency if summaries were provided
            if cur["lf_summary"] is not None and cur["lf_summary"] != len(cur["lines"]):
                raise LcovParseError(
                    f"Inconsistent LF summary for '{cur['basename']}': "
                    f"LF={cur['lf_summary']} vs {len(cur['lines'])} DA entries"
                )
            if cur["brf_summary"] is not None and cur["brf_summary"] != len(cur["branches"]):
                raise LcovParseError(
                    f"Inconsistent BRF summary for '{cur['basename']}': "
                    f"BRF={cur['brf_summary']} vs {len(cur['branches'])} BRDA entries"
                )
            if cur["fnf_summary"] is not None and cur["funcs"] and cur["fnf_summary"] != len(cur["funcs"]):
                raise LcovParseError(
                    f"Inconsistent FNF summary for '{cur['basename']}': "
                    f"FNF={cur['fnf_summary']} vs {len(cur['funcs'])} function entries"
                )

            bname = cur["basename"]
            if bname not in raw_modules:
                raw_modules[bname] = {
                    "path": cur["path"],
                    "all_paths": {cur["path"]},
                    "lines": dict(cur["lines"]),
                    "funcs": dict(cur["funcs"]),
                    "branches": dict(cur["branches"]),
                    "fnf_summary": cur["fnf_summary"] if not cur["funcs"] else None,
                    "fnh_summary": cur["fnh_summary"] if not cur["funcs"] else None,
                }
            else:
                raw_modules[bname]["all_paths"].add(cur["path"])
                _merge_record_into(raw_modules[bname], cur, cur["path"])
            cur = None
            continue

        if cur is None:
            raise LcovParseError(f"Line {line_no}: record '{line}' outside SF:/end_of_record block")

        if line.startswith("DA:"):
            parts = line[3:].split(",")
            if len(parts) < 2:
                raise LcovParseError(f"Line {line_no}: malformed DA record '{line}'")
            try:
                ln = int(parts[0])
                cnt = int(parts[1])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid integers in '{line}'") from exc
            if ln <= 0 or cnt < 0:
                raise LcovParseError(f"Line {line_no}: negative/zero line or negative count in '{line}'")
            cur["lines"][ln] = max(cur["lines"].get(ln, 0), cnt)

        elif line.startswith("FN:"):
            parts = line[3:].split(",", 1)
            if len(parts) != 2 or not parts[1].strip():
                raise LcovParseError(f"Line {line_no}: malformed FN record '{line}'")
            try:
                fn_line = int(parts[0])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid line in FN '{line}'") from exc
            if fn_line <= 0:
                raise LcovParseError(f"Line {line_no}: invalid line number in FN '{line}'")
            fn_name = parts[1].strip()
            cur["funcs"].setdefault(fn_name, 0)

        elif line.startswith("FNDA:"):
            parts = line[5:].split(",", 1)
            if len(parts) != 2 or not parts[1].strip():
                raise LcovParseError(f"Line {line_no}: malformed FNDA record '{line}'")
            try:
                cnt = int(parts[0])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid count in FNDA '{line}'") from exc
            if cnt < 0:
                raise LcovParseError(f"Line {line_no}: negative count in FNDA '{line}'")
            fn_name = parts[1].strip()
            cur["funcs"][fn_name] = max(cur["funcs"].get(fn_name, 0), cnt)

        elif line.startswith("FNL:"):
            parts = line[4:].split(",")
            if len(parts) < 2:
                raise LcovParseError(f"Line {line_no}: malformed FNL record '{line}'")
            try:
                idx = int(parts[0])
                fn_line = int(parts[1])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid integers in FNL '{line}'") from exc
            if idx < 0 or fn_line <= 0:
                raise LcovParseError(f"Line {line_no}: invalid values in FNL '{line}'")
            cur["fn_ids"][idx] = fn_line

        elif line.startswith("FNA:"):
            parts = line[4:].split(",", 2)
            if len(parts) != 3 or not parts[2].strip():
                raise LcovParseError(f"Line {line_no}: malformed FNA record '{line}'")
            try:
                idx = int(parts[0])
                cnt = int(parts[1])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid integers in FNA '{line}'") from exc
            if idx < 0 or cnt < 0:
                raise LcovParseError(f"Line {line_no}: negative value in FNA '{line}'")
            fn_name = parts[2].strip()
            cur["funcs"][fn_name] = max(cur["funcs"].get(fn_name, 0), cnt)

        elif line.startswith("FNF:"):
            try:
                cur["fnf_summary"] = int(line[4:])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid FNF '{line}'") from exc

        elif line.startswith("FNH:"):
            try:
                cur["fnh_summary"] = int(line[4:])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid FNH '{line}'") from exc

        elif line.startswith("LF:"):
            try:
                cur["lf_summary"] = int(line[3:])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid LF '{line}'") from exc

        elif line.startswith("LH:"):
            try:
                cur["lh_summary"] = int(line[3:])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid LH '{line}'") from exc

        elif line.startswith("BRDA:"):
            parts = line[5:].split(",")
            if len(parts) != 4:
                raise LcovParseError(f"Line {line_no}: malformed BRDA record '{line}'")
            try:
                ln = int(parts[0])
                blk = int(parts[1])
                br = int(parts[2])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid branch coordinates in '{line}'") from exc
            if ln <= 0 or blk < 0 or br < 0:
                raise LcovParseError(f"Line {line_no}: invalid branch coordinates in '{line}'")
            taken_raw = parts[3]
            if taken_raw == "-":
                taken: Optional[int] = None
            else:
                try:
                    taken = int(taken_raw)
                except ValueError as exc:
                    raise LcovParseError(f"Line {line_no}: invalid branch count in '{line}'") from exc
                if taken < 0:
                    raise LcovParseError(f"Line {line_no}: negative branch count in '{line}'")
            br_key = (ln, blk, br)
            prev = cur["branches"].get(br_key)
            if prev is None:
                cur["branches"][br_key] = taken
            elif taken is not None:
                cur["branches"][br_key] = max(prev, taken)

        elif line.startswith("BRF:"):
            try:
                cur["brf_summary"] = int(line[4:])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid BRF '{line}'") from exc

        elif line.startswith("BRH:"):
            try:
                cur["brh_summary"] = int(line[4:])
            except ValueError as exc:
                raise LcovParseError(f"Line {line_no}: invalid BRH '{line}'") from exc

        elif re.match(r"^(VER|M):", line):
            continue
        else:
            raise LcovParseError(f"Line {line_no}: unrecognized LCOV directive '{line}'")

    if cur is not None:
        raise LcovParseError(f"Incomplete SF: block for '{cur['basename']}' missing end_of_record")
    if not saw_end_of_record or not raw_modules:
        raise LcovParseError("No complete LCOV records found")

    result: Dict[str, dict] = {}
    for bname, data in raw_modules.items():
        total_lines = len(data["lines"])
        hit_lines = sum(1 for cnt in data["lines"].values() if cnt > 0)

        if data["funcs"]:
            total_fn = len(data["funcs"])
            hit_fn = sum(1 for cnt in data["funcs"].values() if cnt > 0)
        elif data["fnf_summary"] is not None:
            total_fn = data["fnf_summary"]
            hit_fn = data["fnh_summary"] or 0
        else:
            total_fn = 0
            hit_fn = 0

        total_br = len(data["branches"])
        hit_br = sum(1 for cnt in data["branches"].values() if cnt is not None and cnt > 0)

        result[bname] = {
            "path": data["path"],
            "all_paths": sorted(data["all_paths"]),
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

    return result


def parse_coverage_info(info_path: str) -> Dict[str, dict]:
    """Read and parse an LCOV tracefile from disk."""
    if not os.path.exists(info_path):
        raise LcovParseError(f"Coverage file not found at {info_path}")
    with open(info_path, "r", encoding="utf-8", errors="replace") as f:
        content = f.read()
    return parse_lcov_text(content)


def _compute_aggregate(modules: Dict[str, dict], names: List[str]) -> dict:
    total_lines = sum(modules[n]["total_lines"] for n in names)
    hit_lines = sum(modules[n]["hit_lines"] for n in names)
    total_fn = sum(modules[n]["total_fn"] for n in names)
    hit_fn = sum(modules[n]["hit_fn"] for n in names)
    total_br = sum(modules[n]["total_br"] for n in names)
    hit_br = sum(modules[n]["hit_br"] for n in names)
    return {
        "total_lines": total_lines,
        "hit_lines": hit_lines,
        "line_pct": (hit_lines / total_lines * 100.0) if total_lines > 0 else 0.0,
        "total_fn": total_fn,
        "hit_fn": hit_fn,
        "fn_pct": (hit_fn / total_fn * 100.0) if total_fn > 0 else 0.0,
        "total_br": total_br,
        "hit_br": hit_br,
        "br_pct": (hit_br / total_br * 100.0) if total_br > 0 else 0.0,
    }


def evaluate_coverage(
    modules: Dict[str, dict],
    min_line: float = 98.0,
    min_func: float = 100.0,
    min_branch: float = 75.0,
    tier1_modules: FrozenSet[str] = TIER1_MODULES,
    tier2_thresholds: Dict[str, Dict[str, float]] = TIER2_THRESHOLDS,
    tier1_individual_floor: Dict[str, float] = TIER1_INDIVIDUAL_FLOOR,
) -> Tuple[bool, List[str], dict]:
    """
    Validate parsed LCOV modules against exhaustive Tier 1 and Tier 2 rules.
    Returns (passed, messages, summary). Never rounds values before comparing.
    """
    messages: List[str] = []
    failed = False

    # 0. Structural tier disjointness check
    overlap = sorted(set(tier1_modules) & set(tier2_thresholds.keys()))
    if overlap:
        messages.append(f"[FAIL] Modules classified in multiple tiers: {overlap}")
        return False, messages, {}

    # 1. Reject any test infrastructure or mock files in production LCOV
    forbidden_present: List[str] = []
    for name, data in sorted(modules.items()):
        for p in data.get("all_paths", [data["path"]]):
            if is_forbidden_test_or_mock(p, name):
                forbidden_present.append(f"{name} ({p})")
                break
    if forbidden_present:
        messages.append(f"[FAIL] Forbidden test/mock files in LCOV output: {forbidden_present}")
        failed = True

    # 2. Check missing mandatory modules
    missing_tier1 = sorted(m for m in tier1_modules if m not in modules)
    missing_tier2 = sorted(m for m in tier2_thresholds if m not in modules)
    if missing_tier1:
        messages.append(f"[FAIL] Missing mandatory Tier 1 modules: {missing_tier1}")
        failed = True
    if missing_tier2:
        messages.append(f"[FAIL] Missing mandatory Tier 2 elements: {missing_tier2}")
        failed = True

    # 3. Reject unknown / unclassified modules
    known = set(tier1_modules) | set(tier2_thresholds.keys())
    unknown = sorted(m for m in modules if m not in known and not any(is_forbidden_test_or_mock(p, m) for p in modules[m].get("all_paths", [modules[m]["path"]])))
    if unknown:
        messages.append(f"[FAIL] Unclassified/unknown modules in LCOV output: {unknown}")
        failed = True

    present_tier1 = sorted(m for m in tier1_modules if m in modules)
    tier1_agg = _compute_aggregate(modules, present_tier1) if present_tier1 else {
        "total_lines": 0, "hit_lines": 0, "line_pct": 0.0,
        "total_fn": 0, "hit_fn": 0, "fn_pct": 0.0,
        "total_br": 0, "hit_br": 0, "br_pct": 0.0,
    }

    # 4. Tier 1 aggregate thresholds (exact unrounded float comparison)
    if not missing_tier1:
        if tier1_agg["line_pct"] < min_line:
            messages.append(
                f"[FAIL] Tier 1 aggregate line coverage {tier1_agg['line_pct']:.4f}% "
                f"is below required {min_line:.2f}%"
            )
            failed = True
        else:
            messages.append(
                f"[PASS] Tier 1 aggregate line coverage: {tier1_agg['line_pct']:.2f}% >= {min_line:.2f}%"
            )

        if tier1_agg["fn_pct"] < min_func:
            messages.append(
                f"[FAIL] Tier 1 aggregate function coverage {tier1_agg['fn_pct']:.4f}% "
                f"is below required {min_func:.2f}%"
            )
            failed = True
        else:
            messages.append(
                f"[PASS] Tier 1 aggregate function coverage: {tier1_agg['fn_pct']:.2f}% >= {min_func:.2f}%"
            )

        if tier1_agg["br_pct"] < min_branch:
            messages.append(
                f"[FAIL] Tier 1 aggregate branch coverage {tier1_agg['br_pct']:.4f}% "
                f"is below required {min_branch:.2f}%"
            )
            failed = True
        else:
            messages.append(
                f"[PASS] Tier 1 aggregate branch coverage: {tier1_agg['br_pct']:.2f}% >= {min_branch:.2f}%"
            )

    # 5. Tier 1 individual floors
    for name in present_tier1:
        m = modules[name]
        if m["line_pct"] < tier1_individual_floor["min_line"]:
            messages.append(
                f"[FAIL] Tier 1 module '{name}' line coverage {m['line_pct']:.4f}% "
                f"< floor {tier1_individual_floor['min_line']:.2f}%"
            )
            failed = True
        if m["fn_pct"] < tier1_individual_floor["min_func"]:
            messages.append(
                f"[FAIL] Tier 1 module '{name}' function coverage {m['fn_pct']:.4f}% "
                f"< floor {tier1_individual_floor['min_func']:.2f}%"
            )
            failed = True
        if m["br_pct"] < tier1_individual_floor["min_branch"]:
            messages.append(
                f"[FAIL] Tier 1 module '{name}' branch coverage {m['br_pct']:.4f}% "
                f"< floor {tier1_individual_floor['min_branch']:.2f}%"
            )
            failed = True

    # 6. Tier 2 individual thresholds
    for name in sorted(tier2_thresholds.keys()):
        if name not in modules:
            continue
        m = modules[name]
        req = tier2_thresholds[name]
        mod_ok = True
        if m["line_pct"] < req["min_line"]:
            messages.append(
                f"[FAIL] Tier 2 element '{name}' line coverage {m['line_pct']:.4f}% "
                f"< {req['min_line']:.2f}%"
            )
            failed = True
            mod_ok = False
        if m["fn_pct"] < req["min_func"]:
            messages.append(
                f"[FAIL] Tier 2 element '{name}' function coverage {m['fn_pct']:.4f}% "
                f"< {req['min_func']:.2f}%"
            )
            failed = True
            mod_ok = False
        if m["br_pct"] < req["min_branch"]:
            messages.append(
                f"[FAIL] Tier 2 element '{name}' branch coverage {m['br_pct']:.4f}% "
                f"< {req['min_branch']:.2f}%"
            )
            failed = True
            mod_ok = False
        if mod_ok:
            messages.append(
                f"[PASS] Tier 2 '{name}': L={m['line_pct']:.2f}% (>={req['min_line']:.1f}%), "
                f"F={m['fn_pct']:.2f}% (>={req['min_func']:.1f}%), "
                f"B={m['br_pct']:.2f}% (>={req['min_branch']:.1f}%)"
            )

    summary = {"tier1_aggregate": tier1_agg, "present_tier1": present_tier1}
    return (not failed), messages, summary


def _print_table(title: str, modules: Dict[str, dict], names: List[str]) -> None:
    print(f"\n--- {title} ---")
    print(f"{'Module':<26} | {'Lines':<17} | {'Functions':<15} | {'Branches':<17}")
    print("-" * 82)
    for name in names:
        m = modules[name]
        l_str = f"{m['hit_lines']}/{m['total_lines']} ({m['line_pct']:.2f}%)"
        f_str = f"{m['hit_fn']}/{m['total_fn']} ({m['fn_pct']:.2f}%)"
        b_str = f"{m['hit_br']}/{m['total_br']} ({m['br_pct']:.2f}%)"
        print(f"{name:<26} | {l_str:<17} | {f_str:<15} | {b_str:<17}")


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="PPSSPP Tracker Coverage Quality Gate")
    parser.add_argument("--info", default="ppsspp/tests/coverage_ppsspp.info", help="Path to lcov info file")
    parser.add_argument("--min-line", type=float, default=98.0, help="Minimum Tier 1 aggregate line coverage percentage")
    parser.add_argument("--min-func", type=float, default=100.0, help="Minimum Tier 1 aggregate function coverage percentage")
    parser.add_argument("--min-branch", type=float, default=75.0, help="Minimum Tier 1 aggregate branch coverage percentage")
    args = parser.parse_args(argv)

    print("==================================================================================")
    print("      GameDiary PPSSPP — Exhaustive Two-Tier Coverage Quality Gate Audit")
    print("==================================================================================")

    try:
        modules = parse_coverage_info(args.info)
    except LcovParseError as exc:
        print(f"[FAIL] LCOV parse error: {exc}")
        return 1

    tier1_present = sorted(m for m in TIER1_MODULES if m in modules)
    tier2_present = sorted(m for m in TIER2_THRESHOLDS if m in modules)
    other_present = sorted(m for m in modules if m not in TIER1_MODULES and m not in TIER2_THRESHOLDS)

    if tier1_present:
        _print_table("Tier 1 — Portable Production Modules (18)", modules, tier1_present)
    if tier2_present:
        _print_table("Tier 2 — PSP Kernel / Integration Elements (2)", modules, tier2_present)
    if other_present:
        _print_table("Unclassified / Forbidden Entries", modules, other_present)

    passed, messages, summary = evaluate_coverage(
        modules,
        min_line=args.min_line,
        min_func=args.min_func,
        min_branch=args.min_branch,
    )

    agg = summary.get("tier1_aggregate", {})
    if agg:
        print("=" * 82)
        print(
            f"{'TIER 1 AGGREGATE':<26} | "
            f"{agg['hit_lines']}/{agg['total_lines']} ({agg['line_pct']:.2f}%) | "
            f"{agg['hit_fn']}/{agg['total_fn']} ({agg['fn_pct']:.2f}%) | "
            f"{agg['hit_br']}/{agg['total_br']} ({agg['br_pct']:.2f}%)"
        )
        print("=" * 82)

    for msg in messages:
        print(msg)

    if not passed:
        print("QUALITY GATE FAILED!")
        return 1

    print("QUALITY GATE PASSED: Tier 1 and Tier 2 requirements met across all modules!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
