param([switch]$Artifacts)
$ErrorActionPreference = 'Stop'
# Host checks deliberately do not require an ESP-IDF installation.
$readerRoot = Split-Path -Parent $PSScriptRoot
Push-Location -LiteralPath $readerRoot
try {
    foreach ($readerTest in @('scripts/lock_dependencies.py', 'tests/check_hardware.py',
            'tests/test_storage_guard.py', 'tests/test_web_safety.py', 'tests/test_host_posix.py', 'tests/test_settings.py', 'tests/test_smb_config_runtime.py')) {
        & python $readerTest
        if ($LASTEXITCODE -ne 0) { throw "Failed: $readerTest" }
    }
    & node tests/test_web_ui.cjs
    if ($LASTEXITCODE -ne 0) { throw 'Web UI test failed.' }
    if ($Artifacts) {
        & python tests/check_artifacts.py
        if ($LASTEXITCODE -ne 0) { throw 'Built artifact validation failed.' }
    }
} finally { Pop-Location }
