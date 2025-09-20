
#include "../include/logger.hpp"
#include <Arduino.h>
#include <stdarg.h>
#include <string.h>
#include <cstdio>


Logger::Level Logger::min_level_ = Logger::INFO;
std::string Logger::log_file_ = "/logs/main.log";
bool Logger::flush_on_write_ = true;

void Logger::begin(const LoggingConfig& cfg) {
    if (!LittleFS.begin()) return;
    min_level_ = INFO;
    if (!cfg.log_level.empty()) {
        if (strcmp(cfg.log_level.c_str(), "DEBUG") == 0) min_level_ = DEBUG;
        else if (strcmp(cfg.log_level.c_str(), "INFO") == 0) min_level_ = INFO;
        else if (strcmp(cfg.log_level.c_str(), "WARN") == 0) min_level_ = WARN;
        else if (strcmp(cfg.log_level.c_str(), "ERROR") == 0) min_level_ = ERROR;
    }
    log_file_ = !cfg.log_file.empty() ? cfg.log_file : "/logs/main.log";
    flush_on_write_ = cfg.flush_on_write;
}

void Logger::write_log(Level level, const char* fmt, va_list args) {
    if (level < min_level_) return;
    char buf[256];
    (void)vsnprintf(buf, sizeof(buf), fmt, args);
    const char* level_str = "INFO";
    switch (level) {
        case DEBUG: level_str = "DEBUG"; break;
        case INFO:  level_str = "INFO"; break;
        case WARN:  level_str = "WARN"; break;
        case ERROR: level_str = "ERROR"; break;
    }
    printf("[%s] %s\n", level_str, buf);
    File fh = LittleFS.open(log_file_.c_str(), "a+");
    if (fh) {
        fh.printf("[%s] %s\n", level_str, buf);
        if (flush_on_write_) fh.flush();
        fh.close();
    }
}

void Logger::log(Level level, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    write_log(level, fmt, args);
    va_end(args);
}

void Logger::debug(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    write_log(DEBUG, fmt, args);
    va_end(args);
}

void Logger::info(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    write_log(INFO, fmt, args);
    va_end(args);
}

void Logger::warn(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    write_log(WARN, fmt, args);
    va_end(args);
}

void Logger::error(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    write_log(ERROR, fmt, args);
    va_end(args);
}

void Logger::flush() {
    File fh = LittleFS.open(log_file_.c_str(), "a"); // Open in append mode to flush
    if (fh) {
        fh.flush();
        fh.close();
    }
}

void Logger::shutdown() {
    // No persistent file handle to close
}
