#include "audio_decoder.hpp"

#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

namespace stereoz {
    namespace {

        constexpr bool kUseNewChannelLayout =
#if defined(LIBAVUTIL_VERSION_INT) && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
            true;
#else
            false;
#endif

        QString ffErrorString(int errCode) {
            char buf[AV_ERROR_MAX_STRING_SIZE] = {};
            av_strerror(errCode, buf, sizeof(buf));
            return QString::fromUtf8(buf);
        }

        SwrContext *createStereoFloatResampler(const AVCodecContext *codecCtx, int targetSampleRate, QString *errorOut) {
            SwrContext *swr = nullptr;
#if defined(LIBAVUTIL_VERSION_INT) && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
            AVChannelLayout outLayout;
            av_channel_layout_default(&outLayout, AudioDecoder::kOutputChannels);

            AVChannelLayout inLayout;
            std::memset(&inLayout, 0, sizeof(inLayout));
            if (codecCtx->ch_layout.nb_channels > 0 && codecCtx->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC) {
                av_channel_layout_copy(&inLayout, &codecCtx->ch_layout);
            } else {
                const int nbCh = std::max(1, codecCtx->ch_layout.nb_channels);
                av_channel_layout_default(&inLayout, nbCh);
            }

            const int ret = swr_alloc_set_opts2(
                &swr,
                &outLayout,
                AV_SAMPLE_FMT_FLT,
                targetSampleRate,
                &inLayout,
                codecCtx->sample_fmt,
                codecCtx->sample_rate,
                0,
                nullptr);

            av_channel_layout_uninit(&inLayout);
            av_channel_layout_uninit(&outLayout);

            if (ret < 0 || !swr) {
                if (errorOut) *errorOut = QStringLiteral("Failed to allocate audio resampler: %1").arg(ffErrorString(ret));
                return nullptr;
            }
#else
            const int64_t outLayout = AV_CH_LAYOUT_STEREO;
            int64_t inLayout = codecCtx->channel_layout;
            if (inLayout == 0) {
                inLayout = av_get_default_channel_layout(std::max(1, codecCtx->channels));
            }
            swr = swr_alloc_set_opts(
                nullptr,
                outLayout,
                AV_SAMPLE_FMT_FLT,
                targetSampleRate,
                inLayout,
                codecCtx->sample_fmt,
                codecCtx->sample_rate,
                0,
                nullptr);
            if (!swr) {
                if (errorOut) *errorOut = QStringLiteral("Failed to allocate audio resampler.");
                return nullptr;
            }
#endif
            const int initRet = swr_init(swr);
            if (initRet < 0) {
                swr_free(&swr);
                if (errorOut) *errorOut = QStringLiteral("Failed to initialize audio resampler: %1").arg(ffErrorString(initRet));
                return nullptr;
            }
            return swr;
        }

    } // namespace

    AudioDecoder::~AudioDecoder() {
        close();
    }

    bool AudioDecoder::open(const QString &filePath, int targetSampleRate, QString *errorOut) {
        close();

        if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
            if (errorOut) *errorOut = QStringLiteral("Audio file does not exist: %1").arg(filePath);
            return false;
        }
        if (targetSampleRate < 8000 || targetSampleRate > 192000) {
            targetSampleRate = 48000;
        }

        const QByteArray pathBytes = filePath.toUtf8();
        int ret = avformat_open_input(&fmtCtx_, pathBytes.constData(), nullptr, nullptr);
        if (ret < 0 || !fmtCtx_) {
            if (errorOut) *errorOut = QStringLiteral("Could not open audio file: %1").arg(ffErrorString(ret));
            close();
            return false;
        }

        ret = avformat_find_stream_info(fmtCtx_, nullptr);
        if (ret < 0) {
            if (errorOut) *errorOut = QStringLiteral("Could not inspect audio streams: %1").arg(ffErrorString(ret));
            close();
            return false;
        }

        const AVCodec *codec = nullptr;
        streamIndex_ = av_find_best_stream(fmtCtx_, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
        if (streamIndex_ < 0 || !codec) {
            if (errorOut) *errorOut = QStringLiteral("No decodable audio stream found in file.");
            close();
            return false;
        }

        AVStream *stream = fmtCtx_->streams[streamIndex_];
        codecCtx_ = avcodec_alloc_context3(codec);
        if (!codecCtx_) {
            if (errorOut) *errorOut = QStringLiteral("Could not allocate audio codec context.");
            close();
            return false;
        }

        ret = avcodec_parameters_to_context(codecCtx_, stream->codecpar);
        if (ret < 0) {
            if (errorOut) *errorOut = QStringLiteral("Could not copy codec parameters: %1").arg(ffErrorString(ret));
            close();
            return false;
        }

        ret = avcodec_open2(codecCtx_, codec, nullptr);
        if (ret < 0) {
            if (errorOut) *errorOut = QStringLiteral("Could not open audio codec: %1").arg(ffErrorString(ret));
            close();
            return false;
        }

        if (codecCtx_->sample_rate <= 0) {
            if (errorOut) *errorOut = QStringLiteral("Invalid audio sample rate.");
            close();
            return false;
        }

        swrCtx_ = createStereoFloatResampler(codecCtx_, targetSampleRate, errorOut);
        if (!swrCtx_) {
            close();
            return false;
        }

        packet_ = av_packet_alloc();
        frame_ = av_frame_alloc();
        if (!packet_ || !frame_) {
            if (errorOut) *errorOut = QStringLiteral("Could not allocate FFmpeg packet/frame.");
            close();
            return false;
        }

        filePath_ = filePath;
        targetSampleRate_ = targetSampleRate;
        sourceSampleRate_ = codecCtx_->sample_rate;
        if constexpr (kUseNewChannelLayout) {
#if defined(LIBAVUTIL_VERSION_INT) && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
            sourceChannels_ = codecCtx_->ch_layout.nb_channels;
#endif
        } else {
#if !(defined(LIBAVUTIL_VERSION_INT) && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100))
            sourceChannels_ = codecCtx_->channels;
#endif
        }
        timeBaseSec_ = av_q2d(stream->time_base);

        double durSec = 0.0;
        if (stream->duration != AV_NOPTS_VALUE && stream->duration > 0) {
            durSec = static_cast<double>(stream->duration) * timeBaseSec_;
        } else if (fmtCtx_->duration != AV_NOPTS_VALUE && fmtCtx_->duration > 0) {
            durSec = static_cast<double>(fmtCtx_->duration) / static_cast<double>(AV_TIME_BASE);
        }
        durationFrames_ = durSec > 0.0 ? static_cast<qint64>(std::llround(durSec * targetSampleRate_)) : 0;
        positionFrames_ = 0;
        discardFrames_ = 0;
        eof_ = false;
        decoderFlushed_ = false;

        // Pre-allocate staging buffers generously to avoid steady-state reallocations.
        fifo_.assign(static_cast<size_t>(targetSampleRate_) * kOutputChannels, 0.0f);
        fifoReadPos_ = 0;
        fifoWritePos_ = 0;
        resampleScratch_.assign(8192 * kOutputChannels, 0.0f);

        return true;
    }

    void AudioDecoder::close() {
        if (packet_) {
            av_packet_free(&packet_);
            packet_ = nullptr;
        }
        if (frame_) {
            av_frame_free(&frame_);
            frame_ = nullptr;
        }
        if (swrCtx_) {
            swr_free(&swrCtx_);
            swrCtx_ = nullptr;
        }
        if (codecCtx_) {
            avcodec_free_context(&codecCtx_);
            codecCtx_ = nullptr;
        }
        if (fmtCtx_) {
            avformat_close_input(&fmtCtx_);
            fmtCtx_ = nullptr;
        }
        filePath_.clear();
        streamIndex_ = -1;
        sourceSampleRate_ = 0;
        sourceChannels_ = 0;
        timeBaseSec_ = 0.0;
        durationFrames_ = 0;
        positionFrames_ = 0;
        discardFrames_ = 0;
        eof_ = false;
        decoderFlushed_ = false;
        fifoReadPos_ = 0;
        fifoWritePos_ = 0;
    }

    qint64 AudioDecoder::durationMs() const {
        if (targetSampleRate_ <= 0 || durationFrames_ <= 0) return 0;
        return (durationFrames_ * 1000) / targetSampleRate_;
    }

    void AudioDecoder::resetFifo() {
        fifoReadPos_ = 0;
        fifoWritePos_ = 0;
    }

    bool AudioDecoder::seekFrame(qint64 targetFrame) {
        if (!isOpen()) return false;
        if (targetFrame < 0) targetFrame = 0;
        if (durationFrames_ > 0 && targetFrame > durationFrames_) targetFrame = durationFrames_;

        const double targetSec = static_cast<double>(targetFrame) / static_cast<double>(targetSampleRate_);
        // Seek slightly earlier than target to improve accuracy on lossy codecs (MP3/OGG/AAC).
        const double seekSec = std::max(0.0, targetSec - 0.15);
        const int64_t seekTs = (timeBaseSec_ > 0.0)
            ? static_cast<int64_t>(seekSec / timeBaseSec_)
            : static_cast<int64_t>(seekSec * AV_TIME_BASE);
        const int streamArg = (timeBaseSec_ > 0.0) ? streamIndex_ : -1;

        av_seek_frame(fmtCtx_, streamArg, seekTs, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(codecCtx_);
        if (swrCtx_) {
            // Drain resampler state by resetting it cleanly.
            swr_close(swrCtx_);
            swr_init(swrCtx_);
        }
        resetFifo();
        eof_ = false;
        decoderFlushed_ = false;
        positionFrames_ = targetFrame;
        discardFrames_ = 0;

        // Read until we reach the exact target timestamp so frame-accurate trimming works cleanly.
        if (targetFrame > 0 && timeBaseSec_ > 0.0) {
            constexpr int kMaxSkipIters = 128;
            for (int iter = 0; iter < kMaxSkipIters; ++iter) {
                const int readRet = av_read_frame(fmtCtx_, packet_);
                if (readRet < 0) {
                    eof_ = true;
                    break;
                }
                if (packet_->stream_index != streamIndex_) {
                    av_packet_unref(packet_);
                    continue;
                }

                const int64_t pktPts = (packet_->pts != AV_NOPTS_VALUE) ? packet_->pts : packet_->dts;
                const int sendRet = avcodec_send_packet(codecCtx_, packet_);
                av_packet_unref(packet_);
                if (sendRet < 0 && sendRet != AVERROR(EAGAIN)) {
                    continue;
                }

                bool reached = false;
                while (avcodec_receive_frame(codecCtx_, frame_) == 0) {
                    int64_t framePts = frame_->best_effort_timestamp;
                    if (framePts == AV_NOPTS_VALUE) framePts = pktPts;
                    const double frameStartSec = (framePts != AV_NOPTS_VALUE)
                        ? static_cast<double>(framePts) * timeBaseSec_
                        : targetSec;
                    const qint64 frameStartOut = static_cast<qint64>(std::llround(frameStartSec * targetSampleRate_));

                    const int maxOut = swr_get_out_samples(swrCtx_, frame_->nb_samples);
                    if (maxOut <= 0) {
                        av_frame_unref(frame_);
                        continue;
                    }
                    const size_t needed = static_cast<size_t>(maxOut) * kOutputChannels;
                    if (resampleScratch_.size() < needed) resampleScratch_.resize(needed);

                    uint8_t *outPtrs[1] = {reinterpret_cast<uint8_t *>(resampleScratch_.data())};
                    const int converted = swr_convert(
                        swrCtx_,
                        outPtrs,
                        maxOut,
                        const_cast<const uint8_t **>(frame_->extended_data),
                        frame_->nb_samples);
                    av_frame_unref(frame_);

                    if (converted <= 0) continue;

                    const qint64 frameEndOut = frameStartOut + converted;
                    if (frameEndOut <= targetFrame) {
                        continue;
                    }

                    const qint64 skip = std::max<qint64>(0, targetFrame - frameStartOut);
                    const qint64 keep = converted - skip;
                    if (keep > 0) {
                        const size_t copySamples = static_cast<size_t>(keep) * kOutputChannels;
                        if (fifo_.size() < copySamples) fifo_.resize(copySamples);
                        std::memcpy(fifo_.data(),
                                    resampleScratch_.data() + static_cast<size_t>(skip) * kOutputChannels,
                                    copySamples * sizeof(float));
                        fifoReadPos_ = 0;
                        fifoWritePos_ = copySamples;
                    }
                    reached = true;
                    break;
                }
                if (reached) break;
            }
        }

        return true;
    }

    bool AudioDecoder::seekMs(qint64 targetMs) {
        if (targetSampleRate_ <= 0) return false;
        const qint64 clampedMs = std::max<qint64>(0, targetMs);
        const qint64 frame = (clampedMs * targetSampleRate_) / 1000;
        return seekFrame(frame);
    }

    bool AudioDecoder::decodeNextChunk() {
        if (!isOpen() || eof_) return false;

        // Compact FIFO only when empty.
        if (fifoReadPos_ >= fifoWritePos_) {
            fifoReadPos_ = 0;
            fifoWritePos_ = 0;
        }

        while (!eof_) {
            // Try receiving already-buffered decoded frames first.
            const int recvRet = avcodec_receive_frame(codecCtx_, frame_);
            if (recvRet == 0) {
                const int maxOut = swr_get_out_samples(swrCtx_, frame_->nb_samples);
                if (maxOut > 0) {
                    const size_t needed = static_cast<size_t>(maxOut) * kOutputChannels;
                    if (resampleScratch_.size() < needed) resampleScratch_.resize(needed);

                    uint8_t *outPtrs[1] = {reinterpret_cast<uint8_t *>(resampleScratch_.data())};
                    const int converted = swr_convert(
                        swrCtx_,
                        outPtrs,
                        maxOut,
                        const_cast<const uint8_t **>(frame_->extended_data),
                        frame_->nb_samples);
                    av_frame_unref(frame_);

                    if (converted > 0) {
                        const size_t newSamples = static_cast<size_t>(converted) * kOutputChannels;
                        const size_t avail = fifoWritePos_ - fifoReadPos_;
                        if (fifoWritePos_ + newSamples > fifo_.size()) {
                            if (avail > 0 && fifoReadPos_ > 0) {
                                std::memmove(fifo_.data(), fifo_.data() + fifoReadPos_, avail * sizeof(float));
                            }
                            fifoReadPos_ = 0;
                            fifoWritePos_ = avail;
                            if (fifoWritePos_ + newSamples > fifo_.size()) {
                                fifo_.resize(std::max(fifo_.size() * 2, fifoWritePos_ + newSamples));
                            }
                        }
                        std::memcpy(fifo_.data() + fifoWritePos_, resampleScratch_.data(), newSamples * sizeof(float));
                        fifoWritePos_ += newSamples;
                        return true;
                    }
                } else {
                    av_frame_unref(frame_);
                }
                continue;
            }

            if (recvRet == AVERROR_EOF) {
                // Flush any trailing resampler samples once.
                const int delayed = swr_get_out_samples(swrCtx_, 0);
                if (delayed > 0) {
                    const size_t needed = static_cast<size_t>(delayed) * kOutputChannels;
                    if (resampleScratch_.size() < needed) resampleScratch_.resize(needed);
                    uint8_t *outPtrs[1] = {reinterpret_cast<uint8_t *>(resampleScratch_.data())};
                    const int converted = swr_convert(swrCtx_, outPtrs, delayed, nullptr, 0);
                    if (converted > 0) {
                        const size_t newSamples = static_cast<size_t>(converted) * kOutputChannels;
                        const size_t avail = fifoWritePos_ - fifoReadPos_;
                        if (avail > 0 && fifoReadPos_ > 0) {
                            std::memmove(fifo_.data(), fifo_.data() + fifoReadPos_, avail * sizeof(float));
                        }
                        fifoReadPos_ = 0;
                        fifoWritePos_ = avail;
                        if (fifoWritePos_ + newSamples > fifo_.size()) {
                            fifo_.resize(fifoWritePos_ + newSamples);
                        }
                        std::memcpy(fifo_.data() + fifoWritePos_, resampleScratch_.data(), newSamples * sizeof(float));
                        fifoWritePos_ += newSamples;
                        eof_ = true;
                        return true;
                    }
                }
                eof_ = true;
                return false;
            }

            if (recvRet != AVERROR(EAGAIN)) {
                eof_ = true;
                return false;
            }

            // Need more packets.
            if (decoderFlushed_) {
                eof_ = true;
                return false;
            }

            const int readRet = av_read_frame(fmtCtx_, packet_);
            if (readRet < 0) {
                // Signal end of stream to codec so buffered frames drain.
                avcodec_send_packet(codecCtx_, nullptr);
                decoderFlushed_ = true;
                continue;
            }

            if (packet_->stream_index != streamIndex_) {
                av_packet_unref(packet_);
                continue;
            }

            const int sendRet = avcodec_send_packet(codecCtx_, packet_);
            av_packet_unref(packet_);
            if (sendRet < 0 && sendRet != AVERROR(EAGAIN)) {
                // Skip corrupted packet gracefully instead of aborting playback.
                continue;
            }
        }

        return false;
    }

    size_t AudioDecoder::readFrames(float *outInterleavedStereo, size_t maxFrames) {
        if (!isOpen() || !outInterleavedStereo || maxFrames == 0) return 0;

        size_t writtenFrames = 0;
        while (writtenFrames < maxFrames) {
            const size_t availSamples = fifoWritePos_ - fifoReadPos_;
            const size_t availFrames = availSamples / kOutputChannels;
            if (availFrames > 0) {
                const size_t takeFrames = std::min(maxFrames - writtenFrames, availFrames);
                const size_t takeSamples = takeFrames * kOutputChannels;
                std::memcpy(outInterleavedStereo + writtenFrames * kOutputChannels,
                            fifo_.data() + fifoReadPos_,
                            takeSamples * sizeof(float));
                fifoReadPos_ += takeSamples;
                writtenFrames += takeFrames;
                positionFrames_ += static_cast<qint64>(takeFrames);
                continue;
            }
            if (!decodeNextChunk()) break;
        }
        return writtenFrames;
    }

    bool AudioDecoder::extractWaveformPeaks(const QString &filePath,
                                            int binCount,
                                            QVector<float> &outPeaks,
                                            qint64 *outDurationMs,
                                            QString *errorOut) {
        outPeaks.clear();
        if (binCount < 16) binCount = 180;

        AudioDecoder dec;
        // 8 kHz is very fast to decode and more than accurate enough for waveform envelopes.
        if (!dec.open(filePath, 8000, errorOut)) {
            return false;
        }
        const qint64 durMs = dec.durationMs();
        if (outDurationMs) *outDurationMs = durMs;

        const qint64 estFrames = dec.durationFrames();
        if (estFrames <= 0) {
            // Fallback: read entire file into peaks vector dynamically.
            std::vector<float> buf(4096 * kOutputChannels);
            std::vector<float> chunkPeaks;
            chunkPeaks.reserve(1024);
            size_t totalFrames = 0;
            while (true) {
                const size_t n = dec.readFrames(buf.data(), 4096);
                if (n == 0) break;
                float pk = 0.0f;
                for (size_t i = 0; i < n * kOutputChannels; ++i) {
                    pk = std::max(pk, std::abs(buf[i]));
                }
                chunkPeaks.push_back(pk);
                totalFrames += n;
            }
            if (outDurationMs && dec.targetSampleRate() > 0) {
                *outDurationMs = static_cast<qint64>((totalFrames * 1000) / dec.targetSampleRate());
            }
            if (chunkPeaks.empty()) return false;
            outPeaks.reserve(binCount);
            float maxVal = 0.01f;
            for (int b = 0; b < binCount; ++b) {
                const size_t idx = std::min(chunkPeaks.size() - 1,
                                            (static_cast<size_t>(b) * chunkPeaks.size()) / static_cast<size_t>(binCount));
                maxVal = std::max(maxVal, chunkPeaks[idx]);
                outPeaks.push_back(chunkPeaks[idx]);
            }
            for (float &v : outPeaks) v = std::clamp(v / maxVal, 0.05f, 1.0f);
            return true;
        }

        outPeaks.fill(0.0f, binCount);
        const double framesPerBin = std::max(1.0, static_cast<double>(estFrames) / static_cast<double>(binCount));
        std::vector<float> buf(4096 * kOutputChannels);
        qint64 frameCursor = 0;
        float maxVal = 0.01f;

        while (true) {
            const size_t n = dec.readFrames(buf.data(), 4096);
            if (n == 0) break;
            for (size_t f = 0; f < n; ++f) {
                const int b = std::clamp(static_cast<int>((frameCursor + static_cast<qint64>(f)) / framesPerBin),
                                         0, binCount - 1);
                const float l = std::abs(buf[f * 2]);
                const float r = std::abs(buf[f * 2 + 1]);
                const float pk = std::max(l, r);
                if (pk > outPeaks[b]) {
                    outPeaks[b] = pk;
                    if (pk > maxVal) maxVal = pk;
                }
            }
            frameCursor += static_cast<qint64>(n);
        }

        if (outDurationMs && durMs <= 0 && dec.targetSampleRate() > 0) {
            *outDurationMs = (frameCursor * 1000) / dec.targetSampleRate();
        }
        for (float &v : outPeaks) {
            v = std::clamp(v / maxVal, 0.05f, 1.0f);
        }
        return true;
    }

} // namespace stereoz
