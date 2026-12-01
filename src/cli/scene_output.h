#pragma once

#include <filesystem>
#include <map>

#include <nlohmann/json.hpp>
#include <opencv2/core.hpp>

namespace scene_output
{
// 每个目标在自己的文件系统上暂存，使跨目录的 PNG、元数据和 GeoJSON 可以一起发布。
class Files
{
  public:
    Files() = default;
    Files(const Files &) = delete;
    Files &operator=(const Files &) = delete;
    ~Files();

    std::filesystem::path Stage(const std::filesystem::path &destination);
    void Commit();

  private:
    std::map<std::filesystem::path, std::filesystem::path> stages_;
};

void WritePng(const std::filesystem::path &path, const cv::Mat &image);
void WriteJson(const std::filesystem::path &path, const nlohmann::json &value);
}
