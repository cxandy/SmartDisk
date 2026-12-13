param([Parameter(Mandatory=$true)][string]$Port, [int]$Baud = 460800, [switch]$FirstFlash)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')
$readerBuild = Join-Path (Split-Path -Parent $PSScriptRoot) 'build'
if ($FirstFlash) {
    $readerRelease = Join-Path (Split-Path -Parent $PSScriptRoot) 'release'
    $readerImage = Join-Path $readerRelease 'wireless_tf_reader-first-flash.bin'
    $readerManifest = Get-Content -LiteralPath (Join-Path $readerRelease 'manifest.json') -Raw | ConvertFrom-Json
    $readerExpected = $readerManifest.sha256.'wireless_tf_reader-first-flash.bin'
    if ((Get-FileHash -LiteralPath $readerImage -Algorithm SHA256).Hash -ne $readerExpected) { throw 'Merged image SHA256 mismatch.' }
    Write-Host 'First flash replaces saved NVS/OTA state. Use the matching board revision; see README.md.'
    & python -m esptool --chip esp32s3 --port $Port --baud $Baud --before no_reset --after watchdog_reset write_flash --flash_mode dio --flash_size 16MB --flash_freq 80m 0x0 $readerImage
    if ($LASTEXITCODE -ne 0) { throw 'First flash failed. Check ROM straps and COM port.' }
    return
}
if (!(Test-Path -LiteralPath (Join-Path $readerBuild 'flash_args'))) { throw 'Build first with scripts/build.ps1.' }
Write-Host '2026-10-29 board: hold GPIO0/BOOT low at power-on. GPIO46 must be free of the old LCD pull-up; do not ground LCD_RST/GPIO3. See README.md.'
Push-Location -LiteralPath $readerBuild
try {
    & python -m esptool --chip esp32s3 --port $Port --baud $Baud --before no_reset --after watchdog_reset write_flash '@flash_args'
    if ($LASTEXITCODE -ne 0) { throw 'Flash failed. Verify ROM download straps and COM port.' }
} finally { Pop-Location }
