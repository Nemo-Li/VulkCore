# BOTW 风格草地技术方案与实现

## 1. 目标与结论

`scenes/game.scene` 以相机为中心更新活动草地区块。草叶随风摆动，玩家经过时沿移动方向倒伏。两级草地与野花分别绘制。

| 层级 | 表示 | 距离（地形单位） |
|---|---|---:|
| LOD0 | 四段索引网格草叶，沿叶片 UV 采样 `GrassAlb` | 0–40 |
| LOD1 | 每株一张面向相机的 `GrassCrossAlb` 卡片，使用两层贴图和 Alpha Cutout | 30–96 |
| 彩色野花、黄色小花 | 各自独立的交叉卡片 | 0–27 |

两级按相机到草根的三维距离切换。LOD0 在 30–40 单位内淡出，LOD1 在同一区间淡入。LOD1 在 65–96 单位内将整片草冠压向地面，并逐渐匹配地表草色。过窄的草丛和投影高度不足 2.5 像素的草片会被剔除。LOD1 卡片绕草的生长轴面向相机。镜头俯角以水平线为基准。超过 45° 后逐渐降低卡片密度，达到 60° 时跳过 LOD1 绘制。

## 2. 调研依据

- [NVIDIA GPU Gems：Rendering Countless Blades of Waving Grass](https://developer.nvidia.com/gpugems/gpugems/part-i-natural-effects/chapter-7-rendering-countless-blades-waving-grass)：建议用相交草片保持各观察方向的密度，以对象根坐标驱动顶点风动画，并在距离边界渐入渐出。
- [NVIDIA GPU Gems 2：Toward Photorealism in Virtual Botany](https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-1-toward-photorealism-virtual-botany)：根部权重为 0、顶部权重为 1；多频正弦风只应做克制的顶点偏移，远处还应通过亮度变化表现风。
- [WalkingFat：还原《塞尔达：旷野之息》的草地](https://walkingfat.com/%E8%BF%98%E5%8E%9F%E3%80%8A%E5%A1%9E%E5%B0%94%E8%BE%BE%E3%80%8B%E7%9A%84%E8%8D%89%E5%9C%B0/)：画面对比后拆出“近处单根密集、中处三片一组、远处稀疏单片”的三层结构，并用顶点下沉跨越 LOD。
- [Daniel Ilett：BOTW Stylised Grass](https://danielilett.com/2021-08-24-tut5-17-stylised-grass/)：用草叶高度 UV 做根到梢渐变，并由几何阶段产生独立草叶。VulkCore 在 CPU 上确定草根位置，通过 Vulkan 实例化和顶点着色器展开草叶与草片。
- [《厄灾的默示录》开发者访谈](https://dengekionline.com/articles/84309/)：开发团队明确把草原的“观感和延伸感”视为 BOTW 世界辨识度的核心。由此，本方案优先保证草地整体节奏，而不是追求写实 PBR 草材质。

草片、风场和渐隐参考通用植被渲染技术与公开复现经验。`.grass.extm` 的字段和网格尺寸参考 [ZeldaMods 格式说明](https://zeldamods.org/wiki/Grass.extm)。

## 3. 草图读取与区块更新

将已解包的瓦片放到地形根目录的 `terrain_grass/`。例如，瓦片 `5400000001` 可用以下两种布局：

```text
terrain_grass/5400000001.grass.extm
terrain_grass/5400000000.grass.extm/5400000001.grass.extm
```

每块为 64 × 64 个四字节样本，按行存储 `height, R, G, B`。引擎按 TSCB 瓦片定位，重叠时优先选最细瓦片。在草根位置做双线性采样，颜色按草高加权，避免裸地像素给邻近草叶染色。只有存在 `.grass.extm` 且草高大于零的位置才生成植被。水面以下也剔除。

瓦片 RGB 按标准 sRGB 曲线解码后，再按草高在线性空间插值。两个 LOD 都以该颜色作为草根底色，沿叶片高度逐渐加入贴图的相对亮度，叶尖最多混入 60% 的贴图对比度。相对亮度取采样亮度与贴图可见像素平均亮度之比。草片使用贴图的 Alpha 裁出轮廓。近景草根按各自位置贴合地形，极矮草叶缩窄并减小踩踏偏移。线性瓦片颜色以 16 位归一化格式随实例传入着色器。

LOD0 在 8 × 8 的生成区块内采样 20 × 20 个草丛位置，并对每片草叶的根检查 `GrassCoverAlb`。遮罩按世界 XZ 划分为 12 × 12 的区块。每块按世界坐标哈希生成一个固定的随机旋转角，旋转后的单层遮罩在线性 R 通道达到 191/255 时通过。LOD1 在 16 × 16 的生成区块内采样 40 × 40 个草丛位置，由 `.grass.extm` 确定草地范围。

`GrassCoverage` 以 4 个地形单位为相机锚点网格，每次跨格复用交叠区块。世界坐标和固定种子决定草根，往返或原地转向时位置保持稳定。实例数据包含根位置、草高、法线、宽度和动画参数。渲染器仅在覆盖变化时更新逐帧缓冲，绘制时按视锥筛选区块。

`game.scene` 的 `terrain_details 1` 用 **Terrain Flowers and Ground Details** 替换两层旧花。引擎从 `Terrain.Tex.sbfres` 的 BNTX `array_index` 读取材质 ID 到贴图层的映射，共八组 69 层。立起的草簇、长穗和花草使用交叉卡片，花瓣组使用带茎的斜面，落叶、石粒、贝壳和碎屑贴合地面。草地花在连片草覆盖内成簇生长，每簇使用同一贴图层，并逐株核对草高、草覆盖掩码、坡度和地表材质。沙滩花和湿地叶片需要临水的沙质草地。落叶和木屑随树冠范围分布，石粒只生成在碎石地和砾质土，贝壳只生成在贴近水线的沙滩。所有摆放点按世界坐标生成，并避开道路、水下、陡坡和地形断面。旧场景可继续使用两层原有花卡。

## 4. GPU 动画与着色

`shader_grass.vert` 执行两类弯曲：

- 风将整丛的缓慢摆动与单叶的小幅颤动叠加，位移乘以 `heightWeight²`，根部固定。单叶带有方向不同的静态弯曲，产生适度交叉。
- 踩踏在角色周围 1.25 m 内混合径向与移动方向，草梢最大水平偏移约 0.30 m，同时轻微下压。

`shader_grass.frag` 从草叶或草片贴图读取亮度，以线性 `GrassSpm` 调制高光。两级都采用双面绘制和深度写入，卡片用 Alpha Cutout 保留草叶轮廓。

草叶、草片和地表草冠共用 `meadow_shading.glsl` 的草色校准。校准以参考图上半张《旷野之息》的草地采样为目标，阴影中位色为 `#465E31`，向阳中位色为 `#98C063`。在线性空间收窄瓦片颜色的亮度范围，再分别调整场景的环境光与太阳光贡献。阴影与云层透射率继续作用于太阳光。

场景加载时根据 `.grass.extm` 烘焙一张带 mip 的全局草色覆盖图，使用同一地形坐标对齐草冠和地表。先在线性空间按覆盖率预乘，再以 sRGB 存储 RGB。Alpha 始终保存线性覆盖率。地表在 LOD1 退场区加强草色，在更远处逐渐融入原地表贴图。道路、岩石和水面沿用各自的覆盖规则。[地形材质说明](06-botw-terrain-textures.md)

## 5. 运行路径

把 `Terrain.sbfres` 和 `Terrain.Tex.sbfres` 放在地形根目录的 `source/` 下。场景加载时只解码渲染草地所需的纹理层。地形和草叶使用 VulkCore 自己的网格。缺少档案时仍可加载地形，草叶与草片层需要档案中的贴图。

可直接启动验收场景：

```bash
./build/vulkcore --scene scenes/game.scene --hide-ui
```

不传 `--hide-ui` 时保留编辑器。窗口模式下可按 `F3` 切换工具 UI，按 `F1` 切换全屏。

## 6. 当前验证范围

地形测试使用合成瓦片检查两个 LOD 的草高和 RGB、黑色和最小正高度、裸地和缺失瓦片，以及单层遮罩在相邻区块的旋转差异和草根重建后的稳定性。
