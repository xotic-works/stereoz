#pragma once

#include "app_icon.hpp"
#include "metadata.hpp"
#include "types.hpp"

#include <QAudioOutput>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMediaPlayer>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSlider>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QVector>
#include <algorithm>

#include <taglib/taglib.h>
#include <taglib/mpegfile.h>
#include <taglib/id3v2tag.h>
#include <taglib/unsynchronizedlyricsframe.h>
#include <taglib/synchronizedlyricsframe.h>
#include <taglib/flacfile.h>
#include <taglib/xiphcomment.h>
#include <taglib/vorbisfile.h>
#include <taglib/opusfile.h>
#include <taglib/mp4file.h>
#include <taglib/mp4tag.h>
#include <taglib/mp4item.h>

namespace stereoz {

    class LyricsEditorDialog : public QDialog {
    public:
        LyricsEditorDialog(const TrackInfo &track,
                           const TrackMediaDetails &currentDetails,
                           QWidget *parent = nullptr)
        : QDialog(parent), filePath_(track.filePath) {
            setWindowTitle(QStringLiteral("Lyrics Editor — %1").arg(track.displayTitle()));
            setWindowIcon(makeAppIcon());
            resize(760, 620);

            player_ = new QMediaPlayer(this);
            audioOutput_ = new QAudioOutput(this);
            audioOutput_->setVolume(0.85f);
            player_->setAudioOutput(audioOutput_);
            player_->setSource(QUrl::fromLocalFile(filePath_));

            auto *root = new QVBoxLayout(this);
            root->setContentsMargins(12, 12, 12, 12);
            root->setSpacing(10);

            auto *infoLbl = new QLabel(
                QStringLiteral("<b>%1</b> — %2  <span style='opacity:0.7;'>(%3)</span>")
                .arg(track.displayTitle().toHtmlEscaped(),
                     track.displayArtist().toHtmlEscaped(),
                     QFileInfo(filePath_).fileName().toHtmlEscaped()),
                                       this);
            root->addWidget(infoLbl);

            tabs_ = new QTabWidget(this);

            // ---- Tab 1: Simple Lyrics ----
            auto *simpleTab = new QWidget(tabs_);
            auto *simpleLay = new QVBoxLayout(simpleTab);
            simpleLay->setContentsMargins(8, 8, 8, 8);
            simpleLay->setSpacing(6);

            auto *simpleHint = new QLabel(
                QStringLiteral("Write, paste, or edit lyrics below (including raw .lrc lines with [mm:ss.xx]). "
                "Timestamps are automatically extracted on save & sync so Lyricist Mode always shows pure lyrics."),
                simpleTab);
            simpleHint->setWordWrap(true);
            simpleHint->setEnabled(false);
            simpleLay->addWidget(simpleHint);

            simpleEdit_ = new QPlainTextEdit(simpleTab);
            QFont ef = simpleEdit_->font();
            ef.setPointSize(ef.pointSize() + 1);
            simpleEdit_->setFont(ef);
            simpleEdit_->setPlaceholderText(QStringLiteral("Paste or type lyrics (or raw .lrc) here..."));
            simpleLay->addWidget(simpleEdit_, 1);

            tabs_->addTab(simpleTab, QStringLiteral("Simple Lyrics"));

            // ---- Tab 2: Synchronized Lyrics ----
            auto *syncTab = new QWidget(tabs_);
            auto *syncLay = new QVBoxLayout(syncTab);
            syncLay->setContentsMargins(8, 8, 8, 8);
            syncLay->setSpacing(8);

            syncTable_ = new QTableWidget(0, 2, syncTab);
            syncTable_->setHorizontalHeaderLabels({QStringLiteral("Time"), QStringLiteral("Lyric Line")});
            syncTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
            syncTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
            syncTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
            syncTable_->setSelectionMode(QAbstractItemView::SingleSelection);
            syncTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
            syncTable_->setAlternatingRowColors(true);
            syncTable_->verticalHeader()->setDefaultSectionSize(26);
            syncLay->addWidget(syncTable_, 1);

            auto *stampRow = new QHBoxLayout();
            stampBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("chronometer")),
                                        QStringLiteral("Stamp Time && Next"), syncTab);
            clearStampBtn_ = new QPushButton(QStringLiteral("Clear Time"), syncTab);
            clearAllBtn_ = new QPushButton(QStringLiteral("Clear All"), syncTab);
            jumpBtn_ = new QPushButton(QStringLiteral("Seek to Row"), syncTab);

            stampRow->addWidget(stampBtn_);
            stampRow->addWidget(clearStampBtn_);
            stampRow->addWidget(jumpBtn_);
            stampRow->addStretch();
            stampRow->addWidget(clearAllBtn_);
            syncLay->addLayout(stampRow);

            // Separate player inside Synchronized Lyrics tab
            auto *playerFrame = new QFrame(syncTab);
            playerFrame->setFrameShape(QFrame::StyledPanel);
            auto *pLay = new QVBoxLayout(playerFrame);
            pLay->setContentsMargins(10, 8, 10, 8);
            pLay->setSpacing(6);

            auto *seekRow = new QHBoxLayout();
            curTimeLbl_ = new QLabel(QStringLiteral("00:00.00"), playerFrame);
            totTimeLbl_ = new QLabel(QStringLiteral("00:00.00"), playerFrame);
            seekSlider_ = new QSlider(Qt::Horizontal, playerFrame);
            seekSlider_->setRange(0, 0);
            seekRow->addWidget(curTimeLbl_);
            seekRow->addWidget(seekSlider_, 1);
            seekRow->addWidget(totTimeLbl_);
            pLay->addLayout(seekRow);

            auto *ctrlRow = new QHBoxLayout();
            rewindBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-seek-backward")),
                                         QStringLiteral("-5s"), playerFrame);
            playBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start"),
                                                        style()->standardIcon(QStyle::SP_MediaPlay)),
                                       QStringLiteral("Play"), playerFrame);
            forwardBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-seek-forward")),
                QStringLiteral("+5s"), playerFrame);
            ctrlRow->addStretch();
            ctrlRow->addWidget(rewindBtn_);
            ctrlRow->addWidget(playBtn_);
            ctrlRow->addWidget(forwardBtn_);
            ctrlRow->addStretch();
            pLay->addLayout(ctrlRow);

            syncLay->addWidget(playerFrame);
            tabs_->addTab(syncTab, QStringLiteral("Synchronized Lyrics"));

            root->addWidget(tabs_, 1);

            // Bottom options + Save / Apply
            auto *bottomRow = new QHBoxLayout();
            sidecarCheck_ = new QCheckBox(QStringLiteral("Also update sidecar .lrc/.txt file"), this);
            sidecarCheck_->setChecked(true);
            bottomRow->addWidget(sidecarCheck_);
            bottomRow->addStretch();

            auto *bb = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
            bb->button(QDialogButtonBox::Save)->setText(QStringLiteral("Save / Apply"));
            bottomRow->addWidget(bb);
            root->addLayout(bottomRow);

            // Load initial lyrics
            loadInitialLyrics(currentDetails);

            // Signals
            connect(tabs_, &QTabWidget::currentChanged, this, [this](int idx) {
                if (idx == 1) syncRowsFromSimpleText();
            });

                connect(player_, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState st) {
                    const bool playing = (st == QMediaPlayer::PlayingState);
                    playBtn_->setText(playing ? QStringLiteral("Pause") : QStringLiteral("Play"));
                    playBtn_->setIcon(QIcon::fromTheme(playing ? QStringLiteral("media-playback-pause")
                    : QStringLiteral("media-playback-start"),
                                                       style()->standardIcon(playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay)));
                });
                connect(player_, &QMediaPlayer::positionChanged, this, [this](qint64 posMs) {
                    if (!seeking_) seekSlider_->setValue(static_cast<int>(posMs));
                    curTimeLbl_->setText(formatStamp(posMs));
                });
                connect(player_, &QMediaPlayer::durationChanged, this, [this](qint64 durMs) {
                    seekSlider_->setRange(0, static_cast<int>(durMs));
                    totTimeLbl_->setText(formatStamp(durMs));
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
                    connect(rewindBtn_, &QPushButton::clicked, this, [this]() {
                        player_->setPosition(std::max<qint64>(0, player_->position() - 5000));
                    });
                    connect(forwardBtn_, &QPushButton::clicked, this, [this]() {
                        player_->setPosition(std::min<qint64>(player_->duration(), player_->position() + 5000));
                    });

                    connect(stampBtn_, &QPushButton::clicked, this, [this]() { stampCurrentRow(); });
                    connect(clearStampBtn_, &QPushButton::clicked, this, [this]() {
                        const int r = syncTable_->currentRow();
                        if (r < 0 || r >= rowTimestamps_.size()) return;
                        rowTimestamps_[r] = -1;
                        syncTable_->item(r, 0)->setText(QStringLiteral("--:--.--"));
                    });
                    connect(clearAllBtn_, &QPushButton::clicked, this, [this]() {
                        for (int r = 0; r < rowTimestamps_.size(); ++r) {
                            rowTimestamps_[r] = -1;
                            if (auto *it = syncTable_->item(r, 0)) it->setText(QStringLiteral("--:--.--"));
                        }
                    });
                    connect(jumpBtn_, &QPushButton::clicked, this, [this]() {
                        const int r = syncTable_->currentRow();
                        if (r >= 0 && r < rowTimestamps_.size() && rowTimestamps_[r] >= 0) {
                            player_->setPosition(rowTimestamps_[r]);
                        }
                    });
                    connect(syncTable_, &QTableWidget::cellDoubleClicked, this, [this](int r, int) {
                        if (r >= 0 && r < rowTimestamps_.size() && rowTimestamps_[r] >= 0) {
                            player_->setPosition(rowTimestamps_[r]);
                        }
                    });

                    connect(bb, &QDialogButtonBox::accepted, this, [this]() {
                        if (saveAll()) accept();
                    });
                        connect(bb, &QDialogButtonBox::rejected, this, [this]() {
                            player_->stop();
                            reject();
                        });
        }

        ~LyricsEditorDialog() override {
            if (player_) player_->stop();
        }

    private:
        static QString formatStamp(qint64 ms) {
            if (ms < 0) return QStringLiteral("--:--.--");
            const qint64 mins = ms / 60000;
            const qint64 secs = (ms % 60000) / 1000;
            const qint64 cs = (ms % 1000) / 10;
            return QStringLiteral("%1:%2.%3")
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'))
            .arg(cs, 2, 10, QLatin1Char('0'));
        }

        // Detects and strips inline LRC timestamp prefixes like [01:23.45], [1:02.345], [00:15]
        static bool extractLrcTimestamp(const QString &rawLine, qint64 &outMs, QString &outPureText) {
            static const QRegularExpression kLrcLineRe(
                QStringLiteral("^\\s*\\[(\\d{1,3}):(\\d{2})(?:[\\.:](\\d{1,3}))?\\]\\s*(.*)$"));
            const auto m = kLrcLineRe.match(rawLine);
            if (!m.hasMatch()) {
                outMs = -1;
                outPureText = rawLine;
                return false;
            }
            const qint64 mins = m.captured(1).toLongLong();
            const qint64 secs = m.captured(2).toLongLong();
            const QString fracStr = m.captured(3);
            qint64 msPart = 0;
            if (fracStr.length() == 1) msPart = fracStr.toLongLong() * 100;
            else if (fracStr.length() == 2) msPart = fracStr.toLongLong() * 10;
            else if (fracStr.length() == 3) msPart = fracStr.toLongLong();

            outMs = (mins * 60 + secs) * 1000 + msPart;
            outPureText = m.captured(4);
            return true;
        }

        // Checks LRC metadata tags like [ar:...], [ti:...], [al:...], [by:...], [offset:...]
        static bool isLrcMetaTag(const QString &rawLine) {
            static const QRegularExpression kMetaRe(
                QStringLiteral("^\\s*\\[(ar|ti|al|au|lr|length|by|offset|re|ve):.*\\]\\s*$"),
                                                    QRegularExpression::CaseInsensitiveOption);
            return kMetaRe.match(rawLine).hasMatch();
        }

        void loadInitialLyrics(const TrackMediaDetails &details) {
            if (details.isSynced && !details.syncedLines.isEmpty()) {
                QStringList pureLines;
                rowTimestamps_.clear();
                pureLines.reserve(details.syncedLines.size());
                rowTimestamps_.reserve(details.syncedLines.size());
                for (const auto &ln : details.syncedLines) {
                    pureLines.push_back(ln.text);
                    rowTimestamps_.push_back(ln.timeMs);
                }
                simpleEdit_->setPlainText(pureLines.join(QLatin1Char('\n')));
                rebuildSyncTable(pureLines);
            } else if (!details.plainLyrics.isEmpty()) {
                const QStringList rawLines = details.plainLyrics.split(QLatin1Char('\n'));
                QStringList pureLines;
                rowTimestamps_.clear();
                for (const QString &raw : rawLines) {
                    if (isLrcMetaTag(raw)) continue;
                    qint64 ts = -1;
                    QString pure;
                    extractLrcTimestamp(raw, ts, pure);
                    pureLines.push_back(pure);
                    rowTimestamps_.push_back(ts);
                }
                simpleEdit_->setPlainText(pureLines.join(QLatin1Char('\n')));
                rebuildSyncTable(pureLines);
            }
        }

        QStringList syncRowsFromSimpleText() {
            const QStringList rawLines = simpleEdit_->toPlainText().split(QLatin1Char('\n'));
            QStringList pureLines;
            QVector<qint64> nextTs;
            pureLines.reserve(rawLines.size());
            nextTs.reserve(rawLines.size());

            for (int i = 0; i < rawLines.size(); ++i) {
                if (isLrcMetaTag(rawLines[i])) continue;
                qint64 parsedTs = -1;
                QString pure;
                const bool hasInlineTs = extractLrcTimestamp(rawLines[i], parsedTs, pure);
                pureLines.push_back(pure);

                if (hasInlineTs) {
                    nextTs.push_back(parsedTs);
                } else if (i < rowTimestamps_.size()) {
                    nextTs.push_back(rowTimestamps_[i]);
                } else {
                    nextTs.push_back(-1);
                }
            }

            rowTimestamps_ = std::move(nextTs);
            rebuildSyncTable(pureLines);
            return pureLines;
        }

        void rebuildSyncTable(const QStringList &lines) {
            const int prevRow = syncTable_->currentRow();
            syncTable_->setRowCount(lines.size());
            for (int i = 0; i < lines.size(); ++i) {
                const qint64 ts = (i < rowTimestamps_.size()) ? rowTimestamps_[i] : -1;
                auto *tItem = new QTableWidgetItem(formatStamp(ts));
                tItem->setTextAlignment(Qt::AlignCenter);
                const QString disp = lines[i].isEmpty() ? QStringLiteral(" ") : lines[i];
                auto *lItem = new QTableWidgetItem(disp);
                syncTable_->setItem(i, 0, tItem);
                syncTable_->setItem(i, 1, lItem);
            }
            if (lines.size() > 0) {
                syncTable_->selectRow(std::clamp(prevRow >= 0 ? prevRow : 0, 0, static_cast<int>(lines.size() - 1)));
            }
        }

        void stampCurrentRow() {
            const int r = syncTable_->currentRow();
            if (r < 0 || r >= rowTimestamps_.size()) return;
            const qint64 pos = std::max<qint64>(0, player_->position());
            rowTimestamps_[r] = pos;
            syncTable_->item(r, 0)->setText(formatStamp(pos));
            if (r + 1 < syncTable_->rowCount()) {
                syncTable_->selectRow(r + 1);
                syncTable_->scrollToItem(syncTable_->item(r + 1, 0));
            }
        }

        bool saveAll() {
            player_->stop();
            // Extract any inline timestamps from Simple Lyrics and keep pure lyric text separate
            const QStringList pureLines = syncRowsFromSimpleText();
            const QString purePlainText = pureLines.join(QLatin1Char('\n'));

            bool hasAnyTimestamp = false;
            for (qint64 ts : rowTimestamps_) {
                if (ts >= 0) {
                    hasAnyTimestamp = true;
                    break;
                }
            }

            QString lrcOut;
            if (hasAnyTimestamp) {
                QStringList lrcLines;
                for (int i = 0; i < pureLines.size(); ++i) {
                    const qint64 ts = (i < rowTimestamps_.size()) ? rowTimestamps_[i] : -1;
                    if (ts >= 0) {
                        lrcLines.push_back(QStringLiteral("[%1]%2").arg(formatStamp(ts), pureLines[i]));
                    } else {
                        lrcLines.push_back(pureLines[i]);
                    }
                }
                lrcOut = lrcLines.join(QLatin1Char('\n'));
            }

            const bool embeddedOk = embedIntoAudioFile(purePlainText, lrcOut, pureLines, hasAnyTimestamp);
            if (sidecarCheck_->isChecked()) {
                if (hasAnyTimestamp) {
                    metadata::saveSidecarLyrics(filePath_, lrcOut, true);
                } else {
                    metadata::saveSidecarLyrics(filePath_, purePlainText, false);
                }
            }

            if (!embeddedOk) {
                QMessageBox::warning(
                    this, QStringLiteral("Lyrics Editor"),
                                     QStringLiteral("Could not embed lyrics into this audio format.\nSidecar file was updated if checked."));
                return sidecarCheck_->isChecked();
            }
            return true;
        }

        bool embedIntoAudioFile(const QString &purePlainText,
                                const QString &lrcText,
                                const QStringList &pureLines,
                                bool hasSynced) {
            const QString ext = QFileInfo(filePath_).suffix().toLower();
            const QByteArray encoded = QFile::encodeName(filePath_);

            if (ext == QStringLiteral("mp3")) {
                TagLib::MPEG::File f(encoded.constData(), false);
                auto *id3 = f.ID3v2Tag(true);
                if (!id3) return false;

                auto oldUslt = id3->frameList("USLT");
                for (auto *fr : oldUslt) id3->removeFrame(fr, true);
                auto oldSylt = id3->frameList("SYLT");
                for (auto *fr : oldSylt) id3->removeFrame(fr, true);

                // Plain USLT always stores pure lyrics without timestamps
                auto *uslt = new TagLib::ID3v2::UnsynchronizedLyricsFrame(TagLib::String::UTF8);
                uslt->setLanguage("eng");
                uslt->setText(TagLib::String(purePlainText.toUtf8().constData(), TagLib::String::UTF8));
                id3->addFrame(uslt);

                if (hasSynced) {
                    auto *sylt = new TagLib::ID3v2::SynchronizedLyricsFrame(TagLib::String::UTF8);
                    sylt->setLanguage("eng");
                    sylt->setTimestampFormat(TagLib::ID3v2::SynchronizedLyricsFrame::AbsoluteMilliseconds);
                    sylt->setType(TagLib::ID3v2::SynchronizedLyricsFrame::Lyrics);
                    TagLib::ID3v2::SynchronizedLyricsFrame::SynchedTextList list;
                    for (int i = 0; i < pureLines.size(); ++i) {
                        const qint64 ts = (i < rowTimestamps_.size()) ? rowTimestamps_[i] : -1;
                        if (ts < 0) continue;
                        list.append(TagLib::ID3v2::SynchronizedLyricsFrame::SynchedText(
                            static_cast<unsigned int>(ts),
                                                                                        TagLib::String(pureLines[i].toUtf8().constData(), TagLib::String::UTF8)));
                    }
                    sylt->setSynchedText(list);
                    id3->addFrame(sylt);
                }
                return f.save();
            }

            if (ext == QStringLiteral("flac")) {
                TagLib::FLAC::File f(encoded.constData(), false);
                auto *xiph = f.xiphComment(true);
                if (!xiph) return false;
                xiph->addField("LYRICS", TagLib::String(purePlainText.toUtf8().constData(), TagLib::String::UTF8), true);
                if (hasSynced) {
                    xiph->addField("SYNCEDLYRICS", TagLib::String(lrcText.toUtf8().constData(), TagLib::String::UTF8), true);
                } else {
                    xiph->removeFields("SYNCEDLYRICS");
                }
                return f.save();
            }

            if (ext == QStringLiteral("ogg")) {
                TagLib::Ogg::Vorbis::File f(encoded.constData(), false);
                auto *xiph = f.tag();
                if (!xiph) return false;
                xiph->addField("LYRICS", TagLib::String(purePlainText.toUtf8().constData(), TagLib::String::UTF8), true);
                if (hasSynced) {
                    xiph->addField("SYNCEDLYRICS", TagLib::String(lrcText.toUtf8().constData(), TagLib::String::UTF8), true);
                } else {
                    xiph->removeFields("SYNCEDLYRICS");
                }
                return f.save();
            }

            if (ext == QStringLiteral("opus")) {
                TagLib::Ogg::Opus::File f(encoded.constData(), false);
                auto *xiph = f.tag();
                if (!xiph) return false;
                xiph->addField("LYRICS", TagLib::String(purePlainText.toUtf8().constData(), TagLib::String::UTF8), true);
                if (hasSynced) {
                    xiph->addField("SYNCEDLYRICS", TagLib::String(lrcText.toUtf8().constData(), TagLib::String::UTF8), true);
                } else {
                    xiph->removeFields("SYNCEDLYRICS");
                }
                return f.save();
            }

            if (ext == QStringLiteral("m4a") || ext == QStringLiteral("mp4")) {
                TagLib::MP4::File f(encoded.constData(), false);
                auto *mp4Tag = f.tag();
                if (!mp4Tag) return false;
                const QString payload = hasSynced ? lrcText : purePlainText;
                const char *kLyrAtom = "\xC2\xA9lyr";
                TagLib::StringList sl;
                sl.append(TagLib::String(payload.toUtf8().constData(), TagLib::String::UTF8));
                mp4Tag->setItem(kLyrAtom, TagLib::MP4::Item(sl));
                return f.save();
            }

            return false;
                                }

                                QString filePath_;
                                QVector<qint64> rowTimestamps_;
                                bool seeking_ = false;

                                QTabWidget *tabs_ = nullptr;
                                QPlainTextEdit *simpleEdit_ = nullptr;
                                QTableWidget *syncTable_ = nullptr;
                                QPushButton *stampBtn_ = nullptr;
                                QPushButton *clearStampBtn_ = nullptr;
                                QPushButton *clearAllBtn_ = nullptr;
                                QPushButton *jumpBtn_ = nullptr;
                                QCheckBox *sidecarCheck_ = nullptr;

                                QMediaPlayer *player_ = nullptr;
                                QAudioOutput *audioOutput_ = nullptr;
                                QSlider *seekSlider_ = nullptr;
                                QLabel *curTimeLbl_ = nullptr;
                                QLabel *totTimeLbl_ = nullptr;
                                QPushButton *rewindBtn_ = nullptr;
                                QPushButton *playBtn_ = nullptr;
                                QPushButton *forwardBtn_ = nullptr;
    };

} // namespace stereoz
