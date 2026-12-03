"""Bounded board/Studio acceptance. External Flash stays read-only without --authorized-event."""
import argparse
import csv
import io
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "host"))
from studio import Studio, tk  # noqa: E402

LOG = ROOT / "docs/logs/serial"
MAP = ROOT / "MDK-ARM/EmbeddedDeviceMonitor/EmbeddedDeviceMonitor.map"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="COM3")
    parser.add_argument("--authorized-event", action="store_true",
                        help="allow one synthetic event in the assigned EDM test partition")
    parser.add_argument("--prefix", default="realtime-check", help="prefix for new archived CSV evidence")
    parser.add_argument("--event", type=int, help="specific sequence to read during live monitoring")
    parser.add_argument("--programmer", default="STM32_Programmer_CLI.exe",
                        help="STM32CubeProgrammer command or path (authorized SWD test only)")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_-]+", args.prefix):
        parser.error("invalid evidence prefix")
    root = tk.Tk()
    root.withdraw()
    root.attributes("-alpha", 0.0)
    app = Studio(root)
    root.geometry("900x610")
    root.deiconify()
    root.update()
    app.port.set(args.port)
    armed = False

    def pump(seconds):
        start = time.monotonic()
        while time.monotonic() - start < seconds:
            root.update()
            time.sleep(.01)

    def wait_for(check, description, timeout=15):
        start = time.monotonic()
        while time.monotonic() - start < timeout:
            root.update()
            if check():
                return
            time.sleep(.01)
        raise RuntimeError(f"{description}: {app.banner.get()}")

    def idle():
        return app.waiting is None

    def swd(symbol, value):
        match = re.search(rf"^\s+{re.escape(symbol)}\s+(0x2000[0-9a-fA-F]{{4}})\s+Data\s+4\s",
                          MAP.read_text(errors="replace"), re.MULTILINE)
        if not match:
            raise RuntimeError(f"No matching RAM symbol {symbol}")
        result = subprocess.run([args.programmer, "-c", "port=SWD", "mode=HOTPLUG", "freq=1000",
                                 "-halt", "-w32", match.group(1), value, "-run"],
                                capture_output=True, timeout=10)
        with (LOG / f"{args.prefix}-swd.log").open("ab") as logfile:
            logfile.write(result.stdout + result.stderr)
        result.check_returncode()

    try:
        app.toggle_connection()
        wait_for(lambda: len(app.live.points) > 55 and app.status.get("stream_enabled") == "1",
                 "initial realtime data")
        measurement_start = time.monotonic()
        assert app.tabs.select() == str(app.live_page)
        assert all(plot.winfo_width() > 225 and plot.winfo_height() >= 95 for plot in app.live_plots)
        assert all(len(plot.find_all()) > 9 for plot in app.live_plots)
        print("PASS default live tab, six real plots and 900x610 layout", flush=True)

        app.toggle_pause()
        frozen = app.frozen[-1][0]
        pump(1.1)
        assert app.active_points()[-1][0] == frozen and app.live.elapsed > frozen
        for seconds in ("10", "30", "60"):
            app.duration.set(seconds)
            app.invalidate()
            pump(.18)
            assert app.active_points()[-1][0] == frozen
        app.toggle_pause()
        assert app.active_points()[-1][0] > frozen
        print("PASS pause freezes display, reception continues, resume and window changes", flush=True)

        app.tabs.select(app.history_page)
        wait_for(idle, "idle before list")
        app.refresh_history()
        wait_for(lambda: idle() and len(app.table.get_children()) == 16, "list")
        found = {int(app.table.item(i, "values")[0]): i for i in app.table.get_children()}
        assert all(app.table.item(i, "values")[2] == "synthetic" for i in found.values())
        seq = min(found) if args.authorized_event or args.event is None else args.event
        app.table.selection_set(found[seq])
        app.read_history()
        wait_for(lambda: idle() and app.event, "history read and CRC recheck")
        times, axes, pre, data, ticks = app.event
        assert len(times) == 200 and len(axes) == 6 and pre == 100
        assert app.table.set(found[seq], "integrity") == "已复核"
        old_event = (LOG / f"{args.prefix}-retained-{seq}.csv")
        old_event.write_text(data, encoding="utf-8", newline="")
        app.zoom.set("触发附近 1 秒")
        app.invalidate()
        pump(.25)
        assert "RMS" in app.features.get() and len(app.history_plots[0].find_all()) > 9
        exported = []
        app.save = exported.append
        app.export_history()
        assert exported[-1] == data
        print(f"PASS simultaneous history verification, zoom and CSV; retained event {seq}", flush=True)

        if args.authorized_event:
            assert app.status["flash_ready"] == "1" and app.status["write_enabled"] == "0"
            assert app.status["unknown"] == "0" and app.status["invalid"] == "0"
            saved = int(app.status["saved"])
            swd("edm_flash_log_write_request", "0x4C4F4731")
            armed = True
            wait_for(lambda: app.status.get("write_enabled") == "1", "write authorization")
            app.tabs.select(app.live_page)
            swd("edm_synthetic_event_request", "0x53594E31")
            wait_for(lambda: int(app.status.get("saved", 0)) == saved + 1, "concurrent Flash append")
            swd("edm_flash_log_write_request", "0x00000000")
            armed = False
            wait_for(lambda: app.status.get("write_enabled") == "0", "write disarm")
            assert any(frame.flags & 2 and frame.flags & 4 for _, frame in app.live.points)
            print("PASS hardware event stored while chart and telemetry were active", flush=True)

        app.tabs.select(app.live_page)
        app.duration.set("60")
        wait_for(lambda: time.monotonic() - measurement_start >= 62, "full 60 second rolling window", 67)
        lengths = []
        for seconds in (10, 30, 60):
            app.duration.set(str(seconds))
            points = app.active_points()
            assert seconds * 1000 - 50 <= points[-1][0] - points[0][0] <= seconds * 1000
            lengths.append(len(points))
        actual = dict(app.status)
        print(f"PASS windows 10/30/60 seconds: {lengths}", flush=True)
        app.export_live()
        live_csv = exported[-1]
        rows = list(csv.DictReader(io.StringIO(live_csv)))
        assert len(rows) == len(app.active_points()) and len(rows) >= 2950
        (LOG / f"{args.prefix}-window.csv").write_text(live_csv, encoding="utf-8", newline="")
        print(f"PASS realtime CSV {len(rows)} samples with sequence, device time and flags", flush=True)
        for key in ("stream_received", "stream_missing", "receive_hz", "stream_device_drops",
                    "host_parse_errors", "sample_errors", "overruns", "sample_min_ms",
                    "sample_max_ms", "heap_min_bytes", "sensor_stack_words",
                    "storage_stack_words", "ui_stack_words", "uart_errors", "rx_overflows",
                    "storage_errors", "i2c_wait_ms", "oled_hold_ms"):
            print(f"{key}={actual[key]}", flush=True)
        assert int(actual["stream_received"]) >= 3000
        assert float(actual["receive_hz"]) >= 49.5
        assert float(actual["receive_hz"]) <= 50.5
        assert actual["stream_missing"] == actual["stream_device_drops"] == "0"
        assert actual["storage_errors"] == actual["uart_errors"] == "0"
        if not args.authorized_event:
            assert actual["sample_errors"] == actual["overruns"] == "0"

        app.tabs.select(app.diagnostic_page)
        pump(.25)
        assert "words" in app.diagnostics["Sensor 栈"].get()
        assert "循环 DMA" in app.diagnostics["DMA RX"].get()
        wait_for(idle, "idle before stop")
        app.toggle_stream()
        wait_for(lambda: idle() and not app.streaming, "stream stop")
        before = app.live.elapsed
        pump(1)
        assert app.live.elapsed == before
        wait_for(idle, "idle before restart")
        app.toggle_stream()
        wait_for(lambda: app.streaming and app.live.elapsed > before, "stream restart")

        app.toggle_connection()
        wait_for(lambda: app.bridge is None, "release COM")
        app.toggle_connection()
        wait_for(lambda: app.streaming and len(app.live.points) > 10, "reopen COM")
        app.clear_live()
        assert not app.live.points
        wait_for(lambda: app.live.points, "receive after clear")
        print("PASS stream stop/start, logical COM disconnect/reconnect and clear", flush=True)
    finally:
        if armed:
            swd("edm_flash_log_write_request", "0x00000000")
        if app.bridge:
            app.bridge.close()
            wait_for(lambda: app.bridge is None, "close on exit")
        root.destroy()


if __name__ == "__main__":
    main()
