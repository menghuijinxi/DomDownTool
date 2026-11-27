# 以 UE 坐标下载卫星影像

构建目标为 `SceneSatellite`。把控制台程序放在 DomDownTool 的缓存目录旁，或用 `--cache` 指定单一图源的原生 XYZ 缓存。默认图源为 Google，默认层级 22。支持 `--source amap`。

加上 `--download-gis all` 即按同一目标点和半径下载高德、腾讯、百度的建筑 GIS，输出原图、标注图和 JSON。也可用 `--download-gis tencent` 仅取一个来源。原始矢量缓存根目录默认使用卫星缓存的父目录，必要时以 `--gis-cache` 指定 DomDownTool 的 cache 根目录。离线时使用已经导出的 GeoJSON。

```powershell
.\SceneSatellite.exe --record "转换记录-1793167960334-1.txt" --x-cm -36900 --y-cm -20800 --radius-m 40 --zoom 22 --cache "D:\地图缓存\Google地图" --out "D:\测绘\院落.png"
.\SceneSatellite.exe --center-lon 116.418221 --center-lat 39.889013 --x-cm 10000 --y-cm 0 --locate
```

`--record` 读取 UTF-8 转换记录中的 WGS84 中心，也可显式传入经纬度。适用于以该中心为原点、UE +X 朝东、+Y 朝南、无额外旋转或缩放的球面场景。半径以米表示，导出覆盖该半径正方形的原始像素外包框。每一角和局部 UE 坐标均写入同名 JSON。坐标由本地切平面换算为 WGS84，经图源投影转换为瓦片像素。跨日期变更线的区域请分开导出。

`--offline` 仅使用该图源指定层级的本地瓦片。裁切缺少原生瓦片会返回失败并报告坐标。更低层级需显式指定。PNG 与 JSON 成对保存，新输出需用空闲的文件名。层级反映瓦片采样密度，屋檐的实际细节和建筑侧倾仍取决于原始航片。

可以用同一工程的 `AmapGisDownload.exe --source tencent --lon 116.39148 --lat 39.91274 --radius 250 --types building --geojson buildings.geojson` 取得建筑要素；高德和百度分别指定 `amap`、`baidu`。给 SceneSatellite 追加 `--gis-tencent buildings.geojson`，也可组合 `--gis-amap`、`--gis-baidu`。程序另存 `.gis.png`，其中腾讯为黄色、高德为绿色、百度为紫色。标注 m 的高度来自米制字段，星号表示图源原值。JSON 保留要素在输入集合中的索引、高度字段、单位与轮廓像素。对已量出影像偏移的场景可传 `--image-east-m` 和 `--image-south-m`；两者表示从真实地理位置到影像采样位置的偏移。原点和导出的地理坐标仍使用场景本身的 WGS84 定义。
