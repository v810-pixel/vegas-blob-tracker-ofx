$ErrorActionPreference = "Stop"

$zig = (Get-Command zig -ErrorAction SilentlyContinue).Source
if (-not $zig) {
    $zig = (Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Filter "zig.exe" -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1).FullName
}
if (-not $zig) {
    throw "zig.exe not found. Install Zig first: winget install -e --id zig.zig"
}

$outDir = Join-Path $PSScriptRoot "BlobTracker.ofx.bundle\Contents\Win64"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$outFile = Join-Path $outDir "BlobTracker.ofx"

& $zig cc -shared -O2 -Wall -o $outFile (Join-Path $PSScriptRoot "blob_tracker.c")
Write-Host "Built: $outFile"
