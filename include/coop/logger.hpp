#pragma once

#include <string_view>

namespace coop {

enum class LogLevel { debug, info, warning, error };

class ILogger {
public:
    virtual ~ILogger() = default;
    virtual void log(LogLevel level, std::string_view component, std::string_view message) = 0;
};

class NullLogger final : public ILogger {
public:
    void log(LogLevel, std::string_view, std::string_view) override {}
};

}  // namespace coop
