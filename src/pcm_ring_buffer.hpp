#pragma once

#include <QAudioDevice>
#include <QAudioFormat>
#include <QIODevice>
#include <QMediaDevices>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace stereoz {

    /**
     * Lock-free Single-Producer / Single-Consumer ring buffer for interleaved
     * stereo float32 PCM frames.
     *
     * Producer: dedicated background decode/DSP worker thread.
     * Consumer: QAudioSink pull-mode QIODevice::readData().
     *
     * Zero mutexes, zero allocations after construction.
     */
    class SpscStereoRingBuffer {
    public:
        explicit SpscStereoRingBuffer(size_t capacityFrames = 16384)
            : capacityFrames_(std::max<size_t>(1024, capacityFrames)),
              buffer_(capacityFrames_ * 2, 0.0f) {}

        size_t capacityFrames() const { return capacityFrames_; }

        size_t readAvailable() const {
            const size_t w = writeIndex_.load(std::memory_order_acquire);
            const size_t r = readIndex_.load(std::memory_order_relaxed);
            return (w >= r) ? (w - r) : (capacityFrames_ - r + w);
        }

        size_t writeAvailable() const {
            const size_t r = readIndex_.load(std::memory_order_acquire);
            const size_t w = writeIndex_.load(std::memory_order_relaxed);
            // Leave 1 slot open to distinguish full from empty.
            const size_t used = (w >= r) ? (w - r) : (capacityFrames_ - r + w);
            return (capacityFrames_ - 1) - used;
        }

        size_t write(const float *interleavedStereo, size_t frames) {
            if (!interleavedStereo || frames == 0) return 0;
            const size_t freeFrames = writeAvailable();
            const size_t toWrite = std::min(frames, freeFrames);
            if (toWrite == 0) return 0;

            size_t w = writeIndex_.load(std::memory_order_relaxed);
            const size_t firstChunk = std::min(toWrite, capacityFrames_ - w);
            std::memcpy(buffer_.data() + w * 2, interleavedStereo, firstChunk * 2 * sizeof(float));
            const size_t secondChunk = toWrite - firstChunk;
            if (secondChunk > 0) {
                std::memcpy(buffer_.data(), interleavedStereo + firstChunk * 2, secondChunk * 2 * sizeof(float));
            }
            w = (w + toWrite) % capacityFrames_;
            writeIndex_.store(w, std::memory_order_release);
            return toWrite;
        }

        size_t read(float *outInterleavedStereo, size_t frames) {
            if (!outInterleavedStereo || frames == 0) return 0;
            const size_t avail = readAvailable();
            const size_t toRead = std::min(frames, avail);
            if (toRead == 0) return 0;

            size_t r = readIndex_.load(std::memory_order_relaxed);
            const size_t firstChunk = std::min(toRead, capacityFrames_ - r);
            std::memcpy(outInterleavedStereo, buffer_.data() + r * 2, firstChunk * 2 * sizeof(float));
            const size_t secondChunk = toRead - firstChunk;
            if (secondChunk > 0) {
                std::memcpy(outInterleavedStereo + firstChunk * 2, buffer_.data(), secondChunk * 2 * sizeof(float));
            }
            r = (r + toRead) % capacityFrames_;
            readIndex_.store(r, std::memory_order_release);
            return toRead;
        }

        /**
         * Requests a lock-free clear from the producer thread (or when consumer is stopped).
         * Sets writeIndex = readIndex so consumer safely observes empty.
         */
        void requestClear() {
            clearRequested_.store(true, std::memory_order_release);
        }

        void clearImmediate() {
            readIndex_.store(0, std::memory_order_relaxed);
            writeIndex_.store(0, std::memory_order_relaxed);
            clearRequested_.store(false, std::memory_order_relaxed);
        }

        bool consumeClearRequest() {
            if (clearRequested_.exchange(false, std::memory_order_acq_rel)) {
                const size_t w = writeIndex_.load(std::memory_order_acquire);
                readIndex_.store(w, std::memory_order_release);
                return true;
            }
            return false;
        }

    private:
        const size_t capacityFrames_;
        std::vector<float> buffer_;
        std::atomic<size_t> readIndex_{0};
        std::atomic<size_t> writeIndex_{0};
        std::atomic<bool> clearRequested_{false};
    };

    /**
     * Negotiates a preferred stereo PCM output format supported by the default audio device.
     */
    inline QAudioFormat negotiateStereoFormat(const QAudioDevice &device, int preferredRate = 48000) {
        QAudioFormat fmt;
        fmt.setSampleRate(preferredRate);
        fmt.setChannelCount(2);
        fmt.setSampleFormat(QAudioFormat::Float);
        if (device.isNull() || device.isFormatSupported(fmt)) {
            return fmt;
        }
        fmt.setSampleFormat(QAudioFormat::Int16);
        if (device.isFormatSupported(fmt)) {
            return fmt;
        }
        fmt = device.preferredFormat();
        if (fmt.channelCount() != 2) fmt.setChannelCount(2);
        if (fmt.sampleFormat() != QAudioFormat::Float && fmt.sampleFormat() != QAudioFormat::Int16) {
            fmt.setSampleFormat(QAudioFormat::Int16);
        }
        return fmt;
    }

    /**
     * Real-time-safe pull-mode QIODevice that reads from SpscStereoRingBuffer,
     * applies atomic linear volume & mute with short smoothing to avoid clicks,
     * and converts to Float or Int16.
     */
    class PcmOutputDevice : public QIODevice {
    public:
        explicit PcmOutputDevice(SpscStereoRingBuffer *ring,
                                 QAudioFormat::SampleFormat sampleFormat,
                                 QObject *parent = nullptr)
            : QIODevice(parent),
              ring_(ring),
              sampleFormat_(sampleFormat),
              scratch_(4096 * 2, 0.0f) {
            open(QIODevice::ReadOnly);
        }

        void setSampleFormat(QAudioFormat::SampleFormat fmt) { sampleFormat_ = fmt; }
        void setVolume(float linearVol) { volume_.store(std::clamp(linearVol, 0.0f, 1.5f), std::memory_order_relaxed); }
        void setMuted(bool muted) { muted_.store(muted, std::memory_order_relaxed); }
        float volume() const { return volume_.load(std::memory_order_relaxed); }
        bool isMuted() const { return muted_.load(std::memory_order_relaxed); }
        void setActive(bool active) { active_.store(active, std::memory_order_relaxed); }

        bool isSequential() const override { return true; }
        qint64 bytesAvailable() const override {
            if (!ring_) return 0;
            const qint64 bytesPerFrame = (sampleFormat_ == QAudioFormat::Float ? 8 : 4);
            return static_cast<qint64>(ring_->readAvailable()) * bytesPerFrame + QIODevice::bytesAvailable();
        }

    protected:
        qint64 readData(char *data, qint64 maxSize) override {
            if (!data || maxSize <= 0) return 0;

            const bool isFloat = (sampleFormat_ == QAudioFormat::Float);
            const qint64 bytesPerFrame = isFloat ? 8 : 4;
            const qint64 requestedFrames = maxSize / bytesPerFrame;
            if (requestedFrames <= 0) return 0;

            const qint64 bytesToWrite = requestedFrames * bytesPerFrame;
            if (!ring_ || !active_.load(std::memory_order_relaxed)) {
                std::memset(data, 0, static_cast<size_t>(bytesToWrite));
                return bytesToWrite;
            }

            ring_->consumeClearRequest();

            const float targetGain = muted_.load(std::memory_order_relaxed)
                ? 0.0f
                : volume_.load(std::memory_order_relaxed);

            qint64 framesDone = 0;
            while (framesDone < requestedFrames) {
                const size_t chunk = static_cast<size_t>(std::min<qint64>(requestedFrames - framesDone,
                                                                           static_cast<qint64>(scratch_.size() / 2)));
                const size_t got = ring_->read(scratch_.data(), chunk);
                if (got < chunk) {
                    std::memset(scratch_.data() + got * 2, 0, (chunk - got) * 2 * sizeof(float));
                }

                if (isFloat) {
                    auto *out = reinterpret_cast<float *>(data) + framesDone * 2;
                    for (size_t i = 0; i < chunk; ++i) {
                        smoothGain_ += (targetGain - smoothGain_) * 0.005f;
                        out[i * 2] = scratch_[i * 2] * smoothGain_;
                        out[i * 2 + 1] = scratch_[i * 2 + 1] * smoothGain_;
                    }
                } else {
                    auto *out = reinterpret_cast<int16_t *>(data) + framesDone * 2;
                    for (size_t i = 0; i < chunk; ++i) {
                        smoothGain_ += (targetGain - smoothGain_) * 0.005f;
                        const float l = std::clamp(scratch_[i * 2] * smoothGain_, -1.0f, 1.0f);
                        const float r = std::clamp(scratch_[i * 2 + 1] * smoothGain_, -1.0f, 1.0f);
                        out[i * 2] = static_cast<int16_t>(std::lrintf(l * 32767.0f));
                        out[i * 2 + 1] = static_cast<int16_t>(std::lrintf(r * 32767.0f));
                    }
                }

                framesDone += static_cast<qint64>(chunk);
            }

            return bytesToWrite;
        }

        qint64 writeData(const char *, qint64) override { return -1; }

    private:
        SpscStereoRingBuffer *ring_ = nullptr;
        QAudioFormat::SampleFormat sampleFormat_ = QAudioFormat::Float;
        std::vector<float> scratch_;
        std::atomic<float> volume_{0.75f};
        std::atomic<bool> muted_{false};
        std::atomic<bool> active_{false};
        float smoothGain_ = 0.75f;
    };

} // namespace stereoz
