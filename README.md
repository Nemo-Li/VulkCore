# VulkCore

一个使用 CMake 构建的最小 Vulkan 开发环境示例，包含：

- 应用层：窗口创建、事件循环和生命周期管理
- Vulkan 核心：实例、调试消息、物理设备、逻辑设备、队列和命令池
- 渲染器：交换链、渲染管线、帧同步以及 vertex/index buffer
- 纹理：`stb_image.h` 图片解码、FBX 材质纹理加载、staging 上传和采样器
- 模型：Assimp FBX 网格导入、节点变换、三角化、法线和 UV 提取，以及四骨骼 CPU 蒙皮动画播放
- UI：Dear ImGui 1.92.9 GLFW/Vulkan backend，主画面控制面板和调试窗口
- 粒子：Unity 风格基础 Particle System，支持发射、生命周期、速度、重力、形状、颜色/尺寸渐变、旋转、混合和 billboard 渲染
- 物理：NVIDIA PhysX 5.6.1、60 Hz 固定步长、地形 BVH/AABB 碰撞、Player 动态胶囊、重力、跳跃和 CCD
- Shader Demo Lab：对照 `3d-game-shaders-for-beginners` 提供可切换的材质 shader 与全屏后处理演示
- 资源工具：GPU buffer 封装、staging buffer 上传和二进制文件读取
- Shader 管线：GLSL 源码与构建生成的 SPIR-V 分离

## 架构与演进文档

项目的实现边界、图形管线、能力差距和长期架构方案已按主题拆分：

- [设计文档索引](docs/README.md)
- [整体代码框架与现有架构](docs/01-codebase-architecture.md)
- [Vulkan 图形管线与帧流程](docs/02-rendering-pipeline.md)
- [能力差距、问题分析与演进路线](docs/03-gap-analysis-and-roadmap.md)
- [高扩展性引擎架构设计方案](docs/04-scalable-engine-architecture.md)
- [C++20 引擎重构实施方案：拆分 Renderer 与模块解耦](docs/13-renderer-refactoring.md)
- [P7 模块依赖图、CI 检查与回归性能](docs/20-module-boundaries-p7.md)
- [敌人行为编辑与巡逻](docs/10-enemy-behavior.md)

## 项目结构

```text
include/vulkcore/       对外头文件和模块接口
  Core/                  构建配置和通用配置
  Physics/               PhysX 后端隔离与物理世界接口
  Scene/                 文档、场景读写与引用规则
  Simulation/            节点变换、巡逻、重力与动画
  Session/               场景状态与编辑命令
  Editor/                桌面面板、资源管理和选择状态
  Runtime/               帧调度
  Render/                渲染提取和帧数据协议
  Renderer/              运行时宿主与 Vulkan 后端
  Utils/                 文件读取和 Assimp 模型加载
src/                    C++ 实现
  Application.cpp        应用生命周期和 GLFW 窗口
  Renderer/              Vulkan 渲染实现
  Utils/                 工具实现
assets/icons/            应用图标的 SVG 源文件、PNG 预览和多尺寸 Windows ICO
assets/textures/         可选外部纹理图片
assets/models/            模型资源
docs/                     架构、图形管线、差距分析与演进设计
third_party/stb/         stb_image.h 单头文件库
shaders/src/             GLSL 源文件（支持 vert/tesc/tese/geom/frag/comp）
build/shaders/           CMake 自动生成的 SPIR-V 文件，不纳入源码
```

## 依赖

### Windows（Visual Studio 2022 / x64）

需要 Visual Studio 2022 的「使用 C++ 的桌面开发」工作负载（包括 Windows SDK 和
CMake 工具）、Git，以及 [Vulkan SDK](https://vulkan.lunarg.com/sdk/home)。显卡驱动
需要支持 Vulkan；本机 NVIDIA GeForce RTX 4060 Ti 已通过 `vulkaninfo --summary`
检查。

项目提供 Windows 专用预设和 PowerShell 入口，不需要手动配置 MSVC 的环境变量。
GLFW、GLM、Assimp、Dear ImGui 和 PhysX 会优先使用已有依赖，缺少时由 CMake
下载固定版本；首次配置需要网络，后续构建复用缓存。默认构建静态依赖。

在项目根目录的 PowerShell 中执行：

```powershell
# 构建 Release 并执行物理、粒子测试
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/windows.ps1 -Test

# 构建并启动编辑器（默认空场景）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/windows.ps1 -Run

# 启动游戏场景
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/windows.ps1 -Run -Scene scenes/game.scene

# Debug 构建及测试
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/windows.ps1 -Configuration Debug -Test
```

脚本自动寻找 Visual Studio 2022 附带的 CMake，以及 `VULKAN_SDK`、
`C:/VulkanSDK`、`D:/VulkanSDK` 或项目内 `build/_tools/VulkanSDK` 中的 SDK。
本机 SDK 位于 `build/_tools/VulkanSDK`。也可以在配置了 SDK 的终端手动执行：

```powershell
cmake --preset windows
cmake --build --preset windows-release --parallel 8
ctest --preset windows-release
.\build\windows\Release\vulkcore.exe --scene scenes/game.scene
```

Windows 构建产物在 `build/windows/Release` 或 `build/windows/Debug`，与旧平台的
`build` 缓存分开。可在 Visual Studio 中直接打开项目目录并选择 `windows` 预设。
Debug 版本在验证层可用时启用验证；未安装验证层时输出提示并继续运行。

Windows 构建会把 `assets/icons/vulkcore.ico` 嵌入可执行文件，GLFW 创建窗口时会自动
使用该图标，供任务栏、窗口标题栏、Alt+Tab 和资源管理器显示。ICO 包含 16–256 像素的
九种尺寸，透明背景；可编辑源文件为 `assets/icons/vulkcore.svg`，预览为
[`assets/icons/vulkcore.png`](assets/icons/vulkcore.png)。

### macOS（Homebrew）

```bash
brew install cmake vulkan-loader vulkan-headers molten-vk glfw glm shaderc
```

设备需要有可用的 Vulkan 驱动；macOS 通常通过 MoltenVK 映射到 Metal。

### Ubuntu/Debian

```bash
sudo apt install cmake build-essential libvulkan-dev vulkan-tools \
    libglfw3-dev libglm-dev glslc
```

同时需要显卡对应的 Vulkan 驱动。`vulkan-tools` 不是编译必需项，但可以用来运行
`vulkaninfo` 检查驱动。

Assimp 不要求单独安装：CMake 会优先使用系统中的 Assimp package；如果找不到，
会在配置阶段从官方仓库下载并构建固定版本 `v6.0.5`。

Dear ImGui 不要求单独安装：CMake 会从官方仓库下载固定版本 `v1.92.9`，并只编译
核心库、GLFW platform backend 和 Vulkan renderer backend。ImGui 使用随项目附带的
思源黑体显示 UTF-8 中文字符，字体和 SIL Open Font License 位于 `assets/fonts/`。

PhysX 不要求单独安装：CMake 会下载固定提交的 PhysX `5.6.1` 源码并构建 CPU 静态库。
由于 NVIDIA 官方 PhysX 5.x 目前只提供 Windows/Linux 构建预设，项目使用 O3DE 维护的
跨平台 PhysX 分支补充 macOS/Apple Silicon 构建文件；PhysX 源码及许可证仍为
BSD-3-Clause。首次构建会比后续增量构建耗时更长。

## 构建与运行

在工程根目录执行：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
./build/vulkcore
```

也可以直接加载指定场景。`--hide-ui` 隐藏编辑面板，游戏小地图可按 `M` 切换显示：

```bash
./build/vulkcore --scene scenes/game.scene --hide-ui
```

### Anime Meadow 程序化草原

在 Windows 上使用 Release 预设构建和运行。

```powershell
cmake --preset windows
cmake --build --preset windows-release --target VulkCore vulkcore_meadow_smoke vulkcore_meadow_trees_smoke vulkcore_movement_smoke vulkcore_player_audio_smoke --parallel
ctest --preset windows-release -R 'vulkcore_(meadow|movement|player_audio)'
.\build\windows\Release\vulkcore.exe --scene scenes/anime_meadow.scene --hide-ui
```

使用已配置的单配置构建目录时运行以下命令。

```bash
cmake --build build --target VulkCore --parallel
./build/vulkcore --scene scenes/anime_meadow.scene --hide-ui
```

用 WASD 移动，按住左右任一 Shift 键以 2.5 倍速度奔跑，松开恢复步行。按住鼠标左键拖动视角。场景隐藏玩家胶囊，保留地面、树干和大石块的物理碰撞。花丛和小石子可以穿过。桌面版进入草原后会淡入并循环播放[原创配乐](assets/anime_meadow/meadow.mp3)，切换场景时停止。固定帧截图时不播放音乐。

[场景文件](scenes/anime_meadow.scene) 引用[草原配置](assets/anime_meadow/meadow.yml)。修改后重新加载场景即可生效。`seed` 控制树木、灌木和草簇的随机序列，默认值为 4711。`groves` 控制远处的树丛数量，最多 23 组。`hill_height` 和 `trail_width` 以米为单位。`opening_pitch_degrees` 和 `opening_yaw_degrees` 分别控制开场俯角和水平朝向。

场景采用 [anime-meadow](https://github.com/andrewtdiz/anime-meadow/tree/2b8ebe1) 的成熟草甸布局，保留 VulkCore 的云层。移植的代码和贴图沿用[上游 MIT 许可](assets/anime_meadow/LICENSE.txt)。地形目录存在 `MainField.tscb` 时沿用原加载流程。只有目录中没有该文件且包含 `meadow.yml` 才创建程序化草原。

- [树木生成器](src/Terrain/MeadowTrees.cpp) 在加载时构建六种树形，用相交球体分布叶簇。默认配置生成 143 株树、183 株灌木和 38,264 个叶簇。树干与树枝共用一个网格，叶簇共用一个实例化四边形。详见[树木测试](tests/MeadowTreesSmoke.cpp)。
- [地形](src/Terrain/Terrain.cpp) 使用 144 扇区的同心环网格，地面渲染和碰撞使用相同的三角面。地表与[草地](src/Terrain/Grass.cpp)共用覆盖图。11,000 个近景草簇和 9,000 个远景草簇随相机循环铺设。
- [场景加载器](src/Terrain/Meadow.cpp) 从 `field.bin` 读取岩石、花卉、远山、瀑布、鸟群和蝴蝶等 15 层几何原型与实例。布局由上游脚本离线生成，运行时由 Vulkan 着色器处理风、飞行轨迹、远近切换和光照。详见[场景测试](tests/MeadowSmoke.cpp)。

仓库已包含运行资源。仅在更新上游几何或贴图时需要重新生成。以下命令使用 Node.js 26，在 `build` 下隔离工具依赖，并从相邻目录中已检出的 `anime-meadow` 版本 `2b8ebe1` 加载脚本。请只使用可信的源码。生成过程会更新 `field.bin`、五张贴图和许可证，保留场景配置与配乐。

```powershell
npm install --prefix build/meadow-port --ignore-scripts --no-audit --no-fund three@0.180.0 typescript@5.9.3
Copy-Item tools/bake-meadow.mjs build/meadow-port/bake-meadow.mjs
node build/meadow-port/bake-meadow.mjs ..\anime-meadow assets/anime_meadow
```

在 Windows 上复测草原的 1080p 性能时，先关闭其他占用显卡的程序，再从仓库根目录运行以下命令。

```powershell
cmake --build --preset windows-release --target vulkcore_renderer_baseline
.\build\windows\Release\vulkcore_renderer_baseline.exe scenes/anime_meadow.scene --1080p --stages
```

程序会检查帧缓冲区是否为 1920×1080，在隐藏窗口中连续测三轮开场画面。每轮预热 120 帧，再统计 600 帧的平均 FPS、P95 和 P99 帧耗时。以 90 FPS 为目标时，可查看 `FrameP99Ms` 是否低于 11.11 毫秒。该测试不包含载入和移动。

### 地形绘制

地形块默认按当前视锥筛选后提交绘制。已上传的地形缓冲保持常驻，转动相机时按当帧视角更新绘制列表。
工具面板中的 `Terrain frustum culling` 可切换此功能并查看提交的地形块数。使用 `--capture-frame`
截图对比时，可加 `--no-terrain-culling` 关闭剔除。

程序启动时默认显示空场景。场景中的模型由场景文件加载，底部 Resource Manager 提供独立资源预览。

`loadModelMesh()` 会将 FBX 中的所有网格合并为一个 32 位索引网格，并应用节点变换、
三角化、平滑法线生成、首个 UV 通道、顶点颜色和材质信息读取；同时保留 FBX 原始节点
层级，供右侧 Model Hierarchy 面板展示。没有 UV 的顶点会使用 `(0, 0)`。每个材质对应
一个绘制分段，材质纹理不可用时使用其 Base Color/Diffuse 颜色。
模型中的骨骼绑定、骨骼层级、动画 Clip、节点通道和 Position/Rotation/Scale 关键帧会
一并解析并缓存。带动画的导入模型默认播放第一个 Clip，选中场景中的模型节点后可切换 Clip、播放/暂停、循环、速度和时间。
渲染器会根据模型包围盒自动居中缩放，并启用深度测试和基于法线的基础光照。

CMake 会优先使用 GLFW/GLM 导出的 CMake package，其次使用 pkg-config，
两者都不可用时自动下载 GLFW `3.4` 和 GLM `1.0.3`。构建时需要 Vulkan SDK 或
系统提供的 `glslc`，CMake 会将
`shaders/src` 下的 GLSL 编译到 `build/shaders`，运行时通过构建配置读取该目录，
不依赖当前工作目录。

### SBFRES 模型查看器

```bash
cmake -S . -B build
cmake --build build --target sbfres_viewer --parallel
./build/sbfres_viewer
```

把 `.sbfres` 或 `.bfres` 拖入窗口，也可以在 `./build/sbfres_viewer` 后传入文件路径。模型页用 **Model group** 选择 FMDL，用 **Shape** 单独查看某个 FSHP。按住鼠标左键可环绕，滚轮可缩放，按 **F** 恢复构图。

`.Tex.sbfres` 可单独打开。纹理页用 **Texture** 选择内部纹理，用 **Layer** 滑块或左右箭头浏览数组层。同目录同名的 `.Tex` 贴图包会随模型自动打开，也可以把模型和贴图包一起拖入，通过 **Models** 和 **Textures** 切换。格式支持范围见 [SBFRES 导入文档](docs/09-sbfres-import.md)。

### 导出鸿蒙手机工程

在 Resource Manager 中填写新的工程输出目录，点击 **Export HarmonyOS**，即可保存当前编辑状态并导出独立的 DevEco Studio 工程。也可以导出已保存的场景：

```bash
./build/vulkcore --scene scenes/game.scene \
  --export-ohos exports/HarmonyOSGame \
  --app-name "VulkCore Game" --bundle-name com.vulkcore.game
```

导出工程包含场景、模型、纹理、地形、SPIR-V 和 C++ 运行时源码，面向最低 API 22、目标 API 22 的 arm64 鸿蒙手机。使用 DevEco Studio 6.0.2 或更新版本打开后，同步依赖、确认模板中的签名配置可用后即可运行。手机通过 XComponent/Vulkan 加载导出的场景，提供圆盘摇杆移动、拖动转向、跳跃和 Q/W/E/R 技能触屏控制。启动时进入全屏横屏，场景以默认编辑器的 16:9 画面为基准等比放大并居中裁切，铺满不同屏幕比例，保持物体比例。

输出目录必须尚不存在。导出工程自带 `arm64-v8a` 的 PhysX 预编译静态库，Native 构建直接链接。首次配置仍可能需要下载 Assimp、GLM 和 Dear ImGui。资源迁移规则、工程结构、验证命令和手机运行边界见 [鸿蒙手机工程导出](docs/08-harmonyos-export.md)。

### 运行时功能

桌面版按 `F1` 进入全屏并隐藏编辑器，再按一次恢复窗口和原先的编辑器显示状态。窗口模式下可按 `F3` 单独切换编辑器显示。

在左侧场景树选中 **Player Settings**，通过右侧 **Inspector** 的 **Move Speed** 调节移动速度（`0.10x`–`5.00x`，默认 `1.00x`）。调整会立即生效，点击 **Save** 后写入 `.scene` 的 `player_move_speed_multiplier`。

桌面版按 `F5` 进入场景编辑模式，默认使用 **Select / Transform**。从资源面板或文件管理器把单个模型拖入场景后，模型会自动选中并高亮。也可以左键点击视口中的模型或在左侧场景树中选择。点击空白处取消选择，按住左键拖动空白处可旋转视角并保留选择。

| 视口操作 | 未选中物体 | 已选中模型 |
| --- | --- | --- |
| 滚轮 | 拉近或拉远视角 | 等比缩放模型 |
| `WASD` | 移动相机 | 沿地面移动模型 |
| 左键拖动模型 | 选中并移动 | 自由移动 |
| 左键拖动箭头或轴标签 | — | 只沿世界坐标 X（红）、Y（绿）、Z（蓝）中的一条轴移动 |

编辑时模型重力暂停。点击 **Save** 保存修改，再按 `F5` 退出编辑模式，恢复原视角和重力。Player 出生点受地形约束，移动时会同步更新物理胶囊。有地形时，选择 **Edit Tool → Locate Player** 可以直接左键点击地形设置出生点。此工具下，`WASD` 平移相机，滚轮缩放视角，按住右键拖动调整视角。

#### 在地形上摆放 SBFRES 模型

打开带地形的场景，按 `F5` 并选择 **Edit Tool → Place SBFRES Models**。中键拖动或 `Shift` 加左键拖动可平移场景，右键拖动可旋转视角，滚轮缩放。也可以在 Inspector 中切换俯视图。

把 `.sbfres` 或 `.bfres` 模型从文件管理器拖到地形上。模型底部会对准落点，贴图包可与模型放在同一目录。选中一批模型后，用 **Count**、**Radius (m)** 和 **Scale** 设置数量、圆形范围和缩放，再点 **Apply layout**。青色圆环是排布范围。**Randomize** 会重新生成位置和朝向，**Pick center on terrain** 可指定批次中心。点击地面上的模型底部或输入 **Instance** 编号，点 **Move instance** 后可精确重摆单个实例。

布置时会用包围盒的水平外接圆预留间距。如果范围太小或地形有缺口，Inspector 会显示实际摆放数量。导入模型优先使用原生 LOD，缺失的远景级别会尝试生成简化网格。点击 **Save** 会把每个实例的坐标和朝向保存到场景旁的 `<场景名>.placements.yml`，重开 `.scene` 即可恢复。

#### 桌面手柄控制

用 USB 或蓝牙连接手柄，打开 `scenes/game.scene` 并让游戏窗口保持焦点。程序会自动读取 GLFW 识别的第一只标准手柄。

| 动作 | Xbox | PlayStation |
| --- | --- | --- |
| 移动 | 左摇杆 | 左摇杆 |
| 转动视角 | 右摇杆 | 右摇杆 |
| 跳跃 | A | × |
| Q 弧形剑气 | X | □ |
| W 棱光护盾 | LB | L1 |
| E 炽焰爆破 | B | ○ |
| R 奥术迸发 | Y | △ |

左摇杆推得越远，角色移动越快。在右键点地移动时推动左摇杆，会取消原来的目的地。

#### 初始化与渲染流程

程序启动后会创建一个不使用 OpenGL 上下文的 GLFW 窗口，并初始化 Vulkan 实例、交换链、
渲染管线以及 vertex/index buffer。

现有 3D 场景的渲染顺序如下：

1. 场景先绘制到离屏颜色/深度目标。
2. 水面在第二阶段采样离屏场景颜色，完成屏幕空间近似的反射、折射与透明混合。
3. 水面和 Dear ImGui 主界面在同一个 Vulkan render pass 中绘制。
4. 最终结果复制到交换链。

#### 模型与材质加载

`loadModelMesh()` 会将 FBX 中的所有网格合并为一个 32 位索引网格，并处理：

- 节点变换、三角化和平滑法线生成
- 首个 UV 通道、顶点颜色和材质信息读取
- FBX 原始节点层级保留，供右侧 Model Hierarchy 面板展示
- 骨骼、绑定影响、动画 Clip/Channel 和 Position/Rotation/Scale 关键帧读取
- 每个顶点最多保留 4 个骨骼影响；每帧只对动画模型自身的顶点区间执行 CPU 蒙皮和局部缓冲上传，不复制地形等静态场景数据
- 模型实例之间使用独立的骨骼/Clip 索引范围，重复导入同一个动画模型也会分别播放

没有 UV 的顶点会使用 `(0, 0)`。每个材质对应一个绘制分段，材质纹理不可用时使用其
Base Color/Diffuse 颜色。渲染器会根据模型包围盒自动居中缩放，并启用深度测试和基于
法线的基础光照。

模型纹理的加载规则如下：

- 优先使用 FBX 中的 Base Color/Diffuse 纹理。
- 没有嵌入纹理时，按材质名从 `assets/models/tex/<material>-diffuse.png` 加载。
- 默认图片不存在或无法加载时，使用 FBX 中的材质颜色和顶点颜色。
- Normal 和 Specular 贴图沿用 `<material>-diffuse` 的目录与文件名，将 `diffuse` 替换为
  `normal` 或 `specular`。
- Normal 缺失时绑定平坦法线回退贴图；Specular 缺失时绑定白色回退贴图。

#### Model Hierarchy 与节点编辑

右侧面板显示 FBX 内部节点树。节点可以选中，3D 视图会为该节点及其子节点整体显示黄色
AABB 立方体边框；节点本身显示其直接 Mesh 数量，但不会再额外展开 `Mesh 0` 子项。

选中 `rootnode` 或带直接 Mesh 的命名节点后，可以在左侧 Selected Node 区域编辑：

- Transform：节点的位置、绕自身模型坐标系 X/Y/Z 轴的旋转和缩放
- `Render Enabled`：隐藏当前节点及其子节点的全部场景渲染
- 节点旋转动画：设置初始角度和角速度

`rootnode` 的变换作用于整个导入模型；工具栏中的 `Add Sun` 会创建一个独立的 Sun 场景对象，
其变换只作用于 Sun，不会移动其他模型。`MeshPart` 仅是该 Mesh 的材质绘制分段，不保存独立
Transform。

节点的变换参数、渲染开关和动画状态会保存到当前 `.scene` 文件。已启用的节点动画会在
切换选择后继续运行，嵌套节点按层级坐标系叠加。

#### Node Material 与 Resource Manager

Selected Node 区域的 Node Material 可以为当前节点及其子节点绑定已有 Material，或创建
独立 Material。Material 支持：

- 名称、Base Color，以及 Base Color/Normal/Specular 纹理
- Metallic、Roughness、Opacity
- Opaque/Alpha/Additive/Multiply 混合
- 深度写入和双面渲染

新建 Material 与 Node 绑定会保存为 `material`、`material_textures` 和 `node_material`
配置。

页面底部的 Resource Manager 会在桌面可执行文件旁创建 `resource/`，通常是 `build/resource/`。

- 点击 **New Folder** 在当前目录新建文件夹，双击文件夹进入，点击 **Up** 返回上级。
- 将系统文件拖到左侧列表或某个文件夹行，会复制到对应目录。在面板内将文件拖到文件夹行或 **Up**，会移动该文件。同名文件会保留并显示提示。
- 从 Resource Manager 拖入模型时，编辑器读取 `assets/collider-defaults.yml` 中按小写文件名配置的初始值。未配置的模型使用开启重力的 Box，有地形时会落到地面。
- 按 **F5** 选中模型根节点，在 **Inspector → Collision → Collider Type** 选择碰撞体。勾选 **Show Collider** 可查看当前选中模型的绿色线框。线框会透过表面显示背面的边，开关只影响编辑器显示。
- **None** 关闭碰撞。**Box**、**Sphere** 和 **Capsule** 按模型边界自动适配。只有 Box 提供 **Use Gravity**。**Character Capsule** 用于参与角色交互的对象，可以单独设置半径和高度。
- **Convex Hull** 用一个凸包包住模型。**Compound** 为各个可见网格节点分别生成凸包。无法构成凸包时使用有最小厚度的盒体。需要保留洞口、拱门和凹面时，选择 **Triangle Mesh**，它使用可见网格的静态三角面。
- 按 **Ctrl+S** 时，每个模型实例的碰撞配置按根节点 ID 写入同目录的 `<场景名>.collisions.yml`。复制场景时请带上该文件。旧场景的 `node_gravity` 与 `node_capsule` 仍可读取，并在下次保存时迁移。
- 单击 `.sbfres` 或 `.bfres` 模型，在右侧预览。可以切换模型、左键拖动环绕、滚轮缩放。将同名 `.Tex` 贴图包和 `_Animation` 骨骼动画包放在模型同一目录，即可自动加载。
- 单击独立骨骼动画包，可使用同目录的配套模型预览，也可从下拉框选择其他模型。动画支持切换片段、播放、暂停、循环、调速和时间轴定位。

#### Particle System

右侧 Scene Objects 面板的 `Create Particle System` 会创建一个绑定 Particle System
组件的 GameObject。只有选中这个对象时，左侧才会显示粒子调试面板。

每个对象独立维护粒子模拟、纹理和参数：生命周期与运动在 CPU 上维护，粒子在 GPU 上以
批量 camera-facing billboard 绘制。面板支持调整：

- 基础状态：GameObject Transform、Enabled、Play on awake、Looping、最大粒子数、发射速率和持续时间
- 初始状态：初始生命周期/速度及随机度、重力、初始/结束尺寸、颜色和旋转速度
- 发射形状：Point、Sphere、Cone，以及方向、扩散角和半径
- 混合与纹理：Alpha/Additive 混合，以及 PNG/JPG 等 `stb_image` 支持的 RGBA 纹理

纹理颜色及透明度会与粒子的生命周期颜色相乘；未设置或加载失败时使用程序化软圆形回退。
`Play`、`Stop`、`Restart` 控制当前组件，纹理路径和参数会按对象 ID 自动保存到
`vulkcore.ini` 的 `particle_system_object` 记录中。粒子位置使用组件的局部归一化场景坐标，
默认在 GameObject 原点上方生成一束向上的火花。

#### 特效编辑器

Windows 在主编辑器选择 `Tools → Effect Editor (Browser)...`，或双击 [start.cmd](tools/vfx-studio/start.cmd) 在浏览器中打开特效编辑器。需要 Node.js 22 或更新版本及 npm，首次启动会自动安装依赖。macOS 使用顶部的 `Effects` 标签。

特效编辑器支持粒子、网格、拖尾、灯光和后处理，可通过时间轴、曲线和自定义 GLSL 制作特效。可导出供 Three.js 播放的效果包，或导出交给 VulkCore 的 Vulkan 渲染器实时播放的 `.vfx3d` 资源。详见 [特效编辑器](docs/vfx_editor.md)。

#### 坐标路网

`scenes/game.scene` 通过 `terrain_road_layout "../assets/road_layouts/game.yml"` 引用道路布局。该记录接受相对于场景的 YAML 文件路径，也可引用包含多个 YAML 分区的目录。加载器读取 `Rails` 中 `UnitConfigName` 为 `NavigationMeshRoad` 的条目，用 `RailPoints[].Translate` 的 X、Z 作为世界坐标。相邻道路用相同的坐标连接路口。

`game` 使用按当前地形和水域布置的贝塞尔曲线。主路穿过出生点，沿平原和山脚展开，支路连接湖岸与高地。开启 `terrain_meadow_shading` 后，着色器将到道路边缘的距离转换成草甸覆盖值，复用 `anime_meadow` 的沙土、车辙、碎石和草缘绘制逻辑。道路直接绘制在地形上。草叶、花丛、岩石和树林按同一套路网避让。

`Width` 单位为米，默认 4.8 m。`RailType` 可用 `Linear` 或 `Bezier`，后者的 `ControlPoints` 是相对于当前点的入向、出向偏移。缺少控制点时，该段仍可沿节点连线铺设。`IsClosed: true` 会接通首尾。编辑布局后重新打开场景即可看到变化。

#### 地形道路笔刷

打开包含地形且未指定坐标路网的场景后按 `F5` 进入编辑模式，从 **Edit Tool** 选择 **Road Brush**。在右侧面板选择黄土路（`Ochre dirt`）、碎石、石板或橡皮擦，并设置以米为单位的笔刷半径。黄土路的半径沿笔画连续变化，幅度在设定半径的 ±22% 内。`View` 可切换透视和正交俯视，两种视角共用同一份道路数据。

在视口内按住左键拖动绘制，按住右键拖动环绕相机，用 `WASD` 平移，滚轮缩放。选择黄土路时，`Ochre dirt mix` 可实时调整场景内所有黄土路的路心占比（默认 80%），路肩保留更多原地表。点击 `Save` 将道路及占比写入当前 `.scene` 文件。需要移动物体时，从 `Edit Tool` 切换到 `Select / Transform`。

#### PhysX 地形与 Player 物理

加载包含 BOTW Terrain 和 Player 的游戏场景时，每个渲染地形 Chunk 会同时烘焙为 PhysX
静态三角网格。每 Chunk 的 AABB 与网格内部 BVH 用于分级碰撞粗筛，Player 使用 1.58 m 高的
动态胶囊碰撞体。场景可通过 `player_model_resource "path/to/model.glb"` 指定 Player 外观；
FBX/GLB 等导入模型会自动按碰撞体高度缩放、脚底对齐，并让完整节点层级与骨骼动画跟随
Player 移动。未设置该字段时继续显示程序化胶囊，也可以在 Assets 的模型 Inspector 中用
`Set as Player Model` / `Use Player Capsule` 切换并保存到当前场景。
物理场景以 60 Hz 固定步长运行，开启连续碰撞检测（CCD），当前实现包含：

- PhysX 重力、地形接触、脚底高摩擦材质和穿透修正
- 桌面端 `scenes/game.scene` 使用右键点击地面或小地图发出移动指令。角色平滑转向并跑向选点，接近目标时减速停下。再次点击会更新目标。手绘短剑落向目标，剑尖朝下，地面泛起淡金色弧光，随后一起淡出。小地图用金色菱形标出落点。
- 右键点击敌人会锁定并自动追击，进入近战距离后连续普攻。按 `E` 穿过敌人后会先收势约 0.13 秒，再自动追击或普攻。冲刺途中可以右键换目标。右键点地、点小地图或推动左摇杆可取消自动攻击。
- 营地里的 Bokoblin 在 11 米内发现玩家，开始追击后可跟随到相距 16 米，玩家离其驻点超过 20 米时返回。默认碰撞半径为 0.68 米，追击和返回时会尝试绕开同伴。两个原始大小的守卫之间预留约 0.44 米的额外间距。
- 移动播放 Player 的 `Run1` 循环。移动速度从动画触地脚骨反推，由每个固定物理步的落脚摩擦冲量推进。
- 在桌面端 `game.scene` 中，左键单击使亚索朝当前方向挥剑，按住左键拖动仍可转动镜头。普攻和成功施放的 Q、W、E、R 会播放音效和英文语音。普攻只触发挥剑动作与声音。
- 亚索连续待机 1 秒后播放一次收刀声，30 秒后随笑话、嘲讽、笑声动作播放对应声音。移动或攻击会打断待机声音。音频位于 `assets/audio/yasuo/high_noon/`，普攻、Q 和收刀使用基础版素材，不含舞蹈口琴曲。
- 落地时按 `Space` 立刻沿移动方向冲刺，原地按键则沿当前朝向冲刺。青色残影每隔 0.07 秒记录一次玩家姿势并在 0.3 秒内淡出。按 `J` 跳跃。
- 在 `game.scene` 出生后直接按 `Q`，可试斩前方右侧的路边树。亚索播放 `Spell1C`，在 0.22 秒后沿施法朝向发出宽 9.2 米的弧形剑气，以每秒 29 米的速度飞行约 25 米。敌人被击飞后仍可按 `R` 追击最近的空中目标，播放 `Spell4`。
- 剑气沿飞行轨迹切开树干、带碰撞的草地岩石和普通静态模型。嵌入地面的岩石底座保留静态碰撞，上半块按切割形状生成 PhysX 凸包刚体，受剑气偏心冲量、重力和地面摩擦影响，翻滚落地。树干和普通模型沿用翻落动画，重力模型保留下半截的碰撞。切割仅在本次游玩中有效，回到场景编辑模式或重载即可复原。天裂和地裂随技能淡出，地形高度保持不变。
- 在 `tools/vfx-studio` 运行 `node_modules/.bin/tsx scripts/sword-wave.ts` 可重建 `assets/effects/player/sword-wave.vfx3d`。调整弧线时同步修改 `include/vulkcore/Gameplay/SwordWave.hpp` 的判定参数。Windows 下可在项目根目录运行 `build\windows\Release\vulkcore.exe --scene scenes/game.scene --cast-q --capture-frame 0 0.52 1280 720 build/q.png` 截取开局施法后 0.52 秒的画面。
- `game.scene` 中的 5 只提莫（`assets/models/local/teemo/teemo.glb`）在玩家出生点周围 5–14 米随机出现。它们从当前位置选择新路线，首次在 5–25 秒内各自放下 `teemo_mushroom.glb` 蘑菇，之后每隔 120 秒放一次。未触发的蘑菇保留 10 分钟；蘑菇模型通过场景的 `mushroom_model_resource` 指定。
- 踩中蘑菇会引爆孢子，使移动速度降低 40%，持续 3 秒。连续触发会刷新持续时间，跳过蘑菇可以避开。减速期间角色脚下有绿色光环。
- 游戏视口右下角默认显示小地图，按 `M` 显示或隐藏。地图显示地形起伏和水域。带坐标路网的场景会跟随玩家，金色粗线表示主路，浅色细线表示支路。将鼠标移到地图上滚动滚轮可以缩放，缩到最小时可查看全图。
- 动态刚体位置/速度同步到 Player 渲染节点和相机目标
- Player Inspector 中的落地状态与实时速度信息

当前地形碰撞使用渲染网格精度；物理材质、碰撞层、触发器、接触事件和通用刚体组件仍属于后续扩展。

在 `terrain/` 下提供 `.mate` 材质瓦片。底色可直接从 `source/Terrain.Tex.sbfres` 解码，也可按材质 ID 从 `materials/` 载入原创 PNG。只有材质资源齐全的瓦片参与绘制。映射表格式和限制见[地形材质说明](docs/06-botw-terrain-textures.md)。

#### BOTW 风格草地、LOD 与踩踏

[game 场景](scenes/game.scene) 通过 `terrain_meadow_shading 1` 启用 [anime-meadow](assets/anime_meadow/LICENSE.txt) 的草地配色、风场、岩面笔触和基于深度的光束与调色。地形仍从分块高度图、材质和草图取样，山体沿用原网格。桌面端在 18–29 米间从弯曲草叶过渡到每簇六个三角形的中景草，再于 65–96 米间淡出。远处林带是按草图散布的装饰，120–215 米间渐入，910–1280 米间渐出，不参与碰撞。树冠光束使用附近的实际树木。太阳、雾和 HDR 参数独立保存在场景文件中。

将 `terrain_meadow_shading` 设为 `0` 或省略该项即可使用原有着色方式。草地实例按相机位置增量更新。近景用四段弯曲叶片网格和 `GrassAlb`，中景每株用一张面向相机的 `GrassCrossAlb` 草片。
两级在 30–40 个地形单位间交接，草片在 65–96 个单位间淡出。镜头俯角超过 45° 后逐渐减少草片，达到 60° 时停止绘制。
两级草地使用每个区块三张随机旋转的 `GrassCoverAlb` 遮罩，草叶保留风动和踩踏。

`assets/terrain/source/` 保存配对的地形档案。只有地形根目录 `terrain_grass/` 下有 `.grass.extm` 且草高大于零的位置才生成草，草高和底色取自瓦片。
目录布局与实现细节见 [BOTW 风格草地技术方案](docs/07-botw-grass.md)。

#### 草原树木

`game.scene` 的 20 棵自动布置树使用 `forest_species` 引用 `../assets/anime_meadow/meadow.yml`。`clearing_0` 到 `clearing_7` 对应参考草原空地上的八棵树，编号从 0 开始。当前选用两棵绿叶树和一棵金叶树作为模板。`game.placements.yml` 里的三棵手工摆放树复用 `clearing_0`，坐标以树干根部为准。其他场景仍可引用 SBFRES 树种。

每种模板沿用参考场景的树干、枝条、叶簇和 `leaves.png`。近处绘制完整树冠，38–165 米间逐步减少叶簇并扩大剩余叶片，远处保留约 16% 的叶簇。主画面和阴影使用相同的树木变换及叶簇密度。山坡上的远景林带仍由地形分块管理，使用参考场景的阔叶树和针叶树轮廓及配色。

#### 灌木、石头和花丛

`game` 同时开启 `terrain_meadow_shading 1` 和 `terrain_details 1` 时，[地形细节生成器](src/Terrain/MeadowDetails.cpp) 从 `assets/anime_meadow` 读取参考空地的石组和五种花，调用原有生成器获得灌木枝叶。以出生点向世界 −Z 方向 14 米处为空地中心，每 60 米划分一个区域。周边区域按坐标旋转并调整植被分布，重新采样草图、渲染地表高度、坡度和水面。花丛沿实际路肩补植，树下灌木跟随自动和手工布置的树木。原有岸边植物、落叶和路面碎石保留。

相机移动时只更新附近区域。近景花瓣和远景花盘共用根部、颜色、风和角色交互，35–48 米间淡出。灌木在 48–64 米间淡出，石头根据大小在最远 78 米处淡出。碰撞单独跟随玩家所在的 8 米网格，加载网格中心 28 米内、高度参数至少 0.16 米的石头。相同形状的石头共用 PhysX 三角网格，花、灌木和小碎石可以穿过。

#### 蝴蝶、飞鸟与飘落物

在 `game` 中，草原细节还会载入 [参考场景](scenes/anime_meadow.scene) 的蝶翼、鸟群、光点和飘落物。每块空地沿用 17 处蝴蝶停靠点，实际数量随花朵的地表筛选变化。蝴蝶与花朵共用[花茎摆动](shaders/src/field_bloom.glsl)，蓝绿色蝴蝶的尾迹沿[同一条飞行轨迹](shaders/src/field_flight.glsl)回溯。每群 7 只飞鸟沿固定的世界坐标盘旋，飞行高度根据航线附近的地形确定。

相机前方 24 米见方的区域内循环飘过 21 片叶子、16 片花瓣、9 枚飞籽与 84 个花粉光点。近处的树冠还会飘落与自身叶色相同的树叶。相机跨越 8 米网格时，[地形细节生成器](src/Terrain/MeadowDetails.cpp) 更新周围的地形和水面高度。[飘落物着色器](shaders/src/field_drift.vert) 在网格上插值，每帧计算旋转、随风漂移和淡入淡出。

#### Material Shaders 与水面预设

Material Shaders 区域可以为当前 Material 分别选择 Vertex、Tessellation Control、
Tessellation Evaluation、Geometry、Fragment 和 Compute Shader。

- 未选择的 graphics stage 自动回退到默认 Shader，因此绑定同一 Material 的节点共享 Shader。
- 相同的 Shader/Material 状态会共享 Vulkan graphics pipeline。
- Compute Shader 会为该 Material 创建并校验独立的 compute pipeline，但当前模型 render pass
  不会自动 dispatch；compute 阶段需要额外的 storage buffer/image 资源绑定。

Shader 选择来自 `build/shaders` 中的 SPIR-V 文件。新增 GLSL 文件后重新构建，即可出现在
对应下拉框中。自定义 graphics Shader 需要遵守当前顶点输入、descriptor set `0` 的
UBO/纹理绑定以及 `MaterialPushConstants` 接口。

Material Shaders 提供两个水面预设：

- `Apply water shader`：使用波浪位移、法线扰动和 Fresnel 高光。
- `Apply flowing water`：额外按照参考工程的 flow-map 思路移动 UV，并使用程序化 flow field
  作为当前单纹理布局下的 fallback。

水面 Material 的 Water Flow 配置可以调整 UV 流向（+X/+Y）、流速、流动强度、扰动、波浪
尺度和波高。这些参数随 Material 保存，并由绑定该 Material 的节点共享。

#### Shader Demo Lab

左侧 `Shader Demo Lab` 是参考项目的统一演示入口。

`Screen-space demo` 支持以下效果：

- 纹理与雾效：Render-to-Texture、Fog
- 模糊与光照：Box Blur、Median、Kuwahara、Bloom、SSAO
- 运动与空间效果：Motion Blur、Chromatic Aberration、Screen-space Reflection/Refraction、
  Outlining、Depth of Field
- 风格化与调色：Posterization、Pixelization、Sharpen、Dilation、Film Grain、LUT、Gamma Correction
- 深度缓冲：Deferred Depth/Edge buffer

`Demo strength`、`Demo parameter` 和 Split View 可实时对比效果。所有演示都在现有离屏
颜色/深度目标上使用标准 fullscreen triangle，不改变水面、粒子和 ImGui 的绘制顺序。

选中任意导入网格节点后，`Surface shader preset` 可演示：

- 基础材质：Texturing/Blinn-Phong、Unlit、Diffuse、Fresnel、Rim、Cel、Specular
- 几何与法线：Normal Mapping、Normal/Position Buffer
- 水面效果：Water Reflection/Refraction、Flow Mapping、Foam

水面 shader 继续走现有的第二阶段材质路径；Foam 通过共享的离屏深度采样生成岸边泡沫。
新增 shader 遵守同一 descriptor set `0` 与 `MaterialPushConstants` ABI，CMake 会自动编译
并显示在材质 shader 列表中。

## 常见问题

如果启动时提示 `Vulkan is not supported` 或 `No Vulkan-capable physical device`，说明编译
依赖已找到，但当前系统没有可用的 Vulkan 驱动或 MoltenVK/Metal 运行环境。
