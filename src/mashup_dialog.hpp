#pragma once

#include "mashup_mixer.hpp"
#include "types.hpp"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFutureWatcher>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QVector>
#include <atomic>
#include <functional>
#include <memory>

namespace stereoz {

    class MashupWaveformWidget : public QWidget {
        Q_OBJECT
    public:
        explicit MashupWaveformWidget(const QColor &accentColor, QWidget *parent = nullptr);

        void setPeaks(const QVector<float> &peaks, bool loading = false);
        void setDurationMs(qint64 durMs);
        void setTrimRangeMs(qint64 startMs, qint64 endMs);
        void setFadeMs(int fadeInMs, int fadeOutMs);
        void setPlayheadMs(qint64 posMs);
        void setEmptyText(const QString &text);

        std::function<void(qint64 startMs, qint64 endMs)> onRangeChanged;
        std::function<void(qint64 sourceMs)> onSeekRequested;

    protected:
        void paintEvent(QPaintEvent *event) override;
        void mousePressEvent(QMouseEvent *event) override;
        void mouseMoveEvent(QMouseEvent *event) override;
        void mouseReleaseEvent(QMouseEvent *event) override;

    private:
        enum DragMode { DragNone, DragStart, DragEnd, DragPlayhead };

        QColor accent_;
        QVector<float> peaks_;
        bool loading_ = false;
        QString emptyText_;

        qint64 durationMs_ = 0;
        float startFrac_ = 0.0f;
        float endFrac_ = 1.0f;
        float fadeInFrac_ = 0.0f;
        float fadeOutFrac_ = 0.0f;
        float playheadFrac_ = 0.0f;
        DragMode dragMode_ = DragNone;
    };

    class MashupDialog : public QDialog {
        Q_OBJECT
    public:
        using LibraryProvider = std::function<QVector<TrackInfo>()>;

        MashupDialog(LibraryProvider libraryProvider,
                     std::function<void()> onPlaybackStarting = nullptr,
                     QWidget *parent = nullptr);
        ~MashupDialog() override;

        void loadTrackIntoSlot(int slotIndex, const TrackInfo &track);

    private:
        struct PeakResult {
            int slot = 0;
            int generation = 0;
            bool ok = false;
            QVector<float> peaks;
            qint64 durationMs = 0;
            QString error;
        };

        struct TrackUi {
            MashupTrackConfig cfg;
            int loadGen = 0;

            QLabel *metaLabel = nullptr;
            QLabel *durLabel = nullptr;
            QLabel *posLabel = nullptr;
            QPushButton *libBtn = nullptr;
            QPushButton *fileBtn = nullptr;
            QPushButton *removeBtn = nullptr;
            QPushButton *soloBtn = nullptr;
            QCheckBox *muteCheck = nullptr;

            MashupWaveformWidget *waveform = nullptr;

            QDoubleSpinBox *startSpin = nullptr;
            QDoubleSpinBox *endSpin = nullptr;
            QSlider *volSlider = nullptr;
            QLabel *volLabel = nullptr;
            QSlider *speedSlider = nullptr;
            QLabel *speedLabel = nullptr;
            QSlider *pitchSlider = nullptr;
            QLabel *pitchLabel = nullptr;
            QDoubleSpinBox *fadeInSpin = nullptr;
            QDoubleSpinBox *fadeOutSpin = nullptr;
        };

        QWidget *buildTrackPanel(int slot, const QString &label, const QColor &accent);
        void pickFromLibrary(int slot);
        void pickFromFile(int slot);
        void removeTrack(int slot);
        void syncTrackUi(int slot);
        void pushConfigToEngine();
        void setMonitorMode(MashupMonitorMode mode);
        void startExport();
        void cancelExport();
        void updateTimelineUi(qint64 timelineMs, qint64 trackAMs, qint64 trackBMs);
        void setControlsEnabledForSlot(int slot, bool enabled);

        LibraryProvider libraryProvider_;
        std::function<void()> onPlaybackStarting_;
        MashupEngine engine_;

        TrackUi slots_[2];
        float masterVolume_ = 0.85f;
        MashupMonitorMode monitorMode_ = MashupMonitorMode::Both;
        bool updatingUi_ = false;
        bool userSeeking_ = false;

        QLabel *pitchBackendNote_ = nullptr;
        QSlider *timelineSlider_ = nullptr;
        QLabel *timelinePosLabel_ = nullptr;
        QLabel *timelineDurLabel_ = nullptr;
        QPushButton *playPauseBtn_ = nullptr;
        QPushButton *stopBtn_ = nullptr;
        QPushButton *modeBothBtn_ = nullptr;
        QPushButton *modeABtn_ = nullptr;
        QPushButton *modeBBtn_ = nullptr;
        QSlider *masterVolSlider_ = nullptr;
        QLabel *masterVolLabel_ = nullptr;

        QComboBox *exportFormatCombo_ = nullptr;
        QPushButton *exportBtn_ = nullptr;
        QPushButton *cancelExportBtn_ = nullptr;
        QProgressBar *exportProgress_ = nullptr;
        QLabel *statusLabel_ = nullptr;

        QFutureWatcher<PeakResult> peakWatcherA_;
        QFutureWatcher<PeakResult> peakWatcherB_;
        QFutureWatcher<bool> exportWatcher_;
        std::shared_ptr<std::atomic<bool>> exportCancel_;
        QString exportLastError_;
        QString exportTargetPath_;
    };

} // namespace stereoz
