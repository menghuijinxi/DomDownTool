#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "preview/PreviewSession.h"

namespace
{
using namespace DomDownToolPreview;

bool Require(bool condition, const std::string& message)
{
    if (!condition)
    {
        std::cerr << message << '\n';
    }
    return condition;
}

std::filesystem::path TestRoot()
{
    return std::filesystem::temp_directory_path() / "domdowntool-preview-session-test";
}

PreviewSessionState SampleState()
{
    PreviewSessionState state;
    state.center = {106.765517, 40.117062};
    state.zoom = 11.5;
    state.mapSourceId = "bing.satellite";
    state.gisSource = DownTool::VectorDataSource::Tencent;
    state.gisCategories = {GisOverlayCategory::Road, GisOverlayCategory::Highway};
    state.gisColors[GisOverlayCategory::Road] = {10, 20, 30, 200};
    state.rangeMode = ExportRangeMode::CustomPolygon;
    state.radiusValue = "2500";
    state.kmlFileName = "三盛公凌汛项目范围.kml";
    state.regions = DownTool::MakeDownloadRegions(
        {{{106.0975, 40.3899}, {107.3708, 40.3899}, {107.3708, 39.8464}, {106.0975, 39.8464}}},
        state.kmlFileName);
    return state;
}

bool TestRoundTrip()
{
    const auto path = TestRoot() / "cache" / "preview-session.json";
    std::error_code error;
    std::filesystem::remove_all(TestRoot(), error);
    const PreviewSessionState state = SampleState();
    const std::string json = PreviewSessionToJson(state);
    if (!Require(SavePreviewSession(path, json), "保存预览状态失败"))
    {
        return false;
    }
    const auto loaded = LoadPreviewSession(path);
    if (!Require(loaded.has_value(), "读取预览状态失败"))
    {
        return false;
    }
    // 序列化结果一致即说明所有字段都恢复了。
    return Require(PreviewSessionToJson(*loaded) == json, "预览状态往返后不一致") &&
        Require(loaded->regions.size() == 1 && loaded->regions.front().GetVertices().size() == 4,
                "框选范围没有恢复");
}

bool TestInvalidFiles()
{
    const auto path = TestRoot() / "broken.json";
    std::filesystem::create_directories(path.parent_path());
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << "{not json";
    }
    if (!Require(!LoadPreviewSession(path), "损坏的状态文件不应被读取"))
    {
        return false;
    }
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << R"({"center":{"lon":500,"lat":40},"zoom":10})";
    }
    if (!Require(!LoadPreviewSession(path), "越界坐标不应被读取"))
    {
        return false;
    }
    // 多边形模式但没有可用区域时退回半径模式，避免恢复成空范围。
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << R"({"center":{"lon":106,"lat":40},"zoom":10,"rangeMode":"polygon"})";
    }
    const auto loaded = LoadPreviewSession(path);
    return Require(loaded && loaded->rangeMode == ExportRangeMode::CenterRadius,
                   "没有区域的多边形模式应退回半径模式") &&
        Require(!LoadPreviewSession(TestRoot() / "missing.json"), "不存在的文件应返回空");
}
} // namespace

int main()
{
    const bool passed = TestRoundTrip() && TestInvalidFiles();
    std::error_code error;
    std::filesystem::remove_all(TestRoot(), error);
    if (!passed)
    {
        return 1;
    }
    std::cout << "PreviewSessionTest passed\n";
    return 0;
}
