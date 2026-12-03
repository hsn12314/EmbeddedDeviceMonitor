$root = Split-Path -Parent $PSScriptRoot
Push-Location $root
try {
    gcc -std=c99 -Wall -Wextra -Werror -Itests -ICore/Inc tests/test_w25q.c Core/Src/w25q.c -o tests/test_w25q.exe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    ./tests/test_w25q.exe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    gcc -std=c99 -Wall -Wextra -Werror -Itests -ICore/Inc tests/test_app.c Core/Src/health.c Core/Src/capture.c Core/Src/monitor.c Core/Src/ring_buffer.c Core/Src/protocol.c Core/Src/flash_log.c -o tests/test_app.exe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    ./tests/test_app.exe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    gcc -std=c99 -Wall -Wextra -Werror -Itests -ICore/Inc tests/test_peripherals.c Core/Src/mpu6500.c Core/Src/oled.c Core/Src/adc_sensor.c -o tests/test_peripherals.exe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    ./tests/test_peripherals.exe
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
