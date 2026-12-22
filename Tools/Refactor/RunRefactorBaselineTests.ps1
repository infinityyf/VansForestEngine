param(
    [string]$SourceRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path,
    [string]$Executable,
    [string]$OutputRoot = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..")).Path "EngineDoc\07_Evidence\Architecture\Refactor_2026-09-22\A0_Baseline\Tests"),
    [int]$TimeoutSeconds = 120,
    [int]$MaxLogBytes = 2097152,
    [string[]]$Selectors
)

$ErrorActionPreference = 'Stop'
if (!$Executable) {
    $Executable = Join-Path $SourceRoot "../.build/cmake-win/ForestEngine/Debug/ForestContractTests.exe"
}
$binary = Get-Item -LiteralPath $Executable
$config = $binary.Directory.Name
$build = $binary.Directory.Parent.Parent.FullName
if ($binary.Name -ne 'ForestContractTests.exe' -or !(Test-Path -LiteralPath "$build/CTestTestfile.cmake")) {
    throw "Expected ForestContractTests in the configured CMake build tree"
}
$selection = @('-L', '^baseline$')
if ($Selectors) {
    $registered = (& "$PSScriptRoot/CheckCTestRegistry.ps1" -SourceRoot $SourceRoot -PassThru).Registrations
    $names = foreach ($selector in $Selectors) {
        if ($selector -notin $registered.selector) { throw "Unknown registered selector: $selector" }
        ($registered | Where-Object selector -eq $selector).name
    }
    $selection = @('-R', "^($($names -join '|'))$")
}
New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null
ctest --test-dir $build -C $config @selection --no-tests=error --output-on-failure `
    --timeout $TimeoutSeconds --test-output-size-passed $MaxLogBytes --test-output-size-failed $MaxLogBytes `
    --output-junit "$OutputRoot/$config.xml"
exit $LASTEXITCODE
