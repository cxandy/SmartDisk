param([switch]$Clean, [switch]$Package)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')
$readerRoot = Split-Path -Parent $PSScriptRoot
Push-Location -LiteralPath $readerRoot
try {
    & python (Join-Path $PSScriptRoot 'lock_dependencies.py')
    if ($LASTEXITCODE -ne 0) { throw 'Pinned dependencies do not match the lock.' }
    if ($Clean) {
        & python (Join-Path $env:IDF_PATH 'tools\idf.py') fullclean
        if ($LASTEXITCODE -ne 0) { throw 'Clean failed.' }
    }
    & python (Join-Path $env:IDF_PATH 'tools\idf.py') build
    if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
    if ($Package) {
        & python (Join-Path $readerRoot 'tests\check_artifacts.py')
        if ($LASTEXITCODE -ne 0) { throw 'Artifact validation failed.' }
        & python (Join-Path $PSScriptRoot 'package_release.py')
        if ($LASTEXITCODE -ne 0) { throw 'Packaging failed.' }
    }
} finally { Pop-Location }
