#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <utility>

#include "AmapBuildingFbxExporter.h"
#include "AmapVectorDownloader.h"
#include "GoogleDownBase.h"

namespace DownTool
{
    struct AmapVectorRenderProgress
    {
        size_t completedTileCount = 0;
        size_t totalTileCount = 0;
        size_t failedTileCount = 0;
    };

    using AmapVectorRenderProgressCallback =
        std::function<void(const AmapVectorRenderProgress&)>;

    enum class AmapVectorRenderCategory
    {
        All,
        Point,
        Road,
        Green,
        Highway,
        Subway,
        Building,
        Water,
        Boundary,
        Other
    };

    struct AmapVectorColor
    {
        uint8_t red = 0;
        uint8_t green = 0;
        uint8_t blue = 0;
        uint8_t alpha = 255;
    };

    [[nodiscard]] AmapVectorRenderCategory ClassifyAmapVectorFeature(
        const AmapVectorFeature& feature);

    [[nodiscard]] bool IsAmapVectorBuildingWithHeight(const AmapVectorFeature& feature);

    // 这些类别的线要素有名称时沿线排字：道路、高速、地铁、河流，以及归在“其他”里的铁路。
    // 高德的这些名称只在标注图层里，图片输出选了这些类别就需要下载标注图层。
    [[nodiscard]] bool HasLineLabels(AmapVectorRenderCategory category);

    [[nodiscard]] AmapVectorColor GetDefaultAmapVectorRenderColor(
        AmapVectorRenderCategory category);

    struct AmapVectorRenderOptions
    {
        // All 表示所有类别都会输出；否则只输出集合中列出的类别。
        std::set<AmapVectorRenderCategory> categories = { AmapVectorRenderCategory::All };
        // 默认按显示层级过滤 minZoom/maxZoom；仅显式强制时忽略。
        bool ignoreFeatureZoomRange = false;
        // 启用后，带有效高度的建筑按高度稳定着色；无高度建筑仍使用建筑类别颜色。
        bool colorBuildingsByHeight = false;
        std::map<AmapVectorRenderCategory, AmapVectorColor> colors;

        // 高德未公开 mainKey 的稳定语义表，调用方可按实际下载数据覆盖分类。
        std::map<std::pair<uint32_t, uint32_t>, AmapVectorRenderCategory>
            featureCodeCategories;
        std::map<uint32_t, AmapVectorRenderCategory> mainKeyCategories;
        std::map<std::string, AmapVectorRenderCategory> layerCategories;
        std::map<std::pair<uint32_t, uint32_t>, AmapVectorColor> featureCodeColors;
        std::map<uint32_t, AmapVectorColor> mainKeyColors;

        std::filesystem::path pngTileCachePath =
            std::filesystem::u8path("cache/高德地图/gis数据/临时");
        // 0 表示按硬件线程数自动选择；Render 返回前会等待所有工作线程结束。
        uint32_t maxConcurrency = std::thread::hardware_concurrency();
        // 回调由工作线程串行调用；Render 返回后不会再调用。
        AmapVectorRenderProgressCallback progressCallback;
        // 返回 true 时尽快停止领取新任务。
        std::function<bool()> cancellationRequested;
        uint32_t tileSize = 256;
        int roadLineWidth = 4;
        int lineWidth = 2;
        int transitLineWidth = 3;
        int pointRadius = 5;
        bool exportBuildingsToFbx = false;
        std::filesystem::path buildingWallTexturePath =
            std::filesystem::u8path("贴图/墙体");
        std::filesystem::path buildingRoofTexturePath =
            std::filesystem::u8path("贴图/房顶");
        AmapBuildingFbxTextureMode buildingFbxWallTextureMode =
            AmapBuildingFbxTextureMode::Scattered;
        AmapBuildingFbxRoofTextureMode buildingFbxRoofTextureMode =
            AmapBuildingFbxRoofTextureMode::Scattered;
        AmapBuildingFbxAtlasImageFormat buildingFbxAtlasImageFormat =
            AmapBuildingFbxAtlasImageFormat::Png;
        std::vector<AmapBuildingFbxSatelliteRoofTexture> buildingFbxSatelliteRoofTextures;
        double buildingLayerHeightCentimeters = 45.;
        double buildingTextureUnitLayer = 5.;
        uint32_t buildingTextureUnitPixelSize = 64;
        uint32_t buildingMaxWallMaterialsPerBucket = 1;
        uint32_t buildingTextureRandomSeed = 0;

        // 各图源行政地名的字号倍数；未列出的图源按 1 倍绘制。
        const std::map<VectorDataSource, double>& GetAdministrativeLabelScales() const
        {
            return administrativeLabelScales_;
        }
        void SetAdministrativeLabelScales(const std::map<VectorDataSource, double>& value)
        {
            administrativeLabelScales_ = value;
        }
        // 所有 GIS 线（道路、高速、边界、地铁等）的线宽倍数。
        double GetLineScale() const { return lineScale_; }
        void SetLineScale(double value) { lineScale_ = value; }
        // 开启后，行政地名按输出范围的像素尺寸放大，整张大图缩放到屏幕大小时地名仍和预览一样清楚。
        // 只适合合并大图；XYZ 瓦片按层级逐级查看，应保持原大小。
        bool GetFitAdministrativeLabelsToImage() const { return fitAdministrativeLabelsToImage_; }
        void SetFitAdministrativeLabelsToImage(bool value) { fitAdministrativeLabelsToImage_ = value; }
        bool GetBuildingWhiteModel() const { return buildingWhiteModel_; }
        void SetBuildingWhiteModel(bool value) { buildingWhiteModel_ = value; }
        double GetBuildingChunkSizeMeters() const { return buildingChunkSizeMeters_; }
        void SetBuildingChunkSizeMeters(double value) { buildingChunkSizeMeters_ = value; }
        // 不画沿线名称的“图源 + 类别”。默认为空，所有道路、铁路、河流名称都画。
        const std::set<std::pair<VectorDataSource, AmapVectorRenderCategory>>&
            GetHiddenLineLabels() const
        {
            return hiddenLineLabels_;
        }
        void SetHiddenLineLabels(
            const std::set<std::pair<VectorDataSource, AmapVectorRenderCategory>>& value)
        {
            hiddenLineLabels_ = value;
        }

    protected:
        bool buildingWhiteModel_ = false;
        double buildingChunkSizeMeters_ = 2200.;
        std::set<std::pair<VectorDataSource, AmapVectorRenderCategory>> hiddenLineLabels_;
        std::map<VectorDataSource, double> administrativeLabelScales_;
        bool fitAdministrativeLabelsToImage_ = false;
        double lineScale_ = 1.;
    };

    struct AmapVectorPngDownloadOptions
    {
        AmapVectorDownloadOptions vectorDownload;
        AmapVectorRenderOptions render;
    };

    struct AmapVectorPngRenderResult
    {
        bool success = false;
        std::string error;
        uint32_t renderedTileCount = 0;
        std::filesystem::path pngTileCachePath;
    };

    struct AmapVectorPngDownloadResult
    {
        bool success = false;
        std::string error;
        AmapVectorDownloadResult vectorDownload;
        AmapVectorPngRenderResult render;
    };

    // 该类将 GCJ-02 矢量要素转换到标准 Web Mercator PNG XYZ 瓦片。
    class AmapVectorPngDownloader : public GoogleDownBase
    {
    public:
        AmapVectorPngRenderResult Render(
            const AmapVectorDecodedData& decodedData,
            const AmapVectorDownloadOptions& vectorOptions,
            const AmapVectorRenderOptions& renderOptions);

        AmapVectorPngDownloadResult DownloadPngTiles(
            const AmapVectorPngDownloadOptions& options);

        // 输出瓦片按范围外接矩形对齐到瓦片边界，会超出多边形和圆一截；卫星图同样保留这些完整瓦片。
        // 返回的下载选项把取数范围换成输出瓦片的外接矩形，三家图源都在这片区域内取数据，
        // 避免多边形边缘与瓦片边缘之间缺一条路网。渲染仍使用原始范围选择输出瓦片。
        [[nodiscard]] static AmapVectorDownloadOptions CoverOutputTiles(
            const AmapVectorDownloadOptions& options);
    };
}
