param([switch]$Clean, [switch]$Package)
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'scripts/build.ps1') -Clean:$Clean -Package:$Package
