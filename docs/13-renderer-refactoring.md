# VulkCore C++20 引擎重构实施方案

**基线为 `9f7659b`，P0 至 P7 已实施。** [P0 与 P1 验证记录](14-renderer-p0-p1.md)、[P2 场景读写与导出验证](15-scene-io-p2.md)、[P3 场景模拟与蒙皮回归](16-simulation-p3.md)、[P4 场景会话与桌面编辑器](17-session-editor-p4.md)、[P5 帧调度与渲染提取](18-frame-protocol-p5.md)、[P6 Vulkan 后端](19-vulkan-backend-p6.md) 和 [P7 模块边界与性能记录](20-module-boundaries-p7.md) 提供复跑命令和测试范围。保留 C++20、Vulkan、GLM、PhysX、ImGui、现有文件格式和三个运行入口。[长期架构](04-scalable-engine-architecture.md) 中的完整 ECS、多后端 RHI、自动 Render Graph 和插件系统暂缓，待下面的边界经实际功能验证后再决定。

**完成标准**：改敌人巡逻无需编译 Vulkan 实现，新增编辑器面板无需修改渲染器，替换交换链无需访问场景加载器内部状态。能用无窗口测试从文件生成一帧的 CPU 数据，也能跳过游戏逻辑，给渲染器提交一个合成场景。

## 1. 为什么先改数据归属

基线的 [Renderer.hpp](../include/vulkcore/Renderer/Renderer.hpp) 有 946 行，17 个实现文件包含 已于 P6 移除的 `RendererImplementation.hpp`。分文件已经做过，成员函数仍能读写同一组私有状态。下面四条调用链决定拆分顺序。

| 入口 | 当前交叉写入 | 造成的约束 |
|---|---|---|
| [构造与析构](../src/Renderer/Renderer.cpp) | 同时创建物理世界、交换链、场景、GPU 资源、ImGui，并注册窗口指针 | 即使只验证场景逻辑也很难单独构造对象 |
| [drawFrame](../src/Renderer/RendererFrameAdapter.cpp) | 文件删除、导入、场景确认、玩家更新、编辑器、骨骼、GPU 提交与截图 | 改一个面板可能改变模拟或提交时序 |
| [loadSceneSteps](../src/Renderer/RendererScene.cpp) | 解析、后台准备、清空旧场景、分段上传、更新编辑器状态 | 进入应用阶段后失败可能清空场景。调整清理顺序涉及在途帧 |
| [updateSceneNodeTransforms](../src/Renderer/RendererSceneGraph.cpp) | 遍历树期间处理选中、脏标记、巡逻、重力和动画，蒙皮回调直接上传顶点 | 测试一次巡逻需要绕开编辑器和 GPU |

基线中三个 CPU 头经旧的 Renderer/Vertex.hpp 引入 Vulkan。P7 已移除转发头，调用方直接使用 [Geometry/Vertex.hpp](../include/vulkcore/Geometry/Vertex.hpp) 和 [Vulkan/VertexLayout.hpp](../include/vulkcore/Renderer/Vulkan/VertexLayout.hpp)。

## 2. P7 实际模块与构建依赖

箭头从使用方指向依赖。图中 `Host` 代表共用宿主源码的构建结果。桌面运行时还会组装 Editor 和 Export。虚线表示编译时注入的对象库或运行时回调。

```mermaid
flowchart TD
    Desktop[桌面应用 / Viewer] --> DesktopRuntime[vulkcore_runtime]
    DesktopRuntime --> Editor[vulkcore_editor]
    DesktopRuntime --> Export[vulkcore_export]
    DesktopRuntime --> Host[Renderer 宿主 / FrameCoordinator]
    Player[无编辑器播放器 / OHOS] --> Host
    Editor --> Browser[vulkcore_browser]
    Editor --> Session[vulkcore_session]
    Host --> Session
    Host --> IO[vulkcore_scene_io]
    Export --> IO
    IO --> Placement[vulkcore_placement]
    IO --> Data[vulkcore_scene_data]
    Session --> Sim[vulkcore_simulation]
    Sim --> Data
    Sim --> Physics[vulkcore_physics]
    Host --> Terrain[vulkcore_terrain]
    Terrain --> Support[vulkcore_support]
    Host --> Packet[vulkcore_render_data / RenderExtract / RenderPacket]
    Host -.-> VK[vulkcore_render_vk]
    VK --> Packet
    VK -. overlay .-> UI[宿主 UI 回调]
    Sample[vulkcore_render_sample] --> VK
    Sample --> Terrain
    Sample --> Support
```

[检查规则](../scripts/check-boundaries.mjs)以 Windows 构建产物为准。图中省略了公共值类型、平台适配与第三方依赖。Editor 与 Renderer 宿主仍共享桌面类型，场景导入与 GPU 资源准备仍在宿主协调。后续演进可参考下表的职责目标，表中的 Geometry 仍为头文件，Extract 编入 render_data，模型导入仍由宿主组装。

| 目标或目录 | 唯一写入职责 | 允许依赖及限制 |
|---|---|---|
| `vulkcore_geometry`、`vulkcore_scene_data` | 值类型定义、节点树、模型数据、材质参数、稳定 ID | STL、GLM、纯数据配置。禁止 Vulkan、窗口、ImGui、Assimp 类型进入公共接口 |
| `vulkcore_scene_io` | 场景记录解析、编码、相对路径规则、资源引用枚举 | scene_data、既有 placement。无文件对话框、无当前窗口 |
| `vulkcore_assets` | CPU 模型、纹理、地形解码与缓存 | scene_data，Assimp、stb 为私有依赖。GPU 纹理创建留给后端 |
| `vulkcore_simulation` | 玩家、巡逻、重力、层级变换、骨骼、粒子更新 | scene_data、地形查询、既有 physics。通过输入值接收操作 |
| `vulkcore_session` | 持有当前文档、运行世界、加载任务，校验命令 | scene_io、assets、simulation。返回变更集，不调用绘制 |
| `vulkcore_render_data`、`vulkcore_extract` | 前者定义只读帧协议，后者将世界映射为绘制数据 | extract 可读场景和渲染协议，协议只依赖基础值类型。禁止反向引用 |
| `vulkcore_render_vk` | 设备、交换链、资源、上传、剔除、录制、提交、回读 | render_data、Vulkan、平台 Surface 适配。禁止包含 Session、Player、Editor |
| `vulkcore_editor`、`Viewer` | 面板、选择、文件操作、预览意图、查看器交互 | 只读查询和命令接口、ImGui、桌面平台服务；导出由桌面宿主调用 |
| `Runtime/FrameCoordinator` | 调度、输入路由、时间源、结果转发 | 组合上述接口。不得保存节点、材质、面板字段或 Vulkan 句柄 |

**构建落点。** 复用 [CMakeLists.txt](../CMakeLists.txt) 的 `vulkcore_physics`、`vulkcore_placement`、`vulkcore_export`。保留桌面 `vulkcore_runtime` 作为兼容聚合目标，OHOS 仍输出 `VulkCore` 共享库。抽出一个源文件时同步从 `VULKCORE_RUNTIME_SOURCES` 和直接编译该文件的 smoke 目标移除，测试改链接新库。静态库接入共享库时启用 PIC。GLM 布局宏统一由基础接口传递，资源根目录改由宿主注入。只给实际编译平台分支的目标设置 OHOS 宏，不能指望最终链接目标的 PRIVATE 定义反向传播。

把 `RendererGameEditor.cpp`、`RendererUI.cpp` 等混合文件里的共用逻辑先提走，再从 OHOS 源列表排除桌面面板。ImGui 的 Vulkan 绘制桥单独编译，由宿主注入覆盖层录制回调，保留加载画面和现有运行时 UI。macOS 文件对话框、回收站、WebKit 特效编辑器及其构建依赖随桌面目标迁移。[导出器](../src/Export/OhosExporter.cpp#L260) 复制 src、include、cmake、shaders/src、third_party/stb 和根 CMakeLists。新构建脚本放在 cmake 内，另设顶层目录时必须同步更新导出清单及测试。

## 3. 每份状态只有一个写入者

| 当前成员或行为 | 新归属 | 其他模块怎样使用 |
|---|---|---|
| `meshData_.hierarchy`、`additionalNodes`、场景模型路径和材质覆盖 | SceneDocument | 编辑命令修改，存盘读取文档。初期保留 MeshData 布局，先提供只读视图 |
| `selectedModelNode_`、编辑工具、拖放、面板、弹窗 | EditorSession | 选择保存为 NodeRef，每次查询临时解析。删节点、换场景时清空失效选择 |
| `editorDirty_`、当前路径、待确认的切换 | 文档版本与 Session 的切换请求，弹窗归编辑器 | 成功命令递增 revision，保存成功记录 savedRevision。运行时间变化不计入编辑 |
| `enemyPatrols_`、`modelGravity_`、`playerController_`、`physicsWorld_` | SimulationWorld | 巡逻参数及片段名存文档，距离、等待计时、行走状态只在运行世界保存 |
| `sceneNodeTransforms_`、`sceneNodeRenderEnabled_`、动画姿态 | TransformSystem、AnimationSystem | 按节点输出当前世界矩阵、有效可见性、蒙皮脏区。GPU 只看到绘制项 |
| `particleSystems_`、残影 | Simulation 维护时间、粒子和历史姿态，VFX 提取器生成绘制数据 | 纹理、动态顶点缓冲、混合管线归 Vulkan 后端 |
| `resourceBrowser_`、`resourcePreview_` | BrowserModel 管文件，PreviewSession 管相机和动画，PreviewPass 管离屏图像 | 面板持有预览 ID，UI 桥解析为当帧纹理，禁止保存跨重建描述符 |
| 地形、道路、草地、森林、摆放 | Terrain 保存地表与布局，编辑工具生成笔刷命令，GPU 持有分块缓存 | 以变更块和版本驱动道路索引、覆盖图、实例缓冲更新 |
| `context_`、`swapChain_`、同步对象、阴影和 HDR 目标 | VulkanRenderer 下的 Device、FrameScheduler、TargetSet | 宿主只得到帧状态、尺寸和诊断信息 |

**身份规则。** 保留文件中的 nodeId。运行时 `NodeRef = {sceneEpoch, nodeId, generation}`，整场替换递增 epoch，同场 ID 再利用递增 generation。将同一检查用于选择、撤销记录、异步结果和拾取。材质数组下标只在当次构建中有效，跨帧以模型实例 ID 和局部材质槽定位。GPU 句柄独立维护槽位与代数。避免序列化进程内句柄。

**一条编辑操作的完整路径。** 用户在检查器拖动敌人，Editor 发送含 NodeRef 和目标局部变换的命令。Session 校验引用和父节点，写文档并标记子树。TransformSystem 按父到子重新计算，RenderExtract 输出变化，保存读取局部变换。一次拖动合并为一条撤销记录。巡逻只叠加在运行矩阵上，保存再打开时起点不漂移。删除被选节点后，迟到的拖动命令返回失效结果，不影响复用 ID 的新节点。

## 4. 帧协议与执行顺序

下面是建议的 C++20 接口草图，省略领域值类型定义。只在加载、取消、设备操作等需要替身的边界使用接口。普通系统使用具体类和自由函数。

```cpp
struct NodeRef {
    std::uint64_t sceneEpoch;
    std::uint32_t nodeId, generation;
};
struct SetLocalTransform { NodeRef node; glm::mat4 local; };
struct RemoveNode { NodeRef node; };
using EditCommand = std::variant<SetLocalTransform, RemoveNode>;

struct VertexPatch {
    MeshHandle mesh;
    std::uint32_t firstVertex;
    std::span<const Vertex> vertices;
};
struct RenderPacket {
    CameraData camera;
    std::span<const DrawItem> draws;
    std::span<const VertexPatch> skinning;
    std::span<const ParticleBatch> particles;
};
enum class PresentStatus { Presented, Suboptimal, OutOfDate, Suspended };

// Runtime 层调用，存储由调用方提供
RenderPacket extract(const WorldView&, const ViewRequest&, FrameStorage&);
// Vulkan 后端内部持有当前图像与帧槽，外层只持有不可复制的帧票据
PresentStatus submit(FrameTicket&&, const RenderPacket&, const OverlayBatch&);
```

第一版在同一线程提取并提交。`FrameStorage` 拥有绘制数组，顶点区间可以借用冻结的 CPU 网格，直到 submit 完成 CPU 拷贝。提交后禁止保存 span 或 ImGui 绘制指针。静态地形和纹理只传句柄，避免每帧复制大块数据。后续若引入渲染线程，先让包获得独立存储或不可变共享页，再允许跨线程排队。

| 阶段 | 调用者与动作 | 必须保留的顺序 |
|---|---|---|
| 1. 帧前 | 宿主收事件，处理上帧结构命令、文件操作、查看器拖放，推进加载 | 确认未保存修改后才切换。加载期间冻结破坏性操作，旧 epoch 的排队命令作废 |
| 2. 获取图像 | FrameScheduler 先处理 OHOS 尺寸变化，再等待当前槽、获取交换链图像 | 获取过期时重建并跳过模拟，不重置未提交的 fence。零尺寸 OHOS 直接挂起 |
| 3. 输入 | UI 构建面板，提供视口焦点、输入捕获和本帧参数命令 | 加载帧只构建进度 UI。普通帧允许安全的数值修改，删除、导入等留到下一帧前 |
| 4. 模拟 | 输入驱动玩家，冲刺开始先取上一姿态，再更新相机、过渡、选择、节点、蒙皮、残影 | 保留现有 delta 上限 0.1 秒、过渡独立时间和物理内部固定步长。固定截图沿用最多 1/30 秒的分步及末次蒙皮 |
| 5. 视图与提取 | 用同一相机矩阵做拾取、轮廓、笔刷和渲染，更新粒子、道路、草地脏区 | 当前点击移动在玩家更新后产生，下次模拟消费。先把矩阵计算从 updateUniformBuffer 中抽出，避免依赖 GPU 上传结果 |
| 6. 提交 | 完成 UI，刷新当前槽的脏区，录制、提交、呈现，按需回读 | 记录失败走错误清理，避免带着已重置但永远不会完成的 fence 继续循环。截图等对应提交完成 |

**兼容三个入口。** 初期保留 `Renderer::drawFrame()`，逐步变成转调器。最终桌面 [Application](../src/Application.cpp)、[SbfresViewer](../src/Tools/SbfresViewer.cpp) 和 [OhosRuntime](../src/Platform/OhosRuntime.cpp) 分别组装编辑、独立预览、移动运行模式。前两个拖放回调和 resize 都使用窗口 user pointer，必须在同一变更中换为宿主持有的 WindowBindings，并在销毁前注销。OHOS 的首次成功呈现通知仅接受 Presented 或 Suboptimal，触发一次。固定帧截图仍可同步启动，不走交互式加载循环。

## 5. 场景、资源与存盘

### ADR 01 采用分阶段加载，明确不可恢复点

[SceneLoadTask](../src/Renderer/SceneLoadTask.hpp) 是可暂停的协程。当前桌面路径通过 `std::async` 准备资源，协程恢复后继续写实时状态。[清场点](../src/Renderer/RendererScene.cpp#L1847) 在准备之后、上传之前。第一轮拆分保留该行为，单独测试应用阶段失败会清空场景的现状。下一轮才切换为以下协议。

| 状态 | 工作与线程 | 中断或失败 |
|---|---|---|
| Requested → Parsing | Session 分配 requestId，冻结路径、导入选项和取消令牌，SceneIO 解析到候选文档 | 错误带文件、记录位置、原因返回，旧文档与脏标志不变 |
| Preparing | worker 只接收值或不可变资源引用，输出 PreparedAssets、警告和依赖清单 | 取消时停止派发，等待已有任务退出。旧请求结果不得写活动缓存 |
| Staging | 宿主让 Simulation 构建候选世界，让 GPU 上传队列按帧预算准备候选资源 | 必需资源失败则废弃候选。可选资源沿用现有警告与回退。已提交的上传按完成信号回收 |
| Ready → Commit | 在帧前确认 requestId、文档版本、必需资源就绪，在单线程无异常交换点一起发布世界与资源映射 | 若文档已改动则拒绝覆盖，重新确认。成功后才递增 epoch，重置选择和脏基线 |
| Retiring → Idle | 旧世界释放 CPU 引用，GPU 等最后一次使用完成 | 只回收已完成且无其他场景或预览引用的对象 |

**内存策略。** 记录当前驻留、候选独占、共享资源和上传暂存峰值。优先复用相同资产。桌面已有场景且预算不足时，默认拒绝本次切换并保留现场，提供用户显式选择的“先关闭再加载”。首次启动和 OHOS 无旧场景时走单份路径。关闭旧场景后失败只保证进入可重试的空场景，不能承诺恢复旧 GPU 内容。分别测量 RAM 和显存后再定预算。

**退出顺序。** 停止接收命令，注销宿主回调，发出取消信号并收回后台任务，再销毁协程帧与候选数据。等待设备工作完成，先释放 UI 纹理注册和离屏资源，再释放依赖设备的对象，最后销毁设备和窗口。后台任务禁用裸 `this` 捕获。同步启动和交互加载共用状态机，前者驱动到终态，后者逐帧报告进度。

### ADR 02 场景记录保持兼容

1. 从 [RendererScene.cpp](../src/Renderer/RendererScene.cpp) 的 `loadSceneSteps`、`loadTransformSettings`、`saveTransformSettings` 分离记录读写、默认值、路径解析和运行时应用。先用旧加载器对同一文件做差分测试。区分用户配置、场景记录和临时 UI 状态。
2. [OhosExporter.cpp](../src/Export/OhosExporter.cpp#L188) 也识别路径字段。让读写器和导出器共享记录类型及资源引用枚举，导出器只决定目标路径。保留带引号路径、相对基准、未知行和 `game.scene` 特例。将 `.placements.yml` 继续交给 placement 模块。
3. 文档保存先写临时文件，校验可读后替换。多文件修改时先写新版本附属文件，最后发布引用它的主文件，失败回收本次临时文件。现有固定文件名若必须原地覆盖，使用备份与恢复记录，避免宣称多文件天然原子。失败不更新路径或 savedRevision。导出取已保存版本。
4. CPU 缓存键至少含规范路径、导入参数和内容版本。GPU 缓存另含设备代数、格式与采样用途。预览和场景共享只读网格源，动画时间、材质覆盖、动态蒙皮顶点按实例隔离。先迁移静态网格，再迁移可变实例。

## 6. 拆解绘制与 GPU 生命周期

### ADR 03 先提取现有命令段，保留同步策略

[recordCommandBuffer](../src/Renderer/Vulkan/DrawPasses.cpp) 使用纯函数 [chooseFramePlan](../include/vulkcore/Render/FramePlan.hpp) 选择路径，对照旧路径记录每帧实际段序列。提取函数接收明确的命令缓冲、只读绘制列表和该段资源。多个绘制段可以共享一次 Vulkan render pass，不能机械地为每段增加 begin/end。

| 段 | 输入 → 输出 | 回归重点 |
|---|---|---|
| Loading | 进度 UI → 交换链 | 允许截图，禁止读取半成品场景 |
| GrassCull、SunShadow、Preview | 实例与视图 → 间接命令、阴影深度、预览纹理 | 草地计算到间接绘制的 barrier，阴影布局，预览只在请求时绘制 |
| Opaque、Snapshot | 网格、地形、天空 → 颜色和深度，需要时保留不透明快照 | 直接 SDR 仅在支持且无快照、无后处理时启用。HDR 有快照时保留原额外绘制 |
| Transparent、Effects | 快照、深度和排序列表 → 水面、透明物体、残影、粒子、实时特效 | 保持排序、混合及深度写入状态，避免水面读写同一目标 |
| Composition、Overlay、Readback | HDR 合成或 SDR 转移、调试线框、UI → 呈现图像和可选回读 | 保留 HDR 前后处理回调、UI 层次、截图时机及草地诊断 |

**让后端自己解决资源问题。**

- [RendererResources.cpp](../src/Renderer/RendererResources.cpp) 分为 FrameScheduler、MeshUploader、MaterialBindings、ViewUniformWriter。相机矩阵由视图模块一次计算，后端只打包 UBO。`RendererPipelines.cpp` 留在 Vulkan 层，只接收着色器产物和管线配置。
- [RendererSceneGraph.cpp](../src/Renderer/RendererSceneGraph.cpp#L1132) 已有蒙皮区间回调，先让它产生 `VertexPatch`。每个帧槽记录已上传版本，落后多版时合并缺失区间或整段刷新。禁止只清一次全局 dirty 标记，否则隔帧可能复用旧姿态。
- [RendererRoadPaint.cpp](../src/Renderer/RendererRoadPaint.cpp) 的笔刷面板和相机放 Editor，笔刷数据写入 Terrain，`bindRoadIndex` 与图像更新放 RoadGpuCache。[RendererPlacement.cpp](../src/Renderer/RendererPlacement.cpp) 的布局解析、障碍查询和散布留在领域层，选择与点击归编辑器，实例批次归提取器。森林 LOD 先沿用现有算法。
- `currentFrame_` 用于帧槽、命令缓冲、图像可用信号量和 fence，`imageIndex` 用于交换链图像及完成呈现所需的信号量。两者不能互换。交换链重建先保留现有 waitIdle，依次处理预览、特效管线、场景目标、HDR、呈现信号量、描述符与 ImGui 图像数。加载中只重绑已发布的一代资源。
- 第一版保留清场等待。后续单独引入提交序号，槽 fence 完成时推进对应队列完成值。资源按最后使用序号延迟销毁，包含描述符引用的视图与采样器。若新增独立传输队列则同时跟踪传输完成。交换链呈现资源继续使用专门的重建路径，不依据图形 fence 推断呈现已结束。

## 7. 按可独立合并的变更推进

每行是一组变更。每次先迁移一个写入者，旧调用者通过适配器读取同一份数据。对照期可双读比较，禁止两个系统同时更新同一世界。未通过本阶段检查时保留原调用路径，回退最近一次接线即可。

| 阶段 | 改动及交付物 | 进入下一阶段的条件 |
|---|---|---|
| P0 建基线 | 记录三个样例的加载警告、节点与材质数量、实际绘制分支、固定截图、帧耗时及峰值内存 | Debug/Release 测试与人工路径有可复查结果，现有失败单列 |
| P1 去掉底层反向依赖 | 新建 Geometry/Vertex.hpp 和 Vulkan/VertexLayout.hpp，迁移 ParticleVertex 描述，清理公共头及测试链接 | 玩家、地形、粒子 CPU 头可独立编译，无 Vulkan/ImGui 传递包含，布局一致 |
| P2 提取 SceneIO | 先拆路径和场景记录，再抽 SceneDocument 及 NodeRef，导出器复用路径枚举 | 无窗口解析、存盘、重开、导出与旧行为一致，旧引用失效测试通过 |
| P3 打通巡逻功能 | 先迁敌人巡逻，再按原树遍历顺序提取重力、可见性、动画选择与蒙皮区间。旧 Renderer 消费输出 | 固定输入下逐帧矩阵、片段、顶点区间一致。运行巡逻不弄脏文件 |
| P4 抽出 Session 与 Editor | 迁移选择、删除、拖放、资源管理、查看器、道路与摆放。保留旧后端适配器。加载先按旧语义委托 | 无编辑器可启动场景。编辑器仅用查询和命令修改文档，OHOS 不编译桌面面板 |
| P5 接入帧协议 | 引入 FrameCoordinator、RenderExtract 和 RenderPacket，先迁静态网格，再接动态顶点、粒子、地形和预览。一起迁窗口回调 | 无 GPU 可生成包，假世界可驱动真实后端，三种入口与截图路径通过 |
| P6 拆 Vulkan 实现 | 提取 FrameScheduler、目标集、上传缓存和绘制段，移除旧共享实现头。随后单独切换候选加载与延迟回收 | 渲染模块不含编辑、场景文件、物理和玩家代码，加载失败与重建测试通过 |
| P7 收尾 | 将库依赖检查加入 CI，移除过渡接口与重复解析，更新架构图、性能记录 | 新加面板只改 Editor 和组装点，巡逻修改仅重编模拟及重链接，独立渲染样例无需链接 Session |

**前三个具体提交建议**

1. `test: capture renderer behavior before extraction`。在 tests 增加节点变换与巡逻输入样例，先记录旧路径。固定截图和设备信息保存在构建产物目录，避免提交机器特定结果。
2. `refactor: separate vertex data from Vulkan layouts`。只搬 Vertex 字段，旧头临时转发。更新所有 bindingDescription 和 attributeDescriptions 调用。逐项比较 7 个属性的位置、格式、偏移与 stride，并检查传递 include。保持现有着色器不变。
3. `refactor: separate particle simulation from vertex bindings`。将 ParticleVertex 的 3 个输入描述移到同一后端，检查 `vulkcore_particle_smoke` 和 `vulkcore_terrain_smoke` 的实际依赖。仅在最后一处使用消失后移除 Vulkan 链接。根项目配置仍可要求 Vulkan SDK，纯 CPU 目标单独验证。

## 8. 验收与回归

Windows 仓库根目录下的基线命令如下。每次比较使用同一配置、设备、驱动、分辨率和资源版本，截图文件名区分基线与候选。

```powershell
cmake --preset windows
cmake --build --preset windows-debug
ctest --preset windows-debug
cmake --build --preset windows-release
ctest --preset windows-release
New-Item -ItemType Directory -Force build/regression
& ./build/windows/Release/VulkCore.exe --scene scenes/solid_to_wireframe.scene --capture-frame 0.5 1.0 1280 720 build/regression/transition.png
```

现有 [tests](../tests) 的 movement、touch、surface、placement、export、physics、particle、terrain 八组 CTest 继续运行。它们不能覆盖所有渲染和编辑交互，增加以下验证。

| 新增测试或人工场景 | 检查项 |
|---|---|
| SceneRoundTrip、ExportReferences | 三个 .scene 样例读写再读，按语义比较 ID、层级、变换、材质、动画、资源引用及附属 YAML。导出后检查引用确实存在 |
| SessionCommands | 编辑后取消关闭、保存失败、删除后撤销、跨 epoch 操作、重复 ID、过期异步回调。比较选中对象与脏标记 |
| SimulationReplay、Extract | 给定时间序列跑巡逻往返与等待、隐藏父节点、重力、冲刺残影、粒子。验证连续多帧槽切换后姿态一致 |
| LoadFailure | 在解析、CPU 准备、上传及提交前逐点注入失败，加载中退出、缩放和快速连续打开。按 ADR 01 分别断言保留旧场景或可重试空场景 |
| FramePlan、FrameScheduler | 枚举 HDR、快照、后处理和直接 SDR 组合。模拟过期、次优、零尺寸和图像数变化，检查无重复提交、无无限等待 |
| 桌面与查看器 | game.scene 检查地形、草地、阴影、道路、摆放和水面。solid_to_wireframe.scene 检查过渡。yasuo_high_noon_q3.scene 检查动画和特效。独立查看器拖放模型、切纹理、调整窗口 |
| OHOS 与 macOS | 导出到新目录并用 Native 工具链构建，真机验证首帧通知、旋转、触控、Surface 重建。macOS 验证文件操作与可选特效编辑器开关 |

**边界检查。** CMake 为每个公共头生成只包含该头的编译单元。CI 读取实际编译依赖与目标链接关系，检测间接引入的禁用模块。为遗留依赖建精确到文件的临时清单，只允许缩小。新增 Renderer 成员若包含文件选择、玩家控制或场景存盘信息，必须移回对应所有者。

**性能复查门槛。** 每个场景预热 120 帧，采样 600 帧，重复三次取各轮 p95 的中位数。分开记录模拟、提取、上传字节、录制、GPU 时间和内存峰值。稳定场景 CPU 或 GPU p95 上升超过 5% 时先定位原因；检查是否全量复制网格、反复建描述符或引入等待。候选加载峰值与稳定状态分开审查。截图先重复采样确定基线噪声，对变化区域做差分并人工核对。要求无新增 Vulkan 验证错误。

## 9. 何时再引入更大抽象

- 当新增绘制效果反复修改多个阶段的资源屏障和生命周期时，用已提取的 FramePlan 和资源读写关系验证 Render Graph。
- 当场景遍历的耗时或组件组合复杂度有测量依据时，先替换运行世界的内部存储。SceneDocument、编辑命令和 RenderPacket 接口保持稳定。
- 当确有第二个图形后端需求时，再从两个实现的共同操作提炼 RHI。当前仅隔离 Vulkan 类型和生命周期。

第一轮评审可以用一个具体需求验证边界。将敌人巡逻的统一等待时间扩展为起点和终点各自的等待时间，旧场景让两者沿用原值。预期改动集中在场景字段、读写、模拟、检查器及测试，Vulkan 管线、交换链、资源上传和帧调度均无需修改。
