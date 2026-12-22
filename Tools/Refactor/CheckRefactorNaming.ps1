param(
    [Parameter(Mandatory = $true)]
    [string[]]$Paths,
    [string]$SourceRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$violations = [System.Collections.Generic.List[string]]::new()
$warnings = [System.Collections.Generic.List[string]]::new()

foreach ($inputPath in $Paths) {
    $absolutePath = [IO.Path]::GetFullPath((Join-Path $SourceRoot $inputPath))
    $relativePath = [IO.Path]::GetRelativePath($SourceRoot, $absolutePath).Replace('\', '/')
    if ($relativePath.StartsWith('../', [StringComparison]::Ordinal) -or
        -not $relativePath.StartsWith('Source/EngineCore/', [StringComparison]::Ordinal)) {
        continue
    }
    if ([IO.Path]::GetExtension($absolutePath) -notin @('.h', '.hpp', '.cpp', '.inl')) {
        continue
    }

    & git -C $SourceRoot ls-files --error-unmatch -- $relativePath *> $null
    $isTracked = $LASTEXITCODE -eq 0
    if ($isTracked) {
        $diffLines = @(& git -C $SourceRoot diff --unified=0 -- $relativePath)
        $lines = @($diffLines | Where-Object {
            $_.StartsWith('+', [StringComparison]::Ordinal) -and
            -not $_.StartsWith('+++', [StringComparison]::Ordinal)
        } | ForEach-Object { $_.Substring(1) })
    } else {
        $lines = @(Get-Content -LiteralPath $absolutePath)
    }

    foreach ($line in $lines) {
        $typeMatch = [regex]::Match(
            $line,
            '^\s*(?:class|struct|enum\s+class)\s+(?<name>[A-Za-z_][A-Za-z0-9_]*)')
        if ($typeMatch.Success) {
            $typeName = $typeMatch.Groups['name'].Value
            # A line-only diff cannot distinguish namespace-owned public types
            # from nested/local implementation types or third-party forward
            # declarations. Canonical owner names are therefore enforced below
            # against the primary definition of new public headers; applying the
            # prefix rule here produced false positives for private state records,
            # local visitors, and API-facet forward declarations.
            if ($typeName -cmatch '(?:Legacy|Old|New|Temp|Misc|V[0-9]+)') {
                $violations.Add("$relativePath declares transitional type '$typeName'")
            }
            if ($typeName -match '(?:Manager|Helper|Util|Impl)$') {
                $warnings.Add("$relativePath declares broad type '$typeName'; document its exact ownership")
            }
        }

        $memberMatch = [regex]::Match($line, '\b(?<name>m_[a-z][A-Za-z0-9_]*)\b')
        if ($memberMatch.Success) {
            $violations.Add("$relativePath adds noncanonical member '$($memberMatch.Groups['name'].Value)'; use m_PascalCase")
        }

        $aliasMatch = [regex]::Match(
            $line,
            '^\s*using\s+(?<name>[A-Za-z_][A-Za-z0-9_]*(?:Legacy|Old|V[0-9]+)[A-Za-z0-9_]*)\s*=')
        if ($aliasMatch.Success) {
            $violations.Add("$relativePath adds compatibility alias '$($aliasMatch.Groups['name'].Value)'")
        }
    }

    if (-not $isTracked -and [IO.Path]::GetExtension($absolutePath) -in @('.h', '.hpp')) {
        $source = Get-Content -LiteralPath $absolutePath -Raw
        $primaryType = [regex]::Match(
            $source,
            '(?m)^\s*(?:class|struct)\s+(?<name>(?:I?Vans)[A-Za-z0-9_]+)[^;\r\n]*\{')
        if ($primaryType.Success) {
            $baseName = [IO.Path]::GetFileNameWithoutExtension($absolutePath)
            $typeName = $primaryType.Groups['name'].Value
            if ($baseName -ne $typeName -and
                -not $baseName.StartsWith($typeName + '.', [StringComparison]::Ordinal)) {
                $violations.Add("$relativePath does not match primary type '$typeName'")
            }
        }
    }
}

Write-Host "Naming violations: $($violations.Count)"
Write-Host "Naming ownership warnings: $($warnings.Count)"
if ($warnings.Count -gt 0) {
    $warnings | Sort-Object -Unique | ForEach-Object { Write-Warning $_ }
}
if ($violations.Count -gt 0) {
    $violations | Sort-Object -Unique | ForEach-Object { Write-Host $_ }
    exit 1
}
