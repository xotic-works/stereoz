#pragma once

#include "app_icon.hpp"
#include "library_store.hpp"
#include "metadata.hpp"
#include "stats_store.hpp"

#include <QColorDialog>
#include <QComboBox>
#include <QCoreApplication>
#include <QDate>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>

namespace stereoz {

    struct RecapConfig {
        int bgMode = 0; // 0 = Follow #1 Album Art, 1 = Custom Color
        QColor customColor = QColor(QStringLiteral("#1a171d"));
    };

    namespace recap_detail {

        inline QImage cropCover(const QImage &src, int targetW, int targetH) {
            if (src.isNull()) return {};
            const QImage scaled = src.scaled(targetW, targetH, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            const int x = (scaled.width() - targetW) / 2;
            const int y = (scaled.height() - targetH) / 2;
            return scaled.copy(x, y, targetW, targetH);
        }

        inline QImage makeBlurredAmbientBg(const QImage &src, int targetW, int targetH) {
            QImage cropped = cropCover(src, targetW, targetH);
            if (cropped.isNull()) return {};
            // Fast smooth ambient blur using progressive downscale/upscale
            QImage s1 = cropped.scaled(48, 60, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            QImage s2 = s1.scaled(24, 30, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            QImage s3 = s2.scaled(64, 80, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            return s3.scaled(targetW, targetH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }

        inline QString shareViaKdeConnect(QWidget *parent, const QString &filePath) {
            const QString cli = QStandardPaths::findExecutable(QStringLiteral("kdeconnect-cli"));
            if (cli.isEmpty()) {
                return QStringLiteral("kdeconnect-cli not found. Install KDE Connect first.");
            }

            QProcess listProc;
            listProc.start(cli, {QStringLiteral("-a")});
            if (!listProc.waitForFinished(5000)) {
                return QStringLiteral("Timed out while searching for KDE Connect devices.");
            }

            const QString out = QString::fromUtf8(listProc.readAllStandardOutput());
            const QRegularExpression re(QStringLiteral(R"(^-?\s*(.+?):\s*([a-zA-Z0-9_-]+)\s*\()"));
    QStringList labels;
    QStringList ids;

    const QStringList lines = out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const auto m = re.match(line.trimmed());
        if (m.hasMatch()) {
            labels.push_back(QStringLiteral("%1 (%2)").arg(m.captured(1).trimmed(), m.captured(2)));
            ids.push_back(m.captured(2).trimmed());
        }
    }

    if (ids.isEmpty()) {
        return QStringLiteral("No paired & reachable KDE Connect device found.");
    }

    QString targetId = ids.first();
    QString targetName = labels.first();
    if (ids.size() > 1) {
        bool ok = false;
        const QString picked = QInputDialog::getItem(
            parent, QStringLiteral("Share via KDE Connect"),
            QStringLiteral("Select target device:"), labels, 0, false, &ok);
        if (!ok) return {};
        const int idx = labels.indexOf(picked);
        if (idx >= 0) {
            targetId = ids[idx];
            targetName = labels[idx];
        }
    }

    QProcess sendProc;
    sendProc.start(cli, {QStringLiteral("-d"), targetId, QStringLiteral("--share"), filePath});
    if (!sendProc.waitForFinished(10000)) {
        return QStringLiteral("Timed out while sending file to %1.").arg(targetName);
    }
    if (sendProc.exitCode() != 0) {
        const QString err = QString::fromUtf8(sendProc.readAllStandardError()).trimmed();
        return err.isEmpty() ? QStringLiteral("KDE Connect failed to send file.") : err;
    }

    QMessageBox::information(parent, QStringLiteral("KDE Connect"),
                             QStringLiteral("StereOZ Recap sent to %1!").arg(targetName));
    return {};
        }

    } // namespace recap_detail

    class RecapDialog : public QDialog {
    public:
        RecapDialog(const StatsStore &stats,
                    const TrackTableModel *model,
                    RecapConfig cfg,
                    std::function<void(const RecapConfig &)> onConfigChanged,
                    QWidget *parent = nullptr)
        : QDialog(parent), cfg_(cfg), onConfigChanged_(std::move(onConfigChanged)) {
            setWindowTitle(QStringLiteral("StereOZ Recap"));
            setWindowIcon(makeAppIcon());
            resize(660, 620);

            const QString ym = StatsStore::currentYearMonth();
            entries_ = stats.topTracksForMonth(ym, 10);
            monthLabel_ = QLocale(QLocale::English).toString(QDate::currentDate(), QStringLiteral("MMMM yyyy"));
            exportFileBase_ = QStringLiteral("StereOZ_Recap_%1.png").arg(ym);

            covers_.reserve(entries_.size());
            for (auto &e : entries_) {
                if (model) {
                    const int row = model->findRowByPath(e.filePath);
                    if (row >= 0) {
                        if (const TrackInfo *t = model->trackAt(row)) {
                            e.title = t->displayTitle();
                            e.artist = t->displayArtist();
                        }
                    }
                }
                if (e.title.isEmpty()) e.title = QFileInfo(e.filePath).completeBaseName();
                if (e.artist.isEmpty()) e.artist = QStringLiteral("Unknown Artist");
                covers_.push_back(metadata::readCoverArtOnly(e.filePath));
            }

            auto *root = new QHBoxLayout(this);
            root->setContentsMargins(14, 14, 14, 14);
            root->setSpacing(14);

            previewLabel_ = new QLabel(this);
            previewLabel_->setFixedSize(440, 550);
            previewLabel_->setAlignment(Qt::AlignCenter);
            root->addWidget(previewLabel_, 0, Qt::AlignCenter);

            auto *side = new QVBoxLayout();
            side->setSpacing(10);

            auto *heading = new QLabel(QStringLiteral("<b>StereOZ Recap</b><br/><span style='opacity:0.75;'>Most Played %1</span>").arg(monthLabel_), this);
            heading->setWordWrap(true);
            side->addWidget(heading);

            auto *bgLbl = new QLabel(QStringLiteral("Background:"), this);
            side->addWidget(bgLbl);

            bgCombo_ = new QComboBox(this);
            bgCombo_->addItem(QStringLiteral("Follow #1 Album Art"));
            bgCombo_->addItem(QStringLiteral("Custom Color"));
            bgCombo_->setCurrentIndex(std::clamp(cfg_.bgMode, 0, 1));
            side->addWidget(bgCombo_);

            colorBtn_ = new QPushButton(QStringLiteral("Pick Color..."), this);
            side->addWidget(colorBtn_);

            side->addStretch();

            auto *exportBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save-as")),
                                              QStringLiteral("Export PNG..."), this);
            auto *shareBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("kdeconnect"),
                                                              QIcon::fromTheme(QStringLiteral("document-share"))),
                                             QStringLiteral("Share to KDE Connect"), this);
            auto *closeBtn = new QPushButton(QStringLiteral("Close"), this);

            side->addWidget(exportBtn);
            side->addWidget(shareBtn);
            side->addWidget(closeBtn);
            root->addLayout(side, 1);

            updateColorButtonUi();
            rebuildCard();

            connect(bgCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
                cfg_.bgMode = idx;
                updateColorButtonUi();
                if (onConfigChanged_) onConfigChanged_(cfg_);
                rebuildCard();
            });

            connect(colorBtn_, &QPushButton::clicked, this, [this]() {
                const QColor picked = QColorDialog::getColor(cfg_.customColor, this, QStringLiteral("Recap Background Color"));
                if (!picked.isValid()) return;
                cfg_.customColor = picked;
                cfg_.bgMode = 1;
                bgCombo_->blockSignals(true);
                bgCombo_->setCurrentIndex(1);
                bgCombo_->blockSignals(false);
                updateColorButtonUi();
                if (onConfigChanged_) onConfigChanged_(cfg_);
                rebuildCard();
            });

            connect(exportBtn, &QPushButton::clicked, this, [this]() {
                const QString picsDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
                const QString suggested = QDir(picsDir.isEmpty() ? QDir::homePath() : picsDir).filePath(exportFileBase_);
                QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export StereOZ Recap"), suggested,
                                                            QStringLiteral("PNG Image (*.png)"));
                if (path.isEmpty()) return;
                if (!path.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive)) path += QStringLiteral(".png");
                if (cardImage_.save(path, "PNG")) {
                    QMessageBox::information(this, QStringLiteral("Export PNG"),
                                             QStringLiteral("Saved to %1").arg(path));
                } else {
                    QMessageBox::warning(this, QStringLiteral("Export PNG"),
                                         QStringLiteral("Failed to save PNG file."));
                }
            });

            connect(shareBtn, &QPushButton::clicked, this, [this]() {
                const QString cacheDir = QDir::home().filePath(QStringLiteral(".cache/xotic-stereoz"));
                QDir().mkpath(cacheDir);
                const QString tempPath = QDir(cacheDir).filePath(exportFileBase_);
                if (!cardImage_.save(tempPath, "PNG")) {
                    QMessageBox::warning(this, QStringLiteral("KDE Connect"),
                                         QStringLiteral("Failed to render temporary PNG for sharing."));
                    return;
                }
                const QString err = recap_detail::shareViaKdeConnect(this, tempPath);
                if (!err.isEmpty()) {
                    QMessageBox::warning(this, QStringLiteral("KDE Connect"), err);
                }
            });

            connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
        }

    private:
        void updateColorButtonUi() {
            const bool isCustom = (cfg_.bgMode == 1);
            colorBtn_->setEnabled(true);
            const QString fg = ((0.299 * cfg_.customColor.redF() +
            0.587 * cfg_.customColor.greenF() +
            0.114 * cfg_.customColor.blueF()) > 0.58)
            ? QStringLiteral("#18151d")
            : QStringLiteral("#f5f2f8");
            colorBtn_->setText(isCustom ? QStringLiteral("Color: %1").arg(cfg_.customColor.name().toUpper())
            : QStringLiteral("Pick Custom Color..."));
            if (isCustom) {
                colorBtn_->setStyleSheet(QStringLiteral("background-color:%1; color:%2;").arg(cfg_.customColor.name(), fg));
            } else {
                colorBtn_->setStyleSheet(QString());
            }
        }

        void rebuildCard() {
            constexpr int W = 1080;
            constexpr int H = 1350;

            QImage img(W, H, QImage::Format_ARGB32_Premultiplied);
            img.fill(QColor(0x1a, 0x17, 0x1d));
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.setRenderHint(QPainter::TextAntialiasing, true);

            bool lightText = true;
            const bool hasTopCover = (!covers_.isEmpty() && !covers_.first().isNull());

            if (cfg_.bgMode == 0 && hasTopCover) {
                const QImage blurred = recap_detail::makeBlurredAmbientBg(covers_.first(), W, H);
                p.drawImage(0, 0, blurred);
                QLinearGradient scrim(0, 0, 0, H);
                scrim.setColorAt(0.0, QColor(14, 11, 20, 175));
                scrim.setColorAt(0.5, QColor(14, 11, 20, 190));
                scrim.setColorAt(1.0, QColor(10, 8, 15, 225));
                p.fillRect(0, 0, W, H, scrim);
                lightText = true;
            } else {
                const QColor base = (cfg_.bgMode == 1) ? cfg_.customColor : QColor(QStringLiteral("#1a171d"));
                QLinearGradient grad(0, 0, 0, H);
                grad.setColorAt(0.0, base.lighter(118));
                grad.setColorAt(0.55, base);
                grad.setColorAt(1.0, base.darker(128));
                p.fillRect(0, 0, W, H, grad);

                const double lum = 0.299 * base.redF() + 0.587 * base.greenF() + 0.114 * base.blueF();
                lightText = (lum <= 0.58);
            }

            const QColor primaryText = lightText ? QColor(246, 243, 252) : QColor(24, 21, 30);
            QColor secondaryText = primaryText;
            secondaryText.setAlpha(180);
            const QColor cardBg = lightText ? QColor(255, 255, 255, 24) : QColor(0, 0, 0, 20);
            const QColor cardBorder = lightText ? QColor(255, 255, 255, 34) : QColor(0, 0, 0, 28);
            const QColor accent = lightText ? QColor(0xb8, 0x92, 0xff) : QColor(0x6b, 0x38, 0xb8);
            const QColor gold = lightText ? QColor(0xff, 0xd1, 0x66) : QColor(0xb5, 0x76, 0x00);

            // Header: Logo + "StereOZ Recap" + "Most Played <Month> <Year>"
            const QPixmap logo = renderRadioLogo(96, lightText ? QColor(0xa8, 0x82, 0xe8) : QColor(0x6b, 0x38, 0xb8), true);
            p.drawPixmap((W - logo.width()) / 2, 46, logo);

            QFont titleFont = p.font();
            titleFont.setPixelSize(46);
            titleFont.setBold(true);
            p.setFont(titleFont);
            p.setPen(primaryText);
            p.drawText(QRect(60, 150, W - 120, 56), Qt::AlignCenter, QStringLiteral("StereOZ Recap"));

            QFont subFont = p.font();
            subFont.setPixelSize(23);
            subFont.setBold(false);
            p.setFont(subFont);
            p.setPen(secondaryText);
            p.drawText(QRect(60, 208, W - 120, 34), Qt::AlignCenter,
                       QStringLiteral("Most Played %1").arg(monthLabel_));

            QColor dividerColor = primaryText;
            dividerColor.setAlpha(45);
            p.fillRect(QRect(120, 254, W - 240, 2), dividerColor);

            // Content: Top 10 List
            if (entries_.isEmpty()) {
                QFont emptyFont = p.font();
                emptyFont.setPixelSize(28);
                emptyFont.setBold(true);
                p.setFont(emptyFont);
                p.setPen(primaryText);
                p.drawText(QRect(80, 560, W - 160, 60), Qt::AlignCenter, QStringLiteral("No tracks played yet this month."));

                QFont hintFont = p.font();
                hintFont.setPixelSize(20);
                hintFont.setBold(false);
                p.setFont(hintFont);
                p.setPen(secondaryText);
                p.drawText(QRect(120, 628, W - 240, 80), Qt::AlignCenter | Qt::TextWordWrap,
                           QStringLiteral("Play tracks to build your monthly StereOZ Recap."));
            } else {
                constexpr int startY = 274;
                constexpr int rowStep = 98;
                constexpr int cardH = 88;
                constexpr int marginX = 64;
                constexpr int cardW = W - marginX * 2;

                for (int i = 0; i < entries_.size(); ++i) {
                    const RecapEntry &e = entries_[i];
                    const int y = startY + i * rowStep;
                    const QRectF rowRect(marginX, y, cardW, cardH);

                    QPainterPath rowPath;
                    rowPath.addRoundedRect(rowRect, 16, 16);
                    p.fillPath(rowPath, cardBg);
                    p.setPen(QPen(i == 0 ? QColor(gold.red(), gold.green(), gold.blue(), 120) : cardBorder, i == 0 ? 2.0 : 1.0));
                    p.drawPath(rowPath);

                    // Rank
                    QFont rankFont = p.font();
                    rankFont.setPixelSize(26);
                    rankFont.setBold(true);
                    p.setFont(rankFont);
                    p.setPen(i == 0 ? gold : (i < 3 ? accent : secondaryText));
                    p.drawText(QRectF(marginX + 12, y, 56, cardH), Qt::AlignCenter,
                               QStringLiteral("#%1").arg(i + 1));

                    // Album Art Thumbnail (64x64)
                    const QRectF artRect(marginX + 76, y + 12, 64, 64);
                    QPainterPath artClip;
                    artClip.addRoundedRect(artRect, 10, 10);
                    p.save();
                    p.setClipPath(artClip);
                    if (i < covers_.size() && !covers_[i].isNull()) {
                        const QImage thumb = recap_detail::cropCover(covers_[i], 64, 64);
                        p.drawImage(artRect.topLeft(), thumb);
                    } else {
                        p.fillRect(artRect, lightText ? QColor(255, 255, 255, 30) : QColor(0, 0, 0, 35));
                        p.setPen(secondaryText);
                        QFont nf = p.font();
                        nf.setPixelSize(28);
                        p.setFont(nf);
                        p.drawText(artRect, Qt::AlignCenter, QStringLiteral("♫"));
                    }
                    p.restore();

                    // Play Count Pill
                    const QString playText = (e.plays == 1) ? QStringLiteral("1 play")
                    : QStringLiteral("%1 plays").arg(e.plays);
                    QFont badgeFont = p.font();
                    badgeFont.setPixelSize(18);
                    badgeFont.setBold(true);
                    p.setFont(badgeFont);
                    const int badgeW = std::max(108, QFontMetrics(badgeFont).horizontalAdvance(playText) + 30);
                    const QRectF badgeRect(marginX + cardW - badgeW - 20, y + 25, badgeW, 38);
                    QPainterPath badgePath;
                    badgePath.addRoundedRect(badgeRect, 19, 19);
                    p.fillPath(badgePath, i == 0 ? QColor(gold.red(), gold.green(), gold.blue(), 46)
                    : QColor(accent.red(), accent.green(), accent.blue(), 44));
                    p.setPen(i == 0 ? gold : primaryText);
                    p.drawText(badgeRect, Qt::AlignCenter, playText);

                    // Title & Artist
                    const int textX = marginX + 158;
                    const int textW = static_cast<int>(badgeRect.left()) - textX - 18;

                    QFont tf = p.font();
                    tf.setPixelSize(22);
                    tf.setBold(true);
                    p.setFont(tf);
                    p.setPen(primaryText);
                    const QString elidedTitle = QFontMetrics(tf).elidedText(e.title, Qt::ElideRight, textW);
                    p.drawText(QRect(textX, y + 16, textW, 30), Qt::AlignLeft | Qt::AlignVCenter, elidedTitle);

                    QFont af = p.font();
                    af.setPixelSize(17);
                    af.setBold(false);
                    p.setFont(af);
                    p.setPen(secondaryText);
                    const QString elidedArtist = QFontMetrics(af).elidedText(e.artist, Qt::ElideRight, textW);
                    p.drawText(QRect(textX, y + 48, textW, 24), Qt::AlignLeft | Qt::AlignVCenter, elidedArtist);
                }
            }

            // Footer
            QFont footFont = p.font();
            footFont.setPixelSize(18);
            footFont.setBold(false);
            p.setFont(footFont);
            QColor footColor = primaryText;
            footColor.setAlpha(135);
            p.setPen(footColor);
            p.drawText(QRect(60, H - 56, W - 120, 30), Qt::AlignCenter,
                       QStringLiteral("X.Otic : StereOZ • v%1").arg(QCoreApplication::applicationVersion()));

            p.end();
            cardImage_ = img;
            previewLabel_->setPixmap(QPixmap::fromImage(cardImage_).scaled(
                previewLabel_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }

        RecapConfig cfg_;
        std::function<void(const RecapConfig &)> onConfigChanged_;
        QVector<RecapEntry> entries_;
        QVector<QImage> covers_;
        QString monthLabel_;
        QString exportFileBase_;
        QImage cardImage_;

        QLabel *previewLabel_ = nullptr;
        QComboBox *bgCombo_ = nullptr;
        QPushButton *colorBtn_ = nullptr;
    };

} // namespace stereoz
