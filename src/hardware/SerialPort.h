/**
 * ============================================================================
 * @file      SerialPort.h
 * @brief     Lightweight, zero-dependency native OS serial port wrapper.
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
 * Implements native USB serial port discovery (including USB VID/PID and
 * product/manufacturer string descriptors) and timed raw binary reads directly
 * on top of each operating system's native APIs:
 *   - **macOS:** IOKit + CoreFoundation + POSIX `termios`
 *   - **Linux / Raspberry Pi 5:** sysfs (`/sys/class/tty`) + POSIX `termios`
 *   - **Windows:** SetupAPI + Win32 `CreateFile` / `ReadFile`
 *
 * Keeping this layer completely self-contained eliminates external serial
 * dependencies while giving @ref cwtango::KiloKeyerManager instant, reliable
 * ESP32-S3 plug-and-play detection across all supported platforms.
 * ============================================================================
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cwtango {

/**
 * @struct SerialPortInfo
 * @brief Metadata describing a discovered OS serial port and its USB parent device.
 */
struct SerialPortInfo {
    std::string portPath;     ///< Device path to open (e.g., /dev/cu.usbmodem1101, /dev/ttyACM0, \\.\COM4).
    std::string displayName;  ///< Short operator-friendly name (e.g., cu.usbmodem1101, ttyACM0, COM4).
    std::string description;  ///< USB product string or OS friendly description.
    std::string manufacturer; ///< USB manufacturer string if available.
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    bool hasVidPid = false;
};

/**
 * @class SerialPort
 * @brief RAII native serial port handle supporting timed reads and clean disconnect detection.
 */
class SerialPort {
public:
    SerialPort() = default;
    ~SerialPort();

    SerialPort(const SerialPort&) = delete;
    SerialPort& operator=(const SerialPort&) = delete;

    /**
     * @brief Enumerates currently attached serial ports with USB VID/PID metadata.
     */
    static std::vector<SerialPortInfo> enumeratePorts();

    /**
     * @brief Opens a serial port in raw 8N1 binary mode (no echo, no flow control).
     * @param portPath OS device path returned by enumeratePorts().
     * @param baudRate Line speed (default 115200; native ESP32-S3 USB CDC ignores baud).
     * @return True if opened and configured successfully.
     */
    bool open(const std::string& portPath, std::uint32_t baudRate = 115200);

    /**
     * @brief Closes the serial port handle if currently open.
     */
    void close();

    /**
     * @brief Returns true if the port is currently open.
     */
    bool isOpen() const;

    /**
     * @brief Reads up to maxBytes with a short timeout so the background thread stays responsive.
     * @param buffer Destination byte buffer.
     * @param maxBytes Maximum number of bytes to read.
     * @param timeoutMs Maximum time to wait for data before returning 0.
     * @param disconnectedOut Set to true if the OS reports the USB device was unplugged.
     * @return Number of bytes read (0 on timeout, -1 on fatal I/O error).
     */
    int read(std::uint8_t* buffer, std::size_t maxBytes, int timeoutMs, bool* disconnectedOut = nullptr);

private:
#if defined(_WIN32)
    void* m_handle = nullptr; ///< Win32 HANDLE (INVALID_HANDLE_VALUE stored as nullptr).
#else
    int m_fd = -1; ///< POSIX file descriptor.
#endif
};

} // namespace cwtango
