import math
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "host"))

from measurements import (Light, Ntc, Profile, imu_values, motion_status, ntc_status,
                          physical_samples, recording_status, stationary_bias, tilt_estimate,
                          uptime_string)
from studio_link import Frame


class MeasurementsTests(unittest.TestCase):
    def test_ntc_beta_and_both_topologies(self):
        # Synthetic fixture, not the installed board's parameters.
        for side in ("low", "high"):
            ntc = Ntc(47000, 47000, 4000, side)
            raw_at_fifty = 4095 / (1 + math.exp(4000*(1/298.15-1/323.15)))
            if side == "high":
                raw_at_fifty = 4095 - raw_at_fifty
            self.assertAlmostEqual(ntc.temperature(raw_at_fifty), 50)
            self.assertAlmostEqual(ntc.temperature(2047.5), 25)
            for raw in (0, 1, 4093, 4095, None):
                self.assertIsNone(ntc.temperature(raw))
            ntc.calibrate(2047.5, 24)
            self.assertAlmostEqual(ntc.temperature(2047.5), 24)
            self.assertAlmostEqual(ntc.temperature(2047.5, False), 25)
        self.assertIn("未配置", ntc_status(Profile(), 1000))
        self.assertIn("无效", ntc_status(Profile(), 4095))
        with self.assertRaises(ValueError):
            Ntc(0, 47000, 4000, "low")
        with self.assertRaises(ValueError):
            Ntc(math.inf, 47000, 4000, "low")

    def test_light_inverted_and_local_configuration(self):
        light = Light(3200, 600)
        self.assertEqual(light.percentage(1900), 50)
        self.assertEqual(light.percentage(4095), 0)
        self.assertEqual(light.percentage(0), 100)
        self.assertEqual(Light(600, 3200).percentage(1250), 25)
        self.assertIsNone(light.percentage(None))
        with self.assertRaises(ValueError):
            Light(1000, 1000)
        with tempfile.TemporaryDirectory() as summary:
            path = Path(summary) / "profile.json"
            profile = Profile(Ntc(5100, 47000, 3900, "high", -2), light, (1, -2, 3))
            profile.save(path)
            self.assertEqual(profile, Profile.load(path))

    def test_filter_reset_and_no_synthetic_temperature(self):
        def make(raw, valid, generation):
            return Frame(1, 1, (0, 0, 16384, 0, 0, 0), 1, 1, raw, raw, raw, generation, valid, 0)
        profile = Profile(Ntc(47000, 47000, 4000, "low"), Light(0, 4095))
        points = [(0, make(2000, 7, 1)), (20, make(2000, 7, 1)), (200, make(1500, 7, 2)),
                  (400, make(0, 0, 3)), (1000, make(2000, 7, 4))]
        values = list(physical_samples(points, profile))
        self.assertFalse(values[1][2])
        self.assertEqual(values[0][3], values[1][3])
        self.assertLess(values[2][3], profile.ntc.temperature(1500))
        self.assertEqual(values[3][3:], (None, None, None))
        self.assertEqual(values[0][3], values[4][3])

    def test_gyro_bias_tilt_and_user_states(self):
        def frame(i, raw=131, flags=0):
            return Frame(i, 20*i, (0, 8192, 14189, raw, -262, 0), 1000, 1200,
                         0, 0, 0, 0, 7, flags)
        ready = [(i*20, frame(i)) for i in range(100)]
        bias = stationary_bias(ready, (16384, 131))
        self.assertEqual(bias, (1, -2, 0))
        accel, gyro = imu_values(frame(0), (16384, 131), bias)
        self.assertEqual(gyro, (0, 0, 0))
        pitch, roll = tilt_estimate(accel, gyro, .03)
        self.assertAlmostEqual(pitch, 0, places=3)
        self.assertAlmostEqual(roll, 30, places=2)
        self.assertIsNone(tilt_estimate(accel, gyro, .05))
        self.assertIsNone(tilt_estimate(accel, gyro, .03, synthetic=True))
        with self.assertRaises(ValueError):
            stationary_bias(ready[:50] + [(i*20, frame(i, 1100)) for i in range(50,100)], (16384, 131))
        with self.assertRaises(ValueError):
            stationary_bias(ready[:50]+ready[51:], (16384, 131))
        self.assertIn("接近", motion_status(frame(1), "1"))
        self.assertIn("报警", motion_status(frame(1, flags=1), "1"))
        self.assertIn("故障", motion_status(frame(1), "2"))
        self.assertIn("超时", recording_status("0", "5", "5"))
        self.assertEqual(uptime_string(3661000), "01:01:01")


if __name__ == "__main__":
    unittest.main()
