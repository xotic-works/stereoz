#pragma once

#include "audio_decoder.hpp"
#include "audio_effects.hpp"
#include "pcm_ring_buffer.hpp"

#include <QAudioSink>
#include <QObject>
#include <QString>
#include <QTimer>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace stereoz {

    /**
     * Real-time single-track playback engine driven by FFmpeg decoding,
     * AudioEffectsProcessor (Nightcore / Daycore / Reverb), and QAudioSink.
     *
     * Used seamlessly by MainWindow whenever any audio effect is active so
     * that StereOZ's original dual-deck gapless QMediaPlayer pipeline remains
     * completely untouched when all effects are bypassed.
     */
    class EffectsAudioEngine : public QObject {
        Q_OBJECT
    public:
        enum class PlaybackState {
            Stopped = 0,
            Playing = 1,
            Paused = 2
        };

        explicit EffectsAudioEngine(QObject *parent = nullptr);
        ~EffectsAudioEngine() override;

        bool loadTrack(const QString &filePath, qint64 startPositionMs = 0, bool autoPlay = true);
        void play();
        void pause();
        void stop();
        void seekMs(qint64 posMs);

        void setEffectsConfig(const AudioEffectsConfig &cfg);
        AudioEffectsConfig effectsConfig() const;

        void setVolume(float linearVol);
        void setMuted(bool muted);
        bool isMuted() const;

        PlaybackState playbackState() const { return state_; }
        qint64 positionMs() const { return currentPosMs_.load(std::memory_order_relaxed); }
        qint64 durationMs() const { return currentDurationMs_.load(std::memory_order_relaxed); }
        QString currentFilePath() const { return currentFilePath_; }

    signals:
        void playbackStateChanged(EffectsAudioEngine::PlaybackState state);
        void positionChanged(qint64 posMs);
        void durationChanged(qint64 durMs);
        void endOfMedia();
        void errorOccurred(const QString &message);

    private:
        void ensureAudioOutput();
        void ensureWorkerStarted();
        void shutdownWorker();
        void workerLoop();
        void pollUiState();

        static size_t pullDecoderCallback(void *userData, float *dst, size_t maxFrames);

        QString currentFilePath_;
        PlaybackState state_ = PlaybackState::Stopped;
        int sampleRate_ = 48000;

        AudioDecoder decoder_;
        AudioEffectsProcessor processor_;
        SpscStereoRingBuffer ring_{24576}; // ~0.51 s at 48 kHz
        std::unique_ptr<PcmOutputDevice> outputDevice_;
        std::unique_ptr<QAudioSink> audioSink_;

        // Worker thread synchronization (never touched inside readData()).
        std::thread worker_;
        std::mutex cmdMutex_;
        std::condition_variable cmdCv_;
        bool workerExit_ = false;
        bool hasLoadCmd_ = false;
        QString pendingFilePath_;
        qint64 pendingLoadStartMs_ = 0;
        bool hasSeekCmd_ = false;
        qint64 pendingSeekMs_ = 0;
        bool hasResetCmd_ = false;
        bool decoderOpen_ = false;
        bool playingFlag_ = false;

        std::atomic<bool> endReachedFlag_{false};
        std::atomic<qint64> currentPosMs_{0};
        std::atomic<qint64> currentDurationMs_{0};
        std::atomic<bool> hasErrorFlag_{false};
        std::mutex errorMutex_;
        QString lastErrorMsg_;

        QTimer pollTimer_;
        qint64 lastEmittedPosMs_ = -1;
        qint64 lastEmittedDurMs_ = -1;
        bool lastPlaying_ = false;
        float volume_ = 0.75f;
        bool muted_ = false;
    };

} // namespace stereoz
