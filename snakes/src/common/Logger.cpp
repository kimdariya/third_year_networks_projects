#include "common/Logger.hpp"
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>

Logger& Logger::instance() {
    static Logger inst;
    return inst;
}

Logger::~Logger() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stream_.is_open()) {
        stream_.flush();
        stream_.close();
    }
}

void Logger::init(const std::string& filePath) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_ && stream_.is_open()) return;

    std::error_code ec;
    std::filesystem::path target(filePath);
    if (target.is_relative()) {
        target = std::filesystem::current_path(ec) / target;
    }

    stream_.open(target, std::ios::app);
    initialized_ = true;
    if (stream_.is_open()) {
        stream_ << "\n[" << timestampNow() << "] [INFO] === Session started ===\n";
        stream_.flush();
    }
}

const char* Logger::levelTag(LogLevel level) {
    switch (level) {
        case LogLevel::Info:  return "INFO";
        case LogLevel::Warn:  return "WARN";
        case LogLevel::Error: return "ERR";
    }
    return "INFO";
}

namespace {
constexpr int kMillisPerSecond = 1000;
}

std::string Logger::timestampNow() {
    using clock = std::chrono::system_clock;
    const auto now = clock::now();
    const std::time_t tt = clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % kMillisPerSecond;

    std::tm tmBuf{};
    localtime_r(&tt, &tmBuf);

    std::ostringstream oss;
    oss << std::put_time(&tmBuf, "%Y-%m-%d %H:%M:%S")
        << '.' << std::setfill('0') << std::setw(3) << ms.count();
    return oss.str();
}

void Logger::log(LogLevel level, const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        std::error_code ec;
        const auto fallback = std::filesystem::current_path(ec) / "snakes.log";
        stream_.open(fallback, std::ios::app);
        initialized_ = true;
    }
    if (!stream_.is_open()) return;

    stream_ << "[" << timestampNow() << "] [" << levelTag(level) << "] " << message << "\n";
    stream_.flush();
}

void Logger::info(const std::string& message) { log(LogLevel::Info, message); }
void Logger::warn(const std::string& message) { log(LogLevel::Warn, message); }
void Logger::error(const std::string& message) { log(LogLevel::Error, message); }