# P5 帧调度、渲染提取与提交

基线为 P4 的 `ca44e30`。保留 `Renderer::drawFrame()` 和固定帧截图入口。

## 边界与生命周期

- [FrameCoordinator](../include/vulkcore/Runtime/FrameCoordinator.hpp) 接收后端和帧数据源。帧前命令完成后获取图像，获取过期或挂起时跳过模拟。加载时只构建进度 UI。普通帧依次构建界面、计算时间、模拟、提取、提交。
- [RendererFrameAdapter](../src/Renderer/RendererFrameAdapter.cpp) 把现有会话、输入和模拟接到协议。普通帧模拟最多推进 0.1 秒，过渡使用独立时间。固定截图按最多 1/30 秒分步，最后执行一次蒙皮。拾取、轮廓、道路笔刷和绘制共用本帧相机。
- [RenderExtract](../src/Render/RenderExtract.cpp) 只需要 CPU 数据和 GLM。按原有遍历顺序生成不透明、透明和投影队列。相机剔除前收集投影物体，保留视野外的遮挡。森林、摆放模型按距离或指定 LOD 选索引。预览独立计算相机并展开选中子树。
- [RenderPacket](../include/vulkcore/Render/RenderPacket.hpp) 使用只读视图。调用方为每帧准备空的 FrameStorage，模拟阶段写入场景与预览的顶点更新区间，提取阶段写入绘制数组。材质、粒子、残影、草地实例、道路索引和预览网格借用源数据，提取后至提交结束期间不得修改。静态索引和材质槽必须对应已驻留的后端资源。提交或异常返回前清空借用记录，禁止跨线程排队。
- [RendererFrame](../src/Renderer/RendererFrame.cpp) 上传当前帧槽的数据，按版本刷新草地和道路，录制成功后重置栅栏并提交。截图等待相应栅栏。已获取图像后出现异常会终止这次渲染器实例的帧循环，避免复用未完成的同步对象。
- [WindowBindings](../src/Platform/WindowBindings.cpp) 由桌面编辑器、截图入口、独立 Viewer 和 OHOS 工作线程按作用域持有。窗口和渲染器必须比绑定活得更久。OHOS 只在首次呈现成功或次优时更新首帧通知。

当前生产路径由 Renderer 同时提供后端和帧数据源适配。实时特效专用的 uniform、飘带、阴影资源和 ImGui 绘制仍由现有实现管理。P6 再拆 Vulkan 后端。

## 验证

Windows Debug 和 Release 各通过 13 项 CTest。[FrameProtocol](../tests/FrameProtocol.cpp) 不创建窗口或 Vulkan 设备，覆盖帧顺序、提前返回、失败清理、固定步长、剔除、材质、粒子、预览和借用区间。[EditorRuntimeSmoke](../tests/EditorRuntimeSmoke.cpp) 用真实 Vulkan 窗口验证资源预览开关、Viewer 拖放、场景编辑、重开与截图。另用合成世界复用 Viewer 已驻留的几何和材质，单独提交一个三角形及顶点更新。

在同一台机器以 1280 × 720、进度 0.5、时间 1 秒对比 P4。两份小场景及红色粒子用例的 PNG 哈希完全一致。最终 game 改变 17 个像素，最大通道差 22，原脚本上限分别为 64 和 32。动态顶点更新 1 段，地形绘制 17/36 块，草地计算剔除后保留 108427/720345 个实例。SBFRES 资源预览提交 5 个绘制项。无编辑器播放器重开、导出工程源码校验和桌面 rawfile 回读覆盖三个场景。未执行 OHOS 原生编译或真机呈现。

## 复跑

使用新的输出目录。固定帧对比需要同一台机器生成的 P4 基线，首次采集可以省略两个参考参数。粒子脚本在输出目录生成测试场景。

```powershell
cmake --preset windows
foreach ($config in 'windows-debug','windows-release') {
    cmake --build --preset $config --parallel 5
    ctest --preset $config --output-on-failure
}
cmake --build --preset windows-release --target vulkcore_editor_runtime_smoke vulkcore_player_smoke vulkcore_scene_runtime_smoke
$bin = 'build/windows/Release'
$out = 'build/regression/p5/recheck'
./scripts/renderer-regression.ps1 -OutputDirectory "$out/frames" -ReferenceDirectory build/regression/p5/before
./scripts/frame-packet-regression.ps1 -FrameDirectory "$out/frames" -OutputDirectory "$out/particles" -ReferenceImage build/regression/p5/particles-before.png
& "$bin/vulkcore_editor_runtime_smoke.exe" "$out/editor" assets/terrain assets/models/local/local_sbfres/Obj_TreeBroadleaf_A.sbfres
foreach ($name in 'solid_to_wireframe','yasuo_high_noon_q3','game') {
    & "$bin/vulkcore_player_smoke.exe" "scenes/$name.scene" "$out/player/$name"
    if ($LASTEXITCODE) { throw "Player regression failed for $name" }
}
./scripts/scene-regression.ps1 -OutputDirectory "$out/roundtrip"
```
