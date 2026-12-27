# P7 模块边界、CI 与性能记录

本次对照版本为 P6 `aa9d962`。运行环境为 Windows x64、VS 2022、RTX 4060 Ti、Vulkan SDK 1.4.363.1。详见[当前依赖图](13-renderer-refactoring.md#2-p7-实际模块与构建依赖)。

## 改动与边界

- [SceneSource](../src/Scene/SceneReader.cpp) 对每行读取一次关键字，直接解析资源或设置。存在标志区分“缺失”和“显式零值”，模型组装后再补相机、光照与后处理默认值。重复设置保留最后有效值，未知记录保留原文。损坏的设置仍触发整组回退。保存时独立校验临时文件，导出仍保留路径改写和包内资源检查。
- [SceneSession](../include/vulkcore/Session/SceneSession.hpp) 持有文档、模拟、道路和摆放数据。宿主移除了四个引用成员与空场景初始化转发。会话与运行时宿主仍有友元关系，导入和 GPU 组装仍需要直接写入。桌面命令直接进入 [DesktopEditor](../include/vulkcore/Editor/DesktopEditor.hpp)。新增普通面板在 [GameEditor.cpp](../src/Editor/GameEditor.cpp) 的 `drawGameEditor` 组装，独立源文件加入 `vulkcore_editor`。桌面宿主仍包含桌面编辑器定义，修改公共头可能触发宿主重编。
- `vulkcore_scene_data` 拆出文档和道路数据，模拟层不再链接序列化库。模拟回放测试自行声明存盘依赖。CPU 粒子归入模拟目标。地形、SBFRES、文件与截图代码由公共库复用。玩家尺寸和技能配置进入 [PlayerSettings](../include/vulkcore/Gameplay/PlayerSettings.hpp)，渲染包不再通过草地头引入玩家控制器。原顶点兼容头已删除，请直接包含 [Geometry/Vertex.hpp](../include/vulkcore/Geometry/Vertex.hpp)。
- GLFW 的 ImGui 桥单独编译。材质默认纹理由 Vulkan 后端保证。[独立样例](../src/Tools/RenderSample.cpp) 仅使用渲染库、地形与工具库和 GLFW 窗口，实际上传矩形，执行提取、绘制、提交和截图。样例不链接 Session、ImGui、Editor 或物理库。地形库提供草地 LOD 参数。

## 自动检查

[Windows 工作流](../.github/workflows/ci.yml) 在推送、拉取请求和手动触发时分开构建 Debug 与 Release，检出 LFS 资源，按 [LunarG 下载接口](https://vulkan.lunarg.com/content/view/latest-sdk-version-api) 安装 Vulkan SDK，编译全部公共头及回归入口，执行 CTest、依赖检查和增量重编检查。带窗口、GPU 和本地模型的回归在具备条件的机器上另跑。

[依赖检查](../scripts/check-boundaries.mjs) 从 VS 工程获取目标引用、链接输入和源文件清单，逐源文件读取 MSVC 的 CL.read 日志，缺失编译记录也会失败。当前覆盖 18 个目标，50 个公共头各自生成只包含自身的翻译单元，其中 38 个 CPU 头、12 个平台及桌面头。OhosWindow 单独启用 OHOS 类型宏。检查只覆盖当前 Windows 编译分支。规则允许播放器使用共享 EditorSession，不允许引入桌面编辑器。新增库时将目标和允许的依赖加入脚本。

[增量检查](../scripts/check-incremental.ps1) 分别临时更新巡逻实现和面板实现的文件时间并构建主程序，比较项目对象文件和可执行文件的时间，最后恢复源文件时间。请在同一构建目录空闲时运行。

## 本地复跑

从仓库根目录运行。需要 Windows、VS 2022、CMake、Node.js 22 或更新版本、Vulkan SDK 和 Git LFS 资源。带窗口测试另需支持回读的桌面 Vulkan 设备及本地模型目录 `assets/models/local`。

```powershell
cmake --preset windows
foreach ($mode in 'debug','release') {
    cmake --build --preset windows-$mode --parallel 4
    cmake --build --preset windows-$mode --parallel 4 --target vulkcore_editor_runtime_smoke vulkcore_scene_runtime_smoke vulkcore_renderer_baseline vulkcore_player_smoke
    ctest --preset windows-$mode --output-on-failure --no-tests=error
    node scripts/check-boundaries.mjs $mode
    ./scripts/check-incremental.ps1 -Configuration $mode
}
./scripts/engine-regression.ps1 -OutputDirectory build/regression/control -Benchmark
./scripts/engine-regression.ps1 -OutputDirectory build/regression/recheck -ReferenceDirectory build/regression/control -Benchmark
./scripts/renderer-regression.ps1 -OutputDirectory build/regression/profile -Stages
```

[完整回归入口](../scripts/engine-regression.ps1) 要求新目录。参考目录应来自待比较版本，包含 `frames` 和 `particles`。同一版本连续运行可判断截图波动。需要验证层时，另用 Debug 的 `vulkcore_editor_runtime_smoke.exe <输出目录> assets/terrain --resize-only`，再用 `vulkcore_renderer_baseline.exe scenes/yasuo_high_noon_q3.scene --stages` 检查时间戳查询。

## 结果与范围

| 项目 | 本机结果 |
|---|---|
| Debug 和 Release | 两组 CTest 各 13/13。覆盖序列化、巡逻、变换、重力、骨骼、蒙皮、粒子、地形、物理、会话命令、输入与帧协议等。新增用例验证缺失字段、显式零值、重复设置、原样保留未知记录和跨行截断 |
| 构建边界 | 两组检查都通过。巡逻变动仅重编 TransformSystem.obj，面板变动仅重编 GameEditor.obj，主程序均重链接。内存注入模拟层包含 Vulkan、后端包含 DesktopEditor、样例链接 Session 三种错误，检查器均拒绝 |
| 独立渲染 | 真实窗口表面渲染 640 × 360 青色矩形并读回，检查矩形与背景的像素差 |
| 编辑器和 Vulkan | 交换链重建、失败与重试、阴影、实时效果、资源预览、Viewer 拖放、编辑、删除、保存失败、道路与摆放通过 |
| 资源和场景 | 三个场景保存再开、无桌面编辑器播放器、鸿蒙导出和包内路径校验通过。Windows 从 rawfile 重新打开后场景摘要一致，三个场景分别检查 3、1、13 个资源引用，源场景及摆放文件哈希不变 |
| Debug 验证层 | 缩放与恢复、特效截图、开启分段计时的特效回放均为 0 条错误。各次日志仍有 10 条警告输出，包含未消费顶点属性及重复消息限流提示 |
| 尚未覆盖 | GitHub 托管运行器上的实际执行、macOS 构建、鸿蒙原生编译与设备上的触控和 Surface 生命周期。包内回读只验证 Windows 运行时 |

## 性能与图像

Release，隐藏窗口 1280 × 720，同一份资源和着色器。每轮预热 120 帧，采样 600 帧，重复 3 轮，取每轮第 570 个有序样本再取中位数。整帧时间包含等待与呈现。加载时间是单次构造耗时，峰值是整个进程的工作集，包含启动，不能等同显存或稳定帧的内存。加载受磁盘缓存影响。

整帧对照关闭分段探针。表中耗时单位为 ms，工作集单位为 MiB。

| 场景 | P6 → P7 加载 | P6 → P7 整帧 p95 | 变化 | P6 → P7 峰值工作集 |
|---|---:|---:|---:|---:|
| solid_to_wireframe | 659.1 → 648.4 | 2.3334 → 3.4996 | +50.0% | 227.02 → 227.19 |
| yasuo_high_noon_q3 | 207.3 → 209.0 | 0.7774 → 0.7771 | −0.04% | 90.83 → 90.46 |
| game | 28269.7 → 24670.5 | 90.0035 → 93.2498 | +3.61% | 2579.54 → 2579.11 |

单独开启 `-Stages` 的 P7 结果如下。各列独立取 p95，不能相加。P6 没有同口径的分段计时，以下只作为以后比较的起点。

| 场景 | 模拟 ms | 提取 ms | Buffer 上传量 | 命令录制 ms | GPU ms | 含探针整帧 ms |
|---|---:|---:|---:|---:|---:|---:|
| solid_to_wireframe | 0.0131 | 0.0153 | 7,808 B | 0.1824 | 2.0033 | 2.7210 |
| yasuo_high_noon_q3 | 0.0027 | 0.0063 | 20,288 B | 0.0445 | 0.1296 | 0.7389 |
| game | 21.8508 | 0.3791 | 约 26.36 MiB | 2.0273 | 56.1593 | 86.3434 |

[FrameCoordinator](../include/vulkcore/Runtime/FrameCoordinator.hpp) 计量模拟和提取。上传量为渲染线程当帧经 `Buffer::upload` 写入的字节数，不含驱动内部复制和其他线程。录制只计 `recordCommandBuffer`。GPU 时间戳覆盖场景命令，复用帧槽时在已有 fence 完成后取数，无额外等待。设备不支持时间戳时省略 GPU 行。游戏场景的 GPU 时间和动态上传量值得继续跟踪。

**汽车场景复查。** 首轮整帧对照超过 5% 复查线，停用分段探针后差异仍在。为降低不同时段的影响，单独从 `aa9d962` 提取源码，用当前 MSVC Release 编译选项和共用依赖重建 P6 对照程序。关闭分段计时，同一设备依次运行 P6、P7、P7、P6、P7、P6、P6、P7，每次仍取三轮 p95 中位数。P6 四次为 3.7381、3.8800、3.5872、3.8109 ms，P7 为 3.5717、3.6823、3.4484、3.4637 ms。四次的中位数分别为 3.7745 和 3.5177 ms。交替复测未重现首轮回退，P6 自身也偏离原基线。首轮差异的具体原因未确定，不能据此断言提速或稳定退化。

P6 对照中汽车、实时特效与固定粒子图的 SHA-256 一致，三份状态摘要也一致。game 的 GPU 草地存在微小波动，两次对照分别变化 21 和 23 个像素，最大通道差均为 22，沿用阈值为 64 个像素、单通道差 32。game 保持 340 个节点、116 个材质、17/36 地形块入队，巡逻位移为 0.8。
