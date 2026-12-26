#pragma once

#include "types.hpp"

#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QSlider>
#include <QTextBrowser>
#include <QTimer>
#include <QWidget>

namespace stereoz {

    class SyncedLyricsView : public QWidget {
        Q_OBJECT
    public:
        explicit SyncedLyricsView(QWidget *parent = nullptr);

        void setLines(const QVector<LyricLine> &lines);
        void setPositionMs(qint64 posMs);
        void clear();

    signals:
        void seekRequested(qint64 timestampMs);

    protected:
        void paintEvent(QPaintEvent *event) override;
        void resizeEvent(QResizeEvent *event) override;
        void mouseMoveEvent(QMouseEvent *event) override;
        void mousePressEvent(QMouseEvent *event) override;
        void wheelEvent(QWheelEvent *event) override;
        void leaveEvent(QEvent *event) override;

    private:
        struct LayoutItem {
            QRect rect;
            int lineIndex = -1;
        };

        void rebuildLayout();
        int findActiveIndex(qint64 posMs) const;
        int lineAtY(int widgetY) const;
        double targetScrollForActive() const;
        void tickScroll();

        QVector<LyricLine> lines_;
        QVector<LayoutItem> layout_;
        int activeIndex_ = -1;
        int hoveredIndex_ = -1;
        int lastWidth_ = -1;
        double totalHeight_ = 0.0;
        double scrollY_ = 0.0;
        bool userScrolling_ = false;
        QTimer animTimer_;
        QTimer resumeFollowTimer_;
    };

    class LyricistWidget : public QWidget {
        Q_OBJECT
    public:
        explicit LyricistWidget(QWidget *parent = nullptr);

        void setTrack(const TrackInfo &track, const TrackMediaDetails &details);
        void updateLyricsOnly(const TrackMediaDetails &details);
        void setPlaybackState(bool playing);
        void setPosition(qint64 posMs, qint64 durationMs);
        void setBackgroundConfig(const LyricistBgConfig &cfg);
        LyricistBgConfig backgroundConfig() const { return bgConfig_; }

        void setFollowAlbumArt();
        void openBgColorDialog();
        void openBgImageDialog();
        void openDimDialog();

    signals:
        void exitRequested();
        void playPauseRequested();
        void prevRequested();
        void nextRequested();
        void seekRequested(qint64 posMs);
        void fetchLyricsRequested();
        void loadLrcFileRequested();
        void backgroundConfigChanged(const LyricistBgConfig &cfg);

    protected:
        void paintEvent(QPaintEvent *event) override;
        void resizeEvent(QResizeEvent *event) override;
        void keyPressEvent(QKeyEvent *event) override;
        void contextMenuEvent(QContextMenuEvent *event) override;

    private:
        void regenerateBackground();
        void updateArtLabel();

        LyricistBgConfig bgConfig_;
        QImage rawCover_;
        QImage blurredSmallArt_;
        QImage rawCustomBg_;
        QColor accentColor_ = QColor(0x93, 0x5c, 0xd8);
        QPixmap cachedBg_;
        bool seekingSlider_ = false;
        qint64 durationMs_ = 0;

        QLabel *logoLabel_ = nullptr;
        QLabel *artLabel_ = nullptr;
        QLabel *titleLabel_ = nullptr;
        QLabel *artistLabel_ = nullptr;
        QLabel *albumLabel_ = nullptr;
        QLabel *lyricsBadge_ = nullptr;

        QPushButton *prevBtn_ = nullptr;
        QPushButton *playBtn_ = nullptr;
        QPushButton *nextBtn_ = nullptr;
        QSlider *seekSlider_ = nullptr;
        QLabel *timeCurLabel_ = nullptr;
        QLabel *timeTotLabel_ = nullptr;

        QWidget *lyricsHost_ = nullptr;
        SyncedLyricsView *syncedView_ = nullptr;
        QTextBrowser *plainView_ = nullptr;
        QWidget *emptyLyricsView_ = nullptr;
    };

} // namespace stereoz
