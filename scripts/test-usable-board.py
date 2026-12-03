"""No-SWD monitoring and guarded storage acceptance on a test-gated build."""
import argparse
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "host"))
from studio_link import Bridge, parse_event, parse_history, parse_snapshot

LOGS = ROOT / "docs/logs/serial"


class Session:
    def __init__(self, port):
        self.bridge = Bridge(port)
        self.frames = self.lost = self.gaps = self.max_gap = self.triggers = 0
        self.previous = None
        self.replies = {}
        self.ready = False
        self.wait(lambda: self.ready, 10)

    def tick(self, timeout=5):
        kind, *parts = self.bridge.messages.get(timeout=timeout)
        if kind == "closed":
            raise RuntimeError(f"COM closed: {parts}")
        if kind == "ready":
            self.ready = True
        if kind == "reply":
            token, ok, data = parts
            self.replies[token] = (ok, data)
        if kind == "reset":
            raise RuntimeError("Unexpected device reboot during measurement")
        if kind == "sample":
            frame = parts[0]
            self.frames += 1
            self.triggers += bool(frame.flags & 2)
            if self.previous:
                skipped = (frame.sequence - self.previous.sequence - 1) & 0xFFFFFFFF
                self.lost += skipped
                interval = (frame.tick - self.previous.tick) & 0xFFFFFFFF
                self.max_gap = max(self.max_gap, interval)
                if interval > 30:
                    self.gaps += 1
                    print(f"GAP ms={interval} seq={frame.sequence} tick={frame.tick}", flush=True)
            self.previous = frame

    def wait(self, predicate, seconds):
        start = time.monotonic()
        while not predicate():
            if time.monotonic() - start > seconds:
                raise TimeoutError("Board acceptance deadline elapsed")
            self.tick()

    def reply(self, token, seconds=25):
        self.wait(lambda: token in self.replies, seconds)
        ok, data = self.replies.pop(token)
        if not ok:
            raise RuntimeError(data)
        return data

    def command(self, verb, seconds=25):
        return self.reply(self.bridge.send(verb), seconds)

    def snapshot(self):
        return parse_snapshot(self.command("snapshot"))

    def measure(self, label, start, snapshot):
        elapsed = time.monotonic() - start
        print(f"{label} seconds={elapsed:.3f} session_frames={self.frames} "
              f"sequence_missing={self.lost} observed_gaps={self.gaps} max_gap_ms={self.max_gap} "
              f"triggers={self.triggers}", flush=True)
        fields = ("samples", "sample_errors", "overruns", "sample_gaps", "max_sample_gap_ms",
                  "sample_min_ms", "sample_max_ms", "i2c_errors", "i2c_recoveries",
                  "i2c_wait_ms", "oled_hold_ms", "oled_errors", "storage_errors",
                  "storage_io_errors", "storage_verify_errors", "saved", "dropped",
                  "uart_errors", "frame_errors", "host_parse_errors", "rx_overflows",
                  "stream_device_drops", "device_sample_hz", "receive_hz", "healthy",
                  "heap_min_bytes", "sensor_stack_words", "storage_stack_words",
                  "ui_stack_words", "record_result", "record_enabled")
        print(" ".join(f"{key}={snapshot[key]}" for key in fields), flush=True)

    def close(self):
        self.bridge.close()
        self.bridge.process.wait(timeout=8)


def check_event(session, row, prefix, store=True):
    seq, trigger = int(row[1]), int(row[2])
    data = session.command(f"event {seq}")
    wave = parse_event(data, trigger)
    if len(wave[0]) != 200 or wave[2] != 100:
        raise RuntimeError("Unexpected event length or trigger index")
    if store:
        (LOGS / f"{prefix}-{seq}.csv").write_text(wave[3], encoding="utf-8", newline="")
    return wave[3]


def consume(session, seconds):
    start = time.monotonic()
    while time.monotonic() - start < seconds:
        session.tick()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="COM3")
    parser.add_argument("--seconds", type=int, default=1800)
    parser.add_argument("--skip-offline", action="store_true", help="only one write during the concurrent run")
    parser.add_argument("--prefix", default="usable", help="archive prefix for event CSV")
    parser.add_argument("--authorize-test-writes", action="store_true", required=True)
    args = parser.parse_args()
    if not args.prefix.replace("-", "").isalnum():
        parser.error("invalid log prefix")
    if args.seconds < 60:
        parser.error("use at least 60 seconds")
    session = Session(args.port)
    armed = False
    try:
        session.command("start")
        initial = session.snapshot()
        if [initial[k] for k in ("flash_ready", "write_enabled", "valid", "invalid", "unknown")] != ["1", "0", "16", "0", "0"]:
            raise RuntimeError("Partition preflight failed; no Flash writes")
        start = time.monotonic()
        consume(session, 25)
        session.measure("PURE_STREAM", start, session.snapshot())
        rows = sorted(parse_history(session.command("list")), key=lambda r: int(r[1]))
        if len(rows) != 16 or not all(r[3] == "synthetic" for r in rows):
            raise RuntimeError("Only the designated synthetic test partition may be recycled")
        for row in rows[:1 if args.skip_offline else 2]:
            check_event(session, row, args.prefix + "-preserved")
        session.measure("STREAM_AND_HISTORY", start, session.snapshot())
        armed = True  # Disarm in finally even if the arm ACK is lost.
        session.command("record-arm")
        if session.snapshot()["record_enabled"] != "1":
            raise RuntimeError("Explicit recording authorization failed")
        target_saved = int(initial["saved"]) + 1
        if not args.skip_offline:
            session.command("test-event")
            session.close()
            session = None
            print("COM3 closed before the offline event finished; wait 6 s", flush=True)
            time.sleep(6)
            session = Session(args.port)
            recovered = session.snapshot()
            if recovered["record_enabled"] != "1" or int(recovered["saved"]) != target_saved:
                raise RuntimeError("Offline event was not recorded")
            rows = sorted(parse_history(session.command("list")), key=lambda r: int(r[1]))
            check_event(session, rows[-1], args.prefix + "-offline")
            print(f"PASS offline recording seq={rows[-1][1]}, CRC verified", flush=True)
            session.command("start")
            target_saved += 1
        # The measurement starts with a fresh PC window even when COM stays open.
        session.frames = session.lost = session.gaps = session.max_gap = session.triggers = 0
        session.previous = None
        start = time.monotonic()
        session.command("test-event")
        history = check_event(session, rows[-1], args.prefix + "-concurrent-before")
        session.measure("COMPLETE_CONCURRENT", start, session.snapshot())
        next_snapshot = 0
        next_history = 5
        next_report = 0
        latest_exported = False
        while time.monotonic()-start < args.seconds:
            elapsed = time.monotonic()-start
            if elapsed >= next_snapshot:
                stats = session.snapshot()
                next_snapshot = elapsed + 2
                if stats["storage_errors"] != initial["storage_errors"]:
                    session.measure("STORAGE_FAILURE", start, stats)
                    raise RuntimeError("Storage reported a failure")
                if not latest_exported and int(stats["saved"]) >= target_saved:
                    latest_rows = sorted(parse_history(session.command("list")), key=lambda r: int(r[1]))
                    check_event(session, latest_rows[-1], args.prefix + "-concurrent")
                    session.command("record-stop")
                    armed = False
                    latest_exported = True
                    print(f"PASS concurrent append seq={latest_rows[-1][1]}, verified CRC and then disarmed", flush=True)
                if elapsed >= next_report:
                    session.measure("STABILITY", start, stats)
                    next_report = elapsed + 120
            if elapsed >= next_history:
                if check_event(session, rows[-1], args.prefix + "-concurrent-before", store=False) != history:
                    raise RuntimeError("Existing record changed")
                next_history = elapsed + 120
            session.tick()
        if not latest_exported:
            raise RuntimeError("No concurrent event was saved")
        session.measure("COMPLETE_STABILITY", start, session.snapshot())
    finally:
        if armed:
            if session is None:
                session = Session(args.port)
            session.command("record-stop")
        if session is not None:
            session.close()


if __name__ == "__main__":
    main()
