/**
 * ============================================================================
 * @file      AudioEngine.cpp
 * @brief     Real-time miniaudio CW sidetone and RF propagation DSP core.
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
 * Real-time DSP architecture notes (zero allocations, zero locks in callback):
 *  - **Sidetone Envelope:** Advances a linear ramp progress value `t` in `[0, 1]`
 *    over 5 ms and maps it through the raised-cosine (Hann) curve
 *    `0.5 * (1 - cos(pi * t))`. Because the first derivative is zero at both
 *    endpoints, keying produces zero audible clicks or spectral splatter.
 *  - **QRN (Static):** Combines Paul Kellet's economical 3-pole pink noise
 *    filter with a gentle CW-receiver bandpass (~300–1400 Hz) and exponentially
 *    decaying randomized lightning crashes.
 *  - **QRM (Interference):** Runs three independent offset CW oscillators
 *    (+165 Hz, -235 Hz, +340 Hz) keying pseudo-random Morse traffic at 16, 21,
 *    and 26 WPM with their own 5 ms raised-cosine envelopes.
 *  - **QSB (Fading):** Modulates the primary carrier with a slow 0.05–0.30 Hz
 *    sine LFO so the signal smoothly breathes into and out of the noise floor.
 * ============================================================================
 */

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#include "miniaudio.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include "audio/AudioEngine.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cwtango {

namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;

/**
 * @brief Evaluates the raised-cosine (Hann) shaping curve for t in [0, 1].
 */
inline double raisedCosine(double t) {
    return 0.5 * (1.0 - std::cos(std::numbers::pi * t));
}

} // namespace

struct AudioEngine::Impl {
    ma_device device{};
    bool deviceInitialized = false;
};

AudioEngine::AudioEngine()
    : m_impl(std::make_unique<Impl>()) {
    m_qrmStations[0] = QrmStation{
        .freqOffsetHz = 165.0,
        .phase = 0.0,
        .envelope = 0.0,
        .relativeGain = 0.40,
        .samplesRemaining = 4800,
        .ditSamples = static_cast<std::uint32_t>(kDefaultSampleRate * 0.075), // ~16 WPM
        .keyDown = false
    };
    m_qrmStations[1] = QrmStation{
        .freqOffsetHz = -235.0,
        .phase = 0.0,
        .envelope = 0.0,
        .relativeGain = 0.30,
        .samplesRemaining = 9600,
        .ditSamples = static_cast<std::uint32_t>(kDefaultSampleRate * 0.057), // ~21 WPM
        .keyDown = false
    };
    m_qrmStations[2] = QrmStation{
        .freqOffsetHz = 340.0,
        .phase = 0.0,
        .envelope = 0.0,
        .relativeGain = 0.22,
        .samplesRemaining = 14400,
        .ditSamples = static_cast<std::uint32_t>(kDefaultSampleRate * 0.046), // ~26 WPM
        .keyDown = false
    };
}

AudioEngine::~AudioEngine() {
    stop();
}

bool AudioEngine::start(std::string* errorOut) {
    if (m_running.load(std::memory_order_acquire)) {
        return true;
    }

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = kDefaultSampleRate;
    config.periodSizeInFrames = kDefaultPeriodFrames;
    config.performanceProfile = ma_performance_profile_low_latency;
    config.dataCallback = &AudioEngine::dataCallbackTrampoline;
    config.pUserData = this;

    const ma_result initRes = ma_device_init(nullptr, &config, &m_impl->device);
    if (initRes != MA_SUCCESS) {
        if (errorOut) {
            *errorOut = std::string("miniaudio device init failed: ") + ma_result_description(initRes);
        }
        return false;
    }
    m_impl->deviceInitialized = true;

    m_sampleRate = m_impl->device.sampleRate;
    m_periodFrames = m_impl->device.playback.internalPeriodSizeInFrames > 0
        ? m_impl->device.playback.internalPeriodSizeInFrames
        : kDefaultPeriodFrames;
    m_deviceName = m_impl->device.playback.name[0] != '\0'
        ? std::string(m_impl->device.playback.name)
        : std::string("Default Audio Output");

    const ma_result startRes = ma_device_start(&m_impl->device);
    if (startRes != MA_SUCCESS) {
        if (errorOut) {
            *errorOut = std::string("miniaudio device start failed: ") + ma_result_description(startRes);
        }
        ma_device_uninit(&m_impl->device);
        m_impl->deviceInitialized = false;
        return false;
    }

    m_running.store(true, std::memory_order_release);
    return true;
}

void AudioEngine::stop() {
    if (!m_running.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (m_impl && m_impl->deviceInitialized) {
        ma_device_uninit(&m_impl->device);
        m_impl->deviceInitialized = false;
    }
}

double AudioEngine::estimatedLatencyMs() const {
    if (m_sampleRate == 0) {
        return 0.0;
    }
    return (static_cast<double>(m_periodFrames) / static_cast<double>(m_sampleRate)) * 1000.0;
}

void AudioEngine::setKeyDown(bool down) {
    m_keyDown.store(down, std::memory_order_relaxed);
}

void AudioEngine::setSidetoneFrequency(double freqHz) {
    m_sidetoneFreqHz.store(std::clamp(freqHz, 400.0, 900.0), std::memory_order_relaxed);
}

void AudioEngine::setMasterVolume(double volume) {
    m_masterVolume.store(std::clamp(volume, 0.0, 1.0), std::memory_order_relaxed);
}

void AudioEngine::setQrnLevel(double level) {
    m_qrnLevel.store(std::clamp(level, 0.0, 1.0), std::memory_order_relaxed);
}

void AudioEngine::setQrmLevel(double level) {
    m_qrmLevel.store(std::clamp(level, 0.0, 1.0), std::memory_order_relaxed);
}

void AudioEngine::setQsbDepth(double depth) {
    m_qsbDepth.store(std::clamp(depth, 0.0, 1.0), std::memory_order_relaxed);
}

void AudioEngine::setQsbRateHz(double rateHz) {
    m_qsbRateHz.store(std::clamp(rateHz, 0.05, 0.30), std::memory_order_relaxed);
}

void AudioEngine::dataCallbackTrampoline(ma_device* pDevice,
                                         void* pOutput,
                                         const void* /*pInput*/,
                                         std::uint32_t frameCount) {
    if (!pDevice || !pOutput) {
        return;
    }
    auto* engine = static_cast<AudioEngine*>(pDevice->pUserData);
    if (engine) {
        engine->processAudio(static_cast<float*>(pOutput), frameCount);
    }
}

float AudioEngine::nextWhiteNoise() {
    std::uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x;
    return (static_cast<float>(x) * (2.0f / 4294967295.0f)) - 1.0f;
}

float AudioEngine::nextQrnSample() {
    const double white = static_cast<double>(nextWhiteNoise());

    // Paul Kellet's 3-pole pink noise filter approximates HF band noise floor.
    m_pinkB0 = 0.99765 * m_pinkB0 + white * 0.0990460;
    m_pinkB1 = 0.96300 * m_pinkB1 + white * 0.2965164;
    m_pinkB2 = 0.57000 * m_pinkB2 + white * 1.0526913;
    const double pink = (m_pinkB0 + m_pinkB1 + m_pinkB2 + white * 0.1848) * 0.14;

    // Randomized atmospheric static crashes with fast exponential decay.
    if ((m_rngState & 0xFFFFu) == 0u) {
        m_crashAmplitude = std::min(1.0, m_crashAmplitude + 0.65);
    }
    const double crash = white * m_crashAmplitude * 0.55;
    m_crashAmplitude *= 0.9985;

    // Gentle CW-passband shaping (~300-1400 Hz).
    const double raw = pink + crash;
    m_qrnLowpass += 0.16 * (raw - m_qrnLowpass);
    const double hp = 0.96 * (m_qrnHighpass + m_qrnLowpass - m_qrnPrevIn);
    m_qrnPrevIn = m_qrnLowpass;
    m_qrnHighpass = hp;

    return static_cast<float>(hp);
}

float AudioEngine::nextQrmSample(double baseFreqHz, double invSampleRate, double envStep) {
    double sum = 0.0;

    for (QrmStation& st : m_qrmStations) {
        if (st.samplesRemaining == 0) {
            st.keyDown = !st.keyDown;
            const std::uint32_t r = m_rngState;
            nextWhiteNoise();

            std::uint32_t units = 1;
            if (st.keyDown) {
                units = ((r & 0x3u) == 0u) ? 3u : 1u;
            } else {
                const std::uint32_t bucket = r & 0x7u;
                if (bucket == 0u) units = 7u;
                else if (bucket <= 2u) units = 3u;
                else units = 1u;
            }
            st.samplesRemaining = st.ditSamples * units;
        }
        --st.samplesRemaining;

        if (st.keyDown) {
            st.envelope = std::min(1.0, st.envelope + envStep);
        } else {
            st.envelope = std::max(0.0, st.envelope - envStep);
        }

        const double stFreq = std::clamp(baseFreqHz + st.freqOffsetHz, 220.0, 2200.0);
        st.phase += kTwoPi * stFreq * invSampleRate;
        if (st.phase >= kTwoPi) {
            st.phase -= kTwoPi;
        }

        if (st.envelope > 0.0) {
            sum += std::sin(st.phase) * raisedCosine(st.envelope) * st.relativeGain;
        }
    }

    return static_cast<float>(sum);
}

void AudioEngine::processAudio(float* out, std::uint32_t nFrames) {
    const bool keyDown = m_keyDown.load(std::memory_order_relaxed);
    const double sidetoneFreq = m_sidetoneFreqHz.load(std::memory_order_relaxed);
    const double masterVol = m_masterVolume.load(std::memory_order_relaxed);
    const double qrnLevel = m_qrnLevel.load(std::memory_order_relaxed);
    const double qrmLevel = m_qrmLevel.load(std::memory_order_relaxed);
    const double qsbDepth = m_qsbDepth.load(std::memory_order_relaxed);
    const double qsbRate = m_qsbRateHz.load(std::memory_order_relaxed);

    const double invSampleRate = 1.0 / static_cast<double>(m_sampleRate);
    const double phaseInc = kTwoPi * sidetoneFreq * invSampleRate;
    const double qsbInc = kTwoPi * qsbRate * invSampleRate;
    const double envStep = 1.0 / std::max(1.0, kEnvelopeRampSeconds * static_cast<double>(m_sampleRate));

    for (std::uint32_t i = 0; i < nFrames; ++i) {
        if (keyDown) {
            m_envelopeProgress = std::min(1.0, m_envelopeProgress + envStep);
        } else {
            m_envelopeProgress = std::max(0.0, m_envelopeProgress - envStep);
        }

        m_qsbPhase += qsbInc;
        if (m_qsbPhase >= kTwoPi) {
            m_qsbPhase -= kTwoPi;
        }
        const double lfo01 = 0.5 * (1.0 + std::sin(m_qsbPhase));
        const double qsbGain = 1.0 - (qsbDepth * (1.0 - lfo01));

        m_sidetonePhase += phaseInc;
        if (m_sidetonePhase >= kTwoPi) {
            m_sidetonePhase -= kTwoPi;
        }
        const double sidetone = std::sin(m_sidetonePhase)
                              * raisedCosine(m_envelopeProgress)
                              * qsbGain;

        double mix = sidetone;
        if (qrnLevel > 0.0001) {
            mix += static_cast<double>(nextQrnSample()) * qrnLevel * 0.75;
        }
        if (qrmLevel > 0.0001) {
            mix += static_cast<double>(nextQrmSample(sidetoneFreq, invSampleRate, envStep))
                 * qrmLevel * 0.85;
        }

        const float sample = static_cast<float>(std::tanh(mix) * masterVol);
        out[2 * i]     = sample;
        out[2 * i + 1] = sample;
    }
}

} // namespace cwtango
