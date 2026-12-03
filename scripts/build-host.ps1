param([switch]$Standalone)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$linkFlags = @()
if ($Standalone) { $linkFlags = @("-static") }
$object = Join-Path $root 'host/protocol.o'
try {
    gcc -std=c99 -Wall -Wextra -Werror -I"$root/Core/Inc" -c "$root/Core/Src/protocol.c" -o $object
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    g++ -std=c++17 -Wall -Wextra -Werror -I"$root/Core/Inc" "$root/host/main.cpp" $object @linkFlags -o "$root/host/edm.exe"
    exit $LASTEXITCODE
} finally {
    if (Test-Path -LiteralPath $object) { Remove-Item -LiteralPath $object }
}
