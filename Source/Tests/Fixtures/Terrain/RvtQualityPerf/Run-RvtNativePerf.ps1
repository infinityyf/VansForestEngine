[CmdletBinding(DefaultParameterSetName='Run')]
param(
    [Parameter(Mandatory=$true,ParameterSetName='Run')][string]$OutputDirectory,
    [Parameter(Mandatory=$true,ParameterSetName='Run')][ValidateSet('On','Off')][string]$Rvt,
    [Parameter(ParameterSetName='Run')][ValidateSet('Edit','Play')][string]$Mode='Edit',
    [Parameter(ParameterSetName='Run')][string]$CameraPose='470.93 30.49 145.03 -2.61 -98.49 0',
    [Parameter(ParameterSetName='Run')][ValidateRange(120,10000)][int]$MeasurementFrames=300,
    [Parameter(ParameterSetName='Run')][ValidateRange(1,100000)][int]$WarmupFrames=180,
    [Parameter(ParameterSetName='Run')][ValidateRange(180,1800)][int]$TimeoutSeconds=420,
    [Parameter(ParameterSetName='Cleanup',Mandatory=$true)][switch]$CleanupProject,
    [string]$SourceProject='D:\WorkSpace\ForestEngine\DemoHall2Project',
    [string]$Project='D:\WorkSpace\ForestEngine\output\TerrainRVT_QualityPerf_20261105\NativeProject',
    [string]$Executable='D:\WorkSpace\ForestEngine\ForestEngine\.build\cmake-win\ForestEngine\Release\ForestEditor.exe'
)
$ErrorActionPreference='Stop'
$ownedRoot='D:\WorkSpace\ForestEngine\EngineDoc\07_Evidence\Terrain\TerrainRVT_QualityPerf_20261105'
$fixtureOwnedRoot='D:\WorkSpace\ForestEngine\output\TerrainRVT_QualityPerf_20261105'
$authoringFiles=@('ForestProject.json','Scenes/DemoHall2.json','Assets/Terrain/DemoHall.vterrain','Assets/PCG/DemoHallSplines.vpcgspline','ProjectSettings/RenderSettings.json')
function Assert-OwnedPath([string]$Path) {
    $resolved=[IO.Path]::GetFullPath($Path)
    if(-not $resolved.StartsWith($ownedRoot+'\',[StringComparison]::OrdinalIgnoreCase)) { throw "Path must be inside $ownedRoot" }
    return $resolved
}
function Assert-FixturePath([string]$Path) {
    $resolved=[IO.Path]::GetFullPath($Path)
    if(-not $resolved.StartsWith($fixtureOwnedRoot+'\',[StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetFileName($resolved) -ne 'NativeProject') {
        throw "Fixture must be a NativeProject directory inside $fixtureOwnedRoot"
    }
    return $resolved
}
function Get-AuthoringHashes([string]$Root) {
    @($authoringFiles | ForEach-Object { [ordered]@{path=$_;sha256=(Get-FileHash -LiteralPath (Join-Path $Root $_) -Algorithm SHA256).Hash} })
}
function Get-StagedShaderHashes([string]$EngineRoot) {
    $paths=@('Terrain','Decal','RoadDecal','SplineDecal','TerrainRvtDecalBake','TerrainRvtDecalResolve','TerrainRvtFeedback') |
        ForEach-Object { Join-Path $EngineRoot ('EngineAssets/Shaders/'+$_) }
    @((Get-ChildItem -LiteralPath $paths -Recurse -File | Sort-Object FullName) | ForEach-Object {
        [ordered]@{path=$_.FullName.Substring($EngineRoot.Length+1);sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash}
    })
}
$taskProject=Assert-FixturePath $Project
if(@(Get-Process ForestEditor,ForestContractTests,ForestGameLauncher -ErrorAction SilentlyContinue).Count) { throw 'Another native engine process is active.' }
if($CleanupProject) {
    if(-not (Test-Path -LiteralPath $taskProject)) { return }
    $resolved=(Resolve-Path -LiteralPath $taskProject).ProviderPath
    if($resolved -ne $taskProject) { throw 'Fixture path resolution changed.' }
    if(((Get-Item -LiteralPath $resolved -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        (Get-ChildItem -LiteralPath $resolved -Force -Recurse -Attributes ReparsePoint | Select-Object -First 1)) { throw 'Fixture contains a reparse point.' }
    $originalHashes=Get-AuthoringHashes $SourceProject
    $fixtureHashes=Get-AuthoringHashes $taskProject
    if(($originalHashes|ConvertTo-Json -Compress) -cne ($fixtureHashes|ConvertTo-Json -Compress)) { throw 'Fixture authoring files differ from source.' }
    Remove-Item -LiteralPath $resolved -Recurse -Force
    [ordered]@{fixtureRemoved=(-not (Test-Path -LiteralPath $resolved));authoringHashes=$originalHashes} |
        ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $ownedRoot 'FixtureCleanup.json') -Encoding utf8
    return
}
$taskOutput=Assert-OwnedPath $OutputDirectory
if(Test-Path -LiteralPath (Join-Path $taskOutput 'launch.json')) { throw 'Choose a fresh run output directory.' }
New-Item -ItemType Directory -Path $ownedRoot,$taskOutput -Force | Out-Null
$sourceHashes=Get-AuthoringHashes $SourceProject
if(-not (Test-Path -LiteralPath (Join-Path $taskProject 'ForestProject.json'))) {
    New-Item -ItemType Directory -Path $taskProject -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $SourceProject 'ForestProject.json') -Destination $taskProject
    foreach($directory in @('Assets','Library','ProjectSettings','Scenes','Scripts','MotionMatchDataBase')) {
        $from=Join-Path $SourceProject $directory
        if(Test-Path -LiteralPath $from) {
            robocopy $from (Join-Path $taskProject $directory) /E /XJ /COPY:DAT /R:1 /W:1 /NFL /NDL /NP >> (Join-Path $ownedRoot 'Clone.log')
            if($LASTEXITCODE -ge 8) { throw "Fixture copy failed for $directory" }
        }
    }
}
if(($sourceHashes|ConvertTo-Json -Compress) -cne ((Get-AuthoringHashes $taskProject)|ConvertTo-Json -Compress)) { throw 'Fixture authoring files differ before configuration.' }
$terrainPath=Join-Path $taskProject 'Assets/Terrain/DemoHall.vterrain'
$terrainBytes=[IO.File]::ReadAllBytes($terrainPath)
$terrainConfig=[Text.Encoding]::UTF8.GetString($terrainBytes).TrimStart([char]0xFEFF) | ConvertFrom-Json -AsHashtable
$density=if($terrainConfig.ContainsKey('runtimeVirtualTexture')) { $terrainConfig.runtimeVirtualTexture.texelsPerMeter } else { 16.0 }
$terrainConfig.runtimeVirtualTexture=@{enabled=($Rvt -eq 'On');texelsPerMeter=$density}
$engineRoot=Split-Path -Parent (Split-Path -Parent $Executable)
$runtime=Join-Path (Split-Path -Parent $Executable) 'ForestRuntime.dll'
$shaders=Get-StagedShaderHashes $engineRoot
$savedEnvironment=@{}
$keys=@('VK_INSTANCE_LAYERS','VK_LAYER_PATH','VK_LAYER_SETTINGS_PATH','VK_LOADER_LAYERS_ENABLE','VK_LOADER_LAYERS_DISABLE',
    'FORESTENGINE_AUTOPLAY_SECONDS','FORESTENGINE_AUTOPLAY_UI_ACTION','FORESTENGINE_AUTOPLAY_CAMERA_POSE',
    'FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE','FORESTENGINE_PROFILER_VERIFY_DIR','FORESTENGINE_SHADER_FORCE_RECOMPILE',
    'FORESTENGINE_AUTOMATION_SKIP_DEFAULT_SCENE','FORESTENGINE_AUTOPEN_PROJECT','FORESTENGINE_AUTOCLOSE_SECONDS',
    'FORESTENGINE_GPU_PROFILE_DUMP_DIR','FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES','FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES',
    'FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP','FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY','FORESTENGINE_PRESENT_TIMING_JSONL')
foreach($key in $keys) {
    $savedEnvironment[$key]=[Environment]::GetEnvironmentVariable($key)
    # Native getenv treats an empty environment entry as an enabled presence switch.
    Remove-Item -LiteralPath ('Env:'+$key) -ErrorAction SilentlyContinue
}
$runExit=-1
$timedOut=$false
$process=$null
try {
    [IO.File]::WriteAllText($terrainPath,($terrainConfig|ConvertTo-Json -Depth 32),[Text.UTF8Encoding]::new($false))
    $env:VK_LOADER_LAYERS_DISABLE='VK_LAYER_KHRONOS_validation'
    $env:FORESTENGINE_AUTOPEN_PROJECT=$taskProject
    $env:FORESTENGINE_AUTOCLOSE_SECONDS=[string]$TimeoutSeconds
    if($Mode -eq 'Play') {
        $env:FORESTENGINE_AUTOPLAY_SECONDS=[string]$TimeoutSeconds
        $env:FORESTENGINE_AUTOPLAY_UI_ACTION='ui.start_game'
        $env:FORESTENGINE_AUTOPLAY_CAMERA_POSE=$CameraPose
    } else { $env:FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE=$CameraPose }
    $env:FORESTENGINE_GPU_PROFILE_DUMP_DIR=Join-Path $taskOutput 'profile'
    $env:FORESTENGINE_GPU_PROFILE_WARMUP_FRAMES=[string]$WarmupFrames
    $env:FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES=[string]$MeasurementFrames
    $env:FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='1'
    $env:FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1'
    $env:FORESTENGINE_PRESENT_TIMING_JSONL=Join-Path $taskOutput 'present-intervals.jsonl'
    $anchorBefore=[Diagnostics.Stopwatch]::GetTimestamp()
    $anchorUtc=[DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
    $anchorAfter=[Diagnostics.Stopwatch]::GetTimestamp()
    $launch=[ordered]@{date=[DateTimeOffset]::Now.ToString('o');mode=$Mode;rvt=$Rvt;cameraPose=$CameraPose;
        project=$taskProject;scene=(Get-Content -LiteralPath (Join-Path $taskProject 'ForestProject.json') -Raw|ConvertFrom-Json).defaultScene;
        engineRoot=$engineRoot;executable=$Executable;editorSha256=(Get-FileHash -LiteralPath $Executable).Hash;
        runtimeSha256=(Get-FileHash -LiteralPath $runtime).Hash;measurementFrames=$MeasurementFrames;warmupFrames=$WarmupFrames;
        authoringHashesBefore=$sourceHashes;shaderHashesBefore=$shaders;terrainRvt=$terrainConfig.runtimeVirtualTexture;
        projectRenderSettings=(Get-Content -LiteralPath (Join-Path $taskProject 'ProjectSettings/RenderSettings.json') -Raw|ConvertFrom-Json);
        hostClockAnchor=@{ticksBefore=$anchorBefore;ticksAfter=$anchorAfter;tickFrequency=[Diagnostics.Stopwatch]::Frequency;utcMilliseconds=$anchorUtc}}
    $launch|ConvertTo-Json -Depth 24|Set-Content -LiteralPath (Join-Path $taskOutput 'launch.json') -Encoding utf8
    $processOptions=@{FilePath=$Executable;WorkingDirectory=$engineRoot;WindowStyle='Hidden';PassThru=$true;
        RedirectStandardOutput=(Join-Path $taskOutput 'native.log');RedirectStandardError=(Join-Path $taskOutput 'native.stderr.log')}
    $process=Start-Process @processOptions
    $deadline=[DateTime]::UtcNow.AddSeconds($TimeoutSeconds+30)
    while(-not $process.WaitForExit(1000)) {
        if([DateTime]::UtcNow -gt $deadline) { $timedOut=$true; $process.Kill(); $process.WaitForExit(); break }
    }
    $process.WaitForExit()
    $process.Refresh()
    $runExit=$process.ExitCode
} finally {
    if($process -and -not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    [IO.File]::WriteAllBytes($terrainPath,$terrainBytes)
    foreach($key in $keys) {
        if($null -eq $savedEnvironment[$key]) { Remove-Item -LiteralPath ('Env:'+$key) -ErrorAction SilentlyContinue }
        else { [Environment]::SetEnvironmentVariable($key,$savedEnvironment[$key]) }
    }
    $sourceAfter=Get-AuthoringHashes $SourceProject
    $fixtureAfter=Get-AuthoringHashes $taskProject
    $shadersAfter=Get-StagedShaderHashes $engineRoot
    $exitInfo=[ordered]@{exitCode=$runExit;timedOut=$timedOut;sourcePreserved=(($sourceHashes|ConvertTo-Json -Compress) -ceq ($sourceAfter|ConvertTo-Json -Compress));
        fixtureRestored=(($sourceHashes|ConvertTo-Json -Compress) -ceq ($fixtureAfter|ConvertTo-Json -Compress));
        stagedShadersPreserved=(($shaders|ConvertTo-Json -Compress) -ceq ($shadersAfter|ConvertTo-Json -Compress));
        binariesPreserved=($launch.editorSha256 -ceq (Get-FileHash -LiteralPath $Executable).Hash -and $launch.runtimeSha256 -ceq (Get-FileHash -LiteralPath $runtime).Hash);
        profileCaptured=(Test-Path -LiteralPath (Join-Path $taskOutput 'profile/profile_capture.json'));date=[DateTimeOffset]::Now.ToString('o')}
    $exitInfo|ConvertTo-Json -Depth 8|Set-Content -LiteralPath (Join-Path $taskOutput 'exit.json') -Encoding utf8
}
if($timedOut) { exit 124 }
exit $runExit
