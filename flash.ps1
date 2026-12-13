param([Parameter(Mandatory=$true)][string]$Port, [int]$Baud = 460800, [switch]$FirstFlash)
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'scripts/flash.ps1') -Port $Port -Baud $Baud -FirstFlash:$FirstFlash
