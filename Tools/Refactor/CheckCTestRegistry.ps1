param(
    [string]$SourceRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path,
    [switch]$PassThru,
    [switch]$StrictUnregistered
)

$ErrorActionPreference = 'Stop'

$testSourcePath = Join-Path $SourceRoot 'Source\Tests\ForestContractTests.cpp'
$registryPath = Join-Path $SourceRoot 'cmake\ForestCTestRegistry.cmake'
$reviewPath = Join-Path $SourceRoot 'cmake\ForestCTestSelectorReview.csv'

$registrySource = Get-Content -LiteralPath $registryPath -Raw
$reviewEntries = @(Import-Csv -LiteralPath $reviewPath)

$selectors = Select-String -LiteralPath $testSourcePath -AllMatches -Pattern 'std::(?:string|string_view)\(argv\[1\]\)\s*==\s*"(?<selector>--[a-z0-9-]+)"' |
    ForEach-Object {
        $line = $_.LineNumber
        foreach ($match in $_.Matches) {
            [pscustomobject]@{
                selector = $match.Groups['selector'].Value
                source = 'Source/Tests/ForestContractTests.cpp'
                line = $line
            }
        }
    } | Sort-Object selector -Unique
$supportedSelectors = @($selectors.selector)

$registryEntries = [regex]::Matches(
    $registrySource,
    '"(?<name>Forest[A-Za-z0-9]+)\|(?<selector>--[a-z0-9-]+)\|(?<labels>[a-z,]+)\|(?<timeout>[0-9]+)"')

$registeredSelectors = @($registryEntries | ForEach-Object { $_.Groups['selector'].Value })
$registeredNames = @($registryEntries | ForEach-Object { $_.Groups['name'].Value })
$reviewedSelectors = @($reviewEntries | ForEach-Object { $_.selector })

foreach ($list in @($registeredSelectors, $registeredNames, $reviewedSelectors)) {
    $duplicate = @($list | Group-Object | Where-Object Count -gt 1)
    if ($duplicate.Count) { throw "Duplicate CTest entries: $($duplicate.Name -join ', ')" }
}
$known = $registeredSelectors + $reviewedSelectors
$unsupported = @($known | Where-Object { $_ -notin $supportedSelectors })
$overlap = @($reviewedSelectors | Where-Object { $_ -in $registeredSelectors })
$unreviewedSelectors = @($supportedSelectors | Where-Object { $_ -notin $known })
if ($unsupported.Count) { throw "Unsupported CTest entries: $($unsupported -join ', ')" }
if ($overlap.Count) { throw "Registered and reviewed simultaneously: $($overlap -join ', ')" }
foreach ($entry in $reviewEntries) {
    if ([string]::IsNullOrWhiteSpace($entry.classification) -or
        [string]::IsNullOrWhiteSpace($entry.reason)) {
        throw "CTest selector review requires classification and reason for $($entry.selector)"
    }
}

Write-Host "Supported selectors: $($supportedSelectors.Count)"
Write-Host "Registered selectors: $($registeredSelectors.Count)"
Write-Host "Reviewed non-default selectors: $($reviewedSelectors.Count)"
Write-Host "Unreviewed selectors: $($unreviewedSelectors.Count)"

if ($unreviewedSelectors.Count -gt 0) {
    Write-Warning ("Selectors pending explicit prerequisite review: " + ($unreviewedSelectors -join ', '))
    if ($StrictUnregistered) {
        exit 2
    }
}

if ($PassThru) {
    foreach ($row in $selectors) {
        $row | Add-Member -NotePropertyName registeredInCTest -NotePropertyValue ($row.selector -in $registeredSelectors)
    }
    $ctestRows = $registryEntries | ForEach-Object {
        [pscustomobject]@{
            name = $_.Groups["name"].Value
            selector = $_.Groups["selector"].Value
            labels = $_.Groups["labels"].Value
            timeoutSeconds = [int]$_.Groups["timeout"].Value
        }
    }
    [pscustomobject]@{ Selectors = $selectors; Registrations = $ctestRows }
}
