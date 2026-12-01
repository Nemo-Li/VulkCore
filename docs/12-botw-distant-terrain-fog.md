# BOTW 风格远山与环境雾

## 原版数据与校准目标

参考画面是 `01007ef00011e000_2026-11-25_23-33-16-240.png`，画面中的游戏时间为 14:55。火山顶和山腰呈蓝灰色，岩石和阳面亮纹的反差随距离减弱，山脊及大块坡面仍然可辨。原版天空在山脊后方更明亮，谷地有偏灰绿的薄雾。校准选取火山上部的坡面颜色与亮度起伏，并另外检查天空和中、近景。

本地 `TitleBG.pack` 的 `WorldMgr/normal.bwinfo` 以 AAMP 保存环境参数。按 AAMP 字段哈希读取到 207 个同时包含 `FogColor` 和 `Exposure` 的配置对象，带有 `FogStart`、`FogEnd`、`YFogColor` 和 `YFogStart`，静态对象另有 `YFogEnd`。这些字段提供了将距离雾、高度雾与曝光分别控制的依据。截图对应的区域、天气和时段插值参数尚未确定，因此下文预设按截图中的远山颜色与反差校准，属于 VulkCore 对这种环境配置方式的实现。

## 场景配置

`scenes/game.scene` 启用以下预设。距离与高度以归一化前的世界单位计，颜色为 0 至 1 的线性 RGB。

```text
distance_fog 150 2400 0.88 0.66 0.74 0.80 0.24 0.42 0.70
environment_fog 380 4500 0.58 0.22 0.30 0.39 45 290 0.24 0.32 0.39 0.36
```

| `environment_fog` 字段顺序 | 游戏场景值 | 作用 |
| --- | --- | --- |
| 起始距离、结束距离、最大权重 | `380 4500 0.58` | 从 380 米起平滑加深距离雾，4500 米达到最大权重，仍保留 42% 的原表面光照 |
| 距离雾 RGB | `0.22 0.30 0.39` | 用低饱和的灰蓝色衔接近景和远山 |
| 底部高度、顶部高度、最大权重 | `45 290 0.24` | 在 45 米以下达到最高的高度雾权重，至 290 米逐渐消失 |
| 高度雾 RGB | `0.32 0.39 0.36` | 让中距离低地呈灰绿色，与山脊的冷蓝色形成层次 |

桌面场景编辑器的 **Environment → Environment Fog → Far terrain RGB** 可拖动或输入 0 到 1 的线性 R、G、B 数值，也可点击色块选色。数值每帧更新到渲染器，保存场景时写回 `environment_fog`。同一面板的 **Distance range** 和 **Distance opacity** 分别调整雾效的距离范围和最大权重。 [游戏场景](../scenes/game.scene)

## 着色与合成

着色器从相机到表面计算世界空间距离 `d`，由视线还原片元海拔 `y`。距离权重 `D` 由 `smoothstep(start, end, d)` 乘最大距离雾权重得到。高度权重 `H` 随海拔下降而增加，并在距离范围前 40% 内平滑进入。两层在线性空间合成。

```glsl
C = mix(mix(C_lit, heightColor, H), distanceColor, D);
T = (1.0 - H) * (1.0 - D);
L = heightColor * H * (1.0 - D) + distanceColor * D;
C = C_lit * T + L;
```

`C_lit` 来自地形贴图、法线和场景光照。在没有高度雾的山坡上，距离雾达到最大权重后仍保留 42% 的原表面光照差。暗沟、亮岩和雪线保持可辨，低地的灰绿雾色随距离渐渐混入灰蓝色。贴地漂移的浮雾继续在最后合成。地形、基础材质、草地和水面使用同一套雾透射率与入散射计算，山脚的地形和水面沿距离平滑衔接。 [共享雾着色器](../shaders/src/scene_fog.glsl)

## 场景记录与兼容决策

使用独立的 `environment_fog` 记录覆盖地表距离雾。现有 `distance_fog` 可供旧地表雾路径和可选的贴图天空使用。加载时校验颜色、权重和两个范围的次序，场景缺少新记录时沿用原来的散射或地形默认薄雾。帧 UBO 复用原来预留的三个 `vec4`，保留其后阴影、草地与特效光数据的字节偏移。 [场景加载与保存](../src/Renderer/RendererScene.cpp) · [帧 UBO](../include/vulkcore/Renderer/UniformBuffer.hpp)

## 初版预设的固定机位复现

下列截图和数据记录的是初版校准。从项目根目录构建并截图，将下列内容保存到 `build/botw-fog-check/before.scene`。复制为 `after.scene` 后，将 `distance_fog` 替换为上方预设中的记录，并加入初版记录 `environment_fog 300 3200 0.93 0.15 0.37 0.64 45 290 0.24 0.32 0.39 0.36`。

```text
skybox 1 ""
terrain_resource "../../assets/terrain"
terrain_road_layout "../../assets/road_layouts/game.yml"
water_resource "../../assets/terrain/terrain_water"
grass_settings 1 ""
player_present 0
sun_present 0
camera_position -0.158 -0.035 0.210
effect_camera 0.23 -0.105 -0.65 0 1 0 53 1.7777778
distance_fog 150 2400 0.88 0.38 0.58 0.84 0.24 0.42 0.70
floating_mist 0.34
ambient_color 0.84 0.91 0.99
ambient_intensity 0.94
sun_light_direction 0.306750596 0.613501191 0.727681518
sun_light_color 0.91 0.88 0.83
sun_light_intensity 2.013
```

```powershell
cmake --build build/windows --config Release --target VulkCore
build/windows/Release/vulkcore.exe --scene build/botw-fog-check/before.scene --capture-frame 0 0 1920 1080 build/botw-fog-check/before.png --hide-ui
build/windows/Release/vulkcore.exe --scene build/botw-fog-check/after.scene --capture-frame 0 0 1920 1080 build/botw-fog-check/after.png --hide-ui
```

项目两张图采用同一机位、相同分辨率请求和固定云雾时间。 [修改前](../build/botw-fog-check/before.png) · [修改后](../build/botw-fog-check/after.png)

| 火山上坡截图样本 | 平均 RGB（8 位） | 亮度标准差 |
| --- | --- | --- |
| VulkCore 修改前 | `(122.7, 129.9, 153.5)` | 11.9 |
| VulkCore 修改后 | `(101.1, 145.4, 186.3)` | 4.0 |
| BOTW 参考 | `(101.0, 146.3, 186.7)` | 3.3 |

项目样本为两张图的同一矩形 `(1250, 326) 到 (1365, 390)`，原版选取相近坡面 `(1408, 254) 到 (1505, 315)`。坐标以截图左上角为原点，右下角为开边界。对 8 位 RGB 按 `0.2126R + 0.7152G + 0.0722B` 计算显示亮度指标。修改后样本平均 RGB 各通道与参考相差约 1 级以内，坡面内部的亮度起伏降到接近参考的水平。原版截图的天空在采样点仍高约 12 级，机位、植被覆盖与地形构图也存在差异，因此校准结果适用于这组远山样本与相近光照下的观感。
