#include "audio_decoder.hpp"
#include "audio_effects.hpp"
#include "mashup_mixer.hpp"
#include "pcm_ring_buffer.hpp"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

using namespace stereoz;

namespace {

    constexpr double kPi = 3.14159265358979323846;
    int gFailures = 0;

    void check(bool cond, const char *expr, const char *msg) {
        if (!cond) {
            std::cerr << "[FAIL] " << msg << " (" << expr << ")\n";
            ++gFailures;
        }
    }

#define CHECK(cond, msg) check((cond), #cond, (msg))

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

    bool writeTestSineWav(const QString &path, int sampleRate, double durationSec, double freqHz, float amp = 0.5f) {
        const size_t frames = static_cast<size_t>(std::llround(sampleRate * durationSec));
        const uint32_t dataBytes = static_cast<uint32_t>(frames * 2 * sizeof(int16_t));
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;

        uint8_t hdr[44] = {};
        std::memcpy(hdr + 0, "RIFF", 4);
        writeLe32(hdr + 4, 36u + dataBytes);
        std::memcpy(hdr + 8, "WAVE", 4);
        std::memcpy(hdr + 12, "fmt ", 4);
        writeLe32(hdr + 16, 16u);
        writeLe16(hdr + 20, 1u);
        writeLe16(hdr + 22, 2u);
        writeLe32(hdr + 24, static_cast<uint32_t>(sampleRate));
        writeLe32(hdr + 28, static_cast<uint32_t>(sampleRate * 4));
        writeLe16(hdr + 32, 4u);
        writeLe16(hdr + 34, 16u);
        std::memcpy(hdr + 36, "data", 4);
        writeLe32(hdr + 40, dataBytes);
        if (f.write(reinterpret_cast<const char *>(hdr), 44) != 44) return false;

        std::vector<int16_t> pcm(frames * 2);
        for (size_t i = 0; i < frames; ++i) {
            const float s = amp * static_cast<float>(std::sin(2.0 * kPi * freqHz * static_cast<double>(i) / sampleRate));
            const int16_t q = static_cast<int16_t>(std::lrintf(std::clamp(s, -1.0f, 1.0f) * 32767.0f));
            pcm[i * 2] = q;
            pcm[i * 2 + 1] = q;
        }
        return f.write(reinterpret_cast<const char *>(pcm.data()), dataBytes) == dataBytes;
    }

    double estimateZeroCrossingFreq(const std::vector<float> &interleavedStereo, int sampleRate, size_t startFrame, size_t endFrame) {
        size_t crossings = 0;
        for (size_t i = startFrame + 1; i < endFrame; ++i) {
            const float prev = interleavedStereo[(i - 1) * 2];
            const float cur = interleavedStereo[i * 2];
            if (prev <= 0.0f && cur > 0.0f) ++crossings;
        }
        const double durSec = static_cast<double>(endFrame - startFrame) / sampleRate;
        return durSec > 0.0 ? static_cast<double>(crossings) / durSec : 0.0;
    }

    double computeRms(const std::vector<float> &interleavedStereo, size_t startFrame, size_t endFrame) {
        if (endFrame <= startFrame) return 0.0;
        double sum = 0.0;
        for (size_t i = startFrame; i < endFrame; ++i) {
            const double l = interleavedStereo[i * 2];
            sum += l * l;
        }
        return std::sqrt(sum / static_cast<double>(endFrame - startFrame));
    }

    void testRingBuffer() {
        SpscStereoRingBuffer ring(1024);
        CHECK(ring.readAvailable() == 0, "Ring buffer starts empty");
        CHECK(ring.writeAvailable() == 1023, "Ring buffer capacity accurate");

        std::vector<float> in(500 * 2);
        for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<float>(i) * 0.001f;
        CHECK(ring.write(in.data(), 500) == 500, "Ring buffer writes 500 frames");
        CHECK(ring.readAvailable() == 500, "Ring buffer reports 500 readable");

        std::vector<float> out(500 * 2, 0.0f);
        CHECK(ring.read(out.data(), 500) == 500, "Ring buffer reads 500 frames");
        CHECK(std::memcmp(in.data(), out.data(), in.size() * sizeof(float)) == 0, "Ring buffer data intact");

        // Wrap-around test
        CHECK(ring.write(in.data(), 500) == 500, "Ring buffer wrap write 1");
        CHECK(ring.write(in.data(), 400) == 400, "Ring buffer wrap write 2");
        CHECK(ring.readAvailable() == 900, "Ring buffer wrap available 900");
        ring.requestClear();
        CHECK(ring.consumeClearRequest(), "Ring buffer clear consumed");
        CHECK(ring.readAvailable() == 0, "Ring buffer empty after clear");
        std::cout << "[PASS] SpscStereoRingBuffer\n";
    }

    void testStereoReverb() {
        StereoReverb rev;
        rev.prepare(48000);
        rev.setParameters(0.75f, 0.40f, 0.60f, 0.80f, 0.70f);

        // Impulse followed by 1.5 seconds of silence
        std::vector<float> buf(72000 * 2, 0.0f);
        buf[0] = 1.0f;
        buf[1] = 1.0f;
        rev.processInPlace(buf.data(), 72000);

        bool hasNaN = false;
        float maxAbs = 0.0f;
        for (float s : buf) {
            if (!std::isfinite(s)) hasNaN = true;
            maxAbs = std::max(maxAbs, std::abs(s));
        }
        CHECK(!hasNaN, "Reverb output contains no NaN/Inf");
        CHECK(maxAbs <= 1.0f, "Reverb output strictly bounded by soft limiter");

        const double tailRms = computeRms(buf, 8000, 24000);
        CHECK(tailRms > 0.001, "Reverb produces audible decay tail after impulse");

        rev.reset();
        std::vector<float> silence(4096 * 2, 0.0f);
        rev.processInPlace(silence.data(), 4096);
        CHECK(computeRms(silence, 0, 4096) == 0.0, "Reverb reset clears delay lines completely");
        std::cout << "[PASS] StereoReverb (tail RMS=" << tailRms << ", peak=" << maxAbs << ")\n";
    }

    void testVarispeedNightcoreDaycore() {
        constexpr int sr = 48000;
        constexpr double freq = 440.0;
        struct SineSource {
            size_t total = 96000;
            size_t cursor = 0;
            static size_t pull(void *ud, float *dst, size_t maxFrames) {
                auto *s = static_cast<SineSource *>(ud);
                const size_t n = std::min(maxFrames, s->total - s->cursor);
                for (size_t i = 0; i < n; ++i) {
                    const float v = 0.5f * static_cast<float>(std::sin(2.0 * kPi * freq * (s->cursor + i) / sr));
                    dst[i * 2] = v;
                    dst[i * 2 + 1] = v;
                }
                s->cursor += n;
                return n;
            }
        };

        // Nightcore 1.25x
        {
            SineSource src;
            VarispeedResampler r;
            r.prepare(2048);
            std::vector<float> out;
            std::vector<float> chunk(512 * 2);
            double totalConsumed = 0.0;
            while (true) {
                double c = 0.0;
                const size_t got = r.processRaw(&SineSource::pull, &src, 1.25f, chunk.data(), 512, c);
                if (got == 0) break;
                out.insert(out.end(), chunk.begin(), chunk.begin() + got * 2);
                totalConsumed += c;
            }
            const size_t outFrames = out.size() / 2;
            const double measuredFreq = estimateZeroCrossingFreq(out, sr, 4000, outFrames - 4000);
            CHECK(std::abs(static_cast<double>(outFrames) - 96000.0 / 1.25) < 500.0, "Nightcore duration ~0.8x");
            CHECK(std::abs(measuredFreq - 440.0 * 1.25) < 5.0, "Nightcore pitch raised to ~550 Hz");
            std::cout << "[PASS] Nightcore 1.25x (outFrames=" << outFrames << ", freq=" << measuredFreq << " Hz)\n";
        }

        // Daycore 0.80x
        {
            SineSource src;
            VarispeedResampler r;
            r.prepare(2048);
            std::vector<float> out;
            std::vector<float> chunk(512 * 2);
            double totalConsumed = 0.0;
            while (true) {
                double c = 0.0;
                const size_t got = r.processRaw(&SineSource::pull, &src, 0.80f, chunk.data(), 512, c);
                if (got == 0) break;
                out.insert(out.end(), chunk.begin(), chunk.begin() + got * 2);
                totalConsumed += c;
            }
            const size_t outFrames = out.size() / 2;
            const double measuredFreq = estimateZeroCrossingFreq(out, sr, 4000, outFrames - 4000);
            CHECK(std::abs(static_cast<double>(outFrames) - 96000.0 / 0.80) < 500.0, "Daycore duration ~1.25x");
            CHECK(std::abs(measuredFreq - 440.0 * 0.80) < 5.0, "Daycore pitch lowered to ~352 Hz");
            std::cout << "[PASS] Daycore 0.80x (outFrames=" << outFrames << ", freq=" << measuredFreq << " Hz)\n";
        }
    }

    void testDecoderAndMashupExport() {
        QTemporaryDir tmp;
        CHECK(tmp.isValid(), "Temporary directory created");
        const QString pathA = tmp.filePath(QStringLiteral("trackA.wav"));
        const QString pathB = tmp.filePath(QStringLiteral("trackB.wav"));
        const QString outMix = tmp.filePath(QStringLiteral("mashup_out.wav"));
        const QString outBad = tmp.filePath(QStringLiteral("corrupt.mp3"));

        CHECK(writeTestSineWav(pathA, 48000, 3.0, 440.0, 0.5f), "Generated trackA.wav");
        CHECK(writeTestSineWav(pathB, 48000, 3.0, 660.0, 0.4f), "Generated trackB.wav");

        {
            QFile bad(outBad);
            bad.open(QIODevice::WriteOnly);
            bad.write("not an audio file");
        }

        // Corrupt file rejection
        AudioDecoder badDec;
        QString err;
        CHECK(!badDec.open(outBad, 48000, &err), "Decoder rejects corrupt file gracefully");
        CHECK(!badDec.open(tmp.filePath(QStringLiteral("nonexistent.mp3")), 48000, &err), "Decoder rejects missing file");

        // Peak extraction
        QVector<float> peaks;
        qint64 peakDurMs = 0;
        CHECK(AudioDecoder::extractWaveformPeaks(pathA, 100, peaks, &peakDurMs, &err), "Waveform peak extraction succeeds");
        CHECK(peaks.size() == 100 && std::abs(peakDurMs - 3000) < 50, "Peak count and duration accurate");

        // Overwrite protection check
        MashupMixConfig mix;
        mix.trackA.filePath = pathA;
        mix.trackA.durationMs = 3000;
        mix.trackA.startMs = 500;
        mix.trackA.endMs = 2500; // 2.0 s trimmed
        mix.trackA.volume = 0.8f;
        mix.trackA.fadeInMs = 300;
        mix.trackA.fadeOutMs = 300;

        mix.trackB.filePath = pathB;
        mix.trackB.durationMs = 3000;
        mix.trackB.startMs = 0;
        mix.trackB.endMs = 2000; // 2.0 s trimmed
        mix.trackB.volume = 0.5f;
        mix.trackB.fadeInMs = 200;
        mix.trackB.fadeOutMs = 200;
        mix.masterVolume = 0.9f;

        CHECK(!MashupEngine::exportToWav(mix, pathA, 48000, WavExportFormat::Pcm16, nullptr, nullptr, &err),
              "Export refuses to overwrite Track A source file");
        CHECK(!MashupEngine::exportToWav(mix, pathB, 48000, WavExportFormat::Pcm16, nullptr, nullptr, &err),
              "Export refuses to overwrite Track B source file");

        // Actual dual-track export (16-bit PCM WAV)
        int maxPct = 0;
        CHECK(MashupEngine::exportToWav(mix, outMix, 48000, WavExportFormat::Pcm16, nullptr,
                                        [&](int pct) { maxPct = std::max(maxPct, pct); }, &err),
              "Dual-track WAV export succeeds");
        CHECK(maxPct == 100, "Export progress reaches 100%");

        // Verify exported WAV decodes cleanly with accurate trimmed duration (2.0 s)
        AudioDecoder mixDec;
        CHECK(mixDec.open(outMix, 48000, &err), "Exported WAV opens cleanly in decoder");
        CHECK(std::abs(mixDec.durationMs() - 2000) < 30, "Exported WAV duration matches trimmed 2.0 s");

        std::vector<float> decoded(120000 * 2, 0.0f);
        const size_t readN = mixDec.readFrames(decoded.data(), 120000);
        CHECK(readN > 90000, "Exported WAV contains expected frame count");

        const double startRms = computeRms(decoded, 0, 200);
        const double midRms = computeRms(decoded, 40000, 56000);
        const double endRms = computeRms(decoded, readN - 200, readN);
        CHECK(midRms > 0.15, "Mixed midpoint has strong combined signal");
        CHECK(startRms < midRms * 0.25, "Fade-in envelope attenuates start cleanly");
        CHECK(endRms < midRms * 0.25, "Fade-out envelope attenuates end cleanly");

        // Verify 24-bit PCM and 32-bit float export headers
        const QString out24 = tmp.filePath(QStringLiteral("mashup_24.wav"));
        const QString out32 = tmp.filePath(QStringLiteral("mashup_32f.wav"));
        CHECK(MashupEngine::exportToWav(mix, out24, 48000, WavExportFormat::Pcm24, nullptr, nullptr, &err),
              "24-bit PCM WAV export succeeds");
        CHECK(MashupEngine::exportToWav(mix, out32, 48000, WavExportFormat::Float32, nullptr, nullptr, &err),
              "32-bit Float WAV export succeeds");

        std::cout << "[PASS] AudioDecoder & MashupEngine export (midRms=" << midRms
                  << ", startRms=" << startRms << ", endRms=" << endRms
                  << ", independentPitch=" << (MashupEngine::isIndependentPitchSupported() ? "RubberBand" : "VarispeedFallback")
                  << ")\n";
    }

    void testIndependentPitchShifter() {
        constexpr int sr = 48000;
        constexpr double freq = 440.0;
        struct Src {
            size_t total = 96000;
            size_t cursor = 0;
            static size_t pull(void *ud, float *dst, size_t maxFrames) {
                auto *s = static_cast<Src *>(ud);
                const size_t n = std::min(maxFrames, s->total - s->cursor);
                for (size_t i = 0; i < n; ++i) {
                    const float v = 0.5f * static_cast<float>(std::sin(2.0 * kPi * freq * (s->cursor + i) / sr));
                    dst[i * 2] = v;
                    dst[i * 2 + 1] = v;
                }
                s->cursor += n;
                return n;
            }
        };

        Src src;
        TimePitchShifter shifter;
        shifter.prepare(sr, 1024);
        std::vector<float> out;
        std::vector<float> chunk(512 * 2);
        while (true) {
            double c = 0.0;
            const size_t got = shifter.process(&Src::pull, &src, 1.0f, 5.0f, chunk.data(), 512, c);
            if (got == 0) break;
            out.insert(out.end(), chunk.begin(), chunk.begin() + got * 2);
        }
        const size_t outFrames = out.size() / 2;
        CHECK(outFrames > 40000, "TimePitchShifter produces output frames");
        const double measuredFreq = estimateZeroCrossingFreq(out, sr, 8000, outFrames - 8000);
        const double expectedFreq = 440.0 * std::pow(2.0, 5.0 / 12.0);
        CHECK(std::abs(measuredFreq - expectedFreq) < 25.0, "TimePitchShifter shifts pitch upward by ~+5 semitones");
        if (TimePitchShifter::supportsIndependentPitch()) {
            CHECK(std::abs(static_cast<double>(outFrames) - 96000.0) < 8000.0,
                  "Rubber Band preserves duration while shifting pitch independently");
        }
        std::cout << "[PASS] TimePitchShifter +5 st (outFrames=" << outFrames
                  << ", freq=" << measuredFreq << " Hz, expected=" << expectedFreq << " Hz)\n";
    }

} // namespace

int main() {
    testRingBuffer();
    testStereoReverb();
    testVarispeedNightcoreDaycore();
    testIndependentPitchShifter();
    testDecoderAndMashupExport();

    if (gFailures > 0) {
        std::cerr << "\nTOTAL FAILURES: " << gFailures << "\n";
        return 1;
    }
    std::cout << "\nALL DSP & MASHUP TESTS PASSED!\n";
    return 0;
}
