/**
 * ============================================================================
 * @file      main.cpp
 * @brief     Application entry point for CWtango (Dear ImGui + GLFW + OpenGL 3).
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
 * Instantiates @ref cwtango::MainWindow, initializes the graphics, audio, and
 * KiloKeyer hardware subsystems, runs the interactive event loop, and performs
 * deterministic teardown on window close.
 * ============================================================================
 */

#include "ui/MainWindow.h"

#include <cstdlib>

int main() {
    cwtango::MainWindow app;
    if (!app.initialize()) {
        return EXIT_FAILURE;
    }
    app.run();
    app.shutdown();
    return EXIT_SUCCESS;
}
