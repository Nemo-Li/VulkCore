# P4 场景会话与桌面编辑器

本阶段以 P3 提交 `d35f07d` 为基线。场景和摆放文件格式沿用 P3。Windows x64 的 Debug、Release 均通过 12 项 CTest。

## 模块与命令

- [SceneSession](../include/vulkcore/Session/SceneSession.hpp) 持有文档、模拟世界、道路笔画、摆放批次和切换请求。编辑器通过只读查询、同步编辑回调和结构命令操作文档。回调中的引用仅在调用期间有效。修改版本与已保存版本不同时，打开、创建和关闭请求等待用户选择。取消保留当前修改，保存失败保留脏标记，丢弃只放行当前请求。
- [EditorSession](../include/vulkcore/Editor/EditorSession.hpp) 保存选择、部件和待删除的 NodeRef。排队删除在下一帧开始时重新校验。会话删除子树并清除关联的模型、动画、巡逻及模拟缓存，返回受影响的 ID。现有后端按 ID 释放物理对象和 GPU 资源。切换场景时清除选择、地形操作、模型导入和材质对话框。
- [BrowserModel](../src/Editor/BrowserModel.cpp) 管理目录扫描、投放区域、建目录、复制、移动和回收站操作。移动时先复制成功再移除源文件，目标重名时拒绝覆盖。回收站由平台函数注入。浏览器文件操作与场景编辑分别记录状态。
- [DesktopEditor](../include/vulkcore/Editor/DesktopEditor.hpp) 负责面板、快捷键、检查器、模型查看器、道路相机、地形交互和摆放工具。资源文件投放到目录时走文件操作，拖入场景时走模型导入。地形摆放先按相机和物理地形计算落点，再在下一帧导入并刷新批次。
- [构建配置](../CMakeLists.txt) 将桌面面板、查看器和平台文件服务放入 `vulkcore_editor`，仅桌面编辑器目标启用 `VULKCORE_DESKTOP_EDITOR`。鸿蒙与测试用独立播放器共用运行源码列表。启动、加载协程、物理步进和 GPU 生命周期仍由 Renderer 调度。桌面适配器保留对其相机、环境、材质上传及预览资源的访问。后续帧协议和 Vulkan 拆分见 [P5、P6 计划](13-renderer-refactoring.md)。

## 实测结果

[会话命令测试](../tests/SessionCommands.cpp) 无需窗口，覆盖取消关闭、放弃修改、选择与部件校验、跨场景旧引用、删除子树、受保护节点、敌人落点、画笔、移动与移除摆放实例、目录越界、重名保护及移动文件。回收站测试使用临时目录和替代回调。

[编辑器集成测试](../tests/EditorRuntimeSmoke.cpp) 在 1280 × 720 隐藏 Vulkan 窗口运行。场景使用现有地形并省略预制道路布局，以启用原有道路画笔。经资源面板接收临时 OBJ，调用场景拖放命令并核对自动选择、敌人巡逻和重力。删除后用不可写入的目标验证保存失败仍保留修改。随后写入两点道路笔画，将真实 SBFRES 模型投放到地形视口，保存并重开。确认道路与实例保留、已删除模型未恢复。独立查看器成功加载同一 SBFRES 模型。部分操作直接调用面板使用的命令，未自动化全部鼠标手势和原生对话框。

| 原有场景 | 节点 / 材质 | 与 P3 截图比较 | 桌面版与独立播放器另存的 .scene |
|---|---|---|---|
| solid_to_wireframe | 41 / 14 | 一致 | 字节一致 |
| yasuo_high_noon_q3 | 2 / 1 | 一致 | 字节一致 |
| game | 340 / 116 | 18 个像素变化，最大通道差 22，原有上限为 64 和 32 | 字节一致 |

三个场景均通过加载、保存、重开、鸿蒙工程导出、源码与资源清单核验，以及桌面端从 rawfile 回读。未在鸿蒙设备和 macOS 上运行，未构建 HAP。

## 在仓库根目录复跑

需要项目的 Vulkan、PhysX 和本地模型资源。集成测试使用新输出目录，已有目录请换名。下列命令中的 `before` 为同一设备上用 P3 运行渲染回归脚本生成的基线，首次生成时省略 ReferenceDirectory。

```powershell
cmake --preset windows
cmake --build --preset windows-debug --parallel 5
ctest --preset windows-debug --output-on-failure
cmake --build --preset windows-release --parallel 5
ctest --preset windows-release --output-on-failure
cmake --build --preset windows-release --target vulkcore_editor_runtime_smoke vulkcore_player_smoke vulkcore_scene_runtime_smoke

$bin = 'build/windows/Release'
$out = 'build/regression/p4/recheck'
& "$bin/vulkcore_editor_runtime_smoke.exe" "$out/editor" assets/terrain assets/models/local/local_sbfres/Obj_TreeBroadleaf_A.sbfres
foreach ($name in 'solid_to_wireframe','yasuo_high_noon_q3','game') {
    & "$bin/vulkcore_player_smoke.exe" "scenes/$name.scene" "$out/player/$name"
    if ($LASTEXITCODE) { throw "Player regression failed for $name" }
}
./scripts/renderer-regression.ps1 -OutputDirectory "$out/frames" -ReferenceDirectory build/regression/p4/before
./scripts/scene-regression.ps1 -OutputDirectory "$out/roundtrip"
```
