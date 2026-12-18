> **Disclaimer:** CWtango is an open-source amateur radio training and simulation tool provided *"as is"*, without warranty of any kind. It is intended solely for Morse code practice and educational use—not for emergency, safety-of-life, or unsupervised on-air RF transmission. Operators are solely responsible for complying with all applicable amateur radio regulations (such as FCC Part 97) and verifying hardware/RF safety before connecting any keyer or transceiver.

# CWtango

**CWtango** is a native, zero-install, low-latency, cross-platform Morse Code (CW) training suite written in **C++20** by **John Durham (KD8UFZ)**, designed to link automatically with the ESP32-S3 **KiloKeyer** USB hardware device.

## Architecture Highlights (Zero External Framework Installs)
- **UI & Custom Radio Controls:** Dear ImGui + GLFW + OpenGL 3 (pulled automatically via CMake `FetchContent`), themed to match `assets/icon_002.png`.
- **Audio & RF DSP:** Vendored single-header `miniaudio` (`third_party/miniaudio.h`) targeting `<10 ms` latency across CoreAudio (macOS), ALSA/PipeWire/PulseAudio (Linux/RPi 5), and WASAPI (Windows).
- **Hardware Auto-Link:** Native OS serial layer (`src/hardware/SerialPort.*`) using IOKit/POSIX on macOS, sysfs/POSIX on Linux/RPi 5, and SetupAPI/Win32 on Windows.
- **Storage & Networking:** Vendored SQLite3 amalgamation (`third_party/sqlite3.c`) + `IXWebSocket` via CMake `FetchContent`.

## One-Line Build Commands

### macOS (Intel x86_64 & Apple Silicon — Apple Clang)
```bash
cmake -B build && cmake --build build --parallel && open build/CWtango.app
```

### Debian Linux & Raspberry Pi 5 (ARM64 — GCC)
*(Requires only `build-essential`, `cmake`, and standard X11/OpenGL dev headers — zero Qt, zero LLVM)*
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel && ./build/CWtango
```

### Windows (x64 — MSVC)
```powershell
cmake -B build -G "Visual Studio 17 2022" -A x64 && cmake --build build --config Release && .\build\Release\CWtango.exe
```

## Generating API Documentation (Doxygen)
```bash
doxygen docs/Doxyfile
```
HTML documentation is generated into `docs/doxygen/html/index.html`.

## Regenerating Platform Icons
To regenerate `assets/icon_002.icns`, `assets/icon_002.ico`, `docs/icon_002.png`, and `src/ui/AppIconData.h` after updating `assets/icon_002.png`:
```bash
./scripts/generate_icons.sh
```

## License
MIT License — see [LICENSE](LICENSE).
