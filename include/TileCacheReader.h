#pragma once

#include <filesystem>
#include <mutex>
#include <set>
#include <string>

namespace cv
{
class Mat;
}

namespace DownTool
{
class TileCacheReader
{
  public:
    cv::Mat Read(const std::filesystem::path& path, int decodeFlags) const;

    // 本阶段所有读取线程结束后复查并清理损坏的缓存，返回用于任务页的错误。
    std::string RemoveCorruptFiles();

  private:
    mutable std::mutex mutex_;
    mutable std::set<std::filesystem::path> corruptPaths_;
};
}
