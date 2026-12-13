param(
    [string]$IdfRoot = $(if ($env:READER_IDF_ROOT) { $env:READER_IDF_ROOT } else { 'C:\esp\v5.5.5\esp-idf' }),
    [string]$ToolsRoot = $(if ($env:READER_TOOLS_ROOT) { $env:READER_TOOLS_ROOT } else { 'C:\Espressif' })
)
$ErrorActionPreference = 'Stop'
$env:IDF_PATH = $IdfRoot
$env:IDF_TOOLS_PATH = $ToolsRoot
$env:IDF_PYTHON_ENV_PATH = Join-Path $ToolsRoot 'python_env\idf5.5_py3.11_env'
$env:IDF_COMPONENT_MANAGER = '0'
$env:IDF_TARGET = 'esp32s3'
$env:ESP_ROM_ELF_DIR = Join-Path $ToolsRoot 'tools\esp-rom-elfs\20241011'
$env:PYTHONUTF8 = '1'
$env:PROCESSOR_ARCHITECTURE = 'AMD64'
$readerBins = @(
    (Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts'),
    (Join-Path $ToolsRoot 'tools\xtensa-esp-elf\esp-14.2.0_20260121\xtensa-esp-elf\bin'),
    (Join-Path $ToolsRoot 'tools\cmake\3.30.2\bin'),
    (Join-Path $ToolsRoot 'tools\ninja\1.12.1'),
    (Join-Path $IdfRoot 'tools')
)
foreach ($readerBin in $readerBins) {
    if (!(Test-Path -LiteralPath $readerBin)) { throw "Missing pinned tool directory: $readerBin" }
}
if (!(Test-Path -LiteralPath (Join-Path $IdfRoot 'tools\idf.py'))) { throw 'ESP-IDF 5.5.5 is required.' }
$env:PATH = ($readerBins -join ';') + ';' + $env:PATH
# Process-local only; no profiles or global tool selection are changed.
