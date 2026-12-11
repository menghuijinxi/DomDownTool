#include "TileCacheReader.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <fmt/format.h>
#include <opencv2/imgcodecs.hpp>

namespace
{
using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

cv::Mat DecodeFile(std::FILE* file, int flags, bool& corrupt)
{
    if (!file || std::fseek(file, 0, SEEK_END) != 0)
    {
        return {};
    }
    const long size = std::ftell(file);
    if (size < 0 || std::fseek(file, 0, SEEK_SET) != 0)
    {
        return {};
    }
    std::vector<unsigned char> bytes(static_cast<size_t>(size));
    if ((!bytes.empty() && std::fread(bytes.data(), 1, bytes.size(), file) != bytes.size()) ||
        std::fgetc(file) != EOF || std::ferror(file))
    {
        return {};
    }
    try
    {
        auto image = bytes.empty() ? cv::Mat{} : cv::imdecode(bytes, flags);
        corrupt = image.empty();
        return image;
    }
    catch (const cv::Exception& error)
    {
        // 解码器资源不足或参数限制不能作为删除文件的依据。
        corrupt = error.code == cv::Error::StsParseError;
        return {};
    }
}

enum class Cleanup
{
    Deleted,
    Gone,
    Preserved,
    Failed
};

Cleanup RecheckAndRemove(const std::filesystem::path& path)
{
#ifdef _WIN32
    // 独占写入与删除权限，在同一个句柄上复查和删除，避免误删其他任务刚补好的图。
    const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | DELETE, FILE_SHARE_READ, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        const auto error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? Cleanup::Gone
                                                                              : Cleanup::Failed;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
    {
        CloseHandle(handle);
        return Cleanup::Failed;
    }
    const int descriptor =
        _open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (descriptor < 0)
    {
        CloseHandle(handle);
        return Cleanup::Failed;
    }
    const File file(_fdopen(descriptor, "rb"), std::fclose);
    if (!file)
    {
        _close(descriptor);
        return Cleanup::Failed;
    }
#else
    const File file(std::fopen(path.c_str(), "rb"), std::fclose);
    if (!file)
    {
        return errno == ENOENT ? Cleanup::Gone : Cleanup::Failed;
    }
#endif
    bool corrupt = false;
    const auto image = DecodeFile(file.get(), cv::IMREAD_UNCHANGED, corrupt);
    if (!corrupt)
    {
        return image.empty() ? Cleanup::Failed : Cleanup::Preserved;
    }
#ifdef _WIN32
    FILE_DISPOSITION_INFO disposition{TRUE};
    return SetFileInformationByHandle(handle, FileDispositionInfo, &disposition,
                                      sizeof(disposition))
               ? Cleanup::Deleted
               : Cleanup::Failed;
#else
    struct stat opened{}, current{};
    if (fstat(fileno(file.get()), &opened) != 0 || lstat(path.c_str(), &current) != 0 ||
        !S_ISREG(current.st_mode) || current.st_dev != opened.st_dev ||
        current.st_ino != opened.st_ino)
    {
        return Cleanup::Failed;
    }
    return ::unlink(path.c_str()) == 0 ? Cleanup::Deleted : Cleanup::Failed;
#endif
}

void AppendSample(std::string& samples, size_t count, const std::filesystem::path& path)
{
    constexpr size_t kMaxExamples = 3;
    if (count <= kMaxExamples)
    {
        std::error_code error;
        const auto absolute = std::filesystem::absolute(path, error);
        const auto text = (error ? path : absolute).lexically_normal().u8string();
        samples += (samples.empty() ? "" : "、") + std::string(text.begin(), text.end());
    }
    else if (count == kMaxExamples + 1)
    {
        samples += " 等";
    }
}
}

cv::Mat DownTool::TileCacheReader::Read(const std::filesystem::path& path, int decodeFlags) const
{
#ifdef _WIN32
    const File file(_wfopen(path.c_str(), L"rb"), std::fclose);
#else
    const File file(std::fopen(path.c_str(), "rb"), std::fclose);
#endif
    bool corrupt = false;
    auto image = DecodeFile(file.get(), decodeFlags, corrupt);
    if (corrupt)
    {
        const std::lock_guard lock(mutex_);
        corruptPaths_.insert(path);
    }
    return image;
}

std::string DownTool::TileCacheReader::RemoveCorruptFiles()
{
    std::set<std::filesystem::path> paths;
    {
        const std::lock_guard lock(mutex_);
        paths.swap(corruptPaths_);
    }
    if (paths.empty())
    {
        return {};
    }
    size_t deleted = 0, failed = 0, preserved = 0, gone = 0;
    std::string deletedPaths, failedPaths;
    for (const auto& path : paths)
    {
        switch (RecheckAndRemove(path))
        {
        case Cleanup::Deleted:
            AppendSample(deletedPaths, ++deleted, path);
            break;
        case Cleanup::Failed:
            AppendSample(failedPaths, ++failed, path);
            break;
        case Cleanup::Preserved:
            ++preserved;
            break;
        case Cleanup::Gone:
            ++gone;
            break;
        }
    }
    auto message = fmt::format("读取时发现 {} 个瓦片缓存损坏。", paths.size());
    if (deleted)
    {
        message += fmt::format("已删除 {} 个（{}）。", deleted, deletedPaths);
    }
    if (failed)
    {
        message += fmt::format("有 {} 个未能清理（{}）。请检查文件占用、磁盘连接及删除权限，"
                               "确认仍损坏后可手动删除该缓存。",
                               failed, failedPaths);
    }
    if (preserved || gone)
    {
        message += fmt::format("复查时 {} 个已恢复，{} 个已不存在。", preserved, gone);
    }
    return message + "请重新下载此任务以补齐瓦片。";
}
