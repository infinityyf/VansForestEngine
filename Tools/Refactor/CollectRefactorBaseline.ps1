param(
    [string]$SourceRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path,
    [string]$OutputRoot = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..")).Path "EngineDoc\07_Evidence\Architecture\Refactor_2026-09-22\A0_Baseline")
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

function Invoke-GitText {
    param([string[]]$Arguments)
    $result = & git -C $SourceRoot @Arguments 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "git $($Arguments -join ' ') failed: $result"
    }
    return ($result -join "`n")
}

function Convert-ToRelativePath {
    param([string]$Path)
    return [System.IO.Path]::GetRelativePath($SourceRoot, $Path).Replace("\", "/")
}

function Get-FileInventory {
    param(
        [string[]]$Roots,
        [string[]]$Extensions
    )

    $items = foreach ($root in $Roots) {
        $absoluteRoot = Join-Path $SourceRoot $root
        if (-not (Test-Path -LiteralPath $absoluteRoot)) {
            continue
        }

        Get-ChildItem -LiteralPath $absoluteRoot -File -Recurse | Where-Object {
            $Extensions -contains $_.Extension.ToLowerInvariant()
        } | ForEach-Object {
            [pscustomobject]@{
                path = Convert-ToRelativePath $_.FullName
                size = $_.Length
                sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
            }
        }
    }

    return @($items | Sort-Object path -Unique)
}

New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null

$head = Invoke-GitText @("rev-parse", "HEAD")
$branch = Invoke-GitText @("branch", "--show-current")
$status = Invoke-GitText @("status", "--short", "--untracked-files=normal")
$trackedDiff = Invoke-GitText @("diff", "--binary")
$trackedDiffStat = Invoke-GitText @("diff", "--stat")

Set-Content -LiteralPath (Join-Path $OutputRoot "git-status.txt") -Value $status -Encoding utf8
Set-Content -LiteralPath (Join-Path $OutputRoot "tracked-diff.patch") -Value $trackedDiff -Encoding utf8
Set-Content -LiteralPath (Join-Path $OutputRoot "tracked-diff-stat.txt") -Value $trackedDiffStat -Encoding utf8

$sourceInventory = Get-FileInventory -Roots @("Source") -Extensions @(".h", ".hpp", ".cpp", ".c", ".inl")
$shaderInventory = Get-FileInventory -Roots @("EngineAssets\Shaders", "Source\Tests\Shaders") -Extensions @(".glsl", ".vert", ".frag", ".comp", ".geom", ".tesc", ".tese", ".rgen", ".rchit", ".rmiss", ".rahit", ".spv")

$sourceInventory | Export-Csv -LiteralPath (Join-Path $OutputRoot "source-inventory.csv") -NoTypeInformation -Encoding utf8
$shaderInventory | Export-Csv -LiteralPath (Join-Path $OutputRoot "shader-inventory.csv") -NoTypeInformation -Encoding utf8

$registry = & "$PSScriptRoot/CheckCTestRegistry.ps1" -SourceRoot $SourceRoot -PassThru
$selectorRows = $registry.Selectors
$ctestRows = $registry.Registrations
$selectorRows | Export-Csv -LiteralPath (Join-Path $OutputRoot "contract-selectors.csv") -NoTypeInformation -Encoding utf8
$ctestRows | Export-Csv -LiteralPath (Join-Path $OutputRoot "ctest-registrations.csv") -NoTypeInformation -Encoding utf8

$environmentPattern = '"(?<name>FORESTENGINE_[A-Z0-9_]+|SHADER_(?:COMPILER_FINGERPRINT|FORCE_RECOMPILE|MODE|COOKED_SHADER_DIR|ARTIFACT_DIR)|PIPELINE_CACHE_DIR|DISABLE_GI_RECEIVER_VISIBILITY|AUTOOPEN_ASSET|AUTOMATION_SKIP_DEFAULT_SCENE|GPU_PROFILE_DUMP_DIR)"'
$pathConstructionPattern = '(?<root>projectRoot|packageRoot|contentRoot|sourceRoot|artifactRoot|outputRoot|runtimeRoot)\s*/'
$submitRows = [Collections.Generic.List[object]]::new()
$environmentRows = [Collections.Generic.List[object]]::new()
$jsonRows = [Collections.Generic.List[object]]::new()
$singletonRows = [Collections.Generic.List[object]]::new()
$pathConstructionRows = [Collections.Generic.List[object]]::new()
foreach ($file in $sourceInventory) {
    $path = $file.path
    if ($path -notmatch '^Source/(Application|EngineCore|RuntimeExport)/.*\.(h|hpp|cpp|inl)$') { continue }
    $number = 0
    foreach ($line in [IO.File]::ReadLines((Join-Path $SourceRoot $path))) {
        ++$number
        if ($line -match 'SubmitCommands\s*\(|m_CommandBufferFinishSubmitFence') {
            $kind = if ($line -match 'SubmitCommands\s*\(') { 'submit' } else { 'fence' }
            $submitRows.Add([pscustomobject]@{
                path = $path
                line = $number
                kind = $kind
                text = $line.Trim()
            })
        }
        foreach ($match in [regex]::Matches($line, $environmentPattern)) {
            $environmentRows.Add([pscustomobject]@{
                name = $match.Groups['name'].Value
                path = $path
                line = $number
            })
        }
        if ($line -match 'nlohmann::(?:ordered_)?json|#include\s*[<"]nlohmann/json') {
            $jsonRows.Add([pscustomobject]@{
                path = $path
                line = $number
                text = $line.Trim()
            })
        }
        if ($line -match '::GetInstance\s*\(') {
            $singletonRows.Add([pscustomobject]@{
                path = $path
                line = $number
                text = $line.Trim()
            })
        }
        if ($line -match $pathConstructionPattern) {
            $pathConstructionRows.Add([pscustomobject]@{
                path = $path
                line = $number
                root = $Matches['root']
                text = $line.Trim()
            })
        }
    }
}

$submitRows | Sort-Object path, line | Export-Csv -LiteralPath (Join-Path $OutputRoot "command-buffer-call-sites.csv") -NoTypeInformation -Encoding utf8
$environmentRows | Sort-Object name, path, line -Unique | Export-Csv -LiteralPath (Join-Path $OutputRoot "environment-inputs.csv") -NoTypeInformation -Encoding utf8
$jsonRows | Sort-Object path, line | Export-Csv -LiteralPath (Join-Path $OutputRoot "json-call-sites.csv") -NoTypeInformation -Encoding utf8
$singletonRows | Sort-Object path, line | Export-Csv -LiteralPath (Join-Path $OutputRoot "singleton-call-sites.csv") -NoTypeInformation -Encoding utf8
$pathConstructionRows | Sort-Object path, line | Export-Csv -LiteralPath (Join-Path $OutputRoot "path-construction-call-sites.csv") -NoTypeInformation -Encoding utf8

$moduleRows = Get-ChildItem -LiteralPath (Join-Path $SourceRoot "Source\EngineCore") -Directory | ForEach-Object {
    $moduleFiles = @(Get-ChildItem -LiteralPath $_.FullName -File -Recurse | Where-Object { @(".h", ".hpp", ".cpp", ".inl") -contains $_.Extension.ToLowerInvariant() })
    $moduleBytes = if ($moduleFiles.Count -gt 0) { ($moduleFiles | Measure-Object -Property Length -Sum).Sum } else { 0 }
    [pscustomobject]@{
        module = $_.Name
        fileCount = $moduleFiles.Count
        byteCount = $moduleBytes
    }
}
$moduleRows | Sort-Object module | Export-Csv -LiteralPath (Join-Path $OutputRoot "module-inventory.csv") -NoTypeInformation -Encoding utf8

$summary = [ordered]@{
    schema = "forest.refactor.baseline.v1"
    generatedAtUtc = [DateTime]::UtcNow.ToString("o")
    sourceRoot = $SourceRoot.Replace("\", "/")
    head = $head.Trim()
    branch = $branch.Trim()
    worktreeClean = [string]::IsNullOrWhiteSpace($status)
    sourceFileCount = $sourceInventory.Count
    shaderFileCount = $shaderInventory.Count
    contractSelectorCount = $selectorRows.Count
    ctestSelectorCount = @($selectorRows | Where-Object registeredInCTest).Count
    ctestRegistrationCount = @($ctestRows).Count
    defaultCTestRegistered = $false
    productionSubmitCallSiteCount = @($submitRows | Where-Object kind -eq "submit").Count
    productionFenceReferenceCount = @($submitRows | Where-Object kind -eq "fence").Count
    environmentInputCount = @($environmentRows | Select-Object name -Unique).Count
    jsonCallSiteCount = @($jsonRows).Count
    singletonCallSiteCount = @($singletonRows).Count
    pathConstructionCallSiteCount = @($pathConstructionRows).Count
    trackedDiffSha256 = (Get-FileHash -LiteralPath (Join-Path $OutputRoot "tracked-diff.patch") -Algorithm SHA256).Hash.ToLowerInvariant()
}
$summary | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $OutputRoot "baseline-summary.json") -Encoding utf8

Write-Host "ForestEngine refactor baseline collected at $OutputRoot"
Write-Host "HEAD=$($summary.head) source=$($summary.sourceFileCount) shader=$($summary.shaderFileCount) selectors=$($summary.contractSelectorCount)"
