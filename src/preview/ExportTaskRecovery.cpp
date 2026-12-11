#include "preview/ExportTaskManager.h"

#include <algorithm>
#include <charconv>
#include <ctime>
#include <fstream>
#include <map>

#include "fmt/chrono.h"

namespace DomDownToolPreview
{
namespace
{
std::string pathToUtf8(const std::filesystem::path& path)
{
    const auto utf8 = path.generic_u8string();
    return {utf8.begin(), utf8.end()};
}

std::string taskCreationTime(const std::string& taskId)
{
    // 旧版任务 ID 的前半部分是创建时的 Unix 毫秒时间戳。
    const size_t separator = taskId.find('-');
    if (separator != 13)
    {
        return {};
    }
    uint64_t milliseconds = 0;
    const char* end = taskId.data() + separator;
    const auto parsed = std::from_chars(taskId.data(), end, milliseconds);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
    {
        return {};
    }
    const auto seconds = static_cast<std::time_t>(milliseconds / 1000);
    std::tm localTime{};
    return localtime_s(&localTime, &seconds) == 0 ? fmt::format("{:%Y-%m-%d %H:%M:%S}", localTime)
                                                  : std::string{};
}

std::optional<ExportTaskRecord> readConversionRecord(const std::filesystem::path& directory)
{
    const std::string taskId = pathToUtf8(directory.filename());
    std::ifstream input(directory / std::filesystem::u8path("转换记录-" + taskId + ".txt"),
                        std::ios::binary);
    std::string line;
    std::map<std::string, std::string> fields;
    while (std::getline(input, line))
    {
        if (line.ends_with('\r'))
        {
            line.pop_back();
        }
        const size_t separator = line.find(": ");
        if (separator != std::string::npos)
        {
            fields.try_emplace(line.substr(0, separator), line.substr(separator + 2));
        }
        if (line.starts_with("结果: "))
        {
            break;
        }
    }
    if (fields["任务 ID"] != taskId || fields["记录更新时间"].empty() || !fields.contains("结果"))
    {
        return std::nullopt;
    }

    ExportTaskRecord record;
    record.id = taskId;
    record.createdAt = taskCreationTime(taskId);
    record.finishedAt = fields["记录更新时间"];
    record.detail = fields["导出类型"];
    record.title = fields["层级"].empty() || record.detail.empty()
                       ? taskId
                       : fmt::format("z{} {} · {}", fields["层级"], record.detail, taskId);
    record.stage = fields["状态"];
    if (record.stage == ExportTaskStateName(ExportTaskState::Succeeded))
    {
        record.state = ExportTaskState::Succeeded;
        record.progress = 1.;
    }
    else if (record.stage == ExportTaskStateName(ExportTaskState::Canceled))
    {
        record.state = ExportTaskState::Canceled;
    }
    else if (record.stage == ExportTaskStateName(ExportTaskState::Failed))
    {
        record.state = ExportTaskState::Failed;
        record.error = fields["结果"];
    }
    else if (record.stage == ExportTaskStateName(ExportTaskState::Queued) ||
             record.stage == ExportTaskStateName(ExportTaskState::Running))
    {
        record.state = ExportTaskState::Failed;
        record.stage = "已中断";
        record.error = "扫描时只找到尚未完成的转换记录。";
        record.finishedAt.clear();
    }
    else
    {
        return std::nullopt;
    }
    return record;
}
} // namespace

std::optional<ExportTaskRecord> ExportTaskManager::ReadTaskDirectory(
    const std::filesystem::path& directory, bool& needsSnapshot)
{
    needsSnapshot = false;
    if (auto record = ReadTaskSnapshot(directory, needsSnapshot))
    {
        return record;
    }
    auto legacy = readConversionRecord(directory);
    if (legacy)
    {
        legacy->outputPath = pathToUtf8(directory);
        needsSnapshot = true;
    }
    return legacy;
}

bool ExportTaskManager::ScanExistingTasks(const std::filesystem::path& directory,
                                          std::string& message)
{
    std::error_code error;
    auto root = std::filesystem::absolute(directory, error).lexically_normal();
    if (error || directory.empty())
    {
        message = "无法定位所选的导出目录。";
        return false;
    }
    if (!root.has_filename() && root.has_relative_path())
    {
        root = root.parent_path();
    }
    const auto taskFolder = std::filesystem::u8path("导出任务");
    const auto fallbackRoot = FallbackRecordRoot();
    std::vector<std::filesystem::path> roots;
    if (root.filename() == taskFolder || root == fallbackRoot)
    {
        roots.push_back(root);
    }
    else
    {
        if (root == fallbackRoot.parent_path() && std::filesystem::is_directory(fallbackRoot, error))
        {
            roots.push_back(fallbackRoot);
        }
        if (std::filesystem::is_directory(root / taskFolder, error) || roots.empty())
        {
            roots.insert(roots.begin(), root / taskFolder);
        }
    }
    size_t skipped = 0;
    std::unique_lock fileLock(recordsFileMutex_);
    struct LocatedTask
    {
        ExportTaskRecord record;
        std::filesystem::path directory;
        bool needsSnapshot;
    };
    std::vector<LocatedTask> found;
    for (const auto& scanRoot : roots)
    {
        std::filesystem::directory_iterator entry(scanRoot, error);
        if (error)
        {
            message = "无法打开任务目录：" + pathToUtf8(scanRoot);
            return false;
        }
        for (; entry != std::filesystem::directory_iterator{}; entry.increment(error))
        {
            std::error_code typeError;
            if (!std::filesystem::is_directory(entry->symlink_status(typeError)))
            {
                skipped += typeError ? 1 : 0;
                continue;
            }
            const auto& path = entry->path();
            bool needsSnapshot = false;
            if (path.filename().native().find(L".rebuild-") == std::wstring::npos)
            {
                if (auto record = ReadTaskDirectory(path, needsSnapshot))
                {
                    // 手工扫描只确认当前目录。旧记录里可能还列有其他盘上的同 ID 路径。
                    if (scanRoot != fallbackRoot && record->outputPath.find("；") != std::string::npos)
                    {
                        record->outputPath = pathToUtf8(path);
                        if (record->configuration)
                        {
                            record->configuration->outputRoot = scanRoot.parent_path();
                        }
                        needsSnapshot = true;
                    }
                    found.push_back({std::move(*record), path, needsSnapshot});
                    continue;
                }
            }
            ++skipped;
        }
        if (error)
        {
            message = "读取任务目录失败：" + pathToUtf8(scanRoot);
            return false;
        }
    }
    size_t added = 0;
    bool updated = false;
    {
        const std::lock_guard lock(mutex_);
        std::map<std::string, size_t> positions;
        for (size_t index = 0; index < records_.size(); ++index)
        {
            positions.emplace(records_[index].id, index);
        }
        for (auto& [record, path, needsSnapshot] : found)
        {
            const auto [position, inserted] = positions.emplace(record.id, records_.size());
            if (inserted)
            {
                if (!needsSnapshot)
                {
                    recordDirectories_[record.id] = path;
                }
                records_.push_back(std::move(record));
                ++added;
                continue;
            }
            // 同一目录的已知任务也可能在本次运行中掉盘。保留内存里的最新配置和运行状态。
            auto& existing = records_[position->second];
            const auto registered = recordDirectories_.find(existing.id);
            if (registered == recordDirectories_.end() || registered->second != path ||
                existing.state == ExportTaskState::Running || existing.state == ExportTaskState::Queued)
            {
                continue;
            }
            if (!existing.configuration && record.configuration)
            {
                existing = std::move(record);
                updated = true;
            }
            else if (existing.configuration && !record.configuration)
            {
                needsSnapshot = true;
            }
            if (needsSnapshot)
            {
                recordDirectories_.erase(registered);
            }
        }
        if (added != 0)
        {
            std::stable_sort(records_.begin(), records_.end(),
                             [](const auto& left, const auto& right)
                             { return left.createdAt > right.createdAt; });
        }
    }
    const bool saved = found.empty() || SaveLockedRecords();
    fileLock.unlock();
    message = fmt::format("找回 {} 个任务，{} 个已在列表中，跳过 {} 个目录。",
                          added, found.size() - added, skipped);
    if (!saved)
    {
        message += "任务索引写入失败。请检查 cache 目录的写入权限和磁盘空间后重新扫描。";
    }
    if (added != 0 || updated)
    {
        NotifyChanged();
    }
    return saved;
}
} // namespace DomDownToolPreview
