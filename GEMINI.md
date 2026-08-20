# C++ Hardware & Peripheral Manager

## Rules for AI Agent
1. **Toolchain**: CMake with the Ninja generator (`cmake -B build -G Ninja`). Never generate Visual Studio solutions (`.sln` / `.vcxproj`).
2. **Environment**: Standard VS Code terminal with MSVC (`cl.exe`) or Clang.
3. **C++ Standard**: C++20.
4. **Target Platform**: Windows 10/11 x64 (Win32 Native).
5. **Libraries Linked**: `pdh.lib`, `setupapi.lib`, `hid.lib`, `user32.lib`, `shell32.lib`.
6. **Code Quality**:
   - Use RAII for all Windows handles via `WinRAII.hpp`.
   - Prefer `std::jthread` and `std::stop_token` for concurrency.
   - Use `PdhAddEnglishCounterW` for performance counters.