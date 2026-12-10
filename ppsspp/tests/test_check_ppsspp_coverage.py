#!/usr/bin/env python3
"""
Unit tests for .github/scripts/check_ppsspp_coverage.py
Covers LCOV parsing, semantic SF merging, path normalization, exhaustive
two-tier classification, threshold enforcement, and unrounded comparisons.
"""

import os
import sys
import tempfile
import unittest

SCRIPT_DIR = os.path.abspath(
    os.path.join(os.path.dirname(__file__), "..", "..", ".github", "scripts")
)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import check_ppsspp_coverage as verifier  # noqa: E402


def _make_record(
    sf_path: str,
    lines=None,
    funcs_fn_fnda=None,
    funcs_fna=None,
    branches=None,
) -> str:
    parts = [f"SF:{sf_path}"]
    if funcs_fn_fnda:
        for idx, (name, cnt) in enumerate(funcs_fn_fnda, 1):
            parts.append(f"FN:{idx},{name}")
            parts.append(f"FNDA:{cnt},{name}")
    if funcs_fna:
        for idx, (name, cnt) in enumerate(funcs_fna, 0):
            parts.append(f"FNL:{idx},{idx + 1}")
            parts.append(f"FNA:{idx},{cnt},{name}")
    if branches:
        for ln, blk, br, taken in branches:
            parts.append(f"BRDA:{ln},{blk},{br},{taken}")
    if lines:
        for ln, cnt in lines:
            parts.append(f"DA:{ln},{cnt}")
    parts.append("end_of_record")
    return "\n".join(parts) + "\n"


def _full_passing_lcov(overrides=None) -> str:
    overrides = overrides or {}
    blocks = []
    for mod in sorted(verifier.TIER1_MODULES):
        if mod in overrides:
            if overrides[mod] is not None:
                blocks.append(overrides[mod])
            continue
        blocks.append(
            _make_record(
                f"/work/ppsspp/src/{mod}",
                lines=[(i, 1) for i in range(1, 101)],
                funcs_fna=[("fn_a", 1), ("fn_b", 1)],
                branches=[(1, 0, 0, "1"), (1, 0, 1, "1"), (2, 0, 0, "1"), (2, 0, 1, "1")],
            )
        )
    if "main.c" in overrides:
        if overrides["main.c"] is not None:
            blocks.append(overrides["main.c"])
    else:
        blocks.append(
            _make_record(
                "/work/ppsspp/src/main.c",
                lines=[(i, 1 if i <= 70 else 0) for i in range(1, 101)],
                funcs_fna=[("main_fn", 1)],
                branches=[(1, 0, 0, "1"), (1, 0, 1, "0")],
            )
        )
    if "ppsspp_emu_api.h" in overrides:
        if overrides["ppsspp_emu_api.h"] is not None:
            blocks.append(overrides["ppsspp_emu_api.h"])
    else:
        blocks.append(
            _make_record(
                "/work/ppsspp/include/ppsspp_emu_api.h",
                lines=[(1, 1), (2, 1), (3, 1)],
                funcs_fna=[("emu_fn", 1)],
                branches=[(1, 0, 0, "1"), (1, 0, 1, "0")],
            )
        )
    return "".join(blocks)


class TestLcovParser(unittest.TestCase):
    def test_valid_lcov_and_no_function_records(self):
        lcov = _make_record(
            "ppsspp/src/persistence_manager.c",
            lines=[(1, 1), (2, 0)],
            branches=[(1, 0, 0, "1"), (1, 0, 1, "-")],
        )
        parsed = verifier.parse_lcov_text(lcov)
        self.assertIn("persistence_manager.c", parsed)
        m = parsed["persistence_manager.c"]
        self.assertEqual(m["hit_lines"], 1)
        self.assertEqual(m["total_lines"], 2)
        self.assertEqual(m["total_fn"], 0)
        self.assertEqual(m["fn_pct"], 100.0)
        self.assertEqual(m["hit_br"], 1)
        self.assertEqual(m["total_br"], 2)

    def test_duplicate_sf_records_union_without_double_counting(self):
        rec1 = _make_record(
            "ppsspp/src/clock_filter.c",
            lines=[(10, 1), (11, 0)],
            funcs_fn_fnda=[("cf_init", 1), ("cf_step", 0)],
            branches=[(10, 0, 0, "1"), (10, 0, 1, "0")],
        )
        rec2 = _make_record(
            "/work/ppsspp/src/clock_filter.c",
            lines=[(10, 1), (11, 2)],
            funcs_fn_fnda=[("cf_init", 1), ("cf_step", 3)],
            branches=[(10, 0, 0, "1"), (10, 0, 1, "2")],
        )
        parsed = verifier.parse_lcov_text(rec1 + rec2)
        m = parsed["clock_filter.c"]
        self.assertEqual(m["hit_lines"], 2)
        self.assertEqual(m["total_lines"], 2)
        self.assertEqual(m["hit_fn"], 2)
        self.assertEqual(m["total_fn"], 2)
        self.assertEqual(m["hit_br"], 2)
        self.assertEqual(m["total_br"], 2)

    def test_fn_fnda_and_fna_supported(self):
        rec_a = _make_record(
            "src/real_clock.c",
            lines=[(1, 1)],
            funcs_fn_fnda=[("rc_a", 2), ("rc_b", 0)],
        )
        rec_b = _make_record(
            "src/clock_provider.c",
            lines=[(1, 1)],
            funcs_fna=[("cp_a", 0), ("cp_b", 5)],
        )
        parsed = verifier.parse_lcov_text(rec_a + rec_b)
        self.assertEqual(parsed["real_clock.c"]["hit_fn"], 1)
        self.assertEqual(parsed["real_clock.c"]["total_fn"], 2)
        self.assertEqual(parsed["clock_provider.c"]["hit_fn"], 1)
        self.assertEqual(parsed["clock_provider.c"]["total_fn"], 2)

    def test_windows_posix_absolute_relative_and_similar_names(self):
        rec_win = _make_record(r"D:\repo\ppsspp\src\clock_filter.c", lines=[(1, 1)])
        rec_rel = _make_record("../src/clock_filter.c", lines=[(2, 1)])
        rec_sim = _make_record("/work/ppsspp/src/clock_filter_extra.c", lines=[(1, 1)])
        parsed = verifier.parse_lcov_text(rec_win + rec_rel + rec_sim)
        self.assertIn("clock_filter.c", parsed)
        self.assertIn("clock_filter_extra.c", parsed)
        self.assertEqual(parsed["clock_filter.c"]["total_lines"], 2)
        self.assertEqual(parsed["clock_filter_extra.c"]["total_lines"], 1)

    def test_duplicate_branches_and_duplicate_function_ids_in_record(self):
        lcov = (
            "SF:ppsspp/src/icon_capture.c\n"
            "FN:10,ic_run\n"
            "FN:10,ic_run\n"
            "FNDA:0,ic_run\n"
            "FNDA:4,ic_run\n"
            "BRDA:12,0,0,0\n"
            "BRDA:12,0,0,2\n"
            "DA:12,1\n"
            "end_of_record\n"
        )
        parsed = verifier.parse_lcov_text(lcov)
        m = parsed["icon_capture.c"]
        self.assertEqual(m["total_fn"], 1)
        self.assertEqual(m["hit_fn"], 1)
        self.assertEqual(m["total_br"], 1)
        self.assertEqual(m["hit_br"], 1)

    def test_incomplete_and_malformed_records_fail(self):
        with self.assertRaises(verifier.LcovParseError):
            verifier.parse_lcov_text("SF:ppsspp/src/main.c\nDA:1,1\n")
        with self.assertRaises(verifier.LcovParseError):
            verifier.parse_lcov_text("SF:ppsspp/src/main.c\nDA:bad,1\nend_of_record\n")
        with self.assertRaises(verifier.LcovParseError):
            verifier.parse_lcov_text("SF:ppsspp/src/main.c\nUNKNOWN:123\nend_of_record\n")
        with self.assertRaises(verifier.LcovParseError):
            verifier.parse_lcov_text("DA:1,1\nend_of_record\n")


class TestClassificationAndThresholds(unittest.TestCase):
    def test_all_expected_present_passes(self):
        modules = verifier.parse_lcov_text(_full_passing_lcov())
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertTrue(ok, "\n".join(msgs))

    def test_missing_tier1_module_fails(self):
        modules = verifier.parse_lcov_text(_full_passing_lcov({"tracker_db.c": None}))
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Missing mandatory Tier 1" in m for m in msgs))

    def test_missing_tier2_element_fails(self):
        modules = verifier.parse_lcov_text(_full_passing_lcov({"ppsspp_emu_api.h": None}))
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Missing mandatory Tier 2" in m for m in msgs))

    def test_unknown_module_fails(self):
        extra = _make_record("/work/ppsspp/src/new_unclassified.c", lines=[(1, 1)])
        modules = verifier.parse_lcov_text(_full_passing_lcov() + extra)
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Unclassified/unknown modules" in m for m in msgs))

    def test_module_in_two_tiers_fails(self):
        modules = verifier.parse_lcov_text(_full_passing_lcov())
        bad_tier2 = dict(verifier.TIER2_THRESHOLDS)
        bad_tier2["clock_filter.c"] = {"min_line": 90.0, "min_func": 100.0, "min_branch": 60.0}
        ok, msgs, _ = verifier.evaluate_coverage(modules, tier2_thresholds=bad_tier2)
        self.assertFalse(ok)
        self.assertTrue(any("multiple tiers" in m for m in msgs))

    def test_mock_present_fails(self):
        mock = _make_record("/work/ppsspp/include/mock_pspkernel.h", lines=[(1, 1)])
        modules = verifier.parse_lcov_text(_full_passing_lcov() + mock)
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Forbidden test/mock files" in m for m in msgs))

    def test_test_file_present_fails(self):
        test_file = _make_record("/work/ppsspp/tests/test_tracker_core.c", lines=[(1, 1)])
        modules = verifier.parse_lcov_text(_full_passing_lcov() + test_file)
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Forbidden test/mock files" in m for m in msgs))

    def test_tier1_aggregate_failures(self):
        # Drop line coverage across modules below 98% while keeping individual >= 92%
        overrides = {
            mod: _make_record(
                f"/work/ppsspp/src/{mod}",
                lines=[(i, 1 if i <= 95 else 0) for i in range(1, 101)],
                funcs_fna=[("fn_a", 1)],
                branches=[(1, 0, 0, "1"), (1, 0, 1, "1"), (2, 0, 0, "1"), (2, 0, 1, "1")],
            )
            for mod in sorted(verifier.TIER1_MODULES)
        }
        modules = verifier.parse_lcov_text(_full_passing_lcov(overrides))
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Tier 1 aggregate line coverage" in m for m in msgs))

        # Function coverage below 100%
        overrides_fn = {
            "tracker_db.c": _make_record(
                "/work/ppsspp/src/tracker_db.c",
                lines=[(i, 1) for i in range(1, 101)],
                funcs_fna=[("fn_a", 1), ("fn_b", 0)],
                branches=[(1, 0, 0, "1"), (1, 0, 1, "1")],
            )
        }
        modules = verifier.parse_lcov_text(_full_passing_lcov(overrides_fn))
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Tier 1 aggregate function coverage" in m for m in msgs))

        # Branch coverage below 75%
        overrides_br = {
            mod: _make_record(
                f"/work/ppsspp/src/{mod}",
                lines=[(i, 1) for i in range(1, 101)],
                funcs_fna=[("fn_a", 1)],
                branches=[
                    (1, 0, 0, "1"), (1, 0, 1, "1"), (2, 0, 0, "1"),
                    (2, 0, 1, "1"), (3, 0, 0, "1"), (3, 0, 1, "1"),
                    (4, 0, 0, "1"), (4, 0, 1, "0"), (5, 0, 0, "0"), (5, 0, 1, "0"),
                ],
            )
            for mod in sorted(verifier.TIER1_MODULES)
        }
        modules = verifier.parse_lcov_text(_full_passing_lcov(overrides_br))
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Tier 1 aggregate branch coverage" in m for m in msgs))

    def test_tier1_individual_floor_violated_fails(self):
        overrides = {
            "tracker_db.c": _make_record(
                "/work/ppsspp/src/tracker_db.c",
                lines=[(i, 1 if i <= 91 else 0) for i in range(1, 101)],
                funcs_fna=[("fn_a", 1)],
                branches=[(1, 0, 0, "1"), (1, 0, 1, "1")],
            )
        }
        modules = verifier.parse_lcov_text(_full_passing_lcov(overrides))
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Tier 1 module 'tracker_db.c' line coverage" in m for m in msgs))

    def test_tier2_below_limit_fails(self):
        overrides = {
            "main.c": _make_record(
                "/work/ppsspp/src/main.c",
                lines=[(i, 1 if i <= 67 else 0) for i in range(1, 101)],
                funcs_fna=[("main_fn", 1)],
                branches=[(1, 0, 0, "1"), (1, 0, 1, "0")],
            )
        }
        modules = verifier.parse_lcov_text(_full_passing_lcov(overrides))
        ok, msgs, _ = verifier.evaluate_coverage(modules)
        self.assertFalse(ok)
        self.assertTrue(any("Tier 2 element 'main.c' line coverage" in m for m in msgs))

    def test_no_rounding_cheat_near_thresholds(self):
        # Construct 97.99% aggregate lines (rounds to 98.0% at 1 decimal, must still FAIL!)
        # 18 modules * 100 lines = 1800 lines -> 1763/1800 = 97.9444%, or use 1 module with 10000 lines:
        # 17 modules * 100 = 1700 (all hit), 1 module * 8300 = 8300 -> total 10000 lines, 9799 hit = 97.99%
        overrides = {
            "tracker_core.c": _make_record(
                "/work/ppsspp/src/tracker_core.c",
                lines=[(i, 1 if i <= 8099 else 0) for i in range(1, 8301)],
                funcs_fna=[("fn_a", 1)],
                branches=[(1, 0, 0, "1"), (1, 0, 1, "1")],
            )
        }
        modules = verifier.parse_lcov_text(_full_passing_lcov(overrides))
        ok, msgs, summary = verifier.evaluate_coverage(modules)
        self.assertAlmostEqual(summary["tier1_aggregate"]["line_pct"], 97.99, places=4)
        self.assertFalse(ok)
        self.assertTrue(any("97.9900% is below required 98.00%" in m for m in msgs))

    def test_cli_main_roundtrip_on_temp_file(self):
        with tempfile.NamedTemporaryFile("w", suffix=".info", delete=False, encoding="utf-8") as tf:
            tf.write(_full_passing_lcov())
            tmp_path = tf.name
        try:
            rc = verifier.main(["--info", tmp_path, "--min-line", "98.0", "--min-func", "100.0", "--min-branch", "75.0"])
            self.assertEqual(rc, 0)
        finally:
            os.remove(tmp_path)


if __name__ == "__main__":
    unittest.main()
