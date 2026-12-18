/**
 * ============================================================================
 * @file      SerialPort.cpp
 * @brief     Cross-platform native serial port enumeration and raw binary I/O.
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
 * Why raw mode + DTR assertion?
 *  1. The ESP32-S3 KiloKeyer streams compact 5-byte binary frames that freely
 *     contain bytes such as `0x00`, `0x0A`, `0x11`, and `0x13`. On POSIX
 *     systems, `cfmakeraw()` disables canonical line editing and XON/XOFF
 *     software flow control so the kernel never swallows or translates bytes.
 *  2. Espressif's TinyUSB CDC stack often waits for the host to assert DTR
 *     before flushing outbound serial buffers. Explicitly raising `TIOCM_DTR`
 *     (POSIX) or `DTR_CONTROL_ENABLE` (Win32) guarantees immediate packet flow
 *     on plug-in.
 * ============================================================================
 */

#include "hardware/SerialPort.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <regstr.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>
#include <IOKit/usb/IOUSBLib.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace cwtango {

namespace {

#if defined(__APPLE__)
/**
 * @brief Converts a CoreFoundation string into a UTF-8 std::string safely.
 */
std::string cfStringToStdString(CFStringRef str) {
    if (!str) {
        return {};
    }
    const CFIndex len = CFStringGetLength(str);
    const CFIndex maxSize = CFStringGetMaximumSizeForEncoding(len, kCFStringEncodingUTF8) + 1;
    std::string out(static_cast<std::size_t>(maxSize), '\0');
    if (CFStringGetCString(str, out.data(), maxSize, kCFStringEncodingUTF8)) {
        out.resize(std::strlen(out.c_str()));
        return out;
    }
    return {};
}

/**
 * @brief Searches up the IORegistry parent chain for an integer USB property (VID/PID).
 */
bool readIoRegistryInt(io_object_t service, CFStringRef key, std::uint16_t& outVal) {
    CFTypeRef ref = IORegistryEntrySearchCFProperty(
        service,
        kIOServicePlane,
        key,
        kCFAllocatorDefault,
        kIORegistryIterateRecursively | kIORegistryIterateParents);
    if (!ref) {
        return false;
    }
    bool ok = false;
    if (CFGetTypeID(ref) == CFNumberGetTypeID()) {
        int val = 0;
        if (CFNumberGetValue(static_cast<CFNumberRef>(ref), kCFNumberIntType, &val)) {
            outVal = static_cast<std::uint16_t>(val & 0xFFFF);
            ok = true;
        }
    }
    CFRelease(ref);
    return ok;
}

/**
 * @brief Searches up the IORegistry parent chain for a string USB property.
 */
std::string readIoRegistryString(io_object_t service, CFStringRef key) {
    CFTypeRef ref = IORegistryEntrySearchCFProperty(
        service,
        kIOServicePlane,
        key,
        kCFAllocatorDefault,
        kIORegistryIterateRecursively | kIORegistryIterateParents);
    if (!ref) {
        return {};
    }
    std::string result;
    if (CFGetTypeID(ref) == CFStringGetTypeID()) {
        result = cfStringToStdString(static_cast<CFStringRef>(ref));
    }
    CFRelease(ref);
    return result;
}
#endif

#if !defined(_WIN32) && !defined(__APPLE__)
/**
 * @brief Reads a single trimmed line from a Linux sysfs attribute file.
 */
std::string readSysfsLine(const std::filesystem::path& p) {
    std::ifstream file(p);
    if (!file.is_open()) {
        return {};
    }
    std::string line;
    std::getline(file, line);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
    }
    return line;
}
#endif

#if defined(_WIN32)
/**
 * @brief Parses a 4-digit hex VID_XXXX or PID_XXXX token from a Windows PnP Hardware ID string.
 */
bool extractHexToken(const std::string& haystack, const char* prefix, std::uint16_t& outVal) {
    std::string upper = haystack;
    std::transform(upper.begin(), upper.end(), upper.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const std::size_t pos = upper.find(prefix);
    if (pos == std::string::npos || pos + std::strlen(prefix) + 4 > upper.size()) {
        return false;
    }
    try {
        outVal = static_cast<std::uint16_t>(
            std::stoul(upper.substr(pos + std::strlen(prefix), 4), nullptr, 16));
        return true;
    } catch (...) {
        return false;
    }
}
#endif

} // namespace

SerialPort::~SerialPort() {
    close();
}

std::vector<SerialPortInfo> SerialPort::enumeratePorts() {
    std::vector<SerialPortInfo> ports;

#if defined(__APPLE__)
    CFMutableDictionaryRef matching = IOServiceMatching(kIOSerialBSDServiceValue);
    if (!matching) {
        return ports;
    }

    io_iterator_t iter = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iter) != KERN_SUCCESS) {
        return ports;
    }

    io_object_t service = 0;
    while ((service = IOIteratorNext(iter)) != 0) {
        CFTypeRef calloutRef = IORegistryEntryCreateCFProperty(
            service, CFSTR(kIOCalloutDeviceKey), kCFAllocatorDefault, 0);
        if (calloutRef && CFGetTypeID(calloutRef) == CFStringGetTypeID()) {
            SerialPortInfo info;
            info.portPath = cfStringToStdString(static_cast<CFStringRef>(calloutRef));
            const std::size_t slash = info.portPath.find_last_of('/');
            info.displayName = (slash == std::string::npos) ? info.portPath : info.portPath.substr(slash + 1);

            std::uint16_t vid = 0;
            std::uint16_t pid = 0;
            if (readIoRegistryInt(service, CFSTR(kUSBVendorID), vid) &&
                readIoRegistryInt(service, CFSTR(kUSBProductID), pid)) {
                info.vendorId = vid;
                info.productId = pid;
                info.hasVidPid = true;
            }
            info.description = readIoRegistryString(service, CFSTR(kUSBProductString));
            info.manufacturer = readIoRegistryString(service, CFSTR(kUSBVendorString));
            ports.push_back(std::move(info));
        }
        if (calloutRef) {
            CFRelease(calloutRef);
        }
        IOObjectRelease(service);
    }
    IOObjectRelease(iter);

#elif defined(_WIN32)
    HDEVINFO devInfo = SetupDiGetClassDevsA(
        &GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
    if (devInfo == INVALID_HANDLE_VALUE) {
        return ports;
    }

    SP_DEVINFO_DATA devData{};
    devData.cbSize = sizeof(SP_DEVINFO_DATA);

    for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devData); ++i) {
        HKEY hKey = SetupDiOpenDevRegKey(
            devInfo, &devData, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (hKey == INVALID_HANDLE_VALUE) {
            continue;
        }

        char portNameBuf[64]{};
        DWORD portNameLen = sizeof(portNameBuf);
        DWORD regType = 0;
        const LONG status = RegQueryValueExA(
            hKey, "PortName", nullptr, &regType,
            reinterpret_cast<LPBYTE>(portNameBuf), &portNameLen);
        RegCloseKey(hKey);

        if (status != ERROR_SUCCESS || std::strncmp(portNameBuf, "COM", 3) != 0) {
            continue;
        }

        SerialPortInfo info;
        info.displayName = portNameBuf;
        info.portPath = std::string("\\\\.\\") + info.displayName;

        char friendlyBuf[256]{};
        if (SetupDiGetDeviceRegistryPropertyA(
                devInfo, &devData, SPDRP_FRIENDLYNAME, nullptr,
                reinterpret_cast<PBYTE>(friendlyBuf), sizeof(friendlyBuf), nullptr)) {
            info.description = friendlyBuf;
        }

        char mfgBuf[256]{};
        if (SetupDiGetDeviceRegistryPropertyA(
                devInfo, &devData, SPDRP_MFG, nullptr,
                reinterpret_cast<PBYTE>(mfgBuf), sizeof(mfgBuf), nullptr)) {
            info.manufacturer = mfgBuf;
        }

        char hwIdBuf[512]{};
        if (SetupDiGetDeviceRegistryPropertyA(
                devInfo, &devData, SPDRP_HARDWAREID, nullptr,
                reinterpret_cast<PBYTE>(hwIdBuf), sizeof(hwIdBuf), nullptr)) {
            std::uint16_t vid = 0;
            std::uint16_t pid = 0;
            if (extractHexToken(hwIdBuf, "VID_", vid) && extractHexToken(hwIdBuf, "PID_", pid)) {
                info.vendorId = vid;
                info.productId = pid;
                info.hasVidPid = true;
            }
        }
        ports.push_back(std::move(info));
    }

    SetupDiDestroyDeviceInfoList(devInfo);

#else
    namespace fs = std::filesystem;
    const fs::path ttyRoot("/sys/class/tty");
    if (!fs::exists(ttyRoot)) {
        return ports;
    }

    for (const auto& entry : fs::directory_iterator(ttyRoot)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("ttyACM", 0) != 0 && name.rfind("ttyUSB", 0) != 0) {
            continue;
        }

        SerialPortInfo info;
        info.displayName = name;
        info.portPath = "/dev/" + name;

        // Walk up from /sys/class/tty/<name>/device to find USB idVendor/idProduct.
        std::error_code ec;
        fs::path devPath = fs::canonical(entry.path() / "device", ec);
        if (!ec) {
            for (int depth = 0; depth < 4 && !devPath.empty(); ++depth) {
                const std::string vidStr = readSysfsLine(devPath / "idVendor");
                const std::string pidStr = readSysfsLine(devPath / "idProduct");
                if (!vidStr.empty() && !pidStr.empty()) {
                    try {
                        info.vendorId = static_cast<std::uint16_t>(std::stoul(vidStr, nullptr, 16));
                        info.productId = static_cast<std::uint16_t>(std::stoul(pidStr, nullptr, 16));
                        info.hasVidPid = true;
                    } catch (...) {
                    }
                    info.description = readSysfsLine(devPath / "product");
                    info.manufacturer = readSysfsLine(devPath / "manufacturer");
                    break;
                }
                devPath = devPath.parent_path();
            }
        }

        ports.push_back(std::move(info));
    }
#endif

    return ports;
}

bool SerialPort::open(const std::string& portPath, std::uint32_t baudRate) {
    close();

#if defined(_WIN32)
    HANDLE h = CreateFileA(
        portPath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    DCB dcb{};
    dcb.DCBlength = sizeof(DCB);
    if (!GetCommState(h, &dcb)) {
        CloseHandle(h);
        return false;
    }
    dcb.BaudRate = baudRate;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fDtrControl = DTR_CONTROL_ENABLE; // Assert DTR for ESP32-S3 TinyUSB CDC
    dcb.fRtsControl = RTS_CONTROL_DISABLE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    if (!SetCommState(h, &dcb)) {
        CloseHandle(h);
        return false;
    }

    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = 10;
    timeouts.ReadTotalTimeoutConstant = 25;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    SetCommTimeouts(h, &timeouts);

    m_handle = static_cast<void*>(h);
    return true;

#else
    const int fd = ::open(portPath.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        return false;
    }

    struct termios tty{};
    if (tcgetattr(fd, &tty) != 0) {
        ::close(fd);
        return false;
    }

    // Configure raw 8N1 binary mode so bytes like 0x00, 0x0A, 0x11, 0x13 are
    // never mangled by POSIX line-discipline processing.
    cfmakeraw(&tty);
    tty.c_cflag |= (CLOCAL | CREAD);
    tty.c_cflag &= ~CRTSCTS;

    speed_t speed = B115200;
    if (baudRate == 9600) speed = B9600;
    else if (baudRate == 57600) speed = B57600;
    else if (baudRate == 230400) speed = B230400;
    cfsetispeed(&tty, speed);
    cfsetospeed(&tty, speed);

    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;

    if (tcsetattr(fd, TCSANOW, &tty) != 0) {
        ::close(fd);
        return false;
    }

    // Assert DTR so ESP32-S3 TinyUSB CDC starts transmitting immediately.
    int modemBits = 0;
    if (ioctl(fd, TIOCMGET, &modemBits) == 0) {
        modemBits |= TIOCM_DTR;
        ioctl(fd, TIOCMSET, &modemBits);
    }

    m_fd = fd;
    return true;
#endif
}

void SerialPort::close() {
#if defined(_WIN32)
    if (m_handle) {
        CloseHandle(static_cast<HANDLE>(m_handle));
        m_handle = nullptr;
    }
#else
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
#endif
}

bool SerialPort::isOpen() const {
#if defined(_WIN32)
    return m_handle != nullptr;
#else
    return m_fd >= 0;
#endif
}

int SerialPort::read(std::uint8_t* buffer, std::size_t maxBytes, int timeoutMs, bool* disconnectedOut) {
    if (disconnectedOut) {
        *disconnectedOut = false;
    }
    if (!isOpen() || !buffer || maxBytes == 0) {
        return -1;
    }

#if defined(_WIN32)
    (void)timeoutMs;
    DWORD bytesRead = 0;
    if (!ReadFile(static_cast<HANDLE>(m_handle), buffer, static_cast<DWORD>(maxBytes), &bytesRead, nullptr)) {
        if (disconnectedOut) {
            *disconnectedOut = true;
        }
        return -1;
    }
    return static_cast<int>(bytesRead);

#else
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(m_fd, &readSet);

    struct timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;

    const int ready = select(m_fd + 1, &readSet, nullptr, nullptr, &tv);
    if (ready < 0) {
        if (errno == EINTR) {
            return 0;
        }
        if (disconnectedOut) {
            *disconnectedOut = true;
        }
        return -1;
    }
    if (ready == 0) {
        return 0; // Timed out cleanly
    }

    const ssize_t n = ::read(m_fd, buffer, maxBytes);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return 0;
        }
        if (disconnectedOut) {
            *disconnectedOut = true;
        }
        return -1;
    }
    if (n == 0) {
        // EOF on a USB CDC device indicates the cable was unplugged.
        if (disconnectedOut) {
            *disconnectedOut = true;
        }
        return -1;
    }
    return static_cast<int>(n);
#endif
}

} // namespace cwtango
