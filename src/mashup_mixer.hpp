#pragma once

#include "audio_decoder.hpp"
#include "audio_effects.hpp"
#include "pcm_ring_buffer.hpp"

#include <QAudioSink>
#include <QObject>
#include <QString>
#include <QTimer>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace stereoz {

    enum class MashupMonitorMode {
        Both = 0,
        SoloA = 1,
        SoloB = 2
    };

    enum class WavExportFormat {
        Pcm16 = 0,
        Pcm24 = 1,
        Float32 = 2
    };

    struct MashupTrackConfig {
        QString filePath;
        QString title;
        QString artist;
        qint64 durationMs = 0;

        qint64 startMs = 0;
        qint64 endMs = 0; // 0 means full durationMs
        float volume = 0.85f;      // 0.0 .. 1.5
        float speed = 1.0f;        // 0.50 .. 2.00
        float pitchSemitones = 0.0f; // -12.0 .. +12.0
        int fadeInMs = 0;          // 0 .. 30000
        int fadeOutMs = 0;         // 0 .. 30000
        bool muted = false;

        bool isLoaded() const { return !filePath.isEmpty(); }

        qint64 effectiveEndMs() const {
            if (durationMs <= 0) return std::max<qint64>(startMs, endMs);
            if (endMs <= 0 || endMs > durationMs) return durationMs;
            return std::max(startMs, endMs);
        }

        qint64 trimmedDurationMs() const {
            return std::max<qint64>(0, effectiveEndMs() - std::max<qint64>(0, startMs));
        }

        qint64 outputDurationMs() const {
            const double spd = std::clamp(static_cast<double>(speed), 0.5, 2.0);
            return static_cast<qint64>(std::llround(static_cast<double>(trimmedDurationMs()) / spd));
        }
    };

    struct MashupMixConfig {
        MashupTrackConfig trackA;
        MashupTrackConfig trackB;
        float masterVolume = 0.85f; // 0.0 .. 1.5
        MashupMonitorMode monitorMode = MashupMonitorMode::Both;

        qint64 totalOutputDurationMs() const {
            const qint64 dA = trackA.isLoaded() ? trackA.outputDurationMs() : 0;
            const qint64 dB = trackB.isLoaded() ? trackB.outputDurationMs() : 0;
            if (monitorMode == MashupMonitorMode::SoloA) return dA;
            if (monitorMode == MashupMonitorMode::SoloB) return dB;
            return std::max(dA, dB);
        }
    };

    /**
     * One decoded + time/pitch-processed + trim/fade/gain deck inside the dual-track mixer.
     * Both live preview and offline WAV export reuse this exact class so exported audio
     * matches preview identically.
     */
    class MashupRenderDeck {
    public:
        MashupRenderDeck() = default;

        bool open(const MashupTrackConfig &cfg, int sampleRate, QString *errorOut = nullptr);
        void close();
        bool isOpen() const { return decoder_.isOpen(); }

        void setLiveParams(float volume, float speed, float pitchSemitones,
                           int fadeInMs, int fadeOutMs, bool muted);
        void seekTimelineMs(qint64 timelineMs);

        /**
         * Renders up to outFrames interleaved stereo samples starting at timelineFrame.
         * Returns number of frames rendered (remaining frames are left untouched or silent).
         * Sets outSourcePosMs to current source file playback position in ms.
         */
        size_t renderFrames(qint64 timelineFrame,
                            float *outInterleavedStereo,
                            size_t outFrames,
                            qint64 &outSourcePosMs);

        qint64 outputDurationFrames() const;
        const MashupTrackConfig &config() const { return cfg_; }
        bool finished() const { return finished_; }

    private:
        static size_t pullTrimmedCallback(void *userData, float *dst, size_t maxFrames);
        size_t pullTrimmed(float *dst, size_t maxFrames);
        float computeEnvelopeGain(qint64 timelineFrame, qint64 totalOutFrames) const;

        MashupTrackConfig cfg_;
        int sampleRate_ = 48000;
        AudioDecoder decoder_;
        TimePitchShifter shifter_;

        qint64 startFrame_ = 0;
        qint64 endFrame_ = 0;
        qint64 sourceReadFrame_ = 0;
        double sourceCursorFrames_ = 0.0;
        bool finished_ = false;
    };

    /**
     * Dual-track PCM mixer engine with synchronized single-output playback
     * (QAudioSink + lock-free SPSC ring buffer) and lossless WAV export.
     */
    class MashupEngine : public QObject {
        Q_OBJECT
    public:
        explicit MashupEngine(QObject *parent = nullptr);
        ~MashupEngine() override;

        static bool isIndependentPitchSupported();

        bool loadTrackA(const MashupTrackConfig &cfg, QString *errorOut = nullptr);
        bool loadTrackB(const MashupTrackConfig &cfg, QString *errorOut = nullptr);
        void removeTrackA();
        void removeTrackB();

        /**
         * Updates trim/fade/speed/pitch/volume/master parameters cleanly.
         * Safe to call while playing.
         */
        void updateConfig(const MashupMixConfig &cfg);
        MashupMixConfig config() const;

        void play();
        void pause();
        void stop();
        void seekTimelineMs(qint64 timelineMs);

        bool isPlaying() const { return playing_; }
        qint64 timelinePositionMs() const { return timelinePosMs_.load(std::memory_order_relaxed); }
        qint64 trackAPositionMs() const { return trackAPosMs_.load(std::memory_order_relaxed); }
        qint64 trackBPositionMs() const { return trackBPosMs_.load(std::memory_order_relaxed); }
        qint64 totalDurationMs() const;

        /**
         * Exports the current mashup mix to a lossless stereo WAV file.
         * Refuses to overwrite Track A or Track B source files.
         * Can be called from a background thread (e.g. QtConcurrent::run).
         */
        static bool exportToWav(const MashupMixConfig &cfg,
                                const QString &outputPath,
                                int sampleRate,
                                WavExportFormat format,
                                const std::atomic<bool> *cancelFlag,
                                const std::function<void(int percent)> &onProgress,
                                QString *errorOut = nullptr);

    signals:
        void positionUpdated(qint64 timelineMs, qint64 trackAMs, qint64 trackBMs);
        void durationChanged(qint64 totalMs);
        void playbackStateChanged(bool playing);
        void finished();
        void errorOccurred(const QString &message);

    private:
        void ensureAudioOutput();
        void ensureWorkerStarted();
        void shutdownWorker();
        void workerLoop();
        void pollUi();

        int sampleRate_ = 48000;
        bool playing_ = false;

        mutable std::mutex cfgMutex_;
        MashupMixConfig cfg_;

        SpscStereoRingBuffer ring_{24576};
        std::unique_ptr<PcmOutputDevice> outputDevice_;
        std::unique_ptr<QAudioSink> audioSink_;

        std::thread worker_;
        std::mutex cmdMutex_;
        std::condition_variable cmdCv_;
        bool workerExit_ = false;
        bool reloadA_ = false;
        bool reloadB_ = false;
        bool removeA_ = false;
        bool removeB_ = false;
        bool doSeek_ = false;
        qint64 pendingSeekMs_ = 0;
        bool playingFlag_ = false;
        bool liveParamsDirty_ = false;

        std::atomic<qint64> timelinePosMs_{0};
        std::atomic<qint64> trackAPosMs_{0};
        std::atomic<qint64> trackBPosMs_{0};
        std::atomic<bool> endFlag_{false};
        std::atomic<bool> errorFlag_{false};
        std::mutex errorMutex_;
        QString lastError_;

        QTimer pollTimer_;
        qint64 lastTotalDurMs_ = -1;
    };

} // namespace stereoz
