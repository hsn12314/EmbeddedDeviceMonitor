param(
    [string]$Port = 'COM3',
    [ValidateRange(5,900)][int]$Seconds = 60
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cli = Join-Path $root 'host/edm.exe'
function Invoke-Edm([string]$Command) {
    $response = & $cli $Port $Command
    if ($LASTEXITCODE -ne 0) { throw "edm $Command failed" }
    $response
}
function Read-SampleCount {
    $sampleLine = Invoke-Edm status
    if ($sampleLine -notmatch '^samples=(\d+) ') { throw 'Invalid status response' }
    [uint32]$Matches[1]
}
$timer = [Diagnostics.Stopwatch]::StartNew()
$first = Read-SampleCount
$t0 = $timer.Elapsed.TotalSeconds
$requests = 0
$maxLatency = 0.0
while ($timer.Elapsed.TotalSeconds - $t0 -lt $Seconds) {
    Start-Sleep -Milliseconds 400
    $start = $timer.Elapsed.TotalSeconds
    $last = Read-SampleCount
    $t1 = $timer.Elapsed.TotalSeconds
    $maxLatency = [Math]::Max($maxLatency, ($t1 - $start) * 1000)
    ++$requests
}
$samples = ([int64]$last - $first + 4294967296L) % 4294967296L
'wall_seconds={0:F3} samples_delta={1} observed_hz={2:F3} status_requests={3} max_cli_status_ms={4:F1}' -f ($t1-$t0),$samples,($samples/($t1-$t0)),$requests,$maxLatency
Invoke-Edm status
Invoke-Edm stats
