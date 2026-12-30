# Anime Meadow 渲染拆解与同风格技能特效制作

基于 VulkCore `e5245e9` 的 [anime_meadow.scene](../scenes/anime_meadow.scene)。第 1–4 节分析现有渲染路径。第 5 节给出可运行样例，第 6 节核对工具能力，第 7 节的改造尚未接入编辑器。

[拖动对照五组渲染结果](examples/meadow-wind/compare.html) · [打开可编辑风切项目](examples/meadow-wind/meadow-wind.ignis.json) · [查看完整 GLSL 和参数](../tools/vfx-studio/scripts/meadow-wind.ts) · [循环预览场景](examples/meadow-wind/meadow-wind.scene) · [Q 键释放场景](examples/meadow-wind/meadow-wind-q.scene)

![草原原始固定帧，天空、远山、树冠、草坡和土路](examples/meadow-wind/frames/base.png)

**判断主因要看尺度。** 从这个机位辨认整幅画，最有影响力的是材质着色、大气透视和最终调色。判定哪里是路、哪里有草、树梢有没有细碎叶形，则高度依赖控制图和轮廓贴图。叶簇、草叶、岩块的几何分布决定了光影能形成什么形状。若目标是把技能融进去，优先做清楚的运动轮廓、冷暖分色和受控的亮边，再引入需要美术精确控制的遮罩。

看路中央就能分辨这些分工。沙土和草色由 shader 画，路面范围来自 `cover.png`，车辙参照 `pathX(z)`，树荫来自阴影图和屏幕空间处理。

**按任务阅读**　[实测](#measurements) · [资源和贴图](#resources) · [材质 GLSL](#materials) · [光照与 HDR](#lighting) · [做一个技能](#skill) · [预览差异](#runtime) · [编辑器改造](#editor) · [验证](#validation)

<a id="measurements"></a>

## 1. 用固定机位分离 shader 与贴图的影响

在 macOS 的 Vulkan HDR 路径，使用默认出生点、种子 4711、进度 0、时间 1.25 s、960×540。先用原程序渲染，再把 shader 路径重定向到独立构建目录，逐项替换并用 `glslc -O` 编译，每次恢复基准。原程序、隔离版和重复基准三次 RGB 完全一致。验证层有未使用顶点属性等警告，未报告错误。

**表中数据描述该帧的差异范围。** 每像素取 8 位输出 RGB 三通道绝对差的最大值，达到 8 计为明显变化。平均差取全部 518,400 个像素三个通道的绝对差均值，单位为 0–255 色阶。不计 Alpha。阈值 8 是本次比较约定。不同项覆盖区域重叠，不能相加或换算成风格贡献率。排序还受画面占比影响，近看岩面或叶片会有不同结果。

| 每次只做表中改动 | 明显变化像素 | 平均差 | 最直接的视觉变化 |
|---|---:|---:|---|
| 跳过 [fieldAtmosphere](examples/meadow-wind/frames/no-air.png)，保留 `fieldResolve`、`fieldLens` | 68.50% | 11.466 | 右坡大片冷影变浅，树下和受光面之间的明暗关系改变 |
| 跳过 `fieldLens` | 62.26% | 10.042 | 画角提亮，峰值压缩消失 |
| 让 [inHaze 直接返回输入](examples/meadow-wind/frames/no-haze.png)，保留远山专用雾 | 52.41% | 10.597 | 中景树丛变浓、偏硬，层次向前挤 |
| 在 GPU 的 [coverAt 中清零 R](examples/meadow-wind/frames/no-road.png)，保留 G、B | 22.82% | 9.574 | 路面被草覆盖，地表和植被同时改变 |
| 仅把 `sunlit` 的暗、亮乘色替换为等亮度近似灰 0.2524、1.005536 | 21.62% | 2.041 | 阴影的蓝绿色倾向减弱，仍保留明暗层次 |
| 在 GPU 的 `coverAt` 中把 G、B 固定为 0.55、0.70，保留 R | 17.98% | 3.808 | 路径保留，草色变化和草高分布改变 |
| [取消叶片 Alpha 裁切](examples/meadow-wind/frames/no-cutout.png)，同时改显示和投影，保留其他孔隙规则 | 15.02% | 3.894 | 冠层边缘露出方形卡片，树影也变了 |
| 让 [草叶片元只用根色](examples/meadow-wind/frames/flat-grass.png)，保留几何、透光和阴影 | 11.73% | 2.658 | 花丛周围失去成片的亮尖，草地发平 |
| 草原地面、草、树和 `field_*` 的接收端 `sunVisibility` 固定为 1 | 9.24% | 3.574 | 物体投影减弱，其他大块流动阴影仍在 |
| 仅把可见叶片 RG 和网格岩石两张采样的 RGB 置 0.5，保留叶片 A 和投影材质 | 1.60% | 0.384 | 叶面碎色和岩面起伏减弱，远观仍可辨认树形 |
| 场景 Bloom 强度从 0.34 改成 0 | 0.00% | 0.024 | 有 22,196 个像素发生变化，最大差 5，全部低于上述阈值 |

最后一行只适用于没有技能的这张白天背景。亮度很高的技能会改变 Bloom 的输入。叶面与岩石那一行只测局部笔触，**没有移除叶片轮廓、道路控制图、天空云图或全部纹理**。两组覆盖图实验也只改了 GPU 取样，CPU 碰撞、高度和离线布局保持原样。

<a id="resources"></a>

## 2. 从场景文件走到像素

### 2.1 先分清两条草甸路径

[加载器](../src/Renderer/RendererScene.cpp#L1567) 发现地形目录中有 `meadow.yml` 且没有 `MainField.tscb` 时，依次执行 `Meadow::read`、`TerrainScene::generateMeadow`、`Meadow::populate`。[每帧 UBO](../src/Renderer/RendererResources.cpp#L1598) 将模式和尺度交给 [scene_frame.glsl](../shaders/src/scene_frame.glsl)。

| 场景 | `terrainStyle.x` | 地形、草与空气 |
|---|---:|---|
| `anime_meadow.scene` | +1 | 圆盘地形、共享覆盖图、循环草簇、以空地为中心的 `inHaze` |
| `game.scene` 且开启 `terrain_meadow_shading` | −1 | 分块地形、道路距离和草图，复用部分笔触与后期，许多材质转用 `applySceneFog` |
| 常规材质路径 | 0 | 不进入草甸专用 HDR 分支 |

`paintedTerrain()` 只识别负值，`meadowLightingEnabled()` 同时识别正负。分析本场景时应从 [shader_meadow_ground.frag](../shaders/src/shader_meadow_ground.frag)、[shader_grass_meadow.vert](../shaders/src/shader_grass_meadow.vert) 和 [meadow_air.glsl](../shaders/src/meadow_air.glsl) 入手。`meadow_shading.glsl` 中另一套亮度校准和 `game` 的草地 LOD 距离不适用于这里。

### 2.2 哪些数据在什么时候生成

- **离线**。[bake-meadow.mjs](../tools/bake-meadow.mjs) 将原型顶点、索引、实例属性写入 `field.bin`，并复制五张图。移植来源和许可见 [README](../README.md#anime-meadow-程序化草原) 与 [MIT 声明](../assets/anime_meadow/LICENSE.txt)。[读取器](../src/Terrain/Meadow.cpp#L110) 按顺序加载 15 层，包括岩石、草丛、远坡草、小花、近花与花盘、蝶翼、远山、林带、雾、石脚、瀑布、鸟群、闪点和飘落物。改随机种子不会重新生成这份二进制布局。
- **加载时**。[配置](../assets/anime_meadow/meadow.yml) 给出路宽 2.65 m、山高参数 8.5 m、树丛 23 组和相机角度。[圆盘网格](../src/Terrain/Terrain.cpp#L991) 分 144 个扇区，25 m 内为海拔 10 m 的平地，外圈间隔逐步放大，半径约 224.54 m。[地形函数](../src/Terrain/Meadow.cpp#L79) 用道路两侧的谷地权重、低频起伏和角向正弦叠加山脊。GPU 的 `landHeight` 要和它同步，否则根部会悬空。
- **树和灌木**。[MeadowTrees](../src/Terrain/MeadowTrees.cpp) 从树形和冠层体积生成木质网格与叶簇。默认有 143 株树、183 株灌木、38,264 个叶簇。顶点携带根、冠团偏移、叶簇中心及尺寸、法线与自遮蔽、线性颜色和随机种子。树冠的团块感在采样贴图前就已建立。
- **每帧**。CPU 更新相机、太阳方向、时间、8 个核心树冠体积和最多 8 盏特效点灯。GPU 对草簇做循环定位，对草叶、花、树、翅膀做顶点动画。场景帧的 `ubo.model` 会平移和缩放世界，`daylightWorldPosition` 才还原为米。烘焙层常以空地为局部原点，经 [field_space.glsl](../shaders/src/field_space.glsl) 补回 `(0,10,0)`。技能节点已经是世界坐标，重复加 10 m 会悬空。

### 2.3 贴图分工与颜色空间

[纹理上传](../src/Renderer/RendererResources.cpp#L838) 和 [材质绑定](../src/Renderer/Vulkan/MaterialBindings.cpp#L207) 决定采样含义。下表的 binding 属于场景材质，特效有自己的绑定表。

| 文件 | 采样语义 | shader 如何使用 |
|---|---|---|
| [cover.png](../assets/anime_meadow/cover.png) 512² | 线性，binding 9 | R 为裸土权重，值大时草花退让。G 为草色调，B 为生长高度因子。三者在同一世界位置查询 |
| [leaves.png](../assets/anime_meadow/leaves.png) 1024² | 线性，binding 1，2×2 图集 | A 以 0.45 裁切。R 扰动单叶受光，G 调亮部强度。投影另读 R 形成孔隙。实例颜色决定绿叶或金叶 |
| [rock.png](../assets/anime_meadow/rock.png) 512² | 线性，binding 1 | R、B 分别提供宽笔和细笔，细笔在 12–55 m 衰减 |
| [rockface.png](../assets/anime_meadow/rockface.png) 1024² | 线性，binding 3 | RGB 以 0.5 为中心，RG 表示投影面斜率，B 区分凸脊和裂隙。按三平面重新定向 |
| [life.png](../assets/anime_meadow/life.png) 1024² | RGB 按 sRGB 解码，A 为数值 | 蝶翼使用彩色图案和发光权重，飘叶、花瓣、飞籽读取各自图格。十字闪点直接由函数绘制 |
| [sky_cloud_fields.png](../assets/textures/sky_cloud_fields.png) | 引擎共享线性云场，binding 12 | 积云主体、边缘侵蚀、高云和大块覆盖率。它独立于草甸目录的五张图 |

美术交付时要区分彩色颜料和控制数据。若把 0.5 的遮罩当 sRGB 解码，线性值会降到约 0.214，道路阈值、侵蚀范围和岩石斜率都会偏。颜色选择器中的十六进制颜色由 Three.js 转为线性 RGB，GLSL 中手写的线性常量无需再做一次解码。

<a id="materials"></a>

## 3. 材质 shader 的写法

下面代码提炼关键表达式，省略输入输出声明和次要分支。实际可编译的场景 shader 见各小节链接，技能 shader 见第 5 节。

### 3.1 地表先画大色块，近处再画小笔触

[meadow_field.glsl](../shaders/src/meadow_field.glsl) 将 128 m 的正方形映射到覆盖图，每个纹素约 0.25 m。CPU 端 [Meadow::coverAt](../src/Terrain/Meadow.cpp#L51) 以半纹素偏移做双线性插值，与 GPU 的 LOD 0 对齐。最大轴距 54–63 m 渐变到默认草地。路宽改变的是 R 的偏移。

```glsl
vec3 readCover(vec2 xz) {
    float reach = max(abs(xz.x), abs(xz.y));
    vec3 turf = vec3(0.0, 0.55, 0.70);
    if (reach >= 63.0) return turf;
    vec3 mask = textureLod(meadowCover, xz / 128.0 + 0.5, 0.0).rgb;
    mask.r = clamp(mask.r + ubo.terrainStyle.z, 0.0, 1.0);
    return mix(mask, turf, smoothstep(54.0, 63.0, reach));
}
```

[meadowGroundPaint](../shaders/src/meadow_soil.glsl) 将世界 XZ 旋转到两组笔触方向，用低频噪声决定哪组占主导。每组把一个轴拉长，得到宽笔 `dab` 和短笔 `fleck`。路缘叠加低频块、宽笔、短笔、颗粒与草岛，再用窄过渡得到土壤权重。

```glsl
float edge = cover.r + (wide - 0.5) * 0.20 + (dab - 0.5) * 0.26
           + (fleck - 0.5) * 0.20 * nearWeight;
float border = edge + grain * 0.10
             - 0.24 * smoothstep(0.66, 0.80, islet)
                    * (1.0 - smoothstep(0.62, 0.86, edge));
float soil = smoothstep(0.500, 0.545, border);
vec3 paint = mix(turf, earth, soil);
```

草地底色从深绿 `(0.1500,0.4179,0.0545)` 到黄绿 `(0.4020,0.6376,0.0844)`。沙土用两档暖赭黄，再用距中心线约 0.46 m 和 0.68 m 的高斯带画车辙暗沟与亮缘。三层随机网格画路面碎石及短影。近景权重在 25–60 m 收掉，`0.5 * max(length(dFdx(p)), length(dFdy(p)))` 估算像素脚印，再按每类颗粒的尺寸减弱亚像素细节。这样远景保留草坡的大色面，相机移动时碎石不易闪。

### 3.2 草叶靠形变和根尖分色形成层次

[GrassCoverage::scatterMeadow](../src/Terrain/Grass.cpp#L708) 只生成带种子的草簇参数。顶点阶段把它们按整周期搬到相机前方约 11 m 的观察区域，边缘先缩小再循环。以下是名义距离，实际叠加随机偏移、近相机退让和边界淡出。

| 层 | 实例和几何 | 可见区间 |
|---|---|---|
| 近草 | 34 m 区域，11,000 簇，每簇 7 叶，每叶 7 顶点 | 15.2–19 m 淡出 |
| 中草 | 96 m 区域，9,000 簇，每簇 6 个单三角叶片 | 9.4–13 m 渐入，43.2–54 m 淡出 |
| [坡面远草](../shaders/src/field_hills.vert) | `field.bin` 另有 6,500 个实例，400 m 循环区 | 38.9–54 m 渐入，140–175 m 淡出 |
| [散生草](../shaders/src/field_sprigs.vert) | 9,690 个实例，独立造型，共用叶片展开与着色 | 补充空地和边缘的小簇 |

[顶点函数](../shaders/src/meadow_blades.glsl) 从 R 计算退让，从 B 生成高度。根部固定，越靠近尖端宽度越小、弯曲越大。风、单株抖动、自然倾斜和玩家脚边的排斥共同形成 `push`。草叶、[树干](../shaders/src/meadow_sway.glsl) 和 [花茎](../shaders/src/field_bloom.glsl) 共享同一阵风相位。

```glsl
float gust = smoothstep(0.42, 0.86,
    fieldNoise(at * 0.085 - seconds * vec2(0.62, 0.24)));
vec2 wind = vec2(0.86, 0.34) * (0.10 + 0.62 * gust);
p.xz += right * side * width * (1.0 - pow(up, 1.6)) + push * up * up * height;
p.y  += up * height * (1.0 - 0.36 * bent * bent * up);
```

[颜色函数](../shaders/src/meadow_grass.glsl) 让根部沿用地表的 `greenAt`，叶尖随种子、阵风和弯曲变浅。远处用 `thin` 压低根尖对比。[片元阶段](../shaders/src/meadow_blade_paint.glsl) 整片叶子用同一根部附近的位置查询阴影和点光，以免叶尖摆动时整株亮暗跳变。朝日方向的透光项随叶高增强。

```glsl
vec3 paint = mix(rootColor, tipColor,
                 smoothstep(0.05, 0.95, up) * (1.0 - 0.55 * thin));
float vis = sunVisibility(shadowPosition, vec3(0, 1, 0));
float through = pow(max(0.0, dot(rayFromEye, uSun)), 3.0) * up;
vec3 color = sunlit(paint, vis) + paint * lamp * (0.5 + up)
           + vec3(0.42, 0.55, 0.06) * through * vis;
```

这里的叶宽系数来自顶点 shader 的 0.021 和 0.060。场景虽有 `grass_blade_width`，本分支不读这对宽度。只改通用草地 UI 的宽度不足以改变这批草叶。

### 3.3 树冠、岩石、花与小型动态物

| 对象 | 具体做法 | 能移植到技能的原则 |
|---|---|---|
| [树干](../shaders/src/shader_meadow.frag) | 沿树皮坐标生成长笔触、裂纹、白桦横斑和根部青苔，枝端向叶色过渡 | 沿生长轴或速度轴拉长纹理，在连接处借邻近色 |
| [叶簇顶点](../shaders/src/field_foliage.vert) 与 [片元](../shaders/src/field_foliage.frag) | 卡片朝相机偏转，照明仍参考冠层法线与自遮蔽。亮部放大叶间差异，暗部合成大形，金叶保温，绿叶偏青。逆光轮廓叠暖色 | 飘叶即使面向相机，也要有独立的折面或虚拟法线。暗部少画碎线 |
| [树冠投影](../shaders/src/sun_caster_foliage.frag) | 投影时跳过种子大于 0.40 的叶簇，余下卡片放大 1.3 倍，按叶形和沿光线投影的孔隙裁切 | 密集碎片可用简化投影，避免层叠后压成黑块 |
| [岩块](../shaders/src/field_rock.frag) | 用归一化的 `abs(N)^6` 作三平面权重。[两级浮雕](../shaders/src/meadow_rock.glsl) 以 0.38462 和 1.41 两档频率重建法线，几何法线用于阴影偏移。亮暗分界用 `smoothstep(0.08,0.28,...)`，叠层理、苔藓、石脚染色与接触暗部 | 土石碎片先做大切面与冷暖关系，再把笔触放进明暗阈值 |
| [花](../shaders/src/field_flower_vertex.glsl) | 两套绘制共享 3,279 个根。普通花在 5.6–6.8 m 切换花盘，穗状花晚约 9 m。近花画瓣脉和薄边，远处 [小花](../shaders/src/field_small.frag) 随像素尺寸简化为色点 | 按投影尺寸逐级去掉花脉、缺口和次级高光，最后保留色点 |
| [蝴蝶与闪点](../shaders/src/field_glints.vert) | 回溯 `butterflyAt(t-age)` 找历史位置，加小幅漂移、下落和闪烁。[飘落物](../shaders/src/field_drift.frag) 只对实物采样图集 | 拖尾要沿主体历史轨迹。光点用窄十字和小核心，叶片用结构清楚的形状 |
| [瀑布](../shaders/src/field_falls.frag) 与 [峭壁](../shaders/src/field_ranges.frag) | 水流相位随落差平方根变化，噪声分为浅蓝与白两档。岩壁沿切向和高度分别取样，拉出竖向笔触 | 水、冰技能用沿流向的快慢分层和泡沫断口表达速度 |

<a id="lighting"></a>

## 4. 统一光照、空气与最后的画面

### 4.1 用颜色控制亮暗两端

[meadow_air.glsl](../shaders/src/meadow_air.glsl) 为多类物体规定了相同的线性乘色。各材质自己控制亮暗边界。草叶看根部的太阳可见度，土地看坡向和遮挡，岩石的分界更窄。树冠还区分金叶与绿叶。这个分工能让不同材质保留各自的质感。

```glsl
vec3 sunlit(vec3 paint, float light) {
    return paint * mix(vec3(0.15, 0.27, 0.38), vec3(1.06, 1.00, 0.90), light);
}

// 地表分支。world 是米，scenePos 已经归一化
float light = sunVisibility(scenePos, sunReceiverNormal(scenePos))
            * smoothstep(0.05, 0.62, dot(normalize(normal), uSun));
vec3 c = sunlit(paint, light) + paint * meadowLamp(scenePos, normalize(normal));
outColor = vec4(inHaze(c, world), 1.0);
```

- **太阳可见度**。[三级联阴影](../shaders/src/sun_shadow.glsl) 采样 3×3 邻域，按接收面斜率补偿深度偏移。草甸根据纹素内小数位置平移权重，分界前 12% 混合下一层。场景的 `sun_present 0` 控制太阳网格创建，[阴影启用](../src/Renderer/RendererSunShadows.cpp#L12) 独立检查阴影 pass 和太阳强度。实测 `shadows=1`。
- **颜色与参数**。场景向阳方向为归一化的 `(-0.60,0.70,0.38)`，太阳颜色 `(1,0.94,0.76)`、强度 2.08，环境色 `(0.58,0.80,1)`、强度 0.94。上述 `sunlit` 只读传入的光照系数、颜料色和固定乘色。改环境色或太阳 RGB 不会直接替换这两个常量。天空等其他分支有各自的取值。
- **本地点光**。`meadowLamp` 把距离换回米，最短按 0.25 m 计算，使用距离幂衰减、半径内的 `(1-(d/r)^4)^2` 和带基础值的朝向权重。累计后乘 0.13，再除以 `1 + 0.9 * maxRGB`。技能点光能给路面和草叶上色，颜色反应比线性无限叠加克制。

### 4.2 把近、中、远景分开

[近中景薄雾](../shaders/src/meadow_air.glsl#L63) 先按视距和相对地面高度混色，再在空地外围加一层雾。下面的 `eye` 与 `world` 都是世界米坐标。

```glsl
vec3 ray = world - eye;
float d = length(ray);
float low = exp(-max(0.0, world.y - 10.0) / 26.0);
float fog = 1.0 - exp(-pow(d / 150.0, 1.35) * mix(0.55, 1.25, low));
vec3 glow = vec3(0.30,0.22,0.10)
          * pow(max(0.0, dot(ray / max(d, 0.001), uSun)), 6.0);
c = mix(c, vec3(0.34,0.60,0.72) + glow, fog);
c = mix(c, vec3(0.62,0.85,0.95) + glow,
        0.9 * smoothstep(165.0, 228.0, length(world.xz)));
```

这两段距离采用不同基准。第一段随相机变化，第二段固定在场地外圈。移动技能若沿用第二段，需要确认它仍在原草甸。远山与林带用 [distantHaze](../shaders/src/field_distance.glsl) 的距离、方位噪声和高度雾，另有 [飘动雾带](../shaders/src/field_mist.frag)。[天空](../shaders/src/shader_skybox.frag) 在白天且无天空贴图时，从深蓝向地平线浅青过渡，朝日侧加暖色，再走[共用云层](../shaders/src/sky_clouds.glsl)与场景薄雾。只修改 `.scene` 的 `environment_fog` 无法重设这些专用函数的常量。

### 4.3 HDR 中哪些步骤会再次改变技能

当前场景的 `hdr_composition 5 0.92 0.01 0.34 0.55 1.05 1 0 0 0 1` 按 [SceneReader](../src/Scene/SceneReader.cpp#L501) 解析为 5 级 Bloom、阈值 0.92、软过渡 0.01、强度 0.34、半径 0.55、曝光 1.05、SMAA 开、清屏黑、色调映射开。

正常路径可以沿 [DrawPasses](../src/Renderer/Vulkan/DrawPasses.cpp#L635) → [EffectPasses](../src/Renderer/Vulkan/EffectPasses.cpp) → [HdrComposition](../src/Renderer/HdrComposition.cpp#L454) → [最终片元](../shaders/src/shader_hdr_composite.frag#L73) 逐段定位。

1. 准备阴影。按需渲染不透明场景快照。HDR 主几何依次画不透明物和天空、透明物、角色残影、普通粒子、实时特效几何。
2. 执行 Bloom 前的特效后处理。从此时的线性图 [提取亮区](../shaders/src/shader_hdr_extract.frag)，按亮度 `dot(rgb, vec3(0.2126,0.7152,0.0722))` 计算超阈值部分，再构建多级滤波。高饱和蓝色的 B 通道超过 1 也未必产生明显 Bloom。
3. 若有活跃的自定义 `afterBloom`，先合入 Bloom 再运行这些 pass，将最终合成的 Bloom 权重清零。默认没有该分支时，Bloom 留到第 5 步加。两条路径进入大气调色的输入不同。
4. 执行 SMAA 边缘、权重及邻域混合。透视投影且 `abs(terrainStyle.x)>0.5` 时，`fieldResolve` 用四次双线性采样柔化，再运行 [fieldAtmosphere](../shaders/src/meadow_veil.glsl#L85)。
5. 加上尚未合入的 Bloom 和镜头光晕。[fieldLens](../shaders/src/meadow_veil.glsl#L124) 对超过 0.65 的最大通道做渐近压缩，按比例缩放 RGB，再乘 `1 - 0.45 * dot(uv-0.5, uv-0.5)`。接着乘曝光，做 PBR Neutral 色调映射、限幅和一次输出编码。

`fieldAtmosphere` 读取主几何深度，从投影矩阵还原视距。它按亮度调对比、压过饱和的绿色、让暗部更冷亮部更暖，沿太阳方向投影移动噪声，并在树冠下加斑驳漏光。光束先求视线与最多 8 个树冠投影柱相交的区间，截到 52 m，只在命中区间内走 22 步。天空也有朝日辉光。这里处理的是整幅合成图，不能把第 1 节的 68.50% 单独归给光束。

**对特效的限制**。不写深度的风带虽然参与颜色合成，屏幕大气仍会使用它背后的地面、树或天空深度。技能跨过天际线时，可能有一部分进入天空分支。直接打开透明层的深度写入会破坏后续透明层遮挡。需要精确控制时，采用第 7 节的分层合成方案。

<a id="skill"></a>

## 5. 可运行的同风格技能样例「草甸风切」

![风切在草原上的 0.28 秒采样，青色弧线、奶黄亮边、卷叶和地面风痕](examples/meadow-wind/frames/skill-0.28.png)

样例使用**现有的 Effects 文档、四个自定义片元 shader、六个图层、零张外部贴图**。形状由圆柱 UV、平面和粒子四边形生成。它验证了仅用现有工具就能控制动势、分色、点光与亮边。冷暖来自预设调色，粒子受重力和扰动驱动，尚未读取场景真实的阵风和级联阴影。

### 5.1 如何打开、调整和运行

- 在 `Effects` 的项目导入入口打开 [meadow-wind.ignis.json](examples/meadow-wind/meadow-wind.ignis.json)。把时间轴停在 0.28 s，先单独显示「主风刃」，再逐层打开回风、风痕、卷叶、花粉和灯光。选中主风刃，在「Shader 参数」里改弧长、起始角、迎风边颜色。亮边宽度已绑定曲线，要从菱形入口修改关键帧。
- [meadow-wind.vfx3d](examples/meadow-wind/meadow-wind.vfx3d) 已经由同一编辑器的导出器打包。[示例场景](examples/meadow-wind/meadow-wind.scene) 保留原草甸的地形、光照和相机，在 `(-0.22,10,7)` 循环播放，便于换角度观察。项目本身设为单次，场景节点覆盖播放方式。示例文件使用相对路径，请保持目录结构。
- 在仓库根目录运行下列命令打开独立示例。原始场景与默认技能绑定均保持原样。

```bash
./build/vulkcore --scene docs/examples/meadow-wind/meadow-wind.scene --hide-ui
```

若想从源码二次开发，打开 [meadow-wind.ts](../tools/vfx-studio/scripts/meadow-wind.ts)。下面命令把新生成的 JSON 和 Vulkan 包放在构建目录，避免覆盖手工修改的项目。使用 Node.js 22，已安装依赖时可省略 `npm ci`。

```bash
cd tools/vfx-studio
npm ci
npx --no-install tsx scripts/meadow-wind.ts ../../build/meadow-wind
```

### 5.2 动势和层次

以下按文档绘制顺序列出。位置、尺寸使用米，时间使用秒，图层旋转用弧度，曲线时间相对各层起点。

| 图层与绝对时间 | 形状与关键参数 | 视觉目的 |
|---|---|---|
| 落地风痕 0.04–0.55 | 水平平面离地 0.055，宽高 1 → 5.4 → 6.1，随角度起伏的断环，普通混合 | 标出接地点。适合平地，坡面需要投影或高度采样 |
| 回风细笔 0.08–0.74 | 开口圆柱，高 0.42，反倾斜，弧长 0.45 圈，起始偏移 0.15 圈 | 以较细的黄绿副笔交代旋转，不遮主刃 |
| 主风刃 0–0.61 | 圆柱高 0.95，局部中心高 1.84，半径 0.44 → 2.20 → 2.54，弧长 0.56 圈 | 青绿主体 `#9AFAE4`，深青底边 `#239889`，乳黄亮边 `#FFF6CD`。亮边宽度在 0.22 s 达到 0.29 |
| 草尖与卷叶 0.07–1.20 | 锥形爆发 38 片，83°，速度 4.7，重力 −5.8，阻力 1.4，旋转速度 6.2 | 小叶用两面折色和翻转，主刃退场后仍提示气流方向 |
| 逆光花粉 0.10–1.01 | 球形 48 点，0.16 s 内发完，`#FFF2AC`，强度 3.5 | 只有这一层使用加法，保留小面积闪烁 |
| 瞬时暖光 0.04–0.41 | 半径 3.3，衰减 2，局部 0.14 s 时强度 5，随后回零 | 通过 `meadowLamp` 照亮附近路面与草叶，增强空间联系 |

在 0.28 s 的技能帧上，单独关闭场景 Bloom 后，518,400 个像素中只有 4 个达到第 1 节的阈值，最大通道差为 10。主刃的轮廓和色带主要靠几何、遮罩与普通混合维持。

主刃展开和亮边到峰值的时刻接近。副笔推迟 80 ms，主刃退掉后用下落的叶子收尾。图层没有挂全屏后处理。制作时若主刃在亮路面上读不清，应先加深底边、改变切线或加宽轮廓，再考虑提高能量。

### 5.3 主风刃 shader 怎么写

选择 `mesh` 协议和 `cylinder` 几何，沿用 [vertexMesh](../tools/vfx-studio/src/runtime/shaders.ts) 的顶点输出。圆柱 U 沿周向绕一圈，V 沿高度。将头部位置与 U 的环形距离归一化成 `s`，区间外淡出。宽度在头尾收尖，内部再做冷底、主色和窄亮边。下方为可独立使用的精简片元，使用现有自动参数。设置主色、次色为表中两色，普通混合，关闭深度写入。完整样例额外提供曲线、切口和细丝。

```glsl
precision highp float;
in vec2 vUv;
uniform vec3 uTint, uSecondary;
uniform float uProgress, uIntensity, uOpacity;
out vec4 outColor;

void main() {
    float t = uProgress;
    float head = 0.78 * (1.0 - (1.0-t)*(1.0-t)) - 0.27;
    float s = fract(head - vUv.x) / 0.56;
    float x = clamp(s, 0.0, 1.0);
    float w = pow(max(0.0, sin(3.141593 * pow(x, 0.73))), 0.8);
    float y = 2.0 * vUv.y - 1.0 + 0.16 * sin(6.28*x);
    float aa = clamp(fwidth(y), 0.008, 0.10);
    float lo = -0.56*w, hi = 0.61*w;
    float mask = smoothstep(lo-aa, lo+aa, y) * (1.0-smoothstep(hi-aa, hi+aa, y));
    mask *= smoothstep(0.0, 0.035, s) * (1.0-smoothstep(0.86, 1.0, s));
    float band = smoothstep(-0.34*w-aa, -0.34*w+aa, y);
    float rim = smoothstep(hi-0.2*w-aa, hi-0.2*w+aa, y);
    vec3 paint = mix(uSecondary, uTint, band);
    paint = mix(paint, vec3(1.25, 1.15, 0.76), rim);
    float fade = smoothstep(0.0, 0.12, t) * (1.0-smoothstep(0.52, 1.0, t));
    float alpha = mask * fade * uOpacity;
    if (alpha < 0.002) discard;
    outColor = vec4(paint * uIntensity, alpha);
}
```

**容易写错的三处**

1. `uTime` 是本层秒数，`uEffectTime` 是本次技能秒数，`uProgress` 是本层 0–1 进度。粒子 `vLife` 是单粒寿命比例，`vAlive` 已带寿命透明度。要让飘叶自然消失，自定义片元必须使用 `vAlive`。自定义片元会替代内置逻辑，贴图、软交界、透明度和强度都要按需显式计算。
2. [场景管线](../src/Renderer/Vulkan/Pipelines.cpp#L331) 对 `field_glints` 和 `field_drift` 用源因子 ONE，允许 `vec4(glow,0)`。[实时特效管线](../src/Renderer/Vulkan/RealtimeEffect.cpp#L216) 对普通和加法都用 SRC_ALPHA，分别得到 `src.rgb * a + dst.rgb * (1-a)` 和 `src.rgb * a + dst.rgb`。在 Effects 里输出未预乘 RGB，发光点也要给非零 Alpha。直接照搬场景闪点会消失，先把 RGB 乘 Alpha 又会暗两次。
3. 自定义片元遵循 GLSL ES 3.00 约定。不要直接粘贴场景的 `#include`、`layout(set=...)`、`ubo` 或手动翻转 Vulkan 深度。[nativeShader](../tools/vfx-studio/src/editor/native-shader.ts) 会匹配 varying，注入属性、矩阵、屏幕采样翻转和裁剪空间转换。自定义数值在工作台元数据中声明，曲线路径是 `uniforms.uRim`，静态覆盖值保存在 `material.uniforms.uRim`。

### 5.4 何时加贴图，如何扩展其他技能

主弧线、断环、翻叶和十字星能用函数稳定控制，适合先做无贴图版本。需要固定花纹、书法笔锋、不规则破洞或特定叶种时，再让美术画控制图。建议从一张 **linear RGBA** 开始，R 表示主体覆盖，G 表示亮边选区，B 表示侵蚀先后，A 表示整张裁切。彩色图另放 sRGB。主贴图和自定义贴图当前都用边缘钳制，流动 UV 需显式循环并处理接缝。

```glsl
// 在现有片元中使用，元数据提供 float uErode，关键帧从 0 推到 1
vec4 m = texture(uTexture, vUv);
float d = m.b - mix(-0.08, 1.08, uErode);
float aa = clamp(fwidth(d), 0.005, 0.05);
float coverage = m.r * m.a * smoothstep(-aa, aa, d);
float lip = m.g * (1.0 - smoothstep(0.0, 0.06 + aa, abs(d)));
vec3 paint = mix(uSecondary, uTint, m.r);
paint = mix(paint, vec3(1.2, 1.08, 0.72), lip);
```

导入图片默认标成 `srgb`。当前可在项目 JSON 的对应 `assets[].colorSpace` 中填 `linear` 再导入。输出时颜色标记会写入包。导出器经 Canvas 翻转并重编码 PNG，透明像素的 RGB 可能丢失，不要把关键数据藏在 A=0 的区域。若 RGB 与 A 必须完全独立，分成两张数据图并做回读检查。

| 技能 | 复用已有能力 | 必要的美术控制 |
|---|---|---|
| 斩击、风刃 | 圆柱或弧形拖尾，沿 U 收尖、V 分色，主刃和断笔错开时间 | 只有特定笔锋需要遮罩。收尾用叶屑、花粉 |
| 水浪、冰刺 | 锥体或静态 GLB，沿高度推进显形。法线分冷蓝暗面、浅青正面和小块白缘 | 泡沫断口、冰纹可用线性控制图，亮边优先跟轮廓 |
| 火焰、爆裂 | 两层锥体或粒子分别画大橙形和小黄心，烟用普通混合，少量火星加法 | 用低频撕裂遮罩控制外轮廓，避免高频噪声铺满火芯 |
| 护盾、治疗 | 球体用视空间法线和观察方向算边缘，窄阈值分两档。平面画落地环 | 需要符号时给独立遮罩，让中心留出视野。点光峰值跟释放时刻对齐 |

### 5.5 接到技能输入

[按键版场景](examples/meadow-wind/meadow-wind-q.scene) 已设置好 Q 键。从仓库根目录运行，进入场景后按 Q 释放一次。松开再按即可重播。

```bash
./build/vulkcore --scene docs/examples/meadow-wind/meadow-wind-q.scene --hide-ui
```

如需接到 `scenes/` 下的另一份草甸场景，可追加以下记录。资源路径相对场景文件解析。节点 ID 和按键须在当前场景内唯一。

```text
realtime_effect 3489660928 "../docs/examples/meadow-wind/meadow-wind.vfx3d" 0 0 skill Q 9.5 0.0 0
```

该记录将风切放在角色前方 9.5 m，竖直偏移 0，不跟随，按键触发一次。9.5 m 用于让默认机位看到完整地面风痕。若要做近身斩击，按角色身高、武器半径和镜头重新选偏移。若要做飞行版，可在末尾追加 `travel 12 0.25`，等待 0.25 s 后以 12 m/s 移动。[场景读取](../src/Scene/SceneReader.cpp#L668) 会拒绝同时启用跟随和飞行。

[运行时](../src/Renderer/RendererRealtimeEffects.cpp#L286) 的非飞行跟随只更新位置，朝向旋转来自节点设置。飞行分支才额外乘施法 yaw，并用地面高度差修正 Y。当前 Q 飞行还关联敌人击飞检测，不能把它当成纯视觉开关。静止特效用玩家脚下高度加偏移定位。远距离施放到斜坡时，中心和环的边缘都可能离地或穿地。原草甸未绑定技能。示例分成自动循环和按键释放两个场景，二者共用同一份特效包。

<a id="runtime"></a>

## 6. 编辑器到 Vulkan 的现有能力与缺口

数据流为 [EffectDocument](../tools/vfx-studio/src/core/model.ts) → [LayerNode](../tools/vfx-studio/src/runtime/nodes.ts) 和 [Three.js 预览](../tools/vfx-studio/src/runtime/renderer.ts) → [exportNativeEffect](../tools/vfx-studio/src/editor/native-effect.ts) → [Vulkan 包读取](../src/Renderer/Vulkan/RealtimeEffect.cpp) → [每帧求值](../src/Renderer/RendererRealtimeEffects.cpp#L349) → [实时绘制](../src/Renderer/Vulkan/EffectPasses.cpp)。同一份图层和曲线由两端各自求值，预览的像素不会直接写进 Vulkan 包。

### 6.1 已有接口可以支撑什么

| 接口 | 当前行为 | 制作含义 |
|---|---|---|
| 项目 | `schemaVersion: 1`、`engineAbi: ignis-webgl2-v1`，严格 schema。内置 glow、smoke、fire、ring、spark、rune、electric、shield | 可直接建自定义 ShaderAsset。粒子用 `particle`，网格和拖尾共用 `mesh`，后处理用 `post` |
| 曲线 | 支持线性、阶梯、平滑。普通参数和自定义 float 走层秒数，`life.size`、`life.opacity` 归一化到 0–1，导出采样 128 点 | 要做动态渐变，可在两种静态颜色之间用一个 float 曲线插值 |
| 参数布局 | `values` 共 96 个 float，前 40 个存内置参数。每个自定义非纹理参数占一整行 vec4，因此上限 14 个。另有 1 张主贴图与 4 张自定义纹理 | UI 元数据允许的总数更大，需在创作时单独检查 Vulkan 限额 |
| 资源 | 项目最多 48 层、48 个 shader、100 个资源、20,000 个启用粒子槽，导出文件不超过 128 MiB。原生端另查贴图像素总量 | `count` 是每层分配的粒子槽，不能只看当前可见粒子数 |
| 原生包 | 写入 v2，运行时读 v1/v2。保存预览相机、纹理和颜色空间、层参数与曲线、顶点、索引、粒子初值和 SPIR-V | 改源项目后需要重新导出。单独修改内置 GLSL 不会更新已发布包 |
| 调度 | 原生最多 32 个实时特效对象，帧 UBO 最多 8 盏点光。Bloom 前后各最多 8 个后处理层，只有自定义后处理会导出 `afterBloom` 标志 | Web 预览限制为合计 8 个自定义 pass，批量测试需取两端共同可用范围 |

**绑定不能跨管线照抄。** 特效 set 0 的 0 为帧 UBO，1 为层 UBO，2 为主纹理，3 为场景深度，4–7 为自定义贴图，8 为场景颜色或后处理当前输入，9 在原生端绑定白图。自定义 post 的 `texture(uEffectMask, uv)` 被转换为基于视空间中心、半径、进度和深度的环形函数。它无法提供任意粒子或风刃的真实轮廓。主场景的覆盖图 9、阴影图 10 没有直接交给 Effects。

### 6.2 预览与实机差异

| 现象 | 源码原因 | 当前可行处理 |
|---|---|---|
| 暗背景好看，放到草原像白雾 | [舞台](../tools/vfx-studio/src/runtime/stage.ts) 只有暗、亮、竞技场。Web 用 UnrealBloomPass、ACESFilmic 和 OutputPass，草原用自己的亮区提取、空气、镜头和 PBR Neutral | 先用亮舞台调深边和剪影。再到实际场景检查亮沙、树荫与天空 |
| 调整项目 Bloom 不改变草原 | [realtimeHdrSettings](../src/Renderer/RendererRealtimeEffects.cpp#L75) 先返回场景 HDR。缺失时才聚合活跃包，取最大强度、最小阈值和最大半径 | 场景已有 HDR 时从层面积、颜色、强度入手。不要为一个技能全局改曝光 |
| 特效飘叶和树叶不同步 | `uTime` 从图层启动开始。`sceneBlock` 只映射到相机字段且无公开的环境 uniform。原生 `vWorld` 已乘场景归一化，Three.js 舞台以米计 | 当前样例只模拟风。要同步需要公共时间、绝对位置和相同噪声 |
| 用自定义片元后帧开销增大 | 导出器给所有自定义几何 shader 设置 `OpaqueInput`。即使不读深度，原生仍可能触发一次额外不透明绘制 | 示例实测无技能 `snapshot=0`，主刃活跃时 `snapshot=1`。多层共用快照，不会每层重画一次 |
| 特效与草尖的软交界不准 | [快照绘制](../src/Renderer/Vulkan/DrawPasses.cpp#L554) 在 HDR 快照模式跳过带 `grassLod` 的绘制项。主深度测试与手动采样的快照不是同一份深度 | 软交界适合地面和岩体。验证草尖要分别检查主深度遮挡和快照 |
| 零柔度的自定义几何读深度，两端结果不同 | Web 的 `needDepth` 依据柔度和后处理模式，几何层的 `uSceneColor` 默认是白图。原生设 `OpaqueInput` 时给深度和颜色快照 | 现有 Web 几何要用深度时保持正柔度并写采样代码。屏幕折射优先放到自定义 post |
| 同样的灯，地面反光不同 | Three.js 舞台用标准材质和 PointLight，草甸使用 `meadowLamp`。自定义 ShaderMaterial 不会自动执行场景材质的受光函数 | 分开检查技能自身颜色、地面响应与后期。最终以原生场景为准 |

<a id="editor"></a>

## 7. 如何改造现有特效编辑器

以下是实施建议。首个可交付版本的目标是让美术能在亮沙和树荫背景间切换，用参数与时间轴完成一套风刃，并在导出前发现透明度、纹理与预算问题。先保持现有项目和原生包兼容。

### P0　先把已经验证的制作方法放进工具

| 修改点 | 建议实现 | 完成判据 |
|---|---|---|
| [core/presets.ts](../tools/vfx-studio/src/core/presets.ts)、[Library.tsx](../tools/vfx-studio/src/ui/Library.tsx) | 把示例生成脚本中的纯构造部分提取成 `makeMeadowWind()`，UI 和 Node 脚本共用。提供风刃、风痕、卷叶、闪点四个可插入层。复制时重映射 ID，保留曲线和 shader 引用 | 从空项目可独立插入任一层，重复插入不覆盖旧参数，保存再打开仍可编辑 |
| [Inspector.tsx](../tools/vfx-studio/src/ui/Inspector.tsx)、[store.ts](../tools/vfx-studio/src/core/store.ts) | 增加「轮廓」「色带」「边缘」「运动」「环境」分组。把控制项映射到已有 `setUniform`、`setParameter`、`setCurve`，标明线性色与 sRGB、秒与归一化寿命、角度与圈数。对有曲线的静态值显示“曲线驱动” | 拖动能实时预览并撤销，复制、关键帧和导出复用同一数值 |
| [assets.ts](../tools/vfx-studio/src/runtime/assets.ts)、资源库 | 增加「彩色图 / 遮罩 / 噪声 / 流向」导入选项。彩色默认 sRGB，其余 linear。支持单通道、Alpha 棋盘和重复边缘预览。更换颜色空间要使纹理缓存失效 | 0.5 数据图两端都读到约 0.5。主色图保持正常解码。已有项目不批量改色彩空间 |
| [Modals.tsx](../tools/vfx-studio/src/ui/Modals.tsx)、[compiler.ts](../tools/vfx-studio/src/runtime/compiler.ts)、[native-shader.ts](../tools/vfx-studio/src/editor/native-shader.ts) | 在工作台保留 WebGL 编译，并异步执行 `customSlots → nativeShader → glslang`。按源码和参数签名缓存，丢弃旧修订结果。错误定位到图层、阶段和参数 | 第 5 张自定义图、第 15 个数值参数、错误 varying 和未声明 uniform 在导出前可见。只导 Web 包时允许保留 Web 专用能力 |
| [App.tsx](../tools/vfx-studio/src/App.tsx)、[stage.ts](../tools/vfx-studio/src/runtime/stage.ts)、[engine.ts](../tools/vfx-studio/src/editor/engine.ts)、[preview.ts](../tools/vfx-studio/src/editor/preview.ts) | 增加「草甸日照 / 树荫 / 对天」预览环境。第一版用几何地面、遮挡石和背景渐变，可选固定帧作颜色参考。视口与离线预览共用环境和相机 | 切换舞台不改图层、项目导出或技能方向。参考图仅供对色，不能作为带深度的场景 |
| [renderer.ts](../tools/vfx-studio/src/runtime/renderer.ts)、[native-effect.ts](../tools/vfx-studio/src/editor/native-effect.ts) | 默认显示层数、槽位、贴图像素、pass、点光数和快照需求。提供 Alpha、亮区、边界及不含 Bloom 的查看模式。显示哪些输出被场景覆盖 | 一个高亮层可定位到具体图层。导出后用示例场景回放可核对预览限制 |

第一版用已有 `ShaderAsset.uniforms` 做模板参数，按 shader ID 在编辑器侧组织控件。下面是真实可用的元数据格式。精简版片元未声明这些自定义量，要配合完整样例的 `brush` 使用。

```json
[
  {"name":"uSpan","label":"弧长（圈）","type":"float","default":0.56,"min":0.1,"max":0.9},
  {"name":"uPhase","label":"起始角（圈）","type":"float","default":0,"min":-1,"max":1},
  {"name":"uRim","label":"亮边宽度","type":"float","default":0.16,"min":0.02,"max":0.45},
  {"name":"uCream","label":"迎风边","type":"color","default":"#fff6cd"}
]
```

无需给 `material.style` 添加枚举，也无需在严格的 v1 文档里插入 `meadow` 字段。以后若要永久保存分组、场景输入声明或预览环境，先为 [model.ts](../tools/vfx-studio/src/core/model.ts) 增加独立的迁移和校验，旧项目默认保持原效果。

### P1　让运行时和预览使用相同的环境参数与坐标

**第一步，统一时间与坐标。** 在 `AUTO_UNIFORMS` 预留名称，先扫描旧项目有无同名自定义参数。给 `defaultUniforms`、`LayerNode.update`、自定义 post 和编译验证路径提供相同默认值。Web 由预览舞台或宿主注入。原生转换器可直接利用已声明的 Scene UBO 前缀，以下名称均为提议接口。

| 新输入 | Vulkan 映射或计算 | WebGL 约定 |
|---|---|---|
| `uSceneTime` | `scene.time.w` | 独立于技能重播的场景时钟，固定帧预览可冻结 |
| `uSunDirWS` | `normalize(scene.sunDirection.xyz)` | 由舞台给出从物体指向太阳的单位向量 |
| `uSceneOrigin` | `scene.model[3].xyz`，实际是归一化平移项 | 普通米制舞台取零 |
| `uSceneScale` | `max(scene.camera.w, 1e-8)` | 普通米制舞台取 1 |
| `uSunRadiance` | `scene.sunColor.rgb * scene.sunDirection.w` | 给受光粒子和舞台使用，按草甸风格控制影响量 |

```glsl
// 提议的共享代码。将它作为字符串展开到两端的模板中
vec3 worldMeters = (vWorld - uSceneOrigin) / uSceneScale;
vec3 eyeMeters = (cameraPosition - uSceneOrigin) / uSceneScale;
float gust = smoothstep(0.42, 0.86,
    fieldNoise(worldMeters.xz * 0.085 - uSceneTime * vec2(0.62, 0.24)));
```

公共函数要同时带上 `meadow_air.glsl` 的 hash 和插值实现。粒子应在**顶点阶段按中心位置**算阵风，同一四边形四个顶点得到同一偏移，米制位移乘回 `uSceneScale` 后再加到原生场景位置。粒子出生后的漂移可用“当前位移 − 出生时位移”，避免生成瞬间跳动。不要用 `uWorldScale` 替代场景缩放，它还包含技能节点和图层的缩放。`vertexMesh` 的 `vNormal` 为视空间，需要把法线与太阳转换到同一空间。`vertexParticle` 的默认法线是固定朝前向量，飘叶需要额外构造朝向。

**第二步，区分实物与自发光。** 约定卷叶、石屑、烟尘采用受光分色和材质薄雾，能量弧保留主色并只弱化远处对比，纯加法光点按雾的透射率降低辐射。加法层若逐片混入雾色，重叠区会把雾本身加亮。主合成已有 `fieldAtmosphere` 和 `fieldLens`，不要在每个 shader 再执行一遍。要精确区分 `+1/-1/0`，可在特效 Scene 块内按 [完整帧布局](../include/vulkcore/Renderer/UniformBuffer.hpp) 声明到 `terrainStyle`，用偏移测试守住 std140 布局，不能在 camera 后直接追加该字段。

**第三步，匹配两端输出。** 给预览器新增可选草甸显示模式，保留普通导出默认值。以线性 HDR 缓冲为输入，按第 4 节顺序接入同款亮区提取、峰值压缩、曝光和 PBR Neutral。此模式关闭 ACES，保留一次 sRGB 编码。仅有舞台颜色时明确标为近似预览。精确验收走原生场景，使用相同相机、天气时间和效果时间渲染。普通 Web 输出与场景模拟预览要分别设置，防止把场景后期烘进技能。

**第四步，减少额外快照。** 在模板生成时明确记录是否读取深度和场景色，预览的 `needDepth` 与导出的 `OpaqueInput` 使用同一依赖判断。内置纯色、无柔度、无场景读取的层可以跳过快照。用户任意 GLSL 遇到宏、别名或无法确认依赖时仍保守开启。v2 已有该标志，单纯消除不必要的快照不需要改变二进制布局。用开关前后同机位像素差、GPU 分段时间和日志中的 `snapshot` 验证。

**第五步，给捕获工具补独立特效时间。** 在 [FrameCoordinator](../include/vulkcore/Runtime/FrameCoordinator.hpp) 和 [RendererFrameAdapter](../src/Renderer/RendererFrameAdapter.cpp) 的测试路径中区分场景天气时间与技能时间。普通解析式图层可从零定位，涉及运动历史或碰撞的层从零按固定步长回放，避免一次大步跳过发射、命中和停止事件。参考第 8 节的当前限制。

### P2　需要引擎配合的能力

| 需求 | 改动范围与实现方式 | 兼容与成本 |
|---|---|---|
| 飘叶接收真实树影 | 在 [RealtimeEffect::createDescriptors / draw](../src/Renderer/Vulkan/RealtimeEffect.cpp#L332) 新增独立阴影绑定，扩充描述符池并由 [EffectPasses](../src/Renderer/Vulkan/EffectPasses.cpp) 提供 atlas。生成器同步声明矩阵、偏移与采样代码。优先按粒子中心或发射器近似 | 禁用阴影时使用全亮回退。每片元重复 3×3 PCF 前先测覆盖面积。已有地表绑定不会自动继承 |
| 技能扫过草地，压草后回弹 | 由玩法或特效事件提交有限个世界空间冲击源，传中心、半径、方向、起始时间与衰减。草叶 `push` 和花茎 `lean` 使用同一空间衰减与时间包络，并钳制总弯曲 | 只改变视觉形变时无需更新碰撞。避免每粒子驱动一次全场扫描。地面风痕在斜坡用局部高度网格或深度重建投影 |
| 剑尖拖尾和移动技能留下世界空间余迹 | [原生 updateRibbon](../src/Renderer/RendererRealtimeEffects.cpp#L32) 和 [Web updateRibbon](../tools/vfx-studio/src/runtime/nodes.ts) 已有 spiral、orbit、arc、bolt 数学路径。新增骨骼或节点采样，记录带时间戳的世界坐标，按弧长重采样并剔除过期点 | 重放、传送、暂停和时间轴倒退时清空或重建历史。编辑器需要可替代真实骨骼的测试轨迹 |
| 风刃专属扭曲、跨天空的独立空气透视 | 保留普通共享 HDR 路径。只对确有需要的实例，额外输出特效覆盖率、线性深度或扭曲向量供后处理采样。先用不透明深度拒绝遮挡，再合成。已有 `uEffectMask` 只能给环形近似 | 先验证降采样、边缘泄漏和带宽。避免同时读写同一颜色目标，按帧槽管理附件、布局转换和交换链重建 |
| 支持预乘 Alpha 或独立采样模式 | Web 材质明确源与目标混合因子，Vulkan 新增标记和对应管线。Clamp、Repeat、Atlas 要在预览采样器和原生纹理建立时一致 | 现有 `reader.uint(31)` 限制标志位。需要新标志、轨迹数据或采样状态时定义 v3，读端先兼容 v1/v2，再升级写端。旧包继续使用直通 Alpha 与 Clamp |

**建议实施顺序**。先交付模板、通道预览、两端编译和亮背景验收。然后补世界时钟与米制位置、统一显示模式和按需快照。最后依据实际技能选择阴影、交互草、真实拖尾或额外附件。每加一种资源绑定或文件记录，都应同步评估 `native-shader.ts`、`native-effect.ts`、`RealtimeEffect.hpp/.cpp`、`RendererRealtimeEffects.cpp` 与 `EffectPasses.cpp`，并补旧包回放用例。

<a id="validation"></a>

## 8. 验证与复现

### 已执行的检查

- 草原地形与树木两个 smoke 测试通过，特效工作台 24 个既有测试通过。样例生成脚本单独通过 TypeScript 严格检查，重复生成的 JSON 和 v2 包分别与原文件字节一致。调用 `importProject` 读回项目，使用相同预览相机重新导出，得到相同的 v2 包。
- 使用 Chrome 无头 WebGL2 软件渲染和工作台的 `compileShader`、`VfxRuntime.register/play`、`VfxRenderer.render` 验证四个 shader 与多时刻播放。没有编译诊断或 GL 错误。第 5.3 节精简版另用 `glslangValidator` 检查片元语法，并通过 `nativeShader` 转换和 SPIR-V 编译。
- 原程序加载独立循环场景成功，日志为 `effects=1`、`path=hdr`、`snapshot=1`、`warnings=0`。此处 warnings 为场景资源报告，Vulkan 验证层另有未消费的属性等警告。
- **固定帧的时间限制**。[FrameTiming::sample](../include/vulkcore/Runtime/FrameCoordinator.hpp#L27) 将捕获时的单帧 delta 限在 1/60 s，[simulateFrame](../src/Renderer/RendererFrameAdapter.cpp#L98) 仅用该 delta 更新一次实时特效。命令行的 time 控制天气，不能直接定位技能。文中 0.28 s 技能图使用临时测试程序，捕获时单独用 `timing.captureTime.value_or(particleDeltaSeconds)` 更新效果时间。该替换只用于从零开始的一次采样，没有修改仓库的帧逻辑。
- 按键版在原程序未触发时为 `effects=1, snapshot=0`。临时测试程序通过临时输入函数模拟 `Key::SkillQ` 按下，在 0.28 s 捕获到风刃，日志为 `effects=1, snapshot=1`。仓库内的平台输入代码保持原样。
- 尚未做移动端真机、多人同屏耗时或不同 GPU 的逐像素一致性测试。以上像素差属于画面比较，不能据此推断 GPU 开销。

### 日常回归

在仓库根目录运行，假设已构建桌面程序、两个测试目标并安装工作台依赖。

```bash
ctest --test-dir build -R 'vulkcore_meadow' --output-on-failure
(cd tools/vfx-studio && npm test)
./build/vulkcore --scene scenes/anime_meadow.scene --capture-frame 0 1.25 960 540 build/meadow-base.png
./build/vulkcore --scene docs/examples/meadow-wind/meadow-wind.scene --hide-ui
```

| 验收项 | 操作 | 通过条件 |
|---|---|---|
| 节奏与剪影 | 固定种子，在 0.08、0.22、0.28、0.45、0.75、1.20 s 观察，分别单独显示主刃、花粉、点光 | 主刃在闪点前可辨，0.75 s 只剩余粒子，终点无残片。把 Bloom 关掉仍读得出起止方向 |
| 亮暗与色带 | 在沙土、树荫、逆光天空各检查近中远三档 | 暗部有颜色，亮边能和主体分开，角色与地表未被整片白光覆盖 |
| 深度 | 从树后、草丛、空地和坡脚穿过，分别检查普通、加法和软交界 | 遮挡正确，地面环无悬浮或明显穿坡。当前水平面样例仅覆盖平地 |
| 双端与兼容 | 导入旧项目、打开新样例、修改曲线、导出并回放 v1/v2，比较同一相机和时间下的半径、方向、层顺序和峰值 | 修改保留，旧包可播，环境时钟和技能时钟互不重置。未启用模拟时允许两种色调映射产生差异 |
| 性能 | 同机位分别测 0、1、4、8 个实例，记录 GPU 时间、快照、屏幕覆盖、透明过绘、点光和全屏 pass 次数 | 先确认额外不透明绘制和大面积透明层的成本，再决定简化几何、合批或减少采样。按目标设备建立预算 |
