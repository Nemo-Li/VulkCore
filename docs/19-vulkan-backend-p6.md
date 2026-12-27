# P6 Vulkan 后端拆分与回归

对照版本为 P5 的 `acc2344`。继续使用 C++20 和 Vulkan，三个宿主保留原有 `Renderer::drawFrame()` 接口。

## 代码边界

`vulkcore_render_vk` 是 [CMake 对象库](../CMakeLists.txt)，由桌面运行时、无编辑器播放器和 OHOS 共用。它编译设备、交换链、缓冲区、纹理、HDR 和 [Vulkan 后端实现](../src/Renderer/Vulkan/)。构建只需要渲染数据、Vulkan、GLM 和 stb 头。最终宿主提供窗口适配、文件读取、图片编解码和 ImGui 覆盖层。旧的 RendererImplementation.hpp 已删除。

| 模块 | 责任 |
|---|---|
| [VulkanRenderer](../include/vulkcore/Renderer/Vulkan/VulkanRenderer.hpp) | 管理设备相关对象和后端生命周期，接收帧包、选项及宿主回调 |
| [FrameScheduler](../src/Renderer/Vulkan/FrameScheduler.cpp) | 等待帧槽、获取图像、提交、呈现、按需等待截图 |
| [TargetSet](../src/Renderer/Vulkan/TargetSet.cpp) | 管理场景颜色、深度、阴影图集和 HDR 目标 |
| [MeshUploader](../src/Renderer/Vulkan/MeshUploader.cpp) 与 [MaterialBindings](../src/Renderer/Vulkan/MaterialBindings.cpp) | 发布网格、更新动态顶点、草地和道路，写入视图和阴影常量，更新材质与粒子描述符 |
| [FramePlan](../include/vulkcore/Render/FramePlan.hpp) 与 [DrawPasses](../src/Renderer/Vulkan/DrawPasses.cpp) | 决定加载、直接 SDR、离屏 SDR 和 HDR 路径，保留不透明快照及透明物体的顺序 |
| [GrassCull](../src/Renderer/Vulkan/GrassCull.cpp) 与 [AuxiliaryPasses](../src/Renderer/Vulkan/AuxiliaryPasses.cpp) | 草地上传及计算屏障、加载画面、级联阴影、预览绘制 |
| [实时特效](../src/Renderer/Vulkan/EffectPasses.cpp)、[预览上传](../src/Renderer/Vulkan/PreviewResources.cpp)、[截图](../src/Renderer/Vulkan/Readback.cpp) | 特效及飘带上传、HDR 合成前后绘制、预览缓冲和纹理、截图回读 |
| [ShaderReload](../src/Renderer/Vulkan/ShaderReload.cpp) | 构建候选模块及管线，构建或发布失败时撤销候选模块。源码编译和编辑状态仍在桌面编辑器 |

宿主继续计算视图和阴影视锥、更新特效时间、提供场景顺序及注册预览 UI 纹理。后端没有包含场景读写、Session、Editor、玩家、物理或 ImGui 头。现阶段宿主仍直接访问部分后端资源组，尤其是加载时的纹理创建和编辑器预览。

## 同步与失败行为

1. 帧槽索引选择命令缓冲、图像可用信号量、栅栏和动态缓冲。交换链图像索引选择呈现信号量。录制成功后才重置栅栏。过期获取跳过模拟，OHOS 零尺寸挂起。
2. [SubmissionTracker](../include/vulkcore/Renderer/Vulkan/SubmissionTracker.hpp) 跟踪单图形队列中已经提交和栅栏已确认的序号。每个帧槽都有独立顶点缓冲。所有槽及索引候选上传成功后才一起发布，尚有提交引用的旧网格推迟到相应栅栏完成后释放。
3. 交换链重建仍等待设备空闲。依次注销预览、失效特效管线、释放离屏及 HDR 目标、重建交换链和逐图像信号量，再恢复目标、可用描述符与 UI 图像计数。呈现资源独立于图形提交序号回收。
4. 按方案第 5、6 节第一轮策略保留清场等待。场景准备失败保留旧场景。进入应用阶段后失败仍沿用清场恢复。网格分阶段发布和延迟回收已接入，整套世界、材质、纹理及描述符的原子切换和统一延迟回收仍为后续独立工作。

## 实测

- Windows Debug、Release 各通过 13 项 CTest。帧协议测试遍历 128 种计划组合，覆盖错误图像、重复提交、图像数量缩小、帧槽完成顺序和回收序号。
- P5 和 P6 同机固定截图使用 1280×720、进度 0.5、时间 1 秒。solid_to_wireframe、yasuo_high_noon_q3 和粒子测试 PNG 哈希一致。game 最终对比为 17 个像素变化，最大通道差 22，原脚本上限为 64 和 32。动态顶点更新 1 段，地形 17/36 块，草地保留 108427/720345 个实例。
- 实际窗口缩至 960×540 再恢复 1280×720。测试检查了缺失文件失败、原场景保留、重新加载和加载时重建。特效场景重建后仍报告阴影启用、1 个特效实例。SBFRES 预览重建后有 5 个绘制项。6 张 PNG 尺寸正确。Debug 重建路径验证层报告 0 个错误，存在未消费的顶点属性和着色器输出警告。
- 三份场景通过保存重开、无编辑器播放器、OHOS 源码导出和桌面 rawfile 回读。未进行 OHOS 原生编译或真机测试。未注入显存耗尽和设备丢失。

## 复跑

在仓库根目录使用 PowerShell，输出目录应为新路径。对比基线由 P5 可执行程序使用同一套渲染和粒子脚本生成。

```powershell
cmake --preset windows
foreach ($config in 'windows-debug','windows-release') {
    cmake --build --preset $config --parallel 5
    ctest --preset $config --output-on-failure
}
cmake --build --preset windows-release --target vulkcore_editor_runtime_smoke vulkcore_scene_runtime_smoke vulkcore_player_smoke
cmake --build --preset windows-debug --target vulkcore_editor_runtime_smoke
$out = 'build/regression/p6/recheck'
./scripts/renderer-regression.ps1 -OutputDirectory "$out/frames" -ReferenceDirectory build/regression/p6/before
./scripts/frame-packet-regression.ps1 -FrameDirectory "$out/frames" -OutputDirectory "$out/particles" -ReferenceImage build/regression/p6/particles-before/particles.png
./scripts/vulkan-regression.ps1 -OutputDirectory "$out/backend"
./build/windows/Debug/vulkcore_editor_runtime_smoke.exe "$out/debug-resize" assets/terrain --resize-only
foreach ($name in 'solid_to_wireframe','yasuo_high_noon_q3','game') {
    ./build/windows/Release/vulkcore_player_smoke.exe "scenes/$name.scene" "$out/player/$name"
    if ($LASTEXITCODE) { throw "Player regression failed for $name" }
}
./scripts/scene-regression.ps1 -OutputDirectory "$out/roundtrip"
```
