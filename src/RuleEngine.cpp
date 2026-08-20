#include "RuleEngine.hpp"

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <regex>
#include <ranges>
#include <vector>
#include <sstream>

#include <windows.h>

#include "Logger.hpp"
#include "WinRAII.hpp"

namespace hardware_monitor {
namespace {

std::string Narrow(std::wstring_view value) {
    std::string result;
    result.reserve(value.size());
    for (const wchar_t character : value) {
        result.push_back(static_cast<char>(character));
    }
    return result;
}

std::wstring CurrentForegroundProcess() {
    const HWND window = GetForegroundWindow();
    if (!window) return {};
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    raii::UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId));
    if (!process) return {};
    std::vector<wchar_t> buffer(MAX_PATH);
    DWORD size = static_cast<DWORD>(buffer.size());
    if (!QueryFullProcessImageNameW(process.get(), 0, buffer.data(), &size)) return {};
    const std::wstring path(buffer.data(), size);
    const auto separator = path.find_last_of(L"\\/");
    return separator == std::wstring::npos ? path : path.substr(separator + 1);
}

} // namespace

RuleEngine::RuleEngine(std::filesystem::path configPath, ActionHandler handler)
    : configPath_(std::move(configPath)), handler_(std::move(handler)) {}

bool RuleEngine::Load() {
    rules_.clear();
    if (configPath_.empty()) return true;
    std::wifstream file(configPath_);
    if (!file) return true;
    std::wstring line;
    std::wstring section;
    while (std::getline(file, line)) {
        if (line == L"[Rules]") {
            section = line;
            continue;
        }
        if (!section.empty() && line.find(L'=') != std::wstring::npos) {
            const auto separator = line.find(L'=');
            if (!AddRule(Narrow(line.substr(separator + 1)))) {
                Logger::Instance().Log(L"Invalid automation rule ignored.");
            }
        }
    }
    return true;
}

bool RuleEngine::AddRule(std::string_view definition) {
    AutomationRule rule{};
    if (!ParseRule(definition, rule)) return false;
    rules_.push_back(std::move(rule));
    return true;
}

const std::vector<AutomationRule>& RuleEngine::Rules() const noexcept {
    return rules_;
}

bool RuleEngine::ParseRule(std::string_view definition, AutomationRule& rule) {
    const std::string text(definition);
    std::smatch match;
    const std::regex thermal("IF\\s+PackageTemp\\s*>\\s*([0-9.]+)\\s*FOR\\s*([0-9]+)s\\s*THEN\\s*(.+)",
                             std::regex::icase);
    const std::regex process("IF\\s+ProcessForeground\\s*==\\s*\"([^\"]+)\"\\s*THEN\\s*(.+)",
                             std::regex::icase);
    const std::regex idle(R"(IF\s+IdleTime\s*>\s*([0-9.]+)m\s*THEN\s*(.+))",
                          std::regex::icase);
    if (std::regex_match(text, match, thermal)) {
        rule.condition = AutomationRule::Condition::PackageTemperature;
        rule.threshold = std::stod(match[1].str());
        rule.duration = std::chrono::seconds(std::stoul(match[2].str()));
        rule.action = match[3].str();
        return true;
    }
    if (std::regex_match(text, match, process)) {
        rule.condition = AutomationRule::Condition::ForegroundProcess;
        rule.processName = std::wstring(match[1].str().begin(), match[1].str().end());
        rule.action = match[2].str();
        return true;
    }
    if (std::regex_match(text, match, idle)) {
        rule.condition = AutomationRule::Condition::IdleTime;
        rule.threshold = std::stod(match[1].str()) * 60.0;
        rule.action = match[2].str();
        return true;
    }
    return false;
}

void RuleEngine::DispatchActions(std::string_view actions) {
    std::size_t start = 0;
    while (start < actions.size()) {
        const std::size_t separator = actions.find("AND", start);
        std::string action(actions.substr(start, separator == std::string_view::npos
            ? std::string_view::npos : separator - start));
        const auto first = action.find_first_not_of(" \t");
        const auto last = action.find_last_not_of(" \t");
        action = first == std::string::npos ? std::string{} : action.substr(first, last - first + 1);
        const auto equals = action.find('=');
        if (equals != std::string::npos) {
            std::string key = action.substr(0, equals);
            std::string value = action.substr(equals + 1);
            const auto trim = [](std::string& text) {
                const auto first = text.find_first_not_of(" \t");
                const auto last = text.find_last_not_of(" \t");
                text = first == std::string::npos ? std::string{} : text.substr(first, last - first + 1);
            };
            trim(key);
            trim(value);
            std::ranges::transform(key, key.begin(),
                [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            if (key == "setfan" && !value.empty() && value.back() == '%') {
                handler_(std::string("set-fan-all ") + value.substr(0, value.size() - 1));
            } else if (key == "setrgb") {
                handler_(std::string("set-rgb-all ") + value);
            } else if (key == "setrt" && value.size() > 2
                       && value.ends_with("mm")) {
                handler_(std::string("set --rt ") + value.substr(0, value.size() - 2));
            } else if (key == "setlod") {
                std::ranges::transform(value, value.begin(),
                    [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
                handler_(std::string("set --lod ") + value);
            } else if (key == "switchprofile") {
                handler_(std::string("profile ") + value);
            } else {
                handler_(action);
            }
        } else if (handler_) {
            handler_(action);
        }
        if (separator == std::string_view::npos) break;
        start = separator + 3;
    }
}

void RuleEngine::Evaluate(const TelemetrySample& sample,
                          std::wstring_view foregroundProcess,
                          std::chrono::seconds idleTime) {
    const auto now = std::chrono::steady_clock::now();
    const std::wstring activeProcess = foregroundProcess.empty()
        ? CurrentForegroundProcess() : std::wstring(foregroundProcess);
    for (auto& rule : rules_) {
        bool satisfied = false;
        switch (rule.condition) {
        case AutomationRule::Condition::PackageTemperature:
            satisfied = sample.packageTemperatureCelsius > rule.threshold;
            break;
        case AutomationRule::Condition::ForegroundProcess:
            satisfied = std::ranges::equal(rule.processName, activeProcess,
                [](wchar_t left, wchar_t right) {
                    return std::towlower(left) == std::towlower(right);
                });
            break;
        case AutomationRule::Condition::IdleTime:
            satisfied = idleTime.count() > static_cast<long long>(rule.threshold);
            break;
        }
        if (!satisfied) {
            rule.satisfiedSince = {};
            rule.active = false;
            continue;
        }
        if (rule.satisfiedSince == std::chrono::steady_clock::time_point{}) {
            rule.satisfiedSince = now;
        }
        if (!rule.active && now - rule.satisfiedSince >= rule.duration) {
            rule.active = true;
            if (handler_) DispatchActions(rule.action);
        }
    }
}

} // namespace hardware_monitor
