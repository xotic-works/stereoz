#pragma once

#include "app_icon.hpp"
#include "metadata.hpp"
#include "types.hpp"

#include <QAudioOutput>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMediaPlayer>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QStandardPaths>
#include <QStyle>
#include <QUrl>
#include <QVBoxLayout>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <functional>

namespace stereoz {

    class WaveformCropWidget : public QWidget {
    public:
        explicit WaveformCropWidget(QWidget *parent = nullptr) : QWidget(parent) {
            setMinimumHeight(140);
            setMouseTracking(true);
            setCursor(Qt::PointingHandCursor);
        }

        void setPeaks(const QVector<float> &peaks) {
            peaks_ = peaks;
            update();
        }

        void setDurationMs(qint64 durMs) {
            durationMs_ = std::max<qint64>(1, durMs);
            if (endFrac_ <= startFrac_) {
                startFrac_ = 0.0f;
                endFrac_ = 1.0f;
            }
            update();
        }

        void setPlayheadMs(qint64 posMs) {
            playheadFrac_ = std::clamp(static_cast<float>(posMs) / static_cast<float>(durationMs_), 0.0f, 1.0f);
            update();
        }

        void setRangeMs(qint64 startMs, qint64 endMs) {
            startFrac_ = std::clamp(static_cast<float>(startMs) / static_cast<float>(durationMs_), 0.0f, 0.99f);
            endFrac_ = std::clamp(static_cast<float>(endMs) / static_cast<float>(durationMs_), startFrac_ + 0.01f, 1.0f);
            update();
        }

        qint64 startMs() const { return static_cast<qint64>(startFrac_ * durationMs_); }
        qint64 endMs() const { return static_cast<qint64>(endFrac_ * durationMs_); }

        std::function<void(qint64 startMs, qint64 endMs)> onRangeChanged;
        std::function<void(qint64 seekMs)> onSeekRequested;

    protected:
        void paintEvent(QPaintEvent *) override {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing, true);

            const int w = width();
            const int h = height();
            const int midY = h / 2;

            p.fillRect(rect(), QColor(0x1a, 0x17, 0x1d));

            const int xStart = static_cast<int>(startFrac_ * w);
            const int xEnd = static_cast<int>(endFrac_ * w);

            // Selected region tint
            p.fillRect(QRect(xStart, 0, std::max(1, xEnd - xStart), h), QColor(0x93, 0x5c, 0xd8, 42));

            // Waveform bars
            const int n = peaks_.size();
            if (n > 0) {
                const float step = static_cast<float>(w) / n;
                const float barW = std::max(1.5f, step * 0.65f);
                for (int i = 0; i < n; ++i) {
                    const float x = i * step;
                    const bool inside = (x >= xStart && x <= xEnd);
                    const float amp = std::clamp(peaks_[i], 0.04f, 1.0f);
                    const float bh = amp * (h * 0.80f);
                    p.setPen(Qt::NoPen);
                    p.setBrush(inside ? QColor(0xb8, 0x75, 0xdc) : QColor(0x52, 0x48, 0x5e));
                    p.drawRoundedRect(QRectF(x, midY - bh * 0.5f, barW, bh), 1.0, 1.0);
                }
            } else {
                p.setPen(QColor(0xa8, 0x99, 0xbc));
                p.drawText(rect(), Qt::AlignCenter, QStringLiteral("Loading full waveform..."));
            }

            // Dim excluded left & right regions
            p.fillRect(QRect(0, 0, xStart, h), QColor(0, 0, 0, 120));
            p.fillRect(QRect(xEnd, 0, w - xEnd, h), QColor(0, 0, 0, 120));

            // Crop handles (Left & Right bars)
            p.fillRect(QRect(xStart - 2, 0, 5, h), QColor(0xc0, 0x61, 0xcb));
            p.fillRect(QRect(xEnd - 2, 0, 5, h), QColor(0xc0, 0x61, 0xcb));

            // White playhead bar
            const int xPlay = static_cast<int>(playheadFrac_ * w);
            p.fillRect(QRect(xPlay - 1, 0, 3, h), Qt::white);
        }

        void mousePressEvent(QMouseEvent *e) override {
            const float w = std::max(1, width());
            const float frac = std::clamp(static_cast<float>(e->position().x()) / w, 0.0f, 1.0f);
            const float dStart = std::abs(frac - startFrac_);
            const float dEnd = std::abs(frac - endFrac_);
            const float handleTol = 12.0f / w;

            if (dStart <= handleTol && dStart <= dEnd) {
                dragMode_ = DragStart;
            } else if (dEnd <= handleTol) {
                dragMode_ = DragEnd;
            } else {
                dragMode_ = DragPlayhead;
                playheadFrac_ = frac;
                if (onSeekRequested) onSeekRequested(static_cast<qint64>(frac * durationMs_));
            }
            update();
        }

        void mouseMoveEvent(QMouseEvent *e) override {
            const float w = std::max(1, width());
            const float frac = std::clamp(static_cast<float>(e->position().x()) / w, 0.0f, 1.0f);

            if (dragMode_ == DragStart) {
                startFrac_ = std::min(frac, endFrac_ - 0.01f);
                if (onRangeChanged) onRangeChanged(startMs(), endMs());
                update();
            } else if (dragMode_ == DragEnd) {
                endFrac_ = std::max(frac, startFrac_ + 0.01f);
                if (onRangeChanged) onRangeChanged(startMs(), endMs());
                update();
            } else if (dragMode_ == DragPlayhead) {
                playheadFrac_ = frac;
                if (onSeekRequested) onSeekRequested(static_cast<qint64>(frac * durationMs_));
                update();
            }
        }

        void mouseReleaseEvent(QMouseEvent *) override {
            dragMode_ = DragNone;
        }

    private:
        enum DragMode { DragNone, DragStart, DragEnd, DragPlayhead };
        DragMode dragMode_ = DragNone;
        QVector<float> peaks_;
        qint64 durationMs_ = 1;
        float startFrac_ = 0.0f;
        float endFrac_ = 1.0f;
        float playheadFrac_ = 0.0f;
    };

    class MusicCutterDialog : public QDialog {
    public:
        MusicCutterDialog(const TrackInfo &track,
                          const TrackMediaDetails &details,
                          std::function<void(const QString &path, bool overwritten)> onSaved = nullptr)
        : QDialog(nullptr, Qt::Window),
        track_(track),
        filePath_(track.filePath),
        onSaved_(std::move(onSaved)) {
            setAttribute(Qt::WA_DeleteOnClose, true);
            setWindowTitle(QStringLiteral("Music Cutter — %1").arg(track.displayTitle()));
            setWindowIcon(makeAppIcon());
            setMinimumSize(740, 480);

            player_ = new QMediaPlayer(this);
            audioOutput_ = new QAudioOutput(this);
            audioOutput_->setVolume(0.85f);
            player_->setAudioOutput(audioOutput_);
            player_->setSource(QUrl::fromLocalFile(filePath_));

            auto *root = new QVBoxLayout(this);
            root->setContentsMargins(14, 14, 14, 14);
            root->setSpacing(10);

            // Header: Cover + Title + Artist + Album
            auto *hdrRow = new QHBoxLayout();
            hdrRow->setSpacing(12);
            auto *artLbl = new QLabel(this);
            artLbl->setFixedSize(76, 76);
            artLbl->setAlignment(Qt::AlignCenter);
            if (!details.coverArt.isNull()) {
                artLbl->setPixmap(QPixmap::fromImage(
                    details.coverArt.scaled(76, 76, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)));
            } else {
                artLbl->setText(QStringLiteral("♫"));
                artLbl->setStyleSheet(QStringLiteral("background:#28232d; border-radius:8px; font-size:28px;"));
            }
            hdrRow->addWidget(artLbl);

            auto *metaCol = new QVBoxLayout();
            auto *tLbl = new QLabel(QStringLiteral("<b>%1</b>").arg(track_.displayTitle().toHtmlEscaped()), this);
            QFont tf = tLbl->font();
            tf.setPointSize(tf.pointSize() + 3);
            tLbl->setFont(tf);
            auto *aLbl = new QLabel(track_.displayArtist(), this);
            auto *alLbl = new QLabel(track_.displayAlbum(), this);
            alLbl->setEnabled(false);
            metaCol->addWidget(tLbl);
            metaCol->addWidget(aLbl);
            metaCol->addWidget(alLbl);
            metaCol->addStretch();
            hdrRow->addLayout(metaCol, 1);
            root->addLayout(hdrRow);

            // Waveform Crop Visualizer
            wave_ = new WaveformCropWidget(this);
            root->addWidget(wave_, 1);

            rangeLbl_ = new QLabel(QStringLiteral("Crop Range: 00:00.00  →  00:00.00  (Duration: 00:00.00)"), this);
            rangeLbl_->setAlignment(Qt::AlignCenter);
            root->addWidget(rangeLbl_);

            // Player slider & transport controls
            auto *seekRow = new QHBoxLayout();
            curLbl_ = new QLabel(QStringLiteral("00:00.00"), this);
            totLbl_ = new QLabel(QStringLiteral("00:00.00"), this);
            seekSlider_ = new QSlider(Qt::Horizontal, this);
            seekSlider_->setRange(0, 0);
            seekRow->addWidget(curLbl_);
            seekRow->addWidget(seekSlider_, 1);
            seekRow->addWidget(totLbl_);
            root->addLayout(seekRow);

            auto *ctrlRow = new QHBoxLayout();
            backBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-seek-backward")), QStringLiteral("-5s"), this);
            playBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start"),
                                                        style()->standardIcon(QStyle::SP_MediaPlay)),
                                       QStringLiteral("Play / Pause"), this);
            stopBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-stop"),
                                                        style()->standardIcon(QStyle::SP_MediaStop)),
                                       QStringLiteral("Stop"), this);
            fwdBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-seek-forward")), QStringLiteral("+5s"), this);

            ctrlRow->addStretch();
            ctrlRow->addWidget(backBtn_);
            ctrlRow->addWidget(playBtn_);
            ctrlRow->addWidget(stopBtn_);
            ctrlRow->addWidget(fwdBtn_);
            ctrlRow->addStretch();
            root->addLayout(ctrlRow);

            // Bottom save buttons
            auto *saveRow = new QHBoxLayout();
            saveCopyBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save-as")),
                                           QStringLiteral("Save as Copy..."), this);
            overwriteBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("dialog-warning")),
                                            QStringLiteral("Overwrite Original"), this);
            auto *closeBtn = new QPushButton(QStringLiteral("Close"), this);

            saveRow->addWidget(saveCopyBtn_);
            saveRow->addWidget(overwriteBtn_);
            saveRow->addStretch();
            saveRow->addWidget(closeBtn);
            root->addLayout(saveRow);

            // Callbacks
            wave_->onRangeChanged = [this](qint64 s, qint64 e) {
                updateRangeLabel(s, e);
            };
            wave_->onSeekRequested = [this](qint64 ms) {
                player_->setPosition(ms);
            };

            connect(player_, &QMediaPlayer::durationChanged, this, [this](qint64 durMs) {
                seekSlider_->setRange(0, static_cast<int>(durMs));
                totLbl_->setText(fmtTime(durMs));
                wave_->setDurationMs(durMs);
                wave_->setRangeMs(0, durMs);
                updateRangeLabel(0, durMs);
            });
            connect(player_, &QMediaPlayer::positionChanged, this, [this](qint64 posMs) {
                if (!seeking_) seekSlider_->setValue(static_cast<int>(posMs));
                curLbl_->setText(fmtTime(posMs));
                wave_->setPlayheadMs(posMs);
            });
            connect(player_, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState st) {
                const bool playing = (st == QMediaPlayer::PlayingState);
                playBtn_->setText(playing ? QStringLiteral("Pause") : QStringLiteral("Play"));
                playBtn_->setIcon(QIcon::fromTheme(playing ? QStringLiteral("media-playback-pause")
                : QStringLiteral("media-playback-start"),
                                                   style()->standardIcon(playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay)));
            });

            connect(seekSlider_, &QSlider::sliderPressed, this, [this]() { seeking_ = true; });
            connect(seekSlider_, &QSlider::sliderReleased, this, [this]() {
                seeking_ = false;
                player_->setPosition(seekSlider_->value());
            });

            connect(playBtn_, &QPushButton::clicked, this, [this]() {
                if (player_->playbackState() == QMediaPlayer::PlayingState) player_->pause();
                else player_->play();
            });
                connect(stopBtn_, &QPushButton::clicked, this, [this]() { player_->stop(); });
                connect(backBtn_, &QPushButton::clicked, this, [this]() {
                    player_->setPosition(std::max<qint64>(0, player_->position() - 5000));
                });
                connect(fwdBtn_, &QPushButton::clicked, this, [this]() {
                    player_->setPosition(std::min<qint64>(player_->duration(), player_->position() + 5000));
                });

                connect(saveCopyBtn_, &QPushButton::clicked, this, [this]() { saveAsCopy(); });
                connect(overwriteBtn_, &QPushButton::clicked, this, [this]() { overwriteOriginal(); });
                connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);

                loadWaveformAsync();
                adjustSize();
        }

        ~MusicCutterDialog() override {
            if (player_) player_->stop();
            if (waveProc_) {
                waveProc_->kill();
                waveProc_->waitForFinished(500);
            }
        }

    private:
        static QString fmtTime(qint64 ms) {
            if (ms < 0) ms = 0;
            const qint64 mins = ms / 60000;
            const qint64 secs = (ms % 60000) / 1000;
            const qint64 cs = (ms % 1000) / 10;
            return QStringLiteral("%1:%2.%3")
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'))
            .arg(cs, 2, 10, QLatin1Char('0'));
        }

        void updateRangeLabel(qint64 s, qint64 e) {
            rangeLbl_->setText(
                QStringLiteral("Crop Range: <b>%1</b>  →  <b>%2</b>  (Duration: <b>%3</b>)")
                .arg(fmtTime(s), fmtTime(e), fmtTime(std::max<qint64>(0, e - s))));
        }

        void loadWaveformAsync() {
            const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
            if (ffmpeg.isEmpty()) {
                // Fallback decorative waveform so UI stays usable without ffmpeg
                QVector<float> fallback(160, 0.25f);
                for (int i = 0; i < fallback.size(); ++i) {
                    fallback[i] = 0.22f + 0.55f * std::abs(std::sin(i * 0.14f) * std::cos(i * 0.05f));
                }
                wave_->setPeaks(fallback);
                return;
            }

            waveProc_ = new QProcess(this);
            const auto pcmBuf = std::make_shared<QByteArray>();
            connect(waveProc_, &QProcess::readyReadStandardOutput, this, [this, pcmBuf]() {
                pcmBuf->append(waveProc_->readAllStandardOutput());
            });
            connect(waveProc_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                    this, [this, pcmBuf](int, QProcess::ExitStatus) {
                        const int totalSamples = pcmBuf->size() / 2;
                        const auto *samples = reinterpret_cast<const qint16 *>(pcmBuf->constData());
                        constexpr int kBins = 180;
                        QVector<float> peaks;
                        if (totalSamples > kBins) {
                            peaks.reserve(kBins);
                            const int perBin = totalSamples / kBins;
                            float maxVal = 0.01f;
                            for (int b = 0; b < kBins; ++b) {
                                int start = b * perBin;
                                int end = std::min(totalSamples, start + perBin);
                                int peak = 0;
                                for (int i = start; i < end; ++i) {
                                    peak = std::max(peak, std::abs(static_cast<int>(samples[i])));
                                }
                                const float norm = peak / 32768.0f;
                                maxVal = std::max(maxVal, norm);
                                peaks.push_back(norm);
                            }
                            for (float &v : peaks) v = std::clamp(v / maxVal, 0.05f, 1.0f);
                        }
                        wave_->setPeaks(peaks);
                        waveProc_->deleteLater();
                        waveProc_ = nullptr;
                    });

            waveProc_->start(ffmpeg, {
                QStringLiteral("-v"), QStringLiteral("quiet"),
                             QStringLiteral("-i"), filePath_,
                             QStringLiteral("-ac"), QStringLiteral("1"),
                             QStringLiteral("-ar"), QStringLiteral("1000"),
                             QStringLiteral("-f"), QStringLiteral("s16le"),
                             QStringLiteral("-")
            });
        }

        bool runFfmpegCut(const QString &outPath) {
            const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
            if (ffmpeg.isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("Music Cutter"),
                                     QStringLiteral("ffmpeg tidak ditemukan di $PATH. Install ffmpeg untuk memotong audio."));
                return false;
            }
            const qint64 sMs = wave_->startMs();
            const qint64 eMs = wave_->endMs();
            const double startSec = sMs / 1000.0;
            const double durSec = std::max(0.1, (eMs - sMs) / 1000.0);

            QProcess proc;
            proc.start(ffmpeg, {
                QStringLiteral("-y"),
                       QStringLiteral("-ss"), QString::number(startSec, 'f', 3),
                       QStringLiteral("-i"), filePath_,
                       QStringLiteral("-t"), QString::number(durSec, 'f', 3),
                       QStringLiteral("-map_metadata"), QStringLiteral("0"),
                       QStringLiteral("-c"), QStringLiteral("copy"),
                       outPath
            });
            proc.waitForFinished(-1);
            return (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0);
        }

        void saveAsCopy() {
            const QFileInfo fi(filePath_);
            const QString suggested = QDir(fi.absolutePath()).filePath(
                fi.completeBaseName() + QStringLiteral("_cut.") + fi.suffix());
            const QString dest = QFileDialog::getSaveFileName(
                this, QStringLiteral("Save Cut Audio as Copy"), suggested,
                                                              QStringLiteral("Audio (*.%1);;All Files (*)").arg(fi.suffix()));
            if (dest.isEmpty()) return;

            player_->stop();
            if (runFfmpegCut(dest)) {
                QMessageBox::information(this, QStringLiteral("Music Cutter"),
                                         QStringLiteral("Berhasil disimpan ke:\n%1").arg(dest));
                if (onSaved_) onSaved_(dest, false);
            } else {
                QMessageBox::warning(this, QStringLiteral("Music Cutter"),
                                     QStringLiteral("Gagal memotong lagu dengan ffmpeg."));
            }
        }

        void overwriteOriginal() {
            const auto ans = QMessageBox::warning(
                this, QStringLiteral("Overwrite Original File"),
                                                  QStringLiteral("PERINGATAN: File asli akan ditimpa secara permanen dengan potongan ini!\n\n%1\n\nLanjutkan?")
                                                  .arg(filePath_),
                                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
            if (ans != QMessageBox::Yes) return;

            const QFileInfo fi(filePath_);
            const QString tmpOut = QDir(fi.absolutePath()).filePath(
                fi.completeBaseName() + QStringLiteral(".stereoz_tmp_cut.") + fi.suffix());
            player_->stop();
            if (runFfmpegCut(tmpOut)) {
                QFile::remove(filePath_);
                if (QFile::rename(tmpOut, filePath_)) {
                    QMessageBox::information(this, QStringLiteral("Music Cutter"),
                                             QStringLiteral("File asli berhasil ditimpa!"));
                    if (onSaved_) onSaved_(filePath_, true);
                    close();
                } else {
                    QMessageBox::warning(this, QStringLiteral("Music Cutter"),
                                         QStringLiteral("Gagal mengganti file asli. File hasil tersimpan di:\n%1").arg(tmpOut));
                }
            } else {
                QFile::remove(tmpOut);
                QMessageBox::warning(this, QStringLiteral("Music Cutter"),
                                     QStringLiteral("Gagal memotong lagu dengan ffmpeg."));
            }
        }

        TrackInfo track_;
        QString filePath_;
        std::function<void(const QString &, bool)> onSaved_;
        bool seeking_ = false;
        QProcess *waveProc_ = nullptr;

        WaveformCropWidget *wave_ = nullptr;
        QLabel *rangeLbl_ = nullptr;
        QLabel *curLbl_ = nullptr;
        QLabel *totLbl_ = nullptr;
        QSlider *seekSlider_ = nullptr;
        QPushButton *backBtn_ = nullptr;
        QPushButton *playBtn_ = nullptr;
        QPushButton *stopBtn_ = nullptr;
        QPushButton *fwdBtn_ = nullptr;
        QPushButton *saveCopyBtn_ = nullptr;
        QPushButton *overwriteBtn_ = nullptr;

        QMediaPlayer *player_ = nullptr;
        QAudioOutput *audioOutput_ = nullptr;
    };

} // namespace stereoz
