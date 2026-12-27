# P3 场景模拟与蒙皮回归

本阶段以 `83f7f44` 为对照，在 Windows x64 上验证。新增静态库 `vulkcore_simulation`，由桌面与鸿蒙共用的运行目标链接。运行回放无需创建窗口或 Vulkan 设备。项目配置仍需 Vulkan SDK 和 PhysX。

## 调用与状态

- [SceneDocument](../include/vulkcore/Scene/SceneDocument.hpp) 持有巡逻开关、路径、速度、等待时长、朝向和片段名。[SimulationWorld](../include/vulkcore/Simulation/SimulationWorld.hpp) 持有距离、折返、行走状态和计时。清场重置运行世界，删除节点时同步清理两处记录。
- [TransformSystem](../src/Simulation/TransformSystem.cpp) 按主树再附加根、父节点再子节点的顺序更新。依次合成玩家变换、选中节点移动、手动变换或预览覆盖、巡逻、重力和自转。可见性继承父节点并考虑删除标记。只有成功的编辑移动会返回脏标记。巡逻只改变世界矩阵。重力沿用 P2 行为，将动态碰撞体位移同步回节点局部平移。
- [AnimationSystem](../src/Simulation/AnimationSystem.cpp) 处理玩家步态与片段匹配、预览与行为覆盖、关键帧采样及 CPU 蒙皮。播放覆盖使用副本。更新结果是网格内按顶点计数的起点和长度。恢复绑定姿势时沿用原有的多帧上传计数。
- [RendererSceneGraph](../src/Renderer/RendererSceneGraph.cpp) 提供时间、地形查询、物理世界和编辑输入，按返回区间上传当前帧缓冲。资源预览复用相同的蒙皮函数。玩家控制器、物理步进调度、编辑器和 GPU 资源仍由原有运行入口管理。

## 验证范围

[SimulationReplay](../tests/SimulationReplay.cpp) 每步检查巡逻前后的序列化文本相同。覆盖路径折返、等待、地形阻挡、编辑和隐藏重置，父子变换顺序、失效选择、玩家和预览矩阵，以及真实 PhysX 平面上的下落、落地、巡逻接管及隐藏移除。动画测试覆盖玩家片段优先级、走停切换、片段回退、预览循环、反向限位、单骨与混合权重、法线、绑定姿势恢复和越界区间。

本次另用临时采样版本逐步回放 `game.scene` 的首秒。两版均在每个 1/30 秒变换步后额外执行蒙皮，并保留截图路径的末次求值。按顺序比较 10,200 条节点矩阵和可见性、62 条片段和时间、31 条上传区间和顶点位置及法线校验值，10,293 条一致。临时采样已移除。正式程序保留原截图求值频率。

| 正式 Release 场景 | 节点 / 材质 | 与 P2 的 1280 × 720 截图对照 |
|---|---|---|
| solid_to_wireframe | 41 / 14 | 一致 |
| yasuo_high_noon_q3 | 2 / 1 | 一致 |
| game | 340 / 116 | 34 个像素变化，最大通道差 22，既有上限分别为 64 和 32 |

三个场景均无加载警告，另存、重开、鸿蒙工程导出、模拟源码核对、资源清单检查和桌面端从 rawfile 加载通过。未编译 HAP 或在鸿蒙设备上运行。

## 在仓库根目录复跑

```powershell
cmake --preset windows
cmake --build --preset windows-debug --parallel 6
ctest --preset windows-debug --output-on-failure
cmake --build --preset windows-release --parallel 6
ctest --preset windows-release --output-on-failure
cmake --build --preset windows-release --target vulkcore_scene_runtime_smoke
./scripts/scene-regression.ps1 -OutputDirectory build/regression/p3/recheck-scenes
./scripts/renderer-regression.ps1 -OutputDirectory build/regression/p3/recheck-frames -ReferenceDirectory build/regression/p3/before
```

最后两项需要可用的 Vulkan 桌面和本地模型。每次指定新的输出目录。对照目录由 P2 版本在同一设备上运行 renderer-regression.ps1 生成，首次生成时省略 ReferenceDirectory。只运行无窗口回放可用 `ctest --preset windows-release -R vulkcore_simulation_replay --output-on-failure`。
