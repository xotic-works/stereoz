#pragma once

#include "stats_store.hpp"
#include "types.hpp"

#include <QComboBox>
#include <QDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRandomGenerator>
#include <QVBoxLayout>
#include <QVector>
#include <algorithm>

namespace stereoz {

    class SmartPlaylistDialog : public QDialog {
    public:
        SmartPlaylistDialog(const QVector<TrackInfo> &library,
                            const StatsStore &stats,
                            const TrackInfo *seedTrack,
                            QWidget *parent = nullptr)
        : QDialog(parent), library_(library), stats_(stats), seed_(seedTrack) {
            setWindowTitle(QStringLiteral("Smart Playlists & Auto-Mix Radio"));
            resize(560, 440);

            auto *root = new QVBoxLayout(this);

            auto *top = new QHBoxLayout();
            top->addWidget(new QLabel(QStringLiteral("Rule:"), this));
            ruleCombo_ = new QComboBox(this);
            ruleCombo_->addItem(QStringLiteral("Most Played This Month"));
            ruleCombo_->addItem(QStringLiteral("Auto-Mix Radio (From Current Track)"));
            ruleCombo_->addItem(QStringLiteral("Lossless Only (FLAC / WAV / WV / APE)"));
            ruleCombo_->addItem(QStringLiteral("Missing Lyrics (Need .lrc)"));
            ruleCombo_->addItem(QStringLiteral("Synced Lyrics Only"));
            top->addWidget(ruleCombo_, 1);
            root->addLayout(top);

            previewList_ = new QListWidget(this);
            previewList_->setAlternatingRowColors(true);
            root->addWidget(previewList_, 1);

            countLabel_ = new QLabel(this);
            root->addWidget(countLabel_);

            auto *btns = new QHBoxLayout();
            auto *playBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start")),
                                            QStringLiteral("Load into Queue & Play"), this);
            auto *closeBtn = new QPushButton(QStringLiteral("Close"), this);
            btns->addStretch();
            btns->addWidget(playBtn);
            btns->addWidget(closeBtn);
            root->addLayout(btns);

            connect(ruleCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { rebuild(); });
            connect(playBtn, &QPushButton::clicked, this, [this]() {
                if (!resultQueue_.isEmpty()) accept();
            });
                connect(closeBtn, &QPushButton::clicked, this, &QDialog::reject);

                rebuild();
        }

        const QVector<TrackInfo> &resultQueue() const { return resultQueue_; }

    private:
        void rebuild() {
            resultQueue_.clear();
            const int rule = ruleCombo_->currentIndex();

            if (rule == 0) {
                const auto top = stats_.topTracksForMonth(StatsStore::currentYearMonth(), 50);
                for (const auto &e : top) {
                    for (const auto &t : library_) {
                        if (t.filePath == e.filePath) {
                            resultQueue_.push_back(t);
                            break;
                        }
                    }
                }
            } else if (rule == 1) {
                if (seed_) {
                    resultQueue_.push_back(*seed_);
                    QVector<TrackInfo> sameArtist, others;
                    for (const auto &t : library_) {
                        if (t.filePath == seed_->filePath || t.hasError) continue;
                        if (!seed_->artist.isEmpty() && t.artist.compare(seed_->artist, Qt::CaseInsensitive) == 0) {
                            sameArtist.push_back(t);
                        } else {
                            others.push_back(t);
                        }
                    }
                    std::shuffle(sameArtist.begin(), sameArtist.end(), *QRandomGenerator::global());
                    std::shuffle(others.begin(), others.end(), *QRandomGenerator::global());
                    for (const auto &t : sameArtist) resultQueue_.push_back(t);
                    const int extra = std::min<int>(20, others.size());
                    for (int i = 0; i < extra; ++i) resultQueue_.push_back(others[i]);
                }
            } else if (rule == 2) {
                for (const auto &t : library_) {
                    const QString ext = QFileInfo(t.filePath).suffix().toLower();
                    if (ext == QStringLiteral("flac") || ext == QStringLiteral("wav") ||
                        ext == QStringLiteral("wv") || ext == QStringLiteral("ape")) {
                        resultQueue_.push_back(t);
                        }
                }
            } else if (rule == 3) {
                for (const auto &t : library_) {
                    if (!t.hasLyrics && !t.hasError) resultQueue_.push_back(t);
                }
            } else if (rule == 4) {
                for (const auto &t : library_) {
                    if (t.hasLyrics && t.lyricsSynced) resultQueue_.push_back(t);
                }
            }

            previewList_->clear();
            for (const auto &t : resultQueue_) {
                previewList_->addItem(QStringLiteral("%1 — %2").arg(t.displayTitle(), t.displayArtist()));
            }
            countLabel_->setText(QStringLiteral("%1 matching tracks").arg(resultQueue_.size()));
        }

        QVector<TrackInfo> library_;
        const StatsStore &stats_;
        const TrackInfo *seed_ = nullptr;
        QVector<TrackInfo> resultQueue_;

        QComboBox *ruleCombo_ = nullptr;
        QListWidget *previewList_ = nullptr;
        QLabel *countLabel_ = nullptr;
    };

} // namespace stereoz
