# Cloth GPU 验证工具

这些工具使用 RenderDoc 或既有 Profiler 数据检查 Cloth，不向渲染框架加入 Pass、测试分支或资源。

- `CaptureRenderDoc.py`：以 `qrenderdoc --python` 运行。必需环境变量为 `CLOTH_CAPTURE_EDITOR`（编辑器 EXE）、`CLOTH_CAPTURE_ENGINE`（引擎工作目录）、`CLOTH_CAPTURE_OUTPUT`（证据目录）。使用现有 `FORESTENGINE_AUTOPEN_PROJECT` 指定项目目录、`FORESTENGINE_AUTOCLOSE_SECONDS` 限制运行时间。启动前由调用者核对项目和进程；工具仅接受本次启动日志及完成暖机的捕获。
- `InspectRenderDoc.py`：只读重放。必需 `CLOTH_CAPTURE_FILE`、`CLOTH_CAPTURE_OUTPUT`。`CLOTH_CAPTURE_EXPORT_EVENT=lighting` 自动解析命名的实际 Raw Opaque Lighting Draw；数字可选择指定 event。`CLOTH_CAPTURE_EXPORT_MATCH` 或 `CLOTH_CAPTURE_EXPORT_RESOURCE_IDS` 选择资源。可选 `CLOTH_CAPTURE_DISPLAY_EV` 将真实 `ColorImage` 转为 ACES/sRGB 诊断图，明确区分原始 HDR 和编辑器显示验收。
- `ReplayClothShaderRegression.py`：用 `CLOTH_REPLACEMENT_SHADER` 指定 SPIR-V，在只读捕获重放中比较材质区域；不修改引擎源 Shader。
- `CompareClothEmitterModulation.py`：比较实际矩形灯白色/常量 Tint 捕获与 Cloth 像素的期望调制。
- `CompareGPUProfiles.py`：通过 `--cloth`、`--pbr`、`--report` 比较已通过稳定性门槛的既有 Profiler 输出，报告测量范围。

当前人工预览入口为 AnimationV2 MainScene 的 `Survival_Cloth`。独立 Cloth 测试项目已删除，不提供旧项目路径回退；历史八种布样的结果只作为已完成实验的证据。

验证 SWAT 骨骼动画时使用现有 `FORESTENGINE_AUTOPLAY_SECONDS`，并设置 `CLOTH_CAPTURE_READY_MARKER=Automation Play confirmed`，从 Play 完成后开始暖机。该工具只等待现有日志里程碑，没有增加引擎自动化或渲染分支。

捕获和重放结束后关闭本次 helper 及其子进程，删除本次 RDC、EXR、重复 PNG 和脚本/日志中间文件，仅把最终数字摘要和明确需要的预览纳入正式证据。既有其他任务的捕获、项目源纹理及正常 Library/构建产品不属于临时数据。2026-10-09 已按此边界完成 Cloth 捕获清理，正式数值参考在 `Tools/Rendering/ReferenceData/Cloth`。
