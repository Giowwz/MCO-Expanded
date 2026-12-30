#pragma once
#include "PCH.h"
#include <spdlog/sinks/null_sink.h>
namespace Logging
{
    inline std::shared_ptr<spdlog::logger> FileLogger(bool enabled, const std::filesystem::path& path, const char* name, bool detailed = false)
    {
        std::shared_ptr<spdlog::sinks::sink> sink;
        if (enabled) {
            std::filesystem::create_directories(path.parent_path());
            sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path.string(), true);
        } else sink = std::make_shared<spdlog::sinks::null_sink_mt>();
        auto logger = std::make_shared<spdlog::logger>(name, std::move(sink));
        logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
        const auto level = detailed ? spdlog::level::debug : spdlog::level::info;
        logger->set_level(enabled ? level : spdlog::level::off);
        logger->flush_on(level);
        return logger;
    }
}
