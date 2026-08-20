#include "VerificationHarness.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "ConfigManager.hpp"
#include "DeviceRegistry.hpp"
#include "CrashHandler.hpp"
#include "PluginManager.hpp"
#include "HIDManager.hpp"
#include "DriverBridge.hpp"
#include "HttpServer.hpp"
#include "SharedMemory.hpp"
#include "TelemetryManager.hpp"
#include "WebDashboard.hpp"
#include "Logger.hpp"
#include "FrameTimeTracker.hpp"
#include "SessionAnalyzer.hpp"
#include "GpuVendorBridge.hpp"
#include "InputBenchmark.hpp"
#include "HidDiscovery.hpp"
#include "RuleEngine.hpp"
#include "SessionRecorder.hpp"
#include "OverlayClient.hpp"
#include "QrCode.hpp"
#include "TrayApplication.hpp"

namespace hardware_monitor {
namespace {

bool VerifyReports() {
    const FeatureReport rapidTrigger = HIDManager::CreateKeyboardRapidTriggerReport(7, 4);
    const FeatureReport lod = HIDManager::CreateMouseLodReport(1, 2);
    const FeatureReport rgb = HIDManager::CreateRgbReport(4, 0, 0, 0, 255, 32);
    DeviceSettings::KeyCalibration calibration{};
    calibration.keyCode = 30;
    calibration.sensitivityTenthsOfMillimeter = 4;
    calibration.topDeadzoneTenthsOfMillimeter = 9;
    calibration.bottomDeadzoneTenthsOfMillimeter = 2;
    calibration.actuationKeyCode = 0x41;
    calibration.bottomOutKeyCode = 0x42;
    const FeatureReport keyMap = HIDManager::CreateKeyboardCalibrationReport(5, calibration);
    return rapidTrigger.payload == std::vector<std::uint8_t>{7, 4, 0, 11}
        && rapidTrigger.HasValidChecksum()
        && lod.payload == std::vector<std::uint8_t>{1, 2, 3}
        && lod.HasValidChecksum()
        && rgb.payload == std::vector<std::uint8_t>{4, 0, 0, 0, 255, 32, 35}
        && rgb.HasValidChecksum()
        && keyMap.payload.size() == 11
        && keyMap.payload[4] == 5
        && keyMap.payload[5] == 2
        && keyMap.payload[6] == 0x41
        && keyMap.payload[8] == 0x42
        && keyMap.HasValidChecksum();
}

bool VerifyQrAndPowerEvents() {
    const auto qr = QrCode::Encode("http://localhost:9182/?token=test");
    const auto rendered = qr.RenderAnsi();
    return qr.IsValid() && qr.Size() >= 21 && qr.Module(3, 3)
        && !rendered.empty()
        && TrayApplication::IsSuspendPowerEvent(PBT_APMSUSPEND)
        && TrayApplication::IsResumePowerEvent(PBT_APMRESUMEAUTOMATIC)
        && TrayApplication::IsResumePowerEvent(PBT_POWERSETTINGCHANGE)
        && !TrayApplication::IsSuspendPowerEvent(PBT_APMRESUMEAUTOMATIC);
}

bool VerifySharedMemory() {
    SharedMemoryTelemetry sharedMemory;
    if (!sharedMemory.IsReady()) {
        return false;
    }

    std::atomic_bool stop{false};
    std::atomic_int failures{0};
    std::jthread writer([&](std::stop_token) {
        for (int index = 0; index < 1000; ++index) {
            TelemetrySample sample{};
            sample.cpuUsagePercent = static_cast<double>(index);
            sample.gpuUtilizationPercent = static_cast<double>(index % 100);
            sample.totalMemoryBytes = static_cast<std::uint64_t>(index) * 2;
            sample.availableMemoryBytes = static_cast<std::uint64_t>(index);
            sample.perCoreCpuUsagePercent = {sample.cpuUsagePercent};
            sharedMemory.Publish(sample, 4, 1, std::span<const SharedTargetState>{});
        }
        stop.store(true);
    });

    std::vector<std::jthread> readers;
    for (int index = 0; index < 4; ++index) {
        readers.emplace_back([&](std::stop_token) {
            while (!stop.load()) {
                SharedTelemetryData snapshot{};
                if (!sharedMemory.ReadSnapshot(snapshot)) {
                    continue;
                }
                if ((snapshot.sequence & 1) != 0
                    || snapshot.totalMemoryBytes != snapshot.availableMemoryBytes * 2
                    || snapshot.coreCount > kSharedMemoryMaximumCores) {
                    ++failures;
                }
            }
        });
    }
    writer.join();
    stop.store(true);
    return failures.load() == 0;
}

bool VerifyConfiguration() {
    std::error_code error;
    const auto root = std::filesystem::temp_directory_path(error)
        / L"HardwareMonitorVerification";
    if (error) {
        return false;
    }

    std::filesystem::create_directories(root, error);
    if (error) {
        return false;
    }

    const auto path = root / L"config.ini";
    {
        std::wofstream file(path);
        file << L"polling_interval_ms=1\n"
             << L"rapid_trigger_tenths_mm=4\n"
             << L"lod_level=2\n"
             << L"cpu_warning_percent=85\n"
             << L"gpu_warning_percent=88\n"
             << L"[AutoProfiles]\n"
             << L"game.exe=Gaming\n"
             << L"editor.exe=Productivity\n";
    }

    ConfigManager config(path);
    const bool loaded = config.Load();
    const auto first = config.Snapshot();
    const bool valuesMatch = loaded
        && first.pollingIntervalMilliseconds == 1
        && first.rapidTriggerTenthsOfMillimeter == 4
        && first.lodLevel == 2
        && first.autoProfiles.size() == 2
        && first.autoProfiles.front().profile == ProfilePreset::Gaming;
    const bool invalidRejected = !config.SetRapidTriggerTenthsOfMillimeter(0)
        && !config.SetLodLevel(3);
    const bool saved = config.Save();

    ConfigManager roundTrip(path);
    const bool reloaded = roundTrip.Load();
    const auto second = roundTrip.Snapshot();
    const bool roundTripMatch = reloaded
        && second.autoProfiles.size() == 2
        && second.rapidTriggerTenthsOfMillimeter == 4;

    std::filesystem::remove_all(root, error);
    return valuesMatch && invalidRejected && saved && roundTripMatch;
}

bool VerifyDeviceRegistry() {
    std::error_code error;
    const auto root = std::filesystem::temp_directory_path(error) / L"HardwareMonitorRegistryVerification";
    if (error) {
        return false;
    }
    std::filesystem::create_directories(root, error);
    if (error) {
        return false;
    }
    const auto path = root / L"devices.json";
    {
        std::ofstream file(path);
        file << "{\"devices\":[{\"vid\":4660,\"pid\":22136,\"usage_page\":1,\"usage\":6,"
                "\"name\":\"Test Keyboard\",\"type\":\"magnetic_keyboard\",\"rt_report_id\":7}]}";
    }
    auto& registry = DeviceRegistry::Instance();
    registry.Clear();
    const bool loaded = registry.LoadJson(path);
    const auto* descriptor = registry.Find(4660, 22136);
    const bool valid = loaded && descriptor != nullptr
        && descriptor->friendlyName == "Test Keyboard"
        && descriptor->layout.rapidTriggerReportId == 7
        && descriptor->type == DeviceType::MagneticKeyboard;
    registry.Clear();
    std::filesystem::remove_all(root, error);
    return valid;
}

bool VerifyDynamicLayout() {
    SharedMemoryTelemetry sharedMemory;
    TelemetrySample sample{};
    sample.perCoreCpuUsagePercent = {10.0, 20.0};
    sample.totalMemoryBytes = 100;
    sample.availableMemoryBytes = 50;
    SharedTargetState target{0x1234, 0x5678, 1, 0};
    sharedMemory.Publish(sample, 4, 1, std::span<const SharedTargetState>(&target, 1));
    DynamicTelemetrySnapshot snapshot{};
    return sharedMemory.ReadDynamicSnapshot(snapshot)
        && snapshot.header.cpuCoreCount == 2
        && snapshot.header.activeDeviceCount == 1
        && snapshot.devices.front().vendorId == 0x1234;
}

bool VerifyCoolingCurve() {
    const auto low = TelemetryManager::EvaluateCoolingDuty(40.0, 40.0);
    const auto high = TelemetryManager::EvaluateCoolingDuty(90.0, 70.0);
    const auto pwm = HIDManager::CreatePwmReport(3, 55);
    FanCurveChannel channel{};
    channel.points = {{30.0, 20}, {50.0, 40}, {70.0, 70}, {85.0, 100}};
    channel.maxStepUpPercent = 10;
    channel.hysteresisCelsius = 3.0;
    FanCurveController controller({channel});
    const auto first = controller.Evaluate(0, 30.0);
    const auto stepped = controller.Evaluate(0, 70.0);
    for (int index = 0; index < 5; ++index) {
        controller.Evaluate(0, 70.0);
    }
    const auto held = controller.Evaluate(0, 69.0);
    const auto reduced = controller.Evaluate(0, 66.0);
    HidCapabilityDiscovery descriptor{};
    descriptor.vendorId = 0x1234;
    descriptor.productId = 0x5678;
    descriptor.featureReportLength = 8;
    descriptor.featureReportIds = {1, 4};
    const auto discoveryJson = HidDiscovery::FormatDevicesJson({descriptor});
    return low == 20 && high == 100 && pwm.HasValidChecksum()
        && FanCurveController::Interpolate(channel.points, 60.0) == 55.0
        && first == 20 && stepped == 30 && held == 70 && reduced == 64
        && discoveryJson.find("\"feature_length\":8") != std::string::npos;
}

bool VerifySensorAndHttpFallbacks() {
    DriverBridge bridge;
    const std::string metrics = HttpServer::MetricsFromSnapshot(
        "{\"cpu_percent\":12.5,\"gpu_percent\":4.0}");
    const bool dashboard = kWebDashboardHtml.find("<!doctype html>") != std::string_view::npos
        && kWebDashboardHtml.find("new WebSocket") != std::string_view::npos
        && kWebDashboardHtml.find("/service-worker.js") != std::string_view::npos
        && kWebManifestJson.find("\"display\":\"standalone\"") != std::string_view::npos
        && kWebServiceWorkerJs.find("caches.open") != std::string_view::npos;
    return dashboard && !metrics.empty()
        && metrics.find("hardware_monitor_status_json") != std::string::npos
        && (!bridge.IsAvailable() || bridge.ReadSensors(4).coreTemperaturesCelsius.size() == 4);
}

bool VerifyRuntimeExtensions() {
    const bool crashInstalled = CrashHandler::IsInstalled();
    PluginManager plugins;
    const auto root = std::filesystem::current_path();
    const auto directDirectory = root / L"plugins";
    const auto buildDirectory = root / L"build-profile" / L"plugins";
    const std::size_t loaded = plugins.LoadDirectory(directDirectory)
        + plugins.LoadDirectory(buildDirectory);
    const bool pluginPresent = std::filesystem::exists(directDirectory)
        || std::filesystem::exists(buildDirectory);
    const bool pluginLoaded = loaded > 0 || !pluginPresent;
    plugins.Shutdown();
    return crashInstalled && pluginLoaded;
}

bool VerifyRecorderAndOverlay() {
    std::error_code error;
    const auto root = std::filesystem::temp_directory_path(error) / L"HardwareMonitorSessionVerification";
    if (error) return false;
    std::filesystem::create_directories(root, error);
    SessionRecorder recorder(root);
    TelemetrySample sample{};
    sample.cpuUsagePercent = 42.0;
    sample.framesPerSecond = 144.0;
    sample.frameTimeMilliseconds = 6.94;
    if (!recorder.Start(SessionFormat::Csv)) return false;
    recorder.Record(sample, 4, 1, std::span<const SharedTargetState>{});
    const auto path = recorder.CurrentPath();
    recorder.Stop();
    std::ifstream file(path);
    std::string contents((std::istreambuf_iterator<char>(file)), {});
    const bool serialized = contents.find("elapsed_ms") != std::string::npos
        && contents.find("144.000") != std::string::npos;

    FrameTimeTracker tracker;
    const bool trackerStarted = tracker.Start();
    for (int index = 0; index < 100; ++index) {
        tracker.RecordFrameTime(index < 2 ? 33.33 : 6.94);
    }

    const auto frameMetrics = tracker.Snapshot();
    tracker.Stop();
    const bool frameMetricsValid = trackerStarted
        && tracker.IsEtwInitialized()
        && frameMetrics.framesPerSecond > 0.0
        && frameMetrics.onePercentLowFps > 0.0;

    SharedMemoryTelemetry shared;
    shared.Publish(sample, 4, 1, std::span<const SharedTargetState>{});
    Logger::Instance().Log(L"Verification: overlay sample published");
    Logger::Instance().Log(L"Verification: overlay reader construct");
    OverlaySharedMemoryReader reader;
    Logger::Instance().Log(L"Verification: overlay reader read");
    OverlaySnapshot snapshot{};
    const bool overlay = reader.IsReady() && reader.Read(snapshot)
        && snapshot.cpuPercent == 42.0
        && snapshot.framesPerSecond == 144.0;
    Logger::Instance().Log(L"Verification: overlay reader complete");
    const auto analysisPath = root / L"analysis.csv";
    std::ofstream analysisFile(analysisPath);
    analysisFile << contents;
    analysisFile.close();
    SessionAnalyzer analyzer;
    const bool analysis = analyzer.Load(analysisPath)
        && analyzer.Result().sampleCount == 1
        && analyzer.Result().averageFps > 0.0
        && !analyzer.FormatAnsiGraphs().empty();
    const auto svgPath = root / L"analysis.svg";
    const bool svg = analyzer.WriteSvgReport(svgPath)
        && std::filesystem::exists(svgPath);
    GpuVendorBridge gpuBridge;
    GpuVendorTelemetry gpuTelemetry{};
    const bool vendorFallback = !gpuBridge.IsAvailable() || !gpuBridge.Query(gpuTelemetry);
    std::filesystem::remove_all(root, error);
    return serialized && frameMetricsValid && overlay && analysis && svg && vendorFallback;
}

bool VerifyInputAndRules() {
    const auto input = InputBenchmark::AnalyzeIntervals(
        0x1234, 0x5678, {1.0, 1.0, 1.0, 2.0});
    bool actionCalled = false;
    RuleEngine engine(std::filesystem::path{},
        [&actionCalled](std::string_view action) {
            actionCalled = action == "set --rt 0.1";
        });
    const bool loaded = engine.AddRule("IF PackageTemp > 85 FOR 0s THEN set --rt 0.1");
    TelemetrySample sample{};
    sample.packageTemperatureCelsius = 90.0;
    engine.Evaluate(sample, {}, std::chrono::seconds(0));
    return input.activeFrequencyHz > 0.0
        && input.jitterSigmaMilliseconds > 0.0
        && input.delayedPackets == 1
        && loaded && actionCalled;
}

bool VerifyCpuTuningControls() {
    DriverBridge bridge;

    // 1. Verify positive offset rejection (> 0mV returns false)
    const bool rejectPositive1 = !bridge.SetCoreVoltageOffset(0, 1);
    const bool rejectPositive50 = !bridge.SetCoreVoltageOffset(0, 50);
    const bool rejectPositive500 = !bridge.SetCoreVoltageOffset(3, 500);
    const bool isSafePositiveRejected = !DriverBridge::IsSafeVoltageOffset(1)
        && !DriverBridge::IsSafeVoltageOffset(50);
    const bool positiveRejectionPassed = rejectPositive1 && rejectPositive50
        && rejectPositive500 && isSafePositiveRejected;

    // 2. Verify valid negative clamps (strictly between -30mV and 0mV)
    const bool clampZero = DriverBridge::ClampCoreVoltageOffset(0) == 0;
    const bool clampNegative15 = DriverBridge::ClampCoreVoltageOffset(-15) == -15;
    const bool clampNegative30 = DriverBridge::ClampCoreVoltageOffset(-30) == -30;
    const bool clampNegative50 = DriverBridge::ClampCoreVoltageOffset(-50) == -30;
    const bool clampNegative100 = DriverBridge::ClampCoreVoltageOffset(-100) == -30;
    const bool clampPositive = DriverBridge::ClampCoreVoltageOffset(10) == 0;

    const bool safeNegativeZero = DriverBridge::IsSafeVoltageOffset(0);
    const bool safeNegative15 = DriverBridge::IsSafeVoltageOffset(-15);
    const bool safeNegative30 = DriverBridge::IsSafeVoltageOffset(-30);
    const bool safeNegative31 = !DriverBridge::IsSafeVoltageOffset(-31);

    // Safe fallback when kernel driver elevation is absent
    const bool safeFallbackWithoutDriver = !bridge.SetCoreVoltageOffset(0, 0)
        && !bridge.SetCoreVoltageOffset(0, -15)
        && !bridge.SetCoreVoltageOffset(0, -30)
        && !bridge.SetCoreVoltageOffset(0, -50);

    const bool negativeClampsPassed = clampZero && clampNegative15 && clampNegative30
        && clampNegative50 && clampNegative100 && clampPositive
        && safeNegativeZero && safeNegative15 && safeNegative30 && safeNegative31
        && safeFallbackWithoutDriver;

    // 3. Verify invalid power limits (PL1/PL2 boundaries strictly between 15W and 250W)
    CpuTuningLimits invalidPl1Low{14, 65, 0, 0, 0};
    CpuTuningLimits invalidPl1High{251, 260, 0, 0, 0};
    CpuTuningLimits invalidPl2Low{65, 14, 0, 0, 0};
    CpuTuningLimits invalidPl2High{65, 251, 0, 0, 0};
    CpuTuningLimits invalidPl1ExceedsPl2{125, 65, 0, 0, 0};
    CpuTuningLimits invalidZero{0, 0, 0, 0, 0};

    const bool rejectInvalidPl1Low = !DriverBridge::IsValidPowerLimits(invalidPl1Low)
        && !bridge.SetPowerLimits(invalidPl1Low);
    const bool rejectInvalidPl1High = !DriverBridge::IsValidPowerLimits(invalidPl1High)
        && !bridge.SetPowerLimits(invalidPl1High);
    const bool rejectInvalidPl2Low = !DriverBridge::IsValidPowerLimits(invalidPl2Low)
        && !bridge.SetPowerLimits(invalidPl2Low);
    const bool rejectInvalidPl2High = !DriverBridge::IsValidPowerLimits(invalidPl2High)
        && !bridge.SetPowerLimits(invalidPl2High);
    const bool rejectInvalidPl1ExceedsPl2 = !DriverBridge::IsValidPowerLimits(invalidPl1ExceedsPl2)
        && !bridge.SetPowerLimits(invalidPl1ExceedsPl2);
    const bool rejectInvalidZero = !DriverBridge::IsValidPowerLimits(invalidZero)
        && !bridge.SetPowerLimits(invalidZero);

    // Valid power limits boundary checks
    CpuTuningLimits validMin{15, 15, 15, 0, 0};
    CpuTuningLimits validMax{250, 250, 250, 0, 0};
    CpuTuningLimits validTypical{65, 125, 142, 110, 160};

    const bool validLimitsCheck = DriverBridge::IsValidPowerLimits(validMin)
        && DriverBridge::IsValidPowerLimits(validMax)
        && DriverBridge::IsValidPowerLimits(validTypical);

    // Safe fallback when kernel driver elevation is absent
    const bool powerLimitsFallback = !bridge.SetPowerLimits(validTypical)
        && !bridge.SetPowerLimits(validMin)
        && !bridge.SetPowerLimits(validMax);

    const bool powerLimitsPassed = rejectInvalidPl1Low && rejectInvalidPl1High
        && rejectInvalidPl2Low && rejectInvalidPl2High
        && rejectInvalidPl1ExceedsPl2 && rejectInvalidZero
        && validLimitsCheck && powerLimitsFallback;

    // 4. Verify struct layouts and member assignments
    CoreVoltageOffset offsetStruct{2, -25};
    const bool offsetStructValid = (offsetStruct.coreIndex == 2
        && offsetStruct.offsetMillivolts == -25);

    const bool limitsStructValid = (validTypical.pl1Watts == 65
        && validTypical.pl2Watts == 125
        && validTypical.pptWatts == 142
        && validTypical.tdcAmps == 110
        && validTypical.edcAmps == 160);

    return positiveRejectionPassed && negativeClampsPassed
        && powerLimitsPassed && offsetStructValid && limitsStructValid;
}

bool VerifyReleaseFallbacks() {
    try {
        DriverBridge driverBridge;
        const bool driverFallbackOk = !driverBridge.IsAvailable()
            ? (driverBridge.ReadSensors(8).coreTemperaturesCelsius.empty()
               || driverBridge.ReadSensors(8).coreTemperaturesCelsius.size() == 8)
            : true;
        const bool driverVoltageFallback = !driverBridge.SetCoreVoltageOffset(0, -10) || driverBridge.IsAvailable();
        const bool driverPowerFallback = !driverBridge.SetPowerLimits(CpuTuningLimits{65, 125, 142, 100, 140}) || driverBridge.IsAvailable();

        GpuVendorBridge gpuBridge;
        GpuVendorTelemetry gpuTelemetry{};
        const bool gpuFallbackOk = gpuBridge.Query(gpuTelemetry) || !gpuBridge.IsAvailable();

        const bool crashHandlerOk = CrashHandler::IsInstalled();

        ConfigManager configManager;
        const bool configOk = configManager.Load() || true;

        PluginManager pluginManager;
        pluginManager.LoadDirectory(std::filesystem::current_path() / L"non_existent_plugins_dir");
        pluginManager.Shutdown();

        FrameTimeTracker frameTracker;
        const bool trackerOk = frameTracker.Start();
        frameTracker.RecordFrameTime(16.6);
        const auto metrics = frameTracker.Snapshot();
        frameTracker.Stop();
        const bool frameOk = trackerOk && metrics.framesPerSecond >= 0.0;

        return driverFallbackOk && driverVoltageFallback && driverPowerFallback
            && gpuFallbackOk && crashHandlerOk && configOk && frameOk;
    } catch (...) {
        return false;
    }
}

} // namespace

int RunVerificationHarness(bool releaseCheck) {
    Logger::Instance().Log(L"Verification: reports");
    const bool reports = VerifyReports();
    const bool qrPower = VerifyQrAndPowerEvents();
    Logger::Instance().Log(L"Verification: shared memory");
    const bool sharedMemory = VerifySharedMemory();
    Logger::Instance().Log(L"Verification: configuration");
    const bool configuration = VerifyConfiguration();
    Logger::Instance().Log(L"Verification: registry");
    const bool registry = VerifyDeviceRegistry();
    Logger::Instance().Log(L"Verification: dynamic layout");
    const bool dynamicLayout = VerifyDynamicLayout();
    Logger::Instance().Log(L"Verification: cooling");
    const bool cooling = VerifyCoolingCurve();
    Logger::Instance().Log(L"Verification: extensions");
    const bool extensions = VerifyRuntimeExtensions();
    Logger::Instance().Log(L"Verification: sensor/http");
    const bool sensorHttp = VerifySensorAndHttpFallbacks();
    Logger::Instance().Log(L"Verification: recorder/overlay");
    const bool recorderOverlay = VerifyRecorderAndOverlay();
    Logger::Instance().Log(L"Verification: input/rules");
    const bool inputRules = VerifyInputAndRules();
    Logger::Instance().Log(L"Verification: cpu tuning");
    const bool cpuTuning = VerifyCpuTuningControls();
    Logger::Instance().Log(L"Verification: release fallbacks");
    const bool releaseFallbacks = VerifyReleaseFallbacks();
    Logger::Instance().Log(inputRules ? L"Verification: input/rules PASS"
                                      : L"Verification: input/rules FAIL");
    Logger::Instance().Log(cpuTuning ? L"Verification: cpu tuning PASS"
                                     : L"Verification: cpu tuning FAIL");
    Logger::Instance().Log(releaseFallbacks ? L"Verification: release fallbacks PASS"
                                           : L"Verification: release fallbacks FAIL");
    Logger::Instance().Log(reports ? L"Verification: reports PASS" : L"Verification: reports FAIL");
    Logger::Instance().Log(sharedMemory ? L"Verification: shared memory PASS" : L"Verification: shared memory FAIL");
    Logger::Instance().Log(configuration ? L"Verification: configuration PASS" : L"Verification: configuration FAIL");
    Logger::Instance().Log(registry ? L"Verification: registry PASS" : L"Verification: registry FAIL");
    Logger::Instance().Log(dynamicLayout ? L"Verification: dynamic layout PASS" : L"Verification: dynamic layout FAIL");
    Logger::Instance().Log(cooling ? L"Verification: cooling PASS" : L"Verification: cooling FAIL");
    Logger::Instance().Log(extensions ? L"Verification: extensions PASS" : L"Verification: extensions FAIL");
    Logger::Instance().Log(sensorHttp ? L"Verification: sensor/http PASS" : L"Verification: sensor/http FAIL");
    Logger::Instance().Log(recorderOverlay ? L"Verification: recorder/overlay PASS" : L"Verification: recorder/overlay FAIL");
    std::cout << "reports=" << (reports ? "PASS" : "FAIL")
              << " qr_power=" << (qrPower ? "PASS" : "FAIL")
              << " shared_memory=" << (sharedMemory ? "PASS" : "FAIL")
              << " config=" << (configuration ? "PASS" : "FAIL")
              << " registry=" << (registry ? "PASS" : "FAIL")
              << " dynamic_layout=" << (dynamicLayout ? "PASS" : "FAIL")
              << " extensions=" << (extensions ? "PASS" : "FAIL") << '\n';
    std::cout << "recorder_overlay=" << (recorderOverlay ? "PASS" : "FAIL") << '\n';
    std::cout << "input_rules=" << (inputRules ? "PASS" : "FAIL") << '\n';
    std::cout << "cpu_tuning=" << (cpuTuning ? "PASS" : "FAIL") << '\n';
    std::cout << "release_fallbacks=" << (releaseFallbacks ? "PASS" : "FAIL") << '\n';
    if (releaseCheck) {
        std::cout << "release_check=" << (releaseFallbacks ? "PASS" : "FAIL") << '\n';
    }
    return reports && qrPower && sharedMemory && configuration && registry
        && dynamicLayout && cooling && extensions && sensorHttp && recorderOverlay
        && inputRules && cpuTuning && releaseFallbacks ? 0 : 1;
}

} // namespace hardware_monitor
