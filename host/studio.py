"""EDM Studio, a Tk desktop client for the C++ serial service."""
import argparse
import csv
import io
import math
import queue
import time
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, ttk

from calibration_dialog import CalibrationDialog
from measurements import (Profile, analog_value, imu_values, motion_status, ntc_status,
                          physical_samples, recording_status, service_error, tilt_estimate, uptime_string)

from studio_link import Bridge, CHANNELS, LiveBuffer, parse_event, parse_history, parse_snapshot

BG, PANEL, TEXT, MUTED = "#111827", "#182436", "#edf4ff", "#a8b8cd"
CYAN, AMBER, PURPLE, RED = "#54d8df", "#ffb46d", "#c6a0ff", "#ff7795"
AXES = (CYAN, AMBER, PURPLE)
PLOTS = (
    ("温度", "°C"), ("相对光照", "%"),
    ("三轴加速度", "g"), ("三轴角速度", "°/s"),
    ("运动指标与报警阈值", "g"), ("电位器位置", "%"),
)


def port_names():
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DEVICEMAP\SERIALCOMM") as key:
            count = winreg.QueryInfoKey(key)[1]
            return sorted({winreg.EnumValue(key, i)[1] for i in range(count)})
    except OSError:
        return []


def peak_rms(values):
    return max(abs(value) for value in values), math.sqrt(sum(value * value for value in values) / len(values))


def window_points(points, seconds):
    if not points:
        return []
    cutoff = points[-1][0] - seconds * 1000
    return [(tick, frame) for tick, frame in points if tick >= cutoff]


def live_series(points, scales, profile=None):
    profile = profile or Profile()
    series = [[[]] for _ in range(6)]
    series[2], series[3], series[4] = [[], [], []], [[], [], []], [[], []]
    markers, synthetic = [], []
    prev = None
    for t, f, fresh, temp, light, pot in physical_samples(points, profile):
        if prev is not None and (t - prev[0] > 35 or (f.sequence - prev[1]) & 0xFFFFFFFF != 1):
            for group in (2, 3, 4):
                for channel in series[group]:
                    channel.append((t, None))
        prev = t, f.sequence
        accel, gyro = imu_values(f, scales, profile.gyro_bias)
        for axis in range(3):
            series[2][axis].append((t, accel[axis]))
            series[3][axis].append((t, gyro[axis]))
        series[4][0].append((t, f.metric / scales[0]))
        series[4][1].append((t, f.threshold / scales[0]))
        if fresh:
            series[0][0].append((t, temp))
            series[1][0].append((t, light))
            series[5][0].append((t, pot))
        if f.flags & 2:
            markers.append((t, bool(f.flags & 4)))
        if f.flags & 4:
            if synthetic and t - synthetic[-1][1] <= 80:
                synthetic[-1] = (synthetic[-1][0], t)
            else:
                synthetic.append((t, t))
    return series, markers, synthetic


def thin(points, width):
    """Keep observed extrema within each pixel-sized group instead of inventing points."""
    limit = max(1, width // 2)
    step = max(1, math.ceil(len(points) / limit))
    if step == 1:
        return points
    result = []
    for i in range(0, len(points), step):
        group = points[i:i+step]
        low = min(group, key=lambda item: item[1])
        high = max(group, key=lambda item: item[1])
        result.extend(sorted({group[0], low, high, group[-1]}))
    return result


class Plot(tk.Canvas):
    def __init__(self, parent, title, unit):
        super().__init__(parent, background=PANEL, highlightthickness=0, width=330, height=128)
        self.title, self.unit = title, unit

    def render(self, curves, left, right, zero, markers=(), shaded=(), show_stats=True):
        self.delete("all")
        w, h = self.winfo_width(), self.winfo_height()
        if w < 100 or h < 95:
            return
        x0, x1, y0, y1 = 49, w - 14, 29, h - (56 if show_stats else 25)
        y1 = max(y0 + 12, y1)
        self.create_text(10, 8, text=self.title, anchor="nw", fill=TEXT, font=("Segoe UI", 10, "bold"))
        self.create_text(10, 25, text=self.unit, anchor="nw", fill=MUTED, font=("Segoe UI", 8))
        legend_x = x1
        for label, color, _ in reversed(curves):
            self.create_text(legend_x, 9, text=label, fill=color, anchor="ne")
            legend_x -= max(28, len(label) * 14)
        if right <= left:
            return

        def x(t):
            return x0 + (x1 - x0) * (t - left) / (right - left)

        data = [[(t, v) for t, v in points if left <= t <= right] for _, _, points in curves]
        values = [v for points in data for _, v in points if v is not None]
        low, high = (min(values), max(values)) if values else (0, 1)
        bound = max((high - low) * .06, abs(high) * .005, .01)
        low, high = low - bound, high + bound

        def y(v):
            return y1 - (y1 - y0) * (v - low) / (high - low)

        for first, last in shaded:
            if last >= left and first <= right:
                self.create_rectangle(x(max(first, left)), y0, x(min(last, right)), y1,
                                      outline="", fill="#343048")
        for frac in (0, .5, 1):
            level = low + frac * (high - low)
            self.create_line(x0, y(level), x1, y(level), fill="#304259")
            self.create_text(x0 - 3, y(level), text=f"{level:.3g}", fill=MUTED, anchor="e")
        for frac in (0, .25, .5, .75, 1):
            tick = left + frac * (right - left)
            self.create_line(x(tick), y0, x(tick), y1, fill="#25364c")
            self.create_text(x(tick), y1 + 11, text=f"{(tick-zero)/1000:.1f}s", fill=MUTED)

        def draw_segment(segment, color):
            coords = [coordinate for t, v in thin(segment, w) for coordinate in (x(t), y(v))]
            if len(coords) >= 4:
                self.create_line(*coords, fill=color, width=1.45)
            elif coords:
                self.create_oval(coords[0]-2, coords[1]-2, coords[0]+2, coords[1]+2,
                                 fill=color, outline="")

        for i, ((label, color, _), points) in enumerate(zip(curves, data)):
            segment = []
            for t, value in points:
                if value is None:
                    draw_segment(segment, color)
                    segment = []
                else:
                    segment.append((t, value))
            draw_segment(segment, color)
            measured = [v for _, v in points if v is not None]
            if show_stats and measured:
                current = "—" if points[-1][1] is None else f"{points[-1][1]:.3g}"
                text = (f"{label}  当前 {current}  最小 {min(measured):.3g}  "
                        f"最大 {max(measured):.3g}  平均 {sum(measured)/len(measured):.3g}")
                self.create_text(x0, y1 + 22 + i * 11, text=text, fill=color, anchor="nw",
                                 font=("Segoe UI", 8))
        for t, synthetic in markers:
            if left <= t <= right:
                color = PURPLE if synthetic else RED
                self.create_line(x(t), y0, x(t), y1, fill=color, dash=(4, 3), width=2)
                self.create_text(min(x(t)+4, x1-46), y0, anchor="nw", fill=color,
                                 text="合成触发" if synthetic else "触发")


class Studio:
    def __init__(self, root):
        self.root = root
        self.bridge, self.waiting = None, None
        self.live = LiveBuffer()
        self.frozen = None
        self.event = None
        self.status = {}
        self.streaming = False
        self.closing = False
        self.last_poll = 0
        self.last_frame = 0
        self.dirty = True
        self.port = tk.StringVar(value=(port_names() or ["COM3"])[0])
        self.banner = tk.StringVar(value="未连接 · 选择串口后开始采集")
        self.live_hint = tk.StringVar(value="等待实时数据")
        self.user_hint = tk.StringVar()
        self.analog_hint = tk.StringVar()
        self.imu_hint = tk.StringVar()
        try:
            self.profile = Profile.load()
        except (OSError, ValueError, TypeError, KeyError, AttributeError) as error:
            self.profile = Profile()
            self.banner.set(f"校准文件无法读取 · {error}")
        self.duration = tk.StringVar(value="30")
        self.visible = [tk.BooleanVar(value=True) for _ in PLOTS]
        self.history_info = tk.StringVar(value="读取事件后校验 CRC 并显示录制窗口")
        self.features = tk.StringVar()
        self.zoom = tk.StringVar(value="全部")
        self.diagnostics = {}
        self.build()
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self.root.after(100, self.tick)

    def build(self):
        self.root.title("EDM Studio · 实时监测与故障分析")
        self.root.geometry("1140x740")
        self.root.minsize(900, 610)
        self.root.configure(background=BG)
        style = ttk.Style(self.root)
        style.theme_use("clam")
        style.configure(".", background=BG, foreground=TEXT, fieldbackground=PANEL)
        style.configure("TButton", padding=(8, 4), background=PANEL)
        style.map("TButton", background=[("active", "#2d435f")])
        style.configure("TNotebook.Tab", padding=(15, 7), background=PANEL)
        style.map("TNotebook.Tab", background=[("selected", "#28526a")])
        style.configure("Treeview", background=PANEL, fieldbackground=PANEL, foreground=TEXT, rowheight=24)
        style.configure("Treeview.Heading", background="#27364b", foreground=TEXT)
        style.map("Treeview", background=[("selected", "#28526a")])
        top = ttk.Frame(self.root, padding=(14, 8))
        top.pack(fill="x")
        ttk.Label(top, text="EDM Studio", font=("Segoe UI", 19, "bold")).pack(side="left")
        controls = ttk.Frame(top)
        controls.pack(side="right")
        self.port_picker = ttk.Combobox(controls, width=8, textvariable=self.port, values=port_names())
        self.port_picker.pack(side="left", padx=4)
        ttk.Button(controls, text="刷新串口", command=self.refresh_ports).pack(side="left", padx=4)
        ttk.Button(controls, text="校准设置", command=self.open_calibration).pack(side="left", padx=4)
        self.connect_button = ttk.Button(controls, text="连接", command=self.toggle_connection)
        self.connect_button.pack(side="left")
        ttk.Label(self.root, textvariable=self.banner, foreground=CYAN, padding=(14, 1)).pack(fill="x")
        self.tabs = ttk.Notebook(self.root)
        self.tabs.pack(fill="both", expand=True, padx=12, pady=8)
        self.live_page = ttk.Frame(self.tabs, padding=8)
        self.history_page = ttk.Frame(self.tabs, padding=8)
        self.diagnostic_page = ttk.Frame(self.tabs, padding=8)
        for page, name in ((self.live_page, "实时监测"), (self.history_page, "历史故障"),
                           (self.diagnostic_page, "系统诊断")):
            self.tabs.add(page, text=name)
        self.tabs.bind("<<NotebookTabChanged>>", lambda _: self.invalidate())
        self.build_live()
        self.build_history()
        self.build_diagnostics()

    def build_live(self):
        toolbar = ttk.Frame(self.live_page)
        toolbar.pack(fill="x")
        ttk.Label(toolbar, text="窗口（秒）").pack(side="left")
        combo = ttk.Combobox(toolbar, textvariable=self.duration, values=("10", "30", "60"),
                             width=4, state="readonly")
        combo.pack(side="left", padx=4)
        combo.bind("<<ComboboxSelected>>", lambda _: self.invalidate())
        self.stream_button = ttk.Button(toolbar, text="停止传输", command=self.toggle_stream)
        self.stream_button.pack(side="left", padx=4)
        self.pause_button = ttk.Button(toolbar, text="暂停显示", command=self.toggle_pause)
        self.pause_button.pack(side="left", padx=4)
        ttk.Button(toolbar, text="清空缓冲", command=self.clear_live).pack(side="left", padx=4)
        ttk.Button(toolbar, text="导出当前窗口 CSV", command=self.export_live).pack(side="left", padx=4)
        self.record_button = ttk.Button(toolbar, text="允许保存事件", command=self.toggle_recording)
        self.record_button.pack(side="left", padx=4)
        switches = ttk.Frame(self.live_page)
        switches.pack(fill="x", pady=5)
        for var, name in zip(self.visible, ("温度", "光照", "加速度", "角速度", "检测/阈值", "电位器")):
            ttk.Checkbutton(switches, text=name, variable=var, command=self.arrange_live).pack(side="left", padx=4)
        for variable, color in ((self.user_hint, CYAN), (self.analog_hint, TEXT),
                                (self.imu_hint, MUTED), (self.live_hint, MUTED)):
            ttk.Label(self.live_page, textvariable=variable, foreground=color).pack(anchor="w")

        self.live_charts = ttk.Frame(self.live_page)
        self.live_charts.pack(fill="both", expand=True)
        self.live_plots = [Plot(self.live_charts, *description) for description in PLOTS]
        for plot in self.live_plots:
            plot.bind("<Configure>", lambda _: self.invalidate())
        self.arrange_live()

    def arrange_live(self):
        for row in range(3):
            self.live_charts.rowconfigure(row, weight=0, uniform="")
        for col in range(2):
            self.live_charts.columnconfigure(col, weight=1, uniform="live")
        for plot in self.live_plots:
            plot.grid_remove()
        index = 0
        for plot, visible in zip(self.live_plots, self.visible):
            if visible.get():
                row, col = divmod(index, 2)
                plot.grid(row=row, column=col, sticky="nsew", padx=3, pady=3)
                self.live_charts.rowconfigure(row, weight=1, uniform="live")
                index += 1
        self.invalidate()

    def build_history(self):
        bar = ttk.Frame(self.history_page)
        bar.pack(fill="x")
        for text, action in (("刷新记录", self.refresh_history), ("读取选中", self.read_history),
                             ("导出历史 CSV", self.export_history), ("打开离线 CSV", self.open_csv)):
            ttk.Button(bar, text=text, command=action).pack(side="left", padx=4)
        ttk.Label(bar, text="波形").pack(side="left", padx=(15, 3))
        zoom = ttk.Combobox(bar, textvariable=self.zoom, values=("全部", "触发前", "触发后", "触发附近 1 秒"),
                            state="readonly", width=13)
        zoom.pack(side="left")
        zoom.bind("<<ComboboxSelected>>", lambda _: self.invalidate())
        ttk.Label(self.history_page, textvariable=self.history_info, padding=(0, 6),
                  wraplength=950).pack(anchor="w")
        box = ttk.Frame(self.history_page)
        box.pack(fill="both", expand=True)
        self.table = ttk.Treeview(box, show="headings", columns=("seq", "time", "source", "integrity"), height=12)
        for name, label, width in (("seq", "序列", 55), ("time", "启动后 ms", 100),
                                   ("source", "来源", 70), ("integrity", "完整性", 85)):
            self.table.heading(name, text=label)
            self.table.column(name, width=width, minwidth=width, stretch=False, anchor="center")
        self.table.pack(side="left", fill="y")
        self.table.bind("<Double-1>", lambda _: self.read_history())
        wave = ttk.Frame(box, padding=(8, 0))
        wave.pack(side="left", fill="both", expand=True)
        self.history_plots = [Plot(wave, "三轴加速度", "g"), Plot(wave, "三轴角速度", "°/s")]
        for plot in self.history_plots:
            plot.pack(fill="both", expand=True, pady=3)
            plot.bind("<Configure>", lambda _: self.invalidate())
        ttk.Label(wave, textvariable=self.features, wraplength=680, foreground=MUTED).pack(anchor="w")

    def build_diagnostics(self):
        groups = (
            ("任务与内存", ("任务状态", "Sensor 栈", "Storage 栈", "UI 栈", "RTOS 最少堆")),
            ("采样", ("周期目标", "设备采样率", "实测接收率", "样本间隔", "采样超期", "采样错误", "样本年龄", "ADC 原码")),
            ("总线与链路", ("I²C 错误和恢复", "I²C 等待与 OLED 持锁", "SPI 或超时", "UART 与解析",
                           "DMA RX", "实时流", "ADC 和 OLED")),
            ("Flash 与复位", ("Flash", "记录槽位", "写入授权", "已保存与丢弃", "拒绝与校验", "看门狗复位")),
        )
        for i, (title, entries) in enumerate(groups):
            panel = ttk.LabelFrame(self.diagnostic_page, text=title, padding=(12, 9))
            panel.grid(row=i//2, column=i%2, sticky="nsew", padx=5, pady=5)
            panel.columnconfigure(1, weight=1)
            for row, name in enumerate(entries):
                ttk.Label(panel, text=name, foreground=MUTED).grid(row=row, column=0, sticky="w", pady=3)
                value = tk.StringVar(value="—")
                self.diagnostics[name] = value
                ttk.Label(panel, textvariable=value, wraplength=310).grid(row=row, column=1, sticky="w", padx=8)
        for i in range(2):
            self.diagnostic_page.columnconfigure(i, weight=1, uniform="diag")

    def refresh_ports(self):
        self.port_picker.configure(values=port_names())

    def invalidate(self):
        self.dirty = True

    def toggle_connection(self):
        if self.bridge is not None:
            self.bridge.close()
            self.banner.set("正在释放串口")
            return
        port = self.port.get().strip().upper()
        if not port.startswith("COM") or not port[3:].isdigit():
            self.banner.set("请输入有效串口，例如 COM3")
            return
        try:
            self.bridge = Bridge(port)
            self.active_port = port
            self.clear_live()
            self.status = {}
            self.banner.set(f"正在连接 {port}")
            self.connect_button.configure(text="断开")
        except OSError as error:
            self.banner.set(f"无法启动串口服务 · {error}")

    def submit(self, command, callback, on_error=None):
        if self.bridge is None:
            return
        if self.waiting:
            self.banner.set("串口请求处理中")
            return
        try:
            self.waiting = (self.bridge.send(command), callback, on_error)
        except OSError as error:
            self.banner.set(f"串口不可用 · {error}")

    def toggle_stream(self):
        self.submit("stop" if self.streaming else "start", self.stream_changed)

    def stream_changed(self, _):
        self.streaming = not self.streaming
        self.stream_button.configure(text="停止传输" if self.streaming else "启动传输")
        self.banner.set(f"{self.active_port} · " + ("实时传输中" if self.streaming else "实时传输已停止"))

    def toggle_pause(self):
        if self.frozen is None:
            self.frozen = list(self.live.points)
        else:
            self.frozen = None
        self.pause_button.configure(text="继续显示" if self.frozen is not None else "暂停显示")
        self.invalidate()

    def clear_live(self):
        self.live.clear()
        if self.frozen is not None:
            self.frozen = []
        self.invalidate()

    def active_points(self):
        seconds = int(self.duration.get())
        return self.live.window(seconds) if self.frozen is None else window_points(self.frozen, seconds)

    def update_device(self, text):
        self.status = parse_snapshot(text)
        self.record_button.configure(text="关闭事件保存" if self.status.get("record_enabled") == "1"
                                     else "允许保存事件")
        if self.status.get("stream_enabled") == "0":
            self.streaming = False
            self.stream_button.configure(text="启动传输")
        self.banner.set(f"{self.active_port} · 115200 / 8N1 · " +
                        ("实时传输中" if self.streaming else "实时传输已停止"))
        self.update_diagnostics()
        self.invalidate()

    def open_calibration(self):
        def recent(seconds):
            if not self.streaming or time.monotonic() - self.last_frame > 1:
                return []
            return self.live.window(seconds)

        def apply(profile):
            profile.save()
            self.profile = profile
            self.banner.set("已保存本机校准配置")
            self.invalidate()

        CalibrationDialog(self.root, self.profile, recent, self.scales, apply)

    def toggle_recording(self):
        if self.bridge is None:
            self.banner.set("请先连接设备")
            return
        enabled = self.status.get("record_enabled") == "1"
        if not enabled:
            if self.status.get("flash_ready") != "1" or any(self.status.get(k) != "0" for k in ("unknown", "invalid")):
                self.banner.set("存储区未就绪或有未知数据，无法授权")
                return
            if not messagebox.askyesno(
                "允许设备保存事件",
                "确认此 Flash 日志区属于本项目，且重要记录已导出。满槽时将回收最旧的有效事件。"
                "授权后关闭电脑程序也会继续记录，设备重启后关闭授权。是否继续？",
                parent=self.root,
            ):
                return

        def applied(text):
            self.status.update(parse_snapshot(text))
            self.record_button.configure(text="允许保存事件" if enabled else "关闭事件保存")
            self.banner.set("已关闭事件保存" if enabled else "已授权独立事件保存")
            self.invalidate()

        self.submit("record-stop" if enabled else "record-arm", applied)

    def refresh_history(self):
        self.submit("list", self.show_history)

    def show_history(self, text):
        previous = {self.table.item(item, "values")[0]: self.table.item(item, "values")[3]
                    for item in self.table.get_children()}
        self.table.delete(*self.table.get_children())
        for slot, seq, trigger, source in parse_history(text):
            self.table.insert("", "end", values=(seq, trigger, source, previous.get(seq, "待重验")))

    def read_history(self):
        selected = self.table.selection()
        if not selected:
            return
        iid = selected[0]
        seq, trigger, source, _ = self.table.item(iid, "values")

        def display(text):
            self.event = parse_event(text, int(trigger))
            self.event_label = f"事件 {seq} · {'合成测试' if source == 'synthetic' else '传感器'} · CRC 已复核"
            self.table.set(iid, "integrity", "已复核")
            self.zoom.set("全部")
            self.invalidate()
        def failed(error):
            self.table.set(iid, "integrity", "CRC 失败" if "Device error 5" in error else "读取失败")
            self.history_info.set(f"事件 {seq} 未通过本次读取 · {service_error(error)}")

        self.submit(f"event {seq}", display, failed)

    def open_csv(self):
        path = filedialog.askopenfilename(filetypes=[("CSV", "*.csv")])
        if not path:
            return
        try:
            text = Path(path).read_text(encoding="utf-8-sig")
            rows = list(csv.DictReader(io.StringIO(text)))
            count = len(rows)
            trigger = int(rows[count//2]["time_ms"])
            self.event = parse_event(f"VERIFIED {count} {count//2}\n{text}", trigger)
            self.event_label = f"离线 CSV · {Path(path).name} · 未重验 CRC，标记窗口中点"
            self.invalidate()
        except (OSError, ValueError, IndexError, KeyError) as error:
            self.history_info.set(f"无法打开 CSV · {error}")

    def save(self, text):
        path = filedialog.asksaveasfilename(defaultextension=".csv", filetypes=[("CSV", "*.csv")])
        if path:
            try:
                Path(path).write_text(text, encoding="utf-8", newline="")
                self.banner.set(f"已导出 {Path(path).name}")
            except OSError as error:
                self.banner.set(f"保存失败 · {error}")

    def export_history(self):
        if self.event:
            self.save(self.event[3])

    def scales(self):
        return (int(self.status.get("accel_lsb_per_g", 16384)),
                int(self.status.get("gyro_lsb_per_dps", 131)))

    def export_live(self):
        points = self.active_points()
        if not points:
            self.banner.set("当前窗口没有可导出的数据")
            return
        scales = self.scales()
        output = io.StringIO(newline="")
        writer = csv.writer(output)
        writer.writerow(("sequence", "device_ms", "relative_ms", "ax_g", "ay_g", "az_g",
                         "gx_dps", "gy_dps", "gz_dps", "detector_raw", "threshold_raw",
                         "temp_adc", "light_adc", "pot_adc", "adc_generation", "adc_valid",
                         "alarm", "trigger", "detector_synthetic", "temperature_c", "temperature_status",
                         "light_relative_percent", "pot_percent", "motion_g", "threshold_g",
                         "accel_magnitude_g", "gyro_magnitude_dps",
                         "ax_raw", "ay_raw", "az_raw", "gx_raw", "gy_raw", "gz_raw", "gyro_zero_corrected"))
        start = points[0][0]
        for t, f, _, temp, light, pot in physical_samples(points, self.profile):
            accel, gyro = imu_values(f, scales, self.profile.gyro_bias)
            writer.writerow((f.sequence, f.tick, t-start, *(f"{v:.6f}" for v in (*accel, *gyro)),
                             f.metric, f.threshold,
                             f.temperature if f.adc_valid & 1 else "",
                             f.light if f.adc_valid & 2 else "",
                             f.pot if f.adc_valid & 4 else "", f.adc_generation, f.adc_valid,
                             int(bool(f.flags & 1)), int(bool(f.flags & 2)), int(bool(f.flags & 4)),
                             temp, ntc_status(self.profile, analog_value(f, 1, f.temperature)),
                             light, pot, f.metric/scales[0], f.threshold/scales[0],
                             math.hypot(*accel), math.hypot(*gyro), *f.axes, int(self.profile.gyro_bias is not None)))
        self.save(output.getvalue())

    def update_diagnostics(self):
        def value(key):
            return self.status.get(key, "—")

        mask = self.status.get("healthy")
        tasks = (" / ".join("正常" if int(mask) & (1 << i) else "滞后" for i in range(3))
                 if mask is not None else "—")
        d = {
            "任务状态": f"S / Storage / UI · {tasks}",
            "Sensor 栈": f"{value('sensor_stack_words')} words",
            "Storage 栈": f"{value('storage_stack_words')} words",
            "UI 栈": f"{value('ui_stack_words')} words",
            "RTOS 最少堆": f"{value('heap_min_bytes')} B",
            "周期目标": f"{value('sample_period_ms')} ms",
            "设备采样率": f"{value('device_sample_hz')} Hz",
            "实测接收率": f"{value('receive_hz')} Hz",
            "样本间隔": f"{value('sample_min_ms')} 至 {value('sample_max_ms')} ms · 最长 {value('max_sample_gap_ms')} ms",
            "ADC 原码": f"温度 {value('temp_raw')} · 光照 {value('light_raw')} · 电位器 {value('pot')}",
            "采样超期": value("overruns"),
            "采样错误": value("sample_errors"),
            "样本年龄": f"{value('sample_age_ms')} ms",
            "I²C 错误和恢复": f"{value('i2c_errors')} / {value('i2c_recoveries')}",
            "I²C 等待与 OLED 持锁": f"{value('i2c_wait_ms')} / {value('oled_hold_ms')} ms",
            "SPI 或超时": value("storage_io_errors"),
            "UART 与解析": f"UART {value('uart_errors')} · 板端 {value('frame_errors')} · PC {value('host_parse_errors')}",
            "DMA RX": f"循环 DMA · 溢出 {value('rx_overflows')}",
            "实时流": f"收到 {value('stream_received')} · 缺 {value('stream_missing')} · 板端丢 {value('stream_device_drops')} · 显示丢 {self.bridge.display_drops if self.bridge else 0}",
            "ADC 和 OLED": f"{value('adc_errors')} / {value('oled_errors')}",
            "Flash": f"{value('flash_capacity_bytes')} B · JEDEC {value('jedec')}",
            "记录槽位": f"{value('valid')}/{value('slots')} 正常 · {value('invalid')} 损坏 · {value('unknown')} 未知",
            "写入授权": {"1": "允许", "0": "关闭"}.get(value("write_enabled"), "—"),
            "已保存与丢弃": f"{value('saved')} / {value('dropped')}",
            "拒绝与校验": f"拒绝 {value('write_denied')} · 校验 {value('storage_verify_errors')}",
            "看门狗复位": f"IWDG {value('iwdg_reset')} · RCC {value('reset_flags')}",
        }
        for key, text in d.items():
            self.diagnostics[key].set(text)

    def paint_live(self):
        points = self.active_points()
        right = points[-1][0] if points else 0
        left = right - int(self.duration.get()) * 1000
        series, markers, synthetic = live_series(points, self.scales(), self.profile)
        names = (("温度",), ("光照",), ("X", "Y", "Z"), ("X", "Y", "Z"), ("检测", "阈值"), ("电位器",))
        for i, plot in enumerate(self.live_plots):
            if self.visible[i].get():
                plot.render(list(zip(names[i], AXES, series[i])), left, right, right, markers, synthetic)
        latest = points[-1][1] if points else None
        sensor = self.status.get("sensor_state")
        recent = self.live.points[-1][1] if self.live.points else None
        if self.bridge is None:
            state = "未连接 · 不显示实时设备状态"
        elif self.streaming and self.last_frame and time.monotonic() - self.last_frame > 3:
            state = "实时数据中断"
        else:
            state = motion_status(recent, sensor)
        activity = recording_status(self.status.get("record_activity"), self.status.get("record_result"),
                                    self.status.get("record_error"))
        mode = {"1": "已授权独立保存", "0": "未授权保存"}.get(self.status.get("record_enabled"), "等待连接")
        uptime = uptime_string(self.status["uptime_ms"]) if "uptime_ms" in self.status else "—"
        self.user_hint.set(f"{state} · {mode} · {activity} · 运行 {uptime}")
        if latest:
            self.show_measurements(latest, series)
        else:
            self.analog_hint.set("")
            self.imu_hint.set("")
        detector = " · 检测器使用合成输入，六轴保持真实" if latest and latest.flags & 4 else ""
        pause = " · 显示冻结，仍接收" if self.frozen is not None else ""
        got = int(self.status.get("stream_received", 0))
        missing = int(self.status.get("stream_missing", 0))
        loss = f"{missing/(got+missing):.2%}" if got+missing else "—"
        self.live_hint.set(f"窗口 {len(points)} 条 · 设备 {self.status.get('device_sample_hz', '—')} Hz · 接收 {self.status.get('receive_hz', '—')} Hz"
                           f" · 序列丢帧率 {loss}{pause}{detector}")

    def show_measurements(self, frame, series):
        raw = analog_value(frame, 1, frame.temperature)
        status = ntc_status(self.profile, raw)
        temperatures = series[0][0]
        temperature = temperatures[-1][1] if temperatures else None
        thermal = f"温度 {temperature:.1f} °C（{status}）" if temperature is not None else f"温度 · {status}"
        if temperature is not None:
            earlier = next(((t, val) for t, val in temperatures if val is not None), None)
            if earlier and temperatures[-1][0] - earlier[0] >= 2000:
                thermal += f"  窗口变化 {temperature-earlier[1]:+.2f} °C"
        light = series[1][0][-1][1] if series[1][0] else None
        brightness = ("光照 · 未校准" if self.profile.light is None else "光照 · 无效") if light is None else (
            f"相对光照 {light:.0f}%（{'较暗' if light < 25 else '较亮' if light > 75 else '适中'}）")
        pot = series[5][0][-1][1] if series[5][0] else None
        control = f"电位器 {pot:.0f}%（位置高则阈值高）" if pot is not None else "电位器 · 无有效读数"
        self.analog_hint.set(f"{thermal} · {brightness} · {control}")
        scales = self.scales()
        accel, gyro = imu_values(frame, scales, self.profile.gyro_bias)
        motion, threshold = frame.metric / scales[0], frame.threshold / scales[0]
        tilt = tilt_estimate(accel, gyro, motion, bool(frame.flags & 4))
        angle = (f"倾斜估计 俯仰 {tilt[0]:.1f}° 横滚 {tilt[1]:.1f}°" if tilt else "非静止 · 倾角暂停")
        self.imu_hint.set(f"加速度幅值 {math.hypot(*accel):.3f} g · 角速度幅值 {math.hypot(*gyro):.2f} °/s · "
                          f"运动 {motion:.3f} / {threshold:.3f} g（阈值的 {100*frame.metric/max(1, frame.threshold):.0f}%）· {angle}")

    def paint_history(self):
        if not self.event:
            return
        times, values, pre, _, ticks = self.event
        trigger = times[pre]
        view = self.zoom.get()
        left, right = {
            "触发前": (0, trigger), "触发后": (trigger, times[-1]),
            "触发附近 1 秒": (max(0, trigger-500), min(times[-1], trigger+500)),
        }.get(view, (0, times[-1]))
        # All firmware V1/V2 event records used fixed +/-2 g and +/-250 deg/s.
        offline = self.event_label.startswith("离线")
        accel, gyro = (1, 1) if offline else (16384, 131)
        units_name = ("原码", "原码") if offline else ("g", "°/s")
        metrics = []
        for group, plot in enumerate(self.history_plots):
            plot.unit = units_name[group]
            curves = []
            for axis, color, data in zip("XYZ", AXES, values[group*3:group*3+3]):
                units = [v / (accel if group == 0 else gyro) for v in data]
                peak, rms = peak_rms(units)
                metrics.append(f"{'A' if group == 0 else 'G'}{axis} 峰 {peak:.3g} / RMS {rms:.3g}")
                curves.append((axis, color, list(zip(times, units))))
            plot.render(curves, left, right, trigger, [(trigger, "合成" in self.event_label)],
                        [(0, trigger)], show_stats=False)
        self.history_info.set(f"{self.event_label} · {len(times)} 条 · 前 {pre} / 后 {len(times)-pre}"
                              f" · 持续 {times[-1]/1000:.3f} s · 启动后 {ticks[0]}–{ticks[-1]} ms")
        self.features.set(f"加速度（{units_name[0]}） " + "   ".join(metrics[:3]) +
                          f"\n角速度（{units_name[1]}） " + "   ".join(metrics[3:]))

    def tick(self):
        if self.bridge is not None:
            for _ in range(500):
                try:
                    event = self.bridge.messages.get_nowait()
                except queue.Empty:
                    break
                kind = event[0]
                if kind == "ready":
                    self.streaming = False
                    self.submit("start", self.stream_changed)
                elif kind == "sample":
                    self.live.append(event[1])
                    self.last_frame = time.monotonic()
                    self.invalidate()
                elif kind == "reset":
                    self.clear_live()
                elif kind == "error":
                    self.banner.set(event[1])
                elif kind == "reply" and self.waiting and self.waiting[0] == event[1]:
                    callback, on_error = self.waiting[1:]
                    self.waiting = None
                    try:
                        if event[2]:
                            callback(event[3])
                        else:
                            if on_error:
                                on_error(event[3])
                            self.banner.set(f"请求失败 · {service_error(event[3])}")
                    except (ValueError, IndexError, KeyError) as error:
                        self.banner.set(f"设备数据异常 · {error}")
                elif kind == "closed":
                    self.bridge = self.waiting = None
                    self.streaming = False
                    self.connect_button.configure(text="连接")
                    self.banner.set("串口已断开" + (f" · {event[1]}" if event[1] else ""))
                    if self.closing:
                        self.root.destroy()
                        return
                    break
            now = time.monotonic()
            if self.bridge and self.waiting is None and now - self.last_poll >= 1:
                self.last_poll = now
                self.submit("snapshot", self.update_device)
            if self.streaming and self.last_frame and now - self.last_frame > 3:
                self.banner.set("实时数据暂未到达 · 检查串口或设备是否已复位")
        if self.dirty:
            tab = self.tabs.select()
            if tab == str(self.live_page):
                self.paint_live()
            elif tab == str(self.history_page):
                self.paint_history()
            self.dirty = False
        self.root.after(125, self.tick)

    def close(self):
        if self.bridge:
            self.closing = True
            self.bridge.close()
        else:
            self.root.destroy()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-csv", type=Path)
    args = parser.parse_args()
    if args.check_csv:
        text = args.check_csv.read_text(encoding="utf-8-sig")
        rows = list(csv.DictReader(io.StringIO(text)))
        trigger = int(rows[len(rows)//2]["time_ms"])
        data = parse_event(f"VERIFIED {len(rows)} {len(rows)//2}\n{text}", trigger)
        print(f"samples={len(data[0])} channels={len(data[1])} trigger_offset_ms={data[0][data[2]]}")
        return
    root = tk.Tk()
    if root.tk.call("tk", "windowingsystem") == "win32":
        root.iconbitmap(default=str(Path(__file__).with_name("edm.ico")))
    Studio(root)
    root.mainloop()


if __name__ == "__main__":
    main()
