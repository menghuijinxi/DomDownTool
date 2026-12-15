# 版本号与发布

## 版本号格式与位置

版本是四段式 `主.次.修订.构建`（例如 `1.3.2.0`），只需要改两处：

| 文件 | 写法 | 作用 |
| --- | --- | --- |
| `CMakeLists.txt` | `project ("DomDownTool" VERSION 1.3.2.0)` | 唯一来源：生成 `PreviewVersion.rc`（EXE 文件版本/产品版本），并通过 `DOMDOWNTOOL_PREVIEW_VERSION` 宏显示在预览器界面、供更新器比较 |
| `vcpkg.json` | `"version": "1.3.2"` | 清单版本，只写前三段 |

`src/preview/PreviewVersion.rc.in` 是模板，不要手改版本数字。改完需要重新配置 CMake（`configure_file` 在配置阶段执行）。

升级规则沿用仓库历史：新增功能升次版本或修订号，提交标题写"升级至 a.b.c.d，<主要变化>"，
例如 `升级至 1.3.2.0，新增 GitHub 更新和 GIS 点标注，修复预览掉帧`。用户没指定版本号时，提出建议值并确认。

## 发布前检查

1. `x64-release` 干净构建 `DomDownToolPreview`（必要时 `-CleanFirst`）。
2. 全量 CTest 通过，特别是 `DomDownToolPreviewStaticMsvcRuntimeTest`（确保静态运行时，不依赖 VC++ 运行库）
   和 `GitHubUpdateTest`。
3. 打开生成的 EXE 属性，或者在预览器左上角确认版本号与 `project(VERSION)` 一致。
4. `docs/` 中的用户可见变化已更新（使用说明、`docs/README.md` 链接）。

## GitHub Release 约定（`docs/README.md`）

- 标签与 EXE 文件版本完全一致，带 `v` 前缀：`v1.3.2.0`。创建**正式** Release（不是 draft/prerelease），
  否则预览器的"检查更新"看不到。
- 附件：单架构时上传 `DomDownToolPreview.exe`；多架构时分别命名 `DomDownToolPreview-x64.exe`、
  `DomDownToolPreview-x86.exe`。更新器（`resources/preview/GitHubUpdate.ps1`、`src/preview/GitHubUpdate.cpp`）
  优先选择匹配当前架构的附件。改附件命名规则就等于改更新协议，旧版本客户端也会受影响，必须先与用户确认。
- 附带 exe 旁边的 `licenses/` 目录内容（ktx、polyclipping、shapelib、spdlog 许可证）时，用压缩包另外上传，不要替换上面的 exe 附件名。

## 本地发行包

用户要求把发行版打包到本地目录（例如 `..\out\DomDownTool\Pak`）时，先完成上面的发布前检查，
再整理出 `DomDownTool-<版本>-x64\` 目录和同名 zip：

- 4 个 exe：`DomDownToolPreview.exe`、`DomDownTool.exe`、`AmapGisDownload.exe`、`SceneSatellite.exe`。
  都是静态链接，不需要 DLL。构建目录里的 `cache\`、`logs\` 是测试运行时生成的，不要带上。
- 构建目录里的 `licenses\`。
- 仓库根目录的 `贴图\`（含 `墙体`、`房顶`）。建筑 FBX 默认从程序目录下的这两个文件夹读取材质；
  构建目录里没有，要从仓库复制。
- 检查：预览器 exe 的文件版本；在发行目录里把三个命令行工具各运行一次 `--help`，它们会直接返回，不会开始下载。
- 压缩：Windows PowerShell 5.1 的 `ZipFile.CreateFromDirectory` 会把条目路径写成 `\` 分隔，不符合 zip 规范，
  非 Windows 的解压工具可能把它当成文件名的一部分。改用 `ZipArchive` 逐个 `CreateEntryFromFile`，条目名用 `/`。
  中文文件名会自动按 UTF-8 写入并带 EFS 标志。压缩完实际解压一遍，逐个比对哈希。

## 对外操作

打 tag、`git push`、`gh release create`、上传附件都会对外发布，执行前逐项征得用户同意。示例（确认后再执行）：

```powershell
git tag v1.3.2.0
git push origin main --tags
gh release create v1.3.2.0 "..\out\DomDownTool\build\x64-release\DomDownToolPreview.exe" `
    --title "v1.3.2.0" --notes-file tmp\release-notes.md
```

Release 说明用中文，按"新增 / 修复 / 改进"分组，写用户能感知的变化，可从提交正文整理。
