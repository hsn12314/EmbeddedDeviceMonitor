# EDM Studio 的 Windows 构建

使用 Windows 10/11 x64。解压发行 ZIP 后直接双击 `EDM Studio.exe`，同级的 `_internal` 目录需要完整保留。也可双击 `Launch-EDM-Studio.bat`。源码目录中的同名脚本用 `pythonw.exe` 启动 `studio.py`，需要事先构建 `edm.exe`。

## 重新打包

使用 Windows x64、CPython 3.14.0（含 Tcl/Tk 8.6.15）及 MinGW-w64 GCC 14.2 系列。确保 `gcc.exe`、`g++.exe` 和 `objdump.exe` 在 PATH 上。在项目根目录执行：

```powershell
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r scripts/requirements-package.txt
powershell -File scripts/package-studio.ps1 -Python .\.venv\Scripts\python.exe
```

脚本会生成 `dist/EDM-Studio-Windows.zip` 并显示 SHA-256。若工具链许可证目录布局不同，可传 `-MinGWLicenses` 指向包含 `gcc` 和 `mingw-w64` 许可子目录的位置。ZIP 用于发行附件，`dist/` 是本地生成目录。重新构建可复现打包步骤，ZIP 时间戳随构建而变化。

Python/Tk、C++ 串口进程与图标随包分发。可执行程序未签名。Windows 需要可用的 CH340 驱动。主机校准写到 `%LOCALAPPDATA%/EDM Studio/measurements.json`，历史和实时 CSV 由用户选择保存位置。
