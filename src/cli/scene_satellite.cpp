#include "AppLog.h"
#include "RasterDownloader.h"
#include "TianDiTuMultidateDown.h"
#include "scene_layers.h"
#include "scene_output.h"
#include "scene_raster.h"
#include <GeographicLib/LocalCartesian.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <set>

namespace fs = std::filesystem;
using nlohmann::json;
using namespace DownTool;

namespace
{
using Options = std::map<std::string, std::string>;

constexpr auto usage = R"(SceneSatellite (--record export.txt | --center-lon LON --center-lat LAT)
  [--x-cm EAST --y-cm SOUTH] [--radius-m R] [--zoom Z] [--image-east-m M --image-south-m M]
  --locate | [--out image.png] [--geojson features.geojson]
  --source google|amap|baidu|tencent|bing|arcgis|tianditu|tianditu.multidate|none
           Also amap.electronic, amap.roads, baidu.electronic, tencent.electronic.
           Default google. Use none for a transparent GIS PNG. --year YYYY selects multidate imagery.
  --download-gis amap,tencent,baidu|all     Select one or more online GIS providers.
  --gis-amap FILE --gis-tencent FILE --gis-baidu FILE     Local GeoJSON per provider.
  --types all|point,road,highway,subway,green,water,building,boundary,other
           Prefix individual types with provider: to select different layers per provider.
  --color [provider:]type=#RRGGBB[AA]     Repeat for multiple color overrides.
  --cache SOURCE_DIR --gis-cache CACHE_ROOT --offline
  --out with imagery and GIS writes the original PNG plus .gis.png. --geojson alone needs no imagery.
  GIS defaults to all categories in vector/transparent/styled exports. Legacy image overlays show buildings.
)";
Options Parse(const std::vector<std::string> &args)
{
    const std::set<std::string> values{
        "--record",       "--center-lon",  "--center-lat", "--x-cm",         "--y-cm",
        "--zoom",         "--radius-m",    "--source",     "--cache",        "--out",
        "--gis-amap",     "--gis-tencent", "--gis-baidu",  "--image-east-m", "--image-south-m",
        "--download-gis", "--gis-cache",   "--types",      "--color",        "--geojson",
        "--year"};
    Options opts;
    for (size_t i = 0; i < args.size(); ++i)
    {
        const auto key = args[i];
        if (opts.contains(key) && key != "--color")
        {
            throw std::runtime_error("Duplicate argument: " + key);
        }
        if (key == "--locate" || key == "--offline")
        {
            opts[key] = "true";
        }
        else if (values.contains(key) && i + 1 < args.size() && !args[i + 1].empty() &&
                 !args[i + 1].starts_with("--"))
        {
            auto &entry = opts[key];
            if (!entry.empty())
            {
                entry += ",";
            }
            entry += args[++i];
        }
        else
        {
            throw std::runtime_error("Unknown argument or missing value: " + key);
        }
    }
    return opts;
}

double Number(const std::string &s)
{
    size_t used = 0;
    const double v = std::stod(s, &used);
    if (used != s.size() || !std::isfinite(v))
    {
        throw std::runtime_error("Invalid number: " + s);
    }
    return v;
}

LonLat Origin(const Options &opt)
{
    if (!opt.contains("--record"))
    {
        if (!opt.contains("--center-lon") || !opt.contains("--center-lat"))
        {
            throw std::runtime_error("Provide --record or both --center-lon and --center-lat");
        }
        return {Number(opt.at("--center-lon")), Number(opt.at("--center-lat"))};
    }
    if (opt.contains("--center-lon") || opt.contains("--center-lat"))
    {
        throw std::runtime_error("Choose one origin: record or longitude/latitude");
    }
    std::ifstream in(fs::u8path(opt.at("--record")), std::ios::binary);
    // 只接受转换记录中的中心字段，避免读到范围顶点。
    const std::regex field(R"(中心坐标\s*\(WGS84\)\s*:\s*([+0-9.eE-]+)\s*,\s*([+0-9.eE-]+)\s*)");
    std::string line;
    std::smatch m;
    while (std::getline(in, line))
    {
        if (std::regex_search(line, m, field))
        {
            return {Number(m[1].str()), Number(m[2].str())};
        }
    }
    throw std::runtime_error("Cannot read WGS84 origin from export record");
}

int Run(const std::vector<std::string> &args, const fs::path &binary)
{
    if (args.size() == 1 && args.front() == "--help")
    {
        std::cout << usage;
        return 0;
    }
    const auto o = Parse(args);
    const scene_gis::Layers layers(o);
    const bool raster = o.contains("--out");
    const bool vector = o.contains("--geojson");
    const bool locate = o.contains("--locate");
    const auto sourceName = o.contains("--source") ? o.at("--source") : "google";
    const bool imagery = sourceName != "none";
    const bool styled =
        vector || !imagery || o.contains("--types") || o.contains("--color") ||
        (o.contains("--download-gis") && o.at("--download-gis").find(',') != std::string::npos);
    if ((locate && (raster || vector || !layers.Empty())) || (!locate && !raster && !vector))
    {
        throw std::runtime_error("Choose --locate or provide --out and/or --geojson");
    }
    if ((styled && !locate && layers.Empty()) ||
        (o.contains("--offline") && o.contains("--download-gis")))
    {
        throw std::runtime_error("Select GIS providers with --download-gis or local --gis-PROVIDER "
                                 "files (required offline)");
    }
    if (o.contains("--color") && !raster)
    {
        throw std::runtime_error("--color requires a PNG output");
    }
    const auto origin = Origin(o);
    auto value = [&](const std::string &k, double fallback) {
        return o.contains(k) ? Number(o.at(k)) : fallback;
    };
    double x = value("--x-cm", 0) / 100, y = value("--y-cm", 0) / 100;
    const double shiftX = value("--image-east-m", 0), shiftY = value("--image-south-m", 0);
    const double radius = value("--radius-m", 40),
                 z = value("--zoom", sourceName == "google" || sourceName == "amap" ? 22 : 18);
    if (std::abs(origin.lon) > 180 || std::abs(origin.lat) > 85 || radius <= 0 || z < 1 || z > 22 ||
        z != std::floor(z))
    {
        throw std::runtime_error("Invalid origin, radius or zoom");
    }
    const auto zoom = static_cast<uint32_t>(z);
    GeographicLib::LocalCartesian frame(origin.lat, origin.lon, 0);
    auto wgs = [&](double east, double south) {
        LonLat p;
        double height;
        frame.Reverse(east, -south, 0, p.lat, p.lon, height);
        return p;
    };
    const auto center = wgs(x, y);
    std::string sourceId = imagery ? sourceName : "bing";
    if (sourceId == "amap" || sourceId.starts_with("amap."))
    {
        sourceId.replace(0, 4, "gaode");
    }
    if (sourceId.find('.') == std::string::npos)
    {
        sourceId += ".satellite";
    }
    auto source = CreateRasterDownloader(sourceId);
    if (!source)
    {
        throw std::runtime_error("Unknown raster source: " + sourceName);
    }
    auto *multidate = dynamic_cast<TianDiTuMultidateDown *>(source.get());
    if (o.contains("--year"))
    {
        if (!multidate || !std::regex_match(o.at("--year"), std::regex("[0-9]{4}")))
        {
            throw std::runtime_error("--year YYYY requires --source tianditu.multidate");
        }
        if (o.contains("--offline") && raster && !o.contains("--cache"))
        {
            throw std::runtime_error(
                "Offline historical imagery requires --cache RESOLVED_LAYER_DIR");
        }
        multidate->SetYear(o.at("--year"));
    }
    else if (multidate)
    {
        multidate->UseLatestWmtsOnly();
    }
    const bool northing = scene_raster::IsNorthing(*source);
    auto project = [&](const LonLat &p) {
        Tile tile;
        double px, py;
        if ((northing && std::abs(p.lat) > 74.) ||
            !source->TryProjectToSourceTile(p, zoom, tile, px, py))
        {
            throw std::runtime_error("Point outside satellite coverage");
        }
        // 百度瓦片行号向北递增，瓦片内部的像素仍然向下递增。
        const auto row = northing ? -tile.Y - 1 : tile.Y;
        return cv::Point2d(tile.X * 256.0 + px, row * 256.0 + py);
    };
    json meta = {{"source", sourceName},
                 {"zoom", zoom},
                 {"origin_wgs84", {origin.lon, origin.lat}},
                 {"center_wgs84", {center.lon, center.lat}},
                 {"ue_center_m", {x, y}},
                 {"radius_m", radius},
                 {"image_offset_east_south_m", {shiftX, shiftY}}};
    std::array<cv::Point2d, 4> pixels;
    const std::array<cv::Point2d, 4> signs{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
    Wgs84Ring footprint;
    int left = INT_MAX, top = INT_MAX, right = INT_MIN, bottom = INT_MIN;
    for (size_t i = 0; i < signs.size(); ++i)
    {
        const auto east = x + signs[i].x * radius, south = y + signs[i].y * radius;
        const auto geo = wgs(east, south);
        if (std::abs(geo.lon - center.lon) > 180)
        {
            throw std::runtime_error("Region crosses the date line; split the area");
        }
        footprint.push_back(geo);
        if (!raster && !locate)
        {
            continue;
        }
        const auto sampled = wgs(east + shiftX, south + shiftY);
        if (std::abs(sampled.lat) > 85.05112878 || std::abs(sampled.lon - center.lon) > 180)
        {
            throw std::runtime_error("Region crosses the Web Mercator bounds; split the area");
        }
        const auto p = project(sampled);
        if (p.x <= INT_MIN + 256. || p.y <= INT_MIN + 256. || p.x >= INT_MAX - 256. ||
            p.y >= INT_MAX - 256.)
        {
            throw std::runtime_error("Projected pixel outside supported range");
        }
        pixels[i] = p;
        left = std::min(left, static_cast<int>(std::floor(p.x)));
        top = std::min(top, static_cast<int>(std::floor(p.y)));
        right = std::max(right, static_cast<int>(std::ceil(p.x)) + 1);
        bottom = std::max(bottom, static_cast<int>(std::ceil(p.y)) + 1);
        meta["corners"].push_back({{"ue_m", {east, south}},
                                   {"wgs84", {geo.lon, geo.lat}},
                                   {"image_sample_wgs84", {sampled.lon, sampled.lat}}});
    }
    int width = 0, height = 0;
    if (raster || locate)
    {
        const int64_t spanX = static_cast<int64_t>(right) - left;
        const int64_t spanY = static_cast<int64_t>(bottom) - top;
        if (spanX > INT_MAX || spanY > INT_MAX)
        {
            throw std::runtime_error("Projected extent too large; split the area");
        }
        width = static_cast<int>(spanX);
        height = static_cast<int>(spanY);
        meta["xyz_pixel_bounds"] = {left, top, right, bottom};
        for (size_t i = 0; i < pixels.size(); ++i)
        {
            meta["corners"][i]["pixel_xy"] = {pixels[i].x - left, pixels[i].y - top};
        }
    }
    if (multidate)
    {
        meta["imagery_year"] = o.contains("--year") ? o.at("--year") : "latest";
    }
    if (locate)
    {
        std::cout << meta.dump(2) << '\n';
        return 0;
    }
    if (raster && (width <= 0 || height <= 0 || static_cast<int64_t>(width) * height > 100000000))
    {
        throw std::runtime_error("Requested image exceeds 100 megapixels; split the area");
    }
    auto cache = o.contains("--cache") ? fs::u8path(o.at("--cache"))
                                       : binary.parent_path() / fs::u8path(source->GetCachePath());
    auto toPixel = [&](const LonLat &geo) {
        double east, north, up;
        frame.Forward(geo.lat, geo.lon, 0, east, north, up);
        return project(wgs(east + shiftX, -north + shiftY)) - cv::Point2d(left, top);
    };
    scene_output::Files outputs;
    fs::path pngStage, metadataStage, overlayStage, vectorStage;
    if (raster)
    {
        auto out = fs::u8path(o.at("--out"));
        if (out.extension() != ".png")
        {
            throw std::runtime_error("--out requires a .png path");
        }
        pngStage = outputs.Stage(out);
        if (imagery && !layers.Empty())
        {
            auto overlayPath = out;
            overlayStage = outputs.Stage(overlayPath.replace_extension(".gis.png"));
        }
        metadataStage = outputs.Stage(out.replace_extension(".json"));
    }
    if (vector)
    {
        vectorStage = outputs.Stage(fs::u8path(o.at("--geojson")));
    }
    cv::Mat image;
    if (raster)
    {
        if (imagery)
        {
            source->SetZoom(zoom);
            source->SetCenterLonLat(wgs(x + shiftX, y + shiftY));
            source->SetRadius(radius * 1.5 + 1);
            image = scene_raster::Load(*source, {left, top, width, height}, cache,
                                       o.contains("--offline"));
            meta["native_tiles"] =
                (scene_raster::TileIndex(right - 1) - scene_raster::TileIndex(left) + 1) *
                (scene_raster::TileIndex(bottom - 1) - scene_raster::TileIndex(top) + 1);
            scene_output::WritePng(pngStage, image);
        }
        else
        {
            image = cv::Mat::zeros(height, width, CV_8UC4);
        }
    }
    const auto root = o.contains("--gis-cache") ? fs::u8path(o.at("--gis-cache"))
                      : o.contains("--cache")   ? cache.parent_path()
                                                : binary.parent_path() / "cache";
    if (styled)
    {
        AmapVectorDownloadOptions region;
        region.centerWgs84 = center;
        region.radiusMeters = radius * 1.5;
        region.polygonsWgs84 = {footprint};
        GisSpatialRange range;
        range.SetIncludedPolygons(region.polygonsWgs84);
        region.SetGisSpatialRange(range);
        auto selected = layers.Load(region, root);
        meta["gis_feature_count"] = selected.features.size();
        if (vector)
        {
            std::string error;
            if (!AmapVectorGeoJsonWriter::WriteFile(selected, vectorStage, error, {}, true))
            {
                throw std::runtime_error(error);
            }
        }
        if (raster)
        {
            layers.Paint(image, selected, toPixel);
            scene_output::WritePng(imagery ? overlayStage : pngStage, image);
        }
    }
    else if (!layers.Empty())
    {
        const auto annotated = layers.BuildingOverlay(image, center, radius * 1.5, root,
                                                      overlayStage.parent_path(), toPixel);
        scene_output::WritePng(overlayStage, annotated.image);
        meta["building_features"] = annotated.features;
    }
    if (raster)
    {
        scene_output::WriteJson(metadataStage, meta);
    }
    outputs.Commit();
    if (raster)
    {
        std::cout << width << " x " << height << " px, z" << zoom << ": " << o.at("--out") << '\n';
    }
    if (vector)
    {
        std::cout << meta.at("gis_feature_count") << " GIS features: " << o.at("--geojson") << '\n';
    }
    return 0;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
    // 下载器的警告和错误写在日志里；命令行不写日志文件，仍然打印到控制台。
    AppLogOptions log_options;
    log_options.SetConsoleWarnings(true);
    std::string log_error;
    InitializeAppLog(log_options, log_error);
    try
    {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i)
        {
            const auto s = fs::path(argv[i]).u8string();
            args.emplace_back(s.begin(), s.end());
        }
        return Run(args, fs::absolute(argv[0]));
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n' << usage;
        return 1;
    }
}
