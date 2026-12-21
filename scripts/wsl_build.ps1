# One-command build for the fiio-disc-podcasts MIPS package from Windows.
#
# Copies sdk/ + app/ + scripts/ into the WSL2 Ubuntu home directory
# (Linux-native filesystem: the MIPS toolchain is slow over /mnt/c) and runs
# scripts/build_wsl.sh there. Run after `wsl --install` has completed
# (possibly after a reboot).
#
# Usage:  powershell -ExecutionPolicy Bypass -File scripts\wsl_build.ps1

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

$dists = wsl -l -q 2>$null | ForEach-Object { $_ -replace "`0", "" } | Where-Object { $_ }
if (-not $dists) {
    throw "No WSL distributions found. Run: wsl --install -d Ubuntu-24.04"
}
Write-Host "WSL distributions: $($dists -join ', ')"

$cmd = @'
set -eu
cd /mnt/c/soft/custom/podcasts 2>/dev/null || { echo "workspace not found at /mnt/c/soft/custom/podcasts"; exit 1; }
rm -rf ~/fiio-disc-podcasts
mkdir -p ~/fiio-disc-podcasts
cp -a sdk app scripts ~/fiio-disc-podcasts/
bash ~/fiio-disc-podcasts/scripts/build_wsl.sh
'@

wsl bash -lc $cmd
if ($LASTEXITCODE -ne 0) { throw "build failed with exit code $LASTEXITCODE" }

$pkg = Join-Path $root 'app\build\tfcard\apps\fiio-disc-podcasts'
if (Test-Path $pkg) {
    Write-Host ""
    Write-Host "Package on the Windows side: $pkg"
    Write-Host "Copy it to the TF card so the card shows /apps/fiio-disc-podcasts/app.json,"
    Write-Host "then tap app.json in the stock File browser on the player."
} else {
    Write-Host "WARNING: package folder not found at $pkg (check the build log above)."
}