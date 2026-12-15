#include "AmapVectorDownloader.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "curl/curl.h"
#include "nlohmann/json.hpp"

#include "AmapVectorDecoder.h"
#include "AppLog.h"
#include "TencentVectorDownloader.h"
#include "BaiduVectorDownloader.h"

namespace
{
    using Json = nlohmann::json;

    constexpr const char* kAmapTileAuthorizationEndpoint =
        "https://jsapi.amap.com/web_map/get_tile";
    constexpr const char* kAmapWebOrigin = "https://www.amap.com";
    constexpr const char* kAmapWebReferer = "https://www.amap.com/";

    struct HttpResponse
    {
        long statusCode = 0;
        std::string body;
        std::string contentType;
    };

    size_t WriteResponseBody(void* content, size_t size, size_t count, void* userData)
    {
        std::string* body = static_cast<std::string*>(userData);
        const size_t byteCount = size * count;
        body->append(static_cast<const char*>(content), byteCount);
        return byteCount;
    }

    std::string UrlEncode(const std::string& text)
    {
        constexpr char kHexDigits[] = "0123456789ABCDEF";
        std::string encoded;
        encoded.reserve(text.size());
        for (const unsigned char character : text)
        {
            const bool isUnreserved =
                (character >= 'A' && character <= 'Z') ||
                (character >= 'a' && character <= 'z') ||
                (character >= '0' && character <= '9') ||
                character == '-' || character == '_' || character == '.' || character == '~';
            if (isUnreserved)
            {
                encoded.push_back(static_cast<char>(character));
                continue;
            }

            encoded.push_back('%');
            encoded.push_back(kHexDigits[character >> 4]);
            encoded.push_back(kHexDigits[character & 0x0F]);
        }
        return encoded;
    }

    std::string ToLowerAscii(std::string text)
    {
        for (char& character : text)
        {
            character = static_cast<char>(
                std::tolower(static_cast<unsigned char>(character)));
        }
        return text;
    }

    bool StartsWith(const std::string& value, const std::string& prefix)
    {
        return value.size() >= prefix.size() &&
            value.compare(0, prefix.size(), prefix) == 0;
    }

    bool PerformHttpRequest(
        const std::string& url,
        const std::string* postBody,
        const std::vector<std::string>& headers,
        HttpResponse& response,
        std::string& error)
    {
        CURL* curl = curl_easy_init();
        if (curl == nullptr)
        {
            error = "无法创建高德矢量 HTTP 请求。";
            return false;
        }

        curl_slist* requestHeaders = nullptr;
        for (const std::string& header : headers)
        {
            curl_slist* nextHeaders = curl_slist_append(requestHeaders, header.c_str());
            if (nextHeaders == nullptr)
            {
                curl_slist_free_all(requestHeaders);
                curl_easy_cleanup(curl);
                error = "无法设置高德矢量 HTTP 请求头。";
                return false;
            }
            requestHeaders = nextHeaders;
        }

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteResponseBody);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, requestHeaders);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        if (postBody != nullptr)
        {
            curl_easy_setopt(curl, CURLOPT_POST, 1L);
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postBody->data());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE,
                static_cast<curl_off_t>(postBody->size()));
        }

        const CURLcode curlResult = curl_easy_perform(curl);
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.statusCode);
        char* contentType = nullptr;
        curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &contentType);
        if (contentType != nullptr)
        {
            response.contentType = contentType;
        }

        curl_slist_free_all(requestHeaders);
        curl_easy_cleanup(curl);
        if (curlResult != CURLE_OK)
        {
            error = "高德矢量 HTTP 请求失败：" +
                std::string(curl_easy_strerror(curlResult));
            return false;
        }
        return true;
    }

    std::string MakeTileId(const DownTool::AmapVectorTile& tile)
    {
        return std::to_string(tile.x) + "_" + std::to_string(tile.y) + "_" +
            std::to_string(tile.zoom);
    }

    std::filesystem::path GetRawTileCacheFilePath(
        const DownTool::AmapVectorDownloadOptions& options,
        const DownTool::AmapVectorTile& tile,
        uint32_t type)
    {
        const std::filesystem::path layerDirectory = type == 1 ?
            std::filesystem::u8path("基础图层") :
            std::filesystem::u8path("标注图层");
        return options.rawTileCachePath /
            layerDirectory /
            std::to_string(tile.zoom) /
            std::to_string(tile.x) /
            (std::to_string(tile.y) + ".pbf");
    }

    bool ReadRawTileCache(
        const std::filesystem::path& cachePath,
        std::string& envelope,
        std::string& error)
    {
        std::error_code existsError;
        if (!std::filesystem::exists(cachePath, existsError))
        {
            if (existsError)
            {
                error = "无法检查高德矢量缓存：" + existsError.message();
            }
            return false;
        }

        std::ifstream input(cachePath, std::ios::binary);
        if (!input)
        {
            error = "无法读取高德矢量缓存。";
            return false;
        }
        envelope.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        if (input.bad() || envelope.empty())
        {
            error = "高德矢量缓存为空或读取失败。";
            return false;
        }
        return true;
    }

    bool WriteRawTileCache(
        const std::filesystem::path& cachePath,
        const std::string& envelope,
        std::string& error)
    {
        std::error_code createError;
        std::filesystem::create_directories(cachePath.parent_path(), createError);
        if (createError)
        {
            error = "无法创建高德矢量缓存目录：" + createError.message();
            return false;
        }

        static std::atomic_uint64_t temporaryFileSequence = 0;
        const uint64_t temporaryFileId =
            temporaryFileSequence.fetch_add(1, std::memory_order_relaxed);
        std::filesystem::path temporaryPath = cachePath;
        temporaryPath += ".tmp." + std::to_string(temporaryFileId);
        {
            std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
            if (!output)
            {
                error = "无法写入高德矢量缓存。";
                return false;
            }
            output.write(envelope.data(), static_cast<std::streamsize>(envelope.size()));
            if (!output)
            {
                error = "高德矢量缓存写入不完整。";
                return false;
            }
        }

        std::error_code replaceError;
        std::filesystem::rename(temporaryPath, cachePath, replaceError);
        if (replaceError)
        {
            std::filesystem::remove(cachePath, replaceError);
            replaceError.clear();
            std::filesystem::rename(temporaryPath, cachePath, replaceError);
        }
        if (replaceError)
        {
            std::filesystem::remove(temporaryPath, replaceError);
            error = "无法提交高德矢量缓存：" + replaceError.message();
            return false;
        }
        return true;
    }

    // 高德对境外瓦片返回该错误码；境内外交界处的下载范围会碰到，应视为无数据而不是失败。
    constexpr std::string_view kAmapOverseaForbidden = "TILE_ACCESS_OVERSEA_FORBIDDEN";

    bool RequestSignedTileUrl(
        const DownTool::AmapVectorDownloadOptions& options,
        const DownTool::AmapVectorTile& tile,
        uint32_t type,
        std::string& signedUrl,
        bool& outsideServiceArea,
        std::string& error)
    {
        outsideServiceArea = false;
        const std::string tileJson = "[{\"id\":\"" + MakeTileId(tile) +
            "\",\"type\":" + std::to_string(type) +
            ",\"contain_range\":" + std::to_string(options.containRange) + "}]";
        const std::string postBody =
            "version=" + UrlEncode(options.webApiVersion) +
            "&pbf_version=v2&access_oversea=0&data_source=1&multi_lang=0&tiles=" +
            UrlEncode(tileJson);
        const std::string url = std::string(kAmapTileAuthorizationEndpoint) +
            "?key=" + UrlEncode(options.webApiKey);
        const std::vector<std::string> headers = {
            "Content-Type: application/x-www-form-urlencoded;charset=UTF-8",
            std::string("Origin: ") + kAmapWebOrigin,
            std::string("Referer: ") + kAmapWebReferer
        };

        HttpResponse response;
        if (!PerformHttpRequest(url, &postBody, headers, response, error))
        {
            return false;
        }
        if (response.statusCode != 200)
        {
            error = "高德矢量授权服务返回 HTTP " + std::to_string(response.statusCode) + "。";
            return false;
        }

        const Json root = Json::parse(response.body, nullptr, false);
        if (root.is_discarded() || !root.is_object())
        {
            error = "高德矢量授权服务返回了无法解析的数据。";
            return false;
        }

        const auto readString = [&root](const char* fieldName)
        {
            const auto iterator = root.find(fieldName);
            return iterator != root.end() && iterator->is_string()
                ? iterator->get<std::string>()
                : std::string{};
        };
        if (readString("status") != "1")
        {
            std::string information = readString("info");
            if (information == kAmapOverseaForbidden)
            {
                outsideServiceArea = true;
                return false;
            }
            if (information.empty())
            {
                information = readString("infocode");
            }
            error = information.empty() ?
                "高德矢量授权请求被拒绝。" : "高德矢量授权请求被拒绝：" + information;
            return false;
        }

        const auto urls = root.find("tile_urls");
        if (urls == root.end() || !urls->is_array() || urls->empty() ||
            !urls->front().is_string())
        {
            error = "高德矢量授权响应没有包含瓦片 URL。";
            return false;
        }
        signedUrl = urls->front().get<std::string>();
        if (signedUrl.empty())
        {
            error = "高德矢量授权响应包含空瓦片 URL。";
            return false;
        }
        return true;
    }

    bool DownloadTileEnvelope(
        const std::string& signedUrl,
        std::string& envelope,
        std::string& error)
    {
        const std::vector<std::string> headers = {
            std::string("Referer: ") + kAmapWebReferer
        };
        HttpResponse response;
        if (!PerformHttpRequest(signedUrl, nullptr, headers, response, error))
        {
            return false;
        }
        if (response.statusCode != 200)
        {
            error = "高德矢量瓦片下载返回 HTTP " + std::to_string(response.statusCode) + "。";
            return false;
        }
        if (!StartsWith(ToLowerAscii(response.contentType), "application/x-protobuf"))
        {
            error = "高德矢量瓦片响应不是 Protobuf 数据。";
            return false;
        }

        envelope = std::move(response.body);
        return true;
    }

    bool MergeDecodedData(
        DownTool::AmapVectorDecodedData& source,
        DownTool::AmapVectorDecodedData& target,
        const DownTool::AmapVectorDownloadOptions& options)
    {
        if (target.version.empty())
        {
            target.version = source.version;
        }
        target.status = target.status || source.status;
        target.packetCount += source.packetCount;
        for (auto& feature : source.features)
        {
            if (options.cancellationRequested && options.cancellationRequested())
            {
                return false;
            }
            if (!options.GetFeatureFilter() || options.GetFeatureFilter()(feature))
            {
                target.features.push_back(std::move(feature));
            }
        }
        source.features = std::vector<DownTool::AmapVectorFeature>{};
        return true;
    }

    // get_tile 的 type：1 为基础图层，2 为标注图层。
    constexpr uint32_t kAmapLabelTileType = 2;

    void MarkLabelOnlyLines(DownTool::AmapVectorDecodedData& decodedData)
    {
        for (DownTool::AmapVectorFeature& feature : decodedData.features)
        {
            if (feature.geometryType == DownTool::AmapVectorGeometryType::LineString)
            {
                feature.SetLabelOnly(true);
            }
        }
    }

    struct AmapVectorDownloadTask
    {
        DownTool::AmapVectorTile tile;
        uint32_t type = 0;
    };

    struct AmapVectorDownloadTaskResult
    {
        bool success = false;
        bool cacheHit = false;
        std::string error;
        DownTool::AmapVectorDecodedData decodedData;
    };

    size_t GetDownloadWorkerCount(uint32_t configuredCount, size_t taskCount)
    {
        if (taskCount == 0)
        {
            return 0;
        }
        const uint32_t hardwareCount = std::max(1u, std::thread::hardware_concurrency());
        const uint32_t requestedCount = configuredCount == 0 ? hardwareCount :
            std::min(configuredCount, hardwareCount);
        return std::min<size_t>(taskCount, std::max(1u, requestedCount));
    }

    bool DownloadAmapVectorTask(
        const DownTool::AmapVectorDownloadOptions& options,
        const AmapVectorDownloadTask& task,
        AmapVectorDownloadTaskResult& result)
    {
        std::string envelope;
        const std::filesystem::path cachePath =
            GetRawTileCacheFilePath(options, task.tile, task.type);
        bool cacheHit = false;
        std::string cacheError;
        if (options.useRawTileCache && ReadRawTileCache(cachePath, envelope, cacheError))
        {
            cacheHit = true;
        }

        DownTool::AmapVectorDecodedData tileData;
        if (cacheHit && !DownTool::AmapVectorDecoder::DecodeEnvelope(
            envelope, tileData, cacheError))
        {
            cacheHit = false;
            envelope.clear();
        }

        if (!cacheHit)
        {
            std::string signedUrl;
            bool outsideServiceArea = false;
            if (!RequestSignedTileUrl(
                    options, task.tile, task.type, signedUrl, outsideServiceArea, result.error))
            {
                if (!outsideServiceArea)
                {
                    return false;
                }
                // 境外瓦片按空瓦片处理，不写缓存，以便高德日后开放时能重新获取。
                result.success = true;
                return true;
            }
            if (!DownloadTileEnvelope(signedUrl, envelope, result.error))
            {
                return false;
            }
            if (!DownTool::AmapVectorDecoder::DecodeEnvelope(
                envelope, tileData, result.error))
            {
                return false;
            }
            if (options.useRawTileCache &&
                !WriteRawTileCache(cachePath, envelope, result.error))
            {
                return false;
            }
        }

        if (task.type == kAmapLabelTileType)
        {
            MarkLabelOnlyLines(tileData);
        }
        result.cacheHit = cacheHit;
        result.decodedData = std::move(tileData);
        result.success = true;
        return true;
    }

    bool ValidateDownloadOptions(
        const DownTool::AmapVectorDownloadOptions& options,
        std::string& error)
    {
        if (options.webApiKey.empty())
        {
            error = "下载高德矢量数据需要 Web API key。";
            return false;
        }
        if (options.webApiVersion.empty())
        {
            error = "下载高德矢量数据需要 Web JSAPI 版本。";
            return false;
        }
        if (!options.includeBaseLayers && !options.includeLabels)
        {
            error = "至少需要选择一类高德矢量图层。";
            return false;
        }
        if (options.containRange == 0 || options.containRange > 16)
        {
            error = "高德矢量 contain_range 必须介于 1 和 16 之间。";
            return false;
        }
        return true;
    }

    // 下载范围（多边形或中心半径外接矩形）作为纳入范围，叠加调用方的排除区。
    bool MakeBoundedSpatialRange(
        const DownTool::AmapVectorDownloadOptions& options,
        DownTool::GisSpatialRange& range,
        std::string& error)
    {
        range = options.GetGisSpatialRange();
        if (!range.GetIncludedPolygons().empty())
        {
            return true;
        }
        if (!options.polygonsWgs84.empty())
        {
            range.SetIncludedPolygons(options.polygonsWgs84);
            return true;
        }
        const auto bounds =
            DownTool::CalculateGeographicBounds(options.centerWgs84, options.radiusMeters);
        if (!bounds)
        {
            error = "GIS 下载范围无效。";
            return false;
        }
        range.SetIncludedPolygons(
            {{{bounds->west, bounds->south}, {bounds->east, bounds->south},
              {bounds->east, bounds->north}, {bounds->west, bounds->north}}});
        return true;
    }

    uint32_t MainDataZoom(
        const DownTool::AmapVectorDownloadOptions& options, DownTool::VectorDataSource source)
    {
        switch (source)
        {
        case DownTool::VectorDataSource::Tencent:
            return options.GetTencentDataZoom();
        case DownTool::VectorDataSource::Baidu:
            return options.GetBaiduDataZoom();
        default:
            return DownTool::AmapVectorTileGrid::ResolveDataZoom(options.zoom);
        }
    }

    // 高德按显示层级请求，取一个映射到目标 PBF 数据层级的显示层级。
    uint32_t AmapDisplayZoomForDataZoom(uint32_t dataZoom)
    {
        switch (dataZoom)
        {
        case 3:
            return 4;
        case 12:
            return 13;
        case 14:
            return 15;
        default:
            return dataZoom;
        }
    }

    bool IsSelectedSource(
        const DownTool::AmapVectorDownloadOptions& options, DownTool::VectorDataSource source)
    {
        switch (source)
        {
        case DownTool::VectorDataSource::Tencent:
            return options.GetIncludeTencentSource();
        case DownTool::VectorDataSource::Baidu:
            return options.GetIncludeBaiduSource();
        case DownTool::VectorDataSource::Amap:
            return options.GetIncludeAmapSource();
        default:
            return false;
        }
    }
}

DownTool::AmapVectorDownloadResult DownTool::AmapVectorDownloader::Download(
    const AmapVectorDownloadOptions& options) const
{
    AmapVectorDownloadResult result;
    if (!options.GetIncludeAmapSource())
    {
        return DownloadTiles(options, {});
    }
    if (!ValidateDownloadOptions(options, result.error))
    {
        return result;
    }

    std::vector<AmapVectorTile> selectedTiles;
    try
    {
        const uint32_t dataZoom = AmapVectorTileGrid::ResolveDataZoom(options.zoom);
        selectedTiles = options.polygonsWgs84.empty() ?
            AmapVectorTileGrid::SelectTilesForWgs84Radius(
                options.centerWgs84,
                options.radiusMeters,
                dataZoom) :
            AmapVectorTileGrid::SelectTilesForWgs84Polygons(
                options.polygonsWgs84,
                dataZoom);
    }
    catch (const std::exception& exception)
    {
        result.error = exception.what();
        return result;
    }

    return DownloadTiles(options, std::move(selectedTiles));
}

DownTool::AmapVectorDownloadResult DownTool::AmapVectorDownloader::DownloadTiles(
    const AmapVectorDownloadOptions& options,
    std::vector<AmapVectorTile> selectedTiles) const
{
    if (!options.GetAdministrativeLabelLevels().empty())
    {
        return DownloadWithAdministrativeLabels(options, std::move(selectedTiles));
    }
    if (!options.GetShapefiles().empty() || options.GetIncludeTencentSource() ||
        options.GetIncludeBaiduSource())
    {
        return DownloadWithSources(options, std::move(selectedTiles));
    }
    AmapVectorDownloadResult result;
    if (!ValidateDownloadOptions(options, result.error))
    {
        return result;
    }
    if (selectedTiles.empty())
    {
        result.error = "高德 GIS 下载范围没有包含矢量瓦片。";
        return result;
    }
    result.selectedTiles = std::move(selectedTiles);

    std::vector<uint32_t> tileTypes;
    if (options.includeBaseLayers)
    {
        tileTypes.push_back(1);
    }
    if (options.includeLabels)
    {
        tileTypes.push_back(kAmapLabelTileType);
    }

    std::vector<AmapVectorDownloadTask> tasks;
    tasks.reserve(result.selectedTiles.size() * tileTypes.size());
    for (const AmapVectorTile& tile : result.selectedTiles)
    {
        if (options.cancellationRequested && options.cancellationRequested())
        {
            result.error = "高德 GIS 矢量任务已取消。";
            return result;
        }
        for (const uint32_t type : tileTypes)
        {
            tasks.push_back({ tile, type });
        }
    }

    std::vector<AmapVectorDownloadTaskResult> taskResults(tasks.size());
    std::atomic_size_t nextTaskIndex = 0;
    std::atomic_bool cancellationRequested = false;
    std::mutex progressMutex;
    std::mutex errorMutex;
    size_t completedTaskCount = 0;
    size_t cacheHitCount = 0;
    size_t downloadedTaskCount = 0;
    size_t failedTaskCount = 0;
    std::string firstError;

    const auto setFirstError = [&](std::string error)
    {
        cancellationRequested.store(true, std::memory_order_relaxed);
        std::lock_guard<std::mutex> errorLock(errorMutex);
        if (firstError.empty())
        {
            firstError = std::move(error);
        }
    };

    const auto reportProgress = [&](bool cacheHit, bool downloaded, bool failed)
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        ++completedTaskCount;
        cacheHitCount += cacheHit ? 1 : 0;
        downloadedTaskCount += downloaded ? 1 : 0;
        failedTaskCount += failed ? 1 : 0;
        if (options.progressCallback)
        {
            try
            {
                options.progressCallback({
                    completedTaskCount,
                    tasks.size(),
                    cacheHitCount,
                    downloadedTaskCount,
                    failedTaskCount });
            }
            catch (const std::exception& exception)
            {
                setFirstError("高德 GIS 下载进度回调异常：" + std::string(exception.what()));
            }
            catch (...)
            {
                setFirstError("高德 GIS 下载进度回调发生未知异常。");
            }
        }
    };

    if (options.progressCallback)
    {
        try
        {
            options.progressCallback({ 0, tasks.size(), 0, 0, 0 });
        }
        catch (const std::exception& exception)
        {
            setFirstError("高德 GIS 下载进度回调异常：" + std::string(exception.what()));
        }
        catch (...)
        {
            setFirstError("高德 GIS 下载进度回调发生未知异常。");
        }
    }

    if (cancellationRequested.load(std::memory_order_relaxed))
    {
        result.error = firstError;
        return result;
    }

    const size_t workerCount = GetDownloadWorkerCount(options.maxConcurrency, tasks.size());
    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    try
    {
        for (size_t workerIndex = 0; workerIndex < workerCount; ++workerIndex)
        {
            workers.emplace_back(
                [&]()
                {
                    while (!cancellationRequested.load(std::memory_order_relaxed) &&
                           (!options.cancellationRequested ||
                            !options.cancellationRequested()))
                    {
                        const size_t taskIndex =
                            nextTaskIndex.fetch_add(1, std::memory_order_relaxed);
                        if (taskIndex >= tasks.size())
                        {
                            return;
                        }

                        AmapVectorDownloadTaskResult& taskResult = taskResults[taskIndex];
                        const bool success = DownloadAmapVectorTask(
                            options, tasks[taskIndex], taskResult);
                        if (!success)
                        {
                            // 首个失败会让其余线程停止领取任务，这里只会记下少数几条。
                            const DownTool::AmapVectorTile& tile = tasks[taskIndex].tile;
                            DownTool::GetLogger("Gis")->warn(
                                "高德 GIS 瓦片 z{} ({}, {}) 类型 {} 下载失败：{}", tile.zoom, tile.x,
                                tile.y, tasks[taskIndex].type, taskResult.error);
                            setFirstError(taskResult.error);
                        }
                        reportProgress(
                            taskResult.cacheHit,
                            success && !taskResult.cacheHit,
                            !success);
                    }
                });
        }
    }
    catch (const std::exception& exception)
    {
        setFirstError("无法创建高德 GIS 下载线程：" + std::string(exception.what()));
    }
    catch (...)
    {
        setFirstError("无法创建高德 GIS 下载线程。");
    }
    for (std::thread& worker : workers)
    {
        worker.join();
    }

    if (options.cancellationRequested && options.cancellationRequested())
    {
        result.error = "高德 GIS 矢量任务已取消。";
        return result;
    }

    if (cancellationRequested.load(std::memory_order_relaxed))
    {
        result.error = firstError.empty() ? "高德 GIS 矢量任务失败。" : firstError;
        return result;
    }

    AmapVectorDecodedData decodedData;
    try
    {
        if (!options.GetFeatureFilter())
        {
            size_t featureCount = 0;
            for (const auto& taskResult : taskResults)
            {
                featureCount += taskResult.decodedData.features.size();
            }
            decodedData.features.reserve(featureCount);
        }
        for (size_t taskIndex = 0; taskIndex < taskResults.size(); ++taskIndex)
        {
            if (options.GetProcessingProgressCallback())
            {
                options.GetProcessingProgressCallback()(
                    {GisProcessingStage::Merge, taskIndex, taskResults.size()});
            }
            auto& taskResult = taskResults[taskIndex];
            if (!taskResult.success)
            {
                result.error = taskResult.error.empty() ? "高德 GIS 矢量任务失败。" :
                    taskResult.error;
                return result;
            }
            if (taskResult.cacheHit)
            {
                result.cachedPacketCount += taskResult.decodedData.packetCount;
                ++result.cachedTaskCount;
            }
            else
            {
                ++result.downloadedTaskCount;
            }
            if (!MergeDecodedData(taskResult.decodedData, decodedData, options))
            {
                result.error = "高德 GIS 矢量任务已取消。";
                return result;
            }
        }
        if (options.GetProcessingProgressCallback())
        {
            options.GetProcessingProgressCallback()(
                {GisProcessingStage::Merge, taskResults.size(), taskResults.size()});
        }
    }
    catch (const std::exception& exception)
    {
        result.error = "高德 GIS 要素合并失败：" + std::string(exception.what());
        return result;
    }
    catch (...)
    {
        result.error = "高德 GIS 要素合并发生未知异常。";
        return result;
    }

    if (!ApplyGisSpatialFilter(
            decodedData, options.GetGisSpatialRange(), result.error,
            options.cancellationRequested, options.GetProcessingProgressCallback()))
    {
        return result;
    }
    result.downloadedPacketCount = decodedData.packetCount;
    result.featureCount = static_cast<uint32_t>(decodedData.features.size());
    result.decodedData = std::move(decodedData);
    result.success = true;
    return result;
}

DownTool::AmapVectorDownloadResult DownTool::AmapVectorDownloader::DownloadWithAdministrativeLabels(
    const AmapVectorDownloadOptions& options, std::vector<AmapVectorTile> selectedTiles) const
{
    struct ProviderPlan
    {
        AdministrativeLevels mainLevels;
        std::vector<AdministrativeLabelSupplement> supplements;
    };
    std::map<VectorDataSource, ProviderPlan> plans;
    for (const auto& [source, levels] : options.GetAdministrativeLabelLevels())
    {
        if (!IsSelectedSource(options, source))
        {
            continue;
        }
        const uint32_t mainZoom = MainDataZoom(options, source);
        ProviderPlan plan;
        for (const AdministrativeLevel level : levels)
        {
            if (ResolveAdministrativeLabelDataZoom(source, level, mainZoom) == mainZoom)
            {
                plan.mainLevels.insert(level);
            }
        }
        plan.supplements = PlanAdministrativeLabelSupplements(source, levels, mainZoom);
        plans.emplace(source, std::move(plan));
    }

    // 主数据只保留在当前层级读取的等级；其余等级由补充下载提供，避免同一地名出现两次。
    auto base = options;
    base.SetAdministrativeLabelLevels({});
    const auto callerFilter = options.GetFeatureFilter();
    base.SetFeatureFilter([callerFilter, plans](const AmapVectorFeature& feature)
    {
        if (callerFilter && !callerFilter(feature))
        {
            return false;
        }
        const auto plan = plans.find(feature.GetDataSource());
        if (plan == plans.end())
        {
            return true;
        }
        const std::optional<AdministrativeLevel> level = ClassifyAdministrativeLabel(feature);
        return !level || plan->second.mainLevels.contains(*level);
    });
    AmapVectorDownloadResult result = DownloadTiles(base, std::move(selectedTiles));
    if (!result.success)
    {
        return result;
    }

    GisSpatialRange boundedRange;
    if (!MakeBoundedSpatialRange(options, boundedRange, result.error))
    {
        result.success = false;
        return result;
    }
    for (const auto& [source, plan] : plans)
    {
        for (const AdministrativeLabelSupplement& supplement : plan.supplements)
        {
            auto extra = base;
            extra.SetShapefiles({});
            extra.SetIncludeAmapSource(source == VectorDataSource::Amap);
            extra.SetIncludeTencentSource(source == VectorDataSource::Tencent);
            extra.SetIncludeBaiduSource(source == VectorDataSource::Baidu);
            // 高德行政地名只在标注图层；腾讯、百度的地名点分布在基础图层和文字图层。
            extra.includeBaseLayers = source != VectorDataSource::Amap;
            extra.includeLabels = true;
            extra.progressCallback = {};
            extra.SetProcessingProgressCallback({});
            if (source == VectorDataSource::Amap)
            {
                extra.zoom = AmapDisplayZoomForDataZoom(supplement.dataZoom);
            }
            else if (source == VectorDataSource::Tencent)
            {
                extra.SetTencentDataZoom(supplement.dataZoom);
            }
            else
            {
                extra.SetBaiduDataZoom(supplement.dataZoom);
            }
            const AdministrativeLevels levels = supplement.levels;
            extra.SetFeatureFilter([callerFilter, levels](const AmapVectorFeature& feature)
            {
                const std::optional<AdministrativeLevel> level = ClassifyAdministrativeLabel(feature);
                return level && levels.contains(*level) && (!callerFilter || callerFilter(feature));
            });
            AmapVectorDownloadResult supplemental = Download(extra);
            if (!supplemental.success)
            {
                result.success = false;
                result.error = "补充下载行政地名失败：" + supplemental.error;
                return result;
            }
            // 低层级瓦片覆盖范围很大，只保留下载范围内的地名。
            if (!ApplyGisSpatialFilter(supplemental.decodedData, boundedRange, result.error,
                                       options.cancellationRequested))
            {
                result.success = false;
                return result;
            }
            result.cachedPacketCount += supplemental.cachedPacketCount;
            result.downloadedPacketCount += supplemental.downloadedPacketCount;
            result.cachedTaskCount += supplemental.cachedTaskCount;
            result.downloadedTaskCount += supplemental.downloadedTaskCount;
            result.decodedData.features.insert(
                result.decodedData.features.end(),
                std::make_move_iterator(supplemental.decodedData.features.begin()),
                std::make_move_iterator(supplemental.decodedData.features.end()));
        }
    }

    // 选中的行政地名不受原始样式的显示层级限制，任意导出层级都绘制。
    for (AmapVectorFeature& feature : result.decodedData.features)
    {
        if (plans.contains(feature.GetDataSource()) && ClassifyAdministrativeLabel(feature))
        {
            feature.minZoom = 0;
            feature.maxZoom = 0;
        }
    }
    result.featureCount = static_cast<uint32_t>(result.decodedData.features.size());
    return result;
}

DownTool::AmapVectorDownloadResult DownTool::AmapVectorDownloader::DownloadWithSources(
    const AmapVectorDownloadOptions& options, std::vector<AmapVectorTile> selectedTiles) const
{
    AmapVectorDownloadResult result;
    if (options.GetIncludeAmapSource())
    {
        auto remote = options;
        remote.SetShapefiles({});
        remote.SetIncludeTencentSource(false);
        remote.SetIncludeBaiduSource(false);
        result = DownloadTiles(remote, std::move(selectedTiles));
        if (!result.success)
        {
            return result;
        }
    }
    result.success = false;
    if (options.GetIncludeTencentSource())
    {
        auto remote = options;
        remote.SetShapefiles({});
        auto tencent = TencentVectorDownloader().Download(remote);
        if (!tencent.success)
        {
            return tencent;
        }
        result.selectedTiles.insert(result.selectedTiles.end(),
            tencent.selectedTiles.begin(), tencent.selectedTiles.end());
        result.cachedPacketCount += tencent.cachedPacketCount;
        result.downloadedPacketCount += tencent.downloadedPacketCount;
        result.cachedTaskCount += tencent.cachedTaskCount;
        result.downloadedTaskCount += tencent.downloadedTaskCount;
        result.decodedData.packetCount += tencent.decodedData.packetCount;
        result.decodedData.features.insert(result.decodedData.features.end(),
            std::make_move_iterator(tencent.decodedData.features.begin()),
            std::make_move_iterator(tencent.decodedData.features.end()));
        result.decodedData.version += options.GetIncludeAmapSource() ? " + Tencent 405" : "Tencent 405";
    }
    if (options.GetIncludeBaiduSource())
    {
        auto baidu = BaiduVectorDownloader().Download(options);
        if (!baidu.success)
        {
            return baidu;
        }
        result.cachedPacketCount += baidu.cachedPacketCount;
        result.downloadedPacketCount += baidu.downloadedPacketCount;
        result.cachedTaskCount += baidu.cachedTaskCount;
        result.downloadedTaskCount += baidu.downloadedTaskCount;
        result.decodedData.packetCount += baidu.decodedData.packetCount;
        result.decodedData.features.insert(result.decodedData.features.end(),
            std::make_move_iterator(baidu.decodedData.features.begin()),
            std::make_move_iterator(baidu.decodedData.features.end()));
        result.decodedData.version +=
            result.decodedData.version.empty() ? baidu.decodedData.version :
                " + " + baidu.decodedData.version;
    }
    GisSpatialRange localRange;
    if (!options.GetShapefiles().empty() &&
        !MakeBoundedSpatialRange(options, localRange, result.error))
    {
        result.error = "本地 SHP 导出范围无效。";
        return result;
    }
    for (const auto& source : options.GetShapefiles())
    {
        AmapVectorDecodedData imported;
        if (!Wgs84ShapefileReader::Read(
                source, imported, result.error, options.cancellationRequested,
                [&options](size_t completed, size_t total)
                {
                    if (options.GetProcessingProgressCallback())
                    {
                        options.GetProcessingProgressCallback()(
                            {GisProcessingStage::Merge, completed, total});
                    }
                }))
        {
            return result;
        }
        if (options.GetFeatureFilter())
        {
            std::erase_if(imported.features, [&options](const auto& feature)
                          { return !options.GetFeatureFilter()(feature); });
        }
        if (options.cancellationRequested && options.cancellationRequested())
        {
            result.error = "SHP 导入已取消。";
            return result;
        }
        if (!ApplyGisSpatialFilter(imported, localRange, result.error,
                                  options.cancellationRequested,
                                  options.GetProcessingProgressCallback()))
        {
            return result;
        }
        result.decodedData.features.insert(
            result.decodedData.features.end(),
            std::make_move_iterator(imported.features.begin()),
            std::make_move_iterator(imported.features.end()));
    }
    result.decodedData.status = true;
    if (!options.GetIncludeAmapSource() && !options.GetIncludeTencentSource() &&
        !options.GetIncludeBaiduSource())
    {
        result.decodedData.version = "WGS84 SHP";
    }
    result.featureCount = static_cast<uint32_t>(result.decodedData.features.size());
    result.success = true;
    return result;
}

DownTool::AmapVectorDownloadResult DownTool::AmapVectorDownloader::DownloadGeoJson(
    const AmapVectorDownloadOptions& options) const
{
    AmapVectorDownloadResult result;
    if (options.geoJsonOutputPath.empty())
    {
        result.error = "下载高德矢量数据需要 GeoJSON 输出路径。";
        return result;
    }

    result = Download(options);
    if (!result.success)
    {
        return result;
    }
    if (!AmapVectorGeoJsonWriter::WriteFile(
        result.decodedData, options.geoJsonOutputPath, result.error,
        options.cancellationRequested))
    {
        result.success = false;
    }
    return result;
}
