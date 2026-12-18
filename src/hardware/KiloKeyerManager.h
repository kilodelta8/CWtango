/**
 * ============================================================================
 * @file      KiloKeyerManager.h
 * @brief     Background USB auto-discovery and binary frame decoder for KiloKeyer.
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
 * Spawns a lightweight `std::thread` that continuously watches for an attached
 * ESP32-S3 **KiloKeyer** USB device, opens it automatically without manual port
 * selection, and decodes incoming 5-byte hardware-timestamped state transitions.
 * Because timestamps originate from the ESP32-S3's microsecond hardware timer,
 * host USB scheduling jitter cannot distort WPM or `1:3:1:3:7` rhythm scoring.
 * ============================================================================
 */

#pragma once

#include "hardware/SerialPort.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cwtango {

/**
 * @class KiloKeyerManager
 * @brief Pure C++20 background hardware link manager for the ESP32-S3 KiloKeyer.
 */
class KiloKeyerManager {
public:
    /// ESP32-S3 Espressif USB Vendor ID used by default on KiloKeyer hardware.
    static constexpr std::uint16_t kEspressifVid = 0x303A;

    /// Standard Espressif USB Serial/JTAG PID (accepted alongside custom KiloKeyer PIDs).
    static constexpr std::uint16_t kEsp32S3DefaultPid = 0x1001;

    /// Compact 5-byte binary frame: [1-byte Opcode][4-byte little-endian uint32 timestamp_us].
    static constexpr std::size_t kPacketSizeBytes = 5;

    /**
     * @enum PacketType
     * @brief First-byte opcode sent by the ESP32-S3 KiloKeyer firmware.
     */
    enum class PacketType : std::uint8_t {
        KeyUp           = 0x00, ///< Key or paddle released (carrier off).
        KeyDown         = 0x01, ///< Key or paddle depressed (carrier on).
        ModeStraightKey = 0x10, ///< Momentary mode switch set to Straight Key.
        ModeIambic      = 0x11, ///< Momentary mode switch set to Iambic paddle.
        ModeAudioPass   = 0x12  ///< Momentary mode switch set to Audio/Keyer Passthrough.
    };

    /**
     * @enum KeyerMode
     * @brief Reflects the KiloKeyer's three-mode cycling momentary switch.
     */
    enum class KeyerMode {
        StraightKey,
        Iambic,
        AudioPassthrough
    };

    using ConnectionCallback = std::function<void(bool connected, const std::string& portName, const std::string& deviceInfo)>;
    using KeyEventCallback   = std::function<void(bool keyDown, std::uint32_t timestampUs, bool fromHardware)>;
    using ModeCallback       = std::function<void(KeyerMode mode)>;

    KiloKeyerManager();
    ~KiloKeyerManager();

    KiloKeyerManager(const KiloKeyerManager&) = delete;
    KiloKeyerManager& operator=(const KiloKeyerManager&) = delete;

    /**
     * @brief Registers callbacks invoked on hardware connection, key transitions, and mode changes.
     * @note Callbacks may be invoked from the background worker thread or the UI thread (fallback);
     *       consumers must synchronize shared UI state appropriately.
     */
    void setConnectionCallback(ConnectionCallback cb);
    void setKeyEventCallback(KeyEventCallback cb);
    void setModeCallback(ModeCallback cb);

    /**
     * @brief Starts the background USB auto-discovery and serial reader thread.
     */
    void start();

    /**
     * @brief Signals the background thread to exit cleanly and joins it.
     */
    void stop();

    /**
     * @brief Injects a keyboard/mouse fallback key transition (e.g., Spacebar emulation).
     *
     * Generates a monotonic 32-bit microsecond timestamp matching the units of
     * the ESP32-S3 hardware timer so downstream decoders treat hardware and
     * offline keyboard keying identically.
     */
    void injectFallbackKeyEvent(bool keyDown);

    /**
     * @brief Thread-safe status accessors for UI rendering.
     */
    bool isConnected() const { return m_connected.load(std::memory_order_acquire); }
    KeyerMode currentMode() const { return m_currentMode.load(std::memory_order_acquire); }
    std::string activePortName() const;
    std::string activeDeviceInfo() const;

    /**
     * @brief Converts a KeyerMode enum to a concise UI label.
     */
    static const char* modeToString(KeyerMode mode);

private:
    void workerLoop();
    bool tryAutoConnect();
    void parseIncomingBytes(const std::uint8_t* data, std::size_t count);
    static bool isKiloKeyerPort(const SerialPortInfo& info);
    static bool isValidOpcode(std::uint8_t opcode);
    static bool containsCaseInsensitive(const std::string& text, const char* needle);

    SerialPort m_serial;
    std::vector<std::uint8_t> m_rxBuffer;
    std::thread m_workerThread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_connected{false};
    std::atomic<KeyerMode> m_currentMode{KeyerMode::StraightKey};

    mutable std::mutex m_metaMutex;
    std::string m_activePortName;
    std::string m_activeDeviceInfo;

    mutable std::mutex m_callbackMutex;
    ConnectionCallback m_onConnection;
    KeyEventCallback m_onKeyEvent;
    ModeCallback m_onMode;

    std::chrono::steady_clock::time_point m_fallbackEpoch;
};

} // namespace cwtango
