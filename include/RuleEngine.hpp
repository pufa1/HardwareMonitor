#pragma once

#include <chrono>
#include <functional>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "TelemetryManager.hpp"

namespace hardware_monitor {

struct AutomationRule {
    enum class Condition { PackageTemperature, ForegroundProcess, IdleTime };
    Condition condition = Condition::PackageTemperature;
    double threshold = 0.0;
    std::chrono::seconds duration{0};
    std::wstring processName;
    std::string action;
    bool active = false;
    std::chrono::steady_clock::time_point satisfiedSince{};
};

class RuleEngine {
public:
    using ActionHandler = std::function<void(std::string_view)>;

    explicit RuleEngine(std::filesystem::path configPath = {}, ActionHandler handler = {});
    bool Load();
    void Evaluate(const TelemetrySample& sample, std::wstring_view foregroundProcess,
                  std::chrono::seconds idleTime);
    bool AddRule(std::string_view definition);
    const std::vector<AutomationRule>& Rules() const noexcept;

private:
    static bool ParseRule(std::string_view definition, AutomationRule& rule);
    void DispatchActions(std::string_view actions);
    std::filesystem::path configPath_;
    ActionHandler handler_;
    std::vector<AutomationRule> rules_;
};

} // namespace hardware_monitor
