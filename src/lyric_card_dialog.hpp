#pragma once

#include "app_icon.hpp"
#include "recap_dialog.hpp"
#include "types.hpp"

#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace stereoz {

    class LyricCardDialog : public QDialog {
    public:
        LyricCardDialog(const TrackInfo &track, const TrackMediaDetails &details, QWidget *parent = nullptr)
        : QDialog(parent), track_(track), cover_(details.coverArt) {
            setWindowTitle(QStringLiteral("Lyric Card Studio"));
            setWindowIcon(makeAppIcon());
            resize(760, 560);

            auto *root = new QHBoxLayout(this);
            root->setContentsMargins(12, 12, 12, 12);
            root->setSpacing(14);

            // Left: Line picker
            auto *left = new QVBoxLayout();
            left->addWidget(new QLabel(QStringLiteral("<b>Pick Lyrics Lines (Ctrl/Shift for multi-select)</b>"), this));
            lineList_ = new QListWidget(this);
            lineList_->setSelectionMode(QAbstractItemView::ExtendedSelection);

            if (details.isSynced) {
                for (const auto &ln : details.syncedLines) {
                    if (!ln.text.trimmed().isEmpty()) lineList_->addItem(ln.text.trimmed());
                }
            } else {
                for (const QString &ln : details.plainLyrics.split(QLatin1Char('\n'))) {
                    if (!ln.trimmed().isEmpty()) lineList_->addItem(ln.trimmed());
                }
            }
            if (lineList_->count() == 0) {
                lineList_->addItem(QStringLiteral("No lyrics loaded for this track."));
            } else {
                for (int i = 0; i < std::min(3, lineList_->count()); ++i) {
                    lineList_->item(i)->setSelected(true);
                }
            }
            left->addWidget(lineList_, 1);

            auto *ctrl = new QHBoxLayout();
            ratioCombo_ = new QComboBox(this);
            ratioCombo_->addItem(QStringLiteral("1:1 Square (1080×1080)"));
            ratioCombo_->addItem(QStringLiteral("9:16 Story (1080×1920)"));
            bgCombo_ = new QComboBox(this);
            bgCombo_->addItem(QStringLiteral("Follow Album Art"));
            bgCombo_->addItem(QStringLiteral("Custom Color"));
            colorBtn_ = new QPushButton(QStringLiteral("Color..."), this);
            ctrl->addWidget(ratioCombo_);
            ctrl->addWidget(bgCombo_);
            ctrl->addWidget(colorBtn_);
            left->addLayout(ctrl);

            auto *actions = new QHBoxLayout();
            auto *exportBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save-as")), QStringLiteral("Export PNG..."), this);
            auto *shareBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("kdeconnect"), QIcon::fromTheme(QStringLiteral("document-share"))),
                                             QStringLiteral("KDE Connect"), this);
            auto *closeBtn = new QPushButton(QStringLiteral("Close"), this);
            actions->addWidget(exportBtn);
            actions->addWidget(shareBtn);
            actions->addStretch();
            actions->addWidget(closeBtn);
            left->addLayout(actions);

            root->addLayout(left, 1);

            // Right: Live preview
            previewLabel_ = new QLabel(this);
            previewLabel_->setFixedSize(320, 480);
            previewLabel_->setAlignment(Qt::AlignCenter);
            root->addWidget(previewLabel_, 0, Qt::AlignCenter);

            connect(lineList_, &QListWidget::itemSelectionChanged, this, &LyricCardDialog::rebuildCard);
            connect(ratioCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { rebuildCard(); });
            connect(bgCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { rebuildCard(); });
            connect(colorBtn_, &QPushButton::clicked, this, [this]() {
                const QColor c = QColorDialog::getColor(customColor_, this, QStringLiteral("Card Background Color"));
                if (!c.isValid()) return;
                customColor_ = c;
                bgCombo_->setCurrentIndex(1);
                rebuildCard();
            });

            connect(exportBtn, &QPushButton::clicked, this, [this]() {
                const QString pics = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
                const QString base = QStringLiteral("StereOZ_LyricCard_%1.png").arg(track_.displayTitle().simplified().replace(QLatin1Char(' '), QLatin1Char('_')));
                QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export Lyric Card"), QDir(pics).filePath(base), QStringLiteral("PNG Image (*.png)"));
                if (path.isEmpty()) return;
                if (!path.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive)) path += QStringLiteral(".png");
                if (cardImage_.save(path, "PNG")) QMessageBox::information(this, QStringLiteral("Lyric Card"), QStringLiteral("Saved to %1").arg(path));
            });

                connect(shareBtn, &QPushButton::clicked, this, [this]() {
                    const QString cacheDir = QDir::home().filePath(QStringLiteral(".cache/xotic-stereoz"));
                    QDir().mkpath(cacheDir);
                    const QString tempPath = QDir(cacheDir).filePath(QStringLiteral("StereOZ_LyricCard.png"));
                    if (cardImage_.save(tempPath, "PNG")) {
                        const QString err = recap_detail::shareViaKdeConnect(this, tempPath);
                        if (!err.isEmpty()) QMessageBox::warning(this, QStringLiteral("KDE Connect"), err);
                    }
                });

                connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
                rebuildCard();
        }

    private:
        void rebuildCard() {
            const bool isStory = (ratioCombo_->currentIndex() == 1);
            const int W = 1080;
            const int H = isStory ? 1920 : 1080;

            QImage img(W, H, QImage::Format_ARGB32_Premultiplied);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.setRenderHint(QPainter::TextAntialiasing, true);

            bool lightText = true;
            if (bgCombo_->currentIndex() == 0 && !cover_.isNull()) {
                p.drawImage(0, 0, recap_detail::makeBlurredAmbientBg(cover_, W, H));
                p.fillRect(0, 0, W, H, QColor(12, 10, 18, 175));
            } else {
                QLinearGradient g(0, 0, 0, H);
                g.setColorAt(0.0, customColor_.lighter(118));
                g.setColorAt(1.0, customColor_.darker(128));
                p.fillRect(0, 0, W, H, g);
                const double lum = 0.299 * customColor_.redF() + 0.587 * customColor_.greenF() + 0.114 * customColor_.blueF();
                lightText = (lum <= 0.58);
            }

            const QColor fg = lightText ? QColor(246, 243, 252) : QColor(24, 21, 30);
            QColor sub = fg;
            sub.setAlpha(185);

            QStringList chosen;
            for (int i = 0; i < lineList_->count(); ++i) {
                if (lineList_->item(i)->isSelected()) chosen.push_back(lineList_->item(i)->text());
            }
            const QString quote = chosen.isEmpty() ? QStringLiteral("♪") : chosen.join(QLatin1Char('\n'));

            // Card container
            const int padX = 88;
            const int cardY = isStory ? 460 : 130;
            const int cardH = isStory ? 1000 : 820;
            const QRectF cardRect(padX, cardY, W - padX * 2, cardH);
            QPainterPath cp;
            cp.addRoundedRect(cardRect, 36, 36);
            p.fillPath(cp, lightText ? QColor(255, 255, 255, 26) : QColor(0, 0, 0, 22));
            p.setPen(QPen(lightText ? QColor(255, 255, 255, 42) : QColor(0, 0, 0, 32), 2));
            p.drawPath(cp);

            // Header: cover + title + artist
            const int artSize = 112;
            const QRectF artRect(padX + 56, cardY + 56, artSize, artSize);
            QPainterPath ac;
            ac.addRoundedRect(artRect, 18, 18);
            p.save();
            p.setClipPath(ac);
            if (!cover_.isNull()) p.drawImage(artRect.topLeft(), recap_detail::cropCover(cover_, artSize, artSize));
            else p.fillRect(artRect, QColor(0x93, 0x5c, 0xd8, 120));
            p.restore();

            QFont tf = p.font();
            tf.setPixelSize(34);
            tf.setBold(true);
            p.setFont(tf);
            p.setPen(fg);
            p.drawText(QRect(padX + 190, cardY + 66, W - padX * 2 - 240, 44), Qt::AlignLeft | Qt::AlignVCenter,
                       QFontMetrics(tf).elidedText(track_.displayTitle(), Qt::ElideRight, W - padX * 2 - 240));

            QFont af = p.font();
            af.setPixelSize(24);
            af.setBold(false);
            p.setFont(af);
            p.setPen(sub);
            p.drawText(QRect(padX + 190, cardY + 112, W - padX * 2 - 240, 36), Qt::AlignLeft | Qt::AlignVCenter,
                       QFontMetrics(af).elidedText(track_.displayArtist(), Qt::ElideRight, W - padX * 2 - 240));

            // Quote text
            QFont qf = p.font();
            qf.setPixelSize(chosen.size() > 4 ? 38 : 46);
            qf.setBold(true);
            p.setFont(qf);
            p.setPen(fg);
            p.drawText(QRectF(padX + 56, cardY + 210, W - padX * 2 - 112, cardH - 320),
                       Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, quote);

            // Footer watermark
            QFont ff = p.font();
            ff.setPixelSize(22);
            ff.setBold(false);
            p.setFont(ff);
            QColor fc = fg;
            fc.setAlpha(150);
            p.setPen(fc);
            p.drawText(QRectF(padX + 56, cardY + cardH - 80, W - padX * 2 - 112, 40),
                       Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("X.Otic : StereOZ"));

            p.end();
            cardImage_ = img;
            previewLabel_->setPixmap(QPixmap::fromImage(cardImage_).scaled(
                previewLabel_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }

        TrackInfo track_;
        QImage cover_;
        QColor customColor_ = QColor(QStringLiteral("#1a171d"));
        QImage cardImage_;

        QListWidget *lineList_ = nullptr;
        QComboBox *ratioCombo_ = nullptr;
        QComboBox *bgCombo_ = nullptr;
        QPushButton *colorBtn_ = nullptr;
        QLabel *previewLabel_ = nullptr;
    };

} // namespace stereoz
