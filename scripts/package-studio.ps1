param(
    [string]$Python = 'python',
    [string]$MinGWLicenses
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root 'dist'
$work = Join-Path $dist 'pyinstaller-build'
$bundle = Join-Path $dist 'EDM Studio'
$cli = Join-Path $root 'host/edm.exe'
$icon = Join-Path $root 'host/edm.ico'

if (!$MinGWLicenses) {
    $gcc = (Get-Command gcc.exe -CommandType Application).Source
    $MinGWLicenses = Join-Path (Split-Path -Parent (Split-Path -Parent $gcc)) 'licenses'
}
$licenseFiles = @{
    'GCC-GPL-3.txt' = Join-Path $MinGWLicenses 'gcc/COPYING3'
    'GCC-Runtime-Exception.txt' = Join-Path $MinGWLicenses 'gcc/COPYING.RUNTIME'
    'MinGW-w64-runtime.txt' = Join-Path $MinGWLicenses 'mingw-w64/COPYING.MinGW-w64-runtime.txt'
    'MinGW-w64.txt' = Join-Path $MinGWLicenses 'mingw-w64/COPYING.MinGW-w64.txt'
}
$base = & $Python -c 'import sys; import tkinter; print(sys.base_prefix)'
if ($LASTEXITCODE -ne 0) { throw 'Windows Python with Tcl/Tk is required.' }
$licenseFiles['Python.txt'] = Join-Path $base 'LICENSE.txt'
$licenseFiles['Tk.txt'] = Join-Path $base 'tcl/tk8.6/license.terms'
$licenseFiles['Tcl.txt'] = Join-Path $root 'docs/licenses/Tcl.txt'
$licenseFiles['zlib.txt'] = Join-Path $root 'docs/licenses/zlib.txt'
foreach ($item in $licenseFiles.Values) {
    if (!(Test-Path -LiteralPath $item -PathType Leaf)) { throw "Missing runtime notice: $item" }
}

& powershell.exe -NoProfile -File (Join-Path $PSScriptRoot 'build-host.ps1') -Standalone
if ($LASTEXITCODE -ne 0) { throw 'Failed to build the C++ serial bridge.' }
$imports = & objdump.exe -p $cli
if ($LASTEXITCODE -ne 0 -or ($imports -match 'DLL Name: lib(gcc|stdc\+\+|winpthread)')) {
    throw 'The serial bridge must link the MinGW runtime statically.'
}
New-Item -ItemType Directory -Force -Path $dist | Out-Null
& $Python -m PyInstaller --noconfirm --clean --onedir --windowed --noupx --name 'EDM Studio' `
    --distpath $dist --workpath $work --specpath $work `
    --exclude-module _ssl --exclude-module _hashlib --exclude-module _bz2 --exclude-module _lzma --exclude-module _zstd `
    --icon $icon --add-data "${icon}:." --add-binary "${cli}:." (Join-Path $root 'host/studio.py')
if ($LASTEXITCODE -ne 0) { throw 'PyInstaller failed.' }

# Windows 10/11 provide UCRT. Avoid packaging DLL copies found on the build machine.
$runtime = Join-Path $bundle '_internal'
Get-ChildItem -LiteralPath $runtime -File |
    Where-Object { $_.Name -like 'api-ms-win-*.dll' -or $_.Name -ieq 'ucrtbase.dll' } |
    Remove-Item
Copy-Item -LiteralPath (Join-Path $base 'vcruntime140.dll') -Destination (Join-Path $runtime 'VCRUNTIME140.dll') -Force

$notices = Join-Path $bundle 'licenses'
New-Item -ItemType Directory -Force -Path $notices | Out-Null
foreach ($entry in $licenseFiles.GetEnumerator()) {
    Copy-Item -LiteralPath $entry.Value -Destination (Join-Path $notices $entry.Key)
}
Copy-Item -LiteralPath (Join-Path $root 'docs/WINDOWS-README.txt') -Destination (Join-Path $bundle 'README.txt')
Copy-Item -LiteralPath (Join-Path $root 'host/Launch-EDM-Studio.bat') -Destination $bundle
$zip = Join-Path $dist 'EDM-Studio-Windows.zip'
Compress-Archive -LiteralPath $bundle -DestinationPath $zip -Force
Get-FileHash -Algorithm SHA256 -LiteralPath $zip | Format-List Algorithm,Hash,Path
