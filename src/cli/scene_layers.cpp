#include "scene_layers.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include <opencv2/imgproc.hpp>

#include "gis_style.h"
#include "scene_gis.h"

namespace scene_gis
{
namespace
{
using namespace DownTool;
using Json = nlohmann::json;
using Geometry = AmapVectorGeometryType;
using Category = AmapVectorRenderCategory;
constexpr std::array<std::string_view, 3> kProviders{"amap", "tencent", "baidu"};

std::vector<std::string> Split(const std::string &text)
{
    std::vector<std::string> result;
    size_t start = 0;
    while (true)
    {
        const auto end = text.find(',', start);
        auto token = text.substr(start, end - start);
        if (token.empty())
        {
            throw std::runtime_error("Empty GIS selection");
        }
        result.push_back(std::move(token));
        if (end == std::string::npos)
        {
            return result;
        }
        start = end + 1;
    }
}

std::pair<std::string, std::string> Selector(const std::string &token)
{
    const auto colon = token.find(':');
    if (colon == std::string::npos)
    {
        return {"", token};
    }
    if (colon == 0)
    {
        throw std::runtime_error("Missing provider in GIS selection: " + token);
    }
    return {token.substr(0, colon), token.substr(colon + 1)};
}

AmapVectorCoordinate Coordinate(const Json &position)
{
    const double x = position.at(0), y = position.at(1);
    if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 180 || std::abs(y) > 90)
    {
        throw std::runtime_error("Invalid GIS longitude or latitude");
    }
    return {x, y};
}

void AddPart(AmapVectorFeature &feature, const Json &positions)
{
    auto &part = feature.geometryParts.emplace_back();
    for (const auto &p : positions)
    {
        part.push_back(Coordinate(p));
    }
    if (part.empty())
    {
        feature.geometryParts.pop_back();
    }
}

void ReadGeometry(AmapVectorFeature &feature, const Json &geometry)
{
    const auto &c = geometry.at("coordinates");
    const auto type = geometry.at("type").get<std::string>();
    if (type == "Point" || type == "MultiPoint")
    {
        feature.geometryType = Geometry::Point;
        if (type == "Point")
        {
            feature.geometryParts = {{Coordinate(c)}};
        }
        else
        {
            AddPart(feature, c);
        }
    }
    else if (type == "LineString")
    {
        feature.geometryType = Geometry::LineString;
        AddPart(feature, c);
    }
    else if (type == "MultiLineString" || type == "Polygon")
    {
        feature.geometryType = type == "Polygon" ? Geometry::Polygon : Geometry::LineString;
        for (const auto &part : c)
        {
            AddPart(feature, part);
        }
    }
    else if (type == "MultiPolygon")
    {
        feature.geometryType = Geometry::Polygon;
        for (const auto &polygon : c)
        {
            for (const auto &ring : polygon)
            {
                AddPart(feature, ring);
            }
        }
    }
    else
    {
        throw std::runtime_error("Unsupported GIS geometry: " + type);
    }
}

AmapVectorDecodedData ReadLocal(const std::filesystem::path &path, const std::string &provider)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        throw std::runtime_error("Cannot read GIS file for " + provider);
    }
    const auto collection = Json::parse(in);
    const auto system = collection.value("coordinateSystem", std::string("WGS84"));
    if (collection.at("type") != "FeatureCollection" || !collection.at("features").is_array() ||
        (system != "WGS84" && system != "GCJ-02"))
    {
        throw std::runtime_error("Expected WGS84 or GCJ-02 FeatureCollection for " + provider);
    }
    const auto source = provider == "amap"    ? VectorDataSource::Amap
                        : provider == "baidu" ? VectorDataSource::Baidu
                                              : VectorDataSource::Tencent;
    AmapVectorDecodedData result;
    for (const auto &item : collection.at("features"))
    {
        if (item.at("geometry").is_null())
        {
            continue;
        }
        AmapVectorFeature feature;
        feature.SetDataSource(source);
        feature.SetCoordinateSystem(system == "WGS84" ? VectorCoordinateSystem::Wgs84
                                                      : VectorCoordinateSystem::Gcj02);
        const auto properties =
            item.at("properties").is_null() ? Json::object() : item.at("properties");
        feature.SetSourceProperties(properties);
        feature.layerName = properties.value("layer", std::string());
        feature.mainKey = properties.value("mainKey", 0u);
        feature.subKey = properties.value("subKey", 0u);
        for (const auto &name : properties.value("names", Json::array()))
        {
            if (name.is_object())
            {
                feature.names.push_back(
                    {name.value("text", std::string()), name.value("language", std::string())});
            }
        }
        ReadGeometry(feature, item.at("geometry"));
        if (!feature.geometryParts.empty())
        {
            result.features.push_back(std::move(feature));
        }
    }
    return result;
}

void PaintFeature(cv::Mat &canvas, const AmapVectorFeature &feature, const AmapVectorColor &color,
                  const PixelProjection &project)
{
    std::vector<std::vector<cv::Point>> paths;
    cv::Rect bounds;
    for (const auto &part : feature.geometryParts)
    {
        if (part.empty())
        {
            continue;
        }
        auto &path = paths.emplace_back();
        for (const auto &coord : part)
        {
            path.emplace_back(project(VectorCoordinateWgs84(feature, coord)));
        }
        bounds |= cv::boundingRect(path);
    }
    bounds += cv::Size(8, 8);
    bounds -= cv::Point(4, 4);
    bounds &= cv::Rect(0, 0, canvas.cols, canvas.rows);
    if (paths.empty() || bounds.empty() || color.alpha == 0)
    {
        return;
    }
    cv::Mat mask(bounds.size(), CV_8U, cv::Scalar(0));
    for (auto &path : paths)
    {
        for (auto &p : path)
        {
            p -= bounds.tl();
        }
    }
    if (feature.geometryType == Geometry::Polygon)
    {
        cv::fillPoly(mask, paths, cv::Scalar(255), cv::LINE_AA);
    }
    else if (feature.geometryType == Geometry::LineString)
    {
        cv::polylines(mask, paths, false, cv::Scalar(255), 2, cv::LINE_AA);
    }
    else
    {
        for (const auto &path : paths)
        {
            for (auto p : path)
            {
                cv::circle(mask, p, 3, cv::Scalar(255), cv::FILLED, cv::LINE_AA);
            }
        }
    }

    // PNG 采用直通 alpha。透明的纯 GIS 底图与不透明的卫星底图共用同一叠加公式。
    const cv::Vec3b rgb(color.blue, color.green, color.red);
    auto region = canvas(bounds);
    for (int y = 0; y < mask.rows; ++y)
    {
        auto *row = region.ptr<cv::Vec4b>(y);
        const auto *coverage = mask.ptr<uint8_t>(y);
        for (int x = 0; x < mask.cols; ++x)
        {
            if (coverage[x] == 0)
            {
                continue;
            }
            const double alpha = coverage[x] * color.alpha / 65025.;
            const double background = row[x][3] / 255. * (1. - alpha);
            const double combined = alpha + background;
            for (int channel = 0; channel < 3; ++channel)
            {
                row[x][channel] = cv::saturate_cast<uint8_t>(
                    (rgb[channel] * alpha + row[x][channel] * background) / combined);
            }
            row[x][3] = cv::saturate_cast<uint8_t>(combined * 255.);
        }
    }
}
} // namespace

Layers::Layers(const Options &options)
{
    for (const std::string_view provider : kProviders)
    {
        const std::string name(provider);
        if (const auto it = options.find("--gis-" + name); it != options.end())
        {
            sources_.emplace(name, std::filesystem::u8path(it->second));
        }
    }
    if (const auto it = options.find("--download-gis"); it != options.end())
    {
        const auto names = it->second == "all"
                               ? std::vector<std::string>{"amap", "tencent", "baidu"}
                               : Split(it->second);
        for (const auto &name : names)
        {
            if (std::ranges::find(kProviders, name) == kProviders.end() ||
                !sources_.emplace(name, std::filesystem::path()).second)
            {
                throw std::runtime_error("Unknown or duplicate GIS provider: " + name);
            }
        }
    }
    for (const std::string key : {"--types", "--color"})
    {
        if (!options.contains(key))
        {
            continue;
        }
        for (const auto &token : Split(options.at(key)))
        {
            const auto [provider, selection] = Selector(token);
            if (!provider.empty() && !sources_.contains(provider))
            {
                throw std::runtime_error("GIS provider was not selected: " + provider);
            }
            Category category;
            if (key == "--types" && gis_style::ParseCategory(selection, category))
            {
                categories_[provider].insert(category);
                continue;
            }
            Color color;
            if (key == "--color" && gis_style::ParseColorOverride(selection, category, color) &&
                colors_.emplace(std::make_pair(provider, category), color).second)
            {
                continue;
            }
            throw std::runtime_error("Invalid or duplicate " + key + ": " + token);
        }
    }
}

bool Layers::Includes(const std::string &provider, Category category) const
{
    if (categories_.empty())
    {
        return true;
    }
    for (const auto &key : {std::string(), provider})
    {
        const auto it = categories_.find(key);
        if (it != categories_.end() &&
            (it->second.contains(Category::All) || it->second.contains(category)))
        {
            return true;
        }
    }
    return false;
}

AmapVectorDecodedData Layers::Load(const AmapVectorDownloadOptions &region,
                                   const std::filesystem::path &cache) const
{
    AmapVectorDecodedData result;
    for (const auto &[provider, path] : sources_)
    {
        auto include = [&](const AmapVectorFeature &feature) {
            return Includes(provider, ClassifyAmapVectorFeature(feature));
        };
        AmapVectorDecodedData selected;
        if (path.empty())
        {
            auto request =
                DownloadOptions(provider, region.centerWgs84, region.radiusMeters, cache);
            request.includeLabels = true;
            request.polygonsWgs84 = region.polygonsWgs84;
            request.SetGisSpatialRange(region.GetGisSpatialRange());
            request.SetFeatureFilter(include);
            auto download = AmapVectorDownloader().Download(request);
            if (!download.success)
            {
                throw std::runtime_error(provider + ": " + download.error);
            }
            selected = std::move(download.decodedData);
        }
        else
        {
            selected = ReadLocal(path, provider);
            std::erase_if(selected.features,
                          [&](const auto &feature) { return !include(feature); });
            std::string error;
            if (!ApplyGisSpatialFilter(selected, region.GetGisSpatialRange(), error))
            {
                throw std::runtime_error(provider + ": " + error);
            }
        }
        for (auto &feature : selected.features)
        {
            auto properties = feature.GetSourceProperties();
            properties["provider"] = provider;
            properties["gis_category"] =
                gis_style::CategoryName(ClassifyAmapVectorFeature(feature));
            feature.SetSourceProperties(properties);
            result.features.push_back(std::move(feature));
        }
    }
    return result;
}

Overlay Layers::BuildingOverlay(const cv::Mat &image, const LonLat &center, double radius,
                                const std::filesystem::path &cache,
                                const std::filesystem::path &stage,
                                const PixelProjection &project) const
{
    auto sources = sources_;
    for (auto &[provider, file] : sources)
    {
        if (file.empty())
        {
            file = stage / (provider + ".geojson");
            Download(provider, center, radius, cache, file);
        }
    }
    cv::Mat bgr;
    cv::cvtColor(image, bgr, cv::COLOR_BGRA2BGR);
    return Draw(bgr, sources, project);
}

void Layers::Paint(cv::Mat &canvas, const AmapVectorDecodedData &features,
                   const PixelProjection &project) const
{
    for (const auto geometry : {Geometry::Polygon, Geometry::LineString, Geometry::Point})
    {
        for (const auto &feature : features.features)
        {
            if (feature.geometryType != geometry)
            {
                continue;
            }
            const auto category = ClassifyAmapVectorFeature(feature);
            const auto provider = feature.GetSourceProperties().at("provider").get<std::string>();
            auto it = colors_.find({provider, category});
            if (it == colors_.end())
            {
                it = colors_.find({"", category});
            }
            PaintFeature(canvas, feature,
                         it == colors_.end() ? GetDefaultAmapVectorRenderColor(category)
                                             : it->second,
                         project);
        }
    }
}
} // namespace scene_gis
