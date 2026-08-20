Hardware Monitor
================

HardwareMonitor.exe runs as a Windows tray daemon and publishes CPU, GPU, memory,
HID profile, IPC, and shared-memory telemetry.

HardwareMonitorOverlay.exe is a lightweight companion reader for the
Local\HardwareMonitor_Telemetry_Mapping shared-memory segment. It can be used by
an in-game DirectX/Vulkan overlay renderer without polling the named pipe.

CLI commands:
  HardwareMonitor.exe --status
  HardwareMonitor.exe --rt 0.4
  HardwareMonitor.exe --lod low|medium|high
  HardwareMonitor.exe --reload-config
  HardwareMonitor.exe --devices
  HardwareMonitor.exe --set-fan <vid:pid> <duty_percent>
  HardwareMonitor.exe --device-status <vid:pid>
  HardwareMonitor.exe --export-metrics
  HardwareMonitor.exe --analyze-session <file.csv|file.json>
  HardwareMonitor.exe --graph-session <file.csv>
  HardwareMonitor.exe --test-hid-polling <vid:pid>
  HardwareMonitor.exe --discover-hid
  HardwareMonitor.exe --verify

Press Ctrl+Shift+F9, choose "Record telemetry session" in the tray menu, or send
the IPC/WebSocket command toggle_record to write buffered traces under:
  %APPDATA%\HardwareMonitor\sessions\

The sample config.ini can be copied to:
  %APPDATA%\HardwareMonitor\config.ini

Plugins are loaded from:
  %APPDATA%\HardwareMonitor\plugins\

Telemetry HTTP endpoints:
  http://127.0.0.1:9182/metrics
  http://127.0.0.1:9182/api/status
  ws://127.0.0.1:9182/ws

  RGB lighting controllers can be configured in devices.json and controlled through
  the dashboard WebSocket using set_rgb commands. Graph sessions emit an adjacent
  .svg report.

  The standalone overlay is hardware-accelerated and click-through. Press
  Ctrl+Shift+O to toggle it.

  Fan curves are configured in the [FanCurves] section with comma-separated
  temperature:duty points. The dashboard supports live curve editing and
  60-second telemetry charts.

Build the NSIS installer explicitly with:
  cpack -G NSIS
