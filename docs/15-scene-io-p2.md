# P2 场景读写与鸿蒙工程导出

本阶段以 `b00aef1` 为对照。Windows x64 的 Debug 和 Release 均通过 10 项 CTest。原始场景和摆放 YAML 未修改，实际写入使用构建目录下的副本。

## 代码边界

- [SceneDocument](../include/vulkcore/Scene/SceneDocument.hpp) 持有 CPU 网格和节点树、场景路径、模型实例、删除记录及额外文本记录。选中节点与延迟删除使用 NodeRef，每次使用时检查场景代数与节点代数。引用仅在所属文档内有效。替换网格、删除子树时使旧引用失效。存盘仍使用原始 nodeId。
- [SceneReader](../src/Scene/SceneReader.cpp) 按行读取一次文件，先解析资源和行为参数，保留其余记录。模型导入后使用当前相机、光照等默认值解析剩余设置。重复的显式模型根 ID 将在清场之前报错。原有模型导入、物理与 GPU 应用流程仍由 Renderer 调度。
- [SceneWriter](../src/Scene/SceneWriter.cpp) 同步读取场景快照，生成临时文件并重新解析校验。存在摆放数据时，先备份已有 YAML，再写入布局，最后发布主文件。主文件发布失败时恢复布局。该机制处理写入异常，无法保证断电时两个文件同时提交。加载期间禁止保存，成功后才更新当前路径。
- [SceneReferences](../src/Scene/SceneReferences.cpp) 提供相对路径处理和引用重写，供 [OhosExporter](../src/Export/OhosExporter.cpp) 与独立测试使用。保留森林分组、带引号的文件名、嵌入材质标记、旧版特效与道路兼容规则。Windows 上发布目录遇到短暂访问冲突时有限次重试，已有目标目录仍拒绝覆盖。
- `vulkcore_scene_io` 只需要 CPU 数据头、GLM 和摆放模块。现有项目配置仍需 Vulkan SDK。渲染器负责提取实时状态与材质映射。P3 再处理模拟行为。

## 实测结果

分别用 P1 和 P2 运行库同步加载、另存、销毁、重新打开，再以 1280 × 720、进度 0.5、时间 1 秒截图。下表记录最终一轮。资源引用数按非空路径字段计，摆放模型另行逐项检查。

| 场景 | 节点 / 材质 | 与 P1 存盘对照 | 重开画面 | 鸿蒙引用 / 清单文件 |
|---|---|---|---|---|
| solid_to_wireframe | 41 / 14 | 完全相同 | PNG 哈希相同 | 3 / 578 |
| yasuo_high_noon_q3 | 2 / 1 | 额外保留一行原始注释 | PNG 哈希相同 | 1 / 578 |
| game | 340 / 116 | 主文件与摆放 YAML 均相同 | 20 个像素变化，最大通道差 22，符合 P1 容差 | 13 / 581 |

地形巡逻矩阵与草地可见数一致。三份工程均检查启动场景、引擎源码、清单与资源路径。使用 Windows Vulkan 程序从导出的 rawfile 目录重开，验证打包内容。没有在鸿蒙设备上编译或运行 HAP。

独立测试还覆盖节点容器扩容、ID 重用、切换场景、截断记录、带转义的字段、未知记录保留、重复保存、失败回滚。临时隐藏窗口测试覆盖编辑器异步打开和另存、缩放及 SBFRES 查看器。异步打开过程中保存被阻止，加载完成后另存成功。

## 复跑

在仓库根目录用 PowerShell 7 运行。实际导出依赖本地 `assets/models/local/` 内容，完整场景测试需要可用的 Vulkan 桌面。脚本要求新的输出目录以保护已有结果。

```powershell
cmake --preset windows
cmake --build --preset windows-debug --parallel 6
ctest --preset windows-debug
cmake --build --preset windows-release --parallel 6
ctest --preset windows-release
cmake --build --preset windows-release --target vulkcore_scene_runtime_smoke
./scripts/scene-regression.ps1 -OutputDirectory build/regression/p2/new-run
```

[CPU 测试](../tests/SceneIoSmoke.cpp) 纳入 CTest。[真实渲染测试](../tests/SceneRuntimeSmoke.cpp) 与 [工程回归脚本](../scripts/scene-regression.ps1) 单独运行。脚本核对重开后的场景摘要、导出清单、引用和源文件哈希。P1 的历史图像与存档比较另行执行，需要保留同一层级目录中的旧版结果。
