#include "mashup_dialog.hpp"
#include "app_icon.hpp"
#include "audio_decoder.hpp"
#include "metadata.hpp"

#include <QButtonGroup>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QStandardPaths>
#include <QStyle>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace stereoz {
    namespace {

        QString formatTimeCs(qint64 ms) {
            if (ms < 0) ms = 0;
            const qint64 mins = ms / 60000;
            const qint64 secs = (ms % 60000) / 1000;
            const qint64 cs = (ms % 1000) / 10;
            return QStringLiteral("%1:%2.%3")
                .arg(mins, 2, 10, QLatin1Char('0'))
                .arg(secs, 2, 10, QLatin1Char('0'))
                .arg(cs, 2, 10, QLatin1Char('0'));
        }

        class LibraryPickerDialog : public QDialog {
        public:
            explicit LibraryPickerDialog(const QVector<TrackInfo> &tracks,
                                         const QString &slotName,
                                         QWidget *parent = nullptr)
                : QDialog(parent), allTracks_(tracks) {
                setWindowTitle(QStringLiteral("Select %1 from Library").arg(slotName));
                setWindowIcon(makeAppIcon());
                resize(580, 440);

                auto *root = new QVBoxLayout(this);
                filterEdit_ = new QLineEdit(this);
                filterEdit_->setPlaceholderText(QStringLiteral("Filter title, artist, or album..."));
                filterEdit_->setClearButtonEnabled(true);
                root->addWidget(filterEdit_);

                list_ = new QListWidget(this);
                list_->setAlternatingRowColors(true);
                root->addWidget(list_, 1);

                auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
                root->addWidget(bb);

                connect(filterEdit_, &QLineEdit::textChanged, this, [this](const QString &q) { populate(q); });
                connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) { accept(); });
                connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
                connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);

                populate(QString());
            }

            bool hasSelection() const {
                return list_->currentItem() != nullptr;
            }

            TrackInfo selectedTrack() const {
                auto *item = list_->currentItem();
                if (!item) return {};
                const int idx = item->data(Qt::UserRole).toInt();
                if (idx >= 0 && idx < allTracks_.size()) return allTracks_[idx];
                return {};
            }

        private:
            void populate(const QString &query) {
                list_->clear();
                const QString q = query.trimmed().toLower();
                for (int i = 0; i < allTracks_.size(); ++i) {
                    const auto &t = allTracks_[i];
                    if (t.hasError) continue;
                    if (!q.isEmpty()) {
                        const bool hit = t.title.toLower().contains(q)
                            || t.artist.toLower().contains(q)
                            || t.album.toLower().contains(q)
                            || QFileInfo(t.filePath).fileName().toLower().contains(q);
                        if (!hit) continue;
                    }
                    auto *item = new QListWidgetItem(
                        QStringLiteral("%1 — %2  (%3)")
                            .arg(t.displayTitle(), t.displayArtist(), formatDurationSec(t.durationSec)),
                        list_);
                    item->setData(Qt::UserRole, i);
                }
                if (list_->count() > 0) list_->setCurrentRow(0);
            }

            QVector<TrackInfo> allTracks_;
            QLineEdit *filterEdit_ = nullptr;
            QListWidget *list_ = nullptr;
        };

    } // namespace

    // -------------------------------------------------------------------------
    // MashupWaveformWidget
    // -------------------------------------------------------------------------
    MashupWaveformWidget::MashupWaveformWidget(const QColor &accentColor, QWidget *parent)
        : QWidget(parent),
          accent_(accentColor),
          emptyText_(QStringLiteral("No track loaded — choose from Library or Browse File")) {
        setMinimumHeight(88);
        setMaximumHeight(124);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }

    void MashupWaveformWidget::setPeaks(const QVector<float> &peaks, bool loading) {
        peaks_ = peaks;
        loading_ = loading;
        update();
    }

    void MashupWaveformWidget::setDurationMs(qint64 durMs) {
        durationMs_ = std::max<qint64>(0, durMs);
        update();
    }

    void MashupWaveformWidget::setTrimRangeMs(qint64 startMs, qint64 endMs) {
        if (durationMs_ <= 0) {
            startFrac_ = 0.0f;
            endFrac_ = 1.0f;
        } else {
            startFrac_ = std::clamp(static_cast<float>(startMs) / static_cast<float>(durationMs_), 0.0f, 0.99f);
            endFrac_ = std::clamp(static_cast<float>(endMs) / static_cast<float>(durationMs_), startFrac_ + 0.005f, 1.0f);
        }
        update();
    }

    void MashupWaveformWidget::setFadeMs(int fadeInMs, int fadeOutMs) {
        if (durationMs_ <= 0) {
            fadeInFrac_ = fadeOutFrac_ = 0.0f;
        } else {
            const float trimSpanMs = std::max(1.0f, (endFrac_ - startFrac_) * static_cast<float>(durationMs_));
            fadeInFrac_ = std::clamp(static_cast<float>(fadeInMs) / trimSpanMs, 0.0f, 0.9f);
            fadeOutFrac_ = std::clamp(static_cast<float>(fadeOutMs) / trimSpanMs, 0.0f, 0.9f);
        }
        update();
    }

    void MashupWaveformWidget::setPlayheadMs(qint64 posMs) {
        if (durationMs_ <= 0) playheadFrac_ = 0.0f;
        else playheadFrac_ = std::clamp(static_cast<float>(posMs) / static_cast<float>(durationMs_), 0.0f, 1.0f);
        update();
    }

    void MashupWaveformWidget::setEmptyText(const QString &text) {
        emptyText_ = text;
        update();
    }

    void MashupWaveformWidget::paintEvent(QPaintEvent *) {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const int w = width();
        const int h = height();
        const int midY = h / 2;

        // Background matches StereOZ SpectrumCanvas & MusicCutter
        p.fillRect(rect(), QColor(0x1a, 0x17, 0x1d));

        if (durationMs_ <= 0) {
            p.setPen(QColor(0xa8, 0x99, 0xbc));
            p.drawText(rect(), Qt::AlignCenter, emptyText_);
            p.setPen(QColor(0x3a, 0x32, 0x45));
            p.drawRect(rect().adjusted(0, 0, -1, -1));
            return;
        }

        const int xStart = static_cast<int>(startFrac_ * w);
        const int xEnd = static_cast<int>(endFrac_ * w);
        const int selW = std::max(1, xEnd - xStart);

        QColor tint = accent_;
        tint.setAlpha(44);
        p.fillRect(QRect(xStart, 0, selW, h), tint);

        // Waveform bars
        if (!peaks_.isEmpty()) {
            const int n = peaks_.size();
            const float step = static_cast<float>(w) / static_cast<float>(n);
            const float barW = std::max(1.5f, step * 0.68f);
            for (int i = 0; i < n; ++i) {
                const float x = i * step;
                const bool inside = (x >= xStart && x <= xEnd);
                const float amp = std::clamp(peaks_[i], 0.05f, 1.0f);
                const float bh = amp * (h * 0.78f);
                p.setPen(Qt::NoPen);
                p.setBrush(inside ? accent_.lighter(118) : QColor(0x4d, 0x45, 0x57));
                p.drawRoundedRect(QRectF(x, midY - bh * 0.5f, barW, bh), 1.0, 1.0);
            }
        } else {
            p.setPen(QColor(0xa8, 0x99, 0xbc));
            p.drawText(rect(), Qt::AlignCenter, loading_ ? QStringLiteral("Analyzing waveform...") : emptyText_);
        }

        // Dim excluded left/right trim areas
        p.fillRect(QRect(0, 0, xStart, h), QColor(0, 0, 0, 130));
        p.fillRect(QRect(xEnd, 0, w - xEnd, h), QColor(0, 0, 0, 130));

        // Visual Fade-In & Fade-Out ramps
        if (fadeInFrac_ > 0.002f) {
            const int fx = xStart + static_cast<int>(fadeInFrac_ * selW);
            QPainterPath path;
            path.moveTo(xStart, 0);
            path.lineTo(fx, 0);
            path.lineTo(xStart, h);
            path.closeSubpath();
            p.fillPath(path, QColor(0, 0, 0, 95));
            p.setPen(QPen(accent_.lighter(150), 1.5, Qt::DashLine));
            p.drawLine(xStart, h, fx, 2);
        }
        if (fadeOutFrac_ > 0.002f) {
            const int fx = xEnd - static_cast<int>(fadeOutFrac_ * selW);
            QPainterPath path;
            path.moveTo(fx, 0);
            path.lineTo(xEnd, 0);
            path.lineTo(xEnd, h);
            path.closeSubpath();
            p.fillPath(path, QColor(0, 0, 0, 95));
            p.setPen(QPen(accent_.lighter(150), 1.5, Qt::DashLine));
            p.drawLine(fx, 2, xEnd, h);
        }

        // Trim handles
        p.fillRect(QRect(xStart - 2, 0, 5, h), accent_);
        p.fillRect(QRect(xEnd - 2, 0, 5, h), accent_);

        // Live playhead
        const int xPlay = static_cast<int>(playheadFrac_ * w);
        p.fillRect(QRect(xPlay - 1, 0, 2, h), Qt::white);

        // Subtle border
        p.setPen(QColor(0x3a, 0x32, 0x45));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }

    void MashupWaveformWidget::mousePressEvent(QMouseEvent *e) {
        if (durationMs_ <= 0) return;
        const float w = std::max(1, width());
        const float frac = std::clamp(static_cast<float>(e->position().x()) / w, 0.0f, 1.0f);
        const float tol = 12.0f / w;
        const float dStart = std::abs(frac - startFrac_);
        const float dEnd = std::abs(frac - endFrac_);

        if (dStart <= tol && dStart <= dEnd) {
            dragMode_ = DragStart;
        } else if (dEnd <= tol) {
            dragMode_ = DragEnd;
        } else {
            dragMode_ = DragPlayhead;
            playheadFrac_ = frac;
            if (onSeekRequested) onSeekRequested(static_cast<qint64>(frac * durationMs_));
        }
        update();
    }

    void MashupWaveformWidget::mouseMoveEvent(QMouseEvent *e) {
        if (durationMs_ <= 0) return;
        const float w = std::max(1, width());
        const float frac = std::clamp(static_cast<float>(e->position().x()) / w, 0.0f, 1.0f);

        if (dragMode_ == DragStart) {
            startFrac_ = std::min(frac, endFrac_ - 0.005f);
            if (onRangeChanged) {
                onRangeChanged(static_cast<qint64>(startFrac_ * durationMs_),
                               static_cast<qint64>(endFrac_ * durationMs_));
            }
            update();
        } else if (dragMode_ == DragEnd) {
            endFrac_ = std::max(frac, startFrac_ + 0.005f);
            if (onRangeChanged) {
                onRangeChanged(static_cast<qint64>(startFrac_ * durationMs_),
                               static_cast<qint64>(endFrac_ * durationMs_));
            }
            update();
        } else if (dragMode_ == DragPlayhead) {
            playheadFrac_ = frac;
            if (onSeekRequested) onSeekRequested(static_cast<qint64>(frac * durationMs_));
            update();
        }
    }

    void MashupWaveformWidget::mouseReleaseEvent(QMouseEvent *) {
        dragMode_ = DragNone;
    }

    // -------------------------------------------------------------------------
    // MashupDialog
    // -------------------------------------------------------------------------
    MashupDialog::MashupDialog(LibraryProvider libraryProvider,
                               std::function<void()> onPlaybackStarting,
                               QWidget *parent)
        : QDialog(parent, Qt::Window),
          libraryProvider_(std::move(libraryProvider)),
          onPlaybackStarting_(std::move(onPlaybackStarting)) {
        setWindowTitle(QStringLiteral("Mashup Songs — Dual-Track Audio Mixer"));
        setWindowIcon(makeAppIcon());
        resize(960, 720);
        setMinimumSize(820, 620);

        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(12, 12, 12, 10);
        root->setSpacing(10);

        // Header strip
        auto *hdr = new QFrame(this);
        hdr->setStyleSheet(QStringLiteral(
            "QFrame { background:#1a171d; border:1px solid #3a3245; border-radius:8px; }"));
        auto *hdrLay = new QHBoxLayout(hdr);
        hdrLay->setContentsMargins(14, 8, 14, 8);
        auto *titleLbl = new QLabel(QStringLiteral("<b>Mashup Songs</b> — Mix up to 2 synchronized tracks"), hdr);
        titleLbl->setStyleSheet(QStringLiteral("border:none; background:transparent; color:#d8c2ff;"));
        pitchBackendNote_ = new QLabel(hdr);
        pitchBackendNote_->setStyleSheet(QStringLiteral("border:none; background:transparent; color:#a899bc;"));
        pitchBackendNote_->setText(MashupEngine::isIndependentPitchSupported()
            ? QStringLiteral("Pitch engine: Rubber Band (independent time/pitch)")
            : QStringLiteral("Pitch engine: Varispeed fallback (install librubberband for independent pitch)"));
        hdrLay->addWidget(titleLbl);
        hdrLay->addStretch();
        hdrLay->addWidget(pitchBackendNote_);
        root->addWidget(hdr);

        // Scrollable Track A & Track B editors
        auto *scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto *tracksContainer = new QWidget(scroll);
        auto *tracksLay = new QVBoxLayout(tracksContainer);
        tracksLay->setContentsMargins(0, 0, 0, 0);
        tracksLay->setSpacing(10);

        tracksLay->addWidget(buildTrackPanel(0, QStringLiteral("Track A"), QColor(0x93, 0x5c, 0xd8)));
        tracksLay->addWidget(buildTrackPanel(1, QStringLiteral("Track B"), QColor(0x4e, 0xa8, 0xde)));
        tracksLay->addStretch();
        scroll->setWidget(tracksContainer);
        root->addWidget(scroll, 1);

        // Master Transport & Export Panel
        auto *masterBox = new QGroupBox(QStringLiteral("Master Transport && WAV Export"), this);
        auto *mLay = new QVBoxLayout(masterBox);
        mLay->setSpacing(8);

        auto *seekRow = new QHBoxLayout();
        timelinePosLabel_ = new QLabel(QStringLiteral("00:00.00"), masterBox);
        timelineDurLabel_ = new QLabel(QStringLiteral("00:00.00"), masterBox);
        timelineSlider_ = new QSlider(Qt::Horizontal, masterBox);
        timelineSlider_->setRange(0, 0);
        seekRow->addWidget(timelinePosLabel_);
        seekRow->addWidget(timelineSlider_, 1);
        seekRow->addWidget(timelineDurLabel_);
        mLay->addLayout(seekRow);

        auto *ctrlRow = new QHBoxLayout();
        playPauseBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start"),
                                                         style()->standardIcon(QStyle::SP_MediaPlay)),
                                        QStringLiteral("Play Mashup"), masterBox);
        stopBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-stop"),
                                                    style()->standardIcon(QStyle::SP_MediaStop)),
                                   QStringLiteral("Stop"), masterBox);

        modeBothBtn_ = new QPushButton(QStringLiteral("Preview Both"), masterBox);
        modeABtn_ = new QPushButton(QStringLiteral("Preview A"), masterBox);
        modeBBtn_ = new QPushButton(QStringLiteral("Preview B"), masterBox);
        for (QPushButton *b : {modeBothBtn_, modeABtn_, modeBBtn_}) b->setCheckable(true);
        modeBothBtn_->setChecked(true);
        auto *modeGrp = new QButtonGroup(this);
        modeGrp->setExclusive(true);
        modeGrp->addButton(modeBothBtn_, static_cast<int>(MashupMonitorMode::Both));
        modeGrp->addButton(modeABtn_, static_cast<int>(MashupMonitorMode::SoloA));
        modeGrp->addButton(modeBBtn_, static_cast<int>(MashupMonitorMode::SoloB));

        masterVolSlider_ = new QSlider(Qt::Horizontal, masterBox);
        masterVolSlider_->setRange(0, 150);
        masterVolSlider_->setValue(85);
        masterVolSlider_->setFixedWidth(130);
        masterVolLabel_ = new QLabel(QStringLiteral("85%"), masterBox);
        masterVolLabel_->setMinimumWidth(38);

        ctrlRow->addWidget(playPauseBtn_);
        ctrlRow->addWidget(stopBtn_);
        ctrlRow->addSpacing(10);
        ctrlRow->addWidget(modeBothBtn_);
        ctrlRow->addWidget(modeABtn_);
        ctrlRow->addWidget(modeBBtn_);
        ctrlRow->addStretch();
        ctrlRow->addWidget(new QLabel(QStringLiteral("Master:"), masterBox));
        ctrlRow->addWidget(masterVolSlider_);
        ctrlRow->addWidget(masterVolLabel_);
        mLay->addLayout(ctrlRow);

        auto *expRow = new QHBoxLayout();
        exportFormatCombo_ = new QComboBox(masterBox);
        exportFormatCombo_->addItem(QStringLiteral("WAV 16-bit PCM (Standard Lossless)"), static_cast<int>(WavExportFormat::Pcm16));
        exportFormatCombo_->addItem(QStringLiteral("WAV 24-bit PCM (High Resolution)"), static_cast<int>(WavExportFormat::Pcm24));
        exportFormatCombo_->addItem(QStringLiteral("WAV 32-bit Float (Studio Master)"), static_cast<int>(WavExportFormat::Float32));
        exportBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save-as")),
                                     QStringLiteral("Export WAV..."), masterBox);
        cancelExportBtn_ = new QPushButton(QStringLiteral("Cancel"), masterBox);
        cancelExportBtn_->setVisible(false);
        exportProgress_ = new QProgressBar(masterBox);
        exportProgress_->setRange(0, 100);
        exportProgress_->setValue(0);
        exportProgress_->setVisible(false);
        exportProgress_->setFixedWidth(180);

        statusLabel_ = new QLabel(QStringLiteral("Ready. Original music files are never modified."), masterBox);
        statusLabel_->setEnabled(false);

        expRow->addWidget(exportFormatCombo_);
        expRow->addWidget(exportBtn_);
        expRow->addWidget(cancelExportBtn_);
        expRow->addWidget(exportProgress_);
        expRow->addSpacing(10);
        expRow->addWidget(statusLabel_, 1);
        mLay->addLayout(expRow);

        root->addWidget(masterBox);

        // Master signals
        connect(timelineSlider_, &QSlider::sliderPressed, this, [this]() { userSeeking_ = true; });
        connect(timelineSlider_, &QSlider::sliderReleased, this, [this]() {
            userSeeking_ = false;
            engine_.seekTimelineMs(timelineSlider_->value());
        });

        connect(playPauseBtn_, &QPushButton::clicked, this, [this]() {
            if (engine_.isPlaying()) {
                engine_.pause();
            } else {
                if (onPlaybackStarting_) onPlaybackStarting_();
                pushConfigToEngine();
                engine_.play();
            }
        });
        connect(stopBtn_, &QPushButton::clicked, this, [this]() { engine_.stop(); });

        connect(modeGrp, &QButtonGroup::idClicked, this, [this](int id) {
            setMonitorMode(static_cast<MashupMonitorMode>(id));
        });

        connect(masterVolSlider_, &QSlider::valueChanged, this, [this](int v) {
            masterVolume_ = v / 100.0f;
            masterVolLabel_->setText(QStringLiteral("%1%").arg(v));
            pushConfigToEngine();
        });

        connect(exportBtn_, &QPushButton::clicked, this, &MashupDialog::startExport);
        connect(cancelExportBtn_, &QPushButton::clicked, this, &MashupDialog::cancelExport);

        // Engine signals
        connect(&engine_, &MashupEngine::positionUpdated, this, &MashupDialog::updateTimelineUi);
        connect(&engine_, &MashupEngine::durationChanged, this, [this](qint64 totalMs) {
            timelineSlider_->setRange(0, static_cast<int>(std::min<qint64>(totalMs, INT32_MAX)));
            timelineDurLabel_->setText(formatTimeCs(totalMs));
        });
        connect(&engine_, &MashupEngine::playbackStateChanged, this, [this](bool playing) {
            playPauseBtn_->setText(playing ? QStringLiteral("Pause") : QStringLiteral("Play Mashup"));
            playPauseBtn_->setIcon(QIcon::fromTheme(
                playing ? QStringLiteral("media-playback-pause") : QStringLiteral("media-playback-start"),
                style()->standardIcon(playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay)));
        });
        connect(&engine_, &MashupEngine::finished, this, [this]() {
            statusLabel_->setText(QStringLiteral("Preview finished."));
        });
        connect(&engine_, &MashupEngine::errorOccurred, this, [this](const QString &msg) {
            statusLabel_->setText(msg);
            QMessageBox::warning(this, QStringLiteral("Mashup Songs"), msg);
        });

        // Waveform peak watchers
        auto handlePeakDone = [this](const PeakResult &res) {
            if (res.slot < 0 || res.slot > 1) return;
            TrackUi &ui = slots_[res.slot];
            if (res.generation != ui.loadGen) return;
            if (res.ok) {
                if (res.durationMs > 0 && ui.cfg.durationMs <= 0) {
                    ui.cfg.durationMs = res.durationMs;
                    if (ui.cfg.endMs <= 0) ui.cfg.endMs = res.durationMs;
                    syncTrackUi(res.slot);
                    pushConfigToEngine();
                }
                ui.waveform->setPeaks(res.peaks, false);
            } else {
                ui.waveform->setPeaks({}, false);
                statusLabel_->setText(QStringLiteral("Waveform warning: %1").arg(res.error));
            }
        };
        connect(&peakWatcherA_, &QFutureWatcher<PeakResult>::finished, this, [this, handlePeakDone]() {
            handlePeakDone(peakWatcherA_.result());
        });
        connect(&peakWatcherB_, &QFutureWatcher<PeakResult>::finished, this, [this, handlePeakDone]() {
            handlePeakDone(peakWatcherB_.result());
        });

        connect(&exportWatcher_, &QFutureWatcher<bool>::finished, this, [this]() {
            const bool ok = exportWatcher_.result();
            exportBtn_->setEnabled(true);
            exportFormatCombo_->setEnabled(true);
            cancelExportBtn_->setVisible(false);
            exportProgress_->setVisible(false);
            if (ok) {
                statusLabel_->setText(QStringLiteral("Exported WAV: %1").arg(QFileInfo(exportTargetPath_).fileName()));
                QMessageBox::information(this, QStringLiteral("Mashup Export Complete"),
                                         QStringLiteral("Successfully exported mashup WAV to:\n%1").arg(exportTargetPath_));
            } else {
                statusLabel_->setText(QStringLiteral("Export failed: %1").arg(exportLastError_));
                QMessageBox::warning(this, QStringLiteral("Mashup Export Failed"), exportLastError_);
            }
        });

        setControlsEnabledForSlot(0, false);
        setControlsEnabledForSlot(1, false);
    }

    MashupDialog::~MashupDialog() {
        engine_.stop();
        if (exportCancel_) exportCancel_->store(true, std::memory_order_relaxed);
        peakWatcherA_.waitForFinished();
        peakWatcherB_.waitForFinished();
        exportWatcher_.waitForFinished();
    }

    QWidget *MashupDialog::buildTrackPanel(int slot, const QString &label, const QColor &accent) {
        TrackUi &ui = slots_[slot];
        auto *card = new QFrame(this);
        card->setFrameShape(QFrame::StyledPanel);
        card->setStyleSheet(QStringLiteral("QFrame#mashupCard%1 { border:1px solid %2; border-radius:8px; }")
                                .arg(slot)
                                .arg(accent.name()));
        card->setObjectName(QStringLiteral("mashupCard%1").arg(slot));

        auto *lay = new QVBoxLayout(card);
        lay->setContentsMargins(10, 8, 10, 10);
        lay->setSpacing(6);

        // Top row: badge + metadata + buttons
        auto *top = new QHBoxLayout();
        auto *badge = new QLabel(label.toUpper(), card);
        badge->setStyleSheet(QStringLiteral(
            "background:%1; color:white; font-weight:bold; padding:2px 8px; border-radius:4px;")
                                 .arg(accent.name()));
        ui.metaLabel = new QLabel(QStringLiteral("No track loaded"), card);
        ui.metaLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        ui.durLabel = new QLabel(QStringLiteral("—"), card);
        ui.durLabel->setEnabled(false);
        ui.posLabel = new QLabel(QStringLiteral("00:00.00"), card);

        ui.libBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("view-media-playlist")), QStringLiteral("Library..."), card);
        ui.fileBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-open")), QStringLiteral("File..."), card);
        ui.soloBtn = new QPushButton(QStringLiteral("Solo"), card);
        ui.soloBtn->setCheckable(true);
        ui.removeBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete")), QStringLiteral("Remove"), card);

        top->addWidget(badge);
        top->addWidget(ui.metaLabel, 1);
        top->addWidget(ui.durLabel);
        top->addWidget(ui.posLabel);
        top->addWidget(ui.libBtn);
        top->addWidget(ui.fileBtn);
        top->addWidget(ui.soloBtn);
        top->addWidget(ui.removeBtn);
        lay->addLayout(top);

        // Interactive waveform trimmer
        ui.waveform = new MashupWaveformWidget(accent, card);
        lay->addWidget(ui.waveform);

        // Editing controls grid
        auto *grid = new QGridLayout();
        grid->setHorizontalSpacing(10);
        grid->setVerticalSpacing(4);

        ui.startSpin = new QDoubleSpinBox(card);
        ui.startSpin->setSuffix(QStringLiteral(" s"));
        ui.startSpin->setDecimals(2);
        ui.startSpin->setSingleStep(0.5);
        ui.startSpin->setRange(0.0, 36000.0);

        ui.endSpin = new QDoubleSpinBox(card);
        ui.endSpin->setSuffix(QStringLiteral(" s"));
        ui.endSpin->setDecimals(2);
        ui.endSpin->setSingleStep(0.5);
        ui.endSpin->setRange(0.0, 36000.0);

        ui.fadeInSpin = new QDoubleSpinBox(card);
        ui.fadeInSpin->setSuffix(QStringLiteral(" s"));
        ui.fadeInSpin->setDecimals(1);
        ui.fadeInSpin->setSingleStep(0.5);
        ui.fadeInSpin->setRange(0.0, 30.0);

        ui.fadeOutSpin = new QDoubleSpinBox(card);
        ui.fadeOutSpin->setSuffix(QStringLiteral(" s"));
        ui.fadeOutSpin->setDecimals(1);
        ui.fadeOutSpin->setSingleStep(0.5);
        ui.fadeOutSpin->setRange(0.0, 30.0);

        ui.muteCheck = new QCheckBox(QStringLiteral("Mute"), card);

        ui.volSlider = new QSlider(Qt::Horizontal, card);
        ui.volSlider->setRange(0, 150);
        ui.volSlider->setValue(85);
        ui.volLabel = new QLabel(QStringLiteral("85%"), card);
        ui.volLabel->setMinimumWidth(38);

        ui.speedSlider = new QSlider(Qt::Horizontal, card);
        ui.speedSlider->setRange(50, 200);
        ui.speedSlider->setValue(100);
        ui.speedLabel = new QLabel(QStringLiteral("1.00×"), card);
        ui.speedLabel->setMinimumWidth(42);

        ui.pitchSlider = new QSlider(Qt::Horizontal, card);
        ui.pitchSlider->setRange(-120, 120); // tenths of a semitone
        ui.pitchSlider->setValue(0);
        ui.pitchSlider->setToolTip(MashupEngine::isIndependentPitchSupported()
            ? QStringLiteral("Independent pitch shift via Rubber Band (-12 to +12 semitones)")
            : QStringLiteral("Coupled varispeed pitch shift (install librubberband for independent pitch)"));
        ui.pitchLabel = new QLabel(QStringLiteral("0.0 st"), card);
        ui.pitchLabel->setMinimumWidth(48);

        // Row 0: Trim Start / End / Fade In / Fade Out / Mute
        auto *trimRow = new QHBoxLayout();
        trimRow->addWidget(new QLabel(QStringLiteral("Start:"), card));
        trimRow->addWidget(ui.startSpin);
        trimRow->addWidget(new QLabel(QStringLiteral("End:"), card));
        trimRow->addWidget(ui.endSpin);
        trimRow->addSpacing(8);
        trimRow->addWidget(new QLabel(QStringLiteral("Fade In:"), card));
        trimRow->addWidget(ui.fadeInSpin);
        trimRow->addWidget(new QLabel(QStringLiteral("Fade Out:"), card));
        trimRow->addWidget(ui.fadeOutSpin);
        trimRow->addStretch();
        trimRow->addWidget(ui.muteCheck);
        grid->addLayout(trimRow, 0, 0, 1, 9);

        // Row 1: Volume / Speed / Pitch
        grid->addWidget(new QLabel(QStringLiteral("Vol:"), card), 1, 0);
        grid->addWidget(ui.volSlider, 1, 1);
        grid->addWidget(ui.volLabel, 1, 2);
        grid->addWidget(new QLabel(QStringLiteral("Speed:"), card), 1, 3);
        grid->addWidget(ui.speedSlider, 1, 4);
        grid->addWidget(ui.speedLabel, 1, 5);
        grid->addWidget(new QLabel(QStringLiteral("Pitch:"), card), 1, 6);
        grid->addWidget(ui.pitchSlider, 1, 7);
        grid->addWidget(ui.pitchLabel, 1, 8);
        grid->setColumnStretch(1, 1);
        grid->setColumnStretch(4, 1);
        grid->setColumnStretch(7, 1);

        lay->addLayout(grid);

        // Wire callbacks
        connect(ui.libBtn, &QPushButton::clicked, this, [this, slot]() { pickFromLibrary(slot); });
        connect(ui.fileBtn, &QPushButton::clicked, this, [this, slot]() { pickFromFile(slot); });
        connect(ui.removeBtn, &QPushButton::clicked, this, [this, slot]() { removeTrack(slot); });
        connect(ui.soloBtn, &QPushButton::clicked, this, [this, slot]() {
            if (slots_[slot].soloBtn->isChecked()) {
                setMonitorMode(slot == 0 ? MashupMonitorMode::SoloA : MashupMonitorMode::SoloB);
            } else {
                setMonitorMode(MashupMonitorMode::Both);
            }
        });

        ui.waveform->onRangeChanged = [this, slot](qint64 sMs, qint64 eMs) {
            TrackUi &t = slots_[slot];
            t.cfg.startMs = sMs;
            t.cfg.endMs = eMs;
            updatingUi_ = true;
            t.startSpin->setValue(sMs / 1000.0);
            t.endSpin->setValue(eMs / 1000.0);
            t.waveform->setFadeMs(t.cfg.fadeInMs, t.cfg.fadeOutMs);
            t.durLabel->setText(QStringLiteral("Trim: %1 (Out: %2)")
                                    .arg(formatTimeCs(t.cfg.trimmedDurationMs()),
                                         formatTimeCs(t.cfg.outputDurationMs())));
            updatingUi_ = false;
            pushConfigToEngine();
        };

        ui.waveform->onSeekRequested = [this, slot](qint64 sourceMs) {
            const TrackUi &t = slots_[slot];
            const double relMs = std::max(0.0, static_cast<double>(sourceMs - t.cfg.startMs));
            const double timelineMs = relMs / std::clamp(static_cast<double>(t.cfg.speed), 0.5, 2.0);
            engine_.seekTimelineMs(static_cast<qint64>(std::llround(timelineMs)));
        };

        connect(ui.startSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, slot](double sec) {
            if (updatingUi_) return;
            TrackUi &t = slots_[slot];
            qint64 sMs = static_cast<qint64>(std::llround(sec * 1000.0));
            const qint64 maxEnd = t.cfg.effectiveEndMs();
            sMs = std::clamp<qint64>(sMs, 0, std::max<qint64>(0, maxEnd - 100));
            t.cfg.startMs = sMs;
            t.waveform->setTrimRangeMs(t.cfg.startMs, t.cfg.effectiveEndMs());
            t.waveform->setFadeMs(t.cfg.fadeInMs, t.cfg.fadeOutMs);
            t.durLabel->setText(QStringLiteral("Trim: %1 (Out: %2)")
                                    .arg(formatTimeCs(t.cfg.trimmedDurationMs()),
                                         formatTimeCs(t.cfg.outputDurationMs())));
            pushConfigToEngine();
        });

        connect(ui.endSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, slot](double sec) {
            if (updatingUi_) return;
            TrackUi &t = slots_[slot];
            qint64 eMs = static_cast<qint64>(std::llround(sec * 1000.0));
            const qint64 maxDur = t.cfg.durationMs > 0 ? t.cfg.durationMs : eMs;
            eMs = std::clamp<qint64>(eMs, t.cfg.startMs + 100, std::max(t.cfg.startMs + 100, maxDur));
            t.cfg.endMs = eMs;
            t.waveform->setTrimRangeMs(t.cfg.startMs, t.cfg.effectiveEndMs());
            t.waveform->setFadeMs(t.cfg.fadeInMs, t.cfg.fadeOutMs);
            t.durLabel->setText(QStringLiteral("Trim: %1 (Out: %2)")
                                    .arg(formatTimeCs(t.cfg.trimmedDurationMs()),
                                         formatTimeCs(t.cfg.outputDurationMs())));
            pushConfigToEngine();
        });

        connect(ui.fadeInSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, slot](double sec) {
            if (updatingUi_) return;
            slots_[slot].cfg.fadeInMs = static_cast<int>(std::llround(sec * 1000.0));
            slots_[slot].waveform->setFadeMs(slots_[slot].cfg.fadeInMs, slots_[slot].cfg.fadeOutMs);
            pushConfigToEngine();
        });

        connect(ui.fadeOutSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, slot](double sec) {
            if (updatingUi_) return;
            slots_[slot].cfg.fadeOutMs = static_cast<int>(std::llround(sec * 1000.0));
            slots_[slot].waveform->setFadeMs(slots_[slot].cfg.fadeInMs, slots_[slot].cfg.fadeOutMs);
            pushConfigToEngine();
        });

        connect(ui.muteCheck, &QCheckBox::toggled, this, [this, slot](bool muted) {
            if (updatingUi_) return;
            slots_[slot].cfg.muted = muted;
            pushConfigToEngine();
        });

        connect(ui.volSlider, &QSlider::valueChanged, this, [this, slot](int v) {
            if (updatingUi_) return;
            slots_[slot].cfg.volume = v / 100.0f;
            slots_[slot].volLabel->setText(QStringLiteral("%1%").arg(v));
            pushConfigToEngine();
        });

        connect(ui.speedSlider, &QSlider::valueChanged, this, [this, slot](int v) {
            if (updatingUi_) return;
            slots_[slot].cfg.speed = v / 100.0f;
            slots_[slot].speedLabel->setText(QStringLiteral("%1×").arg(slots_[slot].cfg.speed, 0, 'f', 2));
            slots_[slot].durLabel->setText(QStringLiteral("Trim: %1 (Out: %2)")
                                               .arg(formatTimeCs(slots_[slot].cfg.trimmedDurationMs()),
                                                    formatTimeCs(slots_[slot].cfg.outputDurationMs())));
            pushConfigToEngine();
        });

        connect(ui.pitchSlider, &QSlider::valueChanged, this, [this, slot](int tenths) {
            if (updatingUi_) return;
            const float st = tenths / 10.0f;
            slots_[slot].cfg.pitchSemitones = st;
            slots_[slot].pitchLabel->setText(QStringLiteral("%1%2 st").arg(st > 0 ? QStringLiteral("+") : QString()).arg(st, 0, 'f', 1));
            pushConfigToEngine();
        });

        return card;
    }

    void MashupDialog::pickFromLibrary(int slot) {
        const QVector<TrackInfo> tracks = libraryProvider_ ? libraryProvider_() : QVector<TrackInfo>{};
        if (tracks.isEmpty()) {
            QMessageBox::information(this, QStringLiteral("Mashup Songs"),
                                     QStringLiteral("No tracks in the local library yet. Open a music folder or use File... instead."));
            return;
        }
        LibraryPickerDialog dlg(tracks, slot == 0 ? QStringLiteral("Track A") : QStringLiteral("Track B"), this);
        if (dlg.exec() == QDialog::Accepted && dlg.hasSelection()) {
            loadTrackIntoSlot(slot, dlg.selectedTrack());
        }
    }

    void MashupDialog::pickFromFile(int slot) {
        const QString startDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        const QString path = QFileDialog::getOpenFileName(
            this,
            QStringLiteral("Select %1 Audio File").arg(slot == 0 ? QStringLiteral("Track A") : QStringLiteral("Track B")),
            startDir,
            QStringLiteral("Audio Files (*.mp3 *.flac *.ogg *.opus *.m4a *.wav *.aac *.wv *.ape);;All Files (*)"));
        if (path.isEmpty()) return;
        const TrackInfo info = metadata::readTrackInfo(path);
        loadTrackIntoSlot(slot, info);
    }

    void MashupDialog::loadTrackIntoSlot(int slot, const TrackInfo &track) {
        if (slot < 0 || slot > 1 || track.filePath.isEmpty()) return;
        if (!QFileInfo::exists(track.filePath)) {
            QMessageBox::warning(this, QStringLiteral("Mashup Songs"),
                                 QStringLiteral("File does not exist:\n%1").arg(track.filePath));
            return;
        }

        TrackUi &ui = slots_[slot];
        MashupTrackConfig cfg;
        cfg.filePath = track.filePath;
        cfg.title = track.title.isEmpty() ? QFileInfo(track.filePath).completeBaseName() : track.title;
        cfg.artist = track.artist.isEmpty() ? QStringLiteral("Unknown Artist") : track.artist;
        cfg.durationMs = static_cast<qint64>(track.durationSec) * 1000;
        cfg.startMs = 0;
        cfg.endMs = cfg.durationMs;
        cfg.volume = 0.85f;
        cfg.speed = 1.0f;
        cfg.pitchSemitones = 0.0f;
        cfg.fadeInMs = 0;
        cfg.fadeOutMs = 0;
        cfg.muted = false;

        ui.cfg = cfg;
        ui.loadGen += 1;
        setControlsEnabledForSlot(slot, true);
        syncTrackUi(slot);
        ui.waveform->setPeaks({}, true);

        QString err;
        const bool loaded = (slot == 0) ? engine_.loadTrackA(cfg, &err) : engine_.loadTrackB(cfg, &err);
        if (!loaded) {
            QMessageBox::warning(this, QStringLiteral("Mashup Songs"), err);
            return;
        }

        const QString fp = cfg.filePath;
        const int gen = ui.loadGen;
        auto future = QtConcurrent::run([slot, gen, fp]() -> PeakResult {
            PeakResult r;
            r.slot = slot;
            r.generation = gen;
            r.ok = AudioDecoder::extractWaveformPeaks(fp, 220, r.peaks, &r.durationMs, &r.error);
            return r;
        });
        if (slot == 0) peakWatcherA_.setFuture(future);
        else peakWatcherB_.setFuture(future);

        statusLabel_->setText(QStringLiteral("Loaded %1 into %2.")
                                  .arg(cfg.title, slot == 0 ? QStringLiteral("Track A") : QStringLiteral("Track B")));
    }

    void MashupDialog::removeTrack(int slot) {
        if (slot < 0 || slot > 1) return;
        TrackUi &ui = slots_[slot];
        ui.loadGen += 1;
        ui.cfg = MashupTrackConfig{};
        if (slot == 0) engine_.removeTrackA();
        else engine_.removeTrackB();
        setControlsEnabledForSlot(slot, false);
        ui.metaLabel->setText(QStringLiteral("No track loaded"));
        ui.durLabel->setText(QStringLiteral("—"));
        ui.posLabel->setText(QStringLiteral("00:00.00"));
        ui.waveform->setDurationMs(0);
        ui.waveform->setPeaks({}, false);
        statusLabel_->setText(QStringLiteral("Removed %1.").arg(slot == 0 ? QStringLiteral("Track A") : QStringLiteral("Track B")));
    }

    void MashupDialog::setControlsEnabledForSlot(int slot, bool enabled) {
        TrackUi &ui = slots_[slot];
        ui.soloBtn->setEnabled(enabled);
        ui.removeBtn->setEnabled(enabled);
        ui.muteCheck->setEnabled(enabled);
        ui.startSpin->setEnabled(enabled);
        ui.endSpin->setEnabled(enabled);
        ui.fadeInSpin->setEnabled(enabled);
        ui.fadeOutSpin->setEnabled(enabled);
        ui.volSlider->setEnabled(enabled);
        ui.speedSlider->setEnabled(enabled);
        ui.pitchSlider->setEnabled(enabled);
    }

    void MashupDialog::syncTrackUi(int slot) {
        TrackUi &ui = slots_[slot];
        updatingUi_ = true;

        ui.metaLabel->setText(QStringLiteral("<b>%1</b> — %2")
                                  .arg(ui.cfg.title.toHtmlEscaped(), ui.cfg.artist.toHtmlEscaped()));
        ui.durLabel->setText(QStringLiteral("Trim: %1 (Out: %2)")
                                 .arg(formatTimeCs(ui.cfg.trimmedDurationMs()),
                                      formatTimeCs(ui.cfg.outputDurationMs())));
        const double maxSec = std::max(0.1, ui.cfg.durationMs / 1000.0);
        ui.startSpin->setRange(0.0, maxSec);
        ui.endSpin->setRange(0.0, maxSec);
        ui.startSpin->setValue(ui.cfg.startMs / 1000.0);
        ui.endSpin->setValue(ui.cfg.effectiveEndMs() / 1000.0);
        ui.fadeInSpin->setValue(ui.cfg.fadeInMs / 1000.0);
        ui.fadeOutSpin->setValue(ui.cfg.fadeOutMs / 1000.0);
        ui.muteCheck->setChecked(ui.cfg.muted);

        const int volPct = qRound(ui.cfg.volume * 100.0f);
        ui.volSlider->setValue(volPct);
        ui.volLabel->setText(QStringLiteral("%1%").arg(volPct));

        const int spdPct = qRound(ui.cfg.speed * 100.0f);
        ui.speedSlider->setValue(spdPct);
        ui.speedLabel->setText(QStringLiteral("%1×").arg(ui.cfg.speed, 0, 'f', 2));

        const int pitchTenths = qRound(ui.cfg.pitchSemitones * 10.0f);
        ui.pitchSlider->setValue(pitchTenths);
        ui.pitchLabel->setText(QStringLiteral("%1%2 st")
                                   .arg(ui.cfg.pitchSemitones > 0 ? QStringLiteral("+") : QString())
                                   .arg(ui.cfg.pitchSemitones, 0, 'f', 1));

        ui.waveform->setDurationMs(ui.cfg.durationMs);
        ui.waveform->setTrimRangeMs(ui.cfg.startMs, ui.cfg.effectiveEndMs());
        ui.waveform->setFadeMs(ui.cfg.fadeInMs, ui.cfg.fadeOutMs);
        ui.waveform->setPlayheadMs(ui.cfg.startMs);

        updatingUi_ = false;
    }

    void MashupDialog::pushConfigToEngine() {
        MashupMixConfig mix;
        mix.trackA = slots_[0].cfg;
        mix.trackB = slots_[1].cfg;
        mix.masterVolume = masterVolume_;
        mix.monitorMode = monitorMode_;
        engine_.updateConfig(mix);
    }

    void MashupDialog::setMonitorMode(MashupMonitorMode mode) {
        monitorMode_ = mode;
        updatingUi_ = true;
        modeBothBtn_->setChecked(mode == MashupMonitorMode::Both);
        modeABtn_->setChecked(mode == MashupMonitorMode::SoloA);
        modeBBtn_->setChecked(mode == MashupMonitorMode::SoloB);
        slots_[0].soloBtn->setChecked(mode == MashupMonitorMode::SoloA);
        slots_[1].soloBtn->setChecked(mode == MashupMonitorMode::SoloB);
        updatingUi_ = false;
        pushConfigToEngine();
    }

    void MashupDialog::updateTimelineUi(qint64 timelineMs, qint64 trackAMs, qint64 trackBMs) {
        if (!userSeeking_) {
            timelineSlider_->setValue(static_cast<int>(std::min<qint64>(timelineMs, INT32_MAX)));
        }
        timelinePosLabel_->setText(formatTimeCs(timelineMs));
        if (slots_[0].cfg.isLoaded()) {
            slots_[0].posLabel->setText(formatTimeCs(trackAMs));
            slots_[0].waveform->setPlayheadMs(trackAMs);
        }
        if (slots_[1].cfg.isLoaded()) {
            slots_[1].posLabel->setText(formatTimeCs(trackBMs));
            slots_[1].waveform->setPlayheadMs(trackBMs);
        }
    }

    void MashupDialog::startExport() {
        if (!slots_[0].cfg.isLoaded() && !slots_[1].cfg.isLoaded()) {
            QMessageBox::information(this, QStringLiteral("Mashup Export"),
                                     QStringLiteral("Load Track A or Track B before exporting."));
            return;
        }

        const QString defaultDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        const QString suggested = QDir(defaultDir).filePath(QStringLiteral("stereoz_mashup.wav"));
        QString outPath = QFileDialog::getSaveFileName(
            this, QStringLiteral("Export Mashup as Lossless WAV"), suggested,
            QStringLiteral("WAV Audio (*.wav)"));
        if (outPath.isEmpty()) return;
        if (!outPath.endsWith(QStringLiteral(".wav"), Qt::CaseInsensitive)) {
            outPath += QStringLiteral(".wav");
        }

        // Prevent overwriting source tracks right away in the UI too.
        const QString outCanon = QFileInfo(outPath).canonicalFilePath().isEmpty()
            ? QFileInfo(outPath).absoluteFilePath()
            : QFileInfo(outPath).canonicalFilePath();
        for (int i = 0; i < 2; ++i) {
            if (slots_[i].cfg.isLoaded()) {
                const QString srcCanon = QFileInfo(slots_[i].cfg.filePath).canonicalFilePath();
                if (!srcCanon.isEmpty() && outCanon == srcCanon) {
                    QMessageBox::warning(this, QStringLiteral("Mashup Export"),
                                         QStringLiteral("Cannot overwrite an original source file. Please choose a different filename."));
                    return;
                }
            }
        }

        MashupMixConfig mix;
        mix.trackA = slots_[0].cfg;
        mix.trackB = slots_[1].cfg;
        mix.masterVolume = masterVolume_;
        mix.monitorMode = MashupMonitorMode::Both; // Export full dual-track mix

        const auto fmt = static_cast<WavExportFormat>(exportFormatCombo_->currentData().toInt());
        exportTargetPath_ = outPath;
        exportLastError_.clear();
        exportCancel_ = std::make_shared<std::atomic<bool>>(false);

        exportBtn_->setEnabled(false);
        exportFormatCombo_->setEnabled(false);
        cancelExportBtn_->setVisible(true);
        exportProgress_->setValue(0);
        exportProgress_->setVisible(true);
        statusLabel_->setText(QStringLiteral("Exporting WAV..."));

        auto cancelPtr = exportCancel_;
        auto future = QtConcurrent::run([this, mix, outPath, fmt, cancelPtr]() -> bool {
            QString err;
            const bool ok = MashupEngine::exportToWav(
                mix, outPath, 48000, fmt, cancelPtr.get(),
                [this](int pct) {
                    QMetaObject::invokeMethod(this, [this, pct]() {
                        exportProgress_->setValue(pct);
                    }, Qt::QueuedConnection);
                },
                &err);
            if (!ok) exportLastError_ = err;
            return ok;
        });
        exportWatcher_.setFuture(future);
    }

    void MashupDialog::cancelExport() {
        if (exportCancel_) exportCancel_->store(true, std::memory_order_relaxed);
        statusLabel_->setText(QStringLiteral("Canceling export..."));
    }

} // namespace stereoz
