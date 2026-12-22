param(
    [string]$SourceRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path,
    [string]$BaselineRoot = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..')).Path 'EngineDoc\07_Evidence\Architecture\Refactor_2026-09-22\Z0_Final')
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Convert-ToRelativePath {
    param([string]$Path)
    return [System.IO.Path]::GetRelativePath($SourceRoot, $Path).Replace('\', '/')
}

function Get-CodeFiles {
    param([string]$RelativeRoot)
    $absoluteRoot = Join-Path $SourceRoot $RelativeRoot
    if (-not (Test-Path -LiteralPath $absoluteRoot)) {
        return @()
    }
    return @(Get-ChildItem -LiteralPath $absoluteRoot -File -Recurse | Where-Object {
        @('.h', '.hpp', '.cpp', '.inl') -contains $_.Extension.ToLowerInvariant()
    })
}

$violations = [System.Collections.Generic.List[object]]::new()
$sourceRules = @(
    @{ Name = 'NavigationCoreDomainLeak'; Root = 'Source\EngineCore\NavigationCore'; Pattern = '(?:EditorCore|EngineAPILayer|RenderCore|VulkanCore|AICore|Gameplay|PhysicsCore|PhysX|PxPhysics|imgui)'; Allow = @() },
    @{ Name = 'RenderCoreToEditor'; Root = 'Source\EngineCore\RenderCore'; Pattern = 'EditorCore'; Allow = @() },
    @{ Name = 'RenderCoreToImGui'; Root = 'Source\EngineCore\RenderCore'; Pattern = '(?:imgui(?:_internal)?\.h|<imgui)'; Allow = @('Source/EngineCore/RenderCore/VulkanCore/VansGUIVulkanBackEnd.cpp') },
    @{ Name = 'RuntimeCorePlatformLeak'; Root = 'Source\EngineCore\RuntimeCore'; Pattern = '(?:EditorCore|VulkanCore|imgui)'; Allow = @() },
    @{ Name = 'SceneCorePlatformLeak'; Root = 'Source\EngineCore\SceneCore'; Pattern = '(?:EditorCore|VulkanCore|imgui)'; Allow = @() },
    @{ Name = 'AssetCorePlatformLeak'; Root = 'Source\EngineCore\AssetCore'; Pattern = '(?:EditorCore|RenderCore|VulkanCore|imgui)'; Allow = @() },
    @{ Name = 'PcgCorePlatformLeak'; Root = 'Source\EngineCore\PcgCore'; Pattern = '(?:EditorCore|RenderCore|VulkanCore|imgui)'; Allow = @() },
    @{ Name = 'TimelineCorePlatformLeak'; Root = 'Source\EngineCore\TimelineCore'; Pattern = '(?:EditorCore|RenderCore|VulkanCore|imgui)'; Allow = @() },
    @{ Name = 'ScriptCoreBackendInclude'; Root = 'Source\EngineCore\ScriptCore'; Pattern = '(?:\bglfw[^/>"]*\.h|\bVansPhysics\.h|\bVansVideo(?:Manager|Texture)\.h)'; Allow = @() },
    @{ Name = 'ScriptCoreBackendUse'; Root = 'Source\EngineCore\ScriptCore'; Symbol = '\b(?:glfw[A-Z][A-Za-z0-9_]*|GetSimulationMutex)\s*\(|\b(?:GLFWwindow|GLFW_[A-Z0-9_]+|VansVideoTexture|VansVideoManager)\b'; Allow = @() }
)

foreach ($rule in $sourceRules) {
    foreach ($file in Get-CodeFiles $rule.Root) {
        $relativePath = Convert-ToRelativePath $file.FullName
        if ($rule.Allow -contains $relativePath) {
            continue
        }
        $lines = @(Get-Content -LiteralPath $file.FullName)
        for ($index = 0; $index -lt $lines.Count; ++$index) {
            $line = $lines[$index].Trim()
            $isInclude = $line -match '^#\s*include\b'
            $matched = if ($rule.ContainsKey('Symbol')) {
                !$isInclude -and $line -notmatch '^(?://|/\*|\*)' -and $line -match $rule.Symbol
            } else {
                $isInclude -and $line -match $rule.Pattern
            }
            if ($matched) {
                $violations.Add([pscustomobject]@{
                    rule = $rule.Name
                    path = $relativePath
                    line = $index + 1
                    text = $line
                })
            }
        }
    }
}

$productionRoots = @('Source\Application', 'Source\EngineCore', 'Source\RuntimeExport')
$productionFiles = @($productionRoots | ForEach-Object { Get-CodeFiles $_ })

$environmentPattern = '"(?<name>FORESTENGINE_[A-Z0-9_]+|SHADER_(?:COMPILER_FINGERPRINT|FORCE_RECOMPILE|MODE|COOKED_SHADER_DIR|ARTIFACT_DIR)|PIPELINE_CACHE_DIR|DISABLE_GI_RECEIVER_VISIBILITY|AUTOOPEN_ASSET|AUTOMATION_SKIP_DEFAULT_SCENE|GPU_PROFILE_DUMP_DIR)"'
$currentEnvironmentNames = @($productionFiles | ForEach-Object {
    $source = Get-Content -LiteralPath $_.FullName -Raw
    [regex]::Matches($source, $environmentPattern) | ForEach-Object { $_.Groups['name'].Value }
} | Sort-Object -Unique)
$baselineEnvironmentNames = @(Import-Csv -LiteralPath (Join-Path $BaselineRoot 'environment-inputs.csv') |
    Select-Object -ExpandProperty name -Unique)
$newEnvironmentNames = @($currentEnvironmentNames | Where-Object { $_ -notin $baselineEnvironmentNames })

$baselineSubmissionRows = @(Import-Csv -LiteralPath (Join-Path $BaselineRoot 'command-buffer-call-sites.csv'))
$baselineSubmissionSignatures = @($baselineSubmissionRows | ForEach-Object {
    "$($_.path)|$($_.kind)|$($_.text.Trim())"
} | Sort-Object -Unique)
$currentSubmissionSignatures = @($productionFiles | ForEach-Object {
    $relativePath = Convert-ToRelativePath $_.FullName
    $lines = @(Get-Content -LiteralPath $_.FullName)
    foreach ($line in $lines) {
        if ($line -match 'SubmitCommands\s*\(' -or $line -match 'm_CommandBufferFinishSubmitFence') {
            $kind = if ($line -match 'SubmitCommands\s*\(') { 'submit' } else { 'fence' }
            "$relativePath|$kind|$($line.Trim())"
        }
    }
} | Sort-Object -Unique)
$newSubmissionSignatures = @($currentSubmissionSignatures | Where-Object { $_ -notin $baselineSubmissionSignatures })

$baselineJsonRows = @(Import-Csv -LiteralPath (Join-Path $BaselineRoot 'json-call-sites.csv'))
function Get-ArchitectureModule {
    param([string]$Path)
    $parts = $Path.Replace('\', '/').Split('/')
    if ($parts.Count -ge 3 -and $parts[1] -eq 'EngineCore') {
        return ($parts[0..2] -join '/')
    }
    if ($parts.Count -ge 2) {
        return ($parts[0..1] -join '/')
    }
    return $Path
}

# Count semantic JSON references by owning module. Formatting and moving an
# existing reference within a module must not look like a new architecture
# dependency. Include-only lines do not perform JSON parsing or encoding.
$baselineJsonModules = @($baselineJsonRows | Where-Object {
    $_.text -notmatch '^\s*#include'
} | ForEach-Object {
    Get-ArchitectureModule $_.path
})
$currentJsonModules = @($productionFiles | ForEach-Object {
    $relativePath = Convert-ToRelativePath $_.FullName
    Get-Content -LiteralPath $_.FullName | ForEach-Object {
        if ($_ -match 'nlohmann::(?:ordered_)?json' -and $_ -notmatch '^\s*#include') {
            Get-ArchitectureModule $relativePath
        }
    }
})
$baselineJsonCounts = @{}
foreach ($module in $baselineJsonModules) {
    $previousCount = if ($baselineJsonCounts.ContainsKey($module)) {
        [int]$baselineJsonCounts[$module]
    } else { 0 }
    $baselineJsonCounts[$module] = 1 + $previousCount
}
$currentJsonCounts = @{}
foreach ($module in $currentJsonModules) {
    $previousCount = if ($currentJsonCounts.ContainsKey($module)) {
        [int]$currentJsonCounts[$module]
    } else { 0 }
    $currentJsonCounts[$module] = 1 + $previousCount
}
$newJsonSignatures = @($currentJsonCounts.Keys | ForEach-Object {
    $baselineCount = if ($baselineJsonCounts.ContainsKey($_)) {
        [int]$baselineJsonCounts[$_]
    } else { 0 }
    if ($currentJsonCounts[$_] -gt $baselineCount) {
        "$_|baseline=$baselineCount|current=$($currentJsonCounts[$_])"
    }
} | Sort-Object)

$baselineSingletonRows = @(Import-Csv -LiteralPath (Join-Path $BaselineRoot 'singleton-call-sites.csv'))
function Get-SingletonType {
    param([string]$Text)
    if ($Text -match '(?<type>[A-Za-z_][A-Za-z0-9_:]*)::GetInstance\s*\(') {
        return ($Matches['type'] -split '::')[-1]
    }
    return $null
}

# Singleton ownership is counted by type rather than file/line signature. A
# lifecycle extraction may move an existing access without creating new global
# state; only growth in the number of accesses is rejected.
$baselineSingletonTypes = @($baselineSingletonRows | ForEach-Object {
    Get-SingletonType $_.text
} | Where-Object { $_ })
$currentSingletonTypes = @($productionFiles | ForEach-Object {
    Get-Content -LiteralPath $_.FullName | ForEach-Object {
        Get-SingletonType $_
    }
} | Where-Object { $_ })
$baselineSingletonCounts = @{}
foreach ($type in $baselineSingletonTypes) {
    $previousCount = if ($baselineSingletonCounts.ContainsKey($type)) {
        [int]$baselineSingletonCounts[$type]
    } else { 0 }
    $baselineSingletonCounts[$type] = 1 + $previousCount
}
$currentSingletonCounts = @{}
foreach ($type in $currentSingletonTypes) {
    $previousCount = if ($currentSingletonCounts.ContainsKey($type)) {
        [int]$currentSingletonCounts[$type]
    } else { 0 }
    $currentSingletonCounts[$type] = 1 + $previousCount
}
$newSingletonSignatures = @($currentSingletonCounts.Keys | ForEach-Object {
    $baselineCount = if ($baselineSingletonCounts.ContainsKey($_)) {
        [int]$baselineSingletonCounts[$_]
    } else { 0 }
    if ($currentSingletonCounts[$_] -gt $baselineCount) {
        "$_|baseline=$baselineCount|current=$($currentSingletonCounts[$_])"
    }
} | Sort-Object)

$baselinePathRows = @(Import-Csv -LiteralPath (Join-Path $BaselineRoot 'path-construction-call-sites.csv'))
$pathConstructionPattern = '(?<root>projectRoot|packageRoot|contentRoot|sourceRoot|artifactRoot|outputRoot|runtimeRoot)\s*/'
$baselinePathRoots = @($baselinePathRows | ForEach-Object { $_.root.ToLowerInvariant() })
$currentPathRoots = @($productionFiles | ForEach-Object {
    $lines = @(Get-Content -LiteralPath $_.FullName)
    foreach ($line in $lines) {
        if ($line -match $pathConstructionPattern) {
            $Matches['root'].ToLowerInvariant()
        }
    }
})
$baselinePathCounts = @{}
foreach ($root in $baselinePathRoots) {
    $previousCount = if ($baselinePathCounts.ContainsKey($root)) {
        [int]$baselinePathCounts[$root]
    } else { 0 }
    $baselinePathCounts[$root] = 1 + $previousCount
}
$currentPathCounts = @{}
foreach ($root in $currentPathRoots) {
    $previousCount = if ($currentPathCounts.ContainsKey($root)) {
        [int]$currentPathCounts[$root]
    } else { 0 }
    $currentPathCounts[$root] = 1 + $previousCount
}
$newPathSignatures = @($currentPathCounts.Keys | ForEach-Object {
    $baselineCount = if ($baselinePathCounts.ContainsKey($_)) {
        [int]$baselinePathCounts[$_]
    } else { 0 }
    if ($currentPathCounts[$_] -gt $baselineCount) {
        "$_|baseline=$baselineCount|current=$($currentPathCounts[$_])"
    }
} | Sort-Object)

$shaderRegistrationPath = Join-Path $SourceRoot 'Source\EngineCore\RenderCore\VansShaderRegistrations.cpp'
$shaderRegistrationSource = Get-Content -LiteralPath $shaderRegistrationPath -Raw
$shaderNames = @([regex]::Matches(
    $shaderRegistrationSource,
    'Register(?:Graphics|Compute|ComputeShaderFile|RayTracing)Shader(?:File)?\s*\(\s*"(?<name>[A-Za-z0-9_]+)"') |
    ForEach-Object { $_.Groups['name'].Value })
$duplicateShaderNames = @($shaderNames | Group-Object | Where-Object Count -gt 1)
$shaderPaths = @([regex]::Matches(
    $shaderRegistrationSource,
    '"(?<path>EngineAssets/Shaders/[A-Za-z0-9_./-]+)"') |
    ForEach-Object { $_.Groups['path'].Value } |
    Sort-Object -Unique)
$missingShaderPaths = @($shaderPaths | Where-Object {
    $absolutePath = Join-Path $SourceRoot $_
    if (Test-Path -LiteralPath $absolutePath) {
        return $false
    }
    $parentPath = Split-Path $absolutePath -Parent
    $baseName = Split-Path $absolutePath -Leaf
    $matchingFiles = @(Get-ChildItem -LiteralPath $parentPath -File -ErrorAction SilentlyContinue |
        Where-Object BaseName -eq $baseName)
    return $matchingFiles.Count -eq 0
})

Write-Host "Architecture boundary violations: $($violations.Count)"
Write-Host "New environment inputs: $($newEnvironmentNames.Count)"
Write-Host "New submit/fence signatures: $($newSubmissionSignatures.Count)"
Write-Host "New direct JSON signatures: $($newJsonSignatures.Count)"
Write-Host "New singleton signatures: $($newSingletonSignatures.Count)"
Write-Host "New direct path-construction signatures: $($newPathSignatures.Count)"
Write-Host "Duplicate shader names: $($duplicateShaderNames.Count)"
Write-Host "Missing shader paths: $($missingShaderPaths.Count)"

if ($violations.Count -gt 0) {
    $violations | Format-Table -AutoSize | Out-String | Write-Host
}
if ($newEnvironmentNames.Count -gt 0) {
    Write-Host ($newEnvironmentNames -join [Environment]::NewLine)
}
if ($newSubmissionSignatures.Count -gt 0) {
    Write-Host ($newSubmissionSignatures -join [Environment]::NewLine)
}
if ($newJsonSignatures.Count -gt 0) {
    Write-Host ($newJsonSignatures -join [Environment]::NewLine)
}
if ($newSingletonSignatures.Count -gt 0) {
    Write-Host ($newSingletonSignatures -join [Environment]::NewLine)
}
if ($newPathSignatures.Count -gt 0) {
    Write-Host ($newPathSignatures -join [Environment]::NewLine)
}
if ($duplicateShaderNames.Count -gt 0) {
    Write-Host (($duplicateShaderNames | ForEach-Object Name) -join [Environment]::NewLine)
}
if ($missingShaderPaths.Count -gt 0) {
    Write-Host ($missingShaderPaths -join [Environment]::NewLine)
}
if ($violations.Count -gt 0 -or
    $newEnvironmentNames.Count -gt 0 -or
    $newSubmissionSignatures.Count -gt 0 -or
    $newJsonSignatures.Count -gt 0 -or
    $newSingletonSignatures.Count -gt 0 -or
    $newPathSignatures.Count -gt 0 -or
    $duplicateShaderNames.Count -gt 0 -or
    $missingShaderPaths.Count -gt 0) {
    exit 1
}
