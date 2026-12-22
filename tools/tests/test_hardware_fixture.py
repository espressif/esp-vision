# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise camera-fixture failure classification without a device or filesystem."""

import importlib.util
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

SOURCE = Path(__file__).resolve().parents[2] / "host/device-core/tests/fixtures/device-checks.py"
SPEC = importlib.util.spec_from_file_location("hardware_fixture", SOURCE)
FIXTURE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(FIXTURE)


def sensor_peer(error, operation):
    state = {"size": 320, "format": 2}

    def set_mode(value, key):
        if operation == key and value == 2:
            raise error
        state[key] = value

    return SimpleNamespace(
        RGB565=2, GRAYSCALE=1, QQVGA=2, QVGA=320, VGA=640,
        reset=lambda: None, skip_frames=lambda **kwargs: None,
        set_framesize=lambda value: set_mode(value, "size"),
        set_pixformat=lambda value: set_mode(value, "format"),
        width=lambda: state["size"], height=lambda: state["size"],
        snapshot=lambda: SimpleNamespace(width=lambda: state["size"], height=lambda: state["size"],
                                         size=lambda: state["size"] ** 2 * state["format"]),
    )


class CameraFixtureTests(unittest.TestCase):
    def test_preview_uses_requested_sensor_settings_for_count_and_timed_runs(self):
        sensor = Mock(QQVGA=1, GRAYSCALE=2)
        sensor.width.return_value = 160
        sensor.height.return_value = 120
        opts = dict(framesize="QQVGA", pixformat="GRAYSCALE", frames=3)
        with patch.dict(sys.modules, sensor=sensor, uvc=None):
            self.assertEqual(FIXTURE.preview(opts), {"flushed": 3})
        sensor.skip_frames.assert_called_once_with(n=3)
        self.assertEqual(sensor.snapshot.return_value.flush.call_count, 3)
        sensor.shutdown.assert_not_called()

        sensor.reset_mock()
        clock = SimpleNamespace(ticks_ms=Mock(side_effect=[0, 0, 5000, 10000, 10001]), ticks_diff=lambda a, b: a - b)
        with patch.dict(sys.modules, sensor=sensor, time=clock, uvc=SimpleNamespace(is_streaming=lambda: False)):
            result = FIXTURE.preview(dict(opts, timed=True))
        sensor.set_pixformat.assert_called_once_with(sensor.GRAYSCALE)
        sensor.set_framesize.assert_called_once_with(sensor.QQVGA)
        sensor.skip_frames.assert_called_once_with(time=700)
        sensor.shutdown.assert_called_once_with(True)
        self.assertEqual(result, dict(flushed=2, elapsedMs=10001, width=160, height=120))

    def test_timing_refuses_active_uvc_before_preview_starts(self):
        sensor = Mock()
        with patch.dict(sys.modules, sensor=sensor, uvc=SimpleNamespace(is_streaming=lambda: True)):
            for opts in (dict(requireIdleUvc=True), dict(timed=True)):
                with self.assertRaisesRegex(AssertionError, "idle UVC"):
                    FIXTURE.preview(opts)
        sensor.reset.assert_not_called()

    def test_mode_loops_do_not_hide_allocation_timeout_or_unexpected_errors(self):
        for name, operation in (("framesizes", "size"), ("pixformats", "format")):
            for error in (MemoryError("no framebuffer"), OSError("ESP_ERR_TIMEOUT"), ValueError("bad mode")):
                with self.subTest(name=name, error=type(error).__name__), \
                        patch.dict(sys.modules, sensor=sensor_peer(error, operation)), \
                        self.assertRaises(type(error)):
                    getattr(FIXTURE, name)({"framesize": "QVGA"})

    def test_explicit_unsupported_modes_are_reported_with_reason_and_others_still_run(self):
        for name, operation in (("framesizes", "size"), ("pixformats", "format")):
            with self.subTest(name=name), \
                    patch.dict(sys.modules, sensor=sensor_peer(OSError("ESP_ERR_NOT_SUPPORTED"), operation)):
                result = getattr(FIXTURE, name)({"framesize": "QVGA"})
            self.assertFalse(result["results"][0]["supported"])
            self.assertIn("ESP_ERR_NOT_SUPPORTED", result["results"][0]["reason"])
            self.assertTrue(result["results"][1]["supported"])


if __name__ == "__main__":
    unittest.main()
