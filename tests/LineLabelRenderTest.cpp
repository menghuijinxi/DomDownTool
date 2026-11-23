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

// 模拟高德标注瓦片里的名称线：只有名称，不单独画线形。
AmapVectorFeature NamedRoad(bool labelOnly)
{
    const double latitude = CenterTileMiddleLatitude();
    AmapVectorFeature road;
    road.SetDataSource(VectorDataSource::Amap);
    road.SetCoordinateSystem(VectorCoordinateSystem::Wgs84);
    road.SetLabelOnly(labelOnly);
    road.geometryType = AmapVectorGeometryType::LineString;
    road.layerName = "road";
    road.mainKey = 20008;
    road.names = {{"测试大道", "zh-CN"}};
    road.geometryParts = {{{kCenter.lon - 0.01, latitude}, {kCenter.lon + 0.01, latitude}}};
    return road;
}

struct TilePixels
{
    int opaque = 0;
    // 名称是白字深色描边，白色像素只可能来自文字。
    int white = 0;
};

std::optional<TilePixels> RenderCenterTile(const std::filesystem::path& root,
                                           const AmapVectorFeature& feature, bool hideNames,
                                           std::string& error)
{
    AmapVectorDecodedData data;
    data.status = true;
    data.features = {feature};
    AmapVectorDownloadOptions vectorOptions;
    vectorOptions.centerWgs84 = kCenter;
    vectorOptions.radiusMeters = kRadiusMeters;
    vectorOptions.zoom = kZoom;
    AmapVectorRenderOptions renderOptions;
    renderOptions.categories = {AmapVectorRenderCategory::Road};
    renderOptions.pngTileCachePath = root / "png";
    renderOptions.maxConcurrency = 1;
    if (hideNames)
    {
        renderOptions.SetHiddenLineLabels({{VectorDataSource::Amap, AmapVectorRenderCategory::Road}});
    }
    AmapVectorPngDownloader downloader;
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
    const cv::Mat image =
        cv::imread(postprocess_test::PathToUtf8String(tilePath), cv::IMREAD_UNCHANGED);
    if (image.empty() || image.channels() != 4)
    {
        error = "中心瓦片不可读：" + postprocess_test::PathToUtf8String(tilePath);
        return std::nullopt;
    }
    TilePixels pixels;
    for (int row = 0; row < image.rows; ++row)
    {
        for (int column = 0; column < image.cols; ++column)
        {
            const cv::Vec4b pixel = image.at<cv::Vec4b>(row, column);
            if (pixel[3] > 128)
            {
                ++pixels.opaque;
            }
            if (pixel[3] > 200 && pixel[0] > 225 && pixel[1] > 225 && pixel[2] > 225)
            {
                ++pixels.white;
            }
        }
    }
    return pixels;
}

bool TestLabelOnlyLineDrawsNameOnly()
{
    const auto root = postprocess_test::MakeTestRoot("line-label-render");
    if (!Require(postprocess_test::ResetDirectory(root), "无法清理测试目录"))
    {
        return false;
    }
    std::string error;
    const auto shown = RenderCenterTile(root / "shown", NamedRoad(true), false, error);
    if (!Require(shown.has_value(), "名称线渲染失败：" + error) ||
        !Require(shown->white > 20, "名称线没有画出文字"))
    {
        return false;
    }
    const auto hidden = RenderCenterTile(root / "hidden", NamedRoad(true), true, error);
    if (!Require(hidden.has_value(), "关闭名称后渲染失败：" + error) ||
        !Require(hidden->opaque == 0, "名称线关闭名称后仍有像素，可能把名称线当道路画了"))
    {
        return false;
    }
    // 普通道路线照常画线；有名称时在线上再排名称。
    const auto plain = RenderCenterTile(root / "plain", NamedRoad(false), true, error);
    const auto named = RenderCenterTile(root / "named", NamedRoad(false), false, error);
    return Require(plain && named, "普通道路渲染失败：" + error) &&
        Require(plain->opaque > 0 && plain->white == 0, "普通道路线没有画出或带了文字") &&
        Require(named->white > 20, "带名称的道路没有画出名称");
}
} // namespace

int main()
{
    if (!TestLabelOnlyLineDrawsNameOnly())
    {
        return 1;
    }
    std::cout << "LineLabelRenderTest passed\n";
    return 0;
}
