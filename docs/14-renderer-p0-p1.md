# Renderer 重构 P0 与 P1 验证记录

对应[实施方案](13-renderer-refactoring.md)。基线为 `9f7659b`，验证环境为 Windows x64、VS 2022、Vulkan SDK 1.4.363.1、GeForce RTX 4060 Ti、驱动 591.74。所有截图与原始日志保存在本地忽略的 `build/regression/`，不作为跨设备通用参考图。

## P1 边界

- [Vertex](../include/vulkcore/Geometry/Vertex.hpp) 与 [ParticleVertex](../include/vulkcore/Geometry/ParticleVertex.hpp) 仅定义 CPU 数据。旧的 `Renderer/Vertex.hpp` 曾转发到新路径，P7 已移除此兼容头。外部调用原有静态描述函数的代码需要改用 [Vulkan/VertexLayout.hpp](../include/vulkcore/Renderer/Vulkan/VertexLayout.hpp) 中的常量。
- 7 个网格输入的偏移依次为 0、12、24、32、48、64、80 字节，步长 96。3 个粒子输入的偏移为 0、12、20 字节，步长 36。[布局检查](../tests/VertexLayoutSmoke.cpp) 同时锁定原来的格式、位置、绑定和输入频率。草地实例仍走独立布局。
- [WindowInput.hpp](../include/vulkcore/Platform/WindowInput.hpp) 隔离玩家所需的输入声明。CMake 中的 `vulkcore_cpu_headers` 分别编译 7 个独立翻译单元，若包含 Vulkan 或 ImGui 则报错。粒子和地形测试已去掉 Vulkan 链接。整个项目配置仍需 Vulkan SDK。

## P0 复跑

在 Windows 仓库根目录使用 PowerShell 7。先在已知可用的版本生成参考，再构建候选版本，使用不同输出目录，保持设备、驱动、设置、场景与资源一致。

```powershell
cmake --preset windows
cmake --build --preset windows-debug --parallel 6
ctest --preset windows-debug
cmake --build --preset windows-release --parallel 6
ctest --preset windows-release
cmake --build --preset windows-release --target vulkcore_renderer_baseline
./scripts/renderer-regression.ps1 -OutputDirectory build/regression/known-good -Benchmark

# 切换到候选版本并重新执行上面的构建和 CTest 命令后运行
./scripts/renderer-regression.ps1 -OutputDirectory build/regression/candidate -ReferenceDirectory build/regression/known-good -Benchmark
# 仅比较上一次采集的文件
./scripts/renderer-regression.ps1 -OutputDirectory build/regression/candidate -ReferenceDirectory build/regression/known-good -CompareOnly
```

[回归脚本](../scripts/renderer-regression.ps1) 需要可以创建 Vulkan Surface 的桌面。省略 `-Benchmark` 只采集截图和状态。每个场景保留 PNG、标准输出、错误流和排序后的状态摘要。检查加载告警时查看 .err 文件。性能测试单独生成 .perf 和 .perf.err。

### 固定帧与时间

取进度 0.5、时间 1 秒、1280 × 720。原先即使指定时间，加载耗时也会影响玩家相机和部分 shader。两次原始地形采集中草地存活实例数相差 4，图像有 548365 个 RGB 像素不同。现在仅固定帧捕获将模拟首步限制为指定时间与 1/60 秒的较小值，UBO 的 time.x 与 time.w 同用指定时间。原有节点动画分步和普通交互帧时钟保持不变。

为单独评估顶点变更，对照版本使用 P1 前的运行库、原始头文件及相同的截图时钟和诊断代码。三个场景的状态摘要完全相同。

| 场景 | 绘制路径 | 节点 / 材质 | 图像比对 |
|---|---|---|---|
| solid_to_wireframe | HDR | 41 / 14 | PNG SHA-256 一致 |
| yasuo_high_noon_q3 | HDR | 2 / 1 | PNG SHA-256 一致 |
| game | HDR 加不透明快照 | 340 / 116 | 20 / 921600 像素不同，最大通道差 13 / 255 |

game 的巡逻节点 1 移动 0.8 米，矩阵输出一致，地形入队 17/36，草地存活 108427/720345。对照版本自身重复运行有 25 个像素变化，最大通道差 20。候选版本自身有 23 个，最大差 22。因此只给 game 允许最多 64 个变化像素且最大通道差不超过 32。其余两张图要求文件哈希相同，所有状态摘要均要求一致。阈值仅适用于此次环境，其他设备需要先重复采样确认。

### 功能覆盖

原版 Debug、Release 各通过 8 项 CTest。P1 后各通过 9 项，涵盖布局、移动、触控、Surface、摆放、导出、物理、粒子、地形。Debug 三场景实际加载了 Khronos 验证层。过渡场景用同一验证层复查两版 Release，均有相同的未使用顶点属性性能提示。未观察到新增验证错误。

另用临时隐藏窗口测试异步打开过渡场景、查看器载入 Obj_TreeApple_A 模型与纹理，并将窗口从 960 × 540 调整到 800 × 600。两条路径各有一次重建跳帧，恢复后截图分别得到 41 个节点与 14 个材质、33 个节点与 20 个材质。此项未纳入 CTest。未覆盖人工交互全流程、macOS 和鸿蒙真机。

### Release 性能

[采样程序](../tests/RendererBaseline.cpp) 用隐藏窗口连续运行，每轮预热 120 帧，再测 600 帧，取三轮 p95 中位数。时间包含 drawFrame 内的等待和呈现，未分离 CPU、GPU 时间。峰值为进程工作集，未测显存峰值。

第一次测试与其他构建、绘制验证有重叠，game 的 p95 从 68.19 ms 变为 87.63 ms，超过 5% 复查线。随后用相同测试对象分别链接保存的 P0 运行库和 P1 运行库，不并发运行其他回归任务，按场景串行重测。记录位于 `build/regression/isolated/`。

| 场景 | P0 p95（ms） | P1 p95（ms） | P0 峰值（MiB） | P1 峰值（MiB） |
|---|---:|---:|---:|---:|
| solid_to_wireframe | 3.381 | 2.792 | 261.4 | 226.8 |
| yasuo_high_noon_q3 | 0.724 | 0.716 | 119.7 | 90.3 |
| game | 87.390 | 85.878 | 2613.2 | 2576.7 |

串行复测未发现超过门槛的回退。预热、资产缓存、驱动状态和系统负载会影响结果，不能据此认定拆分顶点头文件带来性能收益。
