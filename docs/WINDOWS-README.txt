EDM Studio for Windows
======================

1. Extract the ZIP. Keep the _internal folder beside EDM Studio.exe.
2. Double-click EDM Studio.exe. No Python installation is required.
3. Connect the serial adapter, select its COM port, then click Connect.
4. Use the Live, History and Diagnostics tabs in the application. Choose
   the destination when exporting CSV. Calibration stays in
   %LOCALAPPDATA%\EDM Studio\measurements.json.

This is a Windows x64 preview. The CH340 driver is a system prerequisite.
If the port is missing, check Windows Device Manager and the USB adapter.
Close other serial terminal programs before connecting.

Third-party runtime notices are in licenses/. Microsoft runtime DLLs
included with CPython are for use on Windows under their applicable terms.
