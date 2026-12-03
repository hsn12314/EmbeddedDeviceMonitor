param([string]$Keil, [string]$Log = 'build.log')

$ErrorActionPreference = 'Stop'
if ($Keil) {
    $Keil = (Resolve-Path -LiteralPath $Keil).Path
} else {
    $Keil = (Get-Command UV4.exe -CommandType Application -ErrorAction Stop).Source
}
if ($Log -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*[.]log$') {
    throw 'Pass a simple .log filename for the build report.'
}

$root = Split-Path -Parent $PSScriptRoot
$mdk = Join-Path $root 'MDK-ARM'
$logPath = Join-Path $mdk $Log
if (Test-Path -LiteralPath $logPath) {
    Remove-Item -LiteralPath $logPath
}
$build = Start-Process $Keil -WorkingDirectory $mdk -WindowStyle Hidden -Wait -PassThru -ArgumentList "-r EmbeddedDeviceMonitor.uvprojx -t EmbeddedDeviceMonitor -o $Log"
Get-Content -LiteralPath $logPath
exit $build.ExitCode
