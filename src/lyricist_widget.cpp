#include "lyricist_widget.hpp"
#include "app_icon.hpp"

#include <QColorDialog>
#include <QContextMenuEvent>
#include <QFileDialog>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QStackedLayout>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace stereoz {
    namespace {

        QImage fastBoxBlur(QImage src, int radius, int passes) {
            if (src.isNull() || radius < 1) return src;
            QImage img = src.convertToFormat(QImage::Format_ARGB32);
            const int w = img.width();
            const int h = img.height();
            QVector<QRgb> buf(w * h);

            for (int p = 0; p < passes; ++p) {
                for (int y = 0; y < h; ++y) {
                    const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
                    int rSum = 0, gSum = 0, bSum = 0;
                    const int win = radius * 2 + 1;
                    for (int i = -radius; i <= radius; ++i) {
                        const QRgb px = line[std::clamp(i, 0, w - 1)];
                        rSum += qRed(px); gSum += qGreen(px); bSum += qBlue(px);
                    }
                    for (int x = 0; x < w; ++x) {
                        buf[y * w + x] = qRgb(rSum / win, gSum / win, bSum / win);
                        const QRgb removePx = line[std::clamp(x - radius, 0, w - 1)];
                        const QRgb addPx = line[std::clamp(x + radius + 1, 0, w - 1)];
                        rSum += qRed(addPx) - qRed(removePx);
                        gSum += qGreen(addPx) - qGreen(removePx);
                        bSum += qBlue(addPx) - qBlue(removePx);
                    }
                }
                for (int x = 0; x < w; ++x) {
                    int rSum = 0, gSum = 0, bSum = 0;
                    const int win = radius * 2 + 1;
                    for (int i = -radius; i <= radius; ++i) {
                        const QRgb px = buf[std::clamp(i, 0, h - 1) * w + x];
                        rSum += qRed(px); gSum += qGreen(px); bSum += qBlue(px);
                    }
                    for (int y = 0; y < h; ++y) {
                        reinterpret_cast<QRgb *>(img.scanLine(y))[x] = qRgb(rSum / win, gSum / win, bSum / win);
                        const QRgb removePx = buf[std::clamp(y - radius, 0, h - 1) * w + x];
                        const QRgb addPx = buf[std::clamp(y + radius + 1, 0, h - 1) * w + x];
                        rSum += qRed(addPx) - qRed(removePx);
                        gSum += qGreen(addPx) - qGreen(removePx);
                        bSum += qBlue(addPx) - qBlue(removePx);
                    }
                }
            }
            return img;
        }

        QColor extractAccentColor(const QImage &img) {
            if (img.isNull()) return QColor(0x93, 0x5c, 0xd8);
            const QImage tiny = img.scaled(24, 24, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_ARGB32);
            double r = 0, g = 0, b = 0;
            int count = 0;
            for (int y = 0; y < tiny.height(); ++y) {
                const QRgb *line = reinterpret_cast<const QRgb *>(tiny.constScanLine(y));
                for (int x = 0; x < tiny.width(); ++x) {
                    QColor c(line[x]);
                    if (c.value() < 35) continue;
                    const int w = 1 + c.saturation() / 64;
                    r += c.red() * w;
                    g += c.green() * w;
                    b += c.blue() * w;
                    count += w;
                }
            }
            if (count == 0) return QColor(0x93, 0x5c, 0xd8);
            QColor avg(int(r / count), int(g / count), int(b / count));
            return avg.darker(140);
        }

        QPixmap renderRoundedCover(const QImage &src, int size, int radius, const QColor &fallbackTint) {
            QPixmap out(size, size);
            out.fill(Qt::transparent);
            QPainter p(&out);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);

            QPainterPath clip;
            clip.addRoundedRect(QRectF(0, 0, size, size), radius, radius);
            p.setClipPath(clip);

            if (!src.isNull()) {
                const QImage cropped = src.scaled(size, size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                const int sx = (cropped.width() - size) / 2;
                const int sy = (cropped.height() - size) / 2;
                p.drawImage(0, 0, cropped, sx, sy, size, size);
            } else {
                QLinearGradient grad(0, 0, size, size);
                grad.setColorAt(0.0, fallbackTint.lighter(115));
                grad.setColorAt(1.0, QColor(24, 21, 30));
                p.fillRect(0, 0, size, size, grad);
                p.setPen(QColor(255, 255, 255, 110));
                QFont f = p.font();
                f.setPointSize(std::max(36, size / 4));
                p.setFont(f);
                p.drawText(QRect(0, 0, size, size), Qt::AlignCenter, QStringLiteral("♫"));
            }

            p.setClipping(false);
            p.setPen(QPen(QColor(255, 255, 255, 38), 1.5));
            p.drawPath(clip);
            return out;
        }

    } // namespace

    SyncedLyricsView::SyncedLyricsView(QWidget *parent) : QWidget(parent) {
        setMouseTracking(true);
        setAttribute(Qt::WA_TranslucentBackground, true);

        animTimer_.setInterval(16);
        connect(&animTimer_, &QTimer::timeout, this, &SyncedLyricsView::tickScroll);

        resumeFollowTimer_.setSingleShot(true);
        resumeFollowTimer_.setInterval(3000);
        connect(&resumeFollowTimer_, &QTimer::timeout, this, [this]() {
            userScrolling_ = false;
            if (!animTimer_.isActive()) animTimer_.start();
        });
    }

    void SyncedLyricsView::setLines(const QVector<LyricLine> &lines) {
        lines_ = lines;
        activeIndex_ = -1;
        hoveredIndex_ = -1;
        lastWidth_ = -1;
        scrollY_ = 0.0;
        userScrolling_ = false;
        rebuildLayout();
        update();
    }

    void SyncedLyricsView::clear() {
        lines_.clear();
        layout_.clear();
        activeIndex_ = -1;
        hoveredIndex_ = -1;
        totalHeight_ = 0.0;
        scrollY_ = 0.0;
        animTimer_.stop();
        update();
    }

    int SyncedLyricsView::findActiveIndex(qint64 posMs) const {
        if (lines_.isEmpty()) return -1;
        int idx = -1;
        for (int i = 0; i < lines_.size(); ++i) {
            if (lines_[i].timeMs <= posMs + 120) idx = i;
            else break;
        }
        return idx;
    }

    void SyncedLyricsView::setPositionMs(qint64 posMs) {
        const int next = findActiveIndex(posMs);
        if (next == activeIndex_) return;
        activeIndex_ = next;
        if (!userScrolling_ && !animTimer_.isActive()) {
            animTimer_.start();
        }
        update();
    }

    void SyncedLyricsView::rebuildLayout() {
        layout_.clear();
        if (lines_.isEmpty() || width() < 80) {
            totalHeight_ = 0.0;
            return;
        }

        lastWidth_ = width();
        const int padX = 28;
        const int maxTextW = std::max(120, width() - padX * 2);
        const int gap = 22;

        QFont activeFont = font();
        activeFont.setPointSize(24);
        activeFont.setWeight(QFont::Bold);
        QFontMetrics fm(activeFont);

        int y = 0;
        layout_.reserve(lines_.size());
        for (int i = 0; i < lines_.size(); ++i) {
            const QString display = lines_[i].text.isEmpty() ? QStringLiteral("• • •") : lines_[i].text;
            const QRect bounds = fm.boundingRect(0, 0, maxTextW, 1000, Qt::TextWordWrap | Qt::AlignLeft, display);
            const int h = std::max(44, bounds.height() + 8);
            layout_.push_back({QRect(padX, y, maxTextW, h), i});
            y += h + gap;
        }
        totalHeight_ = y;
    }

    double SyncedLyricsView::targetScrollForActive() const {
        if (layout_.isEmpty() || activeIndex_ < 0 || activeIndex_ >= layout_.size()) return 0.0;
        const QRect &r = layout_[activeIndex_].rect;
        return static_cast<double>(r.center().y()) - static_cast<double>(height()) * 0.42;
    }

    void SyncedLyricsView::tickScroll() {
        if (userScrolling_) {
            animTimer_.stop();
            return;
        }
        const double target = targetScrollForActive();
        const double diff = target - scrollY_;
        if (std::abs(diff) < 0.7) {
            scrollY_ = target;
            animTimer_.stop();
        } else {
            scrollY_ += diff * 0.16;
        }
        update();
    }

    int SyncedLyricsView::lineAtY(int widgetY) const {
        const int contentY = static_cast<int>(widgetY + scrollY_);
        for (const auto &item : layout_) {
            if (item.rect.adjusted(-16, -8, 16, 8).contains(width() / 2, contentY))
                return item.lineIndex;
        }
        return -1;
    }

    void SyncedLyricsView::paintEvent(QPaintEvent *) {
        if (width() != lastWidth_) rebuildLayout();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        if (lines_.isEmpty()) return;

        QFont activeFont = font();
        activeFont.setPointSize(24);
        activeFont.setWeight(QFont::Bold);

        QFont normalFont = font();
        normalFont.setPointSize(19);
        normalFont.setWeight(QFont::DemiBold);

        p.translate(0.0, -scrollY_);
        const int viewTop = static_cast<int>(scrollY_) - 120;
        const int viewBot = static_cast<int>(scrollY_) + height() + 120;

        for (const auto &item : layout_) {
            if (item.rect.bottom() < viewTop || item.rect.top() > viewBot) continue;

            const bool isActive = (item.lineIndex == activeIndex_);
            const bool isPast = (activeIndex_ >= 0 && item.lineIndex < activeIndex_);
            const bool isHover = (item.lineIndex == hoveredIndex_);
            const int dist = (activeIndex_ >= 0) ? std::abs(item.lineIndex - activeIndex_) : item.lineIndex;

            int alpha = 140;
            if (isActive) alpha = 255;
            else if (isHover) alpha = 225;
            else if (isPast) alpha = 95;
            else alpha = std::max(72, 168 - dist * 16);

            const double screenY = item.rect.center().y() - scrollY_;
            if (screenY < 80) alpha = int(alpha * std::clamp(screenY / 80.0, 0.08, 1.0));
            else if (screenY > height() - 80) alpha = int(alpha * std::clamp((height() - screenY) / 80.0, 0.08, 1.0));

            p.setFont(isActive ? activeFont : normalFont);
            p.setPen(QColor(255, 255, 255, alpha));
            const QString display = lines_[item.lineIndex].text.isEmpty() ? QStringLiteral("• • •") : lines_[item.lineIndex].text;
            p.drawText(item.rect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, display);
        }
    }

    void SyncedLyricsView::resizeEvent(QResizeEvent *) {
        rebuildLayout();
        scrollY_ = targetScrollForActive();
    }

    void SyncedLyricsView::mouseMoveEvent(QMouseEvent *event) {
        const int hit = lineAtY(static_cast<int>(event->position().y()));
        if (hit != hoveredIndex_) {
            hoveredIndex_ = hit;
            setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        }
    }

    void SyncedLyricsView::mousePressEvent(QMouseEvent *event) {
        if (event->button() != Qt::LeftButton) return;
        const int hit = lineAtY(static_cast<int>(event->position().y()));
        if (hit >= 0 && hit < lines_.size()) {
            userScrolling_ = false;
            resumeFollowTimer_.stop();
            emit seekRequested(lines_[hit].timeMs);
        }
    }

    void SyncedLyricsView::wheelEvent(QWheelEvent *event) {
        if (layout_.isEmpty()) return;
        userScrolling_ = true;
        animTimer_.stop();
        const double maxScroll = std::max(0.0, totalHeight_ - height() * 0.4);
        scrollY_ = std::clamp(scrollY_ - event->angleDelta().y() * 0.65, -height() * 0.4, maxScroll);
        resumeFollowTimer_.start();
        update();
    }

    void SyncedLyricsView::leaveEvent(QEvent *) {
        hoveredIndex_ = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }

    LyricistWidget::LyricistWidget(QWidget *parent) : QWidget(parent) {
        setFocusPolicy(Qt::StrongFocus);

        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(42, 24, 42, 26);
        root->setSpacing(14);

        auto *topBar = new QHBoxLayout();
        logoLabel_ = new QLabel(this);
        logoLabel_->setFixedSize(22, 22);
        logoLabel_->setPixmap(renderRadioLogo(22, QColor(255, 255, 255, 220), false));
        topBar->addWidget(logoLabel_);
        topBar->addSpacing(6);

        auto *brandLbl = new QLabel(QStringLiteral("X.Otic : StereOZ  •  Lyricist Mode"), this);
        brandLbl->setStyleSheet(QStringLiteral("color: rgba(255,255,255,155); font-weight: 600; letter-spacing: 0.5px;"));
        topBar->addWidget(brandLbl);

        lyricsBadge_ = new QLabel(this);
        lyricsBadge_->setStyleSheet(QStringLiteral(
            "color: rgba(255,255,255,210); background: rgba(255,255,255,28); border-radius: 6px; padding: 2px 8px; font-size: 11px;"));
        topBar->addWidget(lyricsBadge_);
        topBar->addStretch();
        root->addLayout(topBar);

        auto makeOverlayBtn = [this](const QString &text, const QString &iconName) {
            auto *btn = new QPushButton(QIcon::fromTheme(iconName), text, this);
            btn->setCursor(Qt::PointingHandCursor);
            btn->setStyleSheet(QStringLiteral(
                "QPushButton { color: rgba(255,255,255,235); background: rgba(255,255,255,24); "
                "border: 1px solid rgba(255,255,255,40); border-radius: 8px; padding: 6px 12px; }"
                "QPushButton:hover { background: rgba(255,255,255,46); }"));
            return btn;
        };

        auto *body = new QHBoxLayout();
        body->setSpacing(44);

        auto *leftCol = new QVBoxLayout();
        leftCol->setSpacing(10);
        leftCol->addStretch(1);

        artLabel_ = new QLabel(this);
        artLabel_->setAlignment(Qt::AlignCenter);
        artLabel_->setMinimumSize(220, 220);
        artLabel_->setMaximumSize(380, 380);
        leftCol->addWidget(artLabel_, 0, Qt::AlignLeft);

        leftCol->addSpacing(12);

        titleLabel_ = new QLabel(QStringLiteral("No Track Playing"), this);
        titleLabel_->setWordWrap(true);
        titleLabel_->setStyleSheet(QStringLiteral("color: #ffffff; font-size: 26px; font-weight: 700;"));
        leftCol->addWidget(titleLabel_);

        artistLabel_ = new QLabel(QStringLiteral("—"), this);
        artistLabel_->setWordWrap(true);
        artistLabel_->setStyleSheet(QStringLiteral("color: rgba(255,255,255,210); font-size: 17px; font-weight: 500;"));
        leftCol->addWidget(artistLabel_);

        albumLabel_ = new QLabel(QStringLiteral("—"), this);
        albumLabel_->setWordWrap(true);
        albumLabel_->setStyleSheet(QStringLiteral("color: rgba(255,255,255,145); font-size: 14px;"));
        leftCol->addWidget(albumLabel_);

        leftCol->addSpacing(14);

        auto *ctrlRow = new QHBoxLayout();
        ctrlRow->setSpacing(10);
        auto makeCtrl = [this](const QString &iconName, int size) {
            auto *b = new QPushButton(QIcon::fromTheme(iconName), QString(), this);
            b->setCursor(Qt::PointingHandCursor);
            b->setFixedSize(size, size);
            b->setIconSize(QSize(size / 2, size / 2));
            b->setStyleSheet(QStringLiteral(
                "QPushButton { color: white; background: rgba(255,255,255,26); border-radius: %1px; border: none; }"
                "QPushButton:hover { background: rgba(255,255,255,52); }").arg(size / 2));
            return b;
        };
        prevBtn_ = makeCtrl(QStringLiteral("media-skip-backward"), 40);
        playBtn_ = makeCtrl(QStringLiteral("media-playback-start"), 48);
        nextBtn_ = makeCtrl(QStringLiteral("media-skip-forward"), 40);
        connect(prevBtn_, &QPushButton::clicked, this, &LyricistWidget::prevRequested);
        connect(playBtn_, &QPushButton::clicked, this, &LyricistWidget::playPauseRequested);
        connect(nextBtn_, &QPushButton::clicked, this, &LyricistWidget::nextRequested);
        ctrlRow->addWidget(prevBtn_);
        ctrlRow->addWidget(playBtn_);
        ctrlRow->addWidget(nextBtn_);
        ctrlRow->addStretch();
        leftCol->addLayout(ctrlRow);

        auto *seekRow = new QHBoxLayout();
        timeCurLabel_ = new QLabel(QStringLiteral("0:00"), this);
        timeTotLabel_ = new QLabel(QStringLiteral("0:00"), this);
        timeCurLabel_->setStyleSheet(QStringLiteral("color: rgba(255,255,255,175); font-size: 12px;"));
        timeTotLabel_->setStyleSheet(QStringLiteral("color: rgba(255,255,255,175); font-size: 12px;"));

        seekSlider_ = new QSlider(Qt::Horizontal, this);
        seekSlider_->setRange(0, 0);
        seekSlider_->setStyleSheet(QStringLiteral(
            "QSlider::groove:horizontal { height: 5px; background: rgba(255,255,255,55); border-radius: 2px; }"
            "QSlider::sub-page:horizontal { background: rgba(255,255,255,235); border-radius: 2px; }"
            "QSlider::handle:horizontal { width: 13px; margin: -4px 0; border-radius: 6px; background: white; }"));
        connect(seekSlider_, &QSlider::sliderPressed, this, [this]() { seekingSlider_ = true; });
        connect(seekSlider_, &QSlider::sliderReleased, this, [this]() {
            seekingSlider_ = false;
            emit seekRequested(seekSlider_->value());
        });
        seekRow->addWidget(timeCurLabel_);
        seekRow->addWidget(seekSlider_, 1);
        seekRow->addWidget(timeTotLabel_);
        leftCol->addLayout(seekRow);
        leftCol->addStretch(1);

        body->addLayout(leftCol, 4);

        lyricsHost_ = new QWidget(this);
        auto *lStack = new QStackedLayout(lyricsHost_);
        lStack->setContentsMargins(0, 0, 0, 0);

        syncedView_ = new SyncedLyricsView(lyricsHost_);
        connect(syncedView_, &SyncedLyricsView::seekRequested, this, &LyricistWidget::seekRequested);
        lStack->addWidget(syncedView_);

        plainView_ = new QTextBrowser(lyricsHost_);
        plainView_->setFrameShape(QFrame::NoFrame);
        plainView_->viewport()->setAutoFillBackground(false);
        plainView_->setContextMenuPolicy(Qt::NoContextMenu);
        plainView_->setStyleSheet(QStringLiteral(
            "QTextBrowser { background: transparent; color: rgba(255,255,255,235); "
            "font-size: 19px; padding: 18px 24px; selection-background-color: rgba(147,92,216,160); }"));
        lStack->addWidget(plainView_);

        emptyLyricsView_ = new QWidget(lyricsHost_);
        auto *emptyLayout = new QVBoxLayout(emptyLyricsView_);
        emptyLayout->addStretch();
        auto *emptyLbl = new QLabel(QStringLiteral("No lyrics attached to this track.\nRight-click to fetch or load lyrics."), emptyLyricsView_);
        emptyLbl->setAlignment(Qt::AlignCenter);
        emptyLbl->setStyleSheet(QStringLiteral("color: rgba(255,255,255,175); font-size: 19px;"));
        emptyLayout->addWidget(emptyLbl);

        auto *emptyBtns = new QHBoxLayout();
        emptyBtns->addStretch();
        auto *onlineBtn = makeOverlayBtn(QStringLiteral("Fetch from LRCLIB"), QStringLiteral("download"));
        auto *loadBtn = makeOverlayBtn(QStringLiteral("Load .lrc / .txt"), QStringLiteral("document-open"));
        connect(onlineBtn, &QPushButton::clicked, this, &LyricistWidget::fetchLyricsRequested);
        connect(loadBtn, &QPushButton::clicked, this, &LyricistWidget::loadLrcFileRequested);
        emptyBtns->addWidget(onlineBtn);
        emptyBtns->addWidget(loadBtn);
        emptyBtns->addStretch();
        emptyLayout->addLayout(emptyBtns);
        emptyLayout->addStretch();
        lStack->addWidget(emptyLyricsView_);

        lStack->setCurrentWidget(emptyLyricsView_);
        body->addWidget(lyricsHost_, 6);

        root->addLayout(body, 1);
    }

    void LyricistWidget::setTrack(const TrackInfo &track, const TrackMediaDetails &details) {
        titleLabel_->setText(track.displayTitle());
        artistLabel_->setText(track.displayArtist());
        albumLabel_->setText(track.displayAlbum());

        rawCover_ = details.coverArt;
        if (!rawCover_.isNull()) {
            accentColor_ = extractAccentColor(rawCover_);
            blurredSmallArt_ = fastBoxBlur(
                rawCover_.scaled(120, 120, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation),
                                           10, 3);
        } else {
            accentColor_ = QColor(0x52, 0x38, 0x73);
            blurredSmallArt_ = QImage();
        }

        updateArtLabel();
        updateLyricsOnly(details);
        regenerateBackground();
    }

    void LyricistWidget::updateLyricsOnly(const TrackMediaDetails &details) {
        auto *lStack = qobject_cast<QStackedLayout *>(lyricsHost_->layout());
        if (!lStack) return;

        if (details.isSynced && !details.syncedLines.isEmpty()) {
            syncedView_->setLines(details.syncedLines);
            plainView_->clear();
            lStack->setCurrentWidget(syncedView_);
            lyricsBadge_->setText(QStringLiteral("SYNCED • %1").arg(details.source));
        } else if (!details.plainLyrics.trimmed().isEmpty()) {
            syncedView_->clear();
            plainView_->setPlainText(details.plainLyrics);
            lStack->setCurrentWidget(plainView_);
            lyricsBadge_->setText(QStringLiteral("STATIC • %1").arg(details.source));
        } else {
            syncedView_->clear();
            plainView_->clear();
            lStack->setCurrentWidget(emptyLyricsView_);
            lyricsBadge_->setText(QStringLiteral("NO LYRICS"));
        }
    }

    void LyricistWidget::setPlaybackState(bool playing) {
        playBtn_->setIcon(QIcon::fromTheme(playing ? QStringLiteral("media-playback-pause")
        : QStringLiteral("media-playback-start")));
    }

    void LyricistWidget::setPosition(qint64 posMs, qint64 durationMs) {
        durationMs_ = durationMs;
        if (!seekingSlider_) {
            if (seekSlider_->maximum() != static_cast<int>(durationMs))
                seekSlider_->setRange(0, static_cast<int>(durationMs));
            seekSlider_->setValue(static_cast<int>(posMs));
        }
        timeCurLabel_->setText(formatDurationMs(posMs));
        timeTotLabel_->setText(formatDurationMs(durationMs));
        syncedView_->setPositionMs(posMs);
    }

    void LyricistWidget::setBackgroundConfig(const LyricistBgConfig &cfg) {
        bgConfig_ = cfg;
        if (bgConfig_.mode == LyricistBgMode::CustomImage && !bgConfig_.customImagePath.isEmpty()) {
            rawCustomBg_.load(bgConfig_.customImagePath);
        }
        regenerateBackground();
    }

    void LyricistWidget::setFollowAlbumArt() {
        bgConfig_.mode = LyricistBgMode::FollowAlbumArt;
        emit backgroundConfigChanged(bgConfig_);
        regenerateBackground();
    }

    void LyricistWidget::openBgColorDialog() {
        const QColor c = QColorDialog::getColor(bgConfig_.customColor, this, QStringLiteral("Choose Lyricist Background Color"));
        if (!c.isValid()) return;
        bgConfig_.mode = LyricistBgMode::CustomColor;
        bgConfig_.customColor = c;
        emit backgroundConfigChanged(bgConfig_);
        regenerateBackground();
    }

    void LyricistWidget::openBgImageDialog() {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("Choose Background Image"), QString(),
                                                          QStringLiteral("Images (*.png *.jpg *.jpeg *.webp *.bmp)"));
        if (path.isEmpty()) return;
        QImage img(path);
        if (img.isNull()) return;
        bgConfig_.mode = LyricistBgMode::CustomImage;
        bgConfig_.customImagePath = path;
        rawCustomBg_ = img;
        emit backgroundConfigChanged(bgConfig_);
        regenerateBackground();
    }

    void LyricistWidget::openDimDialog() {
        bool ok = false;
        const int val = QInputDialog::getInt(
            this, QStringLiteral("Background Dim"),
                                             QStringLiteral("Dark overlay strength (0–90%):"),
                                             bgConfig_.dimPercent, 0, 90, 5, &ok);
        if (!ok) return;
        bgConfig_.dimPercent = val;
        emit backgroundConfigChanged(bgConfig_);
        regenerateBackground();
    }

    void LyricistWidget::updateArtLabel() {
        const int side = std::clamp(std::min(width() / 4, height() / 2), 210, 360);
        artLabel_->setFixedSize(side, side);
        artLabel_->setPixmap(renderRoundedCover(rawCover_, side, 16, accentColor_));
    }

    void LyricistWidget::regenerateBackground() {
        if (width() <= 0 || height() <= 0) return;

        QPixmap pm(size());
        pm.fill(QColor(0x1a, 0x17, 0x1d));
        QPainter p(&pm);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const int dimAlpha = std::clamp(int(255 * bgConfig_.dimPercent / 100.0), 0, 235);

        if (bgConfig_.mode == LyricistBgMode::CustomColor) {
            QLinearGradient grad(0, 0, width(), height());
            grad.setColorAt(0.0, bgConfig_.customColor.lighter(115));
            grad.setColorAt(1.0, bgConfig_.customColor.darker(150));
            p.fillRect(rect(), grad);
        } else if (bgConfig_.mode == LyricistBgMode::CustomImage && !rawCustomBg_.isNull()) {
            const QImage scaled = rawCustomBg_.scaled(size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            p.drawImage((width() - scaled.width()) / 2, (height() - scaled.height()) / 2, scaled);
            p.fillRect(rect(), QColor(10, 9, 14, dimAlpha));
        } else {
            if (!blurredSmallArt_.isNull()) {
                const QImage scaled = blurredSmallArt_.scaled(size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                p.drawImage((width() - scaled.width()) / 2, (height() - scaled.height()) / 2, scaled);
                p.fillRect(rect(), QColor(14, 12, 19, dimAlpha));
            } else {
                QRadialGradient rg(QPointF(width() * 0.25, height() * 0.35), std::max(width(), height()) * 0.9);
                rg.setColorAt(0.0, accentColor_.lighter(110));
                rg.setColorAt(1.0, QColor(0x14, 0x11, 0x18));
                p.fillRect(rect(), rg);
            }
            QLinearGradient scrim(0, 0, 0, height());
            scrim.setColorAt(0.0, QColor(0, 0, 0, 75));
            scrim.setColorAt(0.5, QColor(0, 0, 0, 20));
            scrim.setColorAt(1.0, QColor(0, 0, 0, 120));
            p.fillRect(rect(), scrim);
        }

        if (logoLabel_) {
            const QImage sample = pm.toImage().scaled(16, 16, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_ARGB32);
            double lumSum = 0.0;
            int pxCount = 0;
            for (int y = 0; y < sample.height(); ++y) {
                const QRgb *line = reinterpret_cast<const QRgb *>(sample.constScanLine(y));
                for (int x = 0; x < sample.width(); ++x) {
                    lumSum += 0.2126 * qRed(line[x]) + 0.7152 * qGreen(line[x]) + 0.0722 * qBlue(line[x]);
                    ++pxCount;
                }
            }
            const double avgLum = (pxCount > 0) ? (lumSum / pxCount) : 0.0;
            const QColor logoColor = (avgLum > 140.0) ? QColor(24, 21, 30, 225) : QColor(255, 255, 255, 220);
            logoLabel_->setPixmap(renderRadioLogo(22, logoColor, false));
        }

        cachedBg_ = pm;
        update();
    }

    void LyricistWidget::paintEvent(QPaintEvent *) {
        QPainter p(this);
        if (!cachedBg_.isNull()) {
            p.drawPixmap(0, 0, cachedBg_);
        } else {
            p.fillRect(rect(), QColor(0x1a, 0x17, 0x1d));
        }
    }

    void LyricistWidget::resizeEvent(QResizeEvent *) {
        updateArtLabel();
        regenerateBackground();
    }

    void LyricistWidget::keyPressEvent(QKeyEvent *event) {
        if (event->key() == Qt::Key_Escape) {
            emit exitRequested();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void LyricistWidget::contextMenuEvent(QContextMenuEvent *event) {
        QMenu menu(this);

        auto *bgMenu = menu.addMenu(QIcon::fromTheme(QStringLiteral("preferences-desktop-wallpaper")),
                                    QStringLiteral("Background"));
        bgMenu->addAction(QStringLiteral("Follow Album Art"), this, &LyricistWidget::setFollowAlbumArt);
        bgMenu->addAction(QStringLiteral("Custom Color..."), this, &LyricistWidget::openBgColorDialog);
        bgMenu->addAction(QStringLiteral("Custom Image..."), this, &LyricistWidget::openBgImageDialog);
        bgMenu->addSeparator();
        bgMenu->addAction(QStringLiteral("Background Dim..."), this, &LyricistWidget::openDimDialog);

        auto *lyrMenu = menu.addMenu(QIcon::fromTheme(QStringLiteral("view-media-lyrics")),
                                     QStringLiteral("Lyrics"));
        lyrMenu->addAction(QIcon::fromTheme(QStringLiteral("download")),
                           QStringLiteral("Fetch Lyrics (LRCLIB)"), this, &LyricistWidget::fetchLyricsRequested);
        lyrMenu->addAction(QIcon::fromTheme(QStringLiteral("document-open")),
                           QStringLiteral("Load .lrc / .txt..."), this, &LyricistWidget::loadLrcFileRequested);

        menu.addSeparator();
        menu.addAction(QIcon::fromTheme(QStringLiteral("view-restore")),
                       QStringLiteral("Exit \"Lyricist Mode\""), this, &LyricistWidget::exitRequested);

        menu.exec(event->globalPos());
    }

} // namespace stereoz
