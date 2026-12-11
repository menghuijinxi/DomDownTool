#include "PostProcessTestSupport.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"
#include "zlib.h"
#include "amap_vector_tile.pb.h"

#include "AmapVectorDownloader.h"
#include "TencentVectorDecoder.h"
#include "TencentVectorDownloader.h"
#include "BaiduVectorTestSupport.h"
#include "ExportTaskStorageTestSupport.h"
#include "DownToolBase.h"
#include "CopernicusDem.h"
#include "preview/ExportTaskManager.h"
#include "preview/ExportImageComposer.h"
#include "ShapefileTestSupport.h"

namespace
{
using Json = nlohmann::json;

Json loadJsonFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return input.is_open() ? Json::parse(input, nullptr, false)
                           : Json::parse(std::string{}, nullptr, false);
}

std::string readTextFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

const DomDownToolPreview::ExportTaskRecord* findRecord(
    const std::vector<DomDownToolPreview::ExportTaskRecord>& records,
    const std::string& id)
{
    const auto record = std::find_if(
        records.begin(), records.end(),
        [&id](const DomDownToolPreview::ExportTaskRecord& item) { return item.id == id; });
    return record == records.end() ? nullptr : &*record;
}

bool equalPolygons(
    const DownTool::Wgs84Polygons& left,
    const DownTool::Wgs84Polygons& right)
{
    if (left.size() != right.size())
    {
        return false;
    }
    for (size_t ringIndex = 0; ringIndex < left.size(); ++ringIndex)
    {
        if (left[ringIndex].size() != right[ringIndex].size())
        {
            return false;
        }
        for (size_t coordinateIndex = 0;
             coordinateIndex < left[ringIndex].size();
             ++coordinateIndex)
        {
            const DownTool::LonLat& leftCoordinate =
                left[ringIndex][coordinateIndex];
            const DownTool::LonLat& rightCoordinate =
                right[ringIndex][coordinateIndex];
            if (leftCoordinate.lon != rightCoordinate.lon ||
                leftCoordinate.lat != rightCoordinate.lat)
            {
                return false;
            }
        }
    }
    return true;
}

bool waitForFinished(DomDownToolPreview::ExportTaskManager& manager,
                     const std::string& taskId,
                     std::chrono::seconds timeout = std::chrono::seconds(2))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline)
    {
        const std::vector<DomDownToolPreview::ExportTaskRecord> records = manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* record = findRecord(records, taskId);
        if (record && record->state != DomDownToolPreview::ExportTaskState::Queued &&
            record->state != DomDownToolPreview::ExportTaskState::Running)
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

template<typename Predicate>
bool waitForCondition(Predicate predicate)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (predicate())
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

struct BlockingDownloaderControl
{
    std::atomic_bool started = false;
    std::atomic_bool stopObserved = false;
    std::atomic_bool allowFinish = false;
    std::atomic_bool reportProgress = false;
    std::atomic_bool progressDelivered = false;
};

class BlockingDownloader final : public DownTool::DownToolBase
{
  public:
    explicit BlockingDownloader(std::shared_ptr<BlockingDownloaderControl> control)
        : control_(std::move(control))
    {
    }

    void StartDown() override
    {
        control_->started.store(true, std::memory_order_release);
        while (!bStop.load(std::memory_order_relaxed) &&
               !control_->allowFinish.load(std::memory_order_acquire))
        {
            if (control_->reportProgress.exchange(false))
            {
                ReportProgress("测试下载进度", 3, 10);
                control_->progressDelivered = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (bStop.load(std::memory_order_relaxed))
        {
            ReportProgress("取消请求后的进度", 1, 10);
            control_->stopObserved.store(true, std::memory_order_release);
        }
        while (!control_->allowFinish.load(std::memory_order_acquire))
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

  private:
    std::shared_ptr<BlockingDownloaderControl> control_;
};

class CountingDownloader final : public DownTool::DownToolBase
{
  public:
    explicit CountingDownloader(std::shared_ptr<std::atomic_uint32_t> startCount)
        : startCount_(std::move(startCount))
    {
    }

    void StartDown() override
    {
        startCount_->fetch_add(1, std::memory_order_relaxed);
    }

  private:
    std::shared_ptr<std::atomic_uint32_t> startCount_;
};

class ProgressBurstDownloader final : public DownTool::DownToolBase
{
  public:
    void StartDown() override
    {
        constexpr uint64_t kProgressCount = 20000;
        for (uint64_t completed = 1; completed <= kProgressCount; ++completed)
        {
            ReportProgress("下载瓦片", completed, kProgressCount);
        }

        const std::filesystem::path outputRoot =
            std::filesystem::u8path(GetPostProcessOutputPath());
        std::error_code directoryError;
        std::filesystem::create_directories(outputRoot, directoryError);
        if (!directoryError)
        {
            std::ofstream(outputRoot / "meta.json", std::ios::binary) << "{}\n";
        }
    }
};

class ImageOutputDownloader final : public DownTool::DownToolBase
{
  public:
    explicit ImageOutputDownloader(cv::Scalar color,
                                   std::shared_ptr<std::atomic<double>> elevationReference = {},
                                   std::shared_ptr<std::atomic<double>> sampledElevation = {},
                                   std::shared_ptr<std::atomic_bool> perTile = {})
        : color_(color), elevationReference_(std::move(elevationReference)),
          sampledElevation_(std::move(sampledElevation)), perTile_(std::move(perTile))
    {
    }

    void StartDown() override
    {
        if (perTile_)
        {
            perTile_->store(GetFbxPerTile());
        }
        if (elevationReference_)
        {
            elevationReference_->store(GetFbxElevationReferenceMeters());
        }
        if (sampledElevation_ && GetFbxElevationSampler())
        {
            sampledElevation_->store(GetFbxElevationSampler()(GetCenterLonLat()).value_or(-9999.));
        }
        ReportProgress("下载瓦片", 1, 2);
        if (GetPostProcessEnabled())
        {
            const std::filesystem::path outputRoot =
                std::filesystem::u8path(GetPostProcessOutputPath());
            const std::filesystem::path tilePath = outputRoot / "15" / "1" / "2.png";
            writeImage(tilePath);
            std::ofstream(outputRoot / "meta.json", std::ios::binary) << "{}\n";
        }
        if (GetPostProcessMergedImageEnabled())
        {
            writeImage(std::filesystem::u8path(GetPostProcessMergedImageOutputPath()));
        }
        if (GetPostProcessFbxEnabled())
        {
            const std::filesystem::path fbxRoot = std::filesystem::u8path(GetFbxOutputPath());
            writeImage(fbxRoot / "0_0.png");
            std::ofstream(fbxRoot / "manifest.json", std::ios::binary) << "{}\n";
        }
        ReportProgress("合并大图", 1, 1);
    }

  private:
    void writeImage(const std::filesystem::path& path) const
    {
        std::error_code directoryError;
        std::filesystem::create_directories(path.parent_path(), directoryError);
        if (directoryError)
        {
            return;
        }

        const cv::Mat image(2, 2, CV_8UC4, color_);
        std::string extension = path.extension().string();
        if (extension.empty())
        {
            extension = ".png";
        }

        cv::Mat convertedImage;
        const cv::Mat* imageToEncode = &image;
        if (extension == ".jpg" || extension == ".jpeg")
        {
            cv::cvtColor(image, convertedImage, cv::COLOR_BGRA2BGR);
            imageToEncode = &convertedImage;
        }

        std::vector<unsigned char> encoded;
        if (!cv::imencode(extension, *imageToEncode, encoded))
        {
            return;
        }

        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output.is_open())
        {
            return;
        }
        output.write(
            reinterpret_cast<const char*>(encoded.data()),
            static_cast<std::streamsize>(encoded.size()));
    }

    cv::Scalar color_;
    std::shared_ptr<std::atomic<double>> elevationReference_;
    std::shared_ptr<std::atomic<double>> sampledElevation_;
    std::shared_ptr<std::atomic_bool> perTile_;
};

class FailingDownloader final : public DownTool::DownToolBase
{
  public:
    void StartDown() override { throw std::runtime_error("模拟重新下载失败"); }
};

class RetryExhaustedDownloader final : public DownTool::GoogleDownBase
{
  public:
    RetryExhaustedDownloader(std::filesystem::path responsePath,
                             std::shared_ptr<std::atomic_uint32_t> requestCount)
        : responsePath_(std::move(responsePath)), requestCount_(std::move(requestCount))
    {
    }

    void CalculateDownRange() override
    {
        MinTile = DownTool::Tile(1, 0, Zoom);
        MaxTile = MinTile;
    }

    std::string MakeUri(const DownTool::Tile&) override
    {
        requestCount_->fetch_add(1, std::memory_order_relaxed);
        return "file:///" + responsePath_.generic_string();
    }

  private:
    std::filesystem::path responsePath_;
    std::shared_ptr<std::atomic_uint32_t> requestCount_;
};

DomDownToolPreview::ExportConfiguration makeCancelableConfiguration(
    const std::filesystem::path& outputRoot)
{
    DomDownToolPreview::ExportConfiguration configuration;
    configuration.radiusMeters = 1000.;
    configuration.outputRoot = outputRoot;
    configuration.exportTiles = true;
    configuration.fbxTextureFormat = "jpg";
    configuration.fbxTerrainSampleRateMeters = 60.;
    configuration.SetTerrainMaximumTriangles(8192);
    configuration.satelliteSources.push_back(
        {"test.satellite", "测试卫星", outputRoot / "cache"});
    return configuration;
}

bool verifyGroupedMergedImageWorkingFormat(const std::filesystem::path& testRoot)
{
    DomDownToolPreview::ExportComponent mixedMergedImage;
    mixedMergedImage.kind = DomDownToolPreview::ExportComponentKind::MergedImage;
    mixedMergedImage.imageFormat = "jpg";
    mixedMergedImage.sources.push_back({
        "test.satellite", "测试卫星",
        DomDownToolPreview::ExportSourceKind::Imagery,
        testRoot / "mixed-format-satellite-cache"});
    mixedMergedImage.sources.push_back({
        "test.gis", "道路",
        DomDownToolPreview::ExportSourceKind::Gis,
        testRoot / "mixed-format-gis-cache"});
    DomDownToolPreview::ExportComponent imageryOnlyMergedImage = mixedMergedImage;
    imageryOnlyMergedImage.sources.pop_back();
    return postprocess_test::Require(
               DomDownToolPreview::GroupedMergedImageWorkingFormat(
                   mixedMergedImage) == "png",
               "影像与 GIS 组合大图没有固定使用 PNG 中间格式") &&
        postprocess_test::Require(
               DomDownToolPreview::GroupedMergedImageWorkingFormat(
                   imageryOnlyMergedImage) == "jpg",
               "纯影像大图不应改写用户选择的最终格式");
}

bool verifyFinalJpegComposition(const std::filesystem::path& testRoot)
{
    const cv::Mat baseImage(32, 32, CV_8UC4, cv::Scalar(10, 20, 30, 255));
    const cv::Mat overlayImage(32, 32, CV_8UC4, cv::Scalar(110, 120, 130, 128));
    const std::filesystem::path baseImagePath = testRoot / "final-base.png";
    const std::filesystem::path overlayImagePath = testRoot / "final-overlay.png";
    const std::filesystem::path jpegPath = testRoot / "final-composed.jpg";
    std::string composeError;
    if (!postprocess_test::Require(
            cv::imwrite(
                postprocess_test::PathToUtf8String(baseImagePath),
                baseImage) &&
                cv::imwrite(
                    postprocess_test::PathToUtf8String(overlayImagePath),
                    overlayImage) &&
                DomDownToolPreview::ExportImageComposer::CompositeImage(
                    baseImagePath, overlayImagePath, jpegPath, composeError),
            "PNG 中间图无法生成用户选择的 JPG 最终大图：" + composeError) ||
        !postprocess_test::RequireJpegEncoding(jpegPath))
    {
        return false;
    }

    const cv::Mat jpegImage = cv::imread(
        postprocess_test::PathToUtf8String(jpegPath),
        cv::IMREAD_UNCHANGED);
    const cv::Vec3b pixel = jpegImage.empty() ?
        cv::Vec3b(0, 0, 0) : jpegImage.at<cv::Vec3b>(16, 16);
    return postprocess_test::Require(
        jpegImage.channels() == 3 &&
            std::abs(static_cast<int>(pixel[0]) - 60) <= 3 &&
            std::abs(static_cast<int>(pixel[1]) - 70) <= 3 &&
            std::abs(static_cast<int>(pixel[2]) - 80) <= 3,
        "最终 JPG 没有保留 PNG 中间图的透明叠加结果");
}

bool verifyCesiumConfiguration(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    ExportConfiguration configuration;
    configuration.centerWgs84 = {116.4, 39.9};
    configuration.radiusMeters = 400.;
    configuration.zoom = 17;
    configuration.outputRoot = testRoot / "cesium-output";
    ExportContentGroup group;
    group.id = "cesium-group";
    group.name = "Cesium";
    ExportComponent terrain;
    terrain.id = "cesium-terrain";
    terrain.kind = ExportComponentKind::CesiumTerrain;
    terrain.elevationSampleMeters = 30.;
    terrain.SetCesiumErrorMeters(2.);
    terrain.SetCesiumHeightOffsetMeters(12.);
    terrain.SetCesiumGeoidPath(testRoot / "geoid.pgm");
    ExportComponent building = terrain;
    building.id = "cesium-buildings";
    building.kind = ExportComponentKind::CesiumBuildings;
    building.SetCesiumLodLevels(3);
    if (!postprocess_test::Require(!building.GetCesiumTextureMipmaps(),
            "建筑 Mipmap 必须默认关闭"))
    {
        return false;
    }
    building.SetCesiumTextureMipmaps(true);
    building.SetBuildingChunkSizeMeters(250.);
    building.textureSize = 512;
    ExportSourceEntry source;
    source.id = "gis.building";
    source.kind = ExportSourceKind::Gis;
    source.gisCategory = DownTool::AmapVectorRenderCategory::Building;
    building.sources.push_back(source);
    group.components = {terrain, building};
    configuration.groups.push_back(group);
    if (!postprocess_test::Require(GroupedExportError(configuration).empty(),
            "独立 Cesium 组件不能通过配置校验"))
    {
        return false;
    }
    configuration.groups[0].components[0].elevationSampleMeters =
        std::numeric_limits<double>::infinity();
    if (!postprocess_test::Require(!GroupedExportError(configuration).empty(),
            "Cesium 地形接受了无限采样间距"))
    {
        return false;
    }
    configuration.groups[0].components[0] = terrain;
    configuration.groups[0].components[1].SetCesiumLodLevels(1);
    if (!postprocess_test::Require(!GroupedExportError(configuration).empty(),
            "Cesium 建筑接受了单层伪金字塔"))
    {
        return false;
    }
    const auto recordsPath = testRoot / "cesium-records.json";
    {
        ExportTaskManager manager({}, recordsPath);
        const auto id = manager.Enqueue(configuration);
        if (!postprocess_test::Require(waitForFinished(manager, id),
                "无效 Cesium 参数没有在下载前结束"))
        {
            return false;
        }
    }
    ExportTaskManager restored({}, recordsPath);
    const auto records = restored.GetRecords();
    if (!postprocess_test::Require(records.size() == 1 &&
            records[0].configuration.has_value(), "Cesium 配置没有持久化"))
    {
        return false;
    }
    const auto& components = records[0].configuration->groups[0].components;
    if (!postprocess_test::Require(components.size() == 2 &&
        components[0].kind == ExportComponentKind::CesiumTerrain &&
        components[1].kind == ExportComponentKind::CesiumBuildings &&
        components[0].GetCesiumErrorMeters() == 2. &&
        components[0].GetCesiumHeightOffsetMeters() == 12. &&
        components[0].GetCesiumGeoidPath() == terrain.GetCesiumGeoidPath() &&
        components[1].GetBuildingChunkSizeMeters() == 250. &&
        components[1].GetCesiumLodLevels() == 1 && components[1].textureSize == 512 &&
        components[1].GetCesiumTextureMipmaps(),
        "Cesium 地形/建筑组件重启后参数不一致"))
    {
        return false;
    }
    Json legacy = {{"version", 1}, {"tasks", export_task_test::ReadIndexedTasks(recordsPath)}};
    for (auto& component : legacy["tasks"][0]["configuration"]["groups"][0]["components"])
    {
        component.erase("cesiumTextureMipmaps");
    }
    const auto legacyPath = testRoot / "legacy-cesium-records.json";
    {
        std::ofstream output(legacyPath, std::ios::binary);
        output << legacy.dump(2);
    }
    ExportTaskManager legacyManager({}, legacyPath);
    const auto legacyRecords = legacyManager.GetRecords();
    return postprocess_test::Require(legacyRecords.size() == 1 &&
        legacyRecords[0].configuration.has_value() &&
        !legacyRecords[0].configuration->groups[0].components[1].GetCesiumTextureMipmaps(),
        "旧配置缺少 Mipmap 字段时没有默认关闭");
}

bool verifySeaLevelExports(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    const auto root = testRoot / "sea-level";
    std::filesystem::create_directories(root);
    // 该检查放在进程末尾，将默认 DEM 缓存隔离到 tmp，避免读取或修改真实缓存。
    std::filesystem::current_path(root);
    DownTool::CopernicusDemOptions demOptions;
    const std::string tileId = "Copernicus_DSM_COG_10_N39_00_E116_00_DEM";
    const auto demPath = demOptions.cachePath / tileId / (tileId + ".tif");
    std::filesystem::create_directories(demPath.parent_path());
    cv::Mat image(4, 4, CV_32FC1, cv::Scalar(150.F));
    image.at<float>(3, 3) = 25.F;
    std::vector<unsigned char> encoded;
    if (!cv::imencode(".tif", image, encoded))
    {
        return false;
    }
    {
        std::ofstream output(demPath, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(encoded.data()),
                     static_cast<std::streamsize>(encoded.size()));
        if (!output.good())
        {
            return false;
        }
    }

    for (bool grouped : {false, true})
    {
        for (bool outer : {false, true})
        {
            ExportConfiguration configuration;
            configuration.centerWgs84 = {116.5, 39.5};
            configuration.radiusMeters = outer ? 40000. : 20000.;
            configuration.zoom = outer ? 15 : 18;
            configuration.outputRoot = root / "output";
            configuration.exportFbx = true;
            configuration.exportTerrainHeight = true;
            if (outer)
            {
                DownTool::DownloadRegion flattened;
                flattened.SetId("flatten");
                flattened.SetName("周边平整区域");
                flattened.SetRole(DownTool::DownloadRegionRole::FlattenTerrain);
                flattened.SetVertices(
                    {{116.5, 39.01}, {116.99, 39.01}, {116.99, 39.5}, {116.5, 39.5}});
                auto disabled = flattened;
                disabled.SetId("disabled-flatten");
                disabled.SetEnabled(false);
                disabled.SetVertices(
                    {{116.01, 39.01}, {116.99, 39.01}, {116.99, 39.99}, {116.01, 39.99}});
                configuration.SetDownloadRegions({flattened, disabled});
            }
            ExportSourceEntry source;
            source.id = "test.satellite";
            source.name = "测试卫星";
            source.kind = ExportSourceKind::Imagery;
            source.cachePath = root / "imagery-cache";
            if (grouped)
            {
                ExportContentGroup group;
                group.id = "terrain-group";
                group.name = "地形";
                ExportComponent component;
                component.id = "terrain";
                component.kind = ExportComponentKind::BasePlate;
                component.exportElevation = true;
                component.sources.push_back(source);
                group.components.push_back(component);
                configuration.groups.push_back(group);
            }
            else
            {
                configuration.satelliteSources.push_back(
                    {source.id, source.name, source.cachePath});
            }
            demOptions.centerWgs84 = configuration.centerWgs84;
            demOptions.radiusMeters = configuration.radiusMeters;
            std::string error;
            const auto dem = DownTool::CopernicusDemData::Prepare(demOptions, error);
            if (!postprocess_test::Require(dem && dem->GetMinimumElevationMeters() ==
                                                      (outer ? 25. : 150.),
                                           "高程回归样例没有覆盖范围变化导致最低点变化：" + error))
            {
                return false;
            }

            const auto reference =
                std::make_shared<std::atomic<double>>(std::numeric_limits<double>::quiet_NaN());
            const auto sampled =
                std::make_shared<std::atomic<double>>(std::numeric_limits<double>::quiet_NaN());
            ExportTaskManager manager({}, root / "records.json",
                                      [reference, sampled](std::string_view) {
                                          return std::make_unique<ImageOutputDownloader>(
                                              cv::Scalar(10, 20, 30, 255), reference, sampled);
                                      });
            const auto taskId = manager.Enqueue(configuration);
            const bool finished = waitForFinished(manager, taskId);
            const auto records = manager.GetRecords();
            const auto* record = findRecord(records, taskId);
            if (!postprocess_test::Require(
                    finished && record && record->state == ExportTaskState::Succeeded,
                    "海拔零面导出任务失败：" + (record ? record->error : taskId)))
            {
                return false;
            }
            const auto metadata = loadJsonFile(ExportTaskOutputRoot(configuration, taskId) /
                                               std::filesystem::u8path("高度") / "meta.json");
            const double northernWeight = std::cos(39.375 * std::numbers::pi / 180.);
            const double southernWeight = std::cos(39.125 * std::numbers::pi / 180.);
            const double expected = outer ? (300. * northernWeight + 175. * southernWeight) /
                                                (2. * (northernWeight + southernWeight))
                                          : 150.;
            if (!postprocess_test::Require(std::abs(sampled->load() - expected) < 1.e-8,
                                           "旧式或分组导出未应用平整区，或停用的平整区仍生效"))
            {
                return false;
            }
            if (!postprocess_test::Require(reference->load() == 0. && metadata.is_object() &&
                                               metadata.value("referenceMode", "") == "sea-level" &&
                                               metadata.value("referenceElevationMeters", -1.) ==
                                                   0.,
                                           "不同范围或分组方式的导出没有统一使用海拔 0"))
            {
                return false;
            }
        }
    }
    return true;
}

bool verifyPerTileFbxConfiguration(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using postprocess_test::Require;
    for (const bool grouped : {false, true})
    {
        const auto root = testRoot / (grouped ? "per-tile-grouped" : "per-tile-legacy");
        const auto captured = std::make_shared<std::atomic_bool>(false);
        std::string taskId;
        {
            ExportTaskManager manager({}, root / "records.json", [captured](std::string_view) {
                return std::make_unique<ImageOutputDownloader>(cv::Scalar(10, 20, 30, 255), nullptr,
                                                               nullptr, captured);
            });
            ExportConfiguration configuration;
            configuration.radiusMeters = 1000.;
            configuration.outputRoot = root / "output";
            configuration.exportFbx = true;
            configuration.SetFbxPerTile(!grouped);
            ExportSourceEntry source;
            source.id = "test.satellite";
            source.name = "测试卫星";
            source.cachePath = root / "cache";
            if (grouped)
            {
                ExportComponent component;
                component.id = "terrain";
                component.kind = ExportComponentKind::BasePlate;
                component.SetFbxPerTile(true);
                component.sources = {source};
                ExportContentGroup group;
                group.id = "terrain-group";
                group.components = {component};
                configuration.groups = {group};
            }
            else
            {
                configuration.satelliteSources = {{source.id, source.name, source.cachePath}};
            }
            taskId = manager.Enqueue(configuration);
            if (!Require(waitForFinished(manager, taskId) && captured->load() &&
                             manager.GetRecords()[0].state == ExportTaskState::Succeeded,
                         "独立 FBX 设置没有传给下载器"))
            {
                return false;
            }
            configuration.SetFbxPerTile(grouped);
            if (grouped)
            {
                configuration.groups[0].components[0].SetFbxPerTile(false);
            }
            std::string error;
            if (!Require(manager.Restart(taskId, configuration, error) &&
                             waitForFinished(manager, taskId) && !captured->load() &&
                             manager.GetRecords().size() == 1 &&
                             manager.GetRecords()[0].state == ExportTaskState::Succeeded,
                         "重新下载没有更新原任务的 FBX 拆分设置：" + error))
            {
                return false;
            }
        }
        ExportTaskManager restored({}, root / "records.json");
        const auto records = restored.GetRecords();
        const auto* record = findRecord(records, taskId);
        if (!Require(
                record && record->configuration &&
                    record->configuration->GetFbxPerTile() == grouped &&
                    (!grouped || !record->configuration->groups[0].components[0].GetFbxPerTile()),
                "重启后没有恢复 FBX 拆分设置"))
        {
            return false;
        }
        Json legacy = {{"version", 1},
                       {"tasks", export_task_test::ReadIndexedTasks(root / "records.json")}};
        for (auto& task : legacy["tasks"])
        {
            auto& configuration = task["configuration"];
            configuration.erase("fbxPerTile");
            if (configuration.contains("groups"))
            {
                for (auto& group : configuration["groups"])
                {
                    for (auto& component : group["components"])
                    {
                        component.erase("fbxPerTile");
                    }
                }
            }
        }
        const auto legacyPath = root / "legacy-records.json";
        {
            std::ofstream output(legacyPath, std::ios::binary | std::ios::trunc);
            output << legacy.dump();
        }
        ExportTaskManager legacyManager({}, legacyPath);
        const auto legacyRecords = legacyManager.GetRecords();
        const auto* legacyRecord = findRecord(legacyRecords, taskId);
        if (!Require(legacyRecord && legacyRecord->configuration &&
                         !legacyRecord->configuration->GetFbxPerTile() &&
                         (!grouped ||
                          !legacyRecord->configuration->groups[0].components[0].GetFbxPerTile()),
                     "缺少拆分字段的旧任务未保持合并模式"))
        {
            return false;
        }
    }
    return true;
}

bool verifyRestartAndRename(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using postprocess_test::Require;
    const auto recordsPath = testRoot / "restart-records.json";
    std::string taskId;
    std::string outputPath;
    std::string createdAt;
    {
        unsigned downloaderMode = 0;
        const auto control = std::make_shared<BlockingDownloaderControl>();
        ExportTaskManager manager(
            {}, recordsPath, [&](std::string_view) -> std::unique_ptr<DownTool::DownToolBase> {
                if (downloaderMode == 1)
                {
                    return std::make_unique<FailingDownloader>();
                }
                if (downloaderMode == 2)
                {
                    return std::make_unique<BlockingDownloader>(control);
                }
                return std::make_unique<ImageOutputDownloader>(cv::Scalar(10, 20, 30, 255));
            });
        ExportConfiguration configuration = makeCancelableConfiguration(testRoot / "restart");
        configuration.exportMergedImage = true;
        std::string error;
        taskId = manager.Enqueue(configuration, "  新建地形 <高精度>  ", error);
        if (!Require(!taskId.empty() && waitForFinished(manager, taskId), "初始任务未结束"))
        {
            return false;
        }
        auto records = manager.GetRecords();
        outputPath = records.front().outputPath;
        createdAt = records.front().createdAt;
        const auto taskRoot = ExportTaskOutputRoot(configuration, taskId);
        const auto imageRoot = taskRoot / std::filesystem::u8path("卫星图/测试卫星");
        const auto oldRecordFile =
            taskRoot / std::filesystem::u8path("转换记录-" + taskId + ".txt");
        const auto oldRecordText = readTextFile(oldRecordFile);
        if (!Require(records.front().state == ExportTaskState::Succeeded &&
                         records.front().title == "新建地形 <高精度>" &&
                         std::filesystem::exists(imageRoot / "merged.png"),
                     "初始导出没有生成测试图片或保存自定义名称") ||
            !Require(manager.Enqueue(configuration, std::string(513, 'x'), error).empty() &&
                         manager.Enqueue(configuration, "含\n换行", error).empty() &&
                         !manager.Restart(taskId, configuration, error, " \t") &&
                         manager.GetRecords().size() == 1 &&
                         manager.GetRecords().front().title == "新建地形 <高精度>",
                     "无效名称创建了任务或修改了原任务") ||
            !Require(manager.Rename(taskId, "  北京中心高精度 <A>  ", error) &&
                         manager.GetRecords().front().title == "北京中心高精度 <A>",
                     "重命名失败或没有去掉名称两端的空白：" + error) ||
            !Require(!manager.Rename(taskId, " \t", error) &&
                         !manager.Rename(taskId, "含\n换行", error) &&
                         !manager.Rename("missing", "名称", error),
                     "重命名没有拒绝空名称、控制字符或不存在的任务"))
        {
            return false;
        }

        downloaderMode = 1;
        configuration.radiusMeters = 2000.;
        if (!Require(manager.Restart(taskId, configuration, error, "  重新下载 <测试>  ") &&
                         waitForFinished(manager, taskId),
                     "失败任务重新下载未结束：" + error))
        {
            return false;
        }
        records = manager.GetRecords();
        if (!Require(records.size() == 1 && records.front().state == ExportTaskState::Failed &&
                         records.front().title == "重新下载 <测试>" &&
                         std::filesystem::exists(imageRoot / "merged.png") &&
                         readTextFile(oldRecordFile) == oldRecordText,
                     "重新下载失败时改动了旧文件或新建了任务"))
        {
            return false;
        }

        downloaderMode = 2;
        if (!Require(manager.Restart(taskId, configuration, error) &&
                         waitForCondition([&] { return control->started.load(); }),
                     "可取消的重新下载没有启动：" + error))
        {
            control->allowFinish.store(true);
            return false;
        }
        const bool rejectedRunning = !manager.Restart(taskId, configuration, error);
        const bool renamedRunning = manager.Rename(taskId, "北京地形与建筑", error);
        const bool canceled = manager.Cancel(taskId);
        control->allowFinish.store(true);
        if (!Require(rejectedRunning && renamedRunning && canceled &&
                         waitForFinished(manager, taskId) &&
                         manager.GetRecords().front().state == ExportTaskState::Canceled &&
                         std::filesystem::exists(imageRoot / "merged.png"),
                     "运行中状态校验、重命名或取消后保留旧结果失败"))
        {
            return false;
        }

        control->started.store(false);
        control->allowFinish.store(false);
        const auto blockerId =
            manager.Enqueue(makeCancelableConfiguration(testRoot / "restart-blocker"));
        if (!Require(waitForCondition([&] { return control->started.load(); }),
                     "排队取消测试的阻塞任务未启动"))
        {
            control->allowFinish.store(true);
            return false;
        }
        const bool canceledQueued =
            manager.Restart(taskId, configuration, error) && manager.Cancel(taskId);
        const auto queuedRecords = manager.GetRecords();
        const auto* queuedRecord = findRecord(queuedRecords, taskId);
        manager.Cancel(blockerId);
        control->allowFinish.store(true);
        if (!Require(canceledQueued && queuedRecord &&
                         queuedRecord->state == ExportTaskState::Canceled &&
                         readTextFile(oldRecordFile) == oldRecordText &&
                         waitForFinished(manager, blockerId) && manager.RemoveFinished(blockerId),
                     "排队取消重新下载时改动了原转换记录"))
        {
            return false;
        }

        // 用新分组配置替换旧版导出，验证所有输出都写入暂存目录，且成功后清理旧文件。
        downloaderMode = 0;
        configuration.outputRoot = testRoot / "ignored-output";
        configuration.zoom = 16;
        ExportContentGroup group;
        group.id = "terrain";
        group.name = "外围影像";
        ExportComponent component;
        component.id = "image";
        component.kind = ExportComponentKind::MergedImage;
        component.imageFormat = "jpg";
        component.sources.push_back(
            {"test.satellite", "测试卫星", ExportSourceKind::Imagery, testRoot / "restart-cache"});
        group.components.push_back(component);
        configuration.groups.push_back(group);
        if (!Require(manager.Restart(taskId, configuration, error) &&
                         waitForFinished(manager, taskId),
                     "修改参数后重新下载未结束：" + error))
        {
            return false;
        }
        records = manager.GetRecords();
        const auto newImage = taskRoot / std::filesystem::u8path("外围影像/大图/测试卫星.jpg");
        if (!Require(records.size() == 1 && records.front().id == taskId &&
                         records.front().state == ExportTaskState::Succeeded &&
                         records.front().title == "北京地形与建筑" &&
                         records.front().createdAt == createdAt &&
                         records.front().outputPath == outputPath &&
                         records.front().configuration->zoom == 16 &&
                         records.front().configuration->radiusMeters == 2000. &&
                         std::filesystem::exists(newImage) && !std::filesystem::exists(imageRoot) &&
                         !std::filesystem::exists(configuration.outputRoot),
                     "重新下载未保留原任务身份和目录，或旧文件没有完整替换：" +
                         records.front().error) ||
            !postprocess_test::RequireJpegEncoding(newImage) ||
            !Require(!manager.Restart("missing", configuration, error), "不存在的任务不应重新下载"))
        {
            return false;
        }
        const HANDLE directoryHandle =
            CreateFileW(taskRoot.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (!Require(directoryHandle != INVALID_HANDLE_VALUE, "无法锁定测试输出目录"))
        {
            return false;
        }
        const bool lockedRestartFinished =
            manager.Restart(taskId, configuration, error) && waitForFinished(manager, taskId);
        CloseHandle(directoryHandle);
        if (!Require(lockedRestartFinished &&
                         manager.GetRecords().front().state == ExportTaskState::Failed &&
                         std::filesystem::exists(newImage),
                     "输出目录被占用时没有报告失败并保留旧结果"))
        {
            return false;
        }
        const HANDLE temporaryLock =
            CreateFileW(taskRoot.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (!Require(temporaryLock != INVALID_HANDLE_VALUE, "无法临时锁定测试输出目录"))
        {
            return false;
        }
        const bool publishing = manager.Restart(taskId, configuration, error) &&
            waitForCondition([&] { return manager.GetRecords().front().stage == "正在更新导出文件"; });
        if (publishing)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(75));
        }
        CloseHandle(temporaryLock);
        if (!Require(publishing && waitForFinished(manager, taskId) &&
                         manager.GetRecords().front().state == ExportTaskState::Succeeded,
                     "短暂的目录占用解除后，已生成的新结果没有写回原任务"))
        {
            return false;
        }
        for (const auto& entry : std::filesystem::directory_iterator(taskRoot.parent_path()))
        {
            if (!Require(entry.path().filename() == taskRoot.filename(),
                         "重新下载留下暂存目录或备份"))
            {
                return false;
            }
        }
    }
    ExportTaskManager restored({}, recordsPath);
    const auto records = restored.GetRecords();
    return Require(records.size() == 1 && records.front().id == taskId &&
                       records.front().title == "北京地形与建筑" &&
                       records.front().outputPath == outputPath &&
                       records.front().configuration->zoom == 16,
                   "重启程序后没有保留重命名和修改后的参数");
}

bool verifyTencentSources(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using namespace DownTool;
    using postprocess_test::Require;
    ExportSourceEntry road;
    road.id = "gis.road";
    road.kind = ExportSourceKind::Gis;
    road.gisCategory = AmapVectorRenderCategory::Road;
    ExportSourceEntry building = road;
    building.id = "gis.tencent.building";
    building.name = "腾讯建筑";
    building.gisCategory = AmapVectorRenderCategory::Building;
    AmapVectorDownloadOptions options;
    ConfigureGisVectorSources(options, {road, building});
    AmapVectorFeature tencent;
    tencent.geometryType = AmapVectorGeometryType::Polygon;
    tencent.layerName = "building";
    tencent.SetCoordinateSystem(VectorCoordinateSystem::Wgs84);
    tencent.SetDataSource(VectorDataSource::Tencent);
    tencent.SetSourceProperties({{"provider", "tencent"}});
    AmapVectorFeature amap;
    amap.layerName = "road";
    amap.SetSourceProperties({{"provider", 123}});
    auto wrongTencent = tencent;
    wrongTencent.layerName = "road";
    auto wrongAmap = amap;
    wrongAmap.layerName = "building";
    if (!Require(options.GetIncludeAmapSource() && options.GetIncludeTencentSource() &&
            options.GetFeatureFilter()(tencent) && options.GetFeatureFilter()(amap) &&
            !options.GetFeatureFilter()(wrongTencent) &&
            !options.GetFeatureFilter()(wrongAmap), "混合来源的分类筛选串入未选数据"))
    {
        return false;
    }
    const auto root = testRoot / "tencent-task";
    std::filesystem::create_directories(root);
    struct RestoreDirectory
    {
        ~RestoreDirectory() { std::filesystem::current_path(previous_); }
    protected:
        std::filesystem::path previous_ = std::filesystem::current_path();
    } restoreDirectory;
    std::filesystem::current_path(root);
    const AmapVectorTile tile{215849, 99348, 18};
    const std::string payload =
        "{\"ret\":0,\"features\":[[196619,[100,100,20,0,0,20,-20,0],12.5]]}";
    AmapVectorDecodedData decoded;
    std::string error;
    if (!Require(TencentVectorDecoder::DecodeEnvelope(payload, tile, decoded, error), error))
    {
        return false;
    }
    const auto& point = decoded.features[0].geometryParts[0][0];
    options.centerWgs84 = {point.longitude, point.latitude};
    options.radiusMeters = 50.;
    // 大图按输出瓦片的外接矩形取数，比 GeoJSON 等组件的取数范围大；两种范围的瓦片都放入缓存，
    // 保证测试不联网。
    auto coveredOptions = options;
    coveredOptions.zoom = 18;
    coveredOptions = AmapVectorPngDownloader::CoverOutputTiles(coveredOptions);
    for (const auto& seedOptions : {options, coveredOptions})
    {
        for (const auto& selected : TencentVectorDownloader::SelectTiles(seedOptions))
        {
            const auto path = options.GetTencentCachePath() / "v405-style100-compress1" /
                std::to_string(selected.zoom) / std::to_string(selected.x) /
                (std::to_string(selected.y) + ".json");
            std::filesystem::create_directories(path.parent_path());
            std::ofstream output(path, std::ios::binary);
            output << (selected.x == tile.x && selected.y == tile.y
                ? payload : "{\"ret\":0,\"features\":[]}");
        }
    }
    ExportConfiguration configuration;
    configuration.centerWgs84 = options.centerWgs84;
    configuration.radiusMeters = options.radiusMeters;
    configuration.zoom = 18;
    configuration.outputRoot = root / "output";
    ExportContentGroup group;
    group.id = "tencent";
    group.name = "腾讯";
    for (const auto kind : {ExportComponentKind::GeoJson, ExportComponentKind::Shapefile,
                           ExportComponentKind::MergedImage, ExportComponentKind::BuildingModel,
                           ExportComponentKind::CesiumBuildings})
    {
        ExportComponent component;
        component.id = std::to_string(static_cast<int>(kind));
        component.kind = kind;
        component.sources = {building};
        component.maxEdge = 256;
        component.textureSize = 256;
        component.SetCesiumLodLevels(2);
        group.components.push_back(component);
    }
    const auto walls = root / "walls";
    const auto roofs = root / "roofs";
    std::filesystem::create_directories(walls);
    std::filesystem::create_directories(roofs);
    cv::imwrite((walls / "wall.png").string(), cv::Mat(16, 16, CV_8UC3, cv::Scalar(60, 80, 100)));
    cv::imwrite((roofs / "roof.png").string(), cv::Mat(16, 16, CV_8UC3, cv::Scalar(100, 90, 80)));
    for (auto& component : group.components)
    {
        component.wallTexturePath = walls;
        component.roofTexturePath = roofs;
    }
    configuration.groups = {group};
    const auto recordsPath = root / "records.json";
    std::string id;
    {
        ExportTaskManager manager({}, recordsPath);
        id = manager.Enqueue(configuration);
        if (!Require(waitForFinished(manager, id), "腾讯组件导出未结束"))
        {
            return false;
        }
        const auto records = manager.GetRecords();
        const auto* record = findRecord(records, id);
        const auto output = ExportTaskOutputRoot(configuration, id) / std::filesystem::u8path("腾讯");
        const auto json = loadJsonFile(output / "GeoJSON" / std::filesystem::u8path("数据.geojson"));
        if (!Require(record && record->state == ExportTaskState::Succeeded,
                "腾讯组件导出失败：" + (record ? record->error : "无记录")) ||
            !Require(json["coordinateSystem"] == "WGS84" && json["features"].size() == 1 &&
                json["features"][0]["properties"]["provider"] == "tencent" &&
                json["features"][0]["properties"]["height_m"] == 12.5 &&
                std::filesystem::exists(output / "SHP" / "polygons.shp") &&
                std::filesystem::exists(output / std::filesystem::u8path("大图/腾讯建筑.png")) &&
                std::filesystem::exists(output / std::filesystem::u8path("建筑模型/buildings.fbx")) &&
                std::filesystem::exists(output / std::filesystem::u8path("3D Tiles 建筑/tileset.json")),
                "腾讯没有完成现有 GIS、图片及模型导出"))
        {
            return false;
        }
    }
    ExportTaskManager restored({}, recordsPath);
    const auto records = restored.GetRecords();
    const auto* record = findRecord(records, id);
    return Require(record && record->configuration &&
        record->configuration->groups[0].components[0].sources[0].id == "gis.tencent.building",
        "任务恢复后丢失腾讯来源");
}

bool verifyGisImageSpatialRange()
{
    using namespace DomDownToolPreview;
    using namespace DownTool;
    using postprocess_test::Require;
    ExportConfiguration configuration;
    configuration.rangeMode = ExportRangeMode::CustomPolygon;
    configuration.zoom = 12;
    configuration.polygonsWgs84 = {{{106.1, 40.39}, {107.37, 40.39}, {107.37, 39.85}, {106.1, 39.85}}};
    DownloadRegion exclude;
    exclude.SetRole(DownloadRegionRole::ExcludeGis);
    exclude.SetVertices({{106.5, 40.1}, {106.6, 40.1}, {106.6, 40.0}, {106.5, 40.0}});
    configuration.SetDownloadRegions({exclude});
    const GisSpatialRange range = ExportGisImageSpatialRange(configuration);
    const double tile = 360. / 4096.;
    if (!Require(range.GetIncludedPolygons().size() == 1 &&
                     range.GetExcludedPolygons().size() == 1,
                 "图片输出范围应只有一个外扩矩形，并保留 GIS 排除区"))
    {
        return false;
    }
    double west = 180.;
    double east = -180.;
    double south = 90.;
    double north = -90.;
    for (const LonLat& point : range.GetIncludedPolygons().front())
    {
        west = std::min(west, point.lon);
        east = std::max(east, point.lon);
        south = std::min(south, point.lat);
        north = std::max(north, point.lat);
    }
    // 外扩一个 12 级瓦片，覆盖卫星图那些与多边形相交的完整瓦片。
    return Require(std::abs(west - (106.1 - tile)) < 1e-9 && std::abs(east - (107.37 + tile)) < 1e-9 &&
                       std::abs(south - (39.85 - tile)) < 1e-9 &&
                       std::abs(north - (40.39 + tile)) < 1e-9,
                   "图片输出范围没有按一个瓦片外扩");
}

bool verifyAdministrativeLevelSources(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using namespace DownTool;
    using postprocess_test::Require;
    ExportSourceEntry amapAdmin;
    amapAdmin.id = "gis.admin";
    amapAdmin.name = "高德·行政地名";
    amapAdmin.kind = ExportSourceKind::Gis;
    amapAdmin.gisCategory = AmapVectorRenderCategory::Point;
    amapAdmin.SetAdministrativeLevels(AdministrativeLevels{AdministrativeLevel::County});
    ExportSourceEntry tencentAdmin = amapAdmin;
    tencentAdmin.id = "gis.tencent.admin";
    tencentAdmin.name = "腾讯·行政地名";
    tencentAdmin.SetAdministrativeLevels(std::nullopt);
    ExportSourceEntry amapPoint = amapAdmin;
    amapPoint.id = "gis.point";
    amapPoint.name = "高德·点";
    amapPoint.SetAdministrativeLevels(std::nullopt);
    const auto point = [](VectorDataSource source, uint32_t mainKey, uint32_t subKey,
                          const std::string& name)
    {
        AmapVectorFeature feature;
        feature.SetDataSource(source);
        feature.geometryType = AmapVectorGeometryType::Point;
        feature.layerName = "poi";
        feature.mainKey = mainKey;
        feature.subKey = subKey;
        feature.names = {{name, "zh"}};
        return feature;
    };
    const auto amapCounty = point(VectorDataSource::Amap, 10002, 8, "易县");
    const auto amapTown = point(VectorDataSource::Amap, 10002, 9, "南口镇");
    const auto amapShop = point(VectorDataSource::Amap, 12024, 554, "便民超市");
    const auto tencentTown = point(VectorDataSource::Tencent, 65544, 0, "王安镇");
    const auto tencentCounty = point(VectorDataSource::Tencent, 65542, 0, "涞水县");

    // 只添加“行政地名”：普通 POI 不导出；腾讯未手动选择，按 18 级默认取乡镇和村。
    AmapVectorDownloadOptions adminOnly;
    adminOnly.zoom = 18;
    ConfigureGisVectorSources(adminOnly, {amapAdmin, tencentAdmin});
    const auto& onlyFilter = adminOnly.GetFeatureFilter();
    const auto& configured = adminOnly.GetAdministrativeLabelLevels();
    if (!Require(onlyFilter(amapCounty) && !onlyFilter(amapTown) && !onlyFilter(amapShop) &&
                     onlyFilter(tencentTown) && !onlyFilter(tencentCounty),
                 "行政地名图源单独使用时应只保留选中等级的行政地名") ||
        !Require(configured.at(VectorDataSource::Amap) ==
                         AdministrativeLevels{AdministrativeLevel::County} &&
                     configured.at(VectorDataSource::Tencent) ==
                         DefaultAdministrativeLevelsForZoom(18),
                 "行政地名等级没有传给下载器"))
    {
        return false;
    }
    // 同时添加“点”：普通 POI 照常导出，行政地名仍按等级筛选。
    AmapVectorDownloadOptions withPoints;
    withPoints.zoom = 18;
    ConfigureGisVectorSources(withPoints, {amapAdmin, amapPoint});
    if (!Require(withPoints.GetFeatureFilter()(amapShop) &&
                     withPoints.GetFeatureFilter()(amapCounty) &&
                     !withPoints.GetFeatureFilter()(amapTown),
                 "同时选择“点”时普通 POI 不应被行政地名图源过滤"))
    {
        return false;
    }

    const auto root = testRoot / "administrative-levels";
    std::filesystem::create_directories(root);
    struct RestoreDirectory
    {
        ~RestoreDirectory() { std::filesystem::current_path(previous_); }
    protected:
        std::filesystem::path previous_ = std::filesystem::current_path();
    } restoreDirectory;
    std::filesystem::current_path(root);
    // 18 级缓存瓦片：区县、乡镇和普通餐馆。区县应改由 12 级补充数据提供，避免重复。
    const AmapVectorTile tile{215849, 99348, 18};
    const std::string payload =
        "{\"ret\":0,\"features\":[[65542,[100,100],\"易县\"],"
        "[65544,[110,100],\"王安镇\"],[65601,[120,100],\"某某饭店\"]]}";
    AmapVectorDecodedData decoded;
    std::string error;
    if (!Require(TencentVectorDecoder::DecodeEnvelope(payload, tile, decoded, error) &&
                     decoded.features.size() == 3,
                 "腾讯行政地名样例解码失败：" + error))
    {
        return false;
    }
    const auto& anchor = decoded.features[0].geometryParts[0][0];
    AmapVectorDownloadOptions tileOptions;
    tileOptions.centerWgs84 = {anchor.longitude, anchor.latitude};
    tileOptions.radiusMeters = 50.;
    const auto seedTiles = [&tileOptions](uint32_t dataZoom, const AmapVectorTile& target,
                                          const std::string& targetPayload)
    {
        auto zoomOptions = tileOptions;
        zoomOptions.SetTencentDataZoom(dataZoom);
        for (const auto& selected : TencentVectorDownloader::SelectTiles(zoomOptions))
        {
            const auto path = tileOptions.GetTencentCachePath() / "v405-style100-compress1" /
                std::to_string(selected.zoom) / std::to_string(selected.x) /
                (std::to_string(selected.y) + ".json");
            std::filesystem::create_directories(path.parent_path());
            std::ofstream output(path, std::ios::binary);
            output << (selected.x == target.x && selected.y == target.y
                ? targetPayload : "{\"ret\":0,\"features\":[]}");
        }
    };
    seedTiles(18, tile, payload);
    // 12 级补充数据：同一位置的区县名称，局部坐标由同一 GCJ-02 位置换算。
    constexpr uint32_t supplementZoom = 12;
    if (!Require(ResolveAdministrativeLabelDataZoom(VectorDataSource::Tencent,
                                                    AdministrativeLevel::County, 18) ==
                     supplementZoom,
                 "腾讯 18 级导出的区县补充层级不是 12"))
    {
        return false;
    }
    const auto gcj = GCJ02GoogleDownBase::WGS84ToGCJ02({anchor.longitude, anchor.latitude});
    const double scale = std::ldexp(1., static_cast<int>(supplementZoom));
    const double worldX = (gcj.lon + 180.) / 360. * scale;
    const double latitude = gcj.lat * std::numbers::pi / 180.;
    const double worldY =
        (1. - std::asinh(std::tan(latitude)) / std::numbers::pi) / 2. * scale;
    const AmapVectorTile supplementTile{static_cast<uint32_t>(worldX),
                                        static_cast<uint32_t>(worldY), supplementZoom};
    const std::string supplementPayload = fmt::format(
        "{{\"ret\":0,\"features\":[[65542,[{:.6f},{:.6f}],\"易县\"]]}}",
        (worldX - std::floor(worldX)) * 256., (worldY - std::floor(worldY)) * 256.);
    seedTiles(supplementZoom, supplementTile, supplementPayload);

    ExportConfiguration configuration;
    configuration.centerWgs84 = tileOptions.centerWgs84;
    configuration.radiusMeters = tileOptions.radiusMeters;
    configuration.zoom = 18;
    configuration.outputRoot = root / "output";
    ExportSourceEntry tencentCountyOnly = tencentAdmin;
    tencentCountyOnly.SetAdministrativeLevels(AdministrativeLevels{AdministrativeLevel::County});
    tencentCountyOnly.SetAdministrativeLabelScale(4.);
    const auto scales = AdministrativeLabelScales({amapPoint, tencentCountyOnly});
    if (!Require(scales.size() == 1 && scales.at(VectorDataSource::Tencent) == 4.,
                 "行政地名字号倍数没有按图源传给渲染"))
    {
        return false;
    }
    ExportContentGroup group;
    group.id = "admin";
    group.name = "行政";
    ExportComponent component;
    component.id = "geojson";
    component.kind = ExportComponentKind::GeoJson;
    component.sources = {tencentCountyOnly};
    component.fitAdministrativeLabelsToImage = true;
    component.gisLineScale = 2.5;
    group.components = {component};
    configuration.groups = {group};
    const auto recordsPath = root / "records.json";
    std::string id;
    {
        ExportTaskManager manager({}, recordsPath);
        id = manager.Enqueue(configuration);
        if (!Require(waitForFinished(manager, id), "行政地名导出未结束"))
        {
            return false;
        }
        const auto records = manager.GetRecords();
        const auto* record = findRecord(records, id);
        const auto output = ExportTaskOutputRoot(configuration, id) / std::filesystem::u8path("行政");
        const auto json = loadJsonFile(output / "GeoJSON" / std::filesystem::u8path("数据.geojson"));
        std::vector<std::string> names;
        for (const auto& feature : json["features"])
        {
            names.push_back(feature["properties"]["names"][0]["text"].get<std::string>());
        }
        if (!Require(record && record->state == ExportTaskState::Succeeded,
                     "行政地名导出失败：" + (record ? record->error : "无记录")) ||
            !Require(names == std::vector<std::string>{"易县"},
                     "GeoJSON 应只含补充层级提供的一个区县名称，不含乡镇和餐馆"))
        {
            return false;
        }
    }
    ExportTaskManager restored({}, recordsPath);
    const auto records = restored.GetRecords();
    const auto* record = findRecord(records, id);
    return Require(record && record->configuration &&
                       record->configuration->groups[0].components[0].sources[0]
                               .GetAdministrativeLevels() ==
                           AdministrativeLevels{AdministrativeLevel::County} &&
                       record->configuration->groups[0].components[0].sources[0]
                               .GetAdministrativeLabelScale() == 4. &&
                       record->configuration->groups[0].components[0]
                           .fitAdministrativeLabelsToImage &&
                       record->configuration->groups[0].components[0].gisLineScale == 2.5,
                   "任务恢复后丢失手动选择的行政地名等级或字号倍数");
}

bool verifyBaiduSources(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using namespace DownTool;
    using postprocess_test::Require;
    ExportSourceEntry road;
    road.id = "gis.baidu.road";
    road.name = "百度道路";
    road.kind = ExportSourceKind::Gis;
    road.gisCategory = AmapVectorRenderCategory::Road;
    ExportSourceEntry tencent = road;
    tencent.id = "gis.tencent.building";
    tencent.gisCategory = AmapVectorRenderCategory::Building;
    AmapVectorDownloadOptions options;
    ConfigureGisVectorSources(options, {road, tencent});
    AmapVectorFeature feature;
    feature.SetDataSource(VectorDataSource::Baidu);
    feature.SetCoordinateSystem(VectorCoordinateSystem::Wgs84);
    feature.layerName = "road";
    auto wrong = feature;
    wrong.layerName = "building";
    auto otherSource = feature;
    otherSource.SetDataSource(VectorDataSource::Tencent);
    if (!Require(!options.GetIncludeAmapSource() && options.GetIncludeBaiduSource() &&
            options.GetIncludeTencentSource() && options.GetFeatureFilter()(feature) &&
            !options.GetFeatureFilter()(wrong) && !options.GetFeatureFilter()(otherSource),
            "百度 WGS84 数据绕过来源分类筛选"))
    {
        return false;
    }
    const auto root = testRoot / "baidu-task";
    std::filesystem::create_directories(root);
    struct RestoreDirectory
    {
        ~RestoreDirectory() { std::filesystem::current_path(previous_); }
      protected:
        std::filesystem::path previous_ = std::filesystem::current_path();
    } restoreDirectory;
    std::filesystem::current_path(root);
    const BaiduVectorTile tile(25313, 9417, 19);
    ConfigureGisVectorSources(options, {road});
    options.centerWgs84 = BaiduVectorTileGrid::LocalToWgs84(tile, 50, 50);
    options.radiusMeters = 150.;
    baidu_vector_test::SeedCache(options, tile);
    // 大图按输出瓦片的外接矩形取数，同样放入缓存，保证测试不联网。
    auto coveredOptions = options;
    coveredOptions.zoom = 19;
    baidu_vector_test::SeedCache(AmapVectorPngDownloader::CoverOutputTiles(coveredOptions), tile);
    ExportConfiguration configuration;
    configuration.centerWgs84 = options.centerWgs84;
    configuration.radiusMeters = options.radiusMeters;
    configuration.zoom = 19;
    configuration.outputRoot = root / "output";
    ExportContentGroup group;
    group.id = "baidu";
    group.name = "百度";
    for (const auto kind : {ExportComponentKind::GeoJson, ExportComponentKind::Shapefile,
        ExportComponentKind::MergedImage})
    {
        ExportComponent component;
        component.id = std::to_string(static_cast<int>(kind));
        component.kind = kind;
        component.sources = {road};
        component.maxEdge = 256;
        group.components.push_back(component);
    }
    configuration.groups = {group};
    const auto recordsPath = root / "records.json";
    std::string id;
    {
        ExportTaskManager manager({}, recordsPath);
        id = manager.Enqueue(configuration);
        if (!Require(waitForFinished(manager, id), "百度组件导出未结束"))
        {
            return false;
        }
        const auto records = manager.GetRecords();
        const auto* record = findRecord(records, id);
        if (!Require(record && record->state == ExportTaskState::Succeeded,
            "百度组件导出失败：" + (record ? record->error : "无记录")))
        {
            return false;
        }
        const auto output = ExportTaskOutputRoot(configuration, id) / std::filesystem::u8path("百度");
        const auto json = loadJsonFile(output / "GeoJSON" / std::filesystem::u8path("数据.geojson"));
        if (!Require(json["coordinateSystem"] == "WGS84" && json["features"].size() == 1 &&
            json["features"][0]["properties"]["provider"] == "baidu" &&
            json["features"][0]["properties"]["classificationSource"] == "verified-road-surface" &&
            json["features"][0]["geometry"]["coordinates"].size() == 2 &&
            std::filesystem::exists(output / "SHP" / "polygons.shp") &&
            std::filesystem::exists(output / std::filesystem::u8path("大图/百度道路.png")),
            "百度 GeoJSON、SHP 或图片导出不完整"))
        {
            return false;
        }
    }
    ExportTaskManager restored({}, recordsPath);
    const auto records = restored.GetRecords();
    const auto* record = findRecord(records, id);
    if (!Require(record && record->configuration &&
        record->configuration->groups[0].components[0].sources[0].id == "gis.baidu.road",
        "任务恢复后丢失百度来源"))
    {
        return false;
    }
    for (const auto kind : {ExportComponentKind::BuildingModel, ExportComponentKind::CesiumBuildings})
    {
        configuration.groups[0].components[0].kind = kind;
        if (!Require(GroupedExportError(configuration).find("百度建筑高度") != std::string::npos,
            "百度原始高度单位未确认时未拒绝模型导出"))
        {
            return false;
        }
    }
    return true;
}

bool verifyImportedShapefileTask(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using postprocess_test::Require;
    const auto root = testRoot / "imported-shapefile-task";
    const auto path = root / std::filesystem::u8path("用户输入/建筑.shp");
    if (!Require(shapefile_test::WriteFixture(path), "本地 SHP 任务 fixture 创建失败"))
    {
        return false;
    }
    ExportConfiguration configuration;
    configuration.centerWgs84 = {116.421, 39.891};
    configuration.radiusMeters = 300.;
    configuration.zoom = 16;
    configuration.outputRoot = root / "output";
    ExportSourceEntry source;
    source.id = "shp.1";
    source.name = "本地建筑";
    source.kind = ExportSourceKind::Gis;
    source.gisCategory = DownTool::AmapVectorRenderCategory::Building;
    DownTool::ShapefileImportOptions imported;
    imported.SetPath(path);
    imported.SetHeightField("height_m");
    source.SetShapefile(imported);
    ExportComponent shapefile;
    shapefile.id = "shp";
    shapefile.kind = ExportComponentKind::Shapefile;
    shapefile.sources = {source};
    ExportComponent geojson = shapefile;
    geojson.id = "json";
    geojson.kind = ExportComponentKind::GeoJson;
    ExportComponent image = shapefile;
    image.id = "image";
    image.kind = ExportComponentKind::MergedImage;
    image.maxEdge = 256;
    ExportComponent xyz = image;
    xyz.id = "xyz";
    xyz.kind = ExportComponentKind::StandardXyz;
    ExportComponent dom = image;
    dom.id = "dom";
    dom.kind = ExportComponentKind::DomGeoTiff;
    ExportComponent base = image;
    base.id = "base";
    base.kind = ExportComponentKind::BasePlate;
    base.shape = DownTool::FbxPlanetShape::Plane;
    base.textureSize = 256;
    base.meshSubdivision = 2;
    const auto walls = root / "walls";
    const auto roofs = root / "roofs";
    std::filesystem::create_directories(walls);
    std::filesystem::create_directories(roofs);
    if (!Require(cv::imwrite((walls / "wall.png").string(),
                             cv::Mat(32, 32, CV_8UC3, cv::Scalar(80, 120, 160))) &&
                     cv::imwrite((roofs / "roof.png").string(),
                                 cv::Mat(32, 32, CV_8UC3, cv::Scalar(130, 150, 100))),
                 "创建本地建筑组件贴图失败"))
    {
        return false;
    }
    ExportComponent buildings = base;
    buildings.id = "buildings";
    buildings.kind = ExportComponentKind::BuildingModel;
    buildings.wallTexturePath = walls;
    buildings.roofTexturePath = roofs;
    ExportComponent cesium = buildings;
    cesium.id = "cesium";
    cesium.kind = ExportComponentKind::CesiumBuildings;
    cesium.SetCesiumLodLevels(2);
    buildings.SetBuildingWhiteModel(true);
    buildings.roofTextureMode = DownTool::AmapBuildingFbxRoofTextureMode::Satellite;
    buildings.wallTexturePath = root / "missing-wall";
    buildings.roofTexturePath = root / "missing-roof";
    ExportContentGroup group;
    group.id = "local";
    group.name = "本地";
    group.components = {shapefile, geojson, image, xyz, dom, base, buildings, cesium};
    configuration.groups = {group};
    std::string taskId;
    const auto recordsPath = root / "records.json";
    {
        ExportTaskManager manager({}, recordsPath);
        taskId = manager.Enqueue(configuration);
        if (!Require(waitForFinished(manager, taskId, std::chrono::seconds(30)),
                     "本地 SHP 完整组件任务没有结束"))
        {
            return false;
        }
        const auto records = manager.GetRecords();
        const auto* record = findRecord(records, taskId);
        const auto output = ExportTaskOutputRoot(configuration, taskId);
        const auto json = loadJsonFile(output / std::filesystem::u8path("本地/GeoJSON/数据.geojson"));
        if (!Require(record && record->state == ExportTaskState::Succeeded &&
                         json["features"].size() == 1 &&
                         json["coordinateSystem"] == "WGS84" &&
                         json["features"][0]["properties"]["owner"] == "业主甲" &&
                         std::filesystem::exists(output /
                             std::filesystem::u8path("本地/SHP/polygons.shp")) &&
                         std::filesystem::exists(output /
                             std::filesystem::u8path("本地/大图/本地建筑.png")) &&
                         std::filesystem::exists(output /
                             std::filesystem::u8path("本地/XYZ/本地建筑/meta.json")) &&
                         std::filesystem::exists(output /
                             std::filesystem::u8path("本地/DOM GeoTIFF/本地建筑.tif")) &&
                         std::filesystem::exists(output /
                             std::filesystem::u8path("本地/底板模型/本地建筑/FBX/plane.fbx")) &&
                         std::filesystem::exists(output /
                             std::filesystem::u8path("本地/建筑模型/buildings.fbx")) &&
                         std::filesystem::exists(output /
                             std::filesystem::u8path("本地/3D Tiles 建筑/tileset.json")),
                     "导入 SHP 没有完成现有导出流程：" + (record ? record->error : "任务缺失")))
        {
            return false;
        }
    }
    ExportTaskManager restored({}, recordsPath);
    const auto records = restored.GetRecords();
    const auto* record = findRecord(records, taskId);
    return Require(record && record->configuration &&
                       record->configuration->groups[0].components.at(6).GetBuildingWhiteModel() &&
                       record->configuration->groups[0].components[0].sources[0]
                               .GetShapefile().GetPath() == path &&
                       record->configuration->groups[0].components[0].sources[0]
                               .GetShapefile().GetHeightField() == "height_m",
                   "重启程序后丢失本地 SHP 路径或高度映射");
}

bool verifyShapefileTask(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using postprocess_test::Require;
    const auto root = testRoot / "shapefile-task";
    std::filesystem::create_directories(root);
    // 进程末尾隔离默认 PBF 缓存，整个组件执行验证不访问网络。
    std::filesystem::current_path(root);
    domdown::amap::Result packet;
    packet.set_status(true);
    packet.set_version("shapefile-task-test");
    auto* tile = packet.add_tiles();
    tile->set_z(14);
    tile->set_x(13473);
    tile->set_y(4553);
    domdown::amap::BuildingLayer buildings;
    auto* style = buildings.add_buildings();
    style->set_main_key(55001);
    style->set_resolution(12);
    auto* item = style->add_items();
    item->set_min_zoom(15);
    item->set_max_zoom(30);
    auto* building = item->add_features();
    building->set_uid(123456);
    building->set_height(18);
    building->add_names()->set_name("测试建筑");
    for (const auto coordinate : {800, 800, 400, 0, 0, 400, -400, 0, 0, -400})
    {
        building->add_polygon(coordinate);
    }
    auto* layer = tile->add_layers();
    layer->set_z(14);
    layer->set_x(13473);
    layer->set_y(4553);
    layer->set_type(3);
    layer->set_data(buildings.SerializeAsString());
    const auto protobuf = packet.SerializeAsString();
    std::string compressed(compressBound(static_cast<uLong>(protobuf.size())) + 32, '\0');
    z_stream stream{};
    if (!Require(deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8,
                              Z_DEFAULT_STRATEGY) == Z_OK,
                 "无法初始化测试 PBF 压缩"))
    {
        return false;
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(protobuf.data()));
    stream.avail_in = static_cast<uInt>(protobuf.size());
    stream.next_out = reinterpret_cast<Bytef*>(compressed.data());
    stream.avail_out = static_cast<uInt>(compressed.size());
    const int compressedResult = deflate(&stream, Z_FINISH);
    compressed.resize(stream.total_out);
    deflateEnd(&stream);
    if (!Require(compressedResult == Z_STREAM_END, "无法构造测试 PBF"))
    {
        return false;
    }
    std::string envelope;
    for (const int shift : {24, 16, 8, 0})
    {
        envelope.push_back(static_cast<char>((compressed.size() >> shift) & 0xff));
    }
    envelope += compressed;
    const auto cache = DownTool::AmapVectorDownloadOptions{}.rawTileCachePath /
                       std::filesystem::u8path("基础图层/14/13473/4553.pbf");
    std::filesystem::create_directories(cache.parent_path());
    {
        std::ofstream output(cache, std::ios::binary);
        output << envelope;
    }
    ExportConfiguration configuration;
    configuration.centerWgs84 = {116.05, 39.976};
    configuration.radiusMeters = 25.;
    configuration.zoom = 16;
    configuration.outputRoot = root / "outputs";
    ExportComponent shapefile;
    shapefile.id = "shp";
    shapefile.kind = ExportComponentKind::Shapefile;
    ExportSourceEntry source;
    source.id = "gis.building";
    source.name = "建筑";
    source.kind = ExportSourceKind::Gis;
    source.gisCategory = DownTool::AmapVectorRenderCategory::Building;
    shapefile.sources = {source};
    ExportComponent geojson = shapefile;
    geojson.id = "json";
    geojson.kind = ExportComponentKind::GeoJson;
    ExportContentGroup group;
    group.id = "vector";
    group.name = "矢量";
    ExportComponent secondShapefile = shapefile;
    secondShapefile.id = "shp-second";
    group.components = {shapefile, geojson, secondShapefile};
    configuration.groups = {group};
    if (!Require(GroupedExportError(configuration).empty(), "SHP 组件校验失败"))
    {
        return false;
    }
    configuration.groups[0].components[0].sources[0].kind = ExportSourceKind::Imagery;
    if (!Require(!GroupedExportError(configuration).empty(), "SHP 错误接受了影像图源"))
    {
        return false;
    }
    configuration.groups = {group};
    configuration.groups[0].components[0].includeBaseLayers = false;
    if (!Require(!GroupedExportError(configuration).empty(), "SHP 接受了全部关闭的图层"))
    {
        return false;
    }
    configuration.groups = {group};
    const auto recordsPath = root / "records.json";
    std::string taskId;
    {
        ExportTaskManager manager({}, recordsPath);
        taskId = manager.Enqueue(configuration);
        if (!Require(waitForFinished(manager, taskId), "SHP 缓存导出任务没有结束"))
        {
            return false;
        }
        const auto records = manager.GetRecords();
        const auto* record = findRecord(records, taskId);
        const auto taskOutput = ExportTaskOutputRoot(configuration, taskId);
        const auto shpRoot = taskOutput / std::filesystem::u8path("矢量/SHP");
        const auto shpManifest = loadJsonFile(shpRoot / "manifest.json");
        const auto geoJson =
            loadJsonFile(taskOutput / std::filesystem::u8path("矢量/GeoJSON/数据.geojson"));
        if (!Require(record && record->state == ExportTaskState::Succeeded &&
                         record->detail.find("SHP") != std::string::npos &&
                         std::filesystem::exists(shpRoot / "polygons.shp") &&
                         !std::filesystem::exists(shpRoot / "polygons.attributes.json") &&
                         std::filesystem::exists(
                             taskOutput / std::filesystem::u8path("矢量/SHP (2)/polygons.shp")) &&
                         shpManifest["layers"][0]["featureCount"] == 1 &&
                         geoJson["features"].size() == 1 &&
                         geoJson["features"][0]["properties"]["height"] == 18,
                     "SHP/GeoJSON 组件执行、分类过滤或输出目录错误"))
        {
            return false;
        }
        DownTool::DownloadRegion excluded;
        excluded.SetId("exclude");
        excluded.SetName("排除");
        excluded.SetRole(DownTool::DownloadRegionRole::ExcludeGis);
        excluded.SetVertices({{115., 39.}, {117., 39.}, {117., 41.}, {115., 41.}});
        configuration.SetDownloadRegions({excluded});
        const auto excludedId = manager.Enqueue(configuration);
        if (!Require(waitForFinished(manager, excludedId), "带排除区的 SHP 任务没有结束"))
        {
            return false;
        }
        const auto excludedManifest =
            loadJsonFile(ExportTaskOutputRoot(configuration, excludedId) /
                         std::filesystem::u8path("矢量/SHP/manifest.json"));
        if (!Require(excludedManifest.is_object() && excludedManifest["layers"].empty(),
                     "GIS 排除区没有作用于 SHP"))
        {
            return false;
        }
    }
    ExportTaskManager restored({}, recordsPath);
    const auto records = restored.GetRecords();
    const auto* record = findRecord(records, taskId);
    return Require(record && record->configuration &&
                       record->configuration->groups[0].components[0].kind ==
                           ExportComponentKind::Shapefile &&
                       record->configuration->groups[0].components[0].sources[0].gisCategory ==
                           DownTool::AmapVectorRenderCategory::Building,
                   "重启后丢失了 SHP 组件或图源配置");
}

bool verifyDownloadRetryFailure(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    const std::filesystem::path root = testRoot / "download-retry-failure";
    if (!postprocess_test::ResetDirectory(root))
    {
        return false;
    }
    const std::filesystem::path responsePath = root / "empty.bin";
    std::ofstream(responsePath, std::ios::binary).close();
    const auto requestCount = std::make_shared<std::atomic_uint32_t>(0);
    ExportTaskManager manager(
        {}, root / "records.json", [responsePath, requestCount](std::string_view) {
            return std::make_unique<RetryExhaustedDownloader>(responsePath, requestCount);
        });
    ExportConfiguration configuration = makeCancelableConfiguration(root / "output");
    configuration.zoom = 2;
    const std::string taskId = manager.Enqueue(configuration);
    if (!postprocess_test::Require(waitForFinished(manager, taskId, std::chrono::seconds(15)),
                                   "失败瓦片重试耗尽后导出任务没有结束"))
    {
        return false;
    }
    const auto records = manager.GetRecords();
    const auto* record = findRecord(records, taskId);
    if (!postprocess_test::Require(
            requestCount->load() == 4 && record && record->state == ExportTaskState::Failed &&
                record->error.find("已重试 3 轮") != std::string::npos &&
                record->error.find("仍有 1 个瓦片不可用") != std::string::npos &&
                record->error.find("z2 (1, 0)") != std::string::npos,
            "导出任务没有上报实际下载失败数量和瓦片坐标"))
    {
        return false;
    }
    const std::filesystem::path conversionRecord =
        ExportTaskOutputRoot(configuration, taskId) /
        std::filesystem::u8path("转换记录-" + taskId + ".txt");
    return postprocess_test::Require(
        postprocess_test::ContainsText(conversionRecord, record->error),
        "最终下载失败原因没有写入转换记录");
}

bool verifyTaskRecovery(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using postprocess_test::Require;
    const auto root = testRoot / "recovery";
    const auto index = root / std::filesystem::u8path("导出任务.json");
    const auto original = root / "original";
    const auto moved = root / std::filesystem::u8path("迁移后");
    const auto folder = moved / std::filesystem::u8path("导出任务");
    std::string taskId;
    std::string message;
    {
        ExportTaskManager manager({}, index);
        ExportConfiguration configuration;
        configuration.outputRoot = original;
        configuration.radiusMeters = 1234.;
        taskId = manager.Enqueue(configuration);
        if (!Require(waitForFinished(manager, taskId) && manager.Rename(taskId, "自定义名称", message),
                     "未能准备有独立记录的任务"))
        {
            return false;
        }
    }
    std::filesystem::rename(original, moved);
    const auto legacy = [&](const std::string& id, const std::string& storedId,
                            const std::string& state) {
        const auto directory = folder / id;
        std::filesystem::create_directories(directory);
        std::ofstream(directory / std::filesystem::u8path("转换记录-" + id + ".txt"),
                      std::ios::binary)
            << "DomDownTool 导出转换记录\r\n任务 ID: " << storedId << "\r\n状态: " << state
            << "\r\n记录更新时间: 2026-09-23 16:42:10\r\n层级: 15\r\n导出类型: 底板 FBX\r\n"
               "结果: 测试结果\r\n";
    };
    legacy("1790152928883-0", "1790152928883-0", "已完成");
    legacy("canceled", "canceled", "已取消");
    legacy("running", "running", "导出中");
    legacy("failed", "failed", "失败");
    legacy("queued", "queued", "排队中");
    legacy("wrong-id", "other-task", "已完成");
    legacy("task.rebuild-123", "task.rebuild-123", "已完成");
    std::ofstream(folder / "1790152928883-0" / std::filesystem::u8path("任务记录.json")) << "{";
    const std::string damaged = "{\"tasks\":[";
    std::ofstream(index, std::ios::binary) << damaged;
    {
        ExportTaskManager manager({}, index);
        if (!Require(manager.GetRecords().empty() &&
                         !manager.ScanExistingTasks(root / "missing", message),
                     "损坏索引或不存在的扫描目录处理错误"))
        {
            return false;
        }
    }
    if (!Require(readTextFile(index) == damaged, "退出程序覆盖了损坏索引"))
    {
        return false;
    }
    {
        ExportTaskManager manager({}, index);
        if (!Require(manager.ScanExistingTasks(moved, message) &&
                         message.find("找回 6 个任务") != std::string::npos &&
                         message.find("跳过 2 个目录") != std::string::npos,
                     "扫描输出根目录未正确找回任务：" + message))
        {
            return false;
        }
        const auto records = manager.GetRecords();
        const auto* snapshot = findRecord(records, taskId);
        const auto* completed = findRecord(records, "1790152928883-0");
        const auto* failed = findRecord(records, "failed");
        const auto* canceled = findRecord(records, "canceled");
        const auto* running = findRecord(records, "running");
        const auto* queued = findRecord(records, "queued");
        if (!Require(snapshot && snapshot->title == "自定义名称" && snapshot->configuration &&
                         snapshot->configuration->radiusMeters == 1234. &&
                         snapshot->configuration->outputRoot == moved &&
                         std::filesystem::u8path(snapshot->outputPath) == folder / taskId,
                     "未从迁移后的任务目录还原名称、导出参数或实际路径") ||
            !Require(completed && completed->progress == 1. &&
                         completed->state == ExportTaskState::Succeeded &&
                         completed->detail == "底板 FBX" && !completed->createdAt.empty() &&
                         completed->finishedAt == "2026-09-23 16:42:10" &&
                         canceled && canceled->state == ExportTaskState::Canceled &&
                         failed && failed->error == "测试结果" &&
                         running && running->state == ExportTaskState::Failed &&
                         running->stage == "已中断" && queued && queued->stage == "已中断",
                     "旧转换记录的状态、时间或导出类型不正确") ||
            !Require(manager.ScanExistingTasks(folder, message) &&
                         message.find("找回 0 个任务，6 个已在列表中") != std::string::npos &&
                         manager.GetRecords().size() == 6,
                     "重复扫描改变了已找回的记录"))
        {
            return false;
        }
    }
    bool hasOriginal = false;
    for (const auto& entry : std::filesystem::directory_iterator(root))
    {
        if (entry.path().filename().wstring().starts_with(L"导出任务.json.corrupt-"))
        {
            hasOriginal = readTextFile(entry.path()) == damaged;
        }
    }
    ExportTaskManager restarted({}, index);
    return Require(hasOriginal && restarted.GetRecords().size() == 6,
                   "重建索引后重启未保留全部任务或未备份损坏原件");
}

bool verifySnapshotDurability(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using postprocess_test::Require;
    const auto root = testRoot / "snapshot-durability";
    const auto index = root / "index.json";
    const auto configuration = makeCancelableConfiguration(root / "output");
    const auto control = std::make_shared<BlockingDownloaderControl>();
    std::filesystem::path primary;
    std::filesystem::path backup;
    std::string error;
    {
        ExportTaskManager manager({}, index, [&](std::string_view)
                                  { return std::make_unique<BlockingDownloader>(control); });
        const std::string id = manager.Enqueue(configuration);
        primary = ExportTaskOutputRoot(configuration, id) / std::filesystem::u8path("任务记录.json");
        backup = primary;
        backup += ".bak";
        if (!waitForCondition([&] { return control->started.load(); }))
        {
            control->allowFinish = true;
            return Require(false, "模拟下载没有开始");
        }
        const auto before = readTextFile(primary);
        const auto stamp = std::filesystem::last_write_time(primary) - std::chrono::hours(1);
        std::filesystem::last_write_time(primary, stamp);
        // 跨过旧版的 500 ms 持久化间隔，确保能发现按进度重写同内容的回归。
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        control->reportProgress = true;
        const bool delivered = waitForCondition([&] { return control->progressDelivered.load(); });
        const auto records = manager.GetRecords();
        const bool notified = !records.empty() && records.front().completed == 3;
        const bool unchanged = readTextFile(primary) == before &&
                               std::filesystem::last_write_time(primary) == stamp;
        control->allowFinish = true;
        if (!Require(notified && delivered && unchanged, "实时进度未更新或重写了任务记录") ||
            !Require(waitForFinished(manager, id) && manager.Rename(id, "掉盘恢复测试", error),
                     "未能保存测试任务"))
        {
            return false;
        }
    }
    const auto saved = loadJsonFile(primary);
    if (!Require(saved.contains("configuration") && loadJsonFile(backup) == saved,
                 "关键状态未留下完整的任务副本"))
    {
        return false;
    }
    for (int damage = 0; damage < 4; ++damage)
    {
        if (damage == 0)
        {
            std::ofstream(primary, std::ios::binary) << "{\"id\":";
        }
        else if (damage == 1)
        {
            std::filesystem::remove(primary);
        }
        else
        {
            Json summary = saved;
            if (damage == 2)
            {
                summary.erase("configuration");
            }
            else
            {
                summary["configuration"] = "damaged";
            }
            std::ofstream(primary, std::ios::binary) << summary.dump();
        }
        ExportTaskManager reopened({}, index);
        const auto records = reopened.GetRecords();
        if (!Require(records.size() == 1 && records.front().title == "掉盘恢复测试" &&
                         records.front().configuration && loadJsonFile(primary) == saved &&
                         loadJsonFile(backup) == saved, "启动时未能从完整副本恢复参数和名称"))
        {
            return false;
        }
    }
    std::filesystem::remove(index);
    std::filesystem::remove(primary);
    ExportTaskManager rescan({}, index);
    if (!Require(rescan.ScanExistingTasks(configuration.outputRoot, error) &&
                     loadJsonFile(primary) == saved, "索引和主记录同时丢失后未能扫描副本恢复"))
    {
        return false;
    }
    std::ofstream(primary, std::ios::binary) << "{";
    return Require(rescan.ScanExistingTasks(configuration.outputRoot, error) &&
                       rescan.GetRecords().size() == 1 && loadJsonFile(primary) == saved,
                   "已登记任务在运行中损坏后未能原地扫描修复");
}

bool verifyPathOnlyIndex(const std::filesystem::path& testRoot)
{
    using namespace DomDownToolPreview;
    using postprocess_test::Require;
    const auto root = testRoot / "path-index";
    const auto index = root / std::filesystem::u8path("导出任务.json");
    const auto output = root / std::filesystem::u8path("输出/导出任务");
    const auto first = output / "one";
    const auto second = output / "two";
    const auto name = std::filesystem::u8path("任务记录.json");
    std::filesystem::create_directories(first);
    std::filesystem::create_directories(second / name);
    auto legacyTask = [](const std::filesystem::path& path, std::string title) {
        return Json{{"id", path.filename().string()}, {"title", std::move(title)},
                    {"outputPath", postprocess_test::PathToUtf8String(path)},
                    {"state", "succeeded"}, {"configuration", {
                        {"centerWgs84", {{"lon", 116.4}, {"lat", 39.9}}}, {"zoom", 17}}}};
    };
    const Json tasks = Json::array({legacyTask(first, "只在旧列表里的名称"),
                                    legacyTask(second, "外置盘任务")});
    std::ofstream(index) << Json({{"version", 1}, {"tasks", tasks}}).dump();
    std::string message;
    {
        ExportTaskManager migration({}, index);
        if (!Require(loadJsonFile(index).at("tasks") == tasks,
                     "某个任务记录写入失败时覆盖了旧列表"))
        {
            return false;
        }
    }
    std::filesystem::remove(second / name);
    {
        ExportTaskManager manager({}, index);
        const auto stored = export_task_test::ReadIndexedTasks(index);
        if (!Require(stored.size() == 2 && stored[0].at("title") == tasks[0].at("title") &&
                         stored[0].at("configuration").at("zoom") == 17 &&
                         loadJsonFile(index).at("tasks")[0].is_string(),
                     "旧任务名称或配置未迁移至本地记录"))
        {
            return false;
        }
        const auto stamp = std::filesystem::last_write_time(index) - std::chrono::hours(1);
        std::filesystem::last_write_time(index, stamp);
        if (!Require(manager.Rename("one", "目录内的新名称", message) &&
                         loadJsonFile(first / name).at("title") == "目录内的新名称" &&
                         std::filesystem::last_write_time(index) == stamp,
                     "重命名未写进本任务，或多余地重写了索引"))
        {
            return false;
        }
        const auto locked = CreateFileW((first / name).c_str(), GENERIC_READ, FILE_SHARE_READ,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (!Require(locked != INVALID_HANDLE_VALUE, "无法锁定任务记录以测试保存失败"))
        {
            return false;
        }
        const bool rejected = !manager.Rename("one", "无法保存的名称", message);
        CloseHandle(locked);
        if (!Require(rejected && manager.GetRecords().front().title == "目录内的新名称",
                     "任务记录被占用时仍宣称改名成功"))
        {
            return false;
        }
        std::ofstream(index) << "{truncated";
        if (!Require(manager.ScanExistingTasks(output, message) &&
                         export_task_test::ReadIndexedTasks(index).size() == 2,
                     "打开程序期间损坏的路径索引未重建"))
        {
            return false;
        }
    }
    const auto disconnected = root / "disconnected";
    std::filesystem::rename(second, disconnected);
    {
        ExportTaskManager manager({}, index);
        if (!Require(manager.GetRecords().size() == 1 && manager.RemoveFinished("one") &&
                         loadJsonFile(index).at("tasks").size() == 1,
                     "更新任务列表时丢失了暂时离线的任务路径"))
        {
            return false;
        }
    }
    std::filesystem::rename(disconnected, second);
    ExportTaskManager reconnected({}, index);
    if (!Require(reconnected.GetRecords().size() == 1 &&
                     reconnected.GetRecords().front().title == "外置盘任务" &&
                     reconnected.ScanExistingTasks(output, message),
                 "输出盘恢复后没有加载原任务"))
    {
        return false;
    }
    const auto recovered = reconnected.GetRecords();
    const auto* renamed = findRecord(recovered, "one");
    return Require(renamed && renamed->title == "目录内的新名称" &&
                       renamed->configuration && renamed->configuration->zoom == 17,
                   "移除列表记录后扫描没有从任务目录恢复最新名称和参数");
}

bool runTest()
{
    const std::filesystem::path testRoot =
        std::filesystem::path(DOMDOWNTOOL_SOURCE_DIR) / "tmp" / "export-task-manager-tests";
    const std::filesystem::path recordsPath = testRoot / "records.json";
    std::error_code fileError;
    std::filesystem::remove_all(testRoot, fileError);
    std::filesystem::create_directories(testRoot, fileError);
    if (!postprocess_test::Require(!fileError, "无法准备导出任务测试目录"))
    {
        return false;
    }
    if (!verifySnapshotDurability(testRoot) || !verifyPathOnlyIndex(testRoot) ||
        !verifyTaskRecovery(testRoot) ||
        !verifyCesiumConfiguration(testRoot) || !verifyRestartAndRename(testRoot) ||
        !verifyPerTileFbxConfiguration(testRoot) || !verifyDownloadRetryFailure(testRoot))
    {
        return false;
    }

    DomDownToolPreview::ExportConfiguration defaultOutputConfiguration;
    DomDownToolPreview::ExportComponent defaultBuildingComponent;
    defaultBuildingComponent.kind =
        DomDownToolPreview::ExportComponentKind::BuildingModel;
    DownTool::AmapVectorRenderOptions defaultRenderOptions;
    if (!postprocess_test::Require(
            defaultOutputConfiguration.GetBuildingChunkSizeMeters() == 2200. &&
                defaultBuildingComponent.GetBuildingChunkSizeMeters() == 2200. &&
                defaultRenderOptions.GetBuildingChunkSizeMeters() == 2200.,
            "建筑分块边长的默认值必须是 2200 米") ||
        !postprocess_test::Require(
            defaultOutputConfiguration.GetDistanceLod().GetTextureRules().empty() &&
                defaultOutputConfiguration.GetDistanceLod().GetTriangleRules().empty(),
            "旧导出配置默认不能启用距离档位") ||
        !postprocess_test::Require(
            !defaultOutputConfiguration.exportBuildingFbx &&
                !defaultRenderOptions.exportBuildingsToFbx,
            "建筑 FBX 不应在配置或渲染选项中默认启用") ||
        !postprocess_test::Require(
            defaultOutputConfiguration.buildingFbxWallTextureMode ==
                    DownTool::AmapBuildingFbxTextureMode::MergedAtlas &&
                defaultOutputConfiguration.buildingFbxRoofTextureMode ==
                    DownTool::AmapBuildingFbxRoofTextureMode::MergedAtlas &&
                defaultOutputConfiguration.buildingFbxAtlasImageFormat ==
                    DownTool::AmapBuildingFbxAtlasImageFormat::Jpg,
            "旧版建筑导出配置没有使用合并贴图和 JPG 默认值") ||
        !postprocess_test::Require(
            defaultBuildingComponent.wallTextureMode ==
                    DownTool::AmapBuildingFbxTextureMode::MergedAtlas &&
                defaultBuildingComponent.roofTextureMode ==
                    DownTool::AmapBuildingFbxRoofTextureMode::MergedAtlas &&
                defaultBuildingComponent.atlasImageFormat ==
                    DownTool::AmapBuildingFbxAtlasImageFormat::Jpg &&
                defaultBuildingComponent.shape ==
                    DownTool::FbxPlanetShape::Sphere,
            "新建建筑模型组件没有使用球面、合并贴图和 JPG 默认值"))
    {
        return false;
    }

    const std::filesystem::path buildingDefaultsRecordsPath =
        testRoot / "building-defaults-records.json";
    std::ofstream buildingDefaultsOutput(
        buildingDefaultsRecordsPath, std::ios::binary | std::ios::trunc);
    buildingDefaultsOutput << R"json({
  "version": 1,
  "tasks": [
    {
      "id": "building-missing-defaults",
      "title": "缺省建筑参数",
      "detail": "",
      "outputPath": "",
      "createdAt": "2026-09-24 09:00:00",
      "finishedAt": "2026-09-24 09:00:01",
      "state": "succeeded",
      "stage": "已完成",
      "progress": 1,
      "completed": 1,
      "total": 1,
      "error": "",
      "configuration": {
        "centerWgs84": {"lon": 116.397389, "lat": 39.908722},
        "groups": [{
          "id": "g1",
          "name": "默认值",
          "enabled": true,
          "components": [{"id": "c1", "kind": "building-model"}]
        }]
      }
    },
    {
      "id": "building-explicit-legacy",
      "title": "显式旧建筑参数",
      "detail": "",
      "outputPath": "",
      "createdAt": "2026-09-24 09:01:00",
      "finishedAt": "2026-09-24 09:01:01",
      "state": "succeeded",
      "stage": "已完成",
      "progress": 1,
      "completed": 1,
      "total": 1,
      "error": "",
      "configuration": {
        "centerWgs84": {"lon": 116.397389, "lat": 39.908722},
        "buildingFbxWallTextureMode": "scattered",
        "buildingFbxRoofTextureMode": "scattered",
        "buildingFbxAtlasImageFormat": "png",
        "buildingChunkSizeMeters": 1500,
        "groups": [{
          "id": "g2",
          "name": "旧值",
          "enabled": true,
          "components": [{
            "id": "c2",
            "kind": "building-model",
            "wallTextureMode": "scattered",
            "roofTextureMode": "scattered",
            "atlasImageFormat": "png",
            "buildingChunkSizeMeters": 750
          }]
        }]
      }
    }
  ]
})json";
    buildingDefaultsOutput.close();
    {
        DomDownToolPreview::ExportTaskManager manager(
            {}, buildingDefaultsRecordsPath);
        const std::vector<DomDownToolPreview::ExportTaskRecord> records =
            manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* missingDefaults =
            findRecord(records, "building-missing-defaults");
        const DomDownToolPreview::ExportTaskRecord* explicitLegacy =
            findRecord(records, "building-explicit-legacy");
        const auto componentFrom = [](const DomDownToolPreview::ExportTaskRecord* record)
            -> const DomDownToolPreview::ExportComponent*
        {
            if (record == nullptr || !record->configuration.has_value() ||
                record->configuration->groups.empty() ||
                record->configuration->groups.front().components.empty())
            {
                return nullptr;
            }
            return &record->configuration->groups.front().components.front();
        };
        const DomDownToolPreview::ExportComponent* missingComponent =
            componentFrom(missingDefaults);
        const DomDownToolPreview::ExportComponent* explicitComponent =
            componentFrom(explicitLegacy);
        if (!postprocess_test::Require(
                missingDefaults && missingDefaults->configuration.has_value() &&
                    missingDefaults->configuration->buildingFbxWallTextureMode ==
                        DownTool::AmapBuildingFbxTextureMode::MergedAtlas &&
                    missingDefaults->configuration->buildingFbxRoofTextureMode ==
                        DownTool::AmapBuildingFbxRoofTextureMode::MergedAtlas &&
                    missingDefaults->configuration->buildingFbxAtlasImageFormat ==
                        DownTool::AmapBuildingFbxAtlasImageFormat::Jpg &&
                    missingDefaults->configuration->GetBuildingChunkSizeMeters() == 2200. &&
                    missingDefaults->configuration->GetDistanceLod().GetTextureRules().empty() &&
                    missingComponent &&
                    missingComponent->GetDistanceLod().GetTriangleRules().empty() &&
                    !missingDefaults->configuration->GetBuildingWhiteModel() &&
                    !missingComponent->GetBuildingWhiteModel() &&
                    missingComponent->GetBuildingChunkSizeMeters() == 2200. &&
                    missingComponent->wallTextureMode ==
                        DownTool::AmapBuildingFbxTextureMode::MergedAtlas &&
                    missingComponent->roofTextureMode ==
                        DownTool::AmapBuildingFbxRoofTextureMode::MergedAtlas &&
                    missingComponent->atlasImageFormat ==
                        DownTool::AmapBuildingFbxAtlasImageFormat::Jpg,
                "缺少建筑参数字段的记录没有采用新默认值") ||
            !postprocess_test::Require(
                explicitLegacy && explicitLegacy->configuration.has_value() &&
                    explicitLegacy->configuration->buildingFbxWallTextureMode ==
                        DownTool::AmapBuildingFbxTextureMode::Scattered &&
                    explicitLegacy->configuration->buildingFbxRoofTextureMode ==
                        DownTool::AmapBuildingFbxRoofTextureMode::Scattered &&
                    explicitLegacy->configuration->buildingFbxAtlasImageFormat ==
                        DownTool::AmapBuildingFbxAtlasImageFormat::Png &&
                    explicitLegacy->configuration->GetBuildingChunkSizeMeters() == 1500. &&
                    explicitComponent &&
                    explicitComponent->GetBuildingChunkSizeMeters() == 750. &&
                    explicitComponent->wallTextureMode ==
                        DownTool::AmapBuildingFbxTextureMode::Scattered &&
                    explicitComponent->roofTextureMode ==
                        DownTool::AmapBuildingFbxRoofTextureMode::Scattered &&
                    explicitComponent->atlasImageFormat ==
                        DownTool::AmapBuildingFbxAtlasImageFormat::Png,
                "显式保存的旧建筑参数没有保持原值"))
        {
            return false;
        }

        DomDownToolPreview::ExportConfiguration buildingConfiguration =
            *explicitLegacy->configuration;
        buildingConfiguration.radiusMeters = 1000.;
        buildingConfiguration.zoom = 15;
        auto& buildingComponent = buildingConfiguration.groups.front().components.front();
        DomDownToolPreview::ExportSourceEntry buildingSource;
        buildingSource.id = "gis.building";
        buildingSource.kind = DomDownToolPreview::ExportSourceKind::Gis;
        buildingSource.gisCategory = DownTool::AmapVectorRenderCategory::Building;
        buildingComponent.sources.push_back(std::move(buildingSource));
        const std::string buildingValidation =
            DomDownToolPreview::GroupedExportError(buildingConfiguration);
        if (!postprocess_test::Require(
                buildingValidation.empty(),
                "有效的建筑分块参数没有通过校验：" + buildingValidation))
        {
            return false;
        }
        buildingComponent.roofTextureMode = DownTool::AmapBuildingFbxRoofTextureMode::Satellite;
        buildingComponent.SetBuildingWhiteModel(true);
        if (!postprocess_test::Require(
                DomDownToolPreview::GroupedExportError(buildingConfiguration).empty(),
                "白模错误地依赖卫星屋顶的底板模型"))
        {
            return false;
        }
        for (double size : {0., -1., std::numeric_limits<double>::infinity(),
                           std::numeric_limits<double>::quiet_NaN()})
        {
            buildingComponent.SetBuildingChunkSizeMeters(size);
            if (!postprocess_test::Require(
                    DomDownToolPreview::GroupedExportError(buildingConfiguration) ==
                        "建筑分块边长必须是大于 0 的米数。",
                    "无效的建筑分块边长没有在下载前拦截"))
            {
                return false;
            }
        }
    }

    DomDownToolPreview::ExportConfiguration xyzConfiguration;
    xyzConfiguration.centerWgs84 = {116.397389, 39.908722};
    xyzConfiguration.radiusMeters = 1000.;
    xyzConfiguration.zoom = 15;
    DomDownToolPreview::ExportContentGroup xyzGroup;
    xyzGroup.id = "g1";
    xyzGroup.name = "XYZ";
    DomDownToolPreview::ExportComponent xyzComponent;
    xyzComponent.id = "c1";
    xyzComponent.kind = DomDownToolPreview::ExportComponentKind::StandardXyz;
    xyzComponent.sources.push_back({
        "test.satellite", "测试卫星",
        DomDownToolPreview::ExportSourceKind::Imagery,
        testRoot / "xyz-validation-cache"});
    xyzGroup.components.push_back(std::move(xyzComponent));
    xyzConfiguration.groups.push_back(std::move(xyzGroup));
    for (const uint32_t tileSize : {256u, 512u, 1024u})
    {
        xyzConfiguration.groups.front().components.front().xyzTileSize = tileSize;
        if (!postprocess_test::Require(
                DomDownToolPreview::GroupedExportError(xyzConfiguration).empty(),
                "标准 XYZ 合法分辨率被拒绝：" + std::to_string(tileSize)))
        {
            return false;
        }
    }
    xyzConfiguration.groups.front().components.front().xyzTileSize = 300;
    if (!postprocess_test::Require(
            DomDownToolPreview::GroupedExportError(xyzConfiguration) ==
                "标准 XYZ 分辨率只支持 256、512 或 1024。",
            "标准 XYZ 没有拒绝未支持的分辨率"))
    {
        return false;
    }
    if (!verifyGroupedMergedImageWorkingFormat(testRoot))
    {
        return false;
    }
    for (const uint32_t tileSize : {512u, 1024u})
    {
        const std::filesystem::path xyzRoot =
            testRoot / ("xyz-" + std::to_string(tileSize));
        postprocess_test::TestPostProcessDown tool;
        const DownTool::Tile tile(1, 1, 2);
        tool.Configure(
            xyzRoot / "cache", xyzRoot / "output", tile.Zoom, tileSize,
            tile, tile, {0., 0.});
        tool.SetPostProcessEnabled(true);
        tool.SetPostProcessMergedImageEnabled(false);
        tool.SetPostProcessFbxEnabled(false);
        if (!postprocess_test::WriteSourceTile(
                tool.TilePath(tile), 256, cv::Scalar(10, 20, 30, 255)))
        {
            return false;
        }
        tool.RunPostProcessForTest();
        if (!postprocess_test::RequireImageSize(
                tool.PostProcessTilePath(tile),
                static_cast<int>(tileSize),
                static_cast<int>(tileSize)))
        {
            return false;
        }
    }

    DomDownToolPreview::ExportConfiguration selectedOutputConfiguration;
    selectedOutputConfiguration.outputRoot = testRoot / "selected-output";
    if (!postprocess_test::Require(
            DomDownToolPreview::ExportTaskOutputRoot(
                defaultOutputConfiguration, "task-id") ==
                std::filesystem::u8path("cache/导出任务/task-id") &&
                DomDownToolPreview::ExportTaskOutputRoot(
                    selectedOutputConfiguration, "task-id") ==
                selectedOutputConfiguration.outputRoot /
                    std::filesystem::u8path("导出任务/task-id"),
            "默认输出目录和用户选择输出目录没有使用统一的任务结构"))
    {
        return false;
    }

    const std::filesystem::path gisTemporaryRoot =
        testRoot / std::filesystem::u8path("GIS 临时目录");
    const std::filesystem::path gisTileOutputRoot = gisTemporaryRoot / "XYZ";
    if (!postprocess_test::Require(
            DomDownToolPreview::ExportGisOverlayInputRoot(
                false, gisTileOutputRoot, gisTemporaryRoot) ==
                gisTemporaryRoot / std::filesystem::u8path("后处理") &&
                DomDownToolPreview::ExportGisOverlayInputRoot(
                    true, gisTileOutputRoot, gisTemporaryRoot) == gisTileOutputRoot,
            "GIS 叠加输入目录没有正确兼容中文后处理路径"))
    {
        return false;
    }

    const std::filesystem::path imageRoot =
        testRoot / std::filesystem::u8path("中文图像目录");
    const std::filesystem::path baseImagePath =
        imageRoot / std::filesystem::u8path("卫星底图.png");
    const std::filesystem::path overlayImagePath =
        imageRoot / std::filesystem::u8path("GIS叠加层.png");
    const std::filesystem::path composedImagePath =
        imageRoot / std::filesystem::u8path("合成结果.png");
    std::filesystem::create_directories(baseImagePath.parent_path(), fileError);
    cv::Mat baseImage(2, 2, CV_8UC4, cv::Scalar(10, 20, 30, 255));
    cv::Mat overlayImage(2, 2, CV_8UC4, cv::Scalar(110, 120, 130, 128));
    baseImage.at<cv::Vec4b>(0, 1) = cv::Vec4b(0, 0, 0, 0);
    const std::filesystem::path asciiBaseImagePath = testRoot / "base.png";
    const std::filesystem::path asciiOverlayImagePath = testRoot / "overlay.png";
    if (!postprocess_test::Require(
            cv::imwrite(
                postprocess_test::PathToUtf8String(asciiBaseImagePath), baseImage) &&
                cv::imwrite(
                    postprocess_test::PathToUtf8String(asciiOverlayImagePath), overlayImage),
            "无法准备 GIS alpha 合成测试图"))
    {
        return false;
    }
    std::filesystem::copy_file(asciiBaseImagePath, baseImagePath, fileError);
    if (!fileError)
    {
        std::filesystem::copy_file(asciiOverlayImagePath, overlayImagePath, fileError);
    }
    std::string composeError;
    if (!postprocess_test::Require(
            !fileError &&
                DomDownToolPreview::ExportImageComposer::CompositeImage(
                    baseImagePath, overlayImagePath, composedImagePath, composeError),
            "无法生成 GIS alpha 合成测试图：" + composeError))
    {
        return false;
    }
    const std::filesystem::path asciiComposedImagePath =
        testRoot / "composed.png";
    std::filesystem::copy_file(
        composedImagePath,
        asciiComposedImagePath,
        std::filesystem::copy_options::overwrite_existing,
        fileError);
    const cv::Mat composedImage = cv::imread(
        postprocess_test::PathToUtf8String(asciiComposedImagePath),
        cv::IMREAD_UNCHANGED);
    const cv::Vec4b composedPixel = composedImage.at<cv::Vec4b>(0, 0);
    const cv::Vec4b transparentBasePixel = composedImage.at<cv::Vec4b>(0, 1);
    if (!postprocess_test::Require(
            composedImage.channels() == 4 && composedPixel[0] == 60 &&
                composedPixel[1] == 70 && composedPixel[2] == 80 &&
                composedPixel[3] == 255 && transparentBasePixel[0] == 110 &&
                transparentBasePixel[1] == 120 && transparentBasePixel[2] == 130 &&
                transparentBasePixel[3] == 128,
            "GIS alpha 合成结果不符合标准 source-over 公式"))
    {
        return false;
    }
    if (!verifyFinalJpegComposition(testRoot))
    {
        return false;
    }

    const std::filesystem::path canceledComposedImagePath =
        imageRoot / std::filesystem::u8path("取消合成.png");
    composeError.clear();
    if (!postprocess_test::Require(
            !DomDownToolPreview::ExportImageComposer::CompositeImage(
                baseImagePath,
                overlayImagePath,
                canceledComposedImagePath,
                composeError,
                [] { return true; }) &&
                !std::filesystem::exists(canceledComposedImagePath) &&
                composeError == "导出任务已取消。",
            "GIS 图像合成没有响应取消请求"))
    {
        return false;
    }

    const std::filesystem::path tileRelativePath =
        std::filesystem::path("14") / "1" / "2.png";
    const std::filesystem::path baseTileRoot =
        testRoot / std::filesystem::u8path("瓦片树/卫星XYZ");
    const std::filesystem::path overlayTileRoot =
        testRoot / std::filesystem::u8path("瓦片树/GIS图层");
    const std::filesystem::path outputTileRoot =
        testRoot / std::filesystem::u8path("瓦片树/叠加结果");
    const std::filesystem::path asciiBaseTilePath = testRoot / "base-tile.jpg";
    const cv::Mat baseTile(2, 2, CV_8UC3, cv::Scalar(10, 20, 30));
    if (!postprocess_test::Require(
            cv::imwrite(
                postprocess_test::PathToUtf8String(asciiBaseTilePath), baseTile),
            "无法准备 JPEG 卫星瓦片"))
    {
        return false;
    }
    std::filesystem::create_directories(
        (baseTileRoot / tileRelativePath).parent_path(), fileError);
    std::filesystem::create_directories(
        (overlayTileRoot / tileRelativePath).parent_path(), fileError);
    std::filesystem::copy_file(
        asciiBaseTilePath, baseTileRoot / tileRelativePath, fileError);
    if (!fileError)
    {
        std::filesystem::copy_file(
            asciiOverlayImagePath, overlayTileRoot / tileRelativePath, fileError);
    }
    composeError.clear();
    if (!postprocess_test::Require(
            !fileError && DomDownToolPreview::ExportImageComposer::CopyDirectory(
                baseTileRoot, outputTileRoot, composeError) &&
                DomDownToolPreview::ExportImageComposer::CompositeXyzTileTree(
                    outputTileRoot, overlayTileRoot, outputTileRoot, composeError),
            "中文 XYZ 目录无法叠加 GIS 图层：" + composeError))
    {
        return false;
    }
    const std::filesystem::path asciiComposedTilePath =
        testRoot / "composed-tile.png";
    std::filesystem::copy_file(
        outputTileRoot / tileRelativePath,
        asciiComposedTilePath,
        std::filesystem::copy_options::overwrite_existing,
        fileError);
    const cv::Mat composedTile = cv::imread(
        postprocess_test::PathToUtf8String(asciiComposedTilePath),
        cv::IMREAD_UNCHANGED);
    const cv::Vec3b composedTilePixel = composedTile.at<cv::Vec3b>(0, 0);
    if (!postprocess_test::Require(
            !fileError &&
                postprocess_test::RequireJpegEncoding(
                    outputTileRoot / tileRelativePath) &&
                composedTile.channels() == 3 &&
                composedTilePixel[0] == 60 && composedTilePixel[1] == 70 &&
                composedTilePixel[2] == 80,
            "XYZ 卫星瓦片与 GIS 图层没有正确合成"))
    {
        return false;
    }

    const std::filesystem::path fbxTextureRelativePath = "0_0.png";
    const std::filesystem::path baseFbxRoot =
        testRoot / std::filesystem::u8path("FBX贴图/卫星图");
    const std::filesystem::path overlayFbxRoot =
        testRoot / std::filesystem::u8path("FBX贴图/GIS图层");
    std::filesystem::create_directories(baseFbxRoot, fileError);
    std::filesystem::create_directories(overlayFbxRoot, fileError);
    std::filesystem::copy_file(
        asciiBaseImagePath, baseFbxRoot / fbxTextureRelativePath, fileError);
    if (!fileError)
    {
        std::filesystem::copy_file(
            asciiOverlayImagePath,
            overlayFbxRoot / fbxTextureRelativePath,
            fileError);
    }
    composeError.clear();
    if (!postprocess_test::Require(
            !fileError && DomDownToolPreview::ExportImageComposer::CompositeTileTree(
                baseFbxRoot, overlayFbxRoot, baseFbxRoot, composeError),
            "中文 FBX 贴图目录无法叠加 GIS 图层：" + composeError))
    {
        return false;
    }
    const std::filesystem::path asciiComposedFbxTexturePath =
        testRoot / "composed-fbx-texture.png";
    std::filesystem::copy_file(
        baseFbxRoot / fbxTextureRelativePath,
        asciiComposedFbxTexturePath,
        std::filesystem::copy_options::overwrite_existing,
        fileError);
    const cv::Mat composedFbxTexture = cv::imread(
        postprocess_test::PathToUtf8String(asciiComposedFbxTexturePath),
        cv::IMREAD_UNCHANGED);
    const cv::Vec4b composedFbxPixel = composedFbxTexture.at<cv::Vec4b>(0, 0);
    if (!postprocess_test::Require(
            !fileError &&
                postprocess_test::RequirePngEncoding(
                    baseFbxRoot / fbxTextureRelativePath) &&
                composedFbxTexture.channels() == 4 && composedFbxPixel[0] == 60 &&
                composedFbxPixel[1] == 70 && composedFbxPixel[2] == 80 &&
                composedFbxPixel[3] == 255,
            "FBX 卫星贴图与 GIS 图层没有正确合成"))
    {
        return false;
    }

    const std::filesystem::path fbxJpgTextureRelativePath = "0_0.jpg";
    const std::filesystem::path baseJpgFbxRoot =
        testRoot / std::filesystem::u8path("FBX贴图/卫星图JPG");
    const std::filesystem::path overlayJpgFbxRoot =
        testRoot / std::filesystem::u8path("FBX贴图/GIS图层JPG");
    std::filesystem::create_directories(baseJpgFbxRoot, fileError);
    if (!fileError)
    {
        std::filesystem::copy_file(
            asciiBaseTilePath,
            baseJpgFbxRoot / fbxJpgTextureRelativePath,
            std::filesystem::copy_options::overwrite_existing,
            fileError);
    }
    std::filesystem::create_directories(overlayJpgFbxRoot, fileError);
    if (!fileError)
    {
        std::filesystem::copy_file(
            asciiOverlayImagePath,
            overlayJpgFbxRoot / fbxTextureRelativePath,
            std::filesystem::copy_options::overwrite_existing,
            fileError);
    }
    if (!postprocess_test::Require(!fileError, "无法准备 JPG FBX 叠加图层"))
    {
        return false;
    }
    composeError.clear();
    if (!postprocess_test::Require(
            DomDownToolPreview::ExportImageComposer::CompositeTileTree(
                baseJpgFbxRoot, overlayJpgFbxRoot, baseJpgFbxRoot, composeError),
            "JPG FBX 卫星贴图无法叠加 GIS PNG 图层：" + composeError) ||
        !postprocess_test::RequireJpegEncoding(
            baseJpgFbxRoot / fbxJpgTextureRelativePath))
    {
        return false;
    }

    std::ofstream output(recordsPath, std::ios::binary | std::ios::trunc);
    output << R"json({
  "version": 1,
  "tasks": [
    {"id":"queued","title":"排队任务","detail":"GIS XYZ","outputPath":"gis",
     "createdAt":"2026-08-10 10:00:00","finishedAt":"","state":"queued",
     "stage":"等待执行","progress":0,"completed":0,"total":10,"error":""},
    {"id":"running","title":"运行任务","detail":"卫星大图","outputPath":"satellite",
     "createdAt":"2026-08-10 10:01:00","finishedAt":"","state":"running",
     "stage":"下载瓦片","progress":0.5,"completed":5,"total":10,"error":""},
    {"id":"done","title":"完成任务","detail":"GIS 大图","outputPath":"gis",
     "createdAt":"2026-08-10 09:00:00","finishedAt":"2026-08-10 09:01:00",
     "state":"succeeded","stage":"已完成","progress":1,"completed":1,"total":1,
     "error":""}
  ]
})json";
    output.close();

    std::atomic_uint32_t changeCount = 0;
    {
        DomDownToolPreview::ExportTaskManager manager(
            [&changeCount] { changeCount.fetch_add(1, std::memory_order_relaxed); },
            recordsPath);
        const std::vector<DomDownToolPreview::ExportTaskRecord> records = manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* queued = findRecord(records, "queued");
        const DomDownToolPreview::ExportTaskRecord* running = findRecord(records, "running");
        const DomDownToolPreview::ExportTaskRecord* done = findRecord(records, "done");
        if (!postprocess_test::Require(
                queued && queued->state == DomDownToolPreview::ExportTaskState::Failed &&
                    queued->stage == "已中断" && !queued->finishedAt.empty(),
                "重启后排队任务没有标记为已中断") ||
            !postprocess_test::Require(
                running && running->state == DomDownToolPreview::ExportTaskState::Failed &&
                    running->stage == "已中断" && !running->finishedAt.empty(),
                "重启后运行任务没有标记为已中断") ||
            !postprocess_test::Require(
                done && done->state == DomDownToolPreview::ExportTaskState::Succeeded,
                "已完成任务的历史状态被修改"))
        {
            return false;
        }

        const Json persistedTasks = export_task_test::ReadIndexedTasks(recordsPath);
        if (!postprocess_test::Require(
                persistedTasks.size() == 3 && persistedTasks[0].value("state", "") == "failed" &&
                    persistedTasks[1].value("state", "") == "failed",
                "中断状态没有立即持久化"))
        {
            return false;
        }

        manager.ClearFinished();
        if (!postprocess_test::Require(manager.GetRecords().empty(),
                                       "清除已结束记录没有移除历史任务"))
        {
            return false;
        }

        DomDownToolPreview::ExportConfiguration invalidConfiguration;
        invalidConfiguration.radiusMeters = 1000.;
        invalidConfiguration.outputRoot = testRoot / "invalid-output";
        invalidConfiguration.satelliteSources.push_back({
            "gaode.satellite", "高德卫星", testRoot / "satellite-cache"});
        const std::string invalidTaskId = manager.Enqueue(invalidConfiguration);
        if (!postprocess_test::Require(waitForFinished(manager, invalidTaskId),
                                       "无效导出任务没有结束"))
        {
            return false;
        }
        const std::vector<DomDownToolPreview::ExportTaskRecord> invalidRecords =
            manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* invalidRecord =
            findRecord(invalidRecords, invalidTaskId);
        if (!postprocess_test::Require(
                invalidRecord &&
                    invalidRecord->state == DomDownToolPreview::ExportTaskState::Failed &&
                    invalidRecord->error == "没有选择任何导出内容。",
                "工作线程没有记录导出失败原因"))
        {
            return false;
        }
        const std::filesystem::path conversionRecord =
            invalidConfiguration.outputRoot / std::filesystem::u8path("导出任务") /
            std::filesystem::u8path(invalidTaskId) /
            std::filesystem::u8path("转换记录-" + invalidTaskId + ".txt");
        if (!postprocess_test::Require(
                postprocess_test::ContainsText(conversionRecord, "状态: 失败") &&
                    postprocess_test::ContainsText(
                        conversionRecord, "结果: 没有选择任何导出内容。") &&
                    postprocess_test::ContainsText(conversionRecord, "半径 (米): 1000") &&
                    postprocess_test::ContainsText(conversionRecord, "XYZ 目录:") &&
                    postprocess_test::ContainsText(conversionRecord, "/XYZ") &&
                    postprocess_test::ContainsText(conversionRecord, "FBX 目录:") &&
                    postprocess_test::ContainsText(conversionRecord, "/FBX") &&
                    postprocess_test::ContainsText(conversionRecord, "FBX 导出高度: 否") &&
                    postprocess_test::ContainsText(
                        conversionRecord, "FBX 高度采样率 (米): 30"),
                "输出目录没有保存可复用的任务转换记录"))
        {
            return false;
        }

        if (!postprocess_test::Require(
                manager.RemoveFinished(invalidTaskId) &&
                    findRecord(manager.GetRecords(), invalidTaskId) == nullptr &&
                    std::filesystem::exists(conversionRecord),
                "移除单个任务记录时不应删除导出文件"))
        {
            return false;
        }

        const std::string deleteTaskId = manager.Enqueue(invalidConfiguration);
        if (!postprocess_test::Require(waitForFinished(manager, deleteTaskId),
                                       "永久删除测试任务没有结束"))
        {
            return false;
        }
        const std::filesystem::path deleteTaskOutput =
            DomDownToolPreview::ExportTaskOutputRoot(invalidConfiguration, deleteTaskId);
        std::string deleteError;
        if (!postprocess_test::Require(
                std::filesystem::exists(deleteTaskOutput) &&
                    manager.DeleteFinishedOutput(deleteTaskId, deleteError) &&
                    !std::filesystem::exists(deleteTaskOutput) &&
                    findRecord(manager.GetRecords(), deleteTaskId) == nullptr,
                "永久删除没有同时删除任务目录和任务记录：" + deleteError))
        {
            return false;
        }
    }

    const std::filesystem::path groupedRecordsPath =
        testRoot / "grouped-records.json";
    {
        DomDownToolPreview::ExportTaskManager manager(
            {}, groupedRecordsPath,
            [](std::string_view)
            {
                return std::make_unique<ImageOutputDownloader>(
                    cv::Scalar(10, 20, 30, 255));
            });
        DomDownToolPreview::ExportConfiguration configuration;
        configuration.centerWgs84 = {116.397389, 39.908722};
        configuration.radiusMeters = 1000.;
        configuration.zoom = 15;
        configuration.outputRoot = testRoot / "grouped-output";
        configuration.SetBuildingWhiteModel(true);
        configuration.SetBuildingChunkSizeMeters(1600.);
        configuration.SetDistanceLod(DownTool::DefaultFbxDistanceLod());

        DomDownToolPreview::ExportContentGroup group;
        group.id = "g1";
        group.name = "卫星底图";
        DomDownToolPreview::ExportComponent component;
        component.id = "c1";
        component.kind = DomDownToolPreview::ExportComponentKind::MergedImage;
        component.imageFormat = "png";
        component.maxEdge = 8192;
        component.sources.push_back({
            "test.satellite.first", "测试卫星",
            DomDownToolPreview::ExportSourceKind::Imagery,
            testRoot / "grouped-cache-first"});
        component.sources.push_back({
            "test.satellite.second", "测试卫星",
            DomDownToolPreview::ExportSourceKind::Imagery,
            testRoot / "grouped-cache-second"});
        component.SetTerrainMaximumTriangles(4096);
        component.SetBuildingChunkSizeMeters(800.);
        DownTool::FbxDistanceLod componentLod;
        componentLod.SetTextureRules({{15000., 1024}});
        componentLod.SetTriangleRules({{20000., 128}, {40000., 0}});
        componentLod.SetSphereErrorRules({{10000., 1.25}});
        component.SetDistanceLod(componentLod);
        group.components.push_back(std::move(component));
        configuration.groups.push_back(std::move(group));

        const std::string taskId = manager.Enqueue(configuration);
        const bool finished = waitForFinished(manager, taskId);
        const std::vector<DomDownToolPreview::ExportTaskRecord> records =
            manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* record =
            findRecord(records, taskId);
        const std::filesystem::path componentRoot =
            DomDownToolPreview::ExportTaskOutputRoot(configuration, taskId) /
            std::filesystem::u8path("卫星底图") /
            std::filesystem::u8path("大图");
        if (!postprocess_test::Require(
                finished && record &&
                    record->state == DomDownToolPreview::ExportTaskState::Succeeded &&
                    record->configuration.has_value() &&
                    record->configuration->GetBuildingChunkSizeMeters() == 1600. &&
                    record->configuration->GetDistanceLod() == DownTool::DefaultFbxDistanceLod() &&
                    record->configuration->groups.size() == 1 &&
                    record->configuration->groups.front().components.size() == 1 &&
                    record->configuration->groups.front().components.front().maxEdge == 8192 &&
                    record->configuration->groups.front().components.front().
                        GetTerrainMaximumTriangles() == 4096 &&
                    record->configuration->groups.front().components.front().
                        GetBuildingChunkSizeMeters() == 800. &&
                    record->configuration->groups.front().components.front().
                        GetDistanceLod() == componentLod &&
                    std::filesystem::exists(
                        componentRoot / std::filesystem::u8path("测试卫星.png")) &&
                    std::filesystem::exists(
                        componentRoot / std::filesystem::u8path("测试卫星 (2).png")),
                "分组大图没有使用稳定的同名图源输出路径，或组件参数没有写入任务记录"))
        {
            return false;
        }
    }
    {
        DomDownToolPreview::ExportTaskManager manager({}, groupedRecordsPath);
        const std::vector<DomDownToolPreview::ExportTaskRecord> records =
            manager.GetRecords();
        const std::optional<DomDownToolPreview::ExportConfiguration> configuration =
            records.size() == 1 ? records.front().configuration : std::nullopt;
        if (!postprocess_test::Require(
                configuration.has_value() &&
                    configuration->GetBuildingWhiteModel() &&
                    configuration->GetBuildingChunkSizeMeters() == 1600. &&
                    configuration->GetDistanceLod() == DownTool::DefaultFbxDistanceLod() &&
                    configuration->groups.size() == 1 &&
                    configuration->groups.front().name == "卫星底图" &&
                    configuration->groups.front().components.size() == 1 &&
                    configuration->groups.front().components.front().sources.size() == 2 &&
                    configuration->groups.front().components.front().maxEdge == 8192 &&
                    configuration->groups.front().components.front().
                        GetTerrainMaximumTriangles() == 4096 &&
                    configuration->groups.front().components.front().
                        GetBuildingChunkSizeMeters() == 800. &&
                    configuration->groups.front().components.front().
                        GetDistanceLod().GetTextureRules() ==
                            std::vector<DownTool::FbxDistanceLodRule>{{15000., 1024}} &&
                    configuration->groups.front().components.front().
                        GetDistanceLod().ResolveSphereErrorMeters(10000.) == 1.25 &&
                    configuration->groups.front().components.front().
                        GetDistanceLod().GetTriangleRules() ==
                            std::vector<DownTool::FbxDistanceLodRule>{
                                {20000., 128}, {40000., 0}},
                "重启后没有恢复内容组、组件和图源参数"))
        {
            return false;
        }
    }

    {
        const auto control = std::make_shared<BlockingDownloaderControl>();
        DomDownToolPreview::ExportTaskManager manager(
            {}, testRoot / "cancel-records.json",
            [control](std::string_view)
            {
                return std::make_unique<BlockingDownloader>(control);
            });
        const DomDownToolPreview::ExportConfiguration configuration =
            makeCancelableConfiguration(testRoot / "cancel-output");
        const std::string activeTaskId = manager.Enqueue(configuration);
        const bool activeStarted = waitForCondition(
            [&control] { return control->started.load(std::memory_order_acquire); });

        const std::string queuedTaskId = manager.Enqueue(configuration);
        const bool queuedCanceled = manager.Cancel(queuedTaskId);
        const std::vector<DomDownToolPreview::ExportTaskRecord> queuedRecords =
            manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* queuedRecord =
            findRecord(queuedRecords, queuedTaskId);
        const bool queuedStateIsCanceled = queuedRecord &&
            queuedRecord->state == DomDownToolPreview::ExportTaskState::Canceled;

        const bool activeCanceled = manager.Cancel(activeTaskId);
        const bool stopObserved = waitForCondition(
            [&control] { return control->stopObserved.load(std::memory_order_acquire); });
        const std::vector<DomDownToolPreview::ExportTaskRecord> cancelingRecords =
            manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* cancelingRecord =
            findRecord(cancelingRecords, activeTaskId);
        const bool cancelingStateIsVisible = cancelingRecord &&
            cancelingRecord->state == DomDownToolPreview::ExportTaskState::Running &&
            cancelingRecord->stage == "正在取消";

        control->allowFinish.store(true, std::memory_order_release);
        const bool activeFinished = waitForFinished(manager, activeTaskId);
        const std::vector<DomDownToolPreview::ExportTaskRecord> canceledRecords =
            manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* canceledRecord =
            findRecord(canceledRecords, activeTaskId);
        const bool activeStateIsCanceled = canceledRecord &&
            canceledRecord->state == DomDownToolPreview::ExportTaskState::Canceled;
        if (!postprocess_test::Require(
                activeStarted && queuedCanceled && queuedStateIsCanceled &&
                    activeCanceled && stopObserved && cancelingStateIsVisible &&
                    activeFinished && activeStateIsCanceled,
                "导出任务取消没有保持正在取消状态并最终结束"))
        {
            return false;
        }
    }

    {
        const auto factoryEntered = std::make_shared<std::atomic_bool>(false);
        const auto allowFactoryReturn = std::make_shared<std::atomic_bool>(false);
        const auto downloaderStartCount = std::make_shared<std::atomic_uint32_t>(0);
        DomDownToolPreview::ExportTaskManager manager(
            {}, testRoot / "cancel-before-downloader-records.json",
            [factoryEntered, allowFactoryReturn, downloaderStartCount](std::string_view)
            {
                factoryEntered->store(true, std::memory_order_release);
                while (!allowFactoryReturn->load(std::memory_order_acquire))
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                return std::make_unique<CountingDownloader>(downloaderStartCount);
            });
        const DomDownToolPreview::ExportConfiguration configuration =
            makeCancelableConfiguration(testRoot / "cancel-before-downloader-output");
        const std::string taskId = manager.Enqueue(configuration);
        const bool enteredFactory = waitForCondition(
            [&factoryEntered]
            {
                return factoryEntered->load(std::memory_order_acquire);
            });
        const bool canceled = manager.Cancel(taskId);
        allowFactoryReturn->store(true, std::memory_order_release);
        const bool finished = waitForFinished(manager, taskId);
        const std::vector<DomDownToolPreview::ExportTaskRecord> records =
            manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* record =
            findRecord(records, taskId);
        if (!postprocess_test::Require(
                enteredFactory && canceled && finished && record &&
                    record->state == DomDownToolPreview::ExportTaskState::Canceled &&
                    downloaderStartCount->load(std::memory_order_relaxed) == 0,
                "下载器注册前取消后仍启动了卫星下载"))
        {
            return false;
        }
    }

    {
        std::atomic_uint32_t burstChangeCount = 0;
        DomDownToolPreview::ExportTaskManager manager(
            [&burstChangeCount]
            {
                burstChangeCount.fetch_add(1, std::memory_order_relaxed);
            },
            testRoot / "progress-burst-records.json",
            [](std::string_view)
            {
                return std::make_unique<ProgressBurstDownloader>();
            });
        DomDownToolPreview::ExportConfiguration configuration =
            makeCancelableConfiguration(testRoot / "progress-burst-output");
        configuration.rangeMode =
            DomDownToolPreview::ExportRangeMode::KmlPolygon;
        configuration.centerWgs84 = {116.15, 39.95};
        configuration.polygonsWgs84 = {{
            {116.1, 39.9},
            {116.2, 39.9},
            {116.2, 40.0},
            {116.1, 40.0}
        }};
        configuration.kmlFileName = "persisted-range.kml";
        auto regions = DownTool::MakeDownloadRegions(
            configuration.polygonsWgs84, configuration.kmlFileName);
        DownTool::DownloadRegion excluded;
        excluded.SetId("exclusion-1");
        excluded.SetName("可重新编辑的 GIS 排除区");
        excluded.SetRole(DownTool::DownloadRegionRole::ExcludeGis);
        excluded.SetVertices({
            {116.13, 39.93}, {116.17, 39.93}, {116.17, 39.97}, {116.13, 39.97}});
        regions.push_back(excluded);
        auto disabled = excluded;
        disabled.SetId("exclusion-disabled");
        disabled.SetEnabled(false);
        regions.push_back(disabled);
        auto terrainExcluded = excluded;
        terrainExcluded.SetId("terrain-exclusion-1");
        terrainExcluded.SetRole(DownTool::DownloadRegionRole::ExcludeTerrain);
        regions.push_back(terrainExcluded);
        auto flattened = excluded;
        flattened.SetId("flatten-terrain-1");
        flattened.SetName("周边平整区域");
        flattened.SetRole(DownTool::DownloadRegionRole::FlattenTerrain);
        regions.push_back(flattened);
        configuration.SetDownloadRegions(regions);
        const std::string taskId = manager.Enqueue(configuration);
        const bool finished = waitForFinished(manager, taskId);
        const std::vector<DomDownToolPreview::ExportTaskRecord> records =
            manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* record = findRecord(records, taskId);
        // 完成状态先在内存中可见，随后才重写记录文件；等待完整落盘，避免读到半份 JSON。
        const bool persistedHasConfiguration = waitForCondition(
            [&]
            {
                const auto persistedTasks =
                    export_task_test::ReadIndexedTasks(testRoot / "progress-burst-records.json");
                const auto persistedTask = std::find_if(
                    persistedTasks.begin(), persistedTasks.end(),
                    [&taskId](const Json& item) { return item.value("id", "") == taskId; });
                return persistedTask != persistedTasks.end() &&
                    persistedTask->contains("configuration") &&
                    persistedTask->value("state", "") == "succeeded";
            });
        if (!postprocess_test::Require(
                finished && record &&
                    record->state == DomDownToolPreview::ExportTaskState::Succeeded &&
                    record->configuration.has_value() &&
                    record->configuration->zoom == configuration.zoom &&
                    record->configuration->exportTiles == configuration.exportTiles &&
                    record->configuration->rangeMode ==
                        DomDownToolPreview::ExportRangeMode::KmlPolygon &&
                    equalPolygons(
                        record->configuration->polygonsWgs84,
                        configuration.polygonsWgs84) &&
                    record->configuration->kmlFileName ==
                        configuration.kmlFileName &&
                    DownTool::DownloadRegionsToJson(
                        record->configuration->GetDownloadRegions()) ==
                        DownTool::DownloadRegionsToJson(configuration.GetDownloadRegions()) &&
                    !record->configuration->exportBuildingFbx &&
                    record->configuration->fbxTextureFormat == "jpg" &&
                    record->configuration->fbxTerrainSampleRateMeters == 60. &&
                    record->configuration->GetTerrainMaximumTriangles() == 8192 &&
                    burstChangeCount.load(std::memory_order_relaxed) <= 10 &&
                    persistedHasConfiguration,
                "任务记录没有保存可恢复的导出参数或高频进度触发了过量界面刷新"))
        {
            return false;
        }
    }
    {
        DomDownToolPreview::ExportTaskManager manager(
            {}, testRoot / "progress-burst-records.json");
        const std::vector<DomDownToolPreview::ExportTaskRecord> records =
            manager.GetRecords();
        const std::optional<DomDownToolPreview::ExportConfiguration> configuration =
            records.size() == 1 ? records.front().configuration : std::nullopt;
        if (!postprocess_test::Require(
                configuration.has_value() && configuration->radiusMeters == 1000. &&
                    configuration->rangeMode == DomDownToolPreview::ExportRangeMode::KmlPolygon &&
                    configuration->polygonsWgs84.size() == 1 &&
                    configuration->polygonsWgs84.front().size() == 4 &&
                    configuration->kmlFileName == "persisted-range.kml" &&
                    configuration->GetDownloadRegions().size() == 5 &&
                    configuration->GetDownloadRegions()[1].GetRole() ==
                        DownTool::DownloadRegionRole::ExcludeGis &&
                    configuration->GetDownloadRegions()[1].GetName() == "可重新编辑的 GIS 排除区" &&
                    !configuration->GetDownloadRegions()[2].GetEnabled() &&
                    configuration->GetDownloadRegions()[3].GetRole() ==
                        DownTool::DownloadRegionRole::ExcludeTerrain &&
                    configuration->GetDownloadRegions()[4].GetRole() ==
                        DownTool::DownloadRegionRole::FlattenTerrain &&
                    configuration->GetDownloadRegions()[4].GetName() == "周边平整区域" &&
                    DomDownToolPreview::ExportGisSpatialRange(*configuration)
                            .GetExcludedPolygons()
                            .size() == 1 &&
                    configuration->zoom == 15 && configuration->exportTiles &&
                    !configuration->exportBuildingFbx && configuration->fbxTextureFormat == "jpg" &&
                    configuration->fbxTerrainSampleRateMeters == 60. &&
                    configuration->GetTerrainMaximumTriangles() == 8192 &&
                    configuration->outputRoot == testRoot / "progress-burst-output" &&
                    configuration->satelliteSources.size() == 1 &&
                    configuration->satelliteSources.front().id == "test.satellite",
                "重启后没有完整恢复任务导出参数"))
        {
            return false;
        }
    }

    {
        const std::filesystem::path multidateRecordsPath =
            testRoot / "multidate-records.json";
        const auto multidateDownloaderIndex = std::make_shared<std::atomic_uint32_t>(0);
        DomDownToolPreview::ExportTaskManager manager(
            {}, multidateRecordsPath,
            [multidateDownloaderIndex](std::string_view)
            {
                const uint32_t index = multidateDownloaderIndex->fetch_add(
                    1, std::memory_order_relaxed);
                const bool historyOverlay = index % 2 == 1;
                return std::make_unique<ImageOutputDownloader>(historyOverlay ?
                    cv::Scalar(110, 120, 130, 128) :
                    cv::Scalar(10, 20, 30, 255));
            });
        DomDownToolPreview::ExportConfiguration configuration =
            makeCancelableConfiguration(testRoot / "multidate-output");
        configuration.exportMergedImage = true;
        configuration.mergedImageFormat = "png";
        configuration.satelliteSources.clear();
        DomDownToolPreview::SatelliteExportSource source{
            "tianditu.multidate", "天地图多时相 2024", testRoot / "multidate-cache"};
        source.multidateYear = "2024";
        source.multidateKey = "key-2024";
        source.multidateGbCode = "156110000";
        source.multidateRegionName = "北京";
        source.multidateCookie = "session-cookie";
        configuration.satelliteSources.push_back(source);
        DomDownToolPreview::SatelliteExportSource secondSource{
            "tianditu.multidate", "天地图多时相 2023", testRoot / "multidate-cache"};
        secondSource.multidateYear = "2023";
        secondSource.multidateKey = "key-2023";
        secondSource.multidateGbCode = "156110000";
        secondSource.multidateRegionName = "北京";
        secondSource.multidateCookie = "session-cookie";
        configuration.satelliteSources.push_back(secondSource);
        const std::string taskId = manager.Enqueue(configuration);
        const bool finished = waitForFinished(manager, taskId);
        const std::vector<DomDownToolPreview::ExportTaskRecord> records =
            manager.GetRecords();
        const DomDownToolPreview::ExportTaskRecord* record = findRecord(records, taskId);
        const Json persisted = export_task_test::ReadIndexedTasks(multidateRecordsPath);
        bool persistedHasMultidate = false;
        bool persistedDroppedCookie = false;
        if (persisted.is_array() && !persisted.empty())
        {
            const Json& savedTask = persisted.front();
            const auto savedConfiguration = savedTask.find("configuration");
            const Json* savedSources = nullptr;
            if (savedConfiguration != savedTask.end() && savedConfiguration->is_object())
            {
                const auto sources = savedConfiguration->find("satelliteSources");
                if (sources != savedConfiguration->end())
                {
                    savedSources = &*sources;
                }
            }
            if (savedSources && savedSources->is_array() && savedSources->size() == 2)
            {
                const Json& savedSource = (*savedSources)[0];
                const Json& secondSavedSource = (*savedSources)[1];
                persistedHasMultidate =
                    savedSource.value("multidateYear", "") == "2024" &&
                    savedSource.value("multidateKey", "") == "key-2024" &&
                    savedSource.value("multidateGbCode", "") == "156110000" &&
                    savedSource.value("multidateRegionName", "") == "北京" &&
                    secondSavedSource.value("multidateYear", "") == "2023" &&
                    secondSavedSource.value("multidateKey", "") == "key-2023" &&
                    secondSavedSource.value("multidateGbCode", "") == "156110000" &&
                    secondSavedSource.value("multidateRegionName", "") == "北京";
                persistedDroppedCookie = !savedSource.contains("multidateCookie") &&
                    !secondSavedSource.contains("multidateCookie");
            }
        }
        const std::filesystem::path conversionRecord =
            configuration.outputRoot / std::filesystem::u8path("导出任务") /
            std::filesystem::u8path(taskId) /
            std::filesystem::u8path("转换记录-" + taskId + ".txt");
        const std::filesystem::path firstMergedImage =
            configuration.outputRoot / std::filesystem::u8path("导出任务") /
            std::filesystem::u8path(taskId) / std::filesystem::u8path("卫星图") /
            std::filesystem::u8path("天地图多时相 2024") / "merged.png";
        const std::filesystem::path asciiMultidateMergedImage =
            testRoot / "multidate-composed.png";
        std::filesystem::copy_file(
            firstMergedImage,
            asciiMultidateMergedImage,
            std::filesystem::copy_options::overwrite_existing,
            fileError);
        const cv::Mat composedMultidateImage = cv::imread(
            postprocess_test::PathToUtf8String(asciiMultidateMergedImage),
            cv::IMREAD_UNCHANGED);
        const cv::Vec4b composedMultidatePixel = composedMultidateImage.empty() ?
            cv::Vec4b(0, 0, 0, 0) : composedMultidateImage.at<cv::Vec4b>(0, 0);
        if (!postprocess_test::Require(
                finished && record &&
                    record->state == DomDownToolPreview::ExportTaskState::Succeeded &&
                    persistedHasMultidate && persistedDroppedCookie &&
                    !fileError &&
                    multidateDownloaderIndex->load(std::memory_order_relaxed) == 4 &&
                    composedMultidatePixel[0] == 60 && composedMultidatePixel[1] == 70 &&
                    composedMultidatePixel[2] == 80 && composedMultidatePixel[3] == 255 &&
                    postprocess_test::ContainsText(conversionRecord, "多时相年份: 2024") &&
                    postprocess_test::ContainsText(conversionRecord, "多时相年份: 2023") &&
                    postprocess_test::ContainsText(conversionRecord, "多时相区域: 北京") &&
                    !postprocess_test::ContainsText(conversionRecord, "session-cookie"),
                "天地图多时相导出参数没有正确持久化，或泄露了一次性登录 cookie"))
        {
            return false;
        }
    }

    {
        DomDownToolPreview::ExportTaskManager manager(
            {}, testRoot / "multidate-records.json");
        const std::vector<DomDownToolPreview::ExportTaskRecord> records =
            manager.GetRecords();
        const std::optional<DomDownToolPreview::ExportConfiguration> configuration =
            records.size() == 1 ? records.front().configuration : std::nullopt;
        if (!postprocess_test::Require(
                configuration.has_value() && configuration->satelliteSources.size() == 2 &&
                    configuration->satelliteSources[0].id == "tianditu.multidate" &&
                    configuration->satelliteSources[0].multidateYear == "2024" &&
                    configuration->satelliteSources[0].multidateKey == "key-2024" &&
                    configuration->satelliteSources[0].multidateGbCode == "156110000" &&
                    configuration->satelliteSources[0].multidateRegionName == "北京" &&
                    configuration->satelliteSources[0].multidateCookie.empty() &&
                    configuration->satelliteSources[1].id == "tianditu.multidate" &&
                    configuration->satelliteSources[1].multidateYear == "2023" &&
                    configuration->satelliteSources[1].multidateKey == "key-2023" &&
                    configuration->satelliteSources[1].multidateGbCode == "156110000" &&
                    configuration->satelliteSources[1].multidateRegionName == "北京" &&
                    configuration->satelliteSources[1].multidateCookie.empty(),
                "重启后没有恢复天地图多时相导出参数，或恢复了不该持久化的 cookie"))
        {
            return false;
        }
    }

    const std::filesystem::path protectedOutput = testRoot / "protected-output";
    std::filesystem::create_directories(protectedOutput, fileError);
    std::ofstream(protectedOutput / "keep.txt") << "keep";
    const std::filesystem::path unsafeRecordsPath = testRoot / "unsafe-records.json";
    std::ofstream unsafeRecords(unsafeRecordsPath, std::ios::binary | std::ios::trunc);
    unsafeRecords << "{\"version\":1,\"tasks\":[{\"id\":\"unsafe\","
                     "\"title\":\"异常路径\",\"detail\":\"test\",\"outputPath\":\""
                  << protectedOutput.generic_string()
                  << "\",\"createdAt\":\"2026-08-10 10:00:00\",\"finishedAt\":"
                     "\"2026-08-10 10:01:00\",\"state\":\"succeeded\","
                     "\"stage\":\"已完成\",\"progress\":1,\"completed\":1,"
                     "\"total\":1,\"error\":\"\"}]}";
    unsafeRecords.close();
    {
        DomDownToolPreview::ExportTaskManager manager({}, unsafeRecordsPath);
        std::string deleteError;
        if (!postprocess_test::Require(
                !manager.DeleteFinishedOutput("unsafe", deleteError) &&
                    std::filesystem::exists(protectedOutput / "keep.txt") &&
                    findRecord(manager.GetRecords(), "unsafe") != nullptr &&
                    !deleteError.empty(),
                "永久删除没有拒绝异常任务路径"))
        {
            return false;
        }
    }

    const std::filesystem::path concurrentRecordsPath =
        testRoot / "concurrent-records.json";
    {
        DomDownToolPreview::ExportTaskManager manager(
            [&changeCount] { changeCount.fetch_add(1, std::memory_order_relaxed); },
            concurrentRecordsPath);
        DomDownToolPreview::ExportConfiguration invalidConfiguration;
        invalidConfiguration.radiusMeters = 1000.;
        invalidConfiguration.outputRoot = testRoot / "concurrent-output";

        std::mutex taskIdsMutex;
        std::vector<std::string> taskIds;
        std::vector<std::thread> producers;
        for (size_t producerIndex = 0; producerIndex < 4; ++producerIndex)
        {
            producers.emplace_back(
                [&manager, &invalidConfiguration, &taskIdsMutex, &taskIds]
                {
                    for (size_t taskIndex = 0; taskIndex < 6; ++taskIndex)
                    {
                        const std::string taskId = manager.Enqueue(invalidConfiguration);
                        const std::lock_guard lock(taskIdsMutex);
                        taskIds.push_back(taskId);
                    }
                });
        }
        for (std::thread& producer : producers)
        {
            producer.join();
        }
        for (const std::string& taskId : taskIds)
        {
            if (!postprocess_test::Require(
                    waitForFinished(manager, taskId),
                    "并发写入时导出任务没有结束"))
            {
                return false;
            }
        }

        Json concurrentRoot;
        const bool concurrentRecordsPersisted = waitForCondition(
            [&]
            {
                concurrentRoot = loadJsonFile(concurrentRecordsPath);
                const auto tasks = concurrentRoot.is_object()
                    ? concurrentRoot.find("tasks")
                    : concurrentRoot.end();
                return !concurrentRoot.is_discarded() && concurrentRoot.is_object() &&
                    tasks != concurrentRoot.end() && tasks->is_array() &&
                    tasks->size() == taskIds.size();
            });
        const auto concurrentTasks = concurrentRoot.is_object()
            ? concurrentRoot.find("tasks")
            : concurrentRoot.end();
        if (!postprocess_test::Require(
                concurrentRecordsPersisted && !concurrentRoot.is_discarded() &&
                    concurrentRoot.is_object(),
                "并发更新后导出任务记录不是有效 JSON") ||
            !postprocess_test::Require(
                concurrentTasks != concurrentRoot.end() && concurrentTasks->is_array() &&
                    concurrentTasks->size() == taskIds.size(),
                "并发更新后导出任务记录数量不完整"))
        {
            return false;
        }
    }

    return postprocess_test::Require(
        changeCount.load(std::memory_order_relaxed) >= 3,
        "导出任务状态变化没有通知界面") &&
        verifySeaLevelExports(testRoot) && verifyTencentSources(testRoot) &&
        verifyGisImageSpatialRange() && verifyAdministrativeLevelSources(testRoot) &&
        verifyBaiduSources(testRoot) && verifyShapefileTask(testRoot) &&
        verifyImportedShapefileTask(testRoot);
}
} // namespace

namespace
{
bool runRealCesiumTask()
{
    using namespace DomDownToolPreview;
    const auto root = postprocess_test::MakeTestRoot("cesium-task-real");
    ExportConfiguration configuration;
    configuration.centerWgs84 = {116.4, 39.9};
    configuration.radiusMeters = 400.;
    configuration.zoom = 17;
    configuration.outputRoot = root;
    ExportContentGroup group;
    group.id = "real-cesium";
    group.name = "Cesium";
    ExportComponent terrain;
    terrain.id = "terrain";
    terrain.kind = ExportComponentKind::CesiumTerrain;
    ExportComponent building;
    building.id = "building";
    building.kind = ExportComponentKind::CesiumBuildings;
    building.textureSize = 512;
    building.followBaseElevation = true;
    building.SetBuildingChunkSizeMeters(200.);
    building.SetCesiumLodLevels(3);
    ExportSourceEntry source;
    source.id = "gis.building";
    source.name = "建筑";
    source.kind = ExportSourceKind::Gis;
    source.gisCategory = DownTool::AmapVectorRenderCategory::Building;
    building.sources.push_back(source);
    group.components = {terrain, building};
    configuration.groups.push_back(group);
    ExportTaskManager manager({}, root / "records.json");
    const auto id = manager.Enqueue(configuration);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while (std::chrono::steady_clock::now() < deadline)
    {
        const auto records = manager.GetRecords();
        const auto* record = findRecord(records, id);
        if (record && record->state != ExportTaskState::Queued &&
            record->state != ExportTaskState::Running)
        {
            const auto output = ExportTaskOutputRoot(configuration, id) / "Cesium";
            return postprocess_test::Require(record->state == ExportTaskState::Succeeded &&
                std::filesystem::exists(output / std::filesystem::u8path("Cesium 地形") /
                    "layer.json") &&
                std::filesystem::exists(output / std::filesystem::u8path("3D Tiles 建筑") /
                    "tileset.json"), "真实 Cesium 导出任务失败：" + record->error);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    manager.Cancel(id);
    return postprocess_test::Require(false, "真实 Cesium 导出任务超时");
}
} // namespace

int main(int argc, char** argv)
{
    if (argc > 1 && std::string(argv[1]) == "--baidu-vector-task")
    {
        return postprocess_test::RunGuarded([] {
            return verifyBaiduSources(postprocess_test::MakeTestRoot("baidu-vector-task"));
        });
    }
    return postprocess_test::RunGuarded(
        argc > 1 && std::string(argv[1]) == "--real-cesium-task" ? runRealCesiumTask : runTest);
}
