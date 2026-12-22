# Cloth 正式数值参考

这些参考输入与报告从实施目录归入引擎工具。它们是可复用验证数据，不依赖已删除的测试项目，也不是运行时资源或未发布的拟合候选。

| 文件 | 用途 |
|---|---|
| cloth-rectangle-reference.json | 120 个矩形灯/材质参考，四路 MIS 收敛检查 |
| cloth-rectangle-stress-reference.json | 60 个近距、大面积、倾斜压力案例 |
| cloth-rectangle-random-reference.json | 240 个固定随机种子的连续参数/灯几何案例 |
| cloth-white-furnace.json | CPU 20,736 组反射与透射能量摘要 |

`ClothLightingReference.py --report-dir <输出目录>` 生成基础参考；增加 `--stress` 或 `--random-cases 240` 生成另外两组。`ValidateClothBSDF.py --report-dir <输出目录>` 生成白炉摘要。输出目录必须由调用者明确指定，结束后删除本次临时数组和导出，仅正式更新参考时才覆盖本目录。

使用官方构建后的 `ForestContractTests --cloth-lighting-gpu <本目录/cloth-rectangle-reference.json> <报告路径>` 对生产 Shader 做数值 GPU 读回。该合同自动读取同目录的 stress/random 参考；另含纤维帧和 GPU 白炉组合。输出报告的通过范围见字段，不能替代真实场景视觉和性能。

生产资源的 owner 是 `VansClothLightingLUT` 与 `GenerateClothLightingLUT.py`；能量表由 `GenerateClothEnergyLUT.py` 生成。不存在每案例 LTC 运行时分支；正式参数网格生成仍使用 `GenerateClothLTCCandidate.py` 的采样/拟合工具。
