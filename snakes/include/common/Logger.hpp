#pragma once

#include <chrono>
#include <fstream>
#include <mutex>
#include <string>

enum class LogLevel {
    Info,
    Warn,
    Error
};

class Logger {
public:
    static Logger& instance();

    void init(const std::string& filePath = "snakes.log");
    void log(LogLevel level, const std::string& message);
    void info(const std::string& message);
    void warn(const std::string& message);
    void error(const std::string& message);

private:
    Logger() = default;
    ~Logger();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    static const char* levelTag(LogLevel level);
    static std::string timestampNow();

    std::mutex mutex_;
    std::ofstream stream_;
    bool initialized_ = false;
};