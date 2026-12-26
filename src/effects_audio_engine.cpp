#include "effects_audio_engine.hpp"

#include <QAudioDevice>
#include <QMediaDevices>
#include <algorithm>
#include <chrono>
#include <vector>

namespace stereoz {

    EffectsAudioEngine::EffectsAudioEngine(QObject *parent) : QObject(parent) {
        processor_.prepare(sampleRate_);
        pollTimer_.setInterval(60);
        connect(&pollTimer_, &QTimer::timeout, this, &EffectsAudioEngine::pollUiState);
        pollTimer_.start();
    }

    EffectsAudioEngine::~EffectsAudioEngine() {
        pollTimer_.stop();
        stop();
        shutdownWorker();
        if (audioSink_) {
            audioSink_->stop();
            audioSink_.reset();
        }
        outputDevice_.reset();
    }

    void EffectsAudioEngine::ensureAudioOutput() {
        if (audioSink_ && outputDevice_) return;
        const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
        if (dev.isNull()) {
            // No hardware audio sink available (e.g., headless environment).
            return;
        }
        const QAudioFormat fmt = negotiateStereoFormat(dev, sampleRate_);
        if (fmt.sampleRate() > 0 && fmt.sampleRate() != sampleRate_) {
            sampleRate_ = fmt.sampleRate();
            processor_.prepare(sampleRate_);
        }
        outputDevice_ = std::make_unique<PcmOutputDevice>(&ring_, fmt.sampleFormat());
        outputDevice_->setVolume(volume_);
        outputDevice_->setMuted(muted_);
        outputDevice_->setActive(false);

        audioSink_ = std::make_unique<QAudioSink>(dev, fmt);
        audioSink_->setBufferSize(static_cast<qsizetype>(sampleRate_ * 2 * (fmt.sampleFormat() == QAudioFormat::Float ? 4 : 2) / 10));
        audioSink_->start(outputDevice_.get());
    }

    void EffectsAudioEngine::ensureWorkerStarted() {
        if (worker_.joinable()) return;
        workerExit_ = false;
        worker_ = std::thread([this]() { workerLoop(); });
    }

    void EffectsAudioEngine::shutdownWorker() {
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            workerExit_ = true;
            playingFlag_ = false;
        }
        cmdCv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    bool EffectsAudioEngine::loadTrack(const QString &filePath, qint64 startPositionMs, bool autoPlay) {
        if (filePath.isEmpty()) return false;
        ensureAudioOutput();
        ensureWorkerStarted();

        currentFilePath_ = filePath;
        endReachedFlag_.store(false, std::memory_order_relaxed);
        hasErrorFlag_.store(false, std::memory_order_relaxed);
        currentPosMs_.store(std::max<qint64>(0, startPositionMs), std::memory_order_relaxed);

        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            pendingFilePath_ = filePath;
            pendingLoadStartMs_ = std::max<qint64>(0, startPositionMs);
            hasLoadCmd_ = true;
            hasSeekCmd_ = false;
            hasResetCmd_ = false;
            playingFlag_ = autoPlay;
        }
        ring_.requestClear();
        cmdCv_.notify_all();

        const PlaybackState nextState = autoPlay ? PlaybackState::Playing : PlaybackState::Paused;
        if (outputDevice_) outputDevice_->setActive(autoPlay);
        if (state_ != nextState) {
            state_ = nextState;
            emit playbackStateChanged(state_);
        }
        lastPlaying_ = autoPlay;
        return true;
    }

    void EffectsAudioEngine::play() {
        if (currentFilePath_.isEmpty()) return;
        ensureAudioOutput();
        ensureWorkerStarted();

        if (state_ == PlaybackState::Stopped) {
            loadTrack(currentFilePath_, currentPosMs_.load(std::memory_order_relaxed), true);
            return;
        }
        if (endReachedFlag_.exchange(false, std::memory_order_relaxed)) {
            seekMs(0);
        }

        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            playingFlag_ = true;
        }
        if (outputDevice_) outputDevice_->setActive(true);
        cmdCv_.notify_all();

        if (state_ != PlaybackState::Playing) {
            state_ = PlaybackState::Playing;
            emit playbackStateChanged(state_);
        }
        lastPlaying_ = true;
    }

    void EffectsAudioEngine::pause() {
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            playingFlag_ = false;
        }
        if (outputDevice_) outputDevice_->setActive(false);
        cmdCv_.notify_all();

        if (state_ != PlaybackState::Paused && state_ != PlaybackState::Stopped) {
            state_ = PlaybackState::Paused;
            emit playbackStateChanged(state_);
        }
        lastPlaying_ = false;
    }

    void EffectsAudioEngine::stop() {
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            playingFlag_ = false;
            hasResetCmd_ = true;
            hasSeekCmd_ = false;
        }
        if (outputDevice_) outputDevice_->setActive(false);
        ring_.requestClear();
        currentPosMs_.store(0, std::memory_order_relaxed);
        endReachedFlag_.store(false, std::memory_order_relaxed);
        cmdCv_.notify_all();

        if (state_ != PlaybackState::Stopped) {
            state_ = PlaybackState::Stopped;
            emit playbackStateChanged(state_);
        }
        lastPlaying_ = false;
        emit positionChanged(0);
    }

    void EffectsAudioEngine::seekMs(qint64 posMs) {
        const qint64 dur = currentDurationMs_.load(std::memory_order_relaxed);
        qint64 clamped = std::max<qint64>(0, posMs);
        if (dur > 0) clamped = std::min(clamped, dur);

        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            pendingSeekMs_ = clamped;
            hasSeekCmd_ = true;
        }
        ring_.requestClear();
        currentPosMs_.store(clamped, std::memory_order_relaxed);
        endReachedFlag_.store(false, std::memory_order_relaxed);
        cmdCv_.notify_all();
        emit positionChanged(clamped);
    }

    void EffectsAudioEngine::setEffectsConfig(const AudioEffectsConfig &cfg) {
        processor_.setConfig(cfg);
    }

    AudioEffectsConfig EffectsAudioEngine::effectsConfig() const {
        return processor_.config();
    }

    void EffectsAudioEngine::setVolume(float linearVol) {
        volume_ = std::clamp(linearVol, 0.0f, 1.5f);
        if (outputDevice_) outputDevice_->setVolume(volume_);
    }

    void EffectsAudioEngine::setMuted(bool muted) {
        muted_ = muted;
        if (outputDevice_) outputDevice_->setMuted(muted_);
    }

    bool EffectsAudioEngine::isMuted() const {
        return muted_;
    }

    size_t EffectsAudioEngine::pullDecoderCallback(void *userData, float *dst, size_t maxFrames) {
        auto *self = static_cast<EffectsAudioEngine *>(userData);
        return self->decoder_.readFrames(dst, maxFrames);
    }

    void EffectsAudioEngine::workerLoop() {
        constexpr size_t kRenderFrames = 512;
        std::vector<float> renderBuf(kRenderFrames * 2, 0.0f);
        double sourceFrameCursor = 0.0;
        bool reachedEof = false;

        while (true) {
            bool doLoad = false;
            QString loadPath;
            qint64 loadStartMs = 0;
            bool doSeek = false;
            qint64 seekTargetMs = 0;
            bool doReset = false;
            bool isPlaying = false;

            {
                std::unique_lock<std::mutex> lk(cmdMutex_);
                cmdCv_.wait_for(lk, std::chrono::milliseconds(8), [&]() {
                    return workerExit_ || hasLoadCmd_ || hasSeekCmd_ || hasResetCmd_ || playingFlag_;
                });

                if (workerExit_) break;

                if (hasLoadCmd_) {
                    doLoad = true;
                    loadPath = pendingFilePath_;
                    loadStartMs = pendingLoadStartMs_;
                    hasLoadCmd_ = false;
                }
                if (hasResetCmd_) {
                    doReset = true;
                    hasResetCmd_ = false;
                }
                if (hasSeekCmd_) {
                    doSeek = true;
                    seekTargetMs = pendingSeekMs_;
                    hasSeekCmd_ = false;
                }
                isPlaying = playingFlag_;
            }

            if (doLoad) {
                QString err;
                decoder_.close();
                processor_.reset();
                reachedEof = false;

                if (decoder_.open(loadPath, sampleRate_, &err)) {
                    decoderOpen_ = true;
                    const qint64 durMs = decoder_.durationMs();
                    currentDurationMs_.store(durMs, std::memory_order_relaxed);
                    if (loadStartMs > 0) {
                        decoder_.seekMs(loadStartMs);
                    }
                    sourceFrameCursor = static_cast<double>(decoder_.positionFrames());
                    currentPosMs_.store((static_cast<qint64>(sourceFrameCursor) * 1000) / sampleRate_,
                                        std::memory_order_relaxed);
                } else {
                    decoderOpen_ = false;
                    {
                        std::lock_guard<std::mutex> el(errorMutex_);
                        lastErrorMsg_ = err.isEmpty() ? QStringLiteral("Failed to decode audio file.") : err;
                    }
                    hasErrorFlag_.store(true, std::memory_order_release);
                    {
                        std::lock_guard<std::mutex> lk(cmdMutex_);
                        playingFlag_ = false;
                    }
                    isPlaying = false;
                }
            }

            if (doReset && decoderOpen_) {
                decoder_.seekMs(0);
                processor_.reset();
                sourceFrameCursor = 0.0;
                reachedEof = false;
                currentPosMs_.store(0, std::memory_order_relaxed);
            }

            if (doSeek && decoderOpen_) {
                decoder_.seekMs(seekTargetMs);
                processor_.reset();
                sourceFrameCursor = static_cast<double>(decoder_.positionFrames());
                reachedEof = false;
                currentPosMs_.store((static_cast<qint64>(sourceFrameCursor) * 1000) / sampleRate_,
                                    std::memory_order_relaxed);
            }

            if (!isPlaying || !decoderOpen_ || reachedEof) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }

            // Fill ring buffer ahead to prevent audio underruns.
            int chunks = 0;
            while (chunks < 6 && ring_.writeAvailable() >= kRenderFrames) {
                {
                    std::lock_guard<std::mutex> lk(cmdMutex_);
                    if (workerExit_ || hasLoadCmd_ || hasSeekCmd_ || hasResetCmd_ || !playingFlag_) {
                        break;
                    }
                }

                double srcConsumed = 0.0;
                const size_t got = processor_.process(
                    &EffectsAudioEngine::pullDecoderCallback,
                    this,
                    renderBuf.data(),
                    kRenderFrames,
                    srcConsumed);

                if (got == 0) {
                    // Wait until the ring buffer mostly drains before signaling EOF.
                    if (ring_.readAvailable() < 256) {
                        reachedEof = true;
                        endReachedFlag_.store(true, std::memory_order_release);
                        {
                            std::lock_guard<std::mutex> lk(cmdMutex_);
                            playingFlag_ = false;
                        }
                    }
                    break;
                }

                ring_.write(renderBuf.data(), got);
                sourceFrameCursor += srcConsumed;
                const qint64 durMs = currentDurationMs_.load(std::memory_order_relaxed);
                qint64 posMs = (static_cast<qint64>(std::llround(sourceFrameCursor)) * 1000) / sampleRate_;
                if (durMs > 0) posMs = std::clamp<qint64>(posMs, 0, durMs);
                currentPosMs_.store(posMs, std::memory_order_relaxed);
                ++chunks;
            }

            if (chunks == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
        }

        decoder_.close();
        decoderOpen_ = false;
    }

    void EffectsAudioEngine::pollUiState() {
        if (hasErrorFlag_.exchange(false, std::memory_order_acq_rel)) {
            QString msg;
            {
                std::lock_guard<std::mutex> el(errorMutex_);
                msg = lastErrorMsg_;
            }
            if (outputDevice_) outputDevice_->setActive(false);
            state_ = PlaybackState::Stopped;
            emit playbackStateChanged(state_);
            emit errorOccurred(msg);
            return;
        }

        const qint64 dur = currentDurationMs_.load(std::memory_order_relaxed);
        if (dur != lastEmittedDurMs_) {
            lastEmittedDurMs_ = dur;
            emit durationChanged(dur);
        }

        const qint64 pos = currentPosMs_.load(std::memory_order_relaxed);
        if (pos != lastEmittedPosMs_ && (state_ == PlaybackState::Playing || state_ == PlaybackState::Paused)) {
            lastEmittedPosMs_ = pos;
            emit positionChanged(pos);
        }

        if (endReachedFlag_.exchange(false, std::memory_order_acq_rel)) {
            if (outputDevice_) outputDevice_->setActive(false);
            state_ = PlaybackState::Stopped;
            emit playbackStateChanged(state_);
            emit endOfMedia();
        }
    }

} // namespace stereoz
