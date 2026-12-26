#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

namespace stereoz {

    enum class SpeedEffectMode {
        Normal = 0,
        Nightcore = 1,
        Daycore = 2
    };

    struct AudioEffectsConfig {
        SpeedEffectMode speedMode = SpeedEffectMode::Normal;
        float nightcoreSpeed = 1.25f; // 1.05 .. 1.60 (coupled speed + pitch)
        float daycoreSpeed = 0.80f;   // 0.55 .. 0.95 (coupled speed + pitch)

        bool reverbEnabled = false;
        float reverbRoomSize = 0.55f; // 0.0 .. 1.0
        float reverbDamping = 0.45f;  // 0.0 .. 1.0
        float reverbWet = 0.30f;      // 0.0 .. 1.0
        float reverbDry = 0.85f;      // 0.0 .. 1.0
        float reverbDecay = 0.55f;    // 0.0 .. 1.0

        bool anyActive() const {
            return speedMode != SpeedEffectMode::Normal || reverbEnabled;
        }

        float effectiveSpeed() const {
            if (speedMode == SpeedEffectMode::Nightcore) {
                return std::clamp(nightcoreSpeed, 1.05f, 1.60f);
            }
            if (speedMode == SpeedEffectMode::Daycore) {
                return std::clamp(daycoreSpeed, 0.55f, 0.95f);
            }
            return 1.0f;
        }

        static float speedToSemitones(float speed) {
            if (speed <= 0.0f) return 0.0f;
            return 12.0f * std::log2(speed);
        }
    };

    /**
     * Gentle soft-knee limiter to prevent digital clipping while remaining
     * transparent below the threshold. Real-time safe (zero allocation).
     */
    inline float softLimitSample(float x) {
        constexpr float kThreshold = 0.90f;
        constexpr float kHeadroom = 0.095f;
        const float ax = std::abs(x);
        if (ax <= kThreshold) return x;
        const float excess = ax - kThreshold;
        const float limited = kThreshold + kHeadroom * std::tanh(excess / kHeadroom);
        return (x < 0.0f) ? -limited : limited;
    }

    /**
     * Real-time safe stereo Freeverb-style Schroeder-Moorer algorithmic reverb
     * with 8 damped parallel combs + 4 series allpass diffusers per channel,
     * stereo spread, DC blocking, and smooth parameter ramping.
     *
     * Zero memory allocation occurs inside process().
     */
    class StereoReverb {
    public:
        StereoReverb() = default;

        void prepare(int sampleRate);
        void reset();

        void setParameters(float roomSize, float damping, float wet, float dry, float decay);
        void processInPlace(float *interleavedStereo, size_t frames);

    private:
        struct CombFilter {
            std::vector<float> buf;
            size_t idx = 0;
            float filterStore = 0.0f;

            void resize(size_t n) {
                buf.assign(std::max<size_t>(1, n), 0.0f);
                idx = 0;
                filterStore = 0.0f;
            }
            void clear() {
                std::fill(buf.begin(), buf.end(), 0.0f);
                idx = 0;
                filterStore = 0.0f;
            }
            float process(float input, float feedback, float damp1, float damp2) {
                const float out = buf[idx];
                filterStore = (out * damp2) + (filterStore * damp1);
                // Denormal protection.
                if (std::abs(filterStore) < 1e-20f) filterStore = 0.0f;
                buf[idx] = input + (filterStore * feedback);
                if (++idx >= buf.size()) idx = 0;
                return out;
            }
        };

        struct AllpassFilter {
            std::vector<float> buf;
            size_t idx = 0;

            void resize(size_t n) {
                buf.assign(std::max<size_t>(1, n), 0.0f);
                idx = 0;
            }
            void clear() {
                std::fill(buf.begin(), buf.end(), 0.0f);
                idx = 0;
            }
            float process(float input) {
                const float bufOut = buf[idx];
                const float out = -input + bufOut;
                float store = input + (bufOut * 0.5f);
                if (std::abs(store) < 1e-20f) store = 0.0f;
                buf[idx] = store;
                if (++idx >= buf.size()) idx = 0;
                return out;
            }
        };

        static constexpr int kNumCombs = 8;
        static constexpr int kNumAllpasses = 4;

        bool prepared_ = false;
        int sampleRate_ = 48000;

        CombFilter combsL_[kNumCombs];
        CombFilter combsR_[kNumCombs];
        AllpassFilter allpassL_[kNumAllpasses];
        AllpassFilter allpassR_[kNumAllpasses];

        // Target & smoothed parameters.
        float targetFeedback_ = 0.80f;
        float targetDamp_ = 0.35f;
        float targetWet_ = 0.30f;
        float targetDry_ = 0.85f;

        float feedback_ = 0.80f;
        float damp_ = 0.35f;
        float wet_ = 0.30f;
        float dry_ = 0.85f;

        // One-pole DC blocker state for wet signal.
        float dcX1L_ = 0.0f, dcY1L_ = 0.0f;
        float dcX1R_ = 0.0f, dcY1R_ = 0.0f;
        float dcR_ = 0.997f;
    };

    /**
     * High-quality stereo varispeed resampler using 4-point Catmull-Rom cubic
     * interpolation. Couples speed and pitch (authentic Nightcore/Daycore tape
     * effect) with minimal CPU overhead and zero phase-vocoder smearing.
     *
     * Real-time safe: no heap allocation in process().
     */
    class VarispeedResampler {
    public:
        using PullSourceFn = std::function<size_t(float *dstInterleavedStereo, size_t maxFrames)>;

        VarispeedResampler() = default;

        void prepare(size_t maxSourceChunkFrames = 4096);
        void reset();

        /**
         * Produces up to outFrames interleaved stereo samples at the requested
         * speed ratio (1.0 = normal, 1.25 = Nightcore, 0.80 = Daycore).
         * Returns output frames written and sets sourceFramesConsumedOut to the
         * approximate number of source frames advanced (for lyric sync).
         */
        size_t process(const PullSourceFn &pullFn,
                       float speedRatio,
                       float *outInterleavedStereo,
                       size_t outFrames,
                       double &sourceFramesConsumedOut);

        /**
         * Raw-pointer overload (allocation-free) for use in real-time workers.
         */
        using RawPullFn = size_t (*)(void *userData, float *dstInterleavedStereo, size_t maxFrames);
        size_t processRaw(RawPullFn pullFn,
                          void *userData,
                          float speedRatio,
                          float *outInterleavedStereo,
                          size_t outFrames,
                          double &sourceFramesConsumedOut);

    private:
        static float cubicHermite(float y0, float y1, float y2, float y3, float mu);

        std::vector<float> buf_;
        size_t availableFrames_ = 0;
        size_t maxChunkFrames_ = 4096;
        double fracPos_ = 0.0;
        bool sourceEof_ = false;
        // Retain last 2 frames for seamless cubic boundary interpolation.
        float prevL_[2] = {0.0f, 0.0f};
        float prevR_[2] = {0.0f, 0.0f};
        bool hasPrev_ = false;
    };

    /**
     * Independent time-stretching & pitch-shifting processor used by Mashup decks.
     * Uses Rubber Band Library when compiled with HAVE_RUBBERBAND; otherwise falls
     * back cleanly to VarispeedResampler with combined ratio.
     */
    class TimePitchShifter {
    public:
        static bool supportsIndependentPitch();

        TimePitchShifter();
        ~TimePitchShifter();

        TimePitchShifter(const TimePitchShifter &) = delete;
        TimePitchShifter &operator=(const TimePitchShifter &) = delete;

        void prepare(int sampleRate, size_t maxBlockFrames = 1024);
        void reset();

        /**
         * Generates up to outFrames stereo frames using independent speed (0.5..2.0)
         * and pitchSemitones (-12..+12) when Rubber Band is available.
         */
        size_t process(VarispeedResampler::RawPullFn pullFn,
                       void *userData,
                       float speed,
                       float pitchSemitones,
                       float *outInterleavedStereo,
                       size_t outFrames,
                       double &sourceFramesConsumedOut);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    /**
     * Complete real-time safe audio effects chain (Nightcore / Daycore + Reverb +
     * Soft Limiter) with lock-free atomic parameters for UI -> Audio thread updates.
     */
    class AudioEffectsProcessor {
    public:
        AudioEffectsProcessor() = default;

        void prepare(int sampleRate);
        void reset();

        void setConfig(const AudioEffectsConfig &cfg);
        AudioEffectsConfig config() const;

        size_t process(VarispeedResampler::RawPullFn pullFn,
                       void *userData,
                       float *outInterleavedStereo,
                       size_t outFrames,
                       double &sourceFramesConsumedOut);

    private:
        int sampleRate_ = 48000;
        VarispeedResampler resampler_;
        StereoReverb reverb_;

        // Lock-free atomic parameters shared between GUI thread and audio worker.
        std::atomic<int> speedMode_{static_cast<int>(SpeedEffectMode::Normal)};
        std::atomic<float> nightcoreSpeed_{1.25f};
        std::atomic<float> daycoreSpeed_{0.80f};
        std::atomic<bool> reverbEnabled_{false};
        std::atomic<float> reverbRoomSize_{0.55f};
        std::atomic<float> reverbDamping_{0.45f};
        std::atomic<float> reverbWet_{0.30f};
        std::atomic<float> reverbDry_{0.85f};
        std::atomic<float> reverbDecay_{0.55f};

        float smoothWetMix_ = 0.0f;
        bool wasReverbEnabled_ = false;
    };

} // namespace stereoz
