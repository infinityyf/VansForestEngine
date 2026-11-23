param(
    [Parameter(Mandatory)][ValidateSet('Preview', 'Play', 'Visualization')][string]$Mode,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$RoutePath,
    [string]$ProjectPath,
    [string]$EditorPath,
    [switch]$Validation,
    [switch]$CadenceOnly,
    [switch]$FixedWindow
)

$ErrorActionPreference = 'Stop'
if ($CadenceOnly -and $Mode -eq 'Visualization') { throw 'Cadence requires a fixed-camera scene run.' }
if ($FixedWindow -and ($CadenceOnly -or $Mode -eq 'Visualization')) { throw 'Fixed-window capture requires detailed scene profiling.' }
$source = (Resolve-Path (Join-Path $PSScriptRoot '../../../..')).Path
$build = Split-Path $source
$workspace = Split-Path $build
if (!$EditorPath) { $EditorPath = Join-Path $build '.build/cmake-win/ForestEngine/Release/ForestEditor.exe' }
if (!(Test-Path -LiteralPath $EditorPath -PathType Leaf)) { throw "Release Editor binary missing: $EditorPath" }
$editor = (Resolve-Path -LiteralPath $EditorPath).Path
if (!$RoutePath) { $RoutePath = Join-Path $PSScriptRoot 'StationaryDemoHall2.json' }
if (!$ProjectPath) { $ProjectPath = Join-Path $workspace 'DemoHall2Project' }
$route = (Resolve-Path -LiteralPath $RoutePath).Path
$project = (Resolve-Path -LiteralPath $ProjectPath).Path
if (!(Test-Path -LiteralPath (Join-Path $project 'ForestProject.json') -PathType Leaf)) { throw "Project config missing in $project" }
if (Get-Process ForestEditor -ErrorAction SilentlyContinue) { throw 'An Editor instance already owns the render workload.' }
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose an unused evidence directory.' }
$output = (New-Item -ItemType Directory -Path $OutputDirectory).FullName

# The fixture runs in its own PowerShell process with a local Editor working directory.
$env:FORESTENGINE_AUTOPEN_PROJECT = $project
$env:FORESTENGINE_AUTOMATION_SKIP_DEFAULT_SCENE = $null
$env:FORESTENGINE_AUTOPLAY_SECONDS = $null
$env:FORESTENGINE_AUTOPLAY_UI_ACTION = $null
$env:FORESTENGINE_EDITOR_PREVIEW_CAMERA_ROUTE = $null
$env:FORESTENGINE_AUTOPLAY_CAMERA_ROUTE = $null
$env:FORESTENGINE_PROFILER_VERIFY_DIR = $null
$env:FORESTENGINE_GPU_PROFILE_DUMP_DIR = $null
$env:FORESTENGINE_GPU_PROFILE_FIXED_WINDOW = if ($FixedWindow) { '1' } else { $null }
$env:FORESTENGINE_AUTOPLAY_ROUTE_CADENCE_REPORT = $null
$env:FORESTENGINE_PRESENT_TIMING_JSONL = $null
$env:FORESTENGINE_AUTOCLOSE_SECONDS = '900'
$env:VK_INSTANCE_LAYERS = if ($Validation) { 'VK_LAYER_KHRONOS_validation' } else { $null }
if ($Validation) { $env:VK_LOADER_DEBUG = 'layer' }

if ($Mode -eq 'Visualization') {
    $env:FORESTENGINE_PROFILER_VERIFY_DIR = Join-Path $output 'visualization'
    $env:FORESTENGINE_AUTOCLOSE_SECONDS = '220'
} else {
    if ($CadenceOnly) {
        $env:FORESTENGINE_AUTOPLAY_ROUTE_CADENCE_REPORT = Join-Path $output 'cadence.json'
        $env:FORESTENGINE_PRESENT_TIMING_JSONL = Join-Path $output 'present.jsonl'
    } else {
        $env:FORESTENGINE_GPU_PROFILE_DUMP_DIR = Join-Path $output 'profile'
        $env:FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY = '1'
        $env:FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP = '1'
    }
    if ($Mode -eq 'Play') {
        $env:FORESTENGINE_AUTOPLAY_SECONDS = '900'
        $env:FORESTENGINE_AUTOPLAY_UI_ACTION = 'ui.start_game'
        $env:FORESTENGINE_AUTOPLAY_CAMERA_ROUTE = $route
    } else {
        $env:FORESTENGINE_EDITOR_PREVIEW_CAMERA_ROUTE = $route
    }
}

$launch = [ordered]@{
    mode = $Mode
    project = $project
    binary = $editor
    binary_sha256 = (Get-FileHash -LiteralPath $editor).Hash.ToLowerInvariant()
    route = $route
    route_sha256 = (Get-FileHash -LiteralPath $route).Hash.ToLowerInvariant()
    validation_layer = [bool]$Validation
    cadence_only = [bool]$CadenceOnly
    fixed_window = [bool]$FixedWindow
}
$launch | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output 'launch.json') -Encoding UTF8
$stdout = Join-Path $output 'stdout.log'
$stderr = Join-Path $output 'stderr.log'
$process = Start-Process -FilePath $editor -WorkingDirectory $output -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput $stdout -RedirectStandardError $stderr
[void]$process.Handle
$launch.pid = $process.Id
$launch | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output 'launch.json') -Encoding UTF8
$process.WaitForExit()
$launch.exit_code = $process.ExitCode
$launch | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $output 'launch.json') -Encoding UTF8
if ($null -eq $launch.exit_code) { throw 'Editor exit code is unavailable.' }
if ($launch.exit_code -ne 0) { exit $launch.exit_code }
if (Select-String -Quiet -LiteralPath $stdout,$stderr -Pattern '\[ERROR\]|\bVUID-') {
    throw 'Editor log reports an error or a Vulkan validation failure.'
}
if ($Validation -and !(Select-String -Quiet -LiteralPath $stderr -SimpleMatch 'VK_LAYER_KHRONOS_validation')) {
    throw 'Vulkan loader did not report the requested validation layer.'
}
if ($Mode -eq 'Visualization') {
    $report = Get-Content -Raw -LiteralPath (Join-Path $output 'visualization/ui_verification.json') | ConvertFrom-Json
    if (!$report.historySelection -or !$report.pauseResume -or !$report.windowEvents -or !$report.selectedEvent -or !$report.drawVertices -or
        !$report.windowHostMappedGpuEvents -or $report.selectedGpuStatus -ne 'Complete' -or
        !$report.drawCpuUs.timeline.samples -or !$report.drawCpuUs.callTree.samples -or !$report.drawCpuUs.events.samples) {
        throw 'Profiler visualization did not exercise every view and history control.'
    }
} elseif ($CadenceOnly) {
    $report = Get-Content -Raw -LiteralPath (Join-Path $output 'cadence.json') | ConvertFrom-Json
    if (!$report.complete -or $report.detailedProfilerFrames -ne 0 -or !(Test-Path (Join-Path $output 'present.jsonl'))) {
        throw 'Cadence measurement rejected or detailed profiling was enabled.'
    }
} else {
    $report = Get-Content -Raw -LiteralPath (Join-Path $output 'profile/profile_capture.json') | ConvertFrom-Json
    if (!$report.accepted -or $report.invalidFrames -or $report.missingFrames -or !$report.presentQueueTiming.comparable) {
        throw 'Profiler measurement rejected or incomplete.'
    }
}
$launch
