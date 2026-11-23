#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>

#include "AmapVectorDecoder.h"
#include "AmapVectorPngDownloader.h"
#include "DownloadRegion.h"
#include "GoogleDownBase.h"
#include "preview/ExportTaskManager.h"
#include "preview/GisOverlayRenderer.h"

namespace DomDownToolPreview
{
// 预览页在关闭软件时的状态，下次启动时恢复：地图位置、底图、GIS 图层和框选的下载范围。
struct PreviewSessionState
{
    DownTool::LonLat center;
    double zoom = 15.;
    std::string mapSourceId;
    DownTool::VectorDataSource gisSource = DownTool::VectorDataSource::Amap;
    GisOverlayCategories gisCategories;
    std::map<GisOverlayCategory, DownTool::AmapVectorColor> gisColors;
    ExportRangeMode rangeMode = ExportRangeMode::CenterRadius;
    std::string radiusValue = "0";
    std::string kmlFileName;
    DownTool::DownloadRegions regions;
};

[[nodiscard]] std::filesystem::path DefaultPreviewSessionPath();

[[nodiscard]] std::string PreviewSessionToJson(const PreviewSessionState& state);

// 文件不存在、内容损坏或坐标无效时返回空，调用方保持默认状态。
[[nodiscard]] std::optional<PreviewSessionState> LoadPreviewSession(
    const std::filesystem::path& path);

// 先写临时文件再替换，避免写到一半退出留下损坏的文件。
bool SavePreviewSession(const std::filesystem::path& path, const std::string& json);
} // namespace DomDownToolPreview
