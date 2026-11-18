#!/usr/bin/env python3
"""Negative probes for interaction XFAIL registration and setup isolation."""
import contextlib
import io
import pathlib
import runpy
import shutil
import sys
import tempfile
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parent.parent


class InlineRegistryTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="interaction-registry-")
        self.addCleanup(self.temporary.cleanup)
        self.root = pathlib.Path(self.temporary.name)
        self.data = self.root / "test/data"
        self.data.mkdir(parents=True)
        for name in ("known-defects.tsv", "interaction-contracts.tsv", "doc_smoke.tsv"):
            shutil.copy2(ROOT / "test/data" / name, self.data / name)
        shutil.copytree(ROOT / "test/example/ERB", self.root / "test/example/ERB")
        shutil.copytree(ROOT / "test/interaction", self.root / "test/interaction")
        # C# evidence is read-only; preserve real evidence rather than fabricate it.
        (self.root / "emuera.em").symlink_to(ROOT / "emuera.em", target_is_directory=True)
        self.main = runpy.run_path(str(ROOT / "test/gen_known_defects.py"))["main"]
        self.main.__globals__.update(ROOT=self.root, DATA=self.data,
                                    REGISTRY=self.data / "known-defects.tsv",
                                    MANIFEST=self.data / "doc_smoke.tsv")

    def gate(self, diagnostic):
        output = io.StringIO()
        with mock.patch.object(sys, "argv", ["gen_known_defects.py", "--check"]), contextlib.redirect_stdout(output):
            status = self.main()
        self.assertEqual(status, 1, output.getvalue())
        self.assertIn(diagnostic, output.getvalue())

    def test_deleting_both_registrations_leaves_unregistered_call(self):
        for name in ("interaction-contracts.tsv", "known-defects.tsv"):
            path = self.data / name
            path.write_text("\n".join(line for line in path.read_text().splitlines()
                                      if "WAIT_PRESERVES_2468" not in line.split("\t")) + "\n")
        # An active XFAIL must remain registered even if both TSV rows are deleted.
        path = self.root / "test/example/ERB/13_INPUT.ERB"
        path.write_text(path.read_text().replace('CALL ASSERT_EQ, FIX_N, 2468, @"WAIT_PRESERVES_2468"',
                                                 'CALL ASSERT_INTERACTION_XEQ, FIX_N, 2468, @"WAIT_PRESERVES_2468"'))
        self.gate("inline XFAIL 未登记到 interaction-contracts.tsv @inline: 组13/WAIT_PRESERVES_2468")

    def test_wrong_group(self):
        path = self.data / "interaction-contracts.tsv"
        path.write_text(path.read_text().replace("11\tWAIT_PRESERVES_2468", "16\tWAIT_PRESERVES_2468"))
        self.gate("inline 值断言组号不符: WAIT_PRESERVES_2468")

    def test_duplicate_call(self):
        path = self.root / "test/example/ERB/13_INPUT.ERB"
        path.write_text(path.read_text() + '\nCALL ASSERT_EQ, FIX_N, 2468, @"WAIT_PRESERVES_2468"\n')
        self.gate("重复 inline 值断言 WAIT_PRESERVES_2468")

    def test_duplicate_contract(self):
        path = self.data / "interaction-contracts.tsv"
        row = next(line for line in path.read_text().splitlines() if line.startswith("11\tWAIT_PRESERVES_2468\t"))
        path.write_text(path.read_text() + row + "\n")
        self.gate("重复契约名称 WAIT_PRESERVES_2468")

    def test_inline_xfail_call_without_reason(self):
        path = self.root / "test/example/ERB/13_INPUT.ERB"
        path.write_text(path.read_text().replace('CALL ASSERT_EQ, FIX_N, 2468, @"WAIT_PRESERVES_2468"',
                                                 'CALL ASSERT_INTERACTION_XEQ, FIX_N, 2468, @"WAIT_PRESERVES_2468"'))
        self.gate("inline XFAIL 调用必须登记 xfail 原因")

    def test_missing_passing_assertion(self):
        path = self.root / "test/example/ERB/13_INPUT.ERB"
        path.write_text("\n".join(line for line in path.read_text().splitlines()
                                  if 'CALL ASSERT_EQ, FIX_N, 2468, @"WAIT_PRESERVES_2468"' not in line) + "\n")
        self.gate("缺少具名夹具断言")

    def test_passing_inline_contracts_are_valid(self):
        output = io.StringIO()
        with mock.patch.object(sys, "argv", ["gen_known_defects.py", "--check"]), contextlib.redirect_stdout(output):
            self.assertEqual(self.main(), 0, output.getvalue())


class MouseSetupTests(unittest.TestCase):
    def run_contract(self, output):
        main = runpy.run_path(str(ROOT / "test/run_interaction_contracts.py"))["main"]
        with tempfile.TemporaryDirectory(prefix="mouse-setup-") as directory:
            root = pathlib.Path(directory)
            (root / "test/data").mkdir(parents=True)
            (root / "CSV").mkdir()
            shutil.copytree(ROOT / "test/interaction/15", root / "test/interaction/15")
            row = next(line for line in (ROOT / "test/data/interaction-contracts.tsv").read_text().splitlines()
                       if line.startswith("15\tMOUSEB_"))
            # Exercise the generic XFAIL guard with an explicitly historical fixture,
            # independent of whether the real contract has since been fixed.
            fields = row.split("\t")
            fields[4] = "xfail: historical missing MOUSEB"
            (root / "test/data/interaction-contracts.tsv").write_text("\t".join(fields) + "\n")
            main.__globals__["ROOT"] = root
            result = mock.Mock(returncode=0, stdout=output)
            captured = io.StringIO()
            with mock.patch.object(sys, "argv", ["runner", "test_cli", str(root), "13"]), \
                    mock.patch("subprocess.run", return_value=result), contextlib.redirect_stdout(captured):
                status = main()
            return status, captured.getvalue()

    @staticmethod
    def injection_passes():
        return "\n".join(f"[PASS] MOUSEB_INJECTED_SLOT{i}_{v}" for i, v in enumerate((1, 10, 10, 1, 0))) + "\n"

    def test_missing_api_after_verified_injection_is_xfail(self):
        status, output = self.run_contract(self.injection_passes() + "[era.error] 未定义的函数 MOUSEB\n执行出错\n")
        self.assertEqual(status, 0, output)
        self.assertIn("[XFAIL] MOUSEB_PRIMITIVE_NO_HOVER_EMPTY", output)

    def test_wrong_injection_cannot_hide_behind_missing_api(self):
        status, output = self.run_contract("[FAIL] MOUSEB_INJECTED_SLOT0_1: value mismatch\n[era.error] 未定义的函数 MOUSEB\n")
        self.assertEqual(status, 1, output)
        self.assertIn("injection/setup assertion failed", output)

    def test_missing_injection_proof_cannot_be_xfail(self):
        status, output = self.run_contract("[era.error] 未定义的函数 MOUSEB\n")
        self.assertEqual(status, 1, output)
        self.assertNotIn("[XFAIL]", output)

    def test_unrelated_failure_cannot_hide_behind_contract_mismatch(self):
        status, output = self.run_contract(self.injection_passes() +
                                          "[FAIL] SETUP: unexpected\n[FAIL] MOUSEB_PRIMITIVE_NO_HOVER_EMPTY: value mismatch\n")
        self.assertEqual(status, 1, output)
        self.assertNotIn("[XFAIL]", output)


if __name__ == "__main__":
    unittest.main()
