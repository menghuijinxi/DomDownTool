#include "scene_output.h"

#include <fstream>
#include <stdexcept>
#include <vector>

#include <opencv2/imgcodecs.hpp>

namespace scene_output
{
namespace fs = std::filesystem;

Files::~Files()
{
    for (const auto &[destination, stage] : stages_)
    {
        std::error_code ignored;
        fs::remove_all(stage, ignored);
    }
}

fs::path Files::Stage(const fs::path &destination)
{
    const auto target = fs::absolute(destination).lexically_normal();
    for (const auto &[destinationPath, stage] : stages_)
    {
        const auto relative = fs::relative(target, stage);
        if (!relative.empty() && *relative.begin() != "..")
        {
            throw std::runtime_error("Output path inside another output's staging directory");
        }
    }
    fs::create_directories(target.parent_path());
    auto directory = target;
    directory += ".partial";
    if (fs::exists(target) || !fs::create_directory(directory))
    {
        throw std::runtime_error("Output exists or is in progress: " + target.string());
    }
    stages_.emplace(target, directory);
    return directory / "file";
}

void Files::Commit()
{
    std::vector<const fs::path *> published;
    published.reserve(stages_.size());
    try
    {
        for (const auto &[destination, directory] : stages_)
        {
            if (fs::exists(destination))
            {
                throw std::runtime_error("Output already exists: " + destination.string());
            }
            fs::rename(directory / "file", destination);
            published.push_back(&destination);
        }
    }
    catch (...)
    {
        for (const auto &path : published)
        {
            std::error_code ignored;
            fs::remove(*path, ignored);
        }
        throw;
    }
}

void WritePng(const fs::path &path, const cv::Mat &image)
{
    std::vector<unsigned char> encoded;
    if (!cv::imencode(".png", image, encoded))
    {
        throw std::runtime_error("PNG encode failed");
    }
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.write(reinterpret_cast<const char *>(encoded.data()), encoded.size());
    output.close();
}

void WriteJson(const fs::path &path, const nlohmann::json &value)
{
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output << value.dump(2) << '\n';
    output.close();
}
}
