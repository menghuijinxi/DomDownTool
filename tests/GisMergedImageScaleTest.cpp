#include "PostProcessTestSupport.h"

#include <filesystem>
#include <iostream>
#include <optional>
#include <string>

#include "opencv2/imgcodecs.hpp"

#include "AmapVectorPngDownloader.h"

namespace
{
using namespace DownTool;
using postprocess_test::Require;

const LonLat kCenter{106.85, 40.12};
constexpr uint32_t kZoom = 16;
constexpr double kRadiusMeters = 1000.;

// 中心点所在瓦片的上下边中点纬度。道路放在这里，加粗后也不会伸进相邻瓦片影响测量。
double CenterTileMiddleLatitude()
{
    GoogleDownBase grid;
    Tile tile;
    double pixelX = 0.;
    double pixelY = 0.;
    (void)grid.TryGetTilePixelForLonLat(kCenter, kZoom, tile, pixelX, pixelY);
    const double north = GoogleDownBase::TileToLonLat(tile).lat;
    const double south = GoogleDownBase::TileToLonLat({tile.X, tile.Y + 1, tile.Zoom}).lat;
    return (north + south) / 2.;
}

AmapVectorFeature HorizontalRoad()
{
    const double latitude = CenterTileMiddleLatitude();
    AmapVectorFeature road;
    road.SetDataSource(VectorDataSource::Amap);
    road.SetCoordinateSystem(VectorCoordinateSystem::Wgs84);
    road.geometryType = AmapVectorGeometryType::LineString;
    road.layerName = "road";
    road.geometryParts = {{{kCenter.lon - 0.01, latitude}, {kCenter.lon + 0.01, latitude}}};
    return road;
}

struct RenderedLine
{
    int thickness = 0;
    double sourcePixels = 0.;
};

// 渲染一条水平道路，返回中心瓦片中间一列上不透明像素的行数，即线宽像素。
std::optional<RenderedLine> RenderRoad(const std::filesystem::path& root, double lineScale,
                                       uint32_t mergedResolution, std::string& error)
{
    AmapVectorDecodedData data;
    data.status = true;
    data.features = {HorizontalRoad()};
    AmapVectorDownloadOptions vectorOptions;
    vectorOptions.centerWgs84 = kCenter;
    vectorOptions.radiusMeters = kRadiusMeters;
    vectorOptions.zoom = kZoom;
    AmapVectorRenderOptions renderOptions;
    renderOptions.categories = {AmapVectorRenderCategory::Road};
    renderOptions.pngTileCachePath = root / "png";
    renderOptions.maxConcurrency = 1;
    renderOptions.SetLineScale(lineScale);
    AmapVectorPngDownloader downloader;
    if (mergedResolution != 0)
    {
        downloader.SetPostProcessMergedImageEnabled(true);
        downloader.SetPostProcessMergedImageResolution(mergedResolution);
        downloader.SetPostProcessMergedImageOutputPath(
            postprocess_test::PathToUtf8String(root / "merged.png"));
    }
    const AmapVectorPngRenderResult result = downloader.Render(data, vectorOptions, renderOptions);
    if (!result.success)
    {
        error = result.error;
        return std::nullopt;
    }
    Tile tile;
    double pixelX = 0.;
    double pixelY = 0.;
    if (!downloader.TryGetTilePixelForLonLat(kCenter, kZoom, tile, pixelX, pixelY))
    {
        error = "无法计算中心瓦片";
        return std::nullopt;
    }
    const auto tilePath = renderOptions.pngTileCachePath / std::to_string(kZoom) /
        std::to_string(tile.X) / (std::to_string(tile.Y) + ".png");
    const cv::Mat image = cv::imread(postprocess_test::PathToUtf8String(tilePath),
                                     cv::IMREAD_UNCHANGED);
    if (image.empty() || image.channels() != 4)
    {
        error = "中心瓦片不可读：" + postprocess_test::PathToUtf8String(tilePath);
        return std::nullopt;
    }
    RenderedLine line;
    const int column = image.cols / 2;
    for (int row = 0; row < image.rows; ++row)
    {
        if (image.at<cv::Vec4b>(row, column)[3] > 128)
        {
            ++line.thickness;
        }
    }
    line.sourcePixels = std::max(downloader.GetMaxTile().X - downloader.GetMinTile().X + 1,
                                 downloader.GetMaxTile().Y - downloader.GetMinTile().Y + 1) *
        256.;
    return line;
}

bool TestLineScaleAndMergedImageCompensation()
{
    const auto root = postprocess_test::MakeTestRoot("gis-merged-image-scale");
    if (!Require(postprocess_test::ResetDirectory(root), "无法清理测试目录"))
    {
        return false;
    }
    std::string error;
    const auto normal = RenderRoad(root / "normal", 1., 0, error);
    const auto doubled = RenderRoad(root / "doubled", 2., 0, error);
    if (!Require(normal && doubled && normal->thickness > 0,
                 "普通道路渲染失败：" + error) ||
        !Require(doubled->thickness >= normal->thickness * 2 - 1 &&
                     doubled->thickness <= normal->thickness * 2 + 1,
                 "线宽倍数 2 没有把道路加粗一倍：" + std::to_string(normal->thickness) + " -> " +
                     std::to_string(doubled->thickness)))
    {
        return false;
    }
    // 大图最大边只有源像素的约 1/4，渲染时应把线宽放大约 4 倍，缩小后仍是标称线宽。
    const uint32_t resolution = static_cast<uint32_t>(normal->sourcePixels / 4.);
    const auto merged = RenderRoad(root / "merged", 1., resolution, error);
    if (!Require(merged.has_value(), "只输出大图的道路渲染失败：" + error))
    {
        return false;
    }
    const double expected = normal->thickness * merged->sourcePixels / resolution;
    return Require(merged->thickness >= expected * 0.75 && merged->thickness <= expected * 1.25,
                   "大图缩小补偿的线宽不正确：期望约 " + std::to_string(expected) + "，实际 " +
                       std::to_string(merged->thickness));
}

bool TestDataCoversOutputTiles()
{
    AmapVectorDownloadOptions options;
    options.zoom = 12;
    options.polygonsWgs84 = {{{106.1, 40.39}, {107.37, 40.39}, {107.37, 39.85}, {106.1, 39.85}}};
    const AmapVectorDownloadOptions covered = AmapVectorPngDownloader::CoverOutputTiles(options);
    GoogleDownBase grid;
    grid.SetDownloadPolygonsWgs84(options.polygonsWgs84);
    grid.SetZoom(options.zoom);
    grid.CalculateDownRange();
    const double north = GoogleDownBase::TileToLonLat(grid.GetMinTile()).lat;
    const auto bounds = CalculateGeographicBounds(covered.polygonsWgs84);
    // 取数范围应与输出瓦片的北缘对齐，越过多边形上边缘，覆盖卫星图那一条完整瓦片带。
    return Require(bounds && covered.polygonsWgs84.size() == 1 &&
                       std::abs(bounds->north - north) < 1e-9 && bounds->north > 40.39 &&
                       bounds->south < 39.85 && bounds->west < 106.1 && bounds->east > 107.37,
                   "PNG 导出的取数范围没有覆盖输出瓦片");
}
} // namespace

int main()
{
    if (!TestDataCoversOutputTiles() || !TestLineScaleAndMergedImageCompensation())
    {
        return 1;
    }
    std::cout << "GisMergedImageScaleTest passed\n";
    return 0;
}
