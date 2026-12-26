#pragma once

#include <QString>
#include <QVector>
#include <QtGlobal>
#include <cstddef>
#include <vector>

struct AVFormatContext;
struct AVCodecContext;
struct SwrContext;
struct AVPacket;
struct AVFrame;

namespace stereoz {

    /**
     * RAII FFmpeg audio decoder that decodes any supported audio file into
     * interleaved stereo float32 PCM at a chosen target sample rate.
     *
     * Thread-safety: each instance should be used from a single thread at a time.
     * Multiple independent instances can decode concurrently on different threads.
     */
    class AudioDecoder {
    public:
        static constexpr int kOutputChannels = 2;

        AudioDecoder() = default;
        ~AudioDecoder();

        AudioDecoder(const AudioDecoder &) = delete;
        AudioDecoder &operator=(const AudioDecoder &) = delete;
        AudioDecoder(AudioDecoder &&) = delete;
        AudioDecoder &operator=(AudioDecoder &&) = delete;

        bool open(const QString &filePath, int targetSampleRate = 48000, QString *errorOut = nullptr);
        void close();

        bool isOpen() const { return fmtCtx_ != nullptr && codecCtx_ != nullptr; }
        QString filePath() const { return filePath_; }
        int targetSampleRate() const { return targetSampleRate_; }
        int sourceSampleRate() const { return sourceSampleRate_; }
        int sourceChannels() const { return sourceChannels_; }
        qint64 durationFrames() const { return durationFrames_; }
        qint64 durationMs() const;
        qint64 positionFrames() const { return positionFrames_; }
        bool atEof() const { return eof_; }

        bool seekFrame(qint64 targetFrame);
        bool seekMs(qint64 targetMs);

        /**
         * Reads up to maxFrames interleaved stereo float32 frames into outBuffer
         * (outBuffer must hold at least maxFrames * 2 floats).
         * Returns number of frames actually written (0 indicates EOF or error).
         */
        size_t readFrames(float *outInterleavedStereo, size_t maxFrames);

        /**
         * Fast offline peak extraction for waveform rendering.
         * Safe to run on a worker thread via QtConcurrent::run.
         */
        static bool extractWaveformPeaks(const QString &filePath,
                                         int binCount,
                                         QVector<float> &outPeaks,
                                         qint64 *outDurationMs = nullptr,
                                         QString *errorOut = nullptr);

    private:
        bool decodeNextChunk();
        void resetFifo();

        QString filePath_;
        int targetSampleRate_ = 48000;
        int sourceSampleRate_ = 0;
        int sourceChannels_ = 0;
        int streamIndex_ = -1;
        double timeBaseSec_ = 0.0;
        qint64 durationFrames_ = 0;
        qint64 positionFrames_ = 0;
        qint64 discardFrames_ = 0;
        bool eof_ = false;
        bool decoderFlushed_ = false;

        AVFormatContext *fmtCtx_ = nullptr;
        AVCodecContext *codecCtx_ = nullptr;
        SwrContext *swrCtx_ = nullptr;
        AVPacket *packet_ = nullptr;
        AVFrame *frame_ = nullptr;

        // Pre-allocated internal stereo float32 staging buffer.
        std::vector<float> fifo_;
        size_t fifoReadPos_ = 0;
        size_t fifoWritePos_ = 0;
        std::vector<float> resampleScratch_;
    };

} // namespace stereoz
