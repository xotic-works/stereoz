#include "audio_effects.hpp"

#include <cstring>

#ifdef HAVE_RUBBERBAND
#include <rubberband/RubberBandStretcher.h>
#endif

namespace stereoz {
    namespace {

        // Classic Freeverb delay line lengths tuned for 44.1 kHz.
        constexpr int kCombTunings44k[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        constexpr int kAllpassTunings44k[4] = {556, 441, 341, 225};
        constexpr int kStereoSpread44k = 23;

        size_t scaleDelay(int samplesAt44k, int sampleRate) {
            return static_cast<size_t>(
                std::max(1, static_cast<int>(std::llround(samplesAt44k * (sampleRate / 44100.0)))));
        }

        size_t pullFromStdFn(void *userData, float *dst, size_t maxFrames) {
            const auto *fn = static_cast<const VarispeedResampler::PullSourceFn *>(userData);
            return fn ? (*fn)(dst, maxFrames) : 0;
        }

    } // namespace

    // -------------------------------------------------------------------------
    // StereoReverb
    // -------------------------------------------------------------------------
    void StereoReverb::prepare(int sampleRate) {
        sampleRate_ = std::clamp(sampleRate, 8000, 192000);
        const int spread = static_cast<int>(scaleDelay(kStereoSpread44k, sampleRate_));
        for (int i = 0; i < kNumCombs; ++i) {
            const size_t base = scaleDelay(kCombTunings44k[i], sampleRate_);
            combsL_[i].resize(base);
            combsR_[i].resize(base + static_cast<size_t>(spread));
        }
        for (int i = 0; i < kNumAllpasses; ++i) {
            const size_t base = scaleDelay(kAllpassTunings44k[i], sampleRate_);
            allpassL_[i].resize(base);
            allpassR_[i].resize(base + static_cast<size_t>(spread));
        }
        // ~20 Hz DC blocker coefficient.
        dcR_ = std::clamp(1.0f - (2.0f * 3.14159265f * 20.0f / static_cast<float>(sampleRate_)), 0.990f, 0.9995f);
        dcX1L_ = dcY1L_ = dcX1R_ = dcY1R_ = 0.0f;
        prepared_ = true;
    }

    void StereoReverb::reset() {
        for (auto &c : combsL_) c.clear();
        for (auto &c : combsR_) c.clear();
        for (auto &a : allpassL_) a.clear();
        for (auto &a : allpassR_) a.clear();
        dcX1L_ = dcY1L_ = dcX1R_ = dcY1R_ = 0.0f;
    }

    void StereoReverb::setParameters(float roomSize, float damping, float wet, float dry, float decay) {
        roomSize = std::clamp(roomSize, 0.0f, 1.0f);
        damping = std::clamp(damping, 0.0f, 1.0f);
        wet = std::clamp(wet, 0.0f, 1.0f);
        dry = std::clamp(dry, 0.0f, 1.0f);
        decay = std::clamp(decay, 0.0f, 1.0f);

        // Combine room size and decay into a guaranteed-stable feedback gain (< 0.975).
        targetFeedback_ = std::clamp(0.42f + 0.31f * roomSize + 0.23f * decay, 0.20f, 0.965f);
        // Slightly warm damping curve so high-frequency harshness stays natural.
        targetDamp_ = std::clamp(damping * 0.65f, 0.0f, 0.72f);
        // Match classic Freeverb wet scaling so 30% wet produces a natural, lush hall blend.
        constexpr float kWetScale = 2.8f;
        targetWet_ = wet * kWetScale;
        targetDry_ = dry;
    }

    void StereoReverb::processInPlace(float *interleavedStereo, size_t frames) {
        if (!prepared_ || !interleavedStereo || frames == 0) return;

        // Smooth coefficient (~10 ms time constant) to prevent zipper noise.
        constexpr float kFixedInputGain = 0.015f;
        const float smoothAlpha = std::min(1.0f, 1.0f / (0.010f * static_cast<float>(sampleRate_)));

        for (size_t i = 0; i < frames; ++i) {
            feedback_ += (targetFeedback_ - feedback_) * smoothAlpha;
            damp_ += (targetDamp_ - damp_) * smoothAlpha;
            wet_ += (targetWet_ - wet_) * smoothAlpha;
            dry_ += (targetDry_ - dry_) * smoothAlpha;

            const float damp1 = damp_;
            const float damp2 = 1.0f - damp1;

            const float inL = interleavedStereo[i * 2];
            const float inR = interleavedStereo[i * 2 + 1];
            const float monoIn = (inL + inR) * kFixedInputGain;

            float outL = 0.0f;
            float outR = 0.0f;
            for (int c = 0; c < kNumCombs; ++c) {
                outL += combsL_[c].process(monoIn, feedback_, damp1, damp2);
                outR += combsR_[c].process(monoIn, feedback_, damp1, damp2);
            }
            for (int a = 0; a < kNumAllpasses; ++a) {
                outL = allpassL_[a].process(outL);
                outR = allpassR_[a].process(outR);
            }

            // DC block the wet output to avoid sub-sonic drift at long decay settings.
            const float yL = outL - dcX1L_ + dcR_ * dcY1L_;
            dcX1L_ = outL;
            dcY1L_ = (std::abs(yL) < 1e-20f) ? 0.0f : yL;

            const float yR = outR - dcX1R_ + dcR_ * dcY1R_;
            dcX1R_ = outR;
            dcY1R_ = (std::abs(yR) < 1e-20f) ? 0.0f : yR;

            interleavedStereo[i * 2] = softLimitSample(inL * dry_ + yL * wet_);
            interleavedStereo[i * 2 + 1] = softLimitSample(inR * dry_ + yR * wet_);
        }
    }

    // -------------------------------------------------------------------------
    // VarispeedResampler
    // -------------------------------------------------------------------------
    void VarispeedResampler::prepare(size_t maxSourceChunkFrames) {
        maxChunkFrames_ = std::max<size_t>(256, maxSourceChunkFrames);
        buf_.assign((maxChunkFrames_ + 8) * 2, 0.0f);
        reset();
    }

    void VarispeedResampler::reset() {
        availableFrames_ = 0;
        fracPos_ = 0.0;
        sourceEof_ = false;
        prevL_[0] = prevL_[1] = 0.0f;
        prevR_[0] = prevR_[1] = 0.0f;
        hasPrev_ = false;
    }

    float VarispeedResampler::cubicHermite(float y0, float y1, float y2, float y3, float mu) {
        const float c0 = y1;
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * mu + c2) * mu + c1) * mu + c0;
    }

    size_t VarispeedResampler::process(const PullSourceFn &pullFn,
                                       float speedRatio,
                                       float *outInterleavedStereo,
                                       size_t outFrames,
                                       double &sourceFramesConsumedOut) {
        return processRaw(&pullFromStdFn,
                          const_cast<PullSourceFn *>(&pullFn),
                          speedRatio,
                          outInterleavedStereo,
                          outFrames,
                          sourceFramesConsumedOut);
    }

    size_t VarispeedResampler::processRaw(RawPullFn pullFn,
                                          void *userData,
                                          float speedRatio,
                                          float *outInterleavedStereo,
                                          size_t outFrames,
                                          double &sourceFramesConsumedOut) {
        sourceFramesConsumedOut = 0.0;
        if (!pullFn || !outInterleavedStereo || outFrames == 0) return 0;

        if (buf_.empty()) {
            prepare(4096);
        }

        const double step = std::clamp(static_cast<double>(speedRatio), 0.25, 4.0);

        // Fast bypass path when speed is effectively 1.0x and no fractional phase offset.
        if (std::abs(step - 1.0) < 1e-4 && availableFrames_ == 0 && fracPos_ < 1e-4) {
            const size_t got = pullFn(userData, outInterleavedStereo, outFrames);
            if (got >= 2) {
                prevL_[0] = outInterleavedStereo[(got - 2) * 2];
                prevR_[0] = outInterleavedStereo[(got - 2) * 2 + 1];
                prevL_[1] = outInterleavedStereo[(got - 1) * 2];
                prevR_[1] = outInterleavedStereo[(got - 1) * 2 + 1];
                hasPrev_ = true;
            } else if (got == 1) {
                prevL_[0] = prevL_[1];
                prevR_[0] = prevR_[1];
                prevL_[1] = outInterleavedStereo[0];
                prevR_[1] = outInterleavedStereo[1];
                hasPrev_ = true;
            }
            sourceFramesConsumedOut = static_cast<double>(got);
            return got;
        }

        size_t written = 0;
        while (written < outFrames) {
            // Ensure we have at least 4 lookahead frames ahead of fracPos_ (unless EOF).
            const size_t baseIdx = static_cast<size_t>(std::floor(fracPos_));
            if (baseIdx + 3 >= availableFrames_ && !sourceEof_) {
                // Shift remaining frames to front, saving 2 history frames for continuity.
                if (baseIdx >= 2) {
                    const size_t keepStart = baseIdx - 2;
                    prevL_[0] = buf_[keepStart * 2];
                    prevR_[0] = buf_[keepStart * 2 + 1];
                    prevL_[1] = buf_[(keepStart + 1) * 2];
                    prevR_[1] = buf_[(keepStart + 1) * 2 + 1];
                    hasPrev_ = true;
                }
                if (baseIdx < availableFrames_) {
                    const size_t remain = availableFrames_ - baseIdx;
                    std::memmove(buf_.data(), buf_.data() + baseIdx * 2, remain * 2 * sizeof(float));
                    availableFrames_ = remain;
                } else {
                    availableFrames_ = 0;
                }
                fracPos_ -= static_cast<double>(baseIdx);

                const size_t capacity = (buf_.size() / 2) - availableFrames_;
                if (capacity > 0) {
                    const size_t toRead = std::min(capacity, maxChunkFrames_);
                    const size_t got = pullFn(userData, buf_.data() + availableFrames_ * 2, toRead);
                    if (got == 0) {
                        sourceEof_ = true;
                    } else {
                        availableFrames_ += got;
                    }
                }
            }

            const size_t curBase = static_cast<size_t>(std::floor(fracPos_));
            if (curBase >= availableFrames_) {
                break;
            }

            const float mu = static_cast<float>(fracPos_ - static_cast<double>(curBase));

            auto sampleAt = [this](int64_t idx, int ch) -> float {
                if (idx < 0) {
                    if (hasPrev_) {
                        if (idx == -1) return (ch == 0) ? prevL_[1] : prevR_[1];
                        return (ch == 0) ? prevL_[0] : prevR_[0];
                    }
                    return buf_[static_cast<size_t>(ch)];
                }
                const size_t clamped = std::min(static_cast<size_t>(idx), availableFrames_ - 1);
                return buf_[clamped * 2 + static_cast<size_t>(ch)];
            };

            const int64_t i1 = static_cast<int64_t>(curBase);
            outInterleavedStereo[written * 2] = cubicHermite(
                sampleAt(i1 - 1, 0), sampleAt(i1, 0), sampleAt(i1 + 1, 0), sampleAt(i1 + 2, 0), mu);
            outInterleavedStereo[written * 2 + 1] = cubicHermite(
                sampleAt(i1 - 1, 1), sampleAt(i1, 1), sampleAt(i1 + 1, 1), sampleAt(i1 + 2, 1), mu);

            fracPos_ += step;
            sourceFramesConsumedOut += step;
            ++written;

            // Only emit trailing frames cleanly until EOF.
            if (sourceEof_ && static_cast<size_t>(std::floor(fracPos_)) >= availableFrames_) {
                break;
            }
        }

        return written;
    }

    // -------------------------------------------------------------------------
    // TimePitchShifter (Rubber Band when available, Varispeed fallback otherwise)
    // -------------------------------------------------------------------------
    struct TimePitchShifter::Impl {
        int sampleRate = 48000;
        size_t maxBlock = 1024;
        VarispeedResampler fallback;

#ifdef HAVE_RUBBERBAND
        std::unique_ptr<RubberBand::RubberBandStretcher> rb;
        std::vector<float> inInterleaved;
        std::vector<float> inL;
        std::vector<float> inR;
        std::vector<float> outL;
        std::vector<float> outR;
        float lastSpeed = 1.0f;
        float lastPitchSt = 0.0f;
        bool sourceEof = false;
#endif
    };

    bool TimePitchShifter::supportsIndependentPitch() {
#ifdef HAVE_RUBBERBAND
        return true;
#else
        return false;
#endif
    }

    TimePitchShifter::TimePitchShifter() : impl_(std::make_unique<Impl>()) {}
    TimePitchShifter::~TimePitchShifter() = default;

    void TimePitchShifter::prepare(int sampleRate, size_t maxBlockFrames) {
        impl_->sampleRate = std::clamp(sampleRate, 8000, 192000);
        impl_->maxBlock = std::max<size_t>(256, maxBlockFrames);
        impl_->fallback.prepare(std::max<size_t>(4096, impl_->maxBlock * 4));

#ifdef HAVE_RUBBERBAND
        using RB = RubberBand::RubberBandStretcher;
        const RB::Options opts = RB::OptionProcessRealTime | RB::OptionChannelsTogether | RB::OptionTransientsCrisp;
        impl_->rb = std::make_unique<RB>(static_cast<size_t>(impl_->sampleRate), 2, opts, 1.0, 1.0);
        impl_->rb->setMaxProcessSize(impl_->maxBlock);
        impl_->inInterleaved.assign(impl_->maxBlock * 2, 0.0f);
        impl_->inL.assign(impl_->maxBlock, 0.0f);
        impl_->inR.assign(impl_->maxBlock, 0.0f);
        impl_->outL.assign(impl_->maxBlock, 0.0f);
        impl_->outR.assign(impl_->maxBlock, 0.0f);
        impl_->lastSpeed = 1.0f;
        impl_->lastPitchSt = 0.0f;
        impl_->sourceEof = false;
#endif
    }

    void TimePitchShifter::reset() {
        impl_->fallback.reset();
#ifdef HAVE_RUBBERBAND
        if (impl_->rb) {
            impl_->rb->reset();
            impl_->rb->setTimeRatio(1.0 / std::clamp(impl_->lastSpeed, 0.5f, 2.0f));
            impl_->rb->setPitchScale(std::pow(2.0, std::clamp(impl_->lastPitchSt, -12.0f, 12.0f) / 12.0));
        }
        impl_->sourceEof = false;
#endif
    }

    size_t TimePitchShifter::process(VarispeedResampler::RawPullFn pullFn,
                                     void *userData,
                                     float speed,
                                     float pitchSemitones,
                                     float *outInterleavedStereo,
                                     size_t outFrames,
                                     double &sourceFramesConsumedOut) {
        sourceFramesConsumedOut = 0.0;
        if (!pullFn || !outInterleavedStereo || outFrames == 0) return 0;

        speed = std::clamp(speed, 0.5f, 2.0f);
        pitchSemitones = std::clamp(pitchSemitones, -12.0f, 12.0f);

        // Zero-latency pure passthrough when neither speed nor pitch is altered.
        if (std::abs(speed - 1.0f) < 1e-3f && std::abs(pitchSemitones) < 1e-3f) {
            const size_t got = pullFn(userData, outInterleavedStereo, outFrames);
            sourceFramesConsumedOut = static_cast<double>(got);
            return got;
        }

#ifdef HAVE_RUBBERBAND
        if (impl_->rb) {
            if (std::abs(speed - impl_->lastSpeed) > 1e-4f) {
                impl_->lastSpeed = speed;
                impl_->rb->setTimeRatio(1.0 / static_cast<double>(speed));
            }
            if (std::abs(pitchSemitones - impl_->lastPitchSt) > 1e-4f) {
                impl_->lastPitchSt = pitchSemitones;
                impl_->rb->setPitchScale(std::pow(2.0, static_cast<double>(pitchSemitones) / 12.0));
            }

            size_t totalOut = 0;
            int safetyIters = 0;
            while (totalOut < outFrames && safetyIters < 256) {
                ++safetyIters;
                const int avail = impl_->rb->available();
                if (avail > 0) {
                    const size_t take = std::min({outFrames - totalOut,
                                                  static_cast<size_t>(avail),
                                                  impl_->outL.size()});
                    float *outPtrs[2] = {impl_->outL.data(), impl_->outR.data()};
                    const size_t retrieved = impl_->rb->retrieve(outPtrs, take);
                    for (size_t i = 0; i < retrieved; ++i) {
                        outInterleavedStereo[(totalOut + i) * 2] = impl_->outL[i];
                        outInterleavedStereo[(totalOut + i) * 2 + 1] = impl_->outR[i];
                    }
                    totalOut += retrieved;
                    sourceFramesConsumedOut += static_cast<double>(retrieved) * static_cast<double>(speed);
                    continue;
                }
                if (avail < 0 || impl_->sourceEof) {
                    break;
                }

                const size_t req = std::min(impl_->maxBlock, std::max<size_t>(1, impl_->rb->getSamplesRequired()));
                const size_t got = pullFn(userData, impl_->inInterleaved.data(), req);
                if (got == 0) {
                    impl_->sourceEof = true;
                    const float *emptyPtrs[2] = {impl_->inL.data(), impl_->inR.data()};
                    impl_->rb->process(emptyPtrs, 0, true);
                } else {
                    for (size_t i = 0; i < got; ++i) {
                        impl_->inL[i] = impl_->inInterleaved[i * 2];
                        impl_->inR[i] = impl_->inInterleaved[i * 2 + 1];
                    }
                    const float *inPtrs[2] = {impl_->inL.data(), impl_->inR.data()};
                    impl_->rb->process(inPtrs, got, false);
                }
            }
            return totalOut;
        }
#endif

        // Fallback when Rubber Band is not linked: coupled varispeed ratio.
        const float combinedRatio = speed * std::pow(2.0f, pitchSemitones / 12.0f);
        return impl_->fallback.processRaw(pullFn, userData, combinedRatio, outInterleavedStereo, outFrames, sourceFramesConsumedOut);
    }

    // -------------------------------------------------------------------------
    // AudioEffectsProcessor
    // -------------------------------------------------------------------------
    void AudioEffectsProcessor::prepare(int sampleRate) {
        sampleRate_ = std::clamp(sampleRate, 8000, 192000);
        resampler_.prepare(4096);
        reverb_.prepare(sampleRate_);
        smoothWetMix_ = 0.0f;
        wasReverbEnabled_ = false;
    }

    void AudioEffectsProcessor::reset() {
        resampler_.reset();
        reverb_.reset();
        smoothWetMix_ = 0.0f;
        wasReverbEnabled_ = false;
    }

    void AudioEffectsProcessor::setConfig(const AudioEffectsConfig &cfg) {
        speedMode_.store(static_cast<int>(cfg.speedMode), std::memory_order_relaxed);
        nightcoreSpeed_.store(std::clamp(cfg.nightcoreSpeed, 1.05f, 1.60f), std::memory_order_relaxed);
        daycoreSpeed_.store(std::clamp(cfg.daycoreSpeed, 0.55f, 0.95f), std::memory_order_relaxed);
        reverbEnabled_.store(cfg.reverbEnabled, std::memory_order_relaxed);
        reverbRoomSize_.store(std::clamp(cfg.reverbRoomSize, 0.0f, 1.0f), std::memory_order_relaxed);
        reverbDamping_.store(std::clamp(cfg.reverbDamping, 0.0f, 1.0f), std::memory_order_relaxed);
        reverbWet_.store(std::clamp(cfg.reverbWet, 0.0f, 1.0f), std::memory_order_relaxed);
        reverbDry_.store(std::clamp(cfg.reverbDry, 0.0f, 1.0f), std::memory_order_relaxed);
        reverbDecay_.store(std::clamp(cfg.reverbDecay, 0.0f, 1.0f), std::memory_order_relaxed);
    }

    AudioEffectsConfig AudioEffectsProcessor::config() const {
        AudioEffectsConfig cfg;
        cfg.speedMode = static_cast<SpeedEffectMode>(speedMode_.load(std::memory_order_relaxed));
        cfg.nightcoreSpeed = nightcoreSpeed_.load(std::memory_order_relaxed);
        cfg.daycoreSpeed = daycoreSpeed_.load(std::memory_order_relaxed);
        cfg.reverbEnabled = reverbEnabled_.load(std::memory_order_relaxed);
        cfg.reverbRoomSize = reverbRoomSize_.load(std::memory_order_relaxed);
        cfg.reverbDamping = reverbDamping_.load(std::memory_order_relaxed);
        cfg.reverbWet = reverbWet_.load(std::memory_order_relaxed);
        cfg.reverbDry = reverbDry_.load(std::memory_order_relaxed);
        cfg.reverbDecay = reverbDecay_.load(std::memory_order_relaxed);
        return cfg;
    }

    size_t AudioEffectsProcessor::process(VarispeedResampler::RawPullFn pullFn,
                                          void *userData,
                                          float *outInterleavedStereo,
                                          size_t outFrames,
                                          double &sourceFramesConsumedOut) {
        sourceFramesConsumedOut = 0.0;
        if (!pullFn || !outInterleavedStereo || outFrames == 0) return 0;

        const auto mode = static_cast<SpeedEffectMode>(speedMode_.load(std::memory_order_relaxed));
        float speed = 1.0f;
        if (mode == SpeedEffectMode::Nightcore) {
            speed = nightcoreSpeed_.load(std::memory_order_relaxed);
        } else if (mode == SpeedEffectMode::Daycore) {
            speed = daycoreSpeed_.load(std::memory_order_relaxed);
        }

        const size_t produced = resampler_.processRaw(
            pullFn, userData, speed, outInterleavedStereo, outFrames, sourceFramesConsumedOut);
        if (produced == 0) return 0;

        const bool revOn = reverbEnabled_.load(std::memory_order_relaxed);
        if (revOn) {
            if (!wasReverbEnabled_) {
                reverb_.reset();
                wasReverbEnabled_ = true;
            }
            const float room = reverbRoomSize_.load(std::memory_order_relaxed);
            const float damp = reverbDamping_.load(std::memory_order_relaxed);
            const float wet = reverbWet_.load(std::memory_order_relaxed);
            const float dry = reverbDry_.load(std::memory_order_relaxed);
            const float decay = reverbDecay_.load(std::memory_order_relaxed);

            // Fade wet level in smoothly when reverb is just toggled on.
            smoothWetMix_ = std::min(1.0f, smoothWetMix_ + 0.15f);
            reverb_.setParameters(room, damp, wet * smoothWetMix_, dry, decay);
            reverb_.processInPlace(outInterleavedStereo, produced);
        } else {
            wasReverbEnabled_ = false;
            smoothWetMix_ = 0.0f;
            // Apply soft limiter in case source peaks above 0 dBFS.
            for (size_t i = 0; i < produced * 2; ++i) {
                outInterleavedStereo[i] = softLimitSample(outInterleavedStereo[i]);
            }
        }

        return produced;
    }

} // namespace stereoz
