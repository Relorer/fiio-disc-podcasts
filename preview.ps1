param(
    [ValidateRange(1,3)][int]$Scale = 2,
    [switch]$NoWatch,
    [switch]$Screenshots
)
$ErrorActionPreference = 'Stop'
$options = @('--scale', $Scale)
if ($NoWatch) { $options += '--no-watch' }
if ($Screenshots) { $options += '--screenshots' }
python -B "$PSScriptRoot/scripts/preview/run.py" @options
if ($LASTEXITCODE -ne 0) { throw "Preview failed ($LASTEXITCODE)" }
