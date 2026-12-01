# BOTW water data

`assets/terrain/terrain_water` contains the extracted `.water.extm` tiles from
`botw-tools-master/terrain_water`. The directory grouping follows the source
SARC layout: a group such as `54000000D8.water.extm` contains the four possible
tiles `54000000D8` through `54000000DB`.

Each file is a native 64×64 little-endian grid. Every sample is 8 bytes:

| Offset | Type | Meaning |
| --- | --- | --- |
| `0x00` | `uint16` | Water height sample |
| `0x02` | `uint16` | Flow X, decoded as `value - 0x8000` |
| `0x04` | `uint16` | Flow Z, decoded as `value - 0x8000` |
| `0x06` | `uint8` | Reserved |
| `0x07` | `uint8` | Water material index, 0–7 |

`MainField.tscb` supplies the matching tile coordinate and the shared maximum
height. VulkCore converts a sample to world Y with
`sample / 65535.0 * maximumHeight`; values 0 and 1 are the BOTW no-surface
sentinels. Flow and material values are carried in the generated water mesh
(vertex color RG/B, with alpha `0.5` marking extm data) and consumed by the
water shader.

## 原版地形水材质

现有 Switch `Terrain.sbfres` 中的 `TeraWater` 组使用 `uking_terrain_water`，绑定 `WaterAlb`、`WaterNrm`、`WaterEmm`，并声明 `tera_water` 和 `tera_height` 输入。配套 `Terrain.Tex.sbfres` 提供八层 7×1 RGBA16F 色表、八层 512×512 BC5 法线与八层 512×512 BC4 遮罩。

Switch 1.5.0 的符号记录了 `agl::lght::LocalReflection` 的线性深度复制、深度过滤和反射绘制，也记录了 `PlanarReflection`。符号证明这些模块存在。地形水的实际调用路径、色表各列用途以及原版混合参数仍待核对。[局部反射符号](https://github.com/zeldaret/botw/blob/5c1f5d1d8021b6202de6b5e5b2bfa378765c2b00/data/uking_functions.csv#L100239-L100272) · [平面反射符号](https://github.com/zeldaret/botw/blob/5c1f5d1d8021b6202de6b5e5b2bfa378765c2b00/data/uking_functions.csv#L101100-L101106)

VulkCore 按水材质 ID 读取这三组原版纹理。BFRES 加载器将色表解码为线性 RGBA8，法线的 XY 分量和遮罩合成一个数组。屏幕空间倒影、指数吸收的系数、色表列的选择及浅水泡沫范围由 VulkCore 实现。[水材质](../shaders/src/shader_water.frag) · [反射与折射](../shaders/src/water_optics.glsl)
