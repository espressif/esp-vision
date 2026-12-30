# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

"""Regression checks for the async media SPI LCD build gate."""

import importlib.util
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "spi_bus_lock_admission", ROOT / "tools/ci/check_spi_bus_lock_admission.py"
)
admission = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(admission)


FIXED_BG_EXIT_CORE = r"""
static inline bool bg_exit_core(spi_bus_lock_t *lock, bool wip, BaseType_t *do_yield)
{
    bool ret;
    uint32_t status = lock_status_fetch(lock);
    if (lock->acquiring_dev) {
        ret = true;
    } else {
        if (status & BG_MASK) {
            ret = false;
        } else if (status & LOCK_MASK) {
            spi_bus_lock_dev_t *desired_dev = NULL;
            bool bg_yield = schedule_core(lock, status, &desired_dev);
            BUS_LOCK_DEBUG_EXECUTE_CHECK(bg_yield);
            BUS_LOCK_DEBUG_EXECUTE_CHECK(desired_dev);
            BUS_LOCK_DEBUG_EXECUTE_CHECK(lock->acquiring_dev == desired_dev);
            resume_dev_in_isr(lock->acquiring_dev, do_yield);
            ret = true;
        } else {
            ret = true;
        }
    }
    return ret;
}
"""

UNFIXED_BG_EXIT_CORE = r"""
static inline bool bg_exit_core(spi_bus_lock_t *lock, bool wip, BaseType_t *do_yield)
{
    bool ret;
    uint32_t status = lock_status_fetch(lock);
    if (lock->acquiring_dev) {
        ret = true;
    } else {
        BUS_LOCK_DEBUG_EXECUTE_CHECK(!lock->acq_dev_bg_active);
        ret = !(status & BG_MASK);
    }
    return ret;
}
"""


class SpiBusLockAdmissionTests(unittest.TestCase):
    def test_fixed_branch_passes_and_legacy_branch_fails(self):
        self.assertTrue(admission.has_required_spi_bus_lock_fix(FIXED_BG_EXIT_CORE))
        self.assertFalse(admission.has_required_spi_bus_lock_fix(UNFIXED_BG_EXIT_CORE))

    def test_direct_wakeup_must_use_the_scheduled_device(self):
        direct = FIXED_BG_EXIT_CORE.replace(
            "resume_dev_in_isr(lock->acquiring_dev,", "resume_dev_in_isr(desired_dev,"
        )
        self.assertTrue(admission.has_required_spi_bus_lock_fix(direct))
        self.assertTrue(admission.has_required_spi_bus_lock_fix(direct.replace("desired_dev", "next_dev")))
        for other in ("acquiring_dev", "other_dev", "desired_dev_backup"):
            with self.subTest(other=other):
                wrong = direct.replace("resume_dev_in_isr(desired_dev,", f"resume_dev_in_isr({other},")
                self.assertFalse(admission.has_required_spi_bus_lock_fix(wrong))

    def test_selection_must_precede_wakeup_and_success(self):
        wake = "resume_dev_in_isr(lock->acquiring_dev, do_yield);"
        for before, after in ((wake, ""), ("ret = true;", wake)):
            reordered = FIXED_BG_EXIT_CORE.replace(wake + "\n            ret = true;", after)
            reordered = reordered.replace("bool bg_yield =", before + "\n            bool bg_yield =")
            self.assertFalse(admission.has_required_spi_bus_lock_fix(reordered))

    def test_comment_tokens_do_not_satisfy_the_gate(self):
        source = UNFIXED_BG_EXIT_CORE.replace(
            "ret = !(status & BG_MASK);",
            "/* if (status & BG_MASK) { ret = false; } else if (status & LOCK_MASK) { "
            "schedule_core(lock, status, &desired); resume_dev_in_isr(lock->acquiring_dev, do_yield); "
            "ret = true; } */ ret = !(status & BG_MASK);",
        )
        self.assertFalse(admission.has_required_spi_bus_lock_fix(source))

    def test_resuming_without_selecting_waiter_does_not_pass(self):
        source = FIXED_BG_EXIT_CORE.replace(
            "bool bg_yield = schedule_core(lock, status, &desired_dev);",
            "bool bg_yield = false;",
        )
        self.assertFalse(admission.has_required_spi_bus_lock_fix(source))

    def test_source_file_absence_fails_closed(self):
        with self.assertRaisesRegex(FileNotFoundError, "spi_bus_lock.c"):
            admission.require_spi_bus_lock_fix(Path("/idfsdk-that-does-not-exist"))

    def test_board_manager_subtype_uses_the_local_override(self):
        base = {"devices": [{"name": "display_lcd", "sub_type": "spi"}]}
        partial_amendment = {"devices": [{"name": "display_lcd", "config": {"pclk_hz": 1}}]}
        rgb_override = {"devices": [{"name": "display_lcd", "sub_type": "rgb"}]}
        self.assertTrue(admission.board_manager_documents_use_spi_display([base, partial_amendment]))
        self.assertFalse(admission.board_manager_documents_use_spi_display([base, rgb_override]))

    def test_board_manager_unknown_subtype_fails_closed(self):
        unknown = {"devices": [{"name": "display_lcd", "sub_type": "new_bus"}]}
        with self.assertRaisesRegex(ValueError, "cannot be determined"):
            admission.board_manager_documents_use_spi_display([unknown])


if __name__ == "__main__":
    unittest.main()
