param([string]$Port = 'COM3')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cli = Join-Path $root 'host/edm.exe'
function Get-ProtocolStats {
    $lines = & $cli $Port stats
    if ($LASTEXITCODE -ne 0) { throw 'stats failed' }
    $values = @{}
    foreach ($line in $lines) {
        if ($line -match '^([^=]+)=(\d+)$') { $values[$Matches[1]] = [uint32]$Matches[2] }
    }
    $values
}
$before = Get-ProtocolStats
$serial = [IO.Ports.SerialPort]::new($Port, 115200, 'None', 8, 'One')
$serial.ReadTimeout = 220
$serial.WriteTimeout = 500
[byte[]]$badCrc = 165,90,1,1,177,0,0,239,45,98,134
[byte[]]$badLength = 165,90,1,1,177,255,0
[byte[]]$valid = 165,90,1,1,178,0,0,182,147,36,133
try {
    $serial.Open()
    foreach ($bad in @($badCrc,$badLength)) {
        $serial.Write($bad, 0, $bad.Length)
        try {
            $null = $serial.ReadByte()
            throw 'Malformed request received an unexpected reply'
        } catch [TimeoutException] {
            'PASS malformed frame rejected without reply'
        }
    }
    $serial.Write($valid, 0, 4)
    Start-Sleep -Milliseconds 25
    $serial.Write($valid, 4, $valid.Length - 4)
    $reply = [byte[]]::new(37)
    for ($i=0;$i -lt $reply.Length;$i++) { $reply[$i] = $serial.ReadByte() }
    if (($reply[0..7] -join ',') -ne '165,90,1,129,178,26,0,0') {
        throw 'Fragmented request response header mismatch'
    }
    'PASS fragmented request accepted and ID echoed'
} finally {
    $serial.Dispose()
}
$after = Get-ProtocolStats
if ($after.frame_errors -ne ($before.frame_errors + 2) -or $after.uart_errors -ne $before.uart_errors) {
    throw "Protocol counter discrepancy: frame $($before.frame_errors) -> $($after.frame_errors), UART $($before.uart_errors) -> $($after.uart_errors)"
}
"PASS frame_errors: $($before.frame_errors) -> $($after.frame_errors); uart_errors: $($after.uart_errors)"
