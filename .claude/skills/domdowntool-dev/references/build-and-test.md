# 构建与测试

## 目录

- [环境前提](#环境前提)
- [配置与构建](#配置与构建)
- [运行测试](#运行测试)
- [新增测试](#新增测试)
- [新增源文件](#新增源文件)
- [已知的构建坑](#已知的构建坑)

## 环境前提

- Windows + Visual Studio（MSVC，C++ 桌面开发工作负载）+ Ninja + CMake ≥ 3.24。VS 自带 CMake 和 Ninja，
  在"开发者 PowerShell / x64 Native Tools"中可直接用。
- 普通 PowerShell 里 `cmake` 通常不在 PATH——使用本技能的 `scripts/dev.ps1`，它通过 `vswhere` 找到 VS，
  导入 `VsDevCmd` 的 x64 环境后再执行命令。
- 首次配置：`IS_AUTODOWNLOAD_VCPKG=ON`（默认）时会把维护者 fork 的 vcpkg clone 到 `<仓库父目录>/out/vcpkg`，
  并按 `vcpkg.json` 编译 OpenCV、Skia/SkiaUI、assimp、protobuf 等全部依赖（x64-windows-static）。耗时很长、
  需要网络，是正常现象；先告诉用户预计耗时，不要反复重试或中途杀掉。
- `DomDownToolPreview` 还会通过 FetchContent 拉取 `webview` 0.12.0。
- 如果存在 `tmp/local-environment/`（不进 git），里面记录了本机的 VS 路径、vcpkg 位置、代理设置和长时间构建的启动方式，
  动手前先看。

## 配置与构建

预设（`CMakePresets.json`）：`x64-debug`、`x64-release`、`x86-debug`、`x86-release`（均 Ninja、静态运行时、
`DOMDOWNTOOL_BUILD_PREVIEW=ON`，vcpkg triplet 为 `x64-windows-static` / `x86-windows-static`）。
构建目录：`<仓库父目录>/out/DomDownTool/build/<preset>`。文件里另有 `linux-debug`、`macos-debug`，是 VS 模板遗留，项目不支持。

```powershell
$dev = ".claude/skills/domdowntool-dev/scripts/dev.ps1"
powershell -NoProfile -ExecutionPolicy Bypass -File $dev -Preset x64-release -Configure      # 配置
powershell -NoProfile -ExecutionPolicy Bypass -File $dev -Preset x64-release                 # 全部构建
powershell -NoProfile -ExecutionPolicy Bypass -File $dev -Preset x64-release -Target DomDownToolCore
powershell -NoProfile -ExecutionPolicy Bypass -File $dev -Preset x64-release -Target DomDownToolPreview -CleanFirst
```

`dev.ps1` 的参数：`-Configure` 强制重新配置（构建目录里没有 `CMakeCache.txt` 时会自动配置）；`-Target` 为空时构建全部目标；
`-CleanFirst` 先清理再构建；`-Test <正则>` 构建后跑 CTest；`-RealData` 打开联网测试（见下文）；`-NoBuild` 跳过构建。

已在开发者终端中时的等价命令：

```powershell
cmake --preset x64-release
cmake --build ..\out\DomDownTool\build\x64-release --target DomDownToolPreview
```

选择构建范围的经验：

- 只改了核心库：构建 `DomDownToolCore` 和相关测试目标即可，快得多。
- 改了 `src/preview/*` 或 `index.html`：构建 `DomDownToolPreview` 以及引用这些源文件的预览测试目标。
  有几个核心测试也直接编入个别预览源文件，见"新增源文件"。
- 改了 `src/cli/*`：构建 `SceneSatellite`；`gis_style.cpp` 同时编进 `AmapGisDownload`。
- 改了公共头文件：相关目标都要重编；如果之后出现类布局不一致的崩溃，见下文"已知的构建坑"。

产物：`..\out\DomDownTool\build\x64-release\{DomDownTool,AmapGisDownload,SceneSatellite,DomDownToolPreview}.exe`。
构建后会把 ktx、polyclipping、shapelib、spdlog 的许可证复制到 exe 旁的 `licenses/`，发布时一起带上。

运行日志：预览器写 exe 旁的 `logs\DomDownToolPreview.log`（10 MB 滚动，保留 4 份历史）；命令行工具不写文件，
警告和错误打印到控制台。启动前设置 `SPDLOG_LEVEL=debug`（或 `PreviewTile=debug` 这类按模块的写法）可打开调试记录。

## 运行测试

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File $dev -Preset x64-release -Test "DownloadRegion|GisSpatial"
powershell -NoProfile -ExecutionPolicy Bypass -File $dev -Preset x64-release -Test "."        # 全量
powershell -NoProfile -ExecutionPolicy Bypass -File $dev -Preset x64-release -Test "ExportTask" -NoBuild   # 不构建，只重跑
# 或
ctest --test-dir ..\out\DomDownTool\build\x64-release -R ExportTaskManagerTest --output-on-failure
```

`-Test` 默认先构建再跑 CTest：指定了 `-Target` 只构建该目标，否则构建全部。CTest 本身不会编译，测试 exe 过期时跑的是旧代码。
测试名大多就是目标名；同一个 exe 换参数注册的测试在括号里注明。主要有：

- 命令行行为：`SatelliteDownload*Test`、`TencentElectronicDownloadDryRunTest`、`BaiduElectronicDownloadDryRunTest`、
  `AmapGisDownload*Test`、`SceneSatelliteHelp`、`SceneSatelliteOrigin`、`SceneSatelliteNativeCrop`。名字带 `Invalid` 的和
  `SatelliteDownloadUnsupportedElectronicTest` 设置了 `WILL_FAIL`，进程返回非零才算通过。
  `SceneSatelliteNativeCrop` 用 Python 运行 `tests/scene_satellite_cli.py`，离线、只用标准库；配置时找不到 Python 3 就不注册，
  CTest 列表里直接没有它，不会报错。
- 核心：`PostProcessPyramidTest`、`PostProcessMergedImageTest`、`PostProcessFbxTest`、`SphereFbxCoordinatesTest`、
  `FbxTerrainRegionClipperTest`、`FbxDistanceLodTest`、`FbxTerrainTriangulatorTest`、`CopernicusDemTest`、`CesiumExportTest`、
  `GeoTiffExporterTest`、`BaiduProjectionTest`、`TileProviderUrlTest`、`WaybackTest`、`TianDiTuDownloadTest`、
  `TianDiTuMultidateDownloadTest`（另有 `TianDiTuMultidateEmptyHistoryTest`，参数 `--empty-history`）、
  `AmapVectorGeoJsonTest`、`TencentVectorTest`、`BaiduVectorTest`、`AmapVectorShapefileTest`、`AmapVectorPngTileTest`、
  `Wgs84ShapefileReaderTest`、`AmapBuildingChunkTest`、`MapViewportTest`、`AmapPlaceSearchTest`、`KmlDownloadRangeTest`、
  `DownloadRegionTest`、`GisSpatialFilterTest`、`GisSpatialIndexTest`、`AdministrativeLabelTest`、`GisMergedImageScaleTest`、
  `AppLogTest`（日志文件、滚动、URL 打码）、`DownloadFailureLogTest`（下载失败日志与失败统计，本机 HTTP 服务，
  非 Windows 下直接通过）、`LineLabelRenderTest`（仅 Windows）。
- 预览器（仅 `DOMDOWNTOOL_BUILD_PREVIEW=ON`）：`PreviewRangeEditorTest`、`GitHubUpdateTest`（PowerShell）、
  `TileDownloadQueueTest`、`PreviewSessionTest`、`GisOverlayRendererTest`、`GisMeshBuilderTest`、`PreviewSearchUiTest`、
  `FbxPreviewRendererTest`、`ExportTaskManagerTest`（另有 `BaiduVectorTaskTest`，参数 `--baidu-vector-task`）、
  `GeoTiffTaskTest`、`GuiStandardStreamsTest`。
- 发布约束：`DomDownTool/AmapGisDownload/SceneSatellite/DomDownToolPreviewStaticMsvcRuntimeTest`（找不到 dumpbin 时不注册）。

联网/真实数据测试默认跳过，且跳过时同样返回成功：

| 环境变量 | 打开的测试 |
| --- | --- |
| `DOMDOWNTOOL_RUN_REAL_DATA_TESTS=1` | `RealDataIntegrationTest`、`PreviewHttpsTileIntegrationTest`（`TileDownloadQueueTest --https-tiles`） |
| `DOMDOWNTOOL_RUN_REAL_DATA_FBX_TESTS=1` | `RealDataFbxIntegrationTest` |
| `DOMDOWNTOOL_RUN_REAL_DEM_TESTS`（设置了就生效，不看值） | `CopernicusDemTest` 中的真实 Copernicus DEM 下载；未设置时静默跳过这一段，不打印 skipped |

`dev.ps1 -RealData` 只设置前两个变量。只在用户要求或修改确实涉及真实网络行为时打开；最终回复说明是否跑过。
注意"skipped 也返回成功"——不要把跳过的联网测试报告成"已通过"。

## 新增测试

项目没有使用 gtest 等框架，测试是独立可执行文件：

- 每个用例写成 `bool TestXxx()`，用 `postprocess_test::Require(condition, "中文失败原因：" + error)` 断言；
  `main()` 依次调用，失败返回 1，全部通过打印 `XxxTest passed` 并返回 0。参考 `tests/DownloadRegionTest.cpp`。
  多数测试的 `main()` 用 `postprocess_test::RunGuarded(RunTest)` 包一层：设置 UTF-8 控制台，并把未捕获的异常转成失败返回。
- 通用辅助在 `tests/PostProcessTestSupport.h`（临时目录、文件签名、图像尺寸/像素、FBX 轴向与 UV 检查）、
  `ShapefileTestSupport.h`、`BaiduVectorTestSupport.h`、`SlowTileHttpServer.h`（本地慢速 HTTP 服务器，用于无网络地测试
  取消、超时和重排）、`ExportTaskStorageTestSupport.h`（按版本 2 路径索引读出各任务目录的 `任务记录.json`）、
  `PreviewOfflineWebView.cpp`（两个 WebView 类的离线替身，一旦发起网络请求就抛异常，供 `PreviewRangeEditorTest` 链接）。
  先找现有辅助，别重复写。
- 测试产物写到 `MakeTestRoot("<测试名>")`（即 `<仓库>/tmp/postprocess-tests/<测试名>`）或 `tmp/` 下的其他子目录，
  开始时 `ResetDirectory`。长期保留的 fixture 放 `tests/fixtures/`。
- 断言要能区分修复前后：比较内容、像素、坐标、摘要，而不只是"文件存在""没报错"。
- 并发/取消类问题要覆盖真实时序（调用真正的 `Cancel()`、在资源注册前取消），不要直接设置最终状态。
- UI 类测试用与宿主相同的 `Win32EventAdapter` 发送真实鼠标消息，先布局再点击；覆盖 100%/150% 缩放和窄窗口。
- 命令行行为：只看返回码的参数校验直接 `add_test(NAME ... COMMAND <exe> <参数>)`，预期失败的设 `WILL_FAIL`；
  要构造输入、检查输出文件的，参考 `tests/scene_satellite_cli.py`：只用 Python 标准库，在仓库 `tmp/` 下建临时目录、
  自己生成瓦片，exe 路径用 `$<TARGET_FILE:...>` 传入，注册放在 `if(Python3_Interpreter_FOUND)` 里。

在 `CMakeLists.txt` 注册：

```cmake
# 只依赖核心库（C++20）；需要个别预览源文件时直接追加在后面，如 WaybackTest
add_domdown_test(MyFeatureTest
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/MyFeatureTest.cpp)

# 同一可执行文件的另一种模式：额外的 add_test 传参数
add_test(NAME MyFeatureNetworkTest COMMAND MyFeatureTest --network)
```

依赖预览器源文件的测试放在 `if(DOMDOWNTOOL_BUILD_PREVIEW)` 块内，照现有预览测试写：`add_executable` 列出
所需 `src/preview/*.cpp`，链接 `DomDownToolCore`（用到 SkiaUI 或 DX12 时再加 `SkiaUI::SkuiWin32Dx12`、`d3d12`、`d3dcompiler`），
定义 `DOMDOWNTOOL_SOURCE_DIR`、`NOMINMAX`、`WIN32_LEAN_AND_MEAN`，`CXX_STANDARD 23`，MSVC 下 `/EHsc /permissive-`。
不涉及界面的逻辑测试参考 `PreviewSessionTest`、`GisMeshBuilderTest`，只链核心库。

## 新增源文件

- `src/*.cpp`：自动 GLOB 进 `DomDownToolCore`（`CONFIGURE_DEPENDS`，下次构建会自动重新配置）。
  `main.cpp`、`amap_gis_main.cpp`、`preview_main.cpp` 被排除。
- `src/preview/*.cpp`：**不会**自动加入，必须加进 `add_executable(DomDownToolPreview ...)` 列表；
  `PreviewRangeEditorTest` 会从该列表自动取 `src/preview/*.cpp`（排除两个 WebView 文件，由 `tests/PreviewOfflineWebView.cpp` 顶替）。
  其他预览测试各自手动列源文件，例如从导出任务代码拆出新文件时，`ExportTaskManagerTest` 和 `GeoTiffTaskTest` 的列表也要加。
- `src/preview/` 下有几个文件编进核心库或核心测试，在那里按 C++20 编译，不能用 C++23 特性：`MapViewport.cpp`（`DomDownToolCore`）、
  `ExportDistanceLodUi.cpp`（`FbxDistanceLodTest`）、`WaybackCatalog.cpp`（`WaybackTest`）、`AmapPlaceSearch.cpp` 和
  `SearchTrace.cpp`（`AmapPlaceSearchTest`、`AppLogTest`）。
- `src/cli/*.cpp`：**不会**自动加入，加进 `add_executable(SceneSatellite ...)` 列表；`AmapGisDownload` 也要用的（如 `gis_style.cpp`）两边都加。
- `src/map/*.cpp`：在 `if(WIN32)` 块中通过 `target_sources(DomDownToolCore ...)` 加入。
- 头文件：公共的放 `include/`（预览器放 `include/preview/`），仅模块内部使用的可与 `.cpp` 同目录（如 `src/map/`、`src/cli/`）。
- 新的预览资源文件：加进 `PreviewResources.rc`、`PreviewResourceIds.h`，并加入 `.rc` 的 `OBJECT_DEPENDS`，否则改了资源不会重编。

## 已知的构建坑

详细复盘见 `docs/knowledge/build-and-toolchain.md` 和 `docs/knowledge/crash-and-exception.md`。

1. **中文 MSVC + Ninja 头文件依赖丢失**：CMake 已在配置阶段自动探测 `/showIncludes` 前缀。如果编译时大量打印
   "注意: 包含文件"，或 `ninja -t deps <obj>` 显示 `#deps 0`，重新配置一次并对目标 `--clean-first` 全量重编。
2. **Release 增量构建后的类布局不一致崩溃**：通常同上，只重新链接解决不了，必须清理重编。
3. **VS 18（MSVC 19.5x）**：CMake 里临时把 `MSVC_TOOLSET_VERSION` 改为 145 来兼容 GeographicLib/shapelib 的版本脚本，
   不要删这段。
4. **混用 Git for Windows / MSYS 工具**：CMake 可能误用 PATH 里的 GNU `ar`/`ld`，项目已强制使用 MSVC 的 `lib.exe`/`link.exe`。
   构建失败且报错来自 GNU 工具时，检查是不是在非开发者终端中运行。
5. **vcpkg overlay**：assimp、skiaui、spdlog 有本地覆盖端口（`cmake/vcpkg-overlays/`）；改依赖版本时要确认补丁仍能应用。
   spdlog 端口只在 Windows 下打开宽字符文件名，升级 baseline 时要按上游 `ports/spdlog` 同步，`port-version` 取上游加一。
   项目统一链接编译版 `fmt::fmt`（spdlog 依赖它），不要再引入 `fmt::fmt-header-only`。
   新增或升级依赖属于需要用户确认的决定。
6. **多个 MSVC 工具集时，项目和依赖要用同一个**：vcpkg 总用最新工具集编依赖，而 VsDevCmd 会优先读
   `VC\Auxiliary\Build\Microsoft.VCToolsVersion.v143.default.txt`，它可能指向旧版本。两者不一致时，链接报
   `__std_min_8u`、`__std_find_last_trivial_1` 等 STL 内部符号无法解析。`scripts/dev.ps1` 已固定传
   `-vcvars_ver=<最新版本>`。手动配置时也要这样做；换编译器后先删掉 `CMakeCache.txt` 和 `CMakeFiles` 再配置。
7. **配置成功但 ninja 找不到 `CMakeFiles\rules.ninja`**：中文 VS 2022 的 cl 以控制台代码页（GBK）输出
   `/showIncludes`，项目按 UTF-8 解码探测前缀，得到非法 UTF-8 字节；CMake 3.31 写 `rules.ninja` 时转换失败，
   会静默丢弃这个文件。解决方法是先在控制台执行 `chcp 65001`，让 cl 输出 UTF-8，再配置和编译。
   如果 vcpkg 编译 skia 等用 gn/ninja 的包时日志刷满“注意: 包含文件”，也是同一原因。
8. **源文件编码**：全局 `/utf-8`，源码与中文字符串一律 UTF-8；路径与文件名经常含中文，用 `std::filesystem::u8path`
   / `u8string()`，参考 `PathToUtf8String`。
