#include "scene_gis.h"
#include "GCJ02GoogleDownBase.h"
#include "AmapVectorDownloader.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <opencv2/imgproc.hpp>

namespace scene_gis
{
using nlohmann::json;

DownTool::AmapVectorDownloadOptions DownloadOptions(const std::string &provider,
                                                    const DownTool::LonLat &center, double radius,
                                                    const std::filesystem::path &cache)
{
    DownTool::AmapVectorDownloadOptions options;
    options.centerWgs84 = center;
    options.radiusMeters = radius;
    options.zoom = 17;
    options.includeLabels = false;
    options.maxConcurrency = 6;
    options.SetIncludeAmapSource(provider == "amap");
    options.SetIncludeTencentSource(provider == "tencent");
    options.SetIncludeBaiduSource(provider == "baidu");
    options.rawTileCachePath = cache / std::filesystem::u8path("高德地图/gis数据/pbf缓存");
    options.SetTencentCachePath(cache / std::filesystem::u8path("腾讯地图/gis数据/vector缓存"));
    options.SetBaiduCachePath(cache / std::filesystem::u8path("百度地图/gis数据/vector缓存"));
    return options;
}

void Download(const std::string &provider, const DownTool::LonLat &center, double radius,
              const std::filesystem::path &cache, const std::filesystem::path &geojson)
{
    auto options = DownloadOptions(provider, center, radius, cache);
    options.geoJsonOutputPath = geojson;
    const auto result = DownTool::AmapVectorDownloader().DownloadGeoJson(options);
    if (!result.success)
    {
        throw std::runtime_error(provider + ": " + result.error);
    }
}

Overlay Draw(const cv::Mat &original, const std::map<std::string, std::filesystem::path> &sources,
             const std::function<cv::Point2d(const DownTool::LonLat &)> &toPixel)
{
    Overlay result;
    result.image = original.clone();
    const cv::Rect frame(0, 0, original.cols, original.rows);
    for (const auto &[name, path] : sources)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            throw std::runtime_error("Cannot read GIS file for " + name);
        }
        const auto data = json::parse(in);
        const std::string system = data.value("coordinateSystem", std::string("WGS84"));
        if (system != "WGS84" && system != "GCJ-02")
        {
            throw std::runtime_error("Unsupported GIS CRS: " + system);
        }
        const cv::Scalar colour = name == "tencent" ? cv::Scalar(35, 214, 255)
                                  : name == "amap"  ? cv::Scalar(118, 226, 76)
                                                    : cv::Scalar(211, 111, 244);
        size_t index = 0;
        for (const auto &feature : data.at("features"))
        {
            ++index;
            const auto &properties = feature.at("properties");
            if (properties.value("layer", std::string()) != "building")
            {
                continue;
            }
            const auto &geometry = feature.at("geometry");
            const std::string type = geometry.at("type");
            if (type != "Polygon" && type != "MultiPolygon")
            {
                continue;
            }
            json record = {{"source", name}, {"feature_index", index - 1}, {"crs", system}};
            for (const char *key : {"provider", "tile", "uid", "buildingIds", "updateDate"})
            {
                if (properties.contains(key))
                {
                    record[key] = properties[key];
                }
            }
            const char *field = properties.contains("height_m")    ? "height_m"
                                : properties.contains("height")    ? "height"
                                : properties.contains("heightRaw") ? "heightRaw"
                                                                   : nullptr;
            std::string label;
            if (field && properties[field].is_number())
            {
                record["height_field"] = field;
                record["height_value"] = properties[field];
                const bool metric = std::string(field) == "height_m";
                record["height_unit"] =
                    metric ? "m" : properties.value("heightUnit", std::string("provider_raw"));
                label = properties[field].dump() + (metric ? "m" : "*");
            }
            const auto &coordinates = geometry.at("coordinates");
            auto drawPolygon = [&](const json &polygon) {
                std::vector<std::vector<cv::Point>> paths;
                for (const auto &ring : polygon)
                {
                    std::vector<cv::Point> points;
                    for (const auto &vertex : ring)
                    {
                        DownTool::LonLat geo(vertex.at(0), vertex.at(1));
                        if (system == "GCJ-02")
                        {
                            geo = DownTool::GCJ02GoogleDownBase::GCJ02ToWGS84(geo);
                        }
                        const auto p = toPixel(geo);
                        points.emplace_back(cvRound(p.x), cvRound(p.y));
                    }
                    if (points.size() >= 3)
                    {
                        paths.push_back(std::move(points));
                    }
                }
                if (paths.empty() || (cv::boundingRect(paths.front()) & frame).empty())
                {
                    return;
                }
                const int pen = std::clamp(std::min(frame.width, frame.height) / 800, 1, 4);
                json rings = json::array();
                for (const auto &ring : paths)
                {
                    json pts = json::array();
                    for (const auto &p : ring)
                    {
                        pts.push_back({p.x, p.y});
                    }
                    rings.push_back(std::move(pts));
                }
                record["pixel_polygons"].push_back(std::move(rings));
                cv::polylines(result.image, paths, true, colour, pen, cv::LINE_AA);
                if (!label.empty())
                {
                    const cv::Rect box = cv::boundingRect(paths.front());
                    const cv::Point centre = box.tl() + cv::Point(box.width / 2, box.height / 2);
                    if (frame.contains(centre))
                    {
                        cv::putText(result.image, label, centre, cv::FONT_HERSHEY_SIMPLEX,
                                    .45 * pen, cv::Scalar(18, 18, 18), pen + 2, cv::LINE_AA);
                        cv::putText(result.image, label, centre, cv::FONT_HERSHEY_SIMPLEX,
                                    .45 * pen, colour, pen, cv::LINE_AA);
                    }
                }
            };
            if (type == "Polygon")
            {
                drawPolygon(coordinates);
            }
            else
            {
                for (const auto &polygon : coordinates)
                {
                    drawPolygon(polygon);
                }
            }
            if (record.contains("pixel_polygons"))
            {
                result.features.push_back(std::move(record));
            }
        }
    }
    return result;
}
} // namespace scene_gis
