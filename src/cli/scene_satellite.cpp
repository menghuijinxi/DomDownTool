#include "GoogleDown.h"
#include "GaoDeDown.h"
#include "scene_gis.h"
#include <GeographicLib/LocalCartesian.hpp>
#include <nlohmann/json.hpp>
#include <opencv2/imgcodecs.hpp>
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

const char *usage = "SceneSatellite (--record export.txt | --center-lon LON --center-lat LAT) "
                    "[--x-cm EAST --y-cm SOUTH] [--radius-m R] [--zoom 22] "
                    "[--source google|amap] [--cache NATIVE_SOURCE_DIR] "
                    "(--out satellite.png | --locate) [--offline] [--gis-amap file.geojson] "
                    "[--gis-tencent file.geojson] [--gis-baidu file.geojson] "
                    "[--download-gis all|amap|tencent|baidu] [--gis-cache CACHE_ROOT] "
                    "[--image-east-m M --image-south-m M]\n";

Options Parse(const std::vector<std::string> &args)
{
    const std::set<std::string> values{
        "--record",       "--center-lon",  "--center-lat", "--x-cm",         "--y-cm",
        "--zoom",         "--radius-m",    "--source",     "--cache",        "--out",
        "--gis-amap",     "--gis-tencent", "--gis-baidu",  "--image-east-m", "--image-south-m",
        "--download-gis", "--gis-cache"};
    Options opts;
    for (size_t i = 0; i < args.size(); ++i)
    {
        const auto key = args[i];
        if (opts.contains(key))
        {
            throw std::runtime_error("Duplicate argument: " + key);
        }
        if (key == "--locate" || key == "--offline")
        {
            opts[key] = "true";
        }
        else if (values.contains(key) && i + 1 < args.size() && !args[i + 1].starts_with("--"))
        {
            opts[key] = args[++i];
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

cv::Mat ReadTile(const fs::path &p)
{
    std::ifstream file(p, std::ios::binary);
    if (!file)
    {
        return {};
    }
    std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(file), {}};
    if (bytes.empty())
    {
        return {};
    }
    cv::Mat tile = cv::imdecode(bytes, cv::IMREAD_COLOR);
    return tile.size() == cv::Size(256, 256) ? tile : cv::Mat{};
}

void Publish(const fs::path &out, const cv::Mat &image, const json &metadata,
             const scene_gis::Overlay &overlay)
{
    if (out.extension() != ".png")
    {
        throw std::runtime_error("--out requires a .png path");
    }
    auto side = out;
    side.replace_extension(".json");
    auto annotated = out;
    annotated.replace_extension(".gis.png");
    auto stage = out;
    stage += ".partial";
    if (out.has_parent_path())
    {
        fs::create_directories(out.parent_path());
    }
    if (!fs::create_directory(stage))
    {
        throw std::runtime_error("Output is already in progress");
    }
    bool publishedSide = false;
    bool publishedOverlay = false;
    try
    {
        if (fs::exists(out) || fs::exists(side) ||
            (!overlay.image.empty() && fs::exists(annotated)))
        {
            throw std::runtime_error("Output already exists");
        }
        std::vector<unsigned char> encoded;
        if (!cv::imencode(".png", image, encoded))
        {
            throw std::runtime_error("PNG encode failed");
        }
        std::ofstream png(stage / "image", std::ios::binary);
        png.exceptions(std::ios::badbit | std::ios::failbit);
        png.write(reinterpret_cast<const char *>(encoded.data()), encoded.size());
        png.close();
        std::ofstream record(stage / "metadata", std::ios::binary);
        record.exceptions(std::ios::badbit | std::ios::failbit);
        record << metadata.dump(2) << '\n';
        record.close();
        if (!overlay.image.empty())
        {
            encoded.clear();
            if (!cv::imencode(".png", overlay.image, encoded))
            {
                throw std::runtime_error("GIS PNG encode failed");
            }
            std::ofstream gis(stage / "overlay", std::ios::binary);
            gis.exceptions(std::ios::badbit | std::ios::failbit);
            gis.write(reinterpret_cast<const char *>(encoded.data()), encoded.size());
            gis.close();
            fs::rename(stage / "overlay", annotated);
            publishedOverlay = true;
        }
        fs::rename(stage / "metadata", side);
        publishedSide = true;
        fs::rename(stage / "image", out);
    }
    catch (...)
    {
        if (publishedSide)
        {
            fs::remove(side);
        }
        if (publishedOverlay)
        {
            fs::remove(annotated);
        }
        fs::remove_all(stage);
        throw;
    }
    fs::remove(stage);
}

int Run(const std::vector<std::string> &args, const fs::path &binary)
{
    if (args.size() == 1 && args.front() == "--help")
    {
        std::cout << usage;
        return 0;
    }
    const auto o = Parse(args);
    if (o.contains("--download-gis") && (o.contains("--offline") || o.contains("--locate")))
    {
        throw std::runtime_error("--download-gis requires an online image export");
    }
    if (o.contains("--download-gis") &&
        !std::set<std::string>{"all", "amap", "tencent", "baidu"}.contains(o.at("--download-gis")))
    {
        throw std::runtime_error("Unknown GIS provider");
    }
    const auto origin = Origin(o);
    auto value = [&](const std::string &k, double fallback) {
        return o.contains(k) ? Number(o.at(k)) : fallback;
    };
    double x = value("--x-cm", 0) / 100, y = value("--y-cm", 0) / 100;
    const double shiftX = value("--image-east-m", 0), shiftY = value("--image-south-m", 0);
    const double radius = value("--radius-m", 40), z = value("--zoom", 22);
    if (std::abs(origin.lon) > 180 || std::abs(origin.lat) > 85 || radius <= 0 || z < 1 || z > 22 ||
        z != std::floor(z))
    {
        throw std::runtime_error("Invalid origin, radius or zoom");
    }
    if (o.contains("--out") == o.contains("--locate"))
    {
        throw std::runtime_error("Choose --out or --locate");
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
    const auto sourceName = o.contains("--source") ? o.at("--source") : "google";
    std::unique_ptr<DownToolBase> source;
    if (sourceName == "google")
    {
        source = std::make_unique<GoogleDown>();
    }
    else if (sourceName == "amap")
    {
        source = std::make_unique<GaoDeDown>();
    }
    else
    {
        throw std::runtime_error("Invalid satellite source");
    }
    auto project = [&](const LonLat &p) {
        Tile tile;
        double px, py;
        if (!source->TryProjectToSourceTile(p, zoom, tile, px, py))
        {
            throw std::runtime_error("Point outside satellite coverage");
        }
        return cv::Point2d(tile.X * 256.0 + px, tile.Y * 256.0 + py);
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
    int left = INT_MAX, top = INT_MAX, right = 0, bottom = 0;
    for (size_t i = 0; i < signs.size(); ++i)
    {
        const auto east = x + signs[i].x * radius, south = y + signs[i].y * radius;
        const auto geo = wgs(east, south);
        const auto sampled = wgs(east + shiftX, south + shiftY);
        if (std::abs(sampled.lat) > 85.05112878 || std::abs(sampled.lon - center.lon) > 180)
        {
            throw std::runtime_error("Region crosses the Web Mercator bounds; split the area");
        }
        const auto p = project(sampled);
        pixels[i] = p;
        left = std::min(left, static_cast<int>(std::floor(p.x)));
        top = std::min(top, static_cast<int>(std::floor(p.y)));
        right = std::max(right, static_cast<int>(std::ceil(p.x)) + 1);
        bottom = std::max(bottom, static_cast<int>(std::ceil(p.y)) + 1);
        meta["corners"].push_back({{"ue_m", {east, south}},
                                   {"wgs84", {geo.lon, geo.lat}},
                                   {"image_sample_wgs84", {sampled.lon, sampled.lat}}});
    }
    const int width = right - left, height = bottom - top;
    meta["xyz_pixel_bounds"] = {left, top, right, bottom};
    for (size_t i = 0; i < pixels.size(); ++i)
    {
        meta["corners"][i]["pixel_xy"] = {pixels[i].x - left, pixels[i].y - top};
    }
    if (o.contains("--locate"))
    {
        std::cout << meta.dump(2) << '\n';
        return 0;
    }
    if (width <= 0 || height <= 0 || static_cast<int64_t>(width) * height > 100000000)
    {
        throw std::runtime_error("Requested image exceeds 100 megapixels; split the area");
    }
    auto cache = o.contains("--cache") ? fs::u8path(o.at("--cache"))
                                       : binary.parent_path() / fs::u8path(source->GetCachePath());
    auto utf8 = cache.u8string();
    source->SetCachePath(std::string(utf8.begin(), utf8.end()));
    source->SetZoom(zoom);
    auto tilePath = [&](int tx, int ty) {
        return cache / std::to_string(zoom) / std::to_string(tx) / (std::to_string(ty) + ".png");
    };
    const cv::Rect crop(left, top, width, height);
    cv::Mat image(height, width, CV_8UC3);
    std::vector<cv::Point> missing;
    auto copy = [&](int tx, int ty) {
        const auto path = tilePath(tx, ty);
        if (!fs::exists(path) || source->IsTileDownloadUnavailable(path, {}, Tile(tx, ty, zoom)))
        {
            return false;
        }
        const auto tile = ReadTile(path);
        if (tile.empty())
        {
            return false;
        }
        const cv::Rect bounds(tx * 256, ty * 256, 256, 256), part = crop & bounds;
        tile(part - bounds.tl()).copyTo(image(part - crop.tl()));
        return true;
    };
    for (int ty = top / 256; ty <= (bottom - 1) / 256; ++ty)
    {
        for (int tx = left / 256; tx <= (right - 1) / 256; ++tx)
        {
            if (!copy(tx, ty))
            {
                missing.emplace_back(tx, ty);
            }
        }
    }
    if (!missing.empty() && !o.contains("--offline"))
    {
        source->SetCenterLonLat(wgs(x + shiftX, y + shiftY));
        source->SetRadius(radius * 1.5 + 1);
        source->SetMaxDownQueue(12);
        source->StartDown();
        if (!source->GetDownloadError().empty())
        {
            throw std::runtime_error(source->GetDownloadError());
        }
    }
    for (auto p : missing)
    {
        if (!copy(p.x, p.y))
        {
            throw std::runtime_error("Missing native tile: " + std::to_string(zoom) + "/" +
                                     std::to_string(p.x) + "/" + std::to_string(p.y));
        }
    }
    meta["native_tiles"] =
        ((right - 1) / 256 - left / 256 + 1) * ((bottom - 1) / 256 - top / 256 + 1);
    std::map<std::string, fs::path> layers;
    for (const std::string name : {"amap", "tencent", "baidu"})
    {
        if (o.contains("--gis-" + name))
        {
            layers[name] = fs::u8path(o.at("--gis-" + name));
        }
    }
    scene_gis::Overlay overlay;
    struct TemporaryDirectory
    {
        fs::path path;
        ~TemporaryDirectory()
        {
            std::error_code error;
            if (!path.empty())
            {
                fs::remove_all(path, error);
            }
        }
    } scratch;
    if (o.contains("--download-gis"))
    {
        auto tmp = fs::absolute(fs::u8path(o.at("--out")));
        tmp += ".gis-partial";
        fs::create_directories(tmp.parent_path());
        if (!fs::create_directory(tmp))
        {
            throw std::runtime_error("GIS export is already in progress");
        }
        scratch.path = tmp;
        const auto root =
            o.contains("--gis-cache") ? fs::u8path(o.at("--gis-cache")) : cache.parent_path();
        for (const std::string provider : {"amap", "tencent", "baidu"})
        {
            if (o.at("--download-gis") != "all" && o.at("--download-gis") != provider)
            {
                continue;
            }
            if (layers.contains(provider))
            {
                throw std::runtime_error("Duplicate GIS provider: " + provider);
            }
            auto file = tmp / (provider + ".geojson");
            scene_gis::Download(provider, center, radius * 1.5, root, file);
            layers[provider] = file;
        }
    }
    if (!layers.empty())
    {
        overlay = scene_gis::Draw(image, layers, [&](const LonLat &geo) {
            double east, north, up;
            frame.Forward(geo.lat, geo.lon, 0, east, north, up);
            return project(wgs(east + shiftX, -north + shiftY)) - cv::Point2d(left, top);
        });
        meta["building_features"] = overlay.features;
    }
    Publish(fs::u8path(o.at("--out")), image, meta, overlay);
    std::cout << width << " x " << height << " px, z" << zoom << ", " << overlay.features.size()
              << " GIS features: " << o.at("--out") << '\n';
    return 0;
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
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
