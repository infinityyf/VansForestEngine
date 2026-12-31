# DemoHall2 GI 连续镜头工具

从引擎 Git 根目录运行。先用上一层目录的 `BuildForestEngine_Release.bat` 构建。分析脚本需要 NumPy 和 Pillow。

```powershell
$project = (Resolve-Path -LiteralPath '..\..\DemoHall2Project').Path
$config = 'Source\Tests\Fixtures\DemoHall2GIMotion.json'
$output = (Get-Content -LiteralPath $config -Raw | ConvertFrom-Json).output
& '..\.build\cmake-win\ForestEngine\Release\ForestContractTests.exe' --gi-receiver-motion-editor $project $config
if ($LASTEXITCODE -ne 0) { throw 'GI capture failed' }
python -B Tools/Rendering/GIMotion/AnalyzeGIMotionCapture.py $output
if ($LASTEXITCODE -ne 0) { throw 'GI analysis failed' }
```

配置指定 `Scenes/DemoHall2.json`，起始相机与 `DemoHall2GIMotionDollyRoute.json` 一致。测试通过 `ScenePreviewFixture` 和渲染线程在编辑器模式下移动相机，不保存场景或项目设置。镜头先预热 1,024 帧，再按相对关键帧旋转、平移并回到原位。总计 2,045 帧，含 31 次回读。实际渲染分辨率与上采样以 `run.json` 为准。

`output` 相对进程工作目录解析，默认写入工作区外层 `EngineDoc/07_Evidence/Rendering/DemoHall2GIMotion`。原始回读占用较大，运行前检查可用空间。输出目录必须尚不存在。重复采集时在单独的配置副本中指定新目录，保留原有证据。短测时同步调整 `warmupFrames`、`keys` 和 `captureFrames`。捕获帧按从零开始的绝对帧号填写，末帧为预热帧数加最后一个关键帧的帧号。

`GI_EDITOR_MOTION_CAPTURE_PASS` 表示捕获完成。分析脚本使用表面历史、运动向量、相机与接收者记录，检查有限值、成熟表面历史重置以及射线预算。旧记录缺少预算时，提供实测构建的 `--receiver-budget RAYS FAIR_RAYS`。`GI_EDITOR_MOTION_HISTORY_PASS` 只覆盖这些检查。比较移动和静止时的图像还需要排除不同表面与抖动采样带来的差异。

性能采样时使用 `serializeFrames: false` 和空的 `captureFrames`，跳过图像分析。逐帧等待与读回会干扰计时，GPU 时间跨度不能直接换算成正常交互帧率。
