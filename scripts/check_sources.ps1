# Syntax-checks every app/src/*.c on the Windows host with the MSYS2 gcc.
#
# The real build happens in Linux (see build_wsl.sh): the MIPS toolchain in
# sdk/toolchain is a Linux x86_64 binary and cannot run on Windows. This check
# is a fast pre-flight pass: it catches typos, missing declarations and style
# errors (the same -Wall -Wextra -Werror the MIPS build uses).
#
# Linux-only headers that do not exist on Windows are stubbed in host_stubs/.
# The stubs only declare the handful of functions/macros the sources use; they
# never affect the target build, which always compiles against the real
# glibc headers.
#
# Usage:  powershell -ExecutionPolicy Bypass -File scripts\check_sources.ps1

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$app = Join-Path $root 'app\src'
$stubs = Join-Path $PSScriptRoot 'host_stubs'
$sdk = Join-Path $root 'sdk'
$tp = Join-Path $sdk 'third_party'

$gcc = 'C:\msys64\ucrt64\bin\gcc.exe'
if (-not (Test-Path $gcc)) { $gcc = 'gcc' }
# gcc.exe needs its own bin directory on PATH to find cc1 and the runtime DLLs.
$env:PATH = "$(Split-Path $gcc);$env:PATH"

$include = @(
  "-I$stubs",
  "-I$tp\lvgl\include",
  "-I$tp\lvgl\include\lvgl\src",
  "-I$tp\freetype\include\freetype2",
  "-I$tp\lv_drivers",
  "-I$tp\lv_drivers\display",
  "-I$tp\lv_drivers\indev",
  "-I$tp\tinyalsa\include\tinyalsa",
  "-I$sdk\include",
  "-I$tp\fiio_decoder\include"
)
$defines = @(
  '-D_GNU_SOURCE',
  '-DLV_CONF_INCLUDE_SIMPLE',
  '-DLV_LVGL_H_INCLUDE_SIMPLE',
  '-DMAKE_SCREEN_RESOLUTION=2',
  '-DMAKE_FBIO_WAITFORVSYNC',
  '-DLV_MAKE_BY_MIPS'
)

$failed = 0
Push-Location $app
try {
  foreach ($file in Get-ChildItem *.c | Sort-Object Name) {
    $ErrorActionPreference = 'Continue'
    $output = & $gcc -fsyntax-only -std=gnu11 -Wall -Wextra -Werror `
      -include "$stubs\host_extra.h" @include @defines $file.Name 2>&1 | Out-String
    $ErrorActionPreference = 'Stop'
    if ($LASTEXITCODE -eq 0) {
      Write-Host ("OK   " + $file.Name) -ForegroundColor Green
    } else {
      $failed = 1
      Write-Host ("FAIL " + $file.Name) -ForegroundColor Red
      $output | ForEach-Object { Write-Host ("     " + $_) }
    }
  }
} finally {
  Pop-Location
}
exit $failed