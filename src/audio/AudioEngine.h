/**
 * ============================================================================
 * @file      AudioEngine.h
 * @brief     Real-time, low-latency miniaudio sidetone and RF propagation DSP.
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
 * Uses the vendored single-header `miniaudio` library (zero external audio SDK
 * installs) to dynamically bind CoreAudio (macOS), ALSA/PipeWire/PulseAudio
 * (Debian/RPi 5), and WASAPI (Windows) at `<10 ms` latency.
 *
 * Synthesizes a click-free CW sidetone (5 ms raised-cosine rise/fall envelope)
 * mixed with realistic HF band impairments:
 *   - **QRN:** 3-pole pink noise + CW bandpass + randomized atmospheric crashes
 *   - **QRM:** Up to 3 offset adjacent-channel CW interferers
 *   - **QSB:** Slow 0.05–0.30 Hz ionospheric fading LFO
 * ============================================================================
 */

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

struct ma_device;

namespace cwtango {

/**
 * @class AudioEngine
 * @brief Lock-free real-time CW audio synthesizer backed by miniaudio.
 *
 * UI and hardware threads update parameters via atomic setters. The miniaudio
 * data callback runs with zero heap allocations and zero mutex locks.
 */
class AudioEngine {
public:
    /// Native 48 kHz sample rate across CoreAudio, PipeWire, and WASAPI.
    static constexpr std::uint32_t kDefaultSampleRate = 48000;

    /// 128 frames @ 48 kHz yields ~2.67 ms buffer latency (<10 ms target).
    static constexpr std::uint32_t kDefaultPeriodFrames = 128;

    /// 5 ms raised-cosine rise/fall time to eliminate audible key clicks.
    static constexpr double kEnvelopeRampSeconds = 0.005;

    /// Number of background QRM interfering CW signals.
    static constexpr std::size_t kMaxQrmStations = 3;

    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    /**
     * @brief Opens and starts the default low-latency stereo playback device.
     * @param errorOut Optional diagnostic string populated on failure.
     * @return True if playback started cleanly.
     */
    bool start(std::string* errorOut = nullptr);

    /**
     * @brief Cleanly stops and uninitializes the miniaudio playback device.
     */
    void stop();

    bool isRunning() const { return m_running.load(std::memory_order_acquire); }
    std::string deviceName() const { return m_deviceName; }
    std::uint32_t sampleRate() const { return m_sampleRate; }
    double estimatedLatencyMs() const;

    // -----------------------------------------------------------------------
    // Real-time lock-free parameter controls (safe from any thread)
    // -----------------------------------------------------------------------
    void setKeyDown(bool down);
    void setSidetoneFrequency(double freqHz);
    void setMasterVolume(double volume);
    void setQrnLevel(double level);
    void setQrmLevel(double level);
    void setQsbDepth(double depth);
    void setQsbRateHz(double rateHz);

private:
    /**
     * @struct QrmStation
     * @brief Independent adjacent-channel CW interferer offset by +/-100-400 Hz.
     */
    struct QrmStation {
        double freqOffsetHz = 200.0;
        double phase = 0.0;
        double envelope = 0.0;
        double relativeGain = 0.35;
        std::uint32_t samplesRemaining = 0;
        std::uint32_t ditSamples = 2880;
        bool keyDown = false;
    };

    static void dataCallbackTrampoline(ma_device* pDevice,
                                       void* pOutput,
                                       const void* pInput,
                                       std::uint32_t frameCount);

    void processAudio(float* out, std::uint32_t nFrames);
    float nextWhiteNoise();
    float nextQrnSample();
    float nextQrmSample(double baseFreqHz, double invSampleRate, double envStep);

    struct Impl;
    std::unique_ptr<Impl> m_impl;

    std::uint32_t m_sampleRate = kDefaultSampleRate;
    std::uint32_t m_periodFrames = kDefaultPeriodFrames;
    std::string m_deviceName;
    std::atomic<bool> m_running{false};

    // Atomic parameters shared between UI/Keyer threads and the audio callback.
    std::atomic<bool> m_keyDown{false};
    std::atomic<double> m_sidetoneFreqHz{650.0};
    std::atomic<double> m_masterVolume{0.45};
    std::atomic<double> m_qrnLevel{0.0};
    std::atomic<double> m_qrmLevel{0.0};
    std::atomic<double> m_qsbDepth{0.0};
    std::atomic<double> m_qsbRateHz{0.15};

    // Audio-thread-only DSP state.
    double m_sidetonePhase = 0.0;
    double m_envelopeProgress = 0.0;
    double m_qsbPhase = 0.0;

    // QRN PRNG + Paul Kellet 3-pole pink noise + CW bandpass + lightning crash state.
    std::uint32_t m_rngState = 0x73A9C15Du;
    double m_pinkB0 = 0.0;
    double m_pinkB1 = 0.0;
    double m_pinkB2 = 0.0;
    double m_qrnLowpass = 0.0;
    double m_qrnHighpass = 0.0;
    double m_qrnPrevIn = 0.0;
    double m_crashAmplitude = 0.0;

    std::array<QrmStation, kMaxQrmStations> m_qrmStations;
};

} // namespace cwtango
