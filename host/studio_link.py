"""Process bridge to the single-owner C++ serial service."""
import csv
import io
import queue
import subprocess
import threading
from collections import deque
from pathlib import Path
from typing import NamedTuple

CLI = Path(__file__).with_name("edm.exe")
CHANNELS = ("ax", "ay", "az", "gx", "gy", "gz")
U32_MASK = (1 << 32) - 1


class Frame(NamedTuple):
    sequence: int
    tick: int
    axes: tuple
    metric: int
    threshold: int
    temperature: int
    light: int
    pot: int
    adc_generation: int
    adc_valid: int
    flags: int

    @classmethod
    def parse(cls, line):
        values = [int(part) for part in line[2:].split(",")]
        if len(values) != 16:
            raise ValueError("Unexpected telemetry field count")
        return cls(values[0], values[1], tuple(values[2:8]), *values[8:])


class LiveBuffer:
    def __init__(self):
        self.points = deque(maxlen=3200)
        self.clear()

    def clear(self):
        self.points.clear()
        self.elapsed = 0
        self.previous = None

    def append(self, frame):
        if self.previous is not None:
            delta = (frame.tick - self.previous.tick) & U32_MASK
            if delta >= 0x80000000:
                self.clear()
            else:
                self.elapsed += delta
        self.previous = frame
        self.points.append((self.elapsed, frame))
        while self.elapsed - self.points[0][0] > 60000:
            self.points.popleft()

    def window(self, seconds):
        cutoff = self.elapsed - seconds * 1000
        return [(t, frame) for t, frame in self.points if t >= cutoff]


def parse_snapshot(text):
    fields = {}
    for line in text.splitlines():
        if " jedec=" in line:
            line, fields["jedec"] = line.split(" jedec=", 1)
        for item in line.split():
            key, sep, value = item.partition("=")
            if sep:
                fields[key] = value
    return fields


def parse_history(text):
    return [line.split() for line in text.splitlines()[1:] if line.strip()]


def parse_event(text, expected_trigger):
    marker, csv_text = text.split("\n", 1)
    kind, count, pre = marker.split()
    rows = list(csv.DictReader(io.StringIO(csv_text)))
    pre = int(pre)
    if kind != "VERIFIED" or len(rows) != int(count) or not 0 <= pre < len(rows):
        raise ValueError("历史记录样本数量错误")
    ticks = [int(row["time_ms"]) for row in rows]
    if ticks[pre] != expected_trigger:
        raise ValueError("事件触发时刻与记录槽不一致")
    times = [(tick - ticks[0]) & U32_MASK for tick in ticks]
    if times != sorted(times):
        raise ValueError("样本时间戳顺序异常")
    return times, [[int(row[key]) for row in rows] for key in CHANNELS], pre, csv_text, ticks


class Bridge:
    def __init__(self, port):
        self.messages = queue.Queue(maxsize=1024)
        self.display_drops = 0
        self.token = 0
        self.process = subprocess.Popen(
            [str(CLI), port, "service"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace",
            bufsize=1, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def send(self, command):
        self.token += 1
        self.process.stdin.write(f"{self.token} {command}\n")
        self.process.stdin.flush()
        return self.token

    def _read(self):
        token, response = None, []
        diagnostics = []
        try:
            for line in self.process.stdout:
                line = line.rstrip("\r\n")
                if line.startswith("T,"):
                    try:
                        self.messages.put_nowait(("sample", Frame.parse(line)))
                    except queue.Full:
                        self.display_drops += 1
                    except ValueError:
                        self.messages.put(("error", "实时数据格式错误"))
                elif line in ("READY", "RESET"):
                    self.messages.put((line.lower(),))
                elif line.startswith("BEGIN "):
                    token, response = int(line.split()[1]), []
                elif line.startswith("END "):
                    _, command_id, result, *error = line.split(" ", 3)
                    if token == int(command_id):
                        self.messages.put(("reply", token, result == "OK",
                                           "\n".join(response) if result == "OK" else " ".join(error)))
                    token, response = None, []
                elif token is not None:
                    response.append(line)
                elif line:
                    diagnostics.append(line)
        finally:
            self.process.wait()
            self.messages.put(("closed", "\n".join(diagnostics[-4:])))

    def close(self):
        if self.process.poll() is None:
            try:
                self.send("quit")
            except OSError:
                pass

            def reap():
                try:
                    self.process.wait(timeout=1.2)
                except subprocess.TimeoutExpired:
                    self.process.terminate()

            threading.Thread(target=reap, daemon=True).start()
