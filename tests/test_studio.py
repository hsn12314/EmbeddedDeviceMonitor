import math
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "host"))

from studio import live_series, peak_rms, thin, window_points
from measurements import Light, Ntc, Profile
from studio_link import Frame, LiveBuffer, parse_event


def frame(seq, tick, generation=1, valid=7, flags=0):
    return Frame(seq, tick, (16384, -8192, 0, 131, -262, 0), 6100, 5500,
                 1875, 889, 1230, generation, valid, flags)


class StudioModelTests(unittest.TestCase):
    def test_telemetry_fields_and_units(self):
        received = Frame.parse("T,1,20,16384,-8192,0,131,-262,0,6100,5500,1875,889,1230,1,7,6")
        self.assertEqual(received, frame(1, 20, flags=6))
        series, triggers, shading = live_series([(20, received)], (16384, 131))
        self.assertEqual(series[2][0], [(20, 1.0)])
        self.assertEqual(series[3][1], [(20, -2.0)])
        self.assertEqual(series[4][0], [(20, 6100/16384)])
        self.assertEqual(series[4][1], [(20, 5500/16384)])
        self.assertEqual(triggers, [(20, True)])
        self.assertEqual(shading, [(20, 20)])

    def test_rolling_and_frozen_windows(self):
        ring = LiveBuffer()
        for i in range(3251):
            ring.append(frame(i, 20 * i))
        self.assertEqual(len(ring.window(60)), 3001)
        self.assertEqual(len(ring.window(30)), 1501)
        self.assertEqual(len(ring.window(10)), 501)
        snapshot = list(ring.points)
        ring.append(frame(3251, 20 * 3251))
        self.assertEqual(window_points(snapshot, 10)[-1][1].sequence, 3250)
        self.assertEqual(ring.window(10)[-1][1].sequence, 3251)

    def test_tick_wrap_reset_adc_and_gaps(self):
        ring = LiveBuffer()
        ring.append(frame(0xFFFFFFFF, 0xFFFFFFF0))
        ring.append(frame(0, 4))
        ring.append(frame(2, 44, generation=2, valid=1))
        self.assertEqual(ring.elapsed, 60)
        profile = Profile(Ntc(47000, 47000, 4000, "low"), Light(100, 1900))
        series, _, _ = live_series(ring.points, (16384, 131), profile)
        temp = profile.ntc.temperature(1875)
        self.assertEqual(series[0][0], [(0, temp), (60, temp)])
        self.assertAlmostEqual(series[1][0][0][1], 100*(889-100)/1800)
        self.assertEqual(series[1][0][1], (60, None))
        self.assertIn((60, None), series[2][0])
        ring.append(frame(0, 0))
        self.assertEqual(len(ring.points), 1)
        self.assertEqual(ring.elapsed, 0)

    def test_event_features_and_validation(self):
        text = "VERIFIED 2 1\ntime_ms,ax,ay,az,gx,gy,gz\n10,-2,4,0,0,0,0\n30,4,2,0,0,0,0\n"
        times, axes, pre, _, _ = parse_event(text, 30)
        self.assertEqual(times, [0, 20])
        self.assertEqual(pre, 1)
        peak, rms = peak_rms(axes[0])
        self.assertEqual(peak, 4)
        self.assertAlmostEqual(rms, math.sqrt(10))
        with self.assertRaises(ValueError):
            parse_event(text, 31)
        extrema = thin([(i, 99 if i == 17 else 0) for i in range(50)], 8)
        self.assertIn((17, 99), extrema)


if __name__ == "__main__":
    unittest.main()
