#include "fanylog.h"

#include "platform/mac/app_paths.h"

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/spdlog.h>

#include <filesystem>
#include <mutex>

int InitializeSpdLog()
{
    static std::once_flag once;
    static int result = -1;
    std::call_once(once, [] {
        try
        {
            const std::filesystem::path directory = msime::mac::UserLogsDirectory();
            if (directory.empty())
                return;
            std::error_code ec;
            std::filesystem::create_directories(directory, ec);
            std::string name = msime::mac::ExecutablePath().stem().string();
            if (name.empty())
                name = "MetasequoiaIME";
            auto sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>((directory / (name + ".log")).string(),
                                                                               4 * 1024 * 1024, 3);
            auto logger = std::make_shared<spdlog::logger>(name, sink);
            logger->set_pattern("%Y-%m-%d %H:%M:%S.%e [%P:%t] [%l] %v");
            logger->flush_on(spdlog::level::warn);
            spdlog::set_default_logger(logger);
            result = 0;
        }
        catch (...)
        {
            result = -1;
        }
    });
    return result;
}
