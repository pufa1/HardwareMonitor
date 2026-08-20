#include "SessionAnalyzer.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <regex>
#include <sstream>

namespace hardware_monitor {
namespace {

std::vector<std::string> SplitCsv(const std::string& line) {
    std::vector<std::string> fields;
    std::string field;
    bool quoted = false;
    for (const char character : line) {
        if (character == '"') {
            quoted = !quoted;
        } else if (character == ',' && !quoted) {
            fields.push_back(field);
            field.clear();
        } else {
            field.push_back(character);
        }
    }
    fields.push_back(field);
    return fields;
}

double ParseNumber(const std::string& value) {
    try {
        const double parsed = std::stod(value);
        return std::isfinite(parsed) ? parsed : 0.0;
    } catch (...) {
        return 0.0;
    }
}

double LowPercentileFps(const std::vector<double>& fps, double fraction) {
    if (fps.empty()) return 0.0;
    std::vector<double> sorted = fps;
    std::sort(sorted.begin(), sorted.end());
    const std::size_t index = std::min(sorted.size() - 1,
        static_cast<std::size_t>(std::floor(sorted.size() * fraction)));
    return sorted[index];
}

} // namespace

bool SessionAnalyzer::Load(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    const std::string contents((std::istreambuf_iterator<char>(file)), {});
    samples_.clear();
    result_ = {};
    const bool parsed = path.extension() == L".json"
        ? ParseJson(contents) : ParseCsv(contents);
    if (!parsed || samples_.empty()) return parsed;
    result_.sourceFormat = path.extension() == L".json" ? "JSON" : "CSV";
    Calculate();
    return true;
}

const SessionAnalysis& SessionAnalyzer::Result() const noexcept {
    return result_;
}

bool SessionAnalyzer::ParseCsv(const std::string& contents) {
    std::istringstream stream(contents);
    std::string line;
    bool header = true;
    while (std::getline(stream, line)) {
        if (header) {
            header = false;
            continue;
        }
        if (line.empty()) continue;
        const auto fields = SplitCsv(line);
        if (fields.size() < 6) continue;
        samples_.push_back(Sample{
            ParseNumber(fields[0]), ParseNumber(fields[4]), ParseNumber(fields[5]),
            fields.size() > 3 ? ParseNumber(fields[3]) : 0.0,
            fields.size() > 11 ? ParseNumber(fields[11]) : 0.0});
    }
    return true;
}

bool SessionAnalyzer::ParseJson(const std::string& contents) {
    const std::regex objectPattern(R"(\{[^{}]*\})");
    const std::regex fpsPattern(R"("fps"\s*:\s*([-+0-9.eE]+))");
    const std::regex framePattern(R"("frame_time_ms"\s*:\s*([-+0-9.eE]+))");
    const std::regex tempPattern(R"("package_temp_c"\s*:\s*([-+0-9.eE]+))");
    const std::regex fanPattern(R"("fan_rpm"\s*:\s*\[\s*([-+0-9.eE]+))");
    for (std::sregex_iterator it(contents.begin(), contents.end(), objectPattern), end;
         it != end; ++it) {
        const std::string object = it->str();
        std::smatch fps;
        std::smatch frame;
        std::smatch temp;
        std::smatch fan;
        if (std::regex_search(object, fps, fpsPattern)) {
            Sample sample{};
            std::regex elapsedPattern(R"("elapsed_ms"\s*:\s*([-+0-9.eE]+))");
            std::smatch elapsed;
            if (std::regex_search(object, elapsed, elapsedPattern)) sample.elapsedMilliseconds = ParseNumber(elapsed[1].str());
            sample.fps = ParseNumber(fps[1].str());
            if (std::regex_search(object, frame, framePattern)) sample.frameTimeMilliseconds = ParseNumber(frame[1].str());
            if (std::regex_search(object, temp, tempPattern)) sample.packageTemperatureCelsius = ParseNumber(temp[1].str());
            if (std::regex_search(object, fan, fanPattern)) sample.fanRpm = ParseNumber(fan[1].str());
            samples_.push_back(sample);
        }
    }
    return true;
}

void SessionAnalyzer::Calculate() {
    std::vector<double> fps;
    fps.reserve(samples_.size());
    double temperatureTotal = 0.0;
    double fanTotal = 0.0;
    double peakTemperature = 0.0;
    for (const auto& sample : samples_) {
        if (sample.fps > 0.0) fps.push_back(sample.fps);
        temperatureTotal += sample.packageTemperatureCelsius;
        fanTotal += sample.fanRpm;
        peakTemperature = std::max(peakTemperature, sample.packageTemperatureCelsius);
    }
    result_.sampleCount = samples_.size();
    result_.averageFps = fps.empty() ? 0.0
        : std::accumulate(fps.begin(), fps.end(), 0.0) / fps.size();
    result_.onePercentLowFps = LowPercentileFps(fps, 0.01);
    result_.zeroPointOnePercentLowFps = LowPercentileFps(fps, 0.001);
    result_.averagePackageTemperatureCelsius = temperatureTotal / samples_.size();
    result_.peakPackageTemperatureCelsius = peakTemperature;
    result_.averageFanRpm = fanTotal / samples_.size();
    const double throttlingFpsLimit = result_.averageFps * 0.8;
    std::size_t sustained = 0;
    for (const auto& sample : samples_) {
        if (sample.packageTemperatureCelsius >= 85.0 && sample.fps > 0.0
            && sample.fps <= throttlingFpsLimit) {
            ++sustained;
        } else {
            sustained = 0;
        }
        if (sustained >= 3) {
            result_.thermalThrottlingDetected = true;
            break;
        }
    }
}

std::string SessionAnalyzer::FormatTerminalReport() const {
    std::ostringstream report;
    report << std::fixed << std::setprecision(2)
           << "Session analysis (" << result_.sourceFormat << ")\n"
           << "Samples: " << result_.sampleCount << '\n'
           << "Average FPS: " << result_.averageFps << '\n'
           << "1% low FPS: " << result_.onePercentLowFps << '\n'
           << "0.1% low FPS: " << result_.zeroPointOnePercentLowFps << '\n'
           << "Average package temperature: " << result_.averagePackageTemperatureCelsius << " C\n"
           << "Peak package temperature: " << result_.peakPackageTemperatureCelsius << " C\n"
           << "Average fan RPM: " << result_.averageFanRpm << '\n'
           << "Thermal throttling: " << (result_.thermalThrottlingDetected ? "detected" : "not detected")
           << '\n';
    return report.str();
}

std::string SessionAnalyzer::FormatAnsiGraphs() const {
    if (samples_.empty()) return "No samples available for graphing.\n";
    const auto graph = [this](auto selector, const char* label) {
        double minimum = selector(samples_.front());
        double maximum = minimum;
        for (const auto& sample : samples_) {
            minimum = std::min(minimum, selector(sample));
            maximum = std::max(maximum, selector(sample));
        }
        const std::string levels = " .:-=+*#@";
        std::string line = std::string("\x1b[36m") + label + "\x1b[0m ";
        for (const auto& sample : samples_) {
            const double value = selector(sample);
            const double ratio = maximum > minimum ? (value - minimum) / (maximum - minimum) : 0.5;
            const auto index = static_cast<std::size_t>(
                std::clamp(ratio, 0.0, 1.0) * (levels.size() - 1));
            line.push_back(levels[index]);
        }
        line += " [" + std::to_string(minimum) + ".." + std::to_string(maximum) + "]\n";
        return line;
    };
    return graph([](const Sample& sample) { return sample.fps; }, "FPS")
        + graph([](const Sample& sample) {
            return sample.frameTimeMilliseconds; }, "Frame ms")
        + graph([](const Sample& sample) {
            return sample.packageTemperatureCelsius; }, "Temp C");
}

bool SessionAnalyzer::WriteHtmlReport(const std::filesystem::path& path) const {
    std::ofstream file(path, std::ios::trunc);
    if (!file) return false;
    file << "<!doctype html><meta charset=\"utf-8\"><title>Hardware Monitor Session</title>"
            "<style>body{font:16px system-ui;background:#101318;color:#eee;padding:2em}"
            "table{border-collapse:collapse}td,th{padding:.4em 1em;border:1px solid #444}</style>"
            "<h1>Hardware Monitor Session</h1><table>";
    file << "<tr><th>Metric</th><th>Value</th></tr>";
    file << "<tr><td>Average FPS</td><td>" << result_.averageFps << "</td></tr>"
         << "<tr><td>1% low FPS</td><td>" << result_.onePercentLowFps << "</td></tr>"
         << "<tr><td>0.1% low FPS</td><td>" << result_.zeroPointOnePercentLowFps << "</td></tr>"
         << "<tr><td>Peak temperature</td><td>" << result_.peakPackageTemperatureCelsius << " C</td></tr>"
         << "</table>";
    return file.good();
}

bool SessionAnalyzer::WriteSvgReport(const std::filesystem::path& path) const {
    if (samples_.empty()) return false;
    constexpr double width = 1000.0;
    constexpr double height = 260.0;
    const auto points = [this](auto selector, double minimum, double maximum) {
        std::ostringstream result;
        for (std::size_t index = 0; index < samples_.size(); ++index) {
            const double x = samples_.size() == 1 ? 0.0
                : width * static_cast<double>(index) / (samples_.size() - 1);
            const double ratio = maximum > minimum
                ? (selector(samples_[index]) - minimum) / (maximum - minimum) : 0.5;
            const double y = height - std::clamp(ratio, 0.0, 1.0) * (height - 20.0) - 10.0;
            if (index != 0) result << ' ';
            result << x << ',' << y;
        }
        return result.str();
    };
    double maxFps = 0.0;
    double maxTemp = 0.0;
    for (const auto& sample : samples_) {
        maxFps = std::max(maxFps, sample.fps);
        maxTemp = std::max(maxTemp, sample.packageTemperatureCelsius);
    }
    std::ofstream file(path, std::ios::trunc);
    if (!file) return false;
    file << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1000 560\">"
            "<rect width=\"100%\" height=\"100%\" fill=\"#101318\"/>"
            "<text x=\"20\" y=\"25\" fill=\"white\">Hardware Monitor Session</text>";
    file << "<polyline fill=\"none\" stroke=\"#45a3ff\" points=\""
         << points([](const Sample& sample) { return sample.fps; }, 0.0, maxFps)
         << "\" transform=\"translate(0,30)\"/>";
    file << "<polyline fill=\"none\" stroke=\"#ff9f43\" points=\""
         << points([](const Sample& sample) { return sample.packageTemperatureCelsius; }, 0.0, maxTemp)
         << "\" transform=\"translate(0,290)\"/>";
    file << "<text x=\"20\" y=\"50\" fill=\"#45a3ff\">FPS</text>"
            "<text x=\"20\" y=\"310\" fill=\"#ff9f43\">Package temperature</text></svg>";
    return file.good();
}

} // namespace hardware_monitor
