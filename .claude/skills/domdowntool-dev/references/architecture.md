# DomDownTool 架构地图

用于快速定位"这件事的代码在哪"。行数和文件随开发变化，拿不准时以 `CMakeLists.txt` 和实际代码为准。

## 目录

- [构建目标](#构建目标)
- [核心库：下载器继承树](#核心库下载器继承树)
- [GIS 矢量数据](#gis-矢量数据)
- [后处理与导出](#后处理与导出)
- [预览器 DomDownToolPreview](#预览器-domdowntoolpreview)
- [坐标系约定](#坐标系约定)
- [其他目录](#其他目录)
- [常见改动的落点](#常见改动的落点)

## 构建目标

| 目标 | 入口 | 说明 |
| --- | --- | --- |
| `DomDownToolCore`（静态库） | `src/*.cpp`（GLOB）+ `src/preview/MapViewport.cpp` + `src/map/*.cpp`（Windows） | 所有下载、解码、后处理、导出逻辑；C++20；protobuf 从 `proto/amap_vector_tile.proto` 生成到构建目录 `generated/` |
| `DomDownTool.exe` | `src/main.cpp` | 栅格/卫星图命令行下载，`--provider gaode,baidu,tencent,tianditu,google,bing,arcgis` |
| `AmapGisDownload.exe` | `src/amap_gis_main.cpp` | 高德 GIS 下载并渲染透明 PNG |
| `DomDownToolPreview.exe`（WIN32） | `src/preview_main.cpp` + `src/preview/*.cpp`（**手动列出**） | SkiaUI + DX12 桌面预览器；C++23 `/permissive-`；依赖 webview 0.12.0（FetchContent） |
| 测试 | `tests/*.cpp` | 见 `build-and-test.md` |

全部静态链接 MSVC 运行时（`/MT`），有 `*StaticMsvcRuntimeTest` 用 dumpbin 校验不依赖 VC++ 运行库 DLL。

## 核心库：下载器继承树

```
DownToolBase                      include/DownToolBase.h —— 通用工作流：范围→瓦片、curl multi 并发、缓存、
│                                  进度/取消回调、后处理（XYZ 金字塔、合并大图、FBX）
└─ GoogleDownBase                 标准 Google/XYZ 网格
   ├─ GCJ02GoogleDownBase         GCJ-02 偏移源：WGS84ToGCJ02 等转换、去偏采样
   │  ├─ GaoDeDown                Satellite / Electronic / RoadNetworkOverlay
   │  ├─ TencentDown              自定义 Y 轴（ToTencentY）
   │  ├─ BaiduDown                BD09 + 百度自有格网
   │  └─ GoogleDown
   ├─ BingDown
   ├─ ArcGISDown
   ├─ EsriWaybackDown             历史影像，按 release 版本隔离缓存
   ├─ TianDiTuDown
   │  └─ TianDiTuMultidateDown    多时相（年份）
   └─ AmapVectorPngDownloader     把高德 GIS 渲染成 PNG 瓦片后复用同一套后处理
```

设计原则（`docs/design/tile-postprocess-pipeline.md`）：**父类管流程，子类管图源差异**。子类通常只覆写
`MakeUri`、占位图/无效瓦片判定（`IsUnavailableTileFile`、`IsUnavailableTileResponseHeader`）、坐标与采样。
新增图源时先找最接近的现有子类照着做，不要在父类里加 `if (provider == ...)`。

关键数据类型在 `include/DataType.h`（`LonLat`、`Tile`、`IntVector2` 等）；
下载范围：`DownloadRegion.h`（多区域，含 Include / ExcludeGis 等角色）、`KmlDownloadRange.h`、`GeographicPolygon.h`、
`TerrainFlattenRegion.h`（平整区域）。

网络：libcurl；Windows 系统代理检测在 `src/SystemProxy.cpp`（不要依赖 libcurl 默认行为，见 `network-and-proxy.md`）。

## GIS 矢量数据

| 来源 | 格网 | 下载 | 解码 | 备注 |
| --- | --- | --- | --- | --- |
| 高德 | `AmapVectorTileGrid` | `AmapVectorDownloader` | `AmapVectorDecoder`（protobuf） | 数据保持 GCJ-02；`AmapVectorFeature` 是通用要素结构 |
| 腾讯 | GCJ-02 Web Mercator XYZ | `TencentVectorDownloader` | `TencentVectorDecoder` | 分类规则 `src/TencentVectorLayerRules.inc`，由 `tools/tencent-gis-prototype/generate-layer-rules.mjs` 生成 |
| 百度 | `BaiduVectorTileGrid` | `BaiduVectorDownloader` | `BaiduVectorDecoder` | 结果统一为 WGS84；分类 `BaiduVectorClassification` |
| 本地 SHP | — | — | `Wgs84ShapefileReader` | 保留原始 WGS84 |

下游：`GisSpatialFilter`（按区域裁切/排除，只处理解码副本）、`GisSpatialIndex`（四叉树）、
`AmapVectorShapefileWriter`（SHP）、GeoJSON 写出、`AmapVectorPngDownloader`（PNG 渲染）、
`src/map/PointLabel`、`PointSymbol`（点标注与图标，预览和 PNG 导出共用，依赖 Skia）。

腾讯、百度新协议先在 `tools/*-gis-prototype/`（Node.js 前端验证页）里对照，再接入 C++。

## 后处理与导出

- **XYZ 金字塔 / 合并大图 / FBX 地形底板**：在 `DownToolBase` 后处理流程中；目标网格固定 Google/XYZ、`proj=3857`。
- **FBX 地形**：`FbxTerrainTriangulator`（TIN，CDT 三方库在 `third_party/CDT`）、`FbxTerrainRegionClipper`、
  `FbxDistanceLod`（按距离分档贴图尺寸/面数）；高程来自 `CopernicusDem`。
- **建筑 FBX**：`AmapBuildingFbxExporter`（墙体/屋顶贴图来自仓库 `贴图/` 目录，选图规则与 Cesium 共享）。
- **Cesium**：`CesiumTerrainExporter.cpp`、`CesiumBuildingExporter.cpp`、`CesiumGlbWriter`、`CesiumTextureEncoder`（KTX2）、
  `CesiumExportSupport`；验证页 `tools/cesium-preview/`。
- **GeoTIFF**：`GeoTiffExporter`（DOM/DEM，EPSG:3857，流式分块，必要时 BigTIFF）。

## 预览器 DomDownToolPreview

| 模块 | 职责 |
| --- | --- |
| `resources/preview/index.html` | 整个 UI 的 HTML/CSS，编译进 RC 资源（改了它会触发 `PreviewResources.rc` 重编） |
| `PreviewController.cpp`（最大的文件） | UI 事件分发、状态、与各子系统协作；`ElementEvent` 按 `data-action` 路由 |
| `PreviewRangeEditor.cpp` / `DownloadRangeEditor` | 范围编辑：绘制、多区域、命名、撤销重做 |
| `MapViewport`、`MapRenderer`、`TileImageCache`、`TileDownloadQueue` | 地图视口数学、底图绘制、瓦片图像缓存、预览下载队列（旧视口请求要能取消） |
| `GisOverlayRenderer`、`GisMeshBuilder`、`Dx12GisRenderer` | GIS 叠加：网格构建（相对原点存顶点防 float 精度损失）、DX12 绘制 |
| `FbxPreviewRenderer`、`Dx12FbxRenderer` | 导出结果的 FBX 3D 预览 |
| `ExportTaskManager.cpp` | 导出任务队列、取消、进度、历史记录、任务复用 |
| `ExportComposer.cpp`、`ExportGroupedExport.cpp`、`ExportImageComposer.cpp`、`ExportDistanceLodUi.cpp` | 导出配置组件模型（`download-component-model.md`）→ 具体导出执行 |
| `AmapPlaceSearch`、`AmapWebViewSearch`、`SearchTrace` | 地名搜索（WebView 方案） |
| `TianDiTuMultidateWebViewSession`、`WaybackCatalog`、`WaybackPreview` | 天地图多时相会话、Esri Wayback 目录与预览 |
| `GitHubUpdate.cpp` + `resources/preview/GitHubUpdate.ps1` | 检查 GitHub Releases、更新并重启 |
| `GuiStandardStreams` | WIN32 GUI 进程的标准输出处理 |

SkiaUI 要点（详见 `docs/knowledge/testing-and-debugging.md`）：

- 可点击按钮必须有 `data-action`，只有 `id` 不会产生点击回调；动态生成的 HTML 也一样。
- 局部刷新替换滚动容器**内部**的内容层（如 `export-panel-scroll-content`），不要替换滚动容器本身，否则滚动位置丢失。
- 滚动容器需要内容层预留右侧安全距离；输入框不要用右对齐（光标/选区坐标会错位）。
- SkiaUI 来自维护者的 vcpkg registry，并有 overlay 补丁 `cmake/vcpkg-overlays/skiaui/`。

线程：UI 运行时调用和渲染保持在 UI 线程；网络/导出在后台线程，回调回到 UI 前注意对象生命周期
（`PreviewController.h`、`WaybackCatalog.h` 的析构顺序注释）。

## 坐标系约定

- 用户输入中心点：**WGS84**，参数顺序 `--lon`、`--lat`。
- 高德/腾讯源数据：GCJ-02；百度：BD09 + 自有格网；输出瓦片：WGS84 语义的 Google/XYZ（EPSG:3857）。
- FBX 平面模式用 Web Mercator，球面模式经 WGS84 ECEF → 中心 ENU；与 UE GeoReferencing 的差异见
  `docs/knowledge/coordinate-and-elevation.md`。
- `DataType.h` 中部分距离单位是厘米（UE 单位），读字段注释再用。

## 其他目录

- `third_party/CDT`（约束 Delaunay 三角化，header-only）、`third_party/hmm`。
- `tools/unreal-legacy-plane/`：旧平面网格的 UE 坐标兼容代码，不参与本项目构建。
- `贴图/`：建筑墙体/屋顶贴图库，导出时使用。
- `cmake/vcpkg-overlays/`：assimp（FBX 外部贴图路径补丁）、skiaui 的 overlay port。

## 常见改动的落点

| 想做 | 主要改 | 别忘了 |
| --- | --- | --- |
| 新增栅格图源 | 新 `XxxDown` 子类（include + src）；`src/main.cpp` 的 `MapProvider`/`ParseProvider`/`GetProviderName`/帮助文本 | 预览器图源列表与导出组件；`TileProviderUrlTest`；`docs/satellite-download.md` 地图源表 |
| 新增 GIS 图层分类 | 对应 Decoder/Classification；PNG 渲染颜色 | GeoJSON/SHP 输出、预览叠加、`docs/amap-gis-download.md` 类型表、相关 VectorTest |
| 新增导出组件/参数 | `ExportComposer`、`ExportGroupedExport`、`index.html` | 任务配置持久化与旧任务兼容（属于"重大分支"，先确认）；`ExportTaskManagerTest`；`docs/preview-export.md` |
| 改预览 UI | `index.html` + `PreviewController.cpp` | `data-action`；滚动/缩放下的离屏 UI 测试（`PreviewRangeEditorTest`、`PreviewSearchUiTest`） |
| 长耗时导出阶段 | 对应导出代码 | 内部循环 + 阶段边界检查取消；进度回调不覆盖取消状态 |
| 新增 `src/preview/*.cpp` | `CMakeLists.txt` 中 `DomDownToolPreview` 源列表 | 预览器 UI 测试会自动带上该列表里的源文件 |
