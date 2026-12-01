# SceneSatellite 无界面地图与 GIS 导出

单次调用可导出一个底图、任意组合的高德／腾讯／百度 GIS 图层，以及同一范围的 WGS84 GeoJSON。可用转换记录加 UE 平面偏移定位，也可直接使用 WGS84 经纬度。构建目标为 `SceneSatellite`，用 `--help` 查看参数。进程成功时返回 0，失败时返回非零并向 stderr 写入原因。

## 常见调用

以下 PowerShell 示例使用同一个中心点，半径 100 米。路径相对于当前工作目录。

```powershell
$area = @('--center-lon', '116.418221', '--center-lat', '39.889013', '--radius-m', '100')

# 只下载百度卫星图。
.\SceneSatellite.exe @area --source baidu --zoom 18 --out baidu.png

# 只导出三家图源在该范围内提供的全部 GIS 类别。
.\SceneSatellite.exe @area --download-gis all --types all --geojson features.geojson

# ArcGIS 影像 + 高德建筑 + 腾讯道路，同时保存原图、叠加图、场景元数据和 GeoJSON。
.\SceneSatellite.exe @area --source arcgis --zoom 18 --download-gis amap,tencent `
    --types amap:building,tencent:road --color 'amap:building=#FFA50080' `
    --color 'tencent:road=#FF0000' --out site.png --geojson site.geojson

# 单独输出透明背景的 GIS 图，读取本地的百度数据。
.\SceneSatellite.exe @area --source none --zoom 18 --gis-baidu baidu.geojson `
    --types water,road --color 'water=#168BFF' --out water-roads.png --offline
```

## 来源和图层

- `--source` 选择底图。卫星影像支持 `google`（默认）、`amap`、`baidu`、`tencent`、`bing`、`arcgis`、`tianditu` 和 `tianditu.multidate`。电子地图使用 `amap.electronic`、`baidu.electronic`、`tencent.electronic`，高德透明路网使用 `amap.roads`。可导出的图源与预览器使用同一个构造入口。Esri Wayback 目前仅供项目在线预览。
- `--zoom` 控制影像采样层级，取值 1–22。Google 和高德卫星默认 22，其他来源及纯 GIS 图默认 18。图商实际有瓦片的层级随地区变化。天地图多时相默认使用最新 WMTS，可传 `--year 2020` 等四位年份。
- `--download-gis` 可传任意来源子集，例如 `amap,baidu`，`all` 选择三家。同一来源也可用 `--gis-amap FILE`、`--gis-tencent FILE` 或 `--gis-baidu FILE` 读取本地 FeatureCollection，支持 WGS84 和标明 coordinateSystem 的 GCJ-02。每个来源选择在线或本地其一。
- `--types` 可选 `point,road,highway,subway,green,water,building,boundary,other` 中的一种或多种，或用 `all`。无前缀的类别作用于所有选中的来源，带前缀的类别仅作用于对应来源，两者取并集。
- `--color` 可多次使用。`road=#FF0000` 控制所有来源的道路，`tencent:road=#00FF0080` 优先控制腾讯道路。末两位可省略，`00` 为全透明，`FF` 为不透明。PNG 按面、线、点的顺序绘制。颜色只影响绘图。

## 输出文件

| 请求 | 产物 |
| --- | --- |
| 只传 `--geojson FILE` 并选择 GIS | 仅写指定的 GeoJSON，无需底图瓦片，不受 PNG 像素数限制 |
| 底图 + `--out site.png` | `site.png` 和场景元数据 `site.json` |
| 底图 + GIS + `--out site.png` | 原图 `site.png`、组合图 `site.gis.png` 和 `site.json` |
| `--source none` + GIS + `--out layers.png` | 透明背景的 `layers.png` 和 `layers.json`，使用标准 Web Mercator 像素网格 |

所有图片模式均可在选有 GIS 时追加 `--geojson`。GeoJSON 是 WGS84 的 FeatureCollection，经度在前，纬度在后。每个要素的 `properties.provider` 和 `properties.gis_category` 分别表示来源及统一类别，原图层名、名称、高度等图商属性随要素保留。范围按场景四角过滤，相交建筑保留完整轮廓。没有符合条件的要素时返回空集合。各输出文件须使用空闲的文件名。

旧的建筑测绘命令继续可用。只指定底图、一个或全部在线 GIS 来源（或本地文件）和 `--out` 时，沿用建筑轮廓及高度标注，腾讯为黄色、高德为绿色、百度为紫色。标注 m 的高度来自米制字段，星号表示图源原值。`site.json` 中的 `building_features` 保留索引、高度、单位与轮廓像素。显式加 `--types all` 即切换为通用图层导出。纯 GIS、GeoJSON 或自定义颜色模式下，省略 `--types` 默认选全部类别。

## 场景坐标与缓存

```powershell
.\SceneSatellite.exe --record "转换记录-1793167960334-1.txt" --x-cm -36900 --y-cm -20800 --radius-m 40 --zoom 22 --cache "D:\地图缓存\Google地图" --out "D:\测绘\院落.png"
.\SceneSatellite.exe --center-lon 116.418221 --center-lat 39.889013 --x-cm 10000 --y-cm 0 --locate
```

`--record` 读取 UTF-8 转换记录中的 WGS84 中心，也可显式传入经纬度。适用于以该中心为原点、UE +X 朝东、+Y 朝南、无额外旋转或缩放的球面场景。半径以米表示，导出覆盖该半径正方形的原始像素外包框。每一角和局部 UE 坐标均写入同名 JSON。坐标由本地切平面换算为 WGS84，经图源投影转换为瓦片像素。跨日期变更线的区域请分开导出。

`--offline` 仅使用该图源指定层级的本地瓦片。裁切缺少原生瓦片会返回失败并报告坐标。更低层级需显式指定。层级反映瓦片采样密度，屋檐的实际细节和建筑侧倾仍取决于原始航片。

对已量出影像偏移的场景可传 `--image-east-m` 和 `--image-south-m`，表示从真实地理位置到影像采样位置的偏移。GeoJSON 始终使用场景的真实地理坐标。

默认在程序旁的 `cache` 下读取各图源缓存。可用 `--cache` 指定所选底图的原生缓存，用 `--gis-cache` 指定含各图商目录的 GIS 缓存根目录。显式指定 `--cache` 而不传 `--gis-cache` 时，GIS 默认使用该底图缓存的父目录。多时相最新影像读取缓存根目录中的 `latest`，历史影像离线裁图需用 `--cache` 指向对应年份已解析的具体图层目录。`--offline` 下的 GIS 数据从本地 GeoJSON 读取。
