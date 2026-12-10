#pragma once

#include <filesystem>
#include <fstream>

#include "nlohmann/json.hpp"

namespace export_task_test
{
// 经实际路径索引读取本地记录，旧格式测试也可以用这些记录构造版本 1 的输入。
inline nlohmann::json ReadIndexedTasks(const std::filesystem::path& indexPath)
{
    using Json = nlohmann::json;
    std::ifstream indexFile(indexPath, std::ios::binary);
    const Json index = Json::parse(indexFile, nullptr, false);
    if (!index.is_object() || index.value("version", 0) != 2 ||
        !index.contains("tasks") || !index.at("tasks").is_array())
    {
        return {};
    }
    Json tasks = Json::array();
    for (const auto& path : index.at("tasks"))
    {
        if (!path.is_string())
        {
            return {};
        }
        std::ifstream file(std::filesystem::u8path(path.get<std::string>()) /
                               std::filesystem::u8path("任务记录.json"), std::ios::binary);
        const Json task = Json::parse(file, nullptr, false);
        if (!task.is_object())
        {
            return {};
        }
        tasks.push_back(task);
    }
    return tasks;
}
} // namespace export_task_test
