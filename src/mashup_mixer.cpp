#include "mashup_mixer.hpp"

#include <QAudioDevice>
#include <QFile>
#include <QFileInfo>
#include <QMediaDevices>
#include <chrono>
#include <cmath>
#include <cstring>

namespace stereoz {
    namespace {

        void writeLe16(uint8_t *dst, uint16_t v) {
            dst[0] = static_cast<uint8_t>(v & 0xFFu);
            dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        }

        void writeLe32(uint8_t *dst, uint32_t v) {
            dst[0] = static_cast<uint8_t>(v & 0xFFu);
            dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
            dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
            dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        }

        QString canonicalOrClean(const QString &path) {
            if (path.isEmpty()) return {};
            const QFileInfo fi(path);
            const QString canon = fi.canonicalFilePath();
            return canon.isEmpty() ? fi.absoluteFilePath() : canon;
        }

        bool writeWavHeader(QFile &file, int sampleRate, uint16_t channels, WavExportFormat fmt, uint64_t dataBytes) {
            const uint16_t audioFormat = (fmt == WavExportFormat::Float32) ? 3u : 1u;
            const uint16_t bitsPerSample = (fmt == WavExportFormat::Pcm16) ? 16u
                                         : (fmt == WavExportFormat::Pcm24) ? 24u : 32u;
            const uint16_t blockAlign = static_cast<uint16_t>(channels * (bitsPerSample / 8u));
            const uint32_t byteRate = static_cast<uint32_t>(sampleRate) * blockAlign;
            const uint32_t dataSize32 = static_cast<uint32_t>(std::min<uint64_t>(dataBytes, 0xFFFFFFFFULL - 36ULL));
            const uint32_t riffSize = 36u + dataSize32;

            uint8_t hdr[44] = {};
            std::memcpy(hdr + 0, "RIFF", 4);
            writeLe32(hdr + 4, riffSize);
            std::memcpy(hdr + 8, "WAVE", 4);
            std::memcpy(hdr + 12, "fmt ", 4);
            writeLe32(hdr + 16, 16u);
            writeLe16(hdr + 20, audioFormat);
            writeLe16(hdr + 22, channels);
            writeLe32(hdr + 24, static_cast<uint32_t>(sampleRate));
            writeLe32(hdr + 28, byteRate);
            writeLe16(hdr + 32, blockAlign);
            writeLe16(hdr + 34, bitsPerSample);
            std::memcpy(hdr + 36, "data", 4);
            writeLe32(hdr + 40, dataSize32);

            return file.write(reinterpret_cast<const char *>(hdr), sizeof(hdr)) == sizeof(hdr);
        }

    } // namespace

    // -------------------------------------------------------------------------
    // MashupRenderDeck
    // -------------------------------------------------------------------------
    bool MashupRenderDeck::open(const MashupTrackConfig &cfg, int sampleRate, QString *errorOut) {
        close();
        if (!cfg.isLoaded()) return false;

        sampleRate_ = std::clamp(sampleRate, 8000, 192000);
        if (!decoder_.open(cfg.filePath, sampleRate_, errorOut)) {
            return false;
        }

        cfg_ = cfg;
        if (cfg_.durationMs <= 0) {
            cfg_.durationMs = decoder_.durationMs();
        }
        const qint64 maxFrame = decoder_.durationFrames() > 0
            ? decoder_.durationFrames()
            : (cfg_.durationMs * sampleRate_) / 1000;
        startFrame_ = std::clamp<qint64>((std::max<qint64>(0, cfg_.startMs) * sampleRate_) / 1000, 0, maxFrame);
        const qint64 effEndMs = cfg_.effectiveEndMs();
        endFrame_ = (effEndMs > 0)
            ? std::clamp<qint64>((effEndMs * sampleRate_) / 1000, startFrame_, maxFrame > 0 ? maxFrame : (effEndMs * sampleRate_) / 1000)
            : maxFrame;

        shifter_.prepare(sampleRate_, 1024);
        sourceReadFrame_ = startFrame_;
        sourceCursorFrames_ = static_cast<double>(startFrame_);
        finished_ = false;
        if (startFrame_ > 0) {
            decoder_.seekFrame(startFrame_);
        }
        return true;
    }

    void MashupRenderDeck::close() {
        decoder_.close();
        cfg_ = MashupTrackConfig{};
        startFrame_ = 0;
        endFrame_ = 0;
        sourceReadFrame_ = 0;
        sourceCursorFrames_ = 0.0;
        finished_ = false;
    }

    void MashupRenderDeck::setLiveParams(float volume, float speed, float pitchSemitones,
                                         int fadeInMs, int fadeOutMs, bool muted) {
        cfg_.volume = std::clamp(volume, 0.0f, 1.5f);
        cfg_.speed = std::clamp(speed, 0.5f, 2.0f);
        cfg_.pitchSemitones = std::clamp(pitchSemitones, -12.0f, 12.0f);
        cfg_.fadeInMs = std::clamp(fadeInMs, 0, 30000);
        cfg_.fadeOutMs = std::clamp(fadeOutMs, 0, 30000);
        cfg_.muted = muted;
    }

    qint64 MashupRenderDeck::outputDurationFrames() const {
        if (!isOpen() && !cfg_.isLoaded()) return 0;
        const qint64 trimmedFrames = (endFrame_ > startFrame_)
            ? (endFrame_ - startFrame_)
            : ((cfg_.trimmedDurationMs() * sampleRate_) / 1000);
        const double spd = std::clamp(static_cast<double>(cfg_.speed), 0.5, 2.0);
        return static_cast<qint64>(std::llround(static_cast<double>(trimmedFrames) / spd));
    }

    void MashupRenderDeck::seekTimelineMs(qint64 timelineMs) {
        if (!isOpen()) return;
        const double spd = std::clamp(static_cast<double>(cfg_.speed), 0.5, 2.0);
        const qint64 offsetSourceFrames = static_cast<qint64>(
            std::llround((std::max<qint64>(0, timelineMs) / 1000.0) * sampleRate_ * spd));
        qint64 targetFrame = startFrame_ + offsetSourceFrames;
        if (endFrame_ > startFrame_ && targetFrame >= endFrame_) {
            sourceReadFrame_ = endFrame_;
            sourceCursorFrames_ = static_cast<double>(endFrame_);
            finished_ = true;
            return;
        }
        if (targetFrame < startFrame_) targetFrame = startFrame_;

        decoder_.seekFrame(targetFrame);
        shifter_.reset();
        sourceReadFrame_ = targetFrame;
        sourceCursorFrames_ = static_cast<double>(targetFrame);
        finished_ = false;
    }

    size_t MashupRenderDeck::pullTrimmedCallback(void *userData, float *dst, size_t maxFrames) {
        return static_cast<MashupRenderDeck *>(userData)->pullTrimmed(dst, maxFrames);
    }

    size_t MashupRenderDeck::pullTrimmed(float *dst, size_t maxFrames) {
        if (!isOpen() || maxFrames == 0) return 0;
        if (endFrame_ > startFrame_ && sourceReadFrame_ >= endFrame_) {
            return 0;
        }
        size_t toRead = maxFrames;
        if (endFrame_ > startFrame_) {
            const qint64 remain = endFrame_ - sourceReadFrame_;
            if (remain <= 0) return 0;
            toRead = std::min(toRead, static_cast<size_t>(remain));
        }
        const size_t got = decoder_.readFrames(dst, toRead);
        sourceReadFrame_ += static_cast<qint64>(got);
        return got;
    }

    float MashupRenderDeck::computeEnvelopeGain(qint64 timelineFrame, qint64 totalOutFrames) const {
        if (cfg_.muted) return 0.0f;
        float gain = std::clamp(cfg_.volume, 0.0f, 1.5f);
        if (gain <= 0.0f) return 0.0f;

        // Short 5 ms edge micro-fade to guarantee click-free trim boundaries.
        const qint64 microFrames = std::max<qint64>(1, (sampleRate_ * 5) / 1000);
        if (timelineFrame < microFrames) {
            gain *= static_cast<float>(timelineFrame) / static_cast<float>(microFrames);
        }
        if (totalOutFrames > microFrames && timelineFrame >= totalOutFrames - microFrames) {
            const qint64 rem = std::max<qint64>(0, totalOutFrames - timelineFrame);
            gain *= static_cast<float>(rem) / static_cast<float>(microFrames);
        }

        // User Fade-In envelope (smooth raised-cosine / sine curve).
        if (cfg_.fadeInMs > 0) {
            const qint64 fadeInFrames = (static_cast<qint64>(cfg_.fadeInMs) * sampleRate_) / 1000;
            if (fadeInFrames > 0 && timelineFrame < fadeInFrames) {
                const float t = std::clamp(static_cast<float>(timelineFrame) / static_cast<float>(fadeInFrames), 0.0f, 1.0f);
                gain *= std::sin(t * 1.57079632679f);
            }
        }

        // User Fade-Out envelope (smooth cosine curve).
        if (cfg_.fadeOutMs > 0 && totalOutFrames > 0) {
            const qint64 fadeOutFrames = (static_cast<qint64>(cfg_.fadeOutMs) * sampleRate_) / 1000;
            if (fadeOutFrames > 0 && timelineFrame >= totalOutFrames - fadeOutFrames) {
                const qint64 rem = std::max<qint64>(0, totalOutFrames - timelineFrame);
                const float t = std::clamp(static_cast<float>(rem) / static_cast<float>(fadeOutFrames), 0.0f, 1.0f);
                gain *= std::sin(t * 1.57079632679f);
            }
        }

        return gain;
    }

    size_t MashupRenderDeck::renderFrames(qint64 timelineFrame,
                                          float *outInterleavedStereo,
                                          size_t outFrames,
                                          qint64 &outSourcePosMs) {
        if (!isOpen() || finished_ || !outInterleavedStereo || outFrames == 0) {
            outSourcePosMs = (static_cast<qint64>(sourceCursorFrames_) * 1000) / std::max(1, sampleRate_);
            return 0;
        }

        const qint64 totalOutFrames = outputDurationFrames();
        if (totalOutFrames > 0 && timelineFrame >= totalOutFrames) {
            finished_ = true;
            outSourcePosMs = cfg_.effectiveEndMs();
            return 0;
        }

        double srcConsumed = 0.0;
        const size_t got = shifter_.process(
            &MashupRenderDeck::pullTrimmedCallback,
            this,
            cfg_.speed,
            cfg_.pitchSemitones,
            outInterleavedStereo,
            outFrames,
            srcConsumed);

        if (got == 0) {
            finished_ = true;
            outSourcePosMs = cfg_.effectiveEndMs();
            return 0;
        }

        for (size_t i = 0; i < got; ++i) {
            const float env = computeEnvelopeGain(timelineFrame + static_cast<qint64>(i), totalOutFrames);
            outInterleavedStereo[i * 2] *= env;
            outInterleavedStereo[i * 2 + 1] *= env;
        }

        sourceCursorFrames_ += srcConsumed;
        if (endFrame_ > startFrame_) {
            sourceCursorFrames_ = std::min(sourceCursorFrames_, static_cast<double>(endFrame_));
        }
        outSourcePosMs = (static_cast<qint64>(std::llround(sourceCursorFrames_)) * 1000) / sampleRate_;
        return got;
    }

    // -------------------------------------------------------------------------
    // MashupEngine
    // -------------------------------------------------------------------------
    MashupEngine::MashupEngine(QObject *parent) : QObject(parent) {
        pollTimer_.setInterval(60);
        connect(&pollTimer_, &QTimer::timeout, this, &MashupEngine::pollUi);
        pollTimer_.start();
    }

    MashupEngine::~MashupEngine() {
        pollTimer_.stop();
        stop();
        shutdownWorker();
        if (audioSink_) {
            audioSink_->stop();
            audioSink_.reset();
        }
        outputDevice_.reset();
    }

    bool MashupEngine::isIndependentPitchSupported() {
        return TimePitchShifter::supportsIndependentPitch();
    }

    void MashupEngine::ensureAudioOutput() {
        if (audioSink_ && outputDevice_) return;
        const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
        if (dev.isNull()) return;

        const QAudioFormat fmt = negotiateStereoFormat(dev, sampleRate_);
        if (fmt.sampleRate() > 0) sampleRate_ = fmt.sampleRate();

        outputDevice_ = std::make_unique<PcmOutputDevice>(&ring_, fmt.sampleFormat());
        outputDevice_->setVolume(1.0f); // Master volume applied inside mixer!
        outputDevice_->setMuted(false);
        outputDevice_->setActive(false);

        audioSink_ = std::make_unique<QAudioSink>(dev, fmt);
        audioSink_->setBufferSize(static_cast<qsizetype>(sampleRate_ * 2 * (fmt.sampleFormat() == QAudioFormat::Float ? 4 : 2) / 10));
        audioSink_->start(outputDevice_.get());
    }

    void MashupEngine::ensureWorkerStarted() {
        if (worker_.joinable()) return;
        workerExit_ = false;
        worker_ = std::thread([this]() { workerLoop(); });
    }

    void MashupEngine::shutdownWorker() {
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            workerExit_ = true;
            playingFlag_ = false;
        }
        cmdCv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    bool MashupEngine::loadTrackA(const MashupTrackConfig &cfg, QString *errorOut) {
        if (!cfg.isLoaded() || !QFileInfo::exists(cfg.filePath)) {
            if (errorOut) *errorOut = QStringLiteral("Track A file does not exist.");
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            cfg_.trackA = cfg;
        }
        ensureWorkerStarted();
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            reloadA_ = true;
            removeA_ = false;
        }
        ring_.requestClear();
        cmdCv_.notify_all();
        emit durationChanged(totalDurationMs());
        return true;
    }

    bool MashupEngine::loadTrackB(const MashupTrackConfig &cfg, QString *errorOut) {
        if (!cfg.isLoaded() || !QFileInfo::exists(cfg.filePath)) {
            if (errorOut) *errorOut = QStringLiteral("Track B file does not exist.");
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            cfg_.trackB = cfg;
        }
        ensureWorkerStarted();
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            reloadB_ = true;
            removeB_ = false;
        }
        ring_.requestClear();
        cmdCv_.notify_all();
        emit durationChanged(totalDurationMs());
        return true;
    }

    void MashupEngine::removeTrackA() {
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            cfg_.trackA = MashupTrackConfig{};
        }
        trackAPosMs_.store(0, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            removeA_ = true;
            reloadA_ = false;
        }
        ring_.requestClear();
        cmdCv_.notify_all();
        emit durationChanged(totalDurationMs());
    }

    void MashupEngine::removeTrackB() {
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            cfg_.trackB = MashupTrackConfig{};
        }
        trackBPosMs_.store(0, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            removeB_ = true;
            reloadB_ = false;
        }
        ring_.requestClear();
        cmdCv_.notify_all();
        emit durationChanged(totalDurationMs());
    }

    void MashupEngine::updateConfig(const MashupMixConfig &cfg) {
        bool needReloadA = false;
        bool needReloadB = false;
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            if (cfg_.trackA.startMs != cfg.trackA.startMs || cfg_.trackA.endMs != cfg.trackA.endMs) {
                if (cfg.trackA.isLoaded()) needReloadA = true;
            }
            if (cfg_.trackB.startMs != cfg.trackB.startMs || cfg_.trackB.endMs != cfg.trackB.endMs) {
                if (cfg.trackB.isLoaded()) needReloadB = true;
            }
            cfg_ = cfg;
        }
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            liveParamsDirty_ = true;
            if (needReloadA) reloadA_ = true;
            if (needReloadB) reloadB_ = true;
        }
        if (needReloadA || needReloadB) {
            ring_.requestClear();
        }
        cmdCv_.notify_all();
        emit durationChanged(totalDurationMs());
    }

    MashupMixConfig MashupEngine::config() const {
        std::lock_guard<std::mutex> lk(cfgMutex_);
        return cfg_;
    }

    qint64 MashupEngine::totalDurationMs() const {
        std::lock_guard<std::mutex> lk(cfgMutex_);
        return cfg_.totalOutputDurationMs();
    }

    void MashupEngine::play() {
        const auto snap = config();
        if (!snap.trackA.isLoaded() && !snap.trackB.isLoaded()) {
            emit errorOccurred(QStringLiteral("Load at least Track A or Track B before playing."));
            return;
        }
        ensureAudioOutput();
        ensureWorkerStarted();
        endFlag_.store(false, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            playingFlag_ = true;
        }
        if (outputDevice_) outputDevice_->setActive(true);
        cmdCv_.notify_all();

        if (!playing_) {
            playing_ = true;
            emit playbackStateChanged(true);
        }
    }

    void MashupEngine::pause() {
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            playingFlag_ = false;
        }
        if (outputDevice_) outputDevice_->setActive(false);
        cmdCv_.notify_all();

        if (playing_) {
            playing_ = false;
            emit playbackStateChanged(false);
        }
    }

    void MashupEngine::stop() {
        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            playingFlag_ = false;
            doSeek_ = true;
            pendingSeekMs_ = 0;
        }
        if (outputDevice_) outputDevice_->setActive(false);
        ring_.requestClear();
        timelinePosMs_.store(0, std::memory_order_relaxed);
        endFlag_.store(false, std::memory_order_relaxed);
        cmdCv_.notify_all();

        if (playing_) {
            playing_ = false;
            emit playbackStateChanged(false);
        }
        const auto snap = config();
        trackAPosMs_.store(snap.trackA.isLoaded() ? snap.trackA.startMs : 0, std::memory_order_relaxed);
        trackBPosMs_.store(snap.trackB.isLoaded() ? snap.trackB.startMs : 0, std::memory_order_relaxed);
        emit positionUpdated(0, trackAPosMs_.load(), trackBPosMs_.load());
    }

    void MashupEngine::seekTimelineMs(qint64 timelineMs) {
        const qint64 dur = totalDurationMs();
        qint64 clamped = std::max<qint64>(0, timelineMs);
        if (dur > 0) clamped = std::min(clamped, dur);

        {
            std::lock_guard<std::mutex> lk(cmdMutex_);
            doSeek_ = true;
            pendingSeekMs_ = clamped;
        }
        ring_.requestClear();
        timelinePosMs_.store(clamped, std::memory_order_relaxed);
        endFlag_.store(false, std::memory_order_relaxed);
        cmdCv_.notify_all();
    }

    void MashupEngine::workerLoop() {
        MashupRenderDeck deckA;
        MashupRenderDeck deckB;

        constexpr size_t kBlockFrames = 512;
        std::vector<float> bufA(kBlockFrames * 2, 0.0f);
        std::vector<float> bufB(kBlockFrames * 2, 0.0f);
        std::vector<float> mixBuf(kBlockFrames * 2, 0.0f);

        qint64 timelineFrame = 0;

        while (true) {
            bool doReloadA = false, doReloadB = false;
            bool doRemoveA = false, doRemoveB = false;
            bool seekNow = false;
            qint64 seekMs = 0;
            bool applyLive = false;
            bool isPlaying = false;

            {
                std::unique_lock<std::mutex> lk(cmdMutex_);
                cmdCv_.wait_for(lk, std::chrono::milliseconds(8), [&]() {
                    return workerExit_ || reloadA_ || reloadB_ || removeA_ || removeB_ ||
                           doSeek_ || liveParamsDirty_ || playingFlag_;
                });
                if (workerExit_) break;
                doReloadA = reloadA_; reloadA_ = false;
                doReloadB = reloadB_; reloadB_ = false;
                doRemoveA = removeA_; removeA_ = false;
                doRemoveB = removeB_; removeB_ = false;
                seekNow = doSeek_; seekMs = pendingSeekMs_; doSeek_ = false;
                applyLive = liveParamsDirty_; liveParamsDirty_ = false;
                isPlaying = playingFlag_;
            }

            const MashupMixConfig snap = config();

            if (doRemoveA) deckA.close();
            if (doRemoveB) deckB.close();

            if (doReloadA && snap.trackA.isLoaded()) {
                QString err;
                if (!deckA.open(snap.trackA, sampleRate_, &err)) {
                    std::lock_guard<std::mutex> el(errorMutex_);
                    lastError_ = QStringLiteral("Track A error: %1").arg(err);
                    errorFlag_.store(true, std::memory_order_release);
                } else {
                    deckA.seekTimelineMs((timelineFrame * 1000) / sampleRate_);
                }
            }
            if (doReloadB && snap.trackB.isLoaded()) {
                QString err;
                if (!deckB.open(snap.trackB, sampleRate_, &err)) {
                    std::lock_guard<std::mutex> el(errorMutex_);
                    lastError_ = QStringLiteral("Track B error: %1").arg(err);
                    errorFlag_.store(true, std::memory_order_release);
                } else {
                    deckB.seekTimelineMs((timelineFrame * 1000) / sampleRate_);
                }
            }

            if (applyLive) {
                if (deckA.isOpen()) {
                    deckA.setLiveParams(snap.trackA.volume, snap.trackA.speed, snap.trackA.pitchSemitones,
                                        snap.trackA.fadeInMs, snap.trackA.fadeOutMs, snap.trackA.muted);
                }
                if (deckB.isOpen()) {
                    deckB.setLiveParams(snap.trackB.volume, snap.trackB.speed, snap.trackB.pitchSemitones,
                                        snap.trackB.fadeInMs, snap.trackB.fadeOutMs, snap.trackB.muted);
                }
            }

            if (seekNow) {
                timelineFrame = (std::max<qint64>(0, seekMs) * sampleRate_) / 1000;
                if (deckA.isOpen()) deckA.seekTimelineMs(seekMs);
                if (deckB.isOpen()) deckB.seekTimelineMs(seekMs);
                timelinePosMs_.store(seekMs, std::memory_order_relaxed);
                trackAPosMs_.store(snap.trackA.isLoaded() ? static_cast<qint64>(snap.trackA.startMs + seekMs * snap.trackA.speed) : 0,
                                   std::memory_order_relaxed);
                trackBPosMs_.store(snap.trackB.isLoaded() ? static_cast<qint64>(snap.trackB.startMs + seekMs * snap.trackB.speed) : 0,
                                   std::memory_order_relaxed);
            }

            if (!isPlaying || (!deckA.isOpen() && !deckB.isOpen())) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }

            int chunks = 0;
            while (chunks < 6 && ring_.writeAvailable() >= kBlockFrames) {
                {
                    std::lock_guard<std::mutex> lk(cmdMutex_);
                    if (workerExit_ || reloadA_ || reloadB_ || removeA_ || removeB_ ||
                        doSeek_ || !playingFlag_) {
                        break;
                    }
                }

                const MashupMixConfig cur = config();
                const bool useA = deckA.isOpen() && (cur.monitorMode != MashupMonitorMode::SoloB);
                const bool useB = deckB.isOpen() && (cur.monitorMode != MashupMonitorMode::SoloA);

                std::fill(bufA.begin(), bufA.end(), 0.0f);
                std::fill(bufB.begin(), bufB.end(), 0.0f);

                qint64 posAMs = trackAPosMs_.load(std::memory_order_relaxed);
                qint64 posBMs = trackBPosMs_.load(std::memory_order_relaxed);
                const size_t gotA = useA ? deckA.renderFrames(timelineFrame, bufA.data(), kBlockFrames, posAMs) : 0;
                const size_t gotB = useB ? deckB.renderFrames(timelineFrame, bufB.data(), kBlockFrames, posBMs) : 0;
                const size_t produced = std::max(gotA, gotB);

                if (produced == 0) {
                    if (ring_.readAvailable() < 256) {
                        endFlag_.store(true, std::memory_order_release);
                        std::lock_guard<std::mutex> lk(cmdMutex_);
                        playingFlag_ = false;
                    }
                    break;
                }

                const float master = std::clamp(cur.masterVolume, 0.0f, 1.5f);
                for (size_t i = 0; i < produced * 2; ++i) {
                    const float summed = (bufA[i] + bufB[i]) * master;
                    mixBuf[i] = softLimitSample(summed);
                }

                ring_.write(mixBuf.data(), produced);
                timelineFrame += static_cast<qint64>(produced);
                timelinePosMs_.store((timelineFrame * 1000) / sampleRate_, std::memory_order_relaxed);
                if (useA) trackAPosMs_.store(posAMs, std::memory_order_relaxed);
                if (useB) trackBPosMs_.store(posBMs, std::memory_order_relaxed);
                ++chunks;
            }

            if (chunks == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
        }

        deckA.close();
        deckB.close();
    }

    void MashupEngine::pollUi() {
        if (errorFlag_.exchange(false, std::memory_order_acq_rel)) {
            QString msg;
            {
                std::lock_guard<std::mutex> el(errorMutex_);
                msg = lastError_;
            }
            emit errorOccurred(msg);
        }

        const qint64 dur = totalDurationMs();
        if (dur != lastTotalDurMs_) {
            lastTotalDurMs_ = dur;
            emit durationChanged(dur);
        }

        if (playing_) {
            emit positionUpdated(timelinePosMs_.load(std::memory_order_relaxed),
                                 trackAPosMs_.load(std::memory_order_relaxed),
                                 trackBPosMs_.load(std::memory_order_relaxed));
        }

        if (endFlag_.exchange(false, std::memory_order_acq_rel)) {
            if (outputDevice_) outputDevice_->setActive(false);
            playing_ = false;
            emit playbackStateChanged(false);
            emit finished();
        }
    }

    // -------------------------------------------------------------------------
    // Lossless WAV Exporter
    // -------------------------------------------------------------------------
    bool MashupEngine::exportToWav(const MashupMixConfig &cfg,
                                   const QString &outputPath,
                                   int sampleRate,
                                   WavExportFormat format,
                                   const std::atomic<bool> *cancelFlag,
                                   const std::function<void(int percent)> &onProgress,
                                   QString *errorOut) {
        if (outputPath.isEmpty()) {
            if (errorOut) *errorOut = QStringLiteral("Output path is empty.");
            return false;
        }
        if (!cfg.trackA.isLoaded() && !cfg.trackB.isLoaded()) {
            if (errorOut) *errorOut = QStringLiteral("No tracks loaded for export.");
            return false;
        }

        // Strict safeguard: never overwrite Track A or Track B source files.
        const QString outCanon = canonicalOrClean(outputPath);
        if (cfg.trackA.isLoaded() && outCanon.compare(canonicalOrClean(cfg.trackA.filePath), Qt::CaseSensitive) == 0) {
            if (errorOut) *errorOut = QStringLiteral("Refusing to overwrite Track A source file.");
            return false;
        }
        if (cfg.trackB.isLoaded() && outCanon.compare(canonicalOrClean(cfg.trackB.filePath), Qt::CaseSensitive) == 0) {
            if (errorOut) *errorOut = QStringLiteral("Refusing to overwrite Track B source file.");
            return false;
        }

        sampleRate = std::clamp(sampleRate, 8000, 192000);

        MashupRenderDeck deckA;
        MashupRenderDeck deckB;
        const bool useA = cfg.trackA.isLoaded() && (cfg.monitorMode != MashupMonitorMode::SoloB);
        const bool useB = cfg.trackB.isLoaded() && (cfg.monitorMode != MashupMonitorMode::SoloA);

        if (useA && !deckA.open(cfg.trackA, sampleRate, errorOut)) {
            return false;
        }
        if (useB && !deckB.open(cfg.trackB, sampleRate, errorOut)) {
            return false;
        }

        const qint64 totalFrames = std::max(useA ? deckA.outputDurationFrames() : 0,
                                          useB ? deckB.outputDurationFrames() : 0);

        QFile outFile(outputPath);
        if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (errorOut) *errorOut = QStringLiteral("Could not open output file for writing: %1").arg(outFile.errorString());
            return false;
        }

        if (!writeWavHeader(outFile, sampleRate, 2, format, 0)) {
            if (errorOut) *errorOut = QStringLiteral("Failed to write WAV header.");
            outFile.close();
            QFile::remove(outputPath);
            return false;
        }

        constexpr size_t kBlockFrames = 1024;
        std::vector<float> bufA(kBlockFrames * 2, 0.0f);
        std::vector<float> bufB(kBlockFrames * 2, 0.0f);
        std::vector<float> mixBuf(kBlockFrames * 2, 0.0f);
        std::vector<uint8_t> encodedBytes(kBlockFrames * 2 * 4, 0);

        const float master = std::clamp(cfg.masterVolume, 0.0f, 1.5f);
        qint64 timelineFrame = 0;
        uint64_t totalDataBytes = 0;
        int lastPct = -1;

        while (true) {
            if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
                outFile.close();
                QFile::remove(outputPath);
                if (errorOut) *errorOut = QStringLiteral("Export canceled by user.");
                return false;
            }

            std::fill(bufA.begin(), bufA.end(), 0.0f);
            std::fill(bufB.begin(), bufB.end(), 0.0f);

            qint64 dummyPos = 0;
            const size_t gotA = useA ? deckA.renderFrames(timelineFrame, bufA.data(), kBlockFrames, dummyPos) : 0;
            const size_t gotB = useB ? deckB.renderFrames(timelineFrame, bufB.data(), kBlockFrames, dummyPos) : 0;
            const size_t produced = std::max(gotA, gotB);
            if (produced == 0) break;

            const size_t samples = produced * 2;
            for (size_t i = 0; i < samples; ++i) {
                mixBuf[i] = softLimitSample((bufA[i] + bufB[i]) * master);
            }

            size_t bytesToWrite = 0;
            if (format == WavExportFormat::Pcm16) {
                auto *dst = reinterpret_cast<int16_t *>(encodedBytes.data());
                for (size_t i = 0; i < samples; ++i) {
                    const float s = std::clamp(mixBuf[i], -1.0f, 1.0f);
                    dst[i] = static_cast<int16_t>(std::lrintf(s * 32767.0f));
                }
                bytesToWrite = samples * 2;
            } else if (format == WavExportFormat::Pcm24) {
                uint8_t *dst = encodedBytes.data();
                for (size_t i = 0; i < samples; ++i) {
                    const double s = std::clamp(static_cast<double>(mixBuf[i]), -1.0, 1.0);
                    const int32_t v = static_cast<int32_t>(std::llround(s * 8388607.0));
                    dst[i * 3 + 0] = static_cast<uint8_t>(v & 0xFF);
                    dst[i * 3 + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
                    dst[i * 3 + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
                }
                bytesToWrite = samples * 3;
            } else {
                std::memcpy(encodedBytes.data(), mixBuf.data(), samples * sizeof(float));
                bytesToWrite = samples * sizeof(float);
            }

            if (outFile.write(reinterpret_cast<const char *>(encodedBytes.data()),
                              static_cast<qint64>(bytesToWrite)) != static_cast<qint64>(bytesToWrite)) {
                if (errorOut) *errorOut = QStringLiteral("Disk write failed: %1").arg(outFile.errorString());
                outFile.close();
                QFile::remove(outputPath);
                return false;
            }

            totalDataBytes += bytesToWrite;
            timelineFrame += static_cast<qint64>(produced);

            if (onProgress && totalFrames > 0) {
                const int pct = std::clamp(static_cast<int>((timelineFrame * 100) / totalFrames), 0, 99);
                if (pct != lastPct) {
                    lastPct = pct;
                    onProgress(pct);
                }
            }
        }

        // Patch final RIFF/data sizes cleanly.
        if (!outFile.seek(0) || !writeWavHeader(outFile, sampleRate, 2, format, totalDataBytes)) {
            if (errorOut) *errorOut = QStringLiteral("Failed to finalize WAV header.");
            outFile.close();
            QFile::remove(outputPath);
            return false;
        }
        outFile.close();

        if (onProgress) onProgress(100);
        return true;
    }

} // namespace stereoz
