"""Small local calibration dialog. Calibrations never write MCU or NOR Flash."""
import statistics
import tkinter as tk
from tkinter import messagebox, ttk

from measurements import Light, Ntc, Profile, analog_value, stationary_bias


class CalibrationDialog:
    def __init__(self, parent, profile, get_points, get_scales, on_save):
        self.window = tk.Toplevel(parent)
        self.window.title("测量配置和校准")
        self.window.transient(parent)
        self.get_points, self.get_scales, self.on_save = get_points, get_scales, on_save
        self.reference_signature = self.signature(profile.ntc)
        self.offset = profile.ntc.offset_c if profile.ntc else None
        self.bias = profile.gyro_bias
        self.note = tk.StringVar(
            value="配置仅保存在这台电脑。请使用实测参数，留空可关闭对应换算。"
        )
        self.fields = {}
        box = ttk.Frame(self.window, padding=14)
        box.pack(fill="both", expand=True)

        def field(row, key, label, value=""):
            var = tk.StringVar(value="" if value is None else value)
            self.fields[key] = var
            ttk.Label(box, text=label).grid(row=row, column=0, sticky="w", pady=3)
            ttk.Entry(box, textvariable=var, width=16).grid(row=row, column=1, sticky="ew", padx=6)

        n = profile.ntc
        field(0, "series", "固定电阻 Ω", n.series_ohm if n else "")
        field(1, "nominal", "NTC 在 25 °C 时阻值 Ω", n.nominal_ohm if n else "")
        field(2, "beta", "NTC B 值 K", n.beta_k if n else "")
        self.side = tk.StringVar(value="接地侧" if n and n.side == "low" else "电源侧" if n else "")
        ttk.Label(box, text="NTC 位于分压的哪一侧").grid(row=3, column=0, sticky="w")
        ttk.Combobox(box, textvariable=self.side, values=("接地侧", "电源侧"),
                     state="readonly", width=14).grid(row=3, column=1, sticky="ew", padx=6)
        field(4, "reference", "参考温度计读数 °C")
        ttk.Button(box, text="采集当前温度作单点修正", command=self.calibrate_temperature).grid(row=4, column=2, pady=3)
        self.offset_text = tk.StringVar()
        self.update_offset()
        ttk.Label(box, textvariable=self.offset_text).grid(row=5, column=0, columnspan=3, sticky="w")
        light = profile.light
        field(6, "dark", "暗处参考 ADC", light.dark_adc if light else "")
        field(7, "bright", "亮处参考 ADC", light.bright_adc if light else "")
        ttk.Button(box, text="采集暗处", command=lambda: self.capture_light("dark")).grid(row=6, column=2)
        ttk.Button(box, text="采集亮处", command=lambda: self.capture_light("bright")).grid(row=7, column=2)
        self.bias_text = tk.StringVar()
        self.update_bias()
        ttk.Label(box, textvariable=self.bias_text).grid(row=8, column=0, columnspan=2, sticky="w")
        ttk.Button(box, text="采集静止陀螺仪零偏", command=self.calibrate_gyro).grid(row=8, column=2, pady=5)
        ttk.Button(box, text="移除温度单点修正", command=self.clear_offset).grid(row=9, column=1, pady=5)
        ttk.Button(box, text="移除陀螺仪零偏", command=self.clear_bias).grid(row=9, column=2, pady=5)
        ttk.Label(box, textvariable=self.note, wraplength=470).grid(row=10, column=0, columnspan=3, sticky="w", pady=7)
        ttk.Button(box, text="保存配置", command=self.save).grid(row=11, column=2, pady=3)

    @staticmethod
    def signature(ntc):
        return (ntc.series_ohm, ntc.nominal_ohm, ntc.beta_k, ntc.side) if ntc else None

    def update_offset(self):
        self.offset_text.set("温度未比对参考温度计" if self.offset is None else
                             f"当前单点修正 {self.offset:+.3f} °C，仅对原参数有效")

    def update_bias(self):
        self.bias_text.set("陀螺仪未做本机静止零偏校准" if self.bias is None else
                           "静止零偏 " + " / ".join(f"{v:+.3f}" for v in self.bias) + " °/s")

    def ntc(self):
        parameters = [self.fields[key].get().strip() for key in ("series", "nominal", "beta")]
        if not any(parameters):
            return None
        side = {"接地侧": "low", "电源侧": "high"}.get(self.side.get())
        model = Ntc(*parameters, side)
        if self.signature(model) == self.reference_signature:
            model.offset_c = self.offset
        return model

    def adc_median(self, bit, name):
        points = self.get_points(1)
        values = {f.adc_generation: value for _, f in points
                  if (value := analog_value(f, bit, getattr(f, name))) is not None}
        if len(values) < 3:
            raise ValueError("实时连接至少需要三个有效 ADC 更新才可校准")
        return statistics.median(values.values())

    def calibrate_temperature(self):
        try:
            ntc = self.ntc()
            if ntc is None:
                raise ValueError("请先填写实际 NTC 参数")
            ntc.calibrate(self.adc_median(1, "temperature"), self.fields["reference"].get())
            self.reference_signature = self.signature(ntc)
            self.offset = ntc.offset_c
            self.update_offset()
        except ValueError as error:
            self.note.set(f"温度校准失败 · {error}")

    def capture_light(self, field):
        try:
            self.fields[field].set(round(self.adc_median(2, "light")))
            self.note.set("已记录当前光线条件。另一个参考点应明显不同。")
        except ValueError as error:
            self.note.set(f"采集失败 · {error}")

    def calibrate_gyro(self):
        try:
            self.bias = stationary_bias(self.get_points(2), self.get_scales())
            self.update_bias()
        except ValueError as error:
            self.note.set(f"零偏校准失败 · {error}")

    def clear_offset(self):
        self.offset = None
        self.update_offset()

    def clear_bias(self):
        self.bias = None
        self.update_bias()

    def save(self):
        try:
            dark = self.fields["dark"].get().strip()
            bright = self.fields["bright"].get().strip()
            light = Light(int(dark), int(bright)) if dark or bright else None
            self.on_save(Profile(self.ntc(), light, self.bias))
        except (OSError, ValueError) as error:
            messagebox.showerror("无法保存", str(error), parent=self.window)
            return
        self.window.destroy()
