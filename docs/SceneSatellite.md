# 以 UE 坐标下载卫星影像

构建目标为 `SceneSatellite`。把控制台程序放在 DomDownTool 的缓存目录旁，或用 `--cache` 指定单一图源的原生 XYZ 缓存。默认图源为 Google，默认层级 22。支持 `--source amap`。

```powershell
.\SceneSatellite.exe --record "转换记录-1793167960334-1.txt" --x-cm -36900 --y-cm -20800 --radius-m 40 --zoom 22 --cache "D:\地图缓存\Google地图" --out "D:\测绘\院落.png"
.\SceneSatellite.exe --center-lon 116.418221 --center-lat 39.889013 --x-cm 10000 --y-cm 0 --locate
```

`--record` 读取 UTF-8 转换记录中的 WGS84 中心，也可显式传入经纬度。适用于以该中心为原点、UE +X 朝东、+Y 朝南、无额外旋转或缩放的球面场景。半径以米表示，导出覆盖该半径正方形的原始像素外包框。每一角和局部 UE 坐标均写入同名 JSON。坐标由本地切平面换算为 WGS84，经图源投影转换为瓦片像素。跨日期变更线的区域请分开导出。

`--offline` 仅使用该图源指定层级的本地瓦片。裁切缺少原生瓦片会返回失败并报告坐标。更低层级需显式指定。PNG 与 JSON 成对保存，新输出需用空闲的文件名。层级反映瓦片采样密度，屋檐的实际细节和建筑侧倾仍取决于原始航片。
