日期2026-12-04。类型：B2真实主角手电隔离Play观察fixture。状态：CPU_PREPARED / 原生待Root。源码/场景基线为正式Main300 Scene `be02181096eaaca8759e6b094db53fc6b48b0d5d12c0de8ef6b2cf6e2c21ba2c`、已发布27运行文件/289制作闭包；不替代它们，不修改生产AimTarget、GAF或人体姿态。验证范围为两个合法初始位置、静态Physics净空、实际camera_follow与Pistol目标消费的CPU检查及原175/160输入协议。本fixture不是连续通关路线；后续原生结果单独登记，失败保留。

本源码位于Source/Tests/Fixtures/LightGoesOn/B2Torch309。运行Lua仅临时安装隔离Stage的Scripts，不放Main。唯一input owner仍是175/160的mask；309复制独立Driver/__fields包装类，不改require缓存类，不新增input mask。ON只走原H、按住右键、L；OFF只走原H和右键，始终未请求灯开。两态须分开Play，避免先开再关的光照历史污染暗对照。所有灯、可见模型、Socket、权重、枪/灯真实几何仍由已发布唯一Pistol/图/Rig负责。无Transform/生产阶段/权重/GAF/Renderer/强度写入；QA标签与私有计数不算动画完成事件。

两个候选：

|route|主角初始位置|CameraFollow yaw / pitch|Observer固定眼位|
|---|---|---|---|
|outside|[3.1,.055,1.25]|5.1569592676468 / 10.06773644180328|[5.25,1.6,1.7]|
|receipt|[4.8,.04,-4]|−178.93973664803713 / 26.778968979534092|[4.7,.58,−2]|

保留Actor原旋转[-.5,.5,.5,.5]、scale .01，真实右键流程使角色向现有相机目标转身。保留相机lookHeight1.5/distance2.4/shoulder.93/sensitivity.12/near.1/FOV42.49410736，鼠标为原175零输入。只提议初始position、相机yaw/pitch与现有QA175 Script path/fields/enable。prepare309.py额外列出应临时禁用的其他QA Driver，使175只有一个输入owner；保留当前palm_performance既有runtime.begin_game；若Root选用隔离完整输入场景，则复用其现有hand_bootstrap291，两者只保留当前已启用的一条启动路径。生产F/palm完全不变。若Stage缺原隔离QA175实体或现有Gameplay启动owner，预检拒绝，不自动造替代实体或状态机。

生成精确字段候选（只读工程，不安装、不启动Editor）：

```powershell
python <本目录>/prepare309.py --project <隔离Stage> --route outside --state on --output <全新输出目录>
```

四次分别用outside/off、outside/on、receipt/off、receipt/on。输出scene_delta.json含当前整Scene SHA、每字段old/new、27/相机/owner依赖SHA与3条runtime清单。脚本没有--apply，不写输入工程；Root逐字段临装/恢复。Runtime/Scripts/b2_torch309.lua为新脚本；Inputs/Scripts/_torch175.lua与_torch160.lua是逐SHA保留的冻结依赖。Stage已有一致文件不重写。不要把完整Scene、QA/HUD或本fixture迁到Main，也不要混入299两轮输入验收。

照明保持现有slice_lighting唯一owner；使用正式同源dusk作者配置和ApplyLightingProfile.py --preserve-camera。不要通过GI event直接改手电或B2实灯强度。可仅观察当前已为dusk的隔离工程。若另做afternoon对照，由Root按原工具完整切时段并还原自己所写SHA；309不创建昼夜/供电/断电状态。

Root安装后沿用其冻结原生runner、既有Gameplay启动owner和唯一Editor PID。FORESTENGINE_AUTOPEN_PROJECT须使用现有入口拼写；Observer的FORESTENGINE_AUTOPLAY_CAMERA_POSE六数在scene_delta.json，Preview可用相同EDITOR_PREVIEW_CAMERA_POSE。这个后置Observer仅改渲染眼位，Pistol的真实C/F仍来自CameraFollow/arbiter。不得以Observer画面中心当AimTarget。

等待`[B2Torch309] event=READY_GAMEPLAY`后抓第一张；等待OBSERVATION_COMPLETE和随后HELD再抓稳定张，两个日志均需真实Aiming/action句柄、当前Spot强度/Renderer和角色位置稳定。48秒为失败边界，Root在完成后Stop，不等超时。当load dt>.1，initial_off只清QA观察稳定时间，不累计这段加载间隔；不截引擎或角色dt。READY/OBSERVATION_COMPLETE只表示观察状态就绪，不代表玻璃透光、光斑/文字画面验收。update不是accepted-frame。

HELD日志提供实际resolved C/F、按当前100m生产规则推导T（显式非参数读回）、真实lens/Spot轴/可见灯筒轴、枪可见−X轴、Mesh/Spot误差、ROI垂距/角度和实际p/g/aim/I/Renderer。OFF灯模型隐藏/权重归零时轴自然不同，只看暗对照。ON应核灯筒与Spot同轴、真实轴指向T、光到ROI，无新扭曲，保留actualLens/Axis/脚/ground截图。读取ROI角度不能替代纸面/衣服受光与GI、玻璃反射/污渍、阴影和文字辨识。

CPU静态事实：当前B2局部35个enabled static Physics mesh、53004三角；普通/加宽胶囊无重叠，90个SDK移动步未横向挤移，有可走地面，.15m镜臂球扫掠无遮挡；Observer .1m近裁五射线无不透明物体。衣领目标来自真实Pile三角，估计灯路在[3.13656,1.28617,−.095]穿玻璃后首个不透明目标为Pile；玻璃现有pbr_transmission=.994且Renderer castShadows=false。回执目标为[4.6789999,.32143099,−1.36632496]真实纸面，估计灯路在工作台下方到达。新角度实际蒙皮未离线求值，lamp位置只用原生水平姿态偏移估计，必须以本轮HELD实际lens/axis复核，不能说预先已照亮。

CPU数学保留100m视差：outside真实Lua稳态C≈[4.238636,1.974550,3.519887]，F≈[−.0885004,−.1748123,−.9806163]，T≈[−4.611402,−15.506682,−94.541744]；receipt C≈[3.830512,2.621320,−6.125027]，F≈[.0165195,−.4505499,.8925984]，T≈[5.482462,−42.433668,83.134813]。目标离估计灯头约2.53/2.46m，相机到近目标方向和F仍差约8.03/8.23°。这是有意用既有CameraFollow镜头起点调向的观察，不是近距hit取点、AutoAim或消除100m视差。生产producer与27/289均不改。

复查CPU（显式现有工具，不下载、不占GPU）：

```powershell
<现有lua.exe> <本目录>/contract309.lua <本目录> <正式项目> <新的证据输出目录>
python <本目录>/explore309.py --project <正式项目> --output <新的工作目录>
python <本目录>/plan309.py --project <正式项目> --work <该工作目录>
python <本目录>/build_cpu309.py --build-root <新的.scratch/build目录> --physx-root <本机现有PhysX目录>
<新build目录>/Release/B2Clearance309.exe <工作目录>/physics.bin <工作目录>/candidates.txt
```

13项CPU合同覆盖独立类、ON/OFF输入实际消费、未满Grip、busy让位、失效owner、Stop/re-enable、foreign owner、双owner拒绝、9.719s长加载、无移动/Context/射击输入、两个真实camera_follow数学；另两项实际Pistol:on_update校核T生产。角色/GAF真实执行只在Root原生，CPU端口不假装原生通过。初次新增camera_math用例把只读query_actions也误列为写命令，已纠正为只读空结果端口，原失败输出保留。

编译归属更正（2026-12-04）：ForestSourceGroups.cmake扫描Source/Tests下全部.cpp，且只接受主Manifest所列引擎/合同target归属；本独立SDK程序自带main，不应并入运行库或统一合同。原309把独立.cpp留在Source/Tests/Fixtures会阻断全引擎configure，属于fixture归属错误。现改为明确作者模板CPU/clearance309.cpp.in，由本目录build_cpu309.py调用独立CMake：configure_file(COPYONLY)在新.scratch build/generated/clearance309.cpp物化，独立B2Clearance309目标负责该生成编译单元。CMake拒绝向ForestEngine Source树生成文件，脚本拒绝现有build目录。不是删除ownership检查或隐藏未使用源码；实际生成SHA必须等于模板SHA，且执行相同SDK协议。旧源/manifest/SHA与SDK结果保留在.scratch/B2Torch309，Runtime、Scene候选、27/289均不变。本更正不修改引擎实现或主Manifest。

几何审计方向更正（2026-12-04）：Root317已报告outside OFF/ON原生通过；receipt尚未执行，本修正不新增画面通过声明。实际发布HandTorch.glb的Body为Z0..+.172、Lens为Z0..+.00148，单node无附加变换，前表面法线指向−Z。旧309 visualAxis=origin→+.172读到尾端方向，因此meshSpotDeg约180°是审计标签反向，不能据此判模型/Socket/灯筒倒置。现只改为tail→lens（va−vb）并标visualAxisBasis=tailToLensMinusZ，span定义不变；生产模型、Socket、动画、控制器和Scene字段输入均不改。旧Runtime e1399ec3及窗外原始证据保留，新方向可用glb_axis_contract309.py按−oldVisualAxis离线重算，不要求重跑已通过窗外轮。新13项Lua合同实际调用309审计并核coaxis零；glb_axis_contract309.py实际解码发布GLB的POSITION/NORMAL/节点数据验证该−Z定义，独立于标签意图。新工具命令：`python <本目录>/glb_axis_contract309.py --project <正式项目> --output <新JSON> --old-log <旧outside_off/stdout.log> --old-log <旧outside_on/stdout.log>`。prepare309.py原本即读取当前fixture源码SHA；无需改Scene字段，新的Ready只更新新Runtime SHA，旧四份Ready保留。
