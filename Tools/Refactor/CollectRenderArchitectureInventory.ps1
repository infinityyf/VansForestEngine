param(
    [string]$SourceRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path,
    [string]$OutputRoot = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..')).Path 'EngineDoc\07_Evidence\Architecture\Refactor_2026-09-22\R10_Baseline'),
    [switch]$Enforce
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Convert-ToRelativePath {
    param([string]$Path)
    return [System.IO.Path]::GetRelativePath($SourceRoot, $Path).Replace('\', '/')
}

function Get-LineNumber {
    param(
        [string]$Text,
        [int]$Offset
    )
    if ($Offset -le 0) {
        return 1
    }
    return 1 + ([regex]::Matches($Text.Substring(0, $Offset), "`n")).Count
}

function Get-CodeFiles {
    param([string[]]$Roots)

    return @($Roots | ForEach-Object {
        $absoluteRoot = Join-Path $SourceRoot $_
        if (Test-Path -LiteralPath $absoluteRoot) {
            Get-ChildItem -LiteralPath $absoluteRoot -File -Recurse | Where-Object {
                @('.h', '.hpp', '.cpp', '.inl') -contains $_.Extension.ToLowerInvariant()
            }
        }
    })
}

function Get-CppInventoryCodeMask {
    param([string]$Text)
    $singleQuote = [char]39
    $pattern = '(?s:/\*.*?\*/)|//[^\r\n]*|(?s:R"(?<delimiter>[^()\s\\]{0,16})\(.*?\)\k<delimiter>")|"(?:\\.|[^"\\])*"|' +
        $singleQuote + '(?:\\.|[^' + $singleQuote + '\\])*' + $singleQuote
    return [regex]::Replace($Text, $pattern, { param($m) return $m.Value -replace '[^\r\n]', ' ' })
}

function Get-CppInventoryScope {
    param([string]$Mask, [int]$Offset)
    $stack = [Collections.Generic.Stack[int]]::new()
    foreach ($brace in [regex]::Matches($Mask.Substring(0,$Offset), '[{}]')) {
        if ($brace.Value -eq '{') { $stack.Push($brace.Index) }
        elseif ($stack.Count) { [void]$stack.Pop() }
    }
    if (-not $stack.Count) { return $null }
    $start = $stack.Peek()
    $depth = 1
    foreach ($brace in [regex]::Matches($Mask.Substring($start+1), '[{}]')) {
        $depth += $(if ($brace.Value -eq '{') { 1 } else { -1 })
        if ($depth -eq 0) { return [pscustomobject]@{ Start=$start; End=$start+1+$brace.Index } }
    }
    return $null
}

function Find-SynchronousCommandBufferSubmit {
    param([string]$Text, [string]$Getter)
    $mask = Get-CppInventoryCodeMask $Text
    $binding = '\b(?:auto|VansVKCommandBuffer)\s*&\s*(?<alias>[A-Za-z_]\w*)\s*=\s*[^;\r\n]*\b' +
        [regex]::Escape($Getter) + '\s*\(\s*\)\s*;'
    foreach ($declaration in [regex]::Matches($mask,$binding)) {
        $scope = Get-CppInventoryScope $mask $declaration.Index
        if ($null -eq $scope) { continue }
        $alias = [regex]::Escape($declaration.Groups['alias'].Value)
        $after = $declaration.Index+$declaration.Length
        $body = $mask.Substring($after,$scope.End-$after)
        # 只计同一词法层的六参数同步调用；显式 false/不同 CB/越出作用域均不计。
        $submit = '\bVansVKCommandBuffer\s*::\s*SubmitCommands\s*\([^;]*?\{\s*' + $alias +
            '\s*\.\s*GetVKCommandBuffer\s*\(\s*\)\s*\}\s*,\s*\{\s*\}\s*,\s*\{\s*\}\s*,\s*' +
            $alias + '\s*\.\s*m_CommandBufferFinishSubmitFence\s*\)'
        foreach ($call in [regex]::Matches($body,$submit)) {
            $offset = $after+$call.Index
            $prefix = $mask.Substring($scope.Start,$offset-$scope.Start)
            $depth = ([regex]::Matches($prefix,'\{')).Count-([regex]::Matches($prefix,'\}')).Count
            if ($depth -ne 1) { continue }
            [pscustomobject]@{ Offset=$offset; Alias=$declaration.Groups['alias'].Value; Getter=$Getter }
        }
    }
}

function Get-MatchesWithLocation {
    param(
        [string]$RelativePath,
        [string]$Pattern,
        [System.Text.RegularExpressions.RegexOptions]$Options = [System.Text.RegularExpressions.RegexOptions]::None
    )

    $absolutePath = Join-Path $SourceRoot $RelativePath
    $text = Get-Content -LiteralPath $absolutePath -Raw
    return @([regex]::Matches($text, $Pattern, $Options) | ForEach-Object {
        [pscustomobject]@{
            path = $RelativePath.Replace('\', '/')
            line = Get-LineNumber -Text $text -Offset $_.Index
            match = $_
        }
    })
}

New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null

$issues = [System.Collections.Generic.List[object]]::new()
$head = (& git -C $SourceRoot rev-parse HEAD 2>&1) -join "`n"
if ($LASTEXITCODE -ne 0) {
    throw "git rev-parse HEAD failed: $head"
}

# Shader source/artifact inventory. Hashes are evidence only; runtime does not
# consume this report.
$shaderRoot = Join-Path $SourceRoot 'EngineAssets\Shaders'
$shaderExtensions = @('.glsl', '.vert', '.frag', '.comp', '.geom', '.tesc', '.tese', '.rgen', '.rchit', '.rmiss', '.rahit', '.spv')
$shaderFiles = @(Get-ChildItem -LiteralPath $shaderRoot -File -Recurse | Where-Object {
    $shaderExtensions -contains $_.Extension.ToLowerInvariant()
})
$shaderFileRows = @($shaderFiles | ForEach-Object {
    $extension = $_.Extension.ToLowerInvariant()
    $stage = switch ($extension) {
        '.vert' { 'vertex' }
        '.frag' { 'fragment' }
        '.comp' { 'compute' }
        '.geom' { 'geometry' }
        '.tesc' { 'tess-control' }
        '.tese' { 'tess-evaluation' }
        '.rgen' { 'ray-generation' }
        '.rchit' { 'ray-closest-hit' }
        '.rmiss' { 'ray-miss' }
        '.rahit' { 'ray-any-hit' }
        '.spv' { 'spirv-artifact' }
        default { 'include-or-shared-source' }
    }
    [pscustomobject]@{
        path = Convert-ToRelativePath $_.FullName
        kind = if ($extension -eq '.spv') { 'artifact' } else { 'source' }
        stage = $stage
        size = $_.Length
        sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    }
} | Sort-Object path)
$shaderFileRows | Export-Csv -LiteralPath (Join-Path $OutputRoot 'shader-files.csv') -NoTypeInformation -Encoding utf8

# Validate and reflect checked-in SPIR-V artifacts with the repository SDK.
# Reflection is flattened into deterministic CSV so later ABI work has a
# machine-readable baseline without introducing a runtime reflection service.
$spirvToolRoot = Join-Path $SourceRoot 'External\Graphics\Vulkan\1.4.321.1\Bin'
$spirvValidator = Join-Path $spirvToolRoot 'spirv-val.exe'
$spirvCross = Join-Path $spirvToolRoot 'spirv-cross.exe'
$spirvReflectionRows = [System.Collections.Generic.List[object]]::new()
$spirvBindingRows = [System.Collections.Generic.List[object]]::new()
$spirvResourceKinds = @(
    'ubos', 'ssbos', 'textures', 'separate_images', 'separate_samplers',
    'images', 'subpass_inputs', 'acceleration_structures', 'push_constants'
)
foreach ($file in $shaderFiles | Where-Object { $_.Extension.ToLowerInvariant() -eq '.spv' } | Sort-Object FullName) {
    $relativePath = Convert-ToRelativePath $file.FullName
    $validationOutput = @(& $spirvValidator $file.FullName 2>&1)
    $validationExitCode = $LASTEXITCODE
    $reflectionOutput = @(& $spirvCross $file.FullName --reflect 2>&1)
    $reflectionExitCode = $LASTEXITCODE
    $reflection = $null
    $reflectionError = ''
    if ($reflectionExitCode -eq 0) {
        try {
            $reflection = ($reflectionOutput -join "`n") | ConvertFrom-Json
        }
        catch {
            $reflectionError = $_.Exception.Message
        }
    }
    else {
        $reflectionError = $reflectionOutput -join ' '
    }

    if ($validationExitCode -ne 0) {
        $issues.Add([pscustomobject]@{
            rule = 'SpirvValidationFailed'
            subject = $relativePath
            detail = $validationOutput -join ' '
        })
    }
    if ($null -eq $reflection) {
        $issues.Add([pscustomobject]@{
            rule = 'SpirvReflectionFailed'
            subject = $relativePath
            detail = $reflectionError
        })
    }

    $entryPointNames = [System.Collections.Generic.List[string]]::new()
    $entryPointModes = [System.Collections.Generic.List[string]]::new()
    $resourceCount = 0
    $pushConstantCount = 0
    if ($null -ne $reflection) {
        $entryPointProperty = $reflection.PSObject.Properties['entryPoints']
        if ($null -ne $entryPointProperty) {
            foreach ($entryPoint in @($entryPointProperty.Value)) {
                $nameProperty = $entryPoint.PSObject.Properties['name']
                $modeProperty = $entryPoint.PSObject.Properties['mode']
                if ($null -ne $nameProperty) { $entryPointNames.Add([string]$nameProperty.Value) }
                if ($null -ne $modeProperty) { $entryPointModes.Add([string]$modeProperty.Value) }
            }
        }
        foreach ($resourceKind in $spirvResourceKinds) {
            $resourceProperty = $reflection.PSObject.Properties[$resourceKind]
            if ($null -eq $resourceProperty) {
                continue
            }
            $resources = @($resourceProperty.Value)
            if ($resourceKind -eq 'push_constants') {
                $pushConstantCount = $resources.Count
            }
            else {
                $resourceCount += $resources.Count
            }
            foreach ($resource in $resources) {
                $nameProperty = $resource.PSObject.Properties['name']
                $typeProperty = $resource.PSObject.Properties['type']
                $setProperty = $resource.PSObject.Properties['set']
                $bindingProperty = $resource.PSObject.Properties['binding']
                $arrayProperty = $resource.PSObject.Properties['array']
                $spirvBindingRows.Add([pscustomobject]@{
                    path = $relativePath
                    resourceKind = $resourceKind
                    name = if ($null -ne $nameProperty) { [string]$nameProperty.Value } else { '' }
                    type = if ($null -ne $typeProperty) { [string]$typeProperty.Value } else { '' }
                    set = if ($null -ne $setProperty) { [string]$setProperty.Value } else { '' }
                    binding = if ($null -ne $bindingProperty) { [string]$bindingProperty.Value } else { '' }
                    array = if ($null -ne $arrayProperty) { (@($arrayProperty.Value) -join 'x') } else { '' }
                })
            }
        }
    }

    $spirvReflectionRows.Add([pscustomobject]@{
        path = $relativePath
        sha256 = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        validation = if ($validationExitCode -eq 0) { 'pass' } else { 'fail' }
        reflection = if ($null -ne $reflection) { 'pass' } else { 'fail' }
        entryPoints = $entryPointNames -join ';'
        stages = $entryPointModes -join ';'
        resourceBindingCount = $resourceCount
        pushConstantBlockCount = $pushConstantCount
    })
}
$spirvReflectionRows | Export-Csv -LiteralPath (Join-Path $OutputRoot 'spirv-reflection.csv') -NoTypeInformation -Encoding utf8
$spirvBindingRows | Sort-Object path, resourceKind, set, binding, name | Export-Csv -LiteralPath (Join-Path $OutputRoot 'spirv-bindings.csv') -NoTypeInformation -Encoding utf8

# Atmosphere is the first bounded descriptor-ownership migration. Keep the
# C++ enum, factory layout, feature writes, and checked-in SPIR-V reflection in
# one exact contract so later edits cannot silently recreate a second schema.
$atmosphereBindingContract = @(
    @{ Constant = 'ATMOSPHERE_BINDING_TRANSMITTANCE_LUT'; Binding = 0; DescriptorType = 'VK_DESCRIPTOR_TYPE_STORAGE_IMAGE'; ResourceKind = 'images'; SpvPath = 'EngineAssets/Shaders/Atmosphere/TransmittanceLUTcomp.spv'; ResourceName = 'transmittanceOutput' },
    @{ Constant = 'ATMOSPHERE_BINDING_MULTI_SCATTERING_LUT'; Binding = 1; DescriptorType = 'VK_DESCRIPTOR_TYPE_STORAGE_IMAGE'; ResourceKind = 'images'; SpvPath = 'EngineAssets/Shaders/Atmosphere/MultiScatteringLUTcomp.spv'; ResourceName = 'multiScatteringOutput' },
    @{ Constant = 'ATMOSPHERE_BINDING_SKY_VIEW_LUT'; Binding = 2; DescriptorType = 'VK_DESCRIPTOR_TYPE_STORAGE_IMAGE'; ResourceKind = 'images'; SpvPath = 'EngineAssets/Shaders/Atmosphere/SkyViewLUTcomp.spv'; ResourceName = 'skyViewOutput' },
    @{ Constant = 'ATMOSPHERE_BINDING_AERIAL_SCATTERING'; Binding = 3; DescriptorType = 'VK_DESCRIPTOR_TYPE_STORAGE_IMAGE'; ResourceKind = 'images'; SpvPath = 'EngineAssets/Shaders/Atmosphere/AerialPerspectivecomp.spv'; ResourceName = 'aerialScatteringOutput' },
    @{ Constant = 'ATMOSPHERE_BINDING_AERIAL_OPTICAL_DEPTH'; Binding = 4; DescriptorType = 'VK_DESCRIPTOR_TYPE_STORAGE_IMAGE'; ResourceKind = 'images'; SpvPath = 'EngineAssets/Shaders/Atmosphere/AerialPerspectivecomp.spv'; ResourceName = 'aerialOpticalDepthOutput' },
    @{ Constant = 'SCENE_MEDIA_BINDING_CLOUD_PARAMETERS'; Binding = 2; DescriptorType = 'VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER'; ResourceKind = 'ubos'; SpvPath = 'EngineAssets/Shaders/Cloud/CloudSurfacePrefixcomp.spv'; ResourceName = 'CloudParamsUBO'; DirectWrite = $true },
    @{ Constant = 'SCENE_MEDIA_BINDING_CLOUD_MAIN_NOISE'; Binding = 3; DescriptorType = 'VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'; ResourceKind = 'textures'; SpvPath = 'EngineAssets/Shaders/Cloud/CloudSurfacePrefixcomp.spv'; ResourceName = 'cloudMainNoise'; DirectWrite = $true },
    @{ Constant = 'SCENE_MEDIA_BINDING_CLOUD_DETAIL_NOISE'; Binding = 4; DescriptorType = 'VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'; ResourceKind = 'textures'; SpvPath = 'EngineAssets/Shaders/Cloud/CloudSurfacePrefixcomp.spv'; ResourceName = 'cloudDetailNoise'; DirectWrite = $true },
    @{ Constant = 'SCENE_MEDIA_BINDING_MEDIA_INJECTION'; Binding = 10; DescriptorType = 'VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'; ResourceKind = 'textures'; SpvPath = 'EngineAssets/Shaders/Cloud/CloudSurfacePrefixcomp.spv'; ResourceName = 'localMediaInjection'; DirectWrite = $true },
    @{ Constant = 'SCENE_MEDIA_BINDING_RAW_BACKGROUND'; Binding = 5; DescriptorType = 'VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'; ResourceKind = 'textures'; SpvPath = 'EngineAssets/Shaders/Transparency/SceneMediaBackgroundResolvecomp.spv'; ResourceName = 'rawOpaqueSceneColor' },
    @{ Constant = 'SCENE_MEDIA_BINDING_DEPTH'; Binding = 6; DescriptorType = 'VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'; ResourceKind = 'textures'; SpvPath = 'EngineAssets/Shaders/Transparency/SceneMediaBackgroundResolvecomp.spv'; ResourceName = 'atmosphereSceneDepth' },
    @{ Constant = 'SCENE_MEDIA_BINDING_BACKGROUND_COLOR'; Binding = 7; DescriptorType = 'VK_DESCRIPTOR_TYPE_STORAGE_IMAGE'; ResourceKind = 'images'; SpvPath = 'EngineAssets/Shaders/Transparency/SceneMediaBackgroundResolvecomp.spv'; ResourceName = 'atmosphereSceneColorOutput' },
    @{ Constant = 'SCENE_MEDIA_BINDING_WATER_NORMAL'; Binding = 8; DescriptorType = 'VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'; ResourceKind = 'textures'; SpvPath = 'EngineAssets/Shaders/Transparency/SceneMediaBackgroundResolvecomp.spv'; ResourceName = 'atmosphereWaterNormal' },
    @{ Constant = 'SCENE_MEDIA_BINDING_WATER_POSITION_DEPTH'; Binding = 9; DescriptorType = 'VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'; ResourceKind = 'textures'; SpvPath = 'EngineAssets/Shaders/Transparency/SceneMediaBackgroundResolvecomp.spv'; ResourceName = 'atmosphereWaterPositionDepth' },
    @{ Constant = 'ATMOSPHERE_BINDING_AERIAL_CLEAR_SCATTERING_OUTPUT'; Binding = 10; DescriptorType = 'VK_DESCRIPTOR_TYPE_STORAGE_IMAGE'; ResourceKind = 'images'; SpvPath = 'EngineAssets/Shaders/Atmosphere/AerialPerspectivecomp.spv'; ResourceName = 'aerialClearScatteringOutput' },
    @{ Constant = 'SCENE_MEDIA_BINDING_CLEAR_AERIAL'; Binding = 11; DescriptorType = 'VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'; ResourceKind = 'textures'; SpvPath = 'EngineAssets/Shaders/Transparency/SceneMediaBackgroundResolvecomp.spv'; ResourceName = 'atmosphereClearAerialScattering' },
    @{ Constant = 'SCENE_MEDIA_BINDING_HAIR_DEPTHS'; Binding = 12; DescriptorType = 'VK_DESCRIPTOR_TYPE_STORAGE_BUFFER'; ResourceKind = 'ssbos'; SpvPath = 'EngineAssets/Shaders/Cloud/CloudHairLightingPrefixcomp.spv'; ResourceName = 'HairLayerDepths'; DirectWrite = $true },
    @{ Constant = 'SCENE_MEDIA_BINDING_GBUFFER_POSITION'; Binding = 13; DescriptorType = 'VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'; ResourceKind = 'textures'; SpvPath = 'EngineAssets/Shaders/Transparency/TransparencyRainPrefixcomp.spv'; ResourceName = 'rainKernelPosition'; DirectWrite = $true; WriteTarget = 'm_TransparencyResolveSets\[slot\]' }
)
$descriptorHeaderPath = 'Source/EngineCore/RenderCore/VulkanCore/VansDescriptorSetLayouts.h'
$descriptorFactoryPath = 'Source/EngineCore/RenderCore/VulkanCore/VansDescriptorSetLayouts.cpp'
$atmosphereSourcePath = 'Source/EngineCore/RenderCore/AtmosphereCore/VansAtmosphereSystem.cpp'
$descriptorHeaderText = Get-Content -LiteralPath (Join-Path $SourceRoot $descriptorHeaderPath) -Raw
$descriptorFactoryText = Get-Content -LiteralPath (Join-Path $SourceRoot $descriptorFactoryPath) -Raw
$atmosphereSourceText = Get-Content -LiteralPath (Join-Path $SourceRoot $atmosphereSourcePath) -Raw
$sceneMediaSourceText = Get-Content -LiteralPath (Join-Path $SourceRoot 'Source/EngineCore/RenderCore/VulkanCore/VansVKTransparency.cpp') -Raw
$atmosphereFactoryOwnershipPass =
    $atmosphereSourceText -match 'CreateAndAllocate_Atmosphere\s*\(\s*m_PassLayout\s*,\s*sets\s*,' -and
    $atmosphereSourceText -notmatch 'VkDescriptorSetLayoutBinding' -and
    $atmosphereSourceText -notmatch 'CreateDesciptorSetLayout\s*\('
$sceneMediaFactoryOwnershipPass =
    $sceneMediaSourceText -match 'CreateAndAllocate_SceneMediaResolve\s*\(' -and
    $sceneMediaSourceText -notmatch 'VkDescriptorSetLayoutBinding' -and
    $sceneMediaSourceText -notmatch 'CreateDesciptorSetLayout\s*\('
$atmosphereDescriptorRows = [System.Collections.Generic.List[object]]::new()
foreach ($expected in $atmosphereBindingContract) {
    $constantPattern = [regex]::Escape($expected.Constant)
    $descriptorTypePattern = [regex]::Escape($expected.DescriptorType)
    $enumPass = $descriptorHeaderText -match ($constantPattern + '\s*=\s*' + $expected.Binding + '\s*,')
    $factoryPass = $descriptorFactoryText -match (
        '\{\s*' + $constantPattern + '\s*,\s*' + $descriptorTypePattern +
        '\s*,\s*1\s*,\s*compute\s*,\s*nullptr\s*\}')
    $ownerPass = $atmosphereFactoryOwnershipPass
    if ($expected.ContainsKey('DirectWrite') -and $expected.DirectWrite) {
        $ownerPass = $sceneMediaFactoryOwnershipPass
        $method = if ($expected.DescriptorType -in @('VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER','VK_DESCRIPTOR_TYPE_STORAGE_BUFFER')) { 'WriteBufferDescriptor' } else { 'WriteImageDescriptor' }
        $writeTarget = if ($expected.ContainsKey('WriteTarget')) { $expected.WriteTarget } else { 'set' }
        $writePass = $sceneMediaSourceText -match ($method + '\s*\(\s*' + $writeTarget + '\s*,\s*' + $constantPattern + '\s*,\s*' + $descriptorTypePattern)
    } elseif ($expected.Constant.StartsWith('SCENE_MEDIA_')) {
        $ownerPass = $sceneMediaFactoryOwnershipPass
        # These six real producer writes share a fixed bindings/images array;
        # output index 2 is storage, all other inputs are combined samplers.
        $writePass = $sceneMediaSourceText.Contains($expected.Constant) -and
            $sceneMediaSourceText -match 'WriteImageDescriptor\s*\(\s*m_SceneMediaBackgroundSets\.at\(slot\)\s*,\s*bindings\[i\]' -and
            $sceneMediaSourceText -match 'i\s*==\s*2u\s*\?\s*VK_DESCRIPTOR_TYPE_STORAGE_IMAGE\s*:\s*VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER'
    } else {
        $writePass = $atmosphereSourceText -match (
            'WriteImageDescriptor\s*\(\s*passSet\s*,\s*' + $constantPattern +
            '\s*,\s*' + $descriptorTypePattern)
    }
    $reflectionMatches = @($spirvBindingRows | Where-Object {
        $_.path -eq $expected.SpvPath -and
        [string]$_.set -eq '1' -and
        [string]$_.binding -eq [string]$expected.Binding -and
        $_.resourceKind -eq $expected.ResourceKind -and
        $_.name -eq $expected.ResourceName
    })
    $reflectionPass = $reflectionMatches.Count -eq 1
    $rowPass = $enumPass -and $factoryPass -and $writePass -and $reflectionPass -and $ownerPass
    $atmosphereDescriptorRows.Add([pscustomobject]@{
        constant = $expected.Constant
        binding = $expected.Binding
        descriptorType = $expected.DescriptorType
        spirvResourceKind = $expected.ResourceKind
        spirvPath = $expected.SpvPath
        spirvResourceName = $expected.ResourceName
        enumPass = $enumPass
        factoryPass = $factoryPass
        featureWritePass = $writePass
        spirvReflectionPass = $reflectionPass
        factoryOwnershipPass = $ownerPass
        contractPass = $rowPass
    })
    if (-not $rowPass) {
        $issues.Add([pscustomobject]@{
            rule = 'AtmosphereDescriptorContractMismatch'
            subject = $expected.Constant
            detail = "enum=$enumPass,factory=$factoryPass,write=$writePass,reflection=$reflectionPass,ownership=$ownerPass"
        })
    }
}
$atmosphereDescriptorRows | Sort-Object binding | Export-Csv -LiteralPath (Join-Path $OutputRoot 'atmosphere-descriptor-contract.csv') -NoTypeInformation -Encoding utf8

# Shader registrations and material-pass mappings are parsed from the current
# registration owner. Variable-backed graphics entries are resolved to their
# declared VansShaderEntry where possible.
$registrationPath = 'Source/EngineCore/RenderCore/VansShaderRegistrations.cpp'
$registrationAbsolutePath = Join-Path $SourceRoot $registrationPath
$registrationText = Get-Content -LiteralPath $registrationAbsolutePath -Raw
$entryVariables = @{}
$entryPattern = 'VansGraphics::VansShaderEntry\s+(?<variable>[A-Za-z_][A-Za-z0-9_]*)\s*(?:=\s*)?\{\s*"(?<id>[^"]+)"\s*,\s*"(?<path>[^"]+)"'
foreach ($match in [regex]::Matches($registrationText, $entryPattern, [System.Text.RegularExpressions.RegexOptions]::Singleline)) {
    $entryVariables[$match.Groups['variable'].Value] = [pscustomobject]@{
        programId = $match.Groups['id'].Value
        sourcePath = $match.Groups['path'].Value
    }
}

$registrationPattern = 'reg\.Register(?<kind>Graphics|Compute|RayTracing)Shader\(\s*"(?<name>[^"]+)"\s*,(?<payload>.*?)\);'
$shaderRegistrationRows = @([regex]::Matches(
    $registrationText,
    $registrationPattern,
    [System.Text.RegularExpressions.RegexOptions]::Singleline) | ForEach-Object {
        $kind = $_.Groups['kind'].Value
        $name = $_.Groups['name'].Value
        $payload = $_.Groups['payload'].Value.Trim()
        $programId = $name
        $sourcePath = ''
        $resolution = 'unresolved-expression'

        if ($payload -match '^std::move\((?<variable>[A-Za-z_][A-Za-z0-9_]*)\)') {
            $variable = $Matches['variable']
            if ($entryVariables.ContainsKey($variable)) {
                $programId = $entryVariables[$variable].programId
                $sourcePath = $entryVariables[$variable].sourcePath
                $resolution = 'named-entry'
            }
        }
        elseif ($payload -match '^(?<variable>[A-Za-z_][A-Za-z0-9_]*)\s*$') {
            $variable = $Matches['variable']
            if ($entryVariables.ContainsKey($variable)) {
                $programId = $entryVariables[$variable].programId
                $sourcePath = $entryVariables[$variable].sourcePath
                $resolution = 'named-entry'
            }
        }
        elseif ($kind -eq 'Graphics' -and $payload -match '^\{\s*"(?<id>[^"]+)"\s*,\s*"(?<path>[^"]+)"') {
            $programId = $Matches['id']
            $sourcePath = $Matches['path']
            $resolution = 'inline-entry'
        }
        elseif ($kind -ne 'Graphics' -and $payload -match '^\s*"(?<path>[^"]+)"') {
            $sourcePath = $Matches['path']
            $resolution = 'direct-path'
        }

        [pscustomobject]@{
            path = $registrationPath
            line = Get-LineNumber -Text $registrationText -Offset $_.Index
            registrationKind = $kind
            registrationName = $name
            programId = $programId
            sourcePath = $sourcePath
            resolution = $resolution
        }
    } | Sort-Object registrationName)
$shaderRegistrationRows | Export-Csv -LiteralPath (Join-Path $OutputRoot 'shader-registrations.csv') -NoTypeInformation -Encoding utf8

$duplicateShaderNames = @($shaderRegistrationRows | Group-Object registrationName | Where-Object Count -gt 1)
foreach ($duplicate in $duplicateShaderNames) {
    $issues.Add([pscustomobject]@{
        rule = 'DuplicateShaderRegistration'
        subject = $duplicate.Name
        detail = "count=$($duplicate.Count)"
    })
}

$materialPassPattern = 'reg\.RegisterMaterialPasses\(\s*(?<material>[^,]+),\s*\{(?<body>.*?)\}\s*\);'
$materialPassRows = [System.Collections.Generic.List[object]]::new()
foreach ($registration in [regex]::Matches(
    $registrationText,
    $materialPassPattern,
    [System.Text.RegularExpressions.RegexOptions]::Singleline)) {
    $material = $registration.Groups['material'].Value.Trim() -replace '^VansGraphics::', ''
    $body = $registration.Groups['body'].Value
    foreach ($mapping in [regex]::Matches($body, '\{\s*VansGraphics::VansPass::(?<pass>[A-Za-z0-9_]+)\s*,\s*"(?<shader>[^"]+)"\s*\}')) {
        $materialPassRows.Add([pscustomobject]@{
            path = $registrationPath
            line = Get-LineNumber -Text $registrationText -Offset ($registration.Index + $mapping.Index)
            materialType = $material
            pass = $mapping.Groups['pass'].Value
            shader = $mapping.Groups['shader'].Value
        })
    }
}
$materialPassRows | Sort-Object materialType, pass | Export-Csv -LiteralPath (Join-Path $OutputRoot 'material-passes.csv') -NoTypeInformation -Encoding utf8

$registeredShaderNames = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
foreach ($row in $shaderRegistrationRows) {
    [void]$registeredShaderNames.Add($row.registrationName)
}
foreach ($row in $materialPassRows) {
    if (-not $registeredShaderNames.Contains($row.shader)) {
        $issues.Add([pscustomobject]@{
            rule = 'MaterialPassReferencesUnknownShader'
            subject = "$($row.materialType)/$($row.pass)"
            detail = $row.shader
        })
    }
}

# GLSL descriptor declarations. This is deliberately labelled source-only:
# CPU offsetof/sizeof and SPIR-V reflection parity remain an explicit later
# gate and are never inferred from text.
$descriptorRows = [System.Collections.Generic.List[object]]::new()
foreach ($file in $shaderFiles | Where-Object { $_.Extension.ToLowerInvariant() -ne '.spv' }) {
    $lines = @(Get-Content -LiteralPath $file.FullName)
    for ($index = 0; $index -lt $lines.Count; ++$index) {
        $line = $lines[$index]
        $layoutMatch = [regex]::Match($line, 'layout\s*\((?<layout>[^)]*)\)')
        $storageMatch = [regex]::Match($line, '\b(?<storage>uniform|buffer)\b\s*(?<name>[A-Za-z_][A-Za-z0-9_]*)?')
        if (-not $layoutMatch.Success -or -not $storageMatch.Success) {
            continue
        }
        $layout = $layoutMatch.Groups['layout'].Value
        $setMatch = [regex]::Match($layout, '\bset\s*=\s*(?<value>[0-9]+)')
        $bindingMatch = [regex]::Match($layout, '\bbinding\s*=\s*(?<value>[0-9]+)')
        $descriptorRows.Add([pscustomobject]@{
            path = Convert-ToRelativePath $file.FullName
            line = $index + 1
            set = if ($setMatch.Success) { $setMatch.Groups['value'].Value } else { '' }
            binding = if ($bindingMatch.Success) { $bindingMatch.Groups['value'].Value } else { '' }
            storage = if ($storageMatch.Success) { $storageMatch.Groups['storage'].Value } else { '' }
            declaredName = if ($storageMatch.Success) { $storageMatch.Groups['name'].Value } else { '' }
            declaration = $line.Trim()
            abiStatus = 'source-only-unverified'
        })
    }
}
$descriptorRows | Sort-Object path, line | Export-Csv -LiteralPath (Join-Path $OutputRoot 'glsl-descriptor-declarations.csv') -NoTypeInformation -Encoding utf8

# Persistent primary/immediate command buffers: the creation list is treated
# as the current naming authority only for inventory purposes. Each row is
# checked against fence reset, fence destruction and command-buffer teardown.
$devicePath = 'Source/EngineCore/RenderCore/VulkanCore/VansVKDevice.cpp'
$deviceText = Get-Content -LiteralPath (Join-Path $SourceRoot $devicePath) -Raw
$rendererPath = 'Source/EngineCore/RenderCore/VulkanCore/VansVKRenderer.cpp'
$rendererText = Get-Content -LiteralPath (Join-Path $SourceRoot $rendererPath) -Raw
$deviceHeaderPath = 'Source/EngineCore/RenderCore/VulkanCore/VansVKDevice.h'
$deviceHeaderText = Get-Content -LiteralPath (Join-Path $SourceRoot $deviceHeaderPath) -Raw
$commandHeaderText = Get-Content -LiteralPath (Join-Path $SourceRoot 'Source/EngineCore/RenderCore/VulkanCore/VansVKCommandBuffer.h') -Raw
$commandSourceText = Get-Content -LiteralPath (Join-Path $SourceRoot 'Source/EngineCore/RenderCore/VulkanCore/VansVKCommandBuffer.cpp') -Raw
$waitStart = $commandSourceText.IndexOf('bool VansGraphics::VansVKCommandBuffer::WaitForFence(')
$submitStart = $commandSourceText.IndexOf('bool VansGraphics::VansVKCommandBuffer::SubmitCommands(')
$waitBody = if ($waitStart -ge 0 -and $submitStart -gt $waitStart) { $commandSourceText.Substring($waitStart,$submitStart-$waitStart) } else { '' }
$waitedSubmitResetsFence =
    $commandHeaderText -match 'bool\s+wait_fence\s*=\s*true' -and
    $commandSourceText -match 'if\s*\(\s*wait_fence\s*\)[\s\S]*?WaitForFence\s*\(\s*device\s*,\s*fence\s*\)' -and
    $waitBody.IndexOf('vkWaitForFences(') -ge 0 -and $waitBody.IndexOf('vkResetFences(') -gt $waitBody.IndexOf('vkWaitForFences(')
$getterPattern = 'VansVKCommandBuffer\s*&\s*(?<getter>[A-Za-z_]\w*)\s*\(\s*\)\s*\{\s*return\s+(?<member>m_\w+)\s*;\s*\}'
$fenceResetSites = [Collections.Generic.List[object]]::new()
if ($waitedSubmitResetsFence) {
    foreach ($getter in [regex]::Matches($deviceHeaderText,$getterPattern)) {
        foreach ($file in (Get-CodeFiles @('Source\EngineCore\RenderCore') | Where-Object Extension -eq '.cpp')) {
            $text = Get-Content -LiteralPath $file.FullName -Raw
            if (-not $text.Contains($getter.Groups['getter'].Value)) { continue }
            foreach ($site in @(Find-SynchronousCommandBufferSubmit $text $getter.Groups['getter'].Value)) {
                $fenceResetSites.Add([pscustomobject]@{
                    member=$getter.Groups['member'].Value; getter=$site.Getter; alias=$site.Alias
                    path=Convert-ToRelativePath $file.FullName; line=Get-LineNumber $text $site.Offset
                    mechanism='SubmitCommands default wait=true -> WaitForFence -> vkResetFences'
                })
            }
        }
    }
}
$fenceResetSites | Export-Csv -LiteralPath (Join-Path $OutputRoot 'command-buffer-fence-reset-sites.csv') -NoTypeInformation -Encoding utf8
$createPattern = 'createFrameCommandBuffer\(\s*(?<member>m_[A-Za-z0-9_]+)\s*,\s*(?<queue>m_[A-Za-z0-9_]+)\s*,\s*"(?<name>[^"]+)"\s*\)'
$commandBufferRows = @([regex]::Matches($deviceText, $createPattern) | ForEach-Object {
    $member = $_.Groups['member'].Value
    $sharedResetCount = @($fenceResetSites | Where-Object member -eq $member).Count
    $resetCount = ([regex]::Matches($deviceText, "resetIfValid\($([regex]::Escape($member))\.m_CommandBufferFinishSubmitFence\)")).Count
    $destroyFenceCount = ([regex]::Matches($deviceText, "DestroyVKFence\($([regex]::Escape($member))\.m_CommandBufferFinishSubmitFence\)")).Count
    $destroyCommandBufferCount = ([regex]::Matches($deviceText, "$([regex]::Escape($member))\.DestroyVulkanCommandBuffer\(")).Count
    [pscustomobject]@{
        path = $devicePath
        line = Get-LineNumber -Text $deviceText -Offset $_.Index
        member = $member
        name = $_.Groups['name'].Value
        role = if ($member -eq 'm_ImmediateGraphicsCommandBuffer') { 'immediate' } else { 'frame-primary' }
        level = 'primary'
        queueFamilyExpression = $_.Groups['queue'].Value
        fenceOwner = $member
        resetFenceCount = $resetCount
        synchronousWaitResetCount = $sharedResetCount
        destroyFenceCount = $destroyFenceCount
        destroyCommandBufferCount = $destroyCommandBufferCount
        lifecycleComplete = (($resetCount -gt 0 -or $sharedResetCount -gt 0) -and $destroyFenceCount -gt 0 -and $destroyCommandBufferCount -gt 0)
    }
} | Sort-Object line)
$commandBufferRows | Export-Csv -LiteralPath (Join-Path $OutputRoot 'command-buffers.csv') -NoTypeInformation -Encoding utf8

foreach ($row in $commandBufferRows) {
    if (-not $row.lifecycleComplete) {
        $issues.Add([pscustomobject]@{
            rule = 'CommandBufferLifecycleIncomplete'
            subject = $row.member
            detail = "reset=$($row.resetFenceCount),destroyFence=$($row.destroyFenceCount),destroyCommandBuffer=$($row.destroyCommandBufferCount)"
        })
    }
}

$policyText = Get-Content -LiteralPath (Join-Path $SourceRoot 'Source/EngineCore/RenderCore/VansRenderRuntimeConfig.h') -Raw
$frameRingSizeMatch = [regex]::Match($policyText, 'MaximumFramesInFlight\s*=\s*(?<count>[0-9]+)')
if ($deviceHeaderText -notmatch 'kMaxFrameContextsInFlight\s*=\s*VansCommandRecordingConfig::MaximumFramesInFlight' -or -not $frameRingSizeMatch.Success) {
    throw 'Cannot resolve the current typed frame-ring capacity policy'
}
$parallelThreadCountMatch = [regex]::Match($deviceHeaderText, 'm_ParallelRecordThreadCount\s*=\s*(?<count>[0-9]+)')
$frameRingCount = if ($frameRingSizeMatch.Success) { [int]$frameRingSizeMatch.Groups['count'].Value } else { 0 }
$parallelThreadCount = if ($parallelThreadCountMatch.Success) { [int]$parallelThreadCountMatch.Groups['count'].Value } else { 0 }
$secondaryCountPerContext = if ($parallelThreadCount -gt 0) { $parallelThreadCount + 1 } else { 0 }

$commandBufferGroupRows = [System.Collections.Generic.List[object]]::new()
foreach ($row in $commandBufferRows) {
    $commandBufferGroupRows.Add([pscustomobject]@{
        group = $row.name
        owner = 'VansVKDevice'
        role = $row.role
        level = $row.level
        queueFamilyExpression = $row.queueFamilyExpression
        objectCount = 1
        countSource = 'one persistent member'
        createPath = $row.path
        createLine = $row.line
        resetOwner = if ($row.resetFenceCount -gt 0) { 'VansVKDevice::WaitForDevice' } elseif ($row.synchronousWaitResetCount -gt 0) { 'VansVKCommandBuffer::WaitForFence (source-traced synchronous submit)' } else { 'unproven reset owner' }
        submitOwner = if ($row.role -eq 'immediate') { 'multiple direct submit owners; inventory required' } else { 'VansFrameSubmitOrchestrator or frame-ring sync path' }
        retireOwner = if ($row.role -eq 'immediate') { 'direct caller wait/reset' } else { 'VansVKDevice::RetireSubmittedFrame' }
    })
}
$commandBufferGroupRows.Add([pscustomobject]@{
    group = 'FrameContextRingGraphics'
    owner = 'VansVKDevice::VansFrameContextRingSlot'
    role = 'frame-ring-primary'
    level = 'primary'
    queueFamilyExpression = 'm_GraphicsQueueFamilyIndex'
    objectCount = $frameRingCount
    countSource = 'kMaxFrameContextsInFlight'
    createPath = $rendererPath
    createLine = Get-LineNumber -Text $rendererText -Offset ([regex]::Match($rendererText, 'bool VansVKDevice::EnsureFrameContextRingResources\(').Index)
    resetOwner = 'VansVKDevice::WaitForFrameContextRingSlot'
    submitOwner = 'VansFrameSubmitOrchestrator synchronous GraphicsFrame'
    retireOwner = 'VansVKDevice::WaitForFrameContextRingSlot/DestroyFrameContextRingResources'
})
$asyncEntryPattern = '\{\s*(?<member>[A-Za-z_]\w*)\s*,\s*VansQueueRole::(?<queue>Graphics|Compute)\s*,\s*"(?<name>[^"]+)"\s*,\s*"(?<reset>[^"]+)"\s*\}'
$asyncEntries = @([regex]::Matches($deviceHeaderText,$asyncEntryPattern))
$asyncCount = [regex]::Match($deviceHeaderText,'std::array<VansCommandEntry,\s*(?<count>\d+)>\s+Entries')
if (-not $asyncCount.Success -or $asyncEntries.Count -ne [int]$asyncCount.Groups['count'].Value) {
    throw 'Cannot resolve the current per-slot async command-entry catalog'
}
foreach ($entry in $asyncEntries) {
    $commandBufferGroupRows.Add([pscustomobject]@{
        group='FrameContextAsync.'+$entry.Groups['name'].Value
        owner='VansVKDevice::VansFrameContextRingSlot.asyncCommands.'+$entry.Groups['member'].Value
        role='frame-ring-async-primary'; level='primary'
        queueFamilyExpression=if ($entry.Groups['queue'].Value -eq 'Compute') { 'm_ComputeQueueFamilyIndex' } else { 'm_GraphicsQueueFamilyIndex' }
        objectCount=$frameRingCount; countSource='MaximumFramesInFlight and VansAsyncFrameCommands::Entries'
        createPath=$devicePath; createLine=Get-LineNumber $deviceText ($deviceText.IndexOf('bool VansVKDevice::CreateAsyncFrameCommands('))
        resetOwner='WaitForFrameContextRingSlot -> ResetSubmittedAsyncFrameCommands'
        submitOwner='VansFrameSubmitOrchestrator'; retireOwner='WaitForCompletion waits all submitted node fences'
    })
}
$commandBufferGroupRows.Add([pscustomobject]@{
    group='FrameContextProjectPrelude'; owner='VansVKDevice::VansFrameContextRingSlot.projectPreludeCommandBuffer'
    role='optional-project-prelude'; level='primary'; queueFamilyExpression='m_GraphicsQueueFamilyIndex'
    objectCount=$frameRingCount; countSource='optional per-slot Prelude capacity'
    createPath=$rendererPath; createLine=Get-LineNumber $rendererText ($rendererText.IndexOf('auto& command = slot.projectPreludeCommandBuffer;'))
    resetOwner='WaitForFrameContextRingSlot'; submitOwner='slot.projectPreludeSubmit'
    retireOwner='WaitForFrameContextRingSlot/DestroyFrameContextRingResources'
})
foreach ($secondaryContext in @(
    @{ Group = 'ShadowSecondary'; Member = 'shadowSecondaryCommands' },
    @{ Group = 'GBufferSecondary'; Member = 'gbufferSecondaryCommands' },
    @{ Group = 'DecalSecondary'; Member = 'decalSecondaryCommands' }
)) {
    $commandBufferGroupRows.Add([pscustomobject]@{
        group = $secondaryContext.Group
        owner = "VansVKDevice::VansFrameContextRingSlot/$($secondaryContext.Member)"
        role = 'worker-secondary'
        level = 'secondary'
        queueFamilyExpression = 'm_GraphicsQueueFamilyIndex'
        objectCount = $frameRingCount*$secondaryCountPerContext
        countSource = 'MaximumFramesInFlight * (m_ParallelRecordThreadCount + 1)'
        createPath = $rendererPath
        createLine = Get-LineNumber -Text $rendererText -Offset ([regex]::Match($rendererText, 'bool VansVKDevice::InitializeParallelCommandRecording\(').Index)
        resetOwner = 'VansVKDevice::ResetGBufferSecondaryCommandBuffersIfNeeded'
        submitOwner = 'vkCmdExecuteCommands on owning primary'
        retireOwner = 'owning primary frame fence'
    })
}
$commandBufferGroupRows | Export-Csv -LiteralPath (Join-Path $OutputRoot 'command-buffer-groups.csv') -NoTypeInformation -Encoding utf8

# Record every production command-buffer/fence operation so later migrations
# can prove old owners have reached zero without relying on stale line numbers.
$productionFiles = Get-CodeFiles @('Source\Application', 'Source\EngineCore', 'Source\RuntimeExport')
$operationPattern = 'SubmitCommands\s*\(|BeginCommandBuffer\s*\(|BeginCommandBufferRecord\s*\(|EndCommandBufferRecord\s*\(|ResetCommandBuffer\s*\(|WaitForFence\s*\(|ResetFence\s*\(|m_CommandBufferFinishSubmitFence'
$operationRows = [System.Collections.Generic.List[object]]::new()
foreach ($file in $productionFiles) {
    $lines = @(Get-Content -LiteralPath $file.FullName)
    for ($index = 0; $index -lt $lines.Count; ++$index) {
        if ($lines[$index] -notmatch $operationPattern) {
            continue
        }
        $kind = switch -Regex ($lines[$index]) {
            '^\s*static\s+bool\s+SubmitCommands\s*\(' { 'submit-declaration'; break }
            '^\s*bool\s+VansGraphics::VansVKCommandBuffer::SubmitCommands\s*\(' { 'submit-definition'; break }
            'SubmitCommands\s*\(' { 'submit'; break }
            'BeginCommandBuffer(?:Record)?\s*\(' { 'begin'; break }
            'EndCommandBufferRecord\s*\(' { 'end'; break }
            'ResetCommandBuffer\s*\(' { 'reset-command-buffer'; break }
            'WaitForFence\s*\(' { 'wait-fence'; break }
            'ResetFence\s*\(' { 'reset-fence'; break }
            default { 'fence-reference' }
        }
        $operationRows.Add([pscustomobject]@{
            path = Convert-ToRelativePath $file.FullName
            line = $index + 1
            kind = $kind
            text = $lines[$index].Trim()
        })
    }
}
$operationRows | Sort-Object path, line | Export-Csv -LiteralPath (Join-Path $OutputRoot 'command-buffer-operations.csv') -NoTypeInformation -Encoding utf8

# 当前槽主图和 Prelude 共用节点类型；只提取当前真实 owner，不保留旧成员名。
$nodeNames = @{}
$nameScope = [regex]::Match($rendererText, 'namespace VansFrameSubmitNodeNames\s*\{(?<body>.*?)\}',
    [System.Text.RegularExpressions.RegexOptions]::Singleline)
foreach ($name in [regex]::Matches($nameScope.Groups['body'].Value,
    'constexpr const char\*\s+(?<symbol>\w+)\s*=\s*"(?<value>[^"]+)"')) {
    $nodeNames[$name.Groups['symbol'].Value] = $name.Groups['value'].Value
}
$rendererMask = Get-CppInventoryCodeMask $rendererText
$submitHeaderText = Get-Content -Raw -LiteralPath (Join-Path $SourceRoot 'Source/EngineCore/RenderCore/VulkanCore/VansFrameSubmitOrchestrator.h')
$defaultQueue = [regex]::Match($submitHeaderText,
    '(?s)struct VansFrameSubmitNode\s*\{.*?VansQueueRole\s+queue\s*=\s*VansQueueRole::(?<value>\w+)')
if (-not $defaultQueue.Success) { throw 'Current submit node default queue could not be resolved' }
$submitOwnerPattern = '(?:CurrentFrameSubmitGraph\s*\(\s*\)|slot\.projectPreludeSubmit)'
$submitBlockPattern = 'VansFrameSubmitNode\s+(?<variable>[A-Za-z_][A-Za-z0-9_]*);(?<body>(?:(?!VansFrameSubmitNode\s).)*?)(?<owner>' +
    $submitOwnerPattern + ')\s*\.\s*AddNode\s*\(\s*std::move\s*\(\s*\k<variable>\s*\)\s*\)\s*;'
$submitNodeRows = @([regex]::Matches(
    $rendererMask,
    $submitBlockPattern,
        [System.Text.RegularExpressions.RegexOptions]::Singleline) | ForEach-Object {
        $variable = $_.Groups['variable'].Value
        $body = $rendererText.Substring($_.Groups['body'].Index,$_.Groups['body'].Length)
        $escapedVariable = [regex]::Escape($variable)
        $nameMatch = [regex]::Match($body, $escapedVariable + '\.name\s*=\s*VansFrameSubmitNodeNames::(?<symbol>\w+)')
        if (-not $nameMatch.Success -or -not $nodeNames.ContainsKey($nameMatch.Groups['symbol'].Value)) {
            throw "Unresolved current submit node name: $variable"
        }
        $queueMatch = [regex]::Match($body, $escapedVariable + '\.queue\s*=\s*VansQueueRole::(?<value>[A-Za-z0-9_]+)')
        $commandMatch = [regex]::Match($body, $escapedVariable + '\.commandBuffers\s*=\s*\{\s*(?<value>[^}]+)\}')
        $waitMatch = [regex]::Match($body, $escapedVariable + '\.waits\s*=\s*\{(?<value>.*?)\};', [System.Text.RegularExpressions.RegexOptions]::Singleline)
        $signalMatch = [regex]::Match($body, $escapedVariable + '\.signals\s*=\s*\{(?<value>.*?)\};', [System.Text.RegularExpressions.RegexOptions]::Singleline)
        $resourceMatch = [regex]::Match($body, $escapedVariable + '\.resources\s*=\s*\{(?<value>.*?)\};', [System.Text.RegularExpressions.RegexOptions]::Singleline)
        [pscustomobject]@{
            path = $rendererPath
            line = Get-LineNumber -Text $rendererText -Offset $_.Index
            variable = $variable
            graphOwner = $_.Groups['owner'].Value
            nodeName = $nodeNames[$nameMatch.Groups['symbol'].Value]
            queueRole = if ($queueMatch.Success) { $queueMatch.Groups['value'].Value } else { $defaultQueue.Groups['value'].Value+' (node default)' }
            commandBufferExpression = if ($commandMatch.Success) { $commandMatch.Groups['value'].Value.Trim() } else { '' }
            waitCount = if ($waitMatch.Success) { ([regex]::Matches($waitMatch.Groups['value'].Value, 'VansSyncPoint::')).Count } else { 0 }
            signalCount = if ($signalMatch.Success) { ([regex]::Matches($signalMatch.Groups['value'].Value, 'VansSyncPoint::')).Count } else { 0 }
            resourceCount = if ($resourceMatch.Success) { ([regex]::Matches($resourceMatch.Groups['value'].Value, '\{\s*"')).Count } else { 0 }
        }
    } | Sort-Object line)
$submitCallCount = [regex]::Matches($rendererMask, $submitOwnerPattern+'\s*\.\s*AddNode\s*\(').Count
if (-not $submitCallCount -or $submitNodeRows.Count -ne $submitCallCount) {
    throw "Current submit inventory incomplete: calls=$submitCallCount nodes=$($submitNodeRows.Count)"
}
$submitNodeRows | Export-Csv -LiteralPath (Join-Path $OutputRoot 'submit-nodes.csv') -NoTypeInformation -Encoding utf8

# Feature resource-state touchpoints. These are raw ownership candidates, not
# a claim that the tracker already generates barriers.
$resourceStatePattern = 'm_ImageLayout|SetTrackedImageLayout\s*\(|SetImageMemoryBarrier\s*\(|VkDescriptorSetLayoutBinding|SubmitCommands\s*\(|GetCommandBuffer\s*\('
$resourceStateRows = [System.Collections.Generic.List[object]]::new()
foreach ($file in Get-CodeFiles @('Source\EngineCore\RenderCore')) {
    $lines = @(Get-Content -LiteralPath $file.FullName)
    for ($index = 0; $index -lt $lines.Count; ++$index) {
        if ($lines[$index] -notmatch $resourceStatePattern) {
            continue
        }
        $kind = switch -Regex ($lines[$index]) {
            'SetTrackedImageLayout\s*\(' { 'tracker-write'; break }
            'SetImageMemoryBarrier\s*\(' { 'barrier-record'; break }
            'm_ImageLayout' { 'image-layout-state'; break }
            'VkDescriptorSetLayoutBinding' { 'descriptor-layout'; break }
            'SubmitCommands\s*\(' { 'direct-submit'; break }
            default { 'command-buffer-borrow' }
        }
        $resourceStateRows.Add([pscustomobject]@{
            path = Convert-ToRelativePath $file.FullName
            line = $index + 1
            kind = $kind
            text = $lines[$index].Trim()
        })
    }
}
$resourceStateRows | Sort-Object path, line | Export-Csv -LiteralPath (Join-Path $OutputRoot 'feature-resource-state-touchpoints.csv') -NoTypeInformation -Encoding utf8

$issues | Export-Csv -LiteralPath (Join-Path $OutputRoot 'inventory-issues.csv') -NoTypeInformation -Encoding utf8

$semanticArtifactNames = @(
    'shader-files.csv',
    'spirv-reflection.csv',
    'spirv-bindings.csv',
    'atmosphere-descriptor-contract.csv',
    'shader-registrations.csv',
    'material-passes.csv',
    'glsl-descriptor-declarations.csv',
    'command-buffers.csv',
    'command-buffer-groups.csv',
    'command-buffer-operations.csv',
    'command-buffer-fence-reset-sites.csv',
    'submit-nodes.csv',
    'feature-resource-state-touchpoints.csv',
    'inventory-issues.csv'
)
$semanticHashes = @($semanticArtifactNames | ForEach-Object {
    $artifactPath = Join-Path $OutputRoot $_
    "$_=$((Get-FileHash -LiteralPath $artifactPath -Algorithm SHA256).Hash.ToLowerInvariant())"
})
$fingerprintBytes = [System.Text.Encoding]::UTF8.GetBytes($semanticHashes -join "`n")
$fingerprintAlgorithm = [System.Security.Cryptography.SHA256]::Create()
try {
    $inventoryFingerprint = [Convert]::ToHexString($fingerprintAlgorithm.ComputeHash($fingerprintBytes)).ToLowerInvariant()
}
finally {
    $fingerprintAlgorithm.Dispose()
}

$summary = [ordered]@{
    schema = 'forest.render-architecture-inventory.v1'
    generatedAtUtc = [DateTime]::UtcNow.ToString('o')
    head = $head.Trim()
    sourceRoot = $SourceRoot.Replace('\', '/')
    shaderFileCount = $shaderFileRows.Count
    shaderSourceCount = @($shaderFileRows | Where-Object kind -eq 'source').Count
    shaderArtifactCount = @($shaderFileRows | Where-Object kind -eq 'artifact').Count
    spirvValidationPassCount = @($spirvReflectionRows | Where-Object validation -eq 'pass').Count
    spirvReflectionPassCount = @($spirvReflectionRows | Where-Object reflection -eq 'pass').Count
    spirvReflectedBindingCount = $spirvBindingRows.Count
    atmosphereDescriptorBindingCount = $atmosphereDescriptorRows.Count
    atmosphereDescriptorContractPass = @($atmosphereDescriptorRows | Where-Object contractPass -eq $true).Count -eq $atmosphereBindingContract.Count
    shaderRegistrationCount = $shaderRegistrationRows.Count
    unresolvedShaderRegistrationCount = @($shaderRegistrationRows | Where-Object resolution -eq 'unresolved-expression').Count
    materialPassCount = $materialPassRows.Count
    glslDescriptorDeclarationCount = $descriptorRows.Count
    persistentCommandBufferCount = $commandBufferRows.Count
    lifecycleCompleteCommandBufferCount = @($commandBufferRows | Where-Object lifecycleComplete -eq $true).Count
    primaryCommandBufferObjectCapacity = @($commandBufferGroupRows | Where-Object level -eq 'primary' | Measure-Object -Property objectCount -Sum).Sum
    secondaryCommandBufferObjectCapacity = @($commandBufferGroupRows | Where-Object level -eq 'secondary' | Measure-Object -Property objectCount -Sum).Sum
    commandBufferGroupCount = $commandBufferGroupRows.Count
    commandBufferOperationCount = $operationRows.Count
    synchronousFenceResetSiteCount = $fenceResetSites.Count
    frameContextCapacity = $frameRingCount
    asyncCommandEntriesPerSlot = $asyncEntries.Count
    directSubmitCallSiteCount = @($operationRows | Where-Object kind -eq 'submit').Count
    directSubmitBypassCallSiteCount = @($operationRows | Where-Object { $_.kind -eq 'submit' -and $_.path -ne 'Source/EngineCore/RenderCore/VulkanCore/VansFrameSubmitOrchestrator.cpp' }).Count
    submitNodeCount = $submitNodeRows.Count
    featureResourceStateTouchpointCount = $resourceStateRows.Count
    issueCount = $issues.Count
    inventoryFingerprint = $inventoryFingerprint
    abiCoverage = 'GLSL and SPIR-V captured independently; CPU sizeof/alignof/offsetof and source-to-SPIR-V parity remain open'
    runtimeBehaviorChanged = $false
}
$summary | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $OutputRoot 'inventory-summary.json') -Encoding utf8

$summaryMarkdown = @"
# R10 Render/Shader/CommandBuffer Inventory

Generated from current source at ``$($summary.generatedAtUtc)``; HEAD ``$($summary.head)``.

| Item | Count |
|---|---:|
| Shader files | $($summary.shaderFileCount) |
| Shader registrations | $($summary.shaderRegistrationCount) |
| SPIR-V validation/reflection pass | $($summary.spirvValidationPassCount) / $($summary.spirvReflectionPassCount) |
| SPIR-V reflected bindings | $($summary.spirvReflectedBindingCount) |
| Atmosphere descriptor contract | $(@($atmosphereDescriptorRows | Where-Object contractPass -eq $true).Count) / $($summary.atmosphereDescriptorBindingCount) |
| Material-pass mappings | $($summary.materialPassCount) |
| GLSL descriptor declarations | $($summary.glslDescriptorDeclarationCount) |
| Persistent primary/immediate command buffers | $($summary.persistentCommandBufferCount) |
| Lifecycle-complete command buffers | $($summary.lifecycleCompleteCommandBufferCount) |
| Primary object capacity (including frame ring) | $($summary.primaryCommandBufferObjectCapacity) |
| Secondary object capacity | $($summary.secondaryCommandBufferObjectCapacity) |
| Production command-buffer operations | $($summary.commandBufferOperationCount) |
| Direct submit call sites | $($summary.directSubmitCallSiteCount) |
| Direct submit bypass call sites | $($summary.directSubmitBypassCallSiteCount) |
| Submit nodes | $($summary.submitNodeCount) |
| Feature resource-state touchpoints | $($summary.featureResourceStateTouchpointCount) |
| Static issues | $($summary.issueCount) |

This output is an offline audit artifact and is never consumed by runtime code. GLSL and SPIR-V rows are captured independently; CPU ABI and source-to-SPIR-V parity are intentionally left open rather than inferred.

Semantic inventory fingerprint: ``$($summary.inventoryFingerprint)``.
"@
Set-Content -LiteralPath (Join-Path $OutputRoot 'README.md') -Value $summaryMarkdown -Encoding utf8

Write-Host "Render architecture inventory written to $OutputRoot"
Write-Host "shaders=$($summary.shaderRegistrationCount) commandBuffers=$($summary.persistentCommandBufferCount) submitNodes=$($summary.submitNodeCount) issues=$($summary.issueCount)"

if ($Enforce -and $issues.Count -gt 0) {
    throw "Render architecture inventory found $($issues.Count) blocking issue(s). See inventory-issues.csv."
}
