"""Physical quantities and local calibration for EDM Studio."""
from dataclasses import asdict, dataclass
import json
import math
import os
from pathlib import Path
import statistics

ADC_MAX = 4095
NTC_RAIL_MARGIN = 2
KELVIN_25_C = 298.15
PROFILE_PATH = Path(os.environ.get("LOCALAPPDATA", Path.home())) / "EDM Studio" / "measurements.json"


def finite_number(value, name):
    number = float(value)
    if not math.isfinite(number):
        raise ValueError(f"{name}必须为有限数字")
    return number


@dataclass
class Ntc:
    series_ohm: float
    nominal_ohm: float
    beta_k: float
    side: str
    offset_c: float | None = None

    def __post_init__(self):
        for name in ("series_ohm", "nominal_ohm", "beta_k"):
            value = finite_number(getattr(self, name), name)
            if value <= 0:
                raise ValueError("电阻和 B 值必须大于 0")
            setattr(self, name, value)
        if self.side not in ("low", "high"):
            raise ValueError("请选择分压中 NTC 所在侧")
        if self.offset_c is not None:
            self.offset_c = finite_number(self.offset_c, "温度偏移")

    def temperature(self, adc, apply_offset=True):
        if adc is None or adc <= NTC_RAIL_MARGIN or adc >= ADC_MAX - NTC_RAIL_MARGIN:
            return None
        try:
            ratio = adc / (ADC_MAX - adc)
            resistance = self.series_ohm * (ratio if self.side == "low" else 1 / ratio)
            inverse_kelvin = 1 / KELVIN_25_C + math.log(resistance / self.nominal_ohm) / self.beta_k
            if inverse_kelvin <= 0:
                return None
            temp = 1 / inverse_kelvin - 273.15
            if apply_offset and self.offset_c is not None:
                temp += self.offset_c
            return temp if math.isfinite(temp) and temp > -273.15 else None
        except (ValueError, OverflowError, ZeroDivisionError):
            return None

    def calibrate(self, adc, reference_c):
        measured = self.temperature(adc, apply_offset=False)
        reference = finite_number(reference_c, "参考温度")
        if measured is None or reference <= -273.15:
            raise ValueError("当前 ADC 或参考温度无效")
        self.offset_c = reference - measured


@dataclass
class Light:
    dark_adc: int
    bright_adc: int

    def __post_init__(self):
        if not (0 <= self.dark_adc <= ADC_MAX and 0 <= self.bright_adc <= ADC_MAX):
            raise ValueError("明暗参考点必须在 ADC 范围内")
        if self.dark_adc == self.bright_adc:
            raise ValueError("明暗参考点必须不同")

    def percentage(self, adc):
        if adc is None or adc < 0 or adc > ADC_MAX:
            return None
        return min(100.0, max(0.0, 100.0 * (adc - self.dark_adc) / (self.bright_adc - self.dark_adc)))


@dataclass
class Profile:
    ntc: Ntc | None = None
    light: Light | None = None
    gyro_bias: tuple | None = None

    def __post_init__(self):
        if self.gyro_bias is not None:
            if len(self.gyro_bias) != 3:
                raise ValueError("陀螺仪零偏需要三个轴")
            self.gyro_bias = tuple(finite_number(v, "陀螺仪零偏") for v in self.gyro_bias)

    @classmethod
    def load(cls, path=PROFILE_PATH):
        if not path.exists():
            return cls()
        data = json.loads(path.read_text(encoding="utf-8"))
        if data.get("version") != 1:
            raise ValueError("无法识别的校准文件版本")
        return cls(Ntc(**data["ntc"]) if data["ntc"] else None,
                   Light(**data["light"]) if data["light"] else None, data["gyro_bias"])

    def save(self, path=PROFILE_PATH):
        path.parent.mkdir(parents=True, exist_ok=True)
        temp = path.with_suffix(".tmp")
        temp.write_text(json.dumps({"version": 1, **asdict(self)}, indent=2), encoding="utf-8")
        temp.replace(path)


def analog_value(frame, bit, value):
    return value if frame.adc_valid & bit and 0 <= value <= ADC_MAX else None


def ntc_status(profile, adc):
    if adc is None or adc <= NTC_RAIL_MARGIN or adc >= ADC_MAX - NTC_RAIL_MARGIN:
        return "输入无效或接近 ADC 端点"
    if profile.ntc is None:
        return "未配置 NTC 参数"
    if profile.ntc.temperature(adc) is None:
        return "温度计算无效"
    return "参数估算，未比对参考温度" if profile.ntc.offset_c is None else "已做单点修正"


def lowpass(previous, sample, alpha=.25):
    return sample if previous is None or sample is None else previous + alpha * (sample - previous)


def physical_samples(points, profile):
    """Convert ADC updates once and carry the same measurement between updates."""
    generation = None
    last_update = None
    temperature = light = pot = None
    for tick, frame in points:
        fresh = generation != frame.adc_generation
        if fresh:
            if last_update is not None and tick - last_update > 600:
                temperature = light = None
            last_update = tick
            generation = frame.adc_generation
            thermal_adc = analog_value(frame, 1, frame.temperature)
            lamp_adc = analog_value(frame, 2, frame.light)
            pot_adc = analog_value(frame, 4, frame.pot)
            temperature = lowpass(temperature, profile.ntc.temperature(thermal_adc) if profile.ntc else None)
            light = lowpass(light, profile.light.percentage(lamp_adc) if profile.light else None)
            pot = 100.0 * pot_adc / ADC_MAX if pot_adc is not None else None
        yield tick, frame, fresh, temperature, light, pot


def motion_status(frame, sensor_state):
    if sensor_state == "2":
        return "传感器故障 · 六轴采集中断"
    if sensor_state == "0" or frame is None:
        return "等待有效采样"
    if frame.flags & 1:
        return "运动异常报警" if frame.metric >= frame.threshold else "报警保持 · 等待恢复"
    if frame.metric * 100 >= frame.threshold * 80:
        return "接近运动阈值"
    return "监测正常"


def recording_status(activity, latest, error):
    if activity in ("1", "2", "3"):
        return {"1": "正在采集故障窗口", "2": "事件等待保存", "3": "正在保存事件"}[activity]
    result = {"4": "最近事件已保存", "6": "未获授权，事件未保存",
              "7": "存储区不可用，事件未保存", "8": "队列繁忙，事件已丢弃"}.get(latest)
    if latest == "5":
        reason = {"4": "Flash 通信失败", "5": "Flash 等待超时", "6": "Flash 拒绝写入",
                  "7": "数据复核失败", "8": "没有可用的安全槽位"}.get(error, "Flash 操作失败")
        result = f"保存失败 · {reason}"
    return result or "尚无事件"


def service_error(error):
    errors = {"Device error 1": "当前固件不支持此操作",
              "Device error 2": "设备正在处理上一项请求",
              "Device error 3": "事件已不存在",
              "Device error 4": "设备读取失败，请检查连接或存储",
              "Device error 5": "事件完整性复核失败",
              "Device error 6": "发现未知或损坏数据，已阻止写入"}
    return errors.get(error, "设备未及时响应" if "timeout" in error else error)


def imu_values(frame, scales, bias=None):
    accel_scale, gyro_scale = scales
    bias = bias or (0, 0, 0)
    accel = tuple(value / accel_scale for value in frame.axes[:3])
    gyro = tuple(value / gyro_scale - offset for value, offset in zip(frame.axes[3:], bias))
    return accel, gyro


def stationary_bias(points, scales):
    if not points or points[-1][0] - points[0][0] < 1500 or len(points) < 75:
        raise ValueError("请保持设备静止并采集至少 1.5 秒")
    for (left, old), (right, new) in zip(points, points[1:]):
        if right - left > 35 or right <= left or (new.sequence - old.sequence) & 0xFFFFFFFF != 1:
            raise ValueError("采样窗口存在间断，请重新采集")
    values = [imu_values(frame, scales) for _, frame in points]
    if (any(not .9 <= math.hypot(*accel) <= 1.1 for accel, _ in values) or
            any(frame.flags & 4 for _, frame in points)):
        raise ValueError("请移除测试信号并让设备保持静止")
    for axis in zip(*(value[0] for value in values)):
        if max(axis) - min(axis) > .05:
            raise ValueError("加速度变化过大，请保持静止")
    bias = []
    for axis in zip(*(value[1] for value in values)):
        mean = statistics.fmean(axis)
        if max(axis) - min(axis) > 2 or abs(mean) > 8:
            raise ValueError("角速度变化或零点偏差过大，请保持静止")
        bias.append(mean)
    return tuple(bias)


def tilt_estimate(accel, gyro, motion_g, synthetic=False):
    if synthetic or not .9 <= math.hypot(*accel) <= 1.1 or math.hypot(*gyro) > 5 or motion_g > .04:
        return None
    ax, ay, az = accel
    return math.degrees(math.atan2(-ax, math.hypot(ay, az))), math.degrees(math.atan2(ay, az))


def uptime_string(ms):
    seconds = int(ms) // 1000
    return f"{seconds // 3600:02}:{seconds // 60 % 60:02}:{seconds % 60:02}"
