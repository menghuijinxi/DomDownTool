#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "AdministrativeLabel.h"
#include "AmapVectorPngDownloader.h"
#include "DataType.h"
#include "FbxDistanceLod.h"
#include "GeographicPolygon.h"
#include "DownloadRegion.h"

namespace DownTool
{
class CopernicusDemData;
class DownToolBase;
}

namespace DomDownToolPreview
{
enum class ExportTaskState
{
    Queued,
    Running,
    Succeeded,
    Failed,
    Canceled
};

enum class GisExportMode
{
    OverlayOnSatellite,
    MergeSelectedLayers,
    SeparateLayers
};

enum class ExportRangeMode
{
    CenterRadius,
    CustomPolygon,
    KmlPolygon = CustomPolygon
};

struct SatelliteExportSource
{
    std::string id;
    std::string name;
    std::filesystem::path cachePath;
    std::string multidateYear;
    std::string multidateKey;
    std::string multidateGbCode;
    std::string multidateRegionName;
    // 登录态只用于当前进程内导出，不写入任务记录，避免保存一次性 cookie。
    std::string multidateCookie;
};

using ExportDownloaderFactory =
    std::function<std::unique_ptr<DownTool::DownToolBase>(std::string_view)>;

enum class ExportComponentKind
{
    MergedImage,
    DomGeoTiff,
    DemGeoTiff,
    StandardXyz,
    RawTiles,
    BasePlate,
    BuildingModel,
    CesiumTerrain,
    CesiumBuildings,
    GeoJson,
    Shapefile
};

enum class ExportSourceKind
{
    Imagery,
    Gis
};

struct ExportSourceEntry
{
    ExportSourceEntry() = default;
    ExportSourceEntry(std::string sourceId, std::string sourceName, ExportSourceKind sourceKind,
                      std::filesystem::path sourceCachePath = {},
                      DownTool::AmapVectorRenderCategory category =
                          DownTool::AmapVectorRenderCategory::Road,
                      DownTool::AmapVectorColor sourceColor = {})
        : id(std::move(sourceId)), name(std::move(sourceName)), kind(sourceKind),
          cachePath(std::move(sourceCachePath)), gisCategory(category), color(sourceColor)
    {
    }

    std::string id;
    std::string name;
    ExportSourceKind kind = ExportSourceKind::Imagery;
    std::filesystem::path cachePath;
    DownTool::AmapVectorRenderCategory gisCategory =
        DownTool::AmapVectorRenderCategory::Road;
    DownTool::AmapVectorColor color{};
    std::string multidateYear;
    std::string multidateKey;
    std::string multidateGbCode;
    std::string multidateRegionName;
    // 登录态只活在当前进程，任务记录不保存 cookie。
    std::string multidateCookie;

    const DownTool::ShapefileImportOptions& GetShapefile() const { return shapefile_; }
    void SetShapefile(const DownTool::ShapefileImportOptions& value) { shapefile_ = value; }
    // 仅用于“行政地名”图源。空值表示未手动选择，按导出层级自动决定等级。
    const std::optional<DownTool::AdministrativeLevels>& GetAdministrativeLevels() const
    {
        return administrativeLevels_;
    }
    void SetAdministrativeLevels(const std::optional<DownTool::AdministrativeLevels>& value)
    {
        administrativeLevels_ = value;
    }
    // 仅用于“行政地名”图源：图片输出中地名字号的倍数。
    double GetAdministrativeLabelScale() const { return administrativeLabelScale_; }
    void SetAdministrativeLabelScale(double value) { administrativeLabelScale_ = value; }
    // 仅用于道路、高速、地铁、水、其他等线类图源：图片输出中是否沿线显示名称和路牌号。
    bool GetShowLineLabels() const { return showLineLabels_; }
    void SetShowLineLabels(bool value) { showLineLabels_ = value; }

protected:
    DownTool::ShapefileImportOptions shapefile_;
    std::optional<DownTool::AdministrativeLevels> administrativeLevels_;
    double administrativeLabelScale_ = 1.;
    bool showLineLabels_ = true;
};

struct ExportComponent
{
    std::string id;
    ExportComponentKind kind = ExportComponentKind::MergedImage;
    std::vector<ExportSourceEntry> sources;
    std::string imageFormat = "png";
    uint32_t maxEdge = 16384;
    uint32_t xyzTileSize = 256;
    uint32_t textureSize = 4096;
    std::string textureFormat = "png";
    DownTool::FbxPlanetShape shape = DownTool::FbxPlanetShape::Sphere;
    bool exportElevation = false;
    double elevationSampleMeters = 30.;
    uint32_t meshSubdivision = 64;
    std::filesystem::path wallTexturePath = std::filesystem::u8path("贴图/墙体");
    std::filesystem::path roofTexturePath = std::filesystem::u8path("贴图/房顶");
    DownTool::AmapBuildingFbxTextureMode wallTextureMode =
        DownTool::AmapBuildingFbxTextureMode::MergedAtlas;
    DownTool::AmapBuildingFbxRoofTextureMode roofTextureMode =
        DownTool::AmapBuildingFbxRoofTextureMode::MergedAtlas;
    DownTool::AmapBuildingFbxAtlasImageFormat atlasImageFormat =
        DownTool::AmapBuildingFbxAtlasImageFormat::Jpg;
    double layerHeightCentimeters = 45.;
    uint32_t maxWallMaterialsPerBucket = 1;
    uint32_t textureRandomSeed = 0;
    bool followBaseElevation = false;
    std::string basePlateComponentId;
    bool includeBaseLayers = true;
    bool includeLabels = false;
    // 图片类组件（大图、标准 XYZ、底板模型）：GIS 线宽倍数。
    double gisLineScale = 1.;
    // 仅合并大图：行政地名是否按图片尺寸自动放大。适合把大图当一张图片整体查看；
    // 在 Cesium、UE 中拉近查看时应关闭，否则地名会被放得很大。
    bool fitAdministrativeLabelsToImage = false;

    uint32_t GetTerrainMaximumTriangles() const { return terrainMaximumTriangles_; }
    void SetTerrainMaximumTriangles(uint32_t value) { terrainMaximumTriangles_ = value; }
    bool GetFbxPerTile() const { return fbxPerTile_; }
    void SetFbxPerTile(bool value) { fbxPerTile_ = value; }
    const DownTool::FbxDistanceLod& GetDistanceLod() const { return distanceLod_; }
    void SetDistanceLod(const DownTool::FbxDistanceLod& value) { distanceLod_ = value; }
    bool GetBuildingWhiteModel() const { return buildingWhiteModel_; }
    void SetBuildingWhiteModel(bool value) { buildingWhiteModel_ = value; }
    double GetBuildingChunkSizeMeters() const { return buildingChunkSizeMeters_; }
    void SetBuildingChunkSizeMeters(double value) { buildingChunkSizeMeters_ = value; }
    bool UsesSatelliteRoof() const
    {
        return !buildingWhiteModel_ &&
            roofTextureMode == DownTool::AmapBuildingFbxRoofTextureMode::Satellite;
    }
    double GetCesiumErrorMeters() const { return cesiumErrorMeters_; }
    void SetCesiumErrorMeters(double value) { cesiumErrorMeters_ = value; }
    uint32_t GetCesiumLodLevels() const { return cesiumLodLevels_; }
    void SetCesiumLodLevels(uint32_t value) { cesiumLodLevels_ = value; }
    double GetCesiumHeightOffsetMeters() const { return cesiumHeightOffsetMeters_; }
    void SetCesiumHeightOffsetMeters(double value) { cesiumHeightOffsetMeters_ = value; }
    const std::filesystem::path& GetCesiumGeoidPath() const { return cesiumGeoidPath_; }
    void SetCesiumGeoidPath(const std::filesystem::path& value) { cesiumGeoidPath_ = value; }
    bool GetCesiumTextureMipmaps() const { return cesiumTextureMipmaps_; }
    void SetCesiumTextureMipmaps(bool value) { cesiumTextureMipmaps_ = value; }

protected:
    uint32_t terrainMaximumTriangles_ = 0;
    bool fbxPerTile_ = false;
    DownTool::FbxDistanceLod distanceLod_;
    bool buildingWhiteModel_ = false;
    double buildingChunkSizeMeters_ = 2200.;
    double cesiumErrorMeters_ = 1.;
    uint32_t cesiumLodLevels_ = 4;
    double cesiumHeightOffsetMeters_ = 0.;
    std::filesystem::path cesiumGeoidPath_;
    bool cesiumTextureMipmaps_ = false;
};

struct ExportContentGroup
{
    std::string id;
    std::string name;
    bool enabled = true;
    std::vector<ExportComponent> components;
};

struct ExportConfiguration
{
    ExportRangeMode rangeMode = ExportRangeMode::CenterRadius;
    DownTool::LonLat centerWgs84;
    double radiusMeters = 0.;
    DownTool::Wgs84Polygons polygonsWgs84;
    std::string kmlFileName;
    uint32_t zoom = 15;
    std::vector<SatelliteExportSource> satelliteSources;
    std::set<DownTool::AmapVectorRenderCategory> gisCategories;
    std::set<GisExportMode> gisModes;
    std::map<DownTool::AmapVectorRenderCategory, DownTool::AmapVectorColor> gisColors;
    std::filesystem::path outputRoot;
    bool exportTiles = false;
    bool exportMergedImage = false;
    bool exportFbx = false;
    bool exportTerrainHeight = false;
    bool exportGeoJson = false;
    bool colorBuildingsByHeight = false;
    bool exportBuildingFbx = false;
    std::filesystem::path buildingWallTexturePath = std::filesystem::u8path("贴图/墙体");
    std::filesystem::path buildingRoofTexturePath = std::filesystem::u8path("贴图/房顶");
    DownTool::AmapBuildingFbxTextureMode buildingFbxWallTextureMode =
        DownTool::AmapBuildingFbxTextureMode::MergedAtlas;
    DownTool::AmapBuildingFbxRoofTextureMode buildingFbxRoofTextureMode =
        DownTool::AmapBuildingFbxRoofTextureMode::MergedAtlas;
    DownTool::AmapBuildingFbxAtlasImageFormat buildingFbxAtlasImageFormat =
        DownTool::AmapBuildingFbxAtlasImageFormat::Jpg;
    double buildingLayerHeightCentimeters = 45.;
    uint32_t buildingMaxWallMaterialsPerBucket = 1;
    uint32_t buildingTextureRandomSeed = 0;
    uint32_t mergedImageResolution = 16384;
    std::string mergedImageFormat = "png";
    uint32_t fbxTextureSize = 4096;
    std::string fbxTextureFormat = "png";
    double fbxTerrainSampleRateMeters = 30.;
    std::vector<ExportContentGroup> groups;
    // 下面几项只在一次导出执行期间改写输出位置，不写入任务记录。
    std::filesystem::path executionRootOverride;
    bool flatSourceOutput = false;
    std::optional<bool> includeBaseLayersOverride;
    std::optional<bool> includeLabelsOverride;
    std::filesystem::path geoJsonOutputFileOverride;
    std::filesystem::path buildingFbxOutputOverride;
    uint32_t executionTileSize = 0;
    uint32_t executionFbxSubdivision = 0;
    std::optional<DownTool::FbxPlanetShape> executionFbxShape;

    const DownTool::DownloadRegions& GetDownloadRegions() const { return downloadRegions_; }
    void SetDownloadRegions(const DownTool::DownloadRegions& value) { downloadRegions_ = value; }
    uint32_t GetTerrainMaximumTriangles() const { return terrainMaximumTriangles_; }
    void SetTerrainMaximumTriangles(uint32_t value) { terrainMaximumTriangles_ = value; }
    bool GetFbxPerTile() const { return fbxPerTile_; }
    void SetFbxPerTile(bool value) { fbxPerTile_ = value; }
    const DownTool::FbxDistanceLod& GetDistanceLod() const { return distanceLod_; }
    void SetDistanceLod(const DownTool::FbxDistanceLod& value) { distanceLod_ = value; }
    bool GetBuildingWhiteModel() const { return buildingWhiteModel_; }
    void SetBuildingWhiteModel(bool value) { buildingWhiteModel_ = value; }
    double GetBuildingChunkSizeMeters() const { return buildingChunkSizeMeters_; }
    void SetBuildingChunkSizeMeters(double value) { buildingChunkSizeMeters_ = value; }
    const std::vector<ExportSourceEntry>& GetExecutionVectorSources() const
    {
        return executionVectorSources_;
    }
    void SetExecutionVectorSources(const std::vector<ExportSourceEntry>& value)
    {
        executionVectorSources_ = value;
    }

protected:
    DownTool::DownloadRegions downloadRegions_;
    uint32_t terrainMaximumTriangles_ = 0;
    bool fbxPerTile_ = false;
    DownTool::FbxDistanceLod distanceLod_;
    bool buildingWhiteModel_ = false;
    double buildingChunkSizeMeters_ = 2200.;
    // 仅当前组件执行使用；持久化使用 groups 中的 sources。
    std::vector<ExportSourceEntry> executionVectorSources_;
};

// 高德、腾讯、百度的“行政地名”图源：只导出行政地名，可按等级选择。
[[nodiscard]] bool IsAdministrativeNameSource(const ExportSourceEntry& source);

[[nodiscard]] bool HasAdministrativeNameSource(const std::vector<ExportContentGroup>& groups);

// 行政地名字号倍数允许的范围；超出范围的输入会被截到边界。
inline constexpr double kMinimumAdministrativeLabelScale = 0.5;
inline constexpr double kMaximumAdministrativeLabelScale = 32.;

[[nodiscard]] std::map<DownTool::VectorDataSource, double> AdministrativeLabelScales(
    const std::vector<ExportSourceEntry>& sources);

// 线类在线图源（道路、高速、地铁、水、其他、全部）可以开关沿线名称；导入的 SHP 不提供该选项。
[[nodiscard]] bool HasLineLabelOption(const ExportSourceEntry& source);

// 关闭了“显示名称”的图源对应的“数据来源 + 类别”，交给渲染器跳过这些名称。
[[nodiscard]] std::set<std::pair<DownTool::VectorDataSource, DownTool::AmapVectorRenderCategory>>
HiddenLineLabels(const std::vector<ExportSourceEntry>& sources);

// 至少一个图源要显示沿线名称时为真；高德的名称在标注图层，需要一并下载。
[[nodiscard]] bool HasVisibleLineLabels(const std::vector<ExportSourceEntry>& sources);

// 手动选择过等级时使用该选择，否则按导出显示层级给出默认等级。
[[nodiscard]] DownTool::AdministrativeLevels EffectiveAdministrativeLevels(
    const ExportSourceEntry& source, uint32_t zoom);

void ConfigureGisVectorSources(DownTool::AmapVectorDownloadOptions& options,
                               const std::vector<ExportSourceEntry>& sources);

[[nodiscard]] DownTool::GisSpatialRange ExportGisSpatialRange(
    const ExportConfiguration& configuration);

// 图片输出（大图、XYZ、FBX 贴图）用的范围：不按下载多边形精确裁剪，而是取范围外接矩形外扩
// 一个导出层级瓦片，使 GIS 与卫星图一样铺满与范围相交的完整瓦片；GIS 排除区照常生效。
[[nodiscard]] DownTool::GisSpatialRange ExportGisImageSpatialRange(
    const ExportConfiguration& configuration);

inline constexpr double kMinimumGisLineScale = 0.25;
inline constexpr double kMaximumGisLineScale = 16.;

struct ExportTaskRecord
{
    std::string id;
    std::string title;
    std::string detail;
    std::string outputPath;
    std::string createdAt;
    std::string finishedAt;
    ExportTaskState state = ExportTaskState::Queued;
    std::string stage = "等待执行";
    double progress = 0.;
    uint64_t completed = 0;
    uint64_t total = 0;
    std::string error;
    std::optional<ExportConfiguration> configuration;
};

[[nodiscard]] std::string ExportTaskStateName(ExportTaskState state);

[[nodiscard]] std::filesystem::path ExportTaskOutputRoot(
    const ExportConfiguration& configuration, std::string_view taskId);

[[nodiscard]] std::filesystem::path ExportGisOverlayInputRoot(
    bool exportTiles, const std::filesystem::path& tileOutputPath,
    const std::filesystem::path& temporaryRoot);

// 分组配置不合法时返回错误；没有分组时返回空字符串，交给旧导出校验。
[[nodiscard]] std::string GroupedExportError(const ExportConfiguration& configuration);

[[nodiscard]] std::string GroupedMergedImageWorkingFormat(
    const ExportComponent& component);

class ExportGroupedRunner;

class ExportTaskManager
{
    friend class ExportGroupedRunner;

  public:
    explicit ExportTaskManager(
        std::function<void()> changeCallback,
        std::filesystem::path recordsPath =
            std::filesystem::u8path("cache/导出任务.json"),
        ExportDownloaderFactory downloaderFactory = {});

    ~ExportTaskManager();

    ExportTaskManager(const ExportTaskManager&) = delete;
    ExportTaskManager& operator=(const ExportTaskManager&) = delete;

    [[nodiscard]] std::string Enqueue(const ExportConfiguration& configuration);

    [[nodiscard]] std::string Enqueue(const ExportConfiguration& configuration,
                                      std::string_view title, std::string& error);

    bool Restart(std::string_view taskId, const ExportConfiguration& configuration,
                 std::string& error, std::optional<std::string_view> title = std::nullopt);

    bool Rename(std::string_view taskId, std::string_view title, std::string& error);

    bool Cancel(std::string_view taskId);

    bool RemoveFinished(std::string_view taskId);

    bool DeleteFinishedOutput(std::string_view taskId, std::string& error);

    void ClearFinished();

    // 从输出根目录或其“导出任务”子目录找回历史记录，返回供任务页显示的扫描结果。
    bool ScanExistingTasks(const std::filesystem::path& directory, std::string& message);

    [[nodiscard]] std::vector<ExportTaskRecord> GetRecords() const;

  private:
    struct QueuedExport
    {
        std::string taskId;
        ExportConfiguration configuration;
        bool replaceOutput = false;
    };

    struct SatelliteDownloadOptions
    {
        std::filesystem::path outputRoot;
        std::string mergedImageFormat;
        std::string fbxTextureFormat;
        std::string progressStagePrefix;
        double stepProgressStart = 0.;
        double stepProgressSpan = 1.;
        uint32_t maxDownloadQueue = 0;
        bool transparentMultidateEmptyTiles = false;
        bool forceMultidateLatestWmts = false;
        bool maxZoomTilesOnly = false;
        bool reportStepComplete = true;
        std::optional<bool> exportTilesOverride;
        std::optional<bool> exportMergedImageOverride;
        std::optional<bool> exportFbxOverride;
        std::optional<uint32_t> mergedImageResolutionOverride;
        std::optional<uint32_t> fbxTextureSizeOverride;
        std::optional<uint32_t> tileSizeOverride;
        std::optional<uint32_t> fbxSubdivisionOverride;
        std::optional<DownTool::FbxPlanetShape> fbxShapeOverride;
        std::filesystem::path xyzOutputPathOverride;
        std::filesystem::path mergedImageOutputPathOverride;
        std::filesystem::path fbxOutputPathOverride;
    };

    void WorkerLoop();

    bool RunExport(const QueuedExport& queuedExport, std::string& error);

    bool RunReplacementExport(const QueuedExport& queuedExport, std::string& error);

    bool RunGroupedExport(const QueuedExport& queuedExport, std::string& error);

    bool RunSatelliteExport(const QueuedExport& queuedExport,
                            const SatelliteExportSource& source,
                            const std::shared_ptr<DownTool::CopernicusDemData>& elevationData,
                            size_t stepIndex, size_t stepCount,
                            std::string& error,
                            bool maxZoomTilesOnly = false);

    bool RunSatelliteDownloaderToRoot(
        const QueuedExport& queuedExport,
        const SatelliteExportSource& source,
        const SatelliteDownloadOptions& options,
        const std::shared_ptr<DownTool::CopernicusDemData>& elevationData,
        size_t stepIndex, size_t stepCount,
        std::string& error);

    bool RunTianDiTuMultidateCompositeExport(
        const QueuedExport& queuedExport,
        const SatelliteExportSource& source,
        const std::shared_ptr<DownTool::CopernicusDemData>& elevationData,
        size_t stepIndex, size_t stepCount,
        std::string& error,
        bool maxZoomTilesOnly = false);

    bool RunGisExport(const QueuedExport& queuedExport,
                      const std::set<DownTool::AmapVectorRenderCategory>& categories,
                      GisExportMode mode, std::string_view name,
                      const std::shared_ptr<DownTool::CopernicusDemData>& elevationData,
                      size_t stepIndex, size_t stepCount,
                      std::string& error);

    bool RunBuildingFbxExport(const QueuedExport& queuedExport,
                              const std::shared_ptr<DownTool::CopernicusDemData>& elevationData,
                              size_t stepIndex, size_t stepCount,
                              std::string& error);

    bool RunGeoJsonExport(const QueuedExport& queuedExport,
                          size_t stepIndex, size_t stepCount,
                          std::string& error);

    bool RunShapefileExport(const QueuedExport& queuedExport,
                           size_t stepIndex, size_t stepCount, std::string& error);

    std::optional<DownTool::AmapVectorDecodedData> DownloadGisVectorData(
        const QueuedExport& queuedExport, size_t stepIndex, size_t stepCount, std::string& error);

    void UpdateProgress(std::string_view taskId, std::string stage,
                        double progress, uint64_t completed, uint64_t total);

    void FinishTask(std::string_view taskId, ExportTaskState state,
                    std::string error = {});

    void SetActiveDownloader(DownTool::DownToolBase* downloader);

    void ClearActiveDownloader();

    void LoadRecords();

    static std::optional<ExportTaskRecord> ReadTaskSnapshot(
        const std::filesystem::path& taskDirectory, bool& needsSnapshot);

    static std::optional<ExportTaskRecord> ReadTaskDirectory(
        const std::filesystem::path& directory, bool& needsSnapshot);

    bool SaveRecords(bool force, std::string_view changedTaskId = {});

    // 调用方持有 recordsFileMutex_，可将改名、入队和目录发布与持久化串行化。
    bool SaveLockedRecords(bool force, std::string_view changedTaskId = {});

    std::optional<std::filesystem::path> WriteTaskSnapshot(const ExportTaskRecord& record) const;
    std::filesystem::path FallbackRecordRoot() const;
    bool WritePathIndex(const std::vector<std::filesystem::path>& directories);

    void NotifyChanged() const;

    [[nodiscard]] bool IsCancellationRequested() const;

    std::function<void()> changeCallback_;
    ExportDownloaderFactory downloaderFactory_;
    std::filesystem::path recordsPath_;
    mutable std::mutex mutex_;
    std::mutex recordsFileMutex_;
    bool preserveDamagedIndex_ = false;
    // 由 recordsFileMutex_ 保护。暂时离线的目录在其他任务更新时仍保留在索引中。
    std::map<std::string, std::filesystem::path> recordDirectories_;
    std::vector<std::filesystem::path> unavailableDirectories_;
    std::optional<std::vector<std::filesystem::path>> savedDirectories_;
    std::condition_variable condition_;
    std::vector<ExportTaskRecord> records_;
    std::deque<QueuedExport> queue_;
    std::thread worker_;
    // 仅在工作线程执行导出期间有效；读取和清空由 mutex_ 保护。
    DownTool::DownToolBase* activeDownloader_ = nullptr;
    std::atomic_bool cancelActive_{false};
    bool stopping_ = false;
    bool publishingOutput_ = false;
    std::chrono::steady_clock::time_point lastSaveTime_{};
    std::chrono::steady_clock::time_point lastProgressNotificationTime_{};
};

class ExportGroupedRunner
{
  public:
    static bool Run(ExportTaskManager& manager,
                    const ExportTaskManager::QueuedExport& queuedExport,
                    std::string& error);
};
} // namespace DomDownToolPreview
