/**
 * ============================================================================
 * @file      MainWindow.h
 * @brief     Dear ImGui + GLFW + OpenGL 3 desktop shell for CWtango.
 * @project   CWtango — Cross-Platform Morse Code (CW) Training Suite
 * @author    John Durham (KD8UFZ)
 * @date      2026
 * @copyright Copyright (c) 2026 John Durham (KD8UFZ). All rights reserved.
 * @license   MIT License (see LICENSE in repository root)
 *
 * @warning Disclaimer: CWtango is an open-source amateur radio training and
 *          simulation tool provided "as is", without warranty of any kind.
 *          Intended solely for educational CW practice—not for emergency or
 *          unsupervised on-air RF transmission.
 *
 * @details
 * Styled to match the `assets/icon_002.png` brass iambic paddle palette:
 * deep slate (`#0C1623`), brass/amber (`#FF7A00` / `#D98B32`), signal cyan
 * (`#00D2FF`), and crisp off-white text (`#F4F7FB`). Owns the GLFW window,
 * @ref AudioEngine, and @ref KiloKeyerManager, and renders the top hardware
 * toolbar plus the five core training tabs (RX, TX, Sim QSO, Live CW, Profile).
 * ============================================================================
 */

#pragma once

#include "audio/AudioEngine.h"
#include "hardware/KiloKeyerManager.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>

struct GLFWwindow;

namespace cwtango {

/**
 * @struct KeyLogEntry
 * @brief Snapshot of a single key-down or key-up transition for the TX monitor.
 */
struct KeyLogEntry {
    bool keyDown = false;
    bool fromHardware = false;
    std::uint32_t timestampUs = 0;
    double deltaMs = -1.0; ///< Negative for the very first event.
};

/**
 * @class MainWindow
 * @brief Top-level CWtango desktop application shell driven by GLFW + Dear ImGui.
 */
class MainWindow {
public:
    MainWindow();
    ~MainWindow();

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    /**
     * @brief Initializes GLFW, OpenGL 3, Dear ImGui, icon_002, AudioEngine, and KiloKeyerManager.
     * @return True if initialization succeeded and the main loop can run.
     */
    bool initialize();

    /**
     * @brief Runs the main render/event loop until the user closes the window.
     */
    void run();

    /**
     * @brief Cleanly stops hardware/audio threads and destroys OpenGL/GLFW resources.
     */
    void shutdown();

private:
    static void glfwKeyCallback(GLFWwindow* window, int key, int scancode, int action, int mods);
    void handleKeyEvent(bool keyDown, std::uint32_t timestampUs, bool fromHardware);

    void applyTheme();
    void loadWindowIcon();

    void renderTopBar();
    void renderTabs();
    void renderRxTab();
    void renderTxTab();
    void renderPlaceholderTab(const char* title, const char* milestone, const char* details);
    void renderStatusBar();

    GLFWwindow* m_window = nullptr;
    std::unique_ptr<AudioEngine> m_audioEngine;
    std::unique_ptr<KiloKeyerManager> m_keyerManager;

    std::string m_audioStatusText;
    bool m_initialized = false;
    bool m_testButtonHeld = false;
    bool m_spacebarHeld = false;

    // UI-bound DSP parameters (mirrored to AudioEngine atomics on change)
    float m_pitchHz = 650.0f;
    float m_volumePct = 45.0f;
    float m_qrnPct = 0.0f;
    float m_qrmPct = 0.0f;
    float m_qsbDepthPct = 0.0f;
    float m_qsbRateHz = 0.15f;

    // Thread-safe keying state & event log updated from KiloKeyerManager thread
    std::atomic<bool> m_isKeyDown{false};
    mutable std::mutex m_logMutex;
    std::deque<KeyLogEntry> m_keyLog;
    bool m_hasPrevTimestamp = false;
    std::uint32_t m_prevTimestampUs = 0;
};

} // namespace cwtango
