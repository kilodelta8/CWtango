/**
 * ============================================================================
 * @file      MainWindow.cpp
 * @brief     Dear ImGui + GLFW + OpenGL 3 shell implementation for CWtango.
 * @project   CWtango — Cross-Platform Morse Code (CW) Training Suite
 * @author    John Durham (KD8UFZ)
 * @date      2026
 * @copyright Copyright (c) 2026 John Durham (KD8UFZ). All rights reserved.
 * @license   MIT License (see LICENSE in repository root)
 *
 * @warning Disclaimer: Provided "as is" for educational CW practice only—not
 *          for emergency or unsupervised on-air RF transmission.
 *
 * @details
 * Coordinates three threads cleanly:
 *   1. **Main UI Thread:** Runs the GLFW + OpenGL 3 + Dear ImGui VSync loop,
 *      renders custom `ImDrawList` S-Meter & TX LED indicators, and captures
 *      Spacebar fallback key presses when no text box has keyboard focus.
 *   2. **KiloKeyer Thread:** Delivers hardware-timestamped key transitions via
 *      @ref MainWindow::handleKeyEvent, immediately toggling @ref AudioEngine
 *      and appending to the mutex-protected TX timing log.
 *   3. **miniaudio Real-Time Thread:** Synthesizes click-free sidetone + RF
 *      impairments at `<10 ms` latency without touching UI locks.
 * ============================================================================
 */

#include "ui/MainWindow.h"
#include "ui/AppIconData.h"

#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#include "stb_image.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cwtango {

namespace {

// CWtango brand palette matching assets/icon_002.png
constexpr ImVec4 kColBgSlate     = ImVec4(0.047f, 0.086f, 0.137f, 1.00f); // #0C1623
constexpr ImVec4 kColSurface     = ImVec4(0.075f, 0.133f, 0.208f, 1.00f); // #132235
constexpr ImVec4 kColSurfaceHi   = ImVec4(0.106f, 0.180f, 0.275f, 1.00f); // #1B2E46
constexpr ImVec4 kColAmber       = ImVec4(1.000f, 0.478f, 0.000f, 1.00f); // #FF7A00
constexpr ImVec4 kColBrass       = ImVec4(0.851f, 0.545f, 0.196f, 1.00f); // #D98B32
constexpr ImVec4 kColCyan        = ImVec4(0.000f, 0.824f, 1.000f, 1.00f); // #00D2FF
constexpr ImVec4 kColText        = ImVec4(0.957f, 0.969f, 0.984f, 1.00f); // #F4F7FB
constexpr ImVec4 kColTextMuted   = ImVec4(0.620f, 0.700f, 0.790f, 1.00f);
constexpr ImVec4 kColGreen       = ImVec4(0.240f, 0.820f, 0.480f, 1.00f);

} // namespace

MainWindow::MainWindow()
    : m_audioEngine(std::make_unique<AudioEngine>())
    , m_keyerManager(std::make_unique<KiloKeyerManager>()) {}

MainWindow::~MainWindow() {
    shutdown();
}

bool MainWindow::initialize() {
    if (!glfwInit()) {
        std::fprintf(stderr, "CWtango: Failed to initialize GLFW.\n");
        return false;
    }

    // Request OpenGL 3.2 Core on macOS, OpenGL 3.0+ elsewhere.
#if defined(__APPLE__)
    const char* glslVersion = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
    const char* glslVersion = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif

    m_window = glfwCreateWindow(1080, 700, "CWtango — Morse Code Training Suite (KD8UFZ)", nullptr, nullptr);
    if (!m_window) {
        std::fprintf(stderr, "CWtango: Failed to create GLFW window.\n");
        glfwTerminate();
        return false;
    }

    glfwMakeContextCurrent(m_window);
    glfwSwapInterval(1); // VSync for smooth, low-CPU UI rendering
    glfwSetWindowUserPointer(m_window, this);

    loadWindowIcon();

    // Initialize Dear ImGui context and GLFW + OpenGL3 backends.
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr; // Keep workspace clean of imgui.ini files

    applyTheme();

    ImGui_ImplGlfw_InitForOpenGL(m_window, true);
    ImGui_ImplOpenGL3_Init(glslVersion);

    // Chain our Spacebar straight-key handler alongside ImGui's GLFW key callback.
    glfwSetKeyCallback(m_window, &MainWindow::glfwKeyCallback);

    // Wire KiloKeyerManager events into AudioEngine + thread-safe UI log.
    m_keyerManager->setKeyEventCallback(
        [this](bool keyDown, std::uint32_t timestampUs, bool fromHardware) {
            handleKeyEvent(keyDown, timestampUs, fromHardware);
        });

    // Start low-latency miniaudio playback engine.
    std::string audioErr;
    if (m_audioEngine->start(&audioErr)) {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "Audio: %s — %u Hz (%.2f ms buffer) | Hold Spacebar or key KiloKeyer to test sidetone",
                      m_audioEngine->deviceName().c_str(),
                      m_audioEngine->sampleRate(),
                      m_audioEngine->estimatedLatencyMs());
        m_audioStatusText = buf;
    } else {
        m_audioStatusText = "Audio Offline: " + audioErr;
    }

    // Start background ESP32-S3 KiloKeyer auto-discovery thread.
    m_keyerManager->start();

    m_initialized = true;
    return true;
}

void MainWindow::loadWindowIcon() {
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* pixels = stbi_load_from_memory(
        kAppIconPngData,
        static_cast<int>(kAppIconPngSize),
        &width, &height, &channels, 4);
    if (pixels) {
        GLFWimage icon{};
        icon.width = width;
        icon.height = height;
        icon.pixels = pixels;
        glfwSetWindowIcon(m_window, 1, &icon);
        stbi_image_free(pixels);
    }
}

void MainWindow::applyTheme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding    = 6.0f;
    style.ChildRounding     = 6.0f;
    style.FrameRounding     = 5.0f;
    style.GrabRounding      = 4.0f;
    style.TabRounding       = 5.0f;
    style.WindowPadding     = ImVec2(14.0f, 12.0f);
    style.FramePadding      = ImVec2(10.0f, 6.0f);
    style.ItemSpacing       = ImVec2(10.0f, 8.0f);

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg]         = kColBgSlate;
    c[ImGuiCol_ChildBg]          = kColSurface;
    c[ImGuiCol_PopupBg]          = kColSurface;
    c[ImGuiCol_Border]           = ImVec4(0.18f, 0.29f, 0.42f, 0.70f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.05f, 0.10f, 0.16f, 1.00f);
    c[ImGuiCol_FrameBgHovered]   = kColSurfaceHi;
    c[ImGuiCol_FrameBgActive]    = ImVec4(0.14f, 0.24f, 0.36f, 1.00f);
    c[ImGuiCol_SliderGrab]       = kColAmber;
    c[ImGuiCol_SliderGrabActive] = kColCyan;
    c[ImGuiCol_Button]           = ImVec4(0.12f, 0.22f, 0.34f, 1.00f);
    c[ImGuiCol_ButtonHovered]    = kColBrass;
    c[ImGuiCol_ButtonActive]     = kColAmber;
    c[ImGuiCol_Tab]              = kColSurface;
    c[ImGuiCol_TabHovered]       = kColBrass;
    c[ImGuiCol_TabSelected]      = kColAmber;
    c[ImGuiCol_Header]           = kColSurfaceHi;
    c[ImGuiCol_HeaderHovered]    = kColBrass;
    c[ImGuiCol_HeaderActive]     = kColAmber;
    c[ImGuiCol_Text]             = kColText;
    c[ImGuiCol_TextDisabled]     = kColTextMuted;
}

void MainWindow::glfwKeyCallback(GLFWwindow* window, int key, int scancode, int action, int mods) {
    // Always forward to Dear ImGui first so text inputs and navigation stay intact.
    ImGui_ImplGlfw_KeyCallback(window, key, scancode, action, mods);

    auto* self = static_cast<MainWindow*>(glfwGetWindowUserPointer(window));
    if (!self || key != GLFW_KEY_SPACE) {
        return;
    }

    // Ignore Spacebar keying while the user is typing inside a text field.
    if (ImGui::GetIO().WantTextInput) {
        return;
    }

    if (action == GLFW_PRESS && !self->m_spacebarHeld) {
        self->m_spacebarHeld = true;
        self->m_keyerManager->injectFallbackKeyEvent(true);
    } else if (action == GLFW_RELEASE && self->m_spacebarHeld) {
        self->m_spacebarHeld = false;
        self->m_keyerManager->injectFallbackKeyEvent(false);
    }
}

void MainWindow::handleKeyEvent(bool keyDown, std::uint32_t timestampUs, bool fromHardware) {
    // Drive AudioEngine sidetone immediately for <10 ms end-to-end latency.
    m_audioEngine->setKeyDown(keyDown);
    m_isKeyDown.store(keyDown, std::memory_order_release);

    std::lock_guard<std::mutex> lock(m_logMutex);
    double deltaMs = -1.0;
    if (m_hasPrevTimestamp) {
        const std::uint32_t deltaUs = timestampUs - m_prevTimestampUs;
        deltaMs = static_cast<double>(deltaUs) / 1000.0;
    }
    m_prevTimestampUs = timestampUs;
    m_hasPrevTimestamp = true;

    m_keyLog.push_back(KeyLogEntry{
        .keyDown = keyDown,
        .fromHardware = fromHardware,
        .timestampUs = timestampUs,
        .deltaMs = deltaMs
    });
    if (m_keyLog.size() > 120) {
        m_keyLog.pop_front();
    }
}

void MainWindow::run() {
    if (!m_initialized) {
        return;
    }

    while (!glfwWindowShouldClose(m_window)) {
        glfwPollEvents();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        // Full-viewport borderless root window housing the CWtango workspace.
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        const ImGuiWindowFlags rootFlags =
            ImGuiWindowFlags_NoTitleBar |
            ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoBringToFrontOnFocus;

        ImGui::Begin("CWtangoRoot", nullptr, rootFlags);
        renderTopBar();
        ImGui::Separator();
        ImGui::Spacing();
        renderTabs();
        renderStatusBar();
        ImGui::End();

        ImGui::Render();
        int fbW = 0;
        int fbH = 0;
        glfwGetFramebufferSize(m_window, &fbW, &fbH);
        glViewport(0, 0, fbW, fbH);
        glClearColor(kColBgSlate.x, kColBgSlate.y, kColBgSlate.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(m_window);
    }
}

void MainWindow::renderTopBar() {
    ImGui::TextColored(kColAmber, "CWtango");
    ImGui::SameLine();
    ImGui::TextColored(kColTextMuted, "KD8UFZ");
    ImGui::SameLine(0.0f, 18.0f);

    // Live KiloKeyer connection indicator pill
    const bool connected = m_keyerManager->isConnected();
    if (connected) {
        const std::string port = m_keyerManager->activePortName();
        ImGui::TextColored(kColGreen, "[*] KiloKeyer Connected (%s)", port.c_str());
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", m_keyerManager->activeDeviceInfo().c_str());
        }
    } else {
        ImGui::TextColored(kColBrass, "[o] KiloKeyer Offline (Spacebar Fallback)");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Plug in ESP32-S3 KiloKeyer via USB to auto-connect");
        }
    }

    ImGui::SameLine(0.0f, 18.0f);
    ImGui::TextColored(kColCyan, "Mode: %s",
                       KiloKeyerManager::modeToString(m_keyerManager->currentMode()));

    ImGui::SameLine(0.0f, 24.0f);
    ImGui::SetNextItemWidth(115.0f);
    if (ImGui::SliderFloat("Pitch##top", &m_pitchHz, 400.0f, 900.0f, "%.0f Hz")) {
        m_audioEngine->setSidetoneFrequency(static_cast<double>(m_pitchHz));
    }

    ImGui::SameLine(0.0f, 14.0f);
    ImGui::SetNextItemWidth(95.0f);
    if (ImGui::SliderFloat("Vol##top", &m_volumePct, 0.0f, 100.0f, "%.0f%%")) {
        m_audioEngine->setMasterVolume(static_cast<double>(m_volumePct) / 100.0);
    }

    ImGui::SameLine(0.0f, 16.0f);
    ImGui::Button("Test Key (Hold)");
    const bool heldNow = ImGui::IsItemActive();
    if (heldNow && !m_testButtonHeld) {
        m_testButtonHeld = true;
        m_keyerManager->injectFallbackKeyEvent(true);
    } else if (!heldNow && m_testButtonHeld) {
        m_testButtonHeld = false;
        m_keyerManager->injectFallbackKeyEvent(false);
    }
}

void MainWindow::renderTabs() {
    // Reserve 34 px at the bottom for the status bar.
    const float availHeight = ImGui::GetContentRegionAvail().y - 34.0f;
    ImGui::BeginChild("WorkspaceBody", ImVec2(0.0f, std::max(120.0f, availHeight)), false);

    if (ImGui::BeginTabBar("CWtangoTabs")) {
        if (ImGui::BeginTabItem("RX (Receiving)")) {
            renderRxTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("TX (Transmitting)")) {
            renderTxTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Sim QSO")) {
            renderPlaceholderTab(
                "Training 3: Simulated QSO (Virtual Band)",
                "Scheduled for Milestone 3",
                "- Simulated 40m/20m CW sub-band (7.000-7.070 MHz) with custom ImDrawList Waterfall & VFO Dial\n"
                "- 5-10 background AI stations with distinct callsigns, WPM, fist quirks, and QSB profiles\n"
                "- Mode A (Search & Pounce): tune to CQ stations and complete dynamic RST/QTH/Name exchanges\n"
                "- Mode B (Calling CQ): find a clear frequency, call CQ, and work responding stations\n"
                "- Automatic simulated QSO logging to SQLite with ADIF export");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Live CW")) {
            renderPlaceholderTab(
                "Training 4: Live Online CW",
                "Scheduled for Milestone 4",
                "- Connects via IXWebSocket to the standalone CWtango Relay Server (/server)\n"
                "- Virtual rooms organized by speed & style: 15 WPM, 20+ WPM, and Straight Key (SKCC)\n"
                "- Compact KEY_DOWN / KEY_UP + timestamp packets with ~120 ms client-side jitter buffer");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Profile")) {
            renderPlaceholderTab(
                "Operator Profile & Progression (KD8UFZ)",
                "Scheduled for Milestone 2",
                "- Single-file SQLite3 database (profile.db) compiled directly into CWtango\n"
                "- Tracks Koch level, rolling RX/TX accuracy at target WPM, and total time on key\n"
                "- Per-character error heatmap to weight future RX/TX drills toward weak characters\n"
                "- Saves sidetone presets, KiloKeyer mode defaults, and simulated QSO logbook");
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::EndChild();
}

void MainWindow::renderRxTab() {
    ImGui::Spacing();
    ImGui::TextColored(kColTextMuted,
                       "Milestone 1 Audio & RF Propagation DSP Bench — adjust QRN, QRM, and QSB live "
                       "and hold Spacebar or Test Key to audition the 5 ms click-free sidetone.");
    ImGui::Spacing();

    ImGui::BeginChild("RxDspCard", ImVec2(0.0f, 225.0f), true);
    ImGui::TextColored(kColCyan, "RF Propagation & Noise DSP (Live miniaudio Synthesis)");
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::SetNextItemWidth(340.0f);
    if (ImGui::SliderFloat("QRN (Static & Crashes)", &m_qrnPct, 0.0f, 100.0f, "%.0f%%")) {
        m_audioEngine->setQrnLevel(static_cast<double>(m_qrnPct) / 100.0);
    }

    ImGui::SetNextItemWidth(340.0f);
    if (ImGui::SliderFloat("QRM (Adjacent CW Signals)", &m_qrmPct, 0.0f, 100.0f, "%.0f%%")) {
        m_audioEngine->setQrmLevel(static_cast<double>(m_qrmPct) / 100.0);
    }

    ImGui::SetNextItemWidth(340.0f);
    if (ImGui::SliderFloat("QSB (Fading Depth)", &m_qsbDepthPct, 0.0f, 100.0f, "%.0f%%")) {
        m_audioEngine->setQsbDepth(static_cast<double>(m_qsbDepthPct) / 100.0);
    }

    ImGui::SetNextItemWidth(340.0f);
    if (ImGui::SliderFloat("QSB (Fading LFO Rate)", &m_qsbRateHz, 0.05f, 0.30f, "%.2f Hz")) {
        m_audioEngine->setQsbRateHz(static_cast<double>(m_qsbRateHz));
    }

    // Custom ImDrawList S-Meter indicator responding to key state and QRN floor
    ImGui::Spacing();
    ImGui::TextColored(kColTextMuted, "S-Meter:");
    ImGui::SameLine();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float meterW = 300.0f;
    const float meterH = 16.0f;
    draw->AddRectFilled(p, ImVec2(p.x + meterW, p.y + meterH), IM_COL32(12, 22, 35, 255), 4.0f);

    const float baseFloor = (m_qrnPct / 100.0f) * 0.35f + (m_qrmPct / 100.0f) * 0.20f;
    const float level = std::clamp(m_isKeyDown.load(std::memory_order_acquire) ? 0.92f : baseFloor, 0.02f, 1.0f);
    const ImU32 fillCol = m_isKeyDown.load(std::memory_order_acquire)
        ? IM_COL32(0, 210, 255, 255)
        : IM_COL32(217, 139, 50, 210);
    draw->AddRectFilled(p, ImVec2(p.x + meterW * level, p.y + meterH), fillCol, 4.0f);
    draw->AddRect(p, ImVec2(p.x + meterW, p.y + meterH), IM_COL32(60, 95, 135, 255), 4.0f);
    ImGui::Dummy(ImVec2(meterW, meterH));

    ImGui::EndChild();

    ImGui::Spacing();
    ImGui::BeginChild("RxRoadmap", ImVec2(0.0f, 0.0f), true);
    ImGui::TextColored(kColBrass, "Milestone 2 RX Trainer Roadmap");
    ImGui::Separator();
    ImGui::TextWrapped(
        "- Independent Character Speed (10-40 WPM) & Effective/Farnsworth Speed (5-40 WPM)\n"
        "- Full Koch Method progression (unlocking new characters at >=90%% accuracy)\n"
        "- Live RSS / Wikipedia text fetcher with Blind Mode vs. Live Reveal toggle\n"
        "- Character-level Levenshtein diff grading saved to local SQLite3 profile");
    ImGui::EndChild();
}

void MainWindow::renderTxTab() {
    ImGui::Spacing();
    const bool keyDown = m_isKeyDown.load(std::memory_order_acquire);

    // Custom glowing LED indicator
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 ledPos = ImGui::GetCursorScreenPos();
    const ImVec2 center(ledPos.x + 10.0f, ledPos.y + 10.0f);
    draw->AddCircleFilled(center, 8.0f, keyDown ? IM_COL32(60, 220, 120, 255) : IM_COL32(70, 90, 115, 255));
    ImGui::Dummy(ImVec2(24.0f, 20.0f));
    ImGui::SameLine();
    ImGui::TextColored(keyDown ? kColGreen : kColTextMuted, keyDown ? "KEY DOWN" : "IDLE");

    ImGui::SameLine(0.0f, 20.0f);
    ImGui::TextColored(kColTextMuted, "Key your KiloKeyer or hold Spacebar to inspect microsecond timestamps.");

    ImGui::SameLine(0.0f, 16.0f);
    if (ImGui::Button("Clear Log")) {
        std::lock_guard<std::mutex> lock(m_logMutex);
        m_keyLog.clear();
        m_hasPrevTimestamp = false;
    }

    ImGui::Spacing();
    ImGui::BeginChild("TxLogBox", ImVec2(0.0f, 0.0f), true);
    {
        std::lock_guard<std::mutex> lock(m_logMutex);
        if (m_keyLog.empty()) {
            ImGui::TextColored(kColTextMuted, "Waiting for KiloKeyer packets or Spacebar fallback events...");
        } else {
            for (const auto& entry : m_keyLog) {
                const char* src = entry.fromHardware ? "KiloKeyer" : "Spacebar ";
                const char* st  = entry.keyDown ? "KEY_DOWN" : "KEY_UP  ";
                if (entry.deltaMs >= 0.0) {
                    ImGui::TextColored(entry.keyDown ? kColCyan : kColText,
                                       "[%s] %s  t=%10u us  (dt = %7.2f ms)",
                                       src, st, entry.timestampUs, entry.deltaMs);
                } else {
                    ImGui::TextColored(entry.keyDown ? kColCyan : kColText,
                                       "[%s] %s  t=%10u us  (dt =     ---)",
                                       src, st, entry.timestampUs);
                }
            }
            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 20.0f) {
                ImGui::SetScrollHereY(1.0f);
            }
        }
    }
    ImGui::EndChild();
}

void MainWindow::renderPlaceholderTab(const char* title, const char* milestone, const char* details) {
    ImGui::Spacing();
    ImGui::BeginChild("PlaceholderCard", ImVec2(0.0f, 0.0f), true);
    ImGui::TextColored(kColCyan, "%s", title);
    ImGui::TextColored(kColAmber, "%s", milestone);
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextWrapped("%s", details);
    ImGui::EndChild();
}

void MainWindow::renderStatusBar() {
    ImGui::Separator();
    ImGui::TextColored(kColTextMuted, "%s", m_audioStatusText.c_str());
}

void MainWindow::shutdown() {
    if (!m_initialized) {
        return;
    }
    m_initialized = false;

    m_keyerManager->stop();
    m_audioEngine->stop();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    if (m_window) {
        glfwDestroyWindow(m_window);
        m_window = nullptr;
    }
    glfwTerminate();
}

} // namespace cwtango
