---
name: domdowntool-dev
description: >-
  DomDownTool（卫星图/电子地图/GIS 矢量瓦片下载器、DomDownToolPreview 预览器、FBX/Cesium/GeoTIFF/SHP 导出）
  项目的开发工作手册：项目约束优先级、模块地图、构建与 CTest 命令、测试写法、问题诊断流程、知识沉淀、版本发布。
  只要在这个仓库里做任何事——改或新增 C++ 代码、修 bug、排查崩溃/卡顿/掉帧、加图源或 GIS 图层、改预览器 UI（index.html / SkiaUI）、
  改导出任务、写测试、编译、跑测试、升级版本号、发 GitHub Release、写 docs/knowledge 复盘——都应先使用本技能，
  即使用户没有提到"规范"或"技能"。Use for any work in the DomDownTool repo: building, testing, debugging, adding map providers,
  preview UI, export pipeline, release.
---

# DomDownTool 开发手册

DomDownTool 是 Windows 上的 C++ 地图数据工具：从高德、百度、腾讯、天地图、Google、Bing、ArcGIS、Esri Wayback
下载影像和电子地图瓦片，下载高德/腾讯/百度 Web 矢量 GIS 数据，后处理成 XYZ 金字塔、合并大图、GeoTIFF、
地形/建筑 FBX（面向 UE）、Cesium terrain / 3D Tiles、GeoJSON、SHP。桌面端是 SkiaUI + DX12 的
`DomDownToolPreview.exe`。

这个仓库的维护者已经为 AI 写好了一套严格的规则和大量踩坑记录。本技能的作用是让你**按正确顺序找到它们、
遵守它们，并用项目自己的命令验证结果**，而不是凭通用 C++ 经验自由发挥。

## 1. 规则优先级（先读这里）

从高到低：

1. 用户在当前对话中的明确要求。
2. `AGENTS.md`（AI 硬性要求）。
3. `docs/cpp-code-standard.md`（C++ 规范，**写或改 C++ 前必须读完**，约 300 行）。
4. 当前文件/相邻模块已稳定存在的局部风格。
5. 通用 C++ 最佳实践。

规范里最容易被忽略、且违反后用户一定会指出的几条（细节以规范原文为准）：

- **不要改 `AGENTS.md` 和 `docs/cpp-code-standard.md`**，除非用户明确要求。想补规则，就在最终回复里提建议，
  经验写进 `docs/knowledge/`。
- **重大技术分支先停下确认**：大规模新增/改写、模块边界或公共接口变化、数据格式/缓存/任务配置持久化变化、
  第三方库选型、线程模型、明显的性能/兼容取舍。确认前只做阅读、定位、原型验证。提问时给出目标、方案、影响、推荐和风险。
- **不顺手重构**无关代码；改动围绕当前任务。
- **不新增第三方库**，除非用户同意；基础能力（图像、压缩、网络、解析、加密）优先用已依赖的库
  （OpenCV、libcurl、nlohmann-json、libxml2、GeographicLib、fmt、assimp、Clipper、KTX、protobuf、libtiff、shapelib、Skia/SkiaUI），不手写。
- 内部函数不做防御性判空；对外接口才检查。
- 外部可访问的成员放 `protected`，通过类内实现的 `SetXxx()` / `GetXxx()` 暴露。
- 控制语句一律加大括号；注释用中文、解释"为什么"；TODO 必须写清以后怎么做、为什么现在不做。
- 测试临时文件、调试导出、截图一律放项目根 `tmp/`（已 gitignore），不要散落在仓库里。
- 修 bug 要补"修复前失败、修复后通过"的回归测试。

### 命名：以现有代码为准

规范默认 `camelCase` 函数名，但规范也说"项目已有稳定风格时优先保持一致"。本项目实际风格是：

- 函数、方法：`PascalCase`（`SetMapType`、`MakeUri`、`DownloadRegionsToJson`、测试里的 `TestXxx()`）。
- 新代码私有成员：`camelCase_`（`mapType_`）；老的 `DownToolBase` 里有 `PascalCase` 成员（`CenterLonLat`），改动时跟随所在类。
- 命名空间：核心 `DownTool`，预览器 `DomDownToolPreview`，测试辅助 `postprocess_test`。
- 缩进：新文件 4 空格；`DownToolBase.h` 等老文件用 tab——**改哪个文件就跟哪个文件**，不要整文件转换。
- 仓库没有 `.clang-format`，不要跑全文件格式化（会制造无关 diff）。

## 2. 开工前：按任务类型读对应文档

不要一上来就全仓库搜索。先用下表定位，读相关文档的对应章节（文档普遍较长，按标题跳读）：

| 任务涉及 | 先读 |
| --- | --- |
| 任何 C++ 改动 | `docs/cpp-code-standard.md` |
| 模块在哪、类怎么继承、数据怎么流动 | `references/architecture.md`（本技能） |
| 编译、CTest、加测试、工具链报错 | `references/build-and-test.md`（本技能）+ `docs/knowledge/build-and-toolchain.md` |
| 命令行 `DomDownTool.exe` 参数、图源、输出模式 | `docs/satellite-download.md` |
| `AmapGisDownload.exe`、高德 GIS PNG 渲染 | `docs/amap-gis-download.md`、`docs/knowledge/amap-vector-tile.md` |
| 腾讯 / 百度矢量 GIS | `docs/knowledge/tencent-vector-tile.md`、`docs/knowledge/baidu-vector-tile.md` |
| 预览器导出页、导出任务、任务复用/重命名 | `docs/preview-export.md`、`docs/design/download-component-model.md`、`docs/knowledge/export-task-reuse.md` |
| 重切片、GCJ02 去偏、合并大图、FBX 贴图/网格 | `docs/design/tile-postprocess-pipeline.md` |
| Cesium terrain / 3D Tiles | `docs/design/cesium-3d-tiles-export.md`、`tools/cesium-preview/README.md` |
| 坐标系、高程、UE GeoReferencing | `docs/knowledge/coordinate-and-elevation.md`、`docs/knowledge/ue-fbx-material-import.md` |
| 多区域、排除区、平整区域 | `docs/knowledge/download-region-filtering.md` |
| 建筑生成、贴图选择 | `docs/knowledge/gis-building-reference-analysis.md` |
| 地形简化 / TIN | `docs/knowledge/terrain-simplification-study.md` |
| Esri Wayback | `docs/knowledge/esri-wayback.md` |
| 崩溃、异常退出 | `docs/knowledge/crash-and-exception.md` |
| 卡顿、掉帧、慢、缓存/漏瓦片 | `docs/knowledge/performance.md` |
| 代理、HTTPS、连不上 | `docs/knowledge/network-and-proxy.md` |
| SkiaUI 按钮点不动、滚动条、输入框、取消不生效 | `docs/knowledge/testing-and-debugging.md` |
| 第三方库 API 约束和踩坑 | `docs/knowledge/third-party-libraries.md` |
| 版本号、GitHub Release、更新器 | `references/release.md`（本技能）+ `docs/README.md` |

`docs/knowledge/` 里的条目通常带"快速检查清单"——遇到同类问题时，先逐条对照清单，往往能直接命中根因。

## 3. 工作流程

### 新功能 / 修改行为

1. 读相关文件与文档，确认现有可复用的函数（规范要求先复用，不重复实现）。
2. 判断是否属于"重大技术分支"；是则停下与用户确认方向。
3. 最小可行改动。改公共接口时同步更新调用方、测试和 `docs/` 中的使用说明。
4. 新增源文件时检查 CMake：`src/*.cpp` 会被 GLOB 进 `DomDownToolCore`，但
   **`src/preview/*.cpp` 必须手动加进 `DomDownToolPreview` 的源列表**，`src/map/` 是单独 `target_sources`。
   见 `references/build-and-test.md`。
5. 补测试 → 构建 → 跑相关测试 → 有条件时跑全量 CTest。

### Bug、崩溃、异常行为、性能问题

规范要求**先诊断再修改**，不要猜着改：

1. 看日志、错误信息、崩溃栈、返回码、复现条件。预览器的日志在 exe 旁的 `logs\DomDownToolPreview.log`，
   崩溃转储在 `cache\crash-dumps`；用户反馈问题时先要这两样。
2. 先查 `docs/knowledge/` 对应文档有没有同类记录和检查清单。
3. 看最近 diff（`git log -p`、`git diff`），判断是否上次改动引入；不能解释时再看 `git blame` 和更早的历史修复。
4. 用临时禁用/最小化定位到具体函数和语句；诊断代码只能临时存在。
5. 修复 → 补回归测试（能在修复前失败）→ 清理所有诊断代码、日志、一次性导出 → **清理后重新跑测试**确认结果一致。
6. 有长期价值的问题写复盘（见下一节）。

几个项目里反复出现的根因，排查时优先考虑：

- Release 增量构建后出现莫名其妙的类布局/ABI 崩溃 → 头文件依赖没被 Ninja 跟踪，需要重新配置 + `--clean-first`（`build-and-toolchain.md`）。
- 预览器按钮"测试能过、鼠标点不动" → 缺 `data-action`；动态 HTML 也必须带。
- 取消导出不及时 → 长循环或阶段边界没检查取消回调；取消后的进度回调覆盖了"正在取消"状态。
- 预览混级/大图空白 → 低级别回退瓦片或后处理缓存污染了标准缓存。
- GUI 下任务被判失败 → Windows GUI 进程的标准输出异常（`GuiStandardStreams`）。

### 知识沉淀（`docs/knowledge/`）

根因隐蔽、诊断复杂、容易复发、涉及第三方库不直观用法、平台/编译器差异、性能定位成本高时，修完要写复盘：

- 优先追加到已有分类文档；没有合适的再新建分类文档，并在 `docs/README.md` 加链接。
- 每条包含：**现象、影响范围、根因、排查路径、解决方案、验证方式、可复用经验、快速检查清单**。
  第三方库条目另记版本、关键 API、生命周期/线程约束、参考链接。
- 未确认的内容标"推断"或"待验证"，不要写成结论。
- 普通小改动不写。最终回复说明是否更新了知识文档，没更新说明原因。

本机相关的环境信息（VS 路径、vcpkg 位置、代理端口）写到 `tmp/local-environment/*.md`，不进 git，不写密钥。

## 4. 构建与测试速查

完整说明、坑和新增测试的写法见 `references/build-and-test.md`。核心命令（PowerShell，需在 VS 开发者环境中）：

```powershell
# 推荐：用本技能自带脚本，自动定位 VS、进入 x64 开发环境
powershell -NoProfile -ExecutionPolicy Bypass -File .claude/skills/domdowntool-dev/scripts/dev.ps1 -Preset x64-release -Configure
powershell -NoProfile -ExecutionPolicy Bypass -File .claude/skills/domdowntool-dev/scripts/dev.ps1 -Preset x64-release -Target DomDownToolPreview
powershell -NoProfile -ExecutionPolicy Bypass -File .claude/skills/domdowntool-dev/scripts/dev.ps1 -Preset x64-release -Test "ExportTaskManager|DownloadRegion"

# 等价的手动命令（已在开发者终端时）
cmake --preset x64-release
cmake --build ..\out\DomDownTool\build\x64-release --target DomDownToolPreview
ctest --test-dir ..\out\DomDownTool\build\x64-release -R DownloadRegionTest --output-on-failure
```

要点：

- 构建目录在仓库**外面**：`<仓库父目录>/out/DomDownTool/build/<preset>`；vcpkg 在 `<仓库父目录>/out/vcpkg`
  （首次配置会自动 clone 维护者 fork 的 vcpkg 并编译全部依赖，耗时很长，属正常）。
- 只支持 Windows + MSVC + Ninja；预览器和预览器测试只在 `DOMDOWNTOOL_BUILD_PREVIEW=ON` 下生成。
- 默认跑的测试不联网。联网/真实数据测试需要 `DOMDOWNTOOL_RUN_REAL_DATA_TESTS=1` 或
  `DOMDOWNTOOL_RUN_REAL_DATA_FBX_TESTS=1`，只在用户要求或确有必要时开启。
- 构建、测试跑不了（缺环境、首次 vcpkg 太久、无网络）时，如实说明哪些没验证，不要声称通过。

## 5. 版本与发布

见 `references/release.md`。要点：版本号只有两处要改——`CMakeLists.txt` 的 `project(... VERSION a.b.c.d)` 和
`vcpkg.json` 的 `"version": "a.b.c"`；Release 标签与 EXE 版本一致（`v1.3.2.0`），附件名 `DomDownToolPreview.exe`
或按架构 `DomDownToolPreview-x64.exe`。创建 tag、推送、发 Release 都是对外操作，先征得用户确认。

## 6. 提交信息

跟随仓库历史：**中文**，标题一句话概括"做了什么"，以动词开头（新增 / 修复 / 接入 / 支持 / 记录 / 优化 / 升级至），
多项用"，"连接；正文按功能分段，说明用户可见变化、实现要点和补充的测试。例如：

```
修复 HTTPS 瓦片加载失败及旧视口请求占用下载线程

预览视口变化后取消旧请求，下载线程只处理当前可见瓦片。

补充慢速 HTTP 服务器下的取消与重排回归测试。
```

只在用户要求时提交或推送。

## 7. 结束前自检

最终回复要覆盖规范第 13 节要求的内容。逐项确认：

- [ ] 改了什么（按文件/模块），属于 bug 修复、功能、重构还是格式调整。
- [ ] 运行了哪些构建和测试命令、结果如何；哪些没有验证以及原因。
- [ ] 是否偏离规范；偏离点和原因。
- [ ] 是否更新了 `docs/`（使用说明、设计、knowledge 复盘）；没更新的理由。
- [ ] `tmp/` 中保留了什么供用户检查；其余临时产物已清理。
- [ ] 没有遗留调试日志、注释掉的代码、一次性测试分支。
- [ ] 没有改动 `AGENTS.md` / `docs/cpp-code-standard.md`（除非用户要求）。
