# 特效编辑器

## 启动

Windows 安装 Node.js 22 或更新版本及 npm 后，在主编辑器选择 `Tools → Effect Editor (Browser)...`，也可直接双击 [start.cmd](../tools/vfx-studio/start.cmd)。启动脚本首次运行会联网安装依赖，随后启动本机服务并打开默认浏览器。使用期间请保留终端窗口。若浏览器没有自动打开，将终端显示的 `Local` 地址复制到支持 WebGL 2 的浏览器中。直接双击 `index.html` 无法加载编辑器模块。

macOS 在主编辑器选择顶部 `Effects` 标签。CMake 使用 Node.js 和 npm 构建页面，放在构建目录的 `vfx-studio/site/`。

各桌面平台也可以从仓库根目录手动启动同一编辑器。安装依赖时使用锁文件，后续只需运行 `npm run dev`。

```bash
cd tools/vfx-studio
npm ci
npm run dev
```

## 制作

从八套可编辑预设开始，或新建项目。图层支持粒子、网格、拖尾、点光源和后处理。图层可以复制、删除、排序、启停和单独预览。右侧资源库可导入 PNG、JPEG、WebP 和静态 GLB，GLB 使用默认场景的静态几何。顶部的打开按钮可载入 `.ignis.json` 或 `.ignis.zip`。可在 Shader 工作台导入或编写 GLSL ES 3.00，编译成功后应用到粒子、网格和后处理图层。

左侧检查器管理图层属性、材质与全局渲染参数。点击参数旁的菱形按钮打开曲线编辑器，双击增加关键帧，拖动调整，右键删除。支持线性、平滑和阶梯插值。时间轴支持逐帧、循环、倍速、拖动定位与裁切。`W`、`E`、`R` 切换变换工具，`F` 重置视角，空格暂停或继续。项目库自动保存，`保存` 另存自包含的 `.ignis.json`。长度以米计，时间以秒计，Y 轴向上。

在草甸中制作风系技能时，可导入 [草甸风切项目](examples/meadow-wind/meadow-wind.ignis.json)。[渲染拆解与制作方案](21-anime-meadow.md) 说明了图层、GLSL、颜色空间以及预览和 Vulkan 输出的差异。

## 在 VulkCore 场景中播放

1. 在特效编辑器点击 `导出 Vulkan 特效`，得到一个 `.vfx3d` 文件。
2. 回到主编辑器的场景工具栏，点击 `Import Realtime Effect...` 并选择该文件。场景会按照导出时特效视口的视角和画面占比取景，并把预览中心对准场景视口中央。未记录预览相机的早期 `.vfx3d` 使用特效编辑器的默认视角。
3. 在 Inspector 调整位置、旋转、缩放、自动播放和循环。已导入的特效可用 `Frame Effect` 重新取景，也可用 `Return to Scene Camera` 返回先前视角。拖动视口可环绕观察，在普通预览模式下滚轮可缩放相机。使用 `Replay` 和 `Stop` 验证播放。点击 `Save` 可保存对象设置和自由相机的构图；使用玩家或过场相机时，特效取景只在编辑时生效。发布时将 `.vfx3d` 和引用它的 `.scene` 一起携带。

运行时可调用 `Renderer::playRealtimeEffect(nodeId, worldPosition)` 和 `Renderer::stopRealtimeEffect(nodeId)`。省略 `worldPosition` 时使用场景保存的位置。每次播放从时间轴起点开始，位置覆写仅作用于这次播放。引擎将编辑器的 Y 向上坐标转换到场景的向上方向。

`game.scene` 直接引用 `assets/effects/player/` 下的四个特效包。为 `realtime_effect` 记录追加 `skill Q 0.7 0.08 0` 可绑定技能键，依次指定按键、向前偏移（米）、向上偏移（米）和是否跟随角色（`0` 或 `1`）。技能特效在按下时从头播放一次。对不跟随角色的特效，可再追加 `travel 12 0.25`，表示等待 0.25 秒后沿施法朝向以 12 米每秒移动。编辑器中的 `Replay` 在对象位置播放。

西部牛仔亚索 Q3 使用 CommunityDragon 16.23 的 `Yasuo_Skin01_Q_wind_mis` 相关贴图，其中通用贴图和色带在 `base/particles/`，皮肤专属风带、枪口闪光和碎片在 `skin01/particles/`。原始 PNG 位于 `assets/textures/vfx/yasuo/high_noon/`。使用 [皮肤资源目录](https://raw.communitydragon.org/16.23/game/assets/characters/yasuo/skins/skin01/particles/) 和 [通用资源目录](https://raw.communitydragon.org/16.23/game/assets/characters/yasuo/skins/base/particles/) 可核对来源。

在 `tools/vfx-studio/` 运行以下命令生成可编辑项目。打开生成文件并使用 `导出 Vulkan 特效`，保存为 `assets/effects/player/yasuo_high_noon_q3.vfx3d` 即可更新游戏特效。

```bash
npx tsx scripts/yasuo-high-noon-q3.ts /tmp/yasuo-high-noon-q3.ignis.json
```

文件内含源贴图转换出的 PNG、程序和 GLB 网格、粒子初始数据、生命周期曲线、属性关键帧及 SPIR-V。GPU 每帧求值粒子，拖尾随场景相机更新。场景深度用于遮挡与软交界，点光源影响默认材质、地形、草和水。扭曲、色差、闪光和自定义后处理在场景 HDR 颜色上运行。自定义后处理可在 Bloom 前或后执行。

场景的 HDR 配置决定全局 Bloom、曝光、抗锯齿和色彩输出。没有 HDR 配置的场景使用活跃特效包的 Bloom 强度、阈值和半径，由 VulkCore 的滤镜合成。编辑器的全局暗角与色差用于预览，运行时的局部色差可用后处理图层导出。自定义 GLSL 的 Vulkan 转换支持工作台约定的属性和 Uniform，每层最多四张自定义贴图和十四个自定义数值 Uniform。每帧最多处理八盏特效点光源，Bloom 前后各最多八个特效后处理图层。自定义后处理的 `texture(uEffectMask, uv)` 读取当前相机下实时计算的环形遮罩，可使用其 Alpha 通道。

打开含有旧版图集特效的场景时，引擎会跳过这些对象并在 Inspector 的 `Skipped resources` 中列出。要在场景中播放对应效果，可将原始 Effects 项目重新导出为 `.vfx3d`。

## 使用共享运行时

`导出效果` 先进行资源与 GPU Shader 验证并渲染预览，再打包 `.ignis.zip`。解压后使用静态 HTTP 服务打开 `index.html`，可旋转视角、暂停、重播和叠加实例。包内有 `effect.json`、本地 Shader、素材、运行时及类型声明。Three.js 游戏可通过 `VfxRuntime.preload()` 注册，调用 `play()` 放置实例，在帧循环中调用 `update(dt)` 和 `VfxRenderer.render()`。这样粒子、网格、拖尾、灯光与自定义后处理以与编辑器同一套代码求值。导出包的 README 提供完整接入方式。
