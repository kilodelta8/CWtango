/**
 * ============================================================================
 * @file      KiloKeyerManager.cpp
 * @brief     Implementation of KiloKeyer USB auto-discovery and frame decoding.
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
 * Binary wire format (5 bytes per event, little-endian):
 * @code
 *   Byte 0:     Opcode (0x00=KEY_UP, 0x01=KEY_DOWN, 0x10..0x12=Mode switch)
 *   Bytes 1..4: uint32_t microsecond timestamp from the ESP32-S3 MCU clock
 * @endcode
 * If USB hot-plugging or boot-time console text introduces stray bytes,
 * @ref KiloKeyerManager::parseIncomingBytes discards one byte at a time until
 * a valid opcode aligns at index 0, making recovery completely automatic.
 * ============================================================================
 */

#include "hardware/KiloKeyerManager.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace cwtango {

KiloKeyerManager::KiloKeyerManager()
    : m_fallbackEpoch(std::chrono::steady_clock::now()) {
    m_rxBuffer.reserve(256);
}

KiloKeyerManager::~KiloKeyerManager() {
    stop();
}

void KiloKeyerManager::setConnectionCallback(ConnectionCallback cb) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_onConnection = std::move(cb);
}

void KiloKeyerManager::setKeyEventCallback(KeyEventCallback cb) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_onKeyEvent = std::move(cb);
}

void KiloKeyerManager::setModeCallback(ModeCallback cb) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_onMode = std::move(cb);
}

void KiloKeyerManager::start() {
    if (m_running.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    m_workerThread = std::thread(&KiloKeyerManager::workerLoop, this);
}

void KiloKeyerManager::stop() {
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
    m_serial.close();
    m_connected.store(false, std::memory_order_release);
}

void KiloKeyerManager::injectFallbackKeyEvent(bool keyDown) {
    const auto now = std::chrono::steady_clock::now();
    const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
        now - m_fallbackEpoch).count();
    const auto timestampUs = static_cast<std::uint32_t>(elapsedUs & 0xFFFFFFFFULL);

    KeyEventCallback cb;
    {
        std::lock_guard<std::mutex> lock(m_callbackMutex);
        cb = m_onKeyEvent;
    }
    if (cb) {
        cb(keyDown, timestampUs, /*fromHardware=*/false);
    }
}

std::string KiloKeyerManager::activePortName() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_activePortName;
}

std::string KiloKeyerManager::activeDeviceInfo() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_activeDeviceInfo;
}

const char* KiloKeyerManager::modeToString(KeyerMode mode) {
    switch (mode) {
        case KeyerMode::StraightKey:
            return "Straight Key";
        case KeyerMode::Iambic:
            return "Iambic";
        case KeyerMode::AudioPassthrough:
            return "Audio Passthrough";
    }
    return "Unknown";
}

bool KiloKeyerManager::containsCaseInsensitive(const std::string& text, const char* needle) {
    const std::size_t needleLen = std::strlen(needle);
    if (needleLen == 0 || text.size() < needleLen) {
        return false;
    }
    auto it = std::search(
        text.begin(), text.end(),
        needle, needle + needleLen,
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        });
    return it != text.end();
}

bool KiloKeyerManager::isKiloKeyerPort(const SerialPortInfo& info) {
    // Primary match: explicit "KiloKeyer" USB descriptor string.
    if (containsCaseInsensitive(info.description, "KiloKeyer") ||
        containsCaseInsensitive(info.manufacturer, "KiloKeyer")) {
        return true;
    }

    // Secondary match: Espressif ESP32-S3 VID with default USB-CDC/JTAG PID
    // or custom Espressif PID range (0x8000-0x8FFF).
    if (info.hasVidPid && info.vendorId == kEspressifVid) {
        if (info.productId == kEsp32S3DefaultPid ||
            (info.productId >= 0x8000 && info.productId <= 0x8FFF)) {
            return true;
        }
    }

    return false;
}

bool KiloKeyerManager::isValidOpcode(std::uint8_t opcode) {
    switch (static_cast<PacketType>(opcode)) {
        case PacketType::KeyUp:
        case PacketType::KeyDown:
        case PacketType::ModeStraightKey:
        case PacketType::ModeIambic:
        case PacketType::ModeAudioPass:
            return true;
    }
    return false;
}

bool KiloKeyerManager::tryAutoConnect() {
    const auto ports = SerialPort::enumeratePorts();
    for (const auto& info : ports) {
        if (!isKiloKeyerPort(info)) {
            continue;
        }
        if (m_serial.open(info.portPath, 115200)) {
            m_rxBuffer.clear();
            const std::string desc = info.description.empty()
                ? "ESP32-S3 KiloKeyer"
                : info.description;
            const std::string devInfo = desc + " (" + info.portPath + ")";
            {
                std::lock_guard<std::mutex> lock(m_metaMutex);
                m_activePortName = info.displayName;
                m_activeDeviceInfo = devInfo;
            }
            m_connected.store(true, std::memory_order_release);

            ConnectionCallback cb;
            {
                std::lock_guard<std::mutex> lock(m_callbackMutex);
                cb = m_onConnection;
            }
            if (cb) {
                cb(true, info.displayName, devInfo);
            }
            return true;
        }
    }
    return false;
}

void KiloKeyerManager::parseIncomingBytes(const std::uint8_t* data, std::size_t count) {
    m_rxBuffer.insert(m_rxBuffer.end(), data, data + count);

    // Decode all complete 5-byte frames. If a non-opcode byte appears (e.g.,
    // ESP32 boot log or mid-packet plug-in), drop one byte at a time to re-lock.
    while (m_rxBuffer.size() >= kPacketSizeBytes) {
        const std::uint8_t opcode = m_rxBuffer[0];
        if (!isValidOpcode(opcode)) {
            m_rxBuffer.erase(m_rxBuffer.begin());
            continue;
        }

        const std::uint32_t timestampUs =
            static_cast<std::uint32_t>(m_rxBuffer[1]) |
            (static_cast<std::uint32_t>(m_rxBuffer[2]) << 8) |
            (static_cast<std::uint32_t>(m_rxBuffer[3]) << 16) |
            (static_cast<std::uint32_t>(m_rxBuffer[4]) << 24);

        m_rxBuffer.erase(m_rxBuffer.begin(), m_rxBuffer.begin() + kPacketSizeBytes);

        KeyEventCallback keyCb;
        ModeCallback modeCb;
        {
            std::lock_guard<std::mutex> lock(m_callbackMutex);
            keyCb = m_onKeyEvent;
            modeCb = m_onMode;
        }

        switch (static_cast<PacketType>(opcode)) {
            case PacketType::KeyUp:
                if (keyCb) keyCb(false, timestampUs, /*fromHardware=*/true);
                break;
            case PacketType::KeyDown:
                if (keyCb) keyCb(true, timestampUs, /*fromHardware=*/true);
                break;
            case PacketType::ModeStraightKey:
                m_currentMode.store(KeyerMode::StraightKey, std::memory_order_release);
                if (modeCb) modeCb(KeyerMode::StraightKey);
                break;
            case PacketType::ModeIambic:
                m_currentMode.store(KeyerMode::Iambic, std::memory_order_release);
                if (modeCb) modeCb(KeyerMode::Iambic);
                break;
            case PacketType::ModeAudioPass:
                m_currentMode.store(KeyerMode::AudioPassthrough, std::memory_order_release);
                if (modeCb) modeCb(KeyerMode::AudioPassthrough);
                break;
        }
    }
}

void KiloKeyerManager::workerLoop() {
    std::uint8_t chunk[64];

    while (m_running.load(std::memory_order_acquire)) {
        if (!m_serial.isOpen()) {
            if (!tryAutoConnect()) {
                // Poll at ~2 Hz in 50 ms increments so stop() returns promptly.
                for (int i = 0; i < 10 && m_running.load(std::memory_order_acquire); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
            }
            continue;
        }

        bool disconnected = false;
        const int n = m_serial.read(chunk, sizeof(chunk), /*timeoutMs=*/25, &disconnected);
        if (n > 0) {
            parseIncomingBytes(chunk, static_cast<std::size_t>(n));
        } else if (disconnected || n < 0) {
            m_serial.close();
            m_rxBuffer.clear();
            {
                std::lock_guard<std::mutex> lock(m_metaMutex);
                m_activePortName.clear();
                m_activeDeviceInfo = "Disconnected";
            }
            m_connected.store(false, std::memory_order_release);

            ConnectionCallback cb;
            {
                std::lock_guard<std::mutex> lock(m_callbackMutex);
                cb = m_onConnection;
            }
            if (cb) {
                cb(false, {}, "Disconnected");
            }
        }
    }
}

} // namespace cwtango
