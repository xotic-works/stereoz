#include "main_window.hpp"
#include "about_text.hpp"
#include "app_icon.hpp"
#include "metadata.hpp"
#include "music_cutter_dialog.hpp"
#include "music_downloader_dialog.hpp"

#include <QAction>
#include <QApplication>
#include <QAudio>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <utility>

namespace stereoz {
    namespace {

        QSettings makeAppSettings() {
            const QString path = QDir::home().filePath(QStringLiteral(".config/X.Otic/StereOZ.conf"));
            QDir().mkpath(QFileInfo(path).absolutePath());
            return QSettings(path, QSettings::IniFormat);
        }

        QPixmap makeMiniCover(const QImage &src, int size, const QColor &tint, int radius = 10) {
            QPixmap out(size, size);
            out.fill(Qt::transparent);
            QPainter p(&out);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            QPainterPath clip;
            clip.addRoundedRect(QRectF(0, 0, size, size), radius, radius);
            p.setClipPath(clip);
            if (!src.isNull()) {
                const QImage scaled = src.scaled(size, size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                p.drawImage(0, 0, scaled, (scaled.width() - size) / 2, (scaled.height() - size) / 2, size, size);
            } else {
                p.fillRect(0, 0, size, size, tint.darker(155));
                p.setPen(QColor(255, 255, 255, 180));
                QFont f = p.font();
                f.setPointSize(std::max(10, size / 3));
                p.setFont(f);
                p.drawText(QRect(0, 0, size, size), Qt::AlignCenter, QStringLiteral("♫"));
            }
            return out;
        }

    } // namespace

    MainWindow::MainWindow(const QString &initialDir, QWidget *parent) : QMainWindow(parent) {
        setWindowTitle(QStringLiteral("X.Otic : StereOZ"));
        setWindowIcon(makeAppIcon());
        resize(1120, 680);

        player_ = new QMediaPlayer(this);
        audioOutput_ = new QAudioOutput(this);
        player_->setAudioOutput(audioOutput_);

        standbyPlayer_ = new QMediaPlayer(this);
        standbyAudio_ = new QAudioOutput(this);
        standbyPlayer_->setAudioOutput(standbyAudio_);

        effectsEngine_ = new EffectsAudioEngine(this);

        mpris_ = new MprisService(this);
        mpris_->registerService();

        model_ = new TrackTableModel(this);
        proxy_ = new TrackFilterProxy(this);
        proxy_->setSourceModel(model_);

        buildUi();
        buildMenus();
        setupShortcuts();
        loadSettings();
        setupTrayIcon();

        hookDeckSignals(player_);
        hookDeckSignals(standbyPlayer_);
        hookEffectsEngineSignals();

        connect(mpris_, &MprisService::raiseRequested, this, [this]() { show(); raise(); activateWindow(); });
        connect(mpris_, &MprisService::quitRequested, this, [this]() {
            forceQuit_ = true;
            saveSession();
            saveSettings();
            QApplication::quit();
        });
        connect(mpris_, &MprisService::playRequested, this, [this]() { if (hasCurrentTrack_) playActive(); });
        connect(mpris_, &MprisService::pauseRequested, this, [this]() { pauseActive(); });
        connect(mpris_, &MprisService::playPauseRequested, this, &MainWindow::togglePlayPause);
        connect(mpris_, &MprisService::stopRequested, this, [this]() { stopActive(); });
        connect(mpris_, &MprisService::nextRequested, this, [this]() { playNext(false); });
        connect(mpris_, &MprisService::prevRequested, this, &MainWindow::playPrev);
        connect(mpris_, &MprisService::seekRequestedMs, this, [this](qint64 ms) { seekActiveMs(ms); });
        connect(mpris_, &MprisService::volumeChangeRequested, this, [this](double v) {
            volumeSlider_->setValue(qRound(std::clamp(v, 0.0, 1.0) * 100.0));
        });

        syncPollTimer_.setInterval(90);
        connect(&syncPollTimer_, &QTimer::timeout, this, [this]() {
            if (!isCurrentlyPlaying()) return;
            const qint64 posMs = currentPositionMs();
            const qint64 durMs = currentDurationMs();
            lyricistWidget_->setPosition(posMs, durMs);

            if (hasCurrentTrack_) {
                listenedMs_ += syncPollTimer_.interval();
                const qint64 thresholdMs = (durMs > 0)
                ? std::min<qint64>(30000, std::max<qint64>(5000, durMs / 2))
                : 20000;
                if (!playCountedForCurrent_ && listenedMs_ >= thresholdMs) {
                    playCountedForCurrent_ = true;
                    statsStore_.recordPlay(currentTrack_);
                    updateDetailTab();
                }
            }

            sessionSaveAccumMs_ += syncPollTimer_.interval();
            if (sessionSaveAccumMs_ >= 10000) {
                sessionSaveAccumMs_ = 0;
                saveSession();
            }
        });

        connect(&scanWatcher_, &QFutureWatcher<QVector<TrackInfo>>::finished, this, &MainWindow::onScanFinished);

        connect(&fetcher_, &LyricsFetcher::lyricsFetched, this, [this](const QString &filePath, const QString &content, bool isSynced) {
            QString savedPath;
            const bool saved = metadata::saveSidecarLyrics(filePath, content, isSynced, &savedPath);
            model_->setLyricsBadge(filePath, true, isSynced);
            saveLibraryCache(currentDir_, model_->tracks());
            if (hasCurrentTrack_ && currentTrack_.filePath == filePath) {
                if (isSynced) {
                    currentDetails_.isSynced = true;
                    currentDetails_.syncedLines = metadata::parseLrcContent(content);
                    currentDetails_.plainLyrics.clear();
                    currentDetails_.source = saved ? QStringLiteral("LRCLIB (.lrc)") : QStringLiteral("LRCLIB");
                } else {
                    currentDetails_.isSynced = false;
                    currentDetails_.syncedLines.clear();
                    currentDetails_.plainLyrics = content;
                    currentDetails_.source = saved ? QStringLiteral("LRCLIB (.txt)") : QStringLiteral("LRCLIB");
                }
                updateCurrentSongHeader();
                updateDetailTab();
                lyricistWidget_->updateLyricsOnly(currentDetails_);
            }
            statusBar()->showMessage(
                saved ? QStringLiteral("Lyrics fetched & saved to %1").arg(QFileInfo(savedPath).fileName())
                : QStringLiteral("Lyrics fetched (could not write sidecar file)."),
                                     5000);
        });

        connect(&fetcher_, &LyricsFetcher::fetchFailed, this, [this](const QString &, const QString &reason) {
            statusBar()->showMessage(QStringLiteral("Fetch lyrics failed: %1").arg(reason), 5000);
        });

        refreshPlaylistsUi();

        const QString targetDir = !initialDir.isEmpty() ? initialDir : currentDir_;
        QVector<TrackInfo> cachedTracks;
        QString cachedDir;
        const bool loadedFromCache = loadLibraryCache(targetDir, cachedTracks, &cachedDir);

        if (loadedFromCache) {
            if (currentDir_.isEmpty()) currentDir_ = cachedDir;
            model_->setTracks(cachedTracks);
            writeErrorLogFile(cachedTracks);
            queue_ = cachedTracks;
            refreshQueueListWidget();
            dirInfoLabel_->setText(QStringLiteral("%1 tracks").arg(cachedTracks.size()));
            loadSession();
            statusBar()->showMessage(QStringLiteral("Loaded %1 tracks from cache.").arg(cachedTracks.size()), 4000);
        } else if (!targetDir.isEmpty() && QDir(targetDir).exists()) {
            pendingSessionRestore_ = true;
            startScan(targetDir);
        } else {
            const QString musicHome = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
            if (!musicHome.isEmpty() && QDir(musicHome).exists()) {
                pendingSessionRestore_ = true;
                startScan(musicHome);
            } else {
                dirInfoLabel_->setText(QStringLiteral("Select a music directory to begin."));
            }
        }
    }

    MainWindow::~MainWindow() {
        scanWatcher_.waitForFinished();
        delete mashupDialog_;
        mashupDialog_ = nullptr;
        delete effectsDialog_;
        effectsDialog_ = nullptr;
    }

    void MainWindow::hookDeckSignals(QMediaPlayer *deck) {
        connect(deck, &QMediaPlayer::playbackStateChanged, this, [this, deck](QMediaPlayer::PlaybackState st) {
            if (deck != player_ || isUsingEffectsEngine()) return;
            const bool playing = (st == QMediaPlayer::PlayingState);
            const QString mStatus = playing ? QStringLiteral("Playing")
                : (st == QMediaPlayer::PausedState ? QStringLiteral("Paused") : QStringLiteral("Stopped"));
            updatePlaybackStateUi(playing, mStatus);
            if (playing && gaplessEnabled_ && preloadedQueueIdx_ < 0 &&
                (player_->mediaStatus() == QMediaPlayer::LoadedMedia ||
                 player_->mediaStatus() == QMediaPlayer::BufferedMedia)) {
                preloadNextForGapless();
            }
        });

        connect(deck, &QMediaPlayer::positionChanged, this, [this, deck](qint64 posMs) {
            if (deck != player_ || isUsingEffectsEngine()) return;
            updatePositionUi(posMs, player_->duration());
        });

        connect(deck, &QMediaPlayer::durationChanged, this, [this, deck](qint64 durMs) {
            if (deck != player_ || isUsingEffectsEngine()) return;
            seekSlider_->setRange(0, static_cast<int>(durMs));
            if (miniSeekSlider_) miniSeekSlider_->setRange(0, static_cast<int>(durMs));
            totTimeLabel_->setText(formatDurationMs(durMs));
            if (miniTimeLabel_) {
                miniTimeLabel_->setText(QStringLiteral("%1 / %2").arg(formatDurationMs(player_->position()), formatDurationMs(durMs)));
            }
            lyricistWidget_->setPosition(player_->position(), durMs);
        });

        connect(deck, &QMediaPlayer::mediaStatusChanged, this, [this, deck](QMediaPlayer::MediaStatus status) {
            if (deck != player_ || isUsingEffectsEngine()) return;

            if (pendingSeekAfterLoadMs_ > 0 &&
                (status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia)) {
                const qint64 dur = player_->duration();
            const qint64 clamped = (dur > 0) ? std::min(pendingSeekAfterLoadMs_, std::max<qint64>(0, dur - 500))
            : pendingSeekAfterLoadMs_;
            player_->setPosition(clamped);
            pendingSeekAfterLoadMs_ = -1;
                }

                if (gaplessEnabled_ && preloadedQueueIdx_ < 0 &&
                    player_->playbackState() == QMediaPlayer::PlayingState &&
                    (status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia)) {
                    preloadNextForGapless();
                    }

                    if (status == QMediaPlayer::EndOfMedia) {
                        if (hasCurrentTrack_ && !playCountedForCurrent_ && listenedMs_ >= 1500) {
                            playCountedForCurrent_ = true;
                            statsStore_.recordPlay(currentTrack_);
                        }
                        const auto sbStatus = standbyPlayer_->mediaStatus();
                        if (gaplessEnabled_ && preloadedQueueIdx_ >= 0 && preloadedQueueIdx_ < queue_.size() &&
                            (sbStatus == QMediaPlayer::LoadedMedia || sbStatus == QMediaPlayer::BufferedMedia)) {
                            handoffToStandbyDeck();
                            } else {
                                playNext(true);
                            }
                    }
        });

        connect(deck, &QMediaPlayer::errorOccurred, this, [this, deck](QMediaPlayer::Error, const QString &errStr) {
            if (deck != player_ || isUsingEffectsEngine()) return;
            if (hasCurrentTrack_) {
                model_->markTrackError(currentTrack_.filePath, errStr);
                currentTrack_.hasError = true;
                currentTrack_.errorReason = errStr;
                saveLibraryCache(currentDir_, model_->tracks());
                writeErrorLogFile(model_->tracks());
                updateDetailTab();
            }
            statusBar()->showMessage(QStringLiteral("Playback error: %1").arg(errStr), 6000);
        });
    }

    float MainWindow::currentLinearVolume() const {
        return QAudio::convertVolume(volumeSlider_->value() / 100.0f,
                                     QAudio::LogarithmicVolumeScale,
                                     QAudio::LinearVolumeScale);
    }

    void MainWindow::hookEffectsEngineSignals() {
        if (!effectsEngine_) return;
        connect(effectsEngine_, &EffectsAudioEngine::playbackStateChanged, this, [this](EffectsAudioEngine::PlaybackState st) {
            if (!isUsingEffectsEngine()) return;
            const bool playing = (st == EffectsAudioEngine::PlaybackState::Playing);
            const QString mStatus = playing ? QStringLiteral("Playing")
                : (st == EffectsAudioEngine::PlaybackState::Paused ? QStringLiteral("Paused") : QStringLiteral("Stopped"));
            updatePlaybackStateUi(playing, mStatus);
        });
        connect(effectsEngine_, &EffectsAudioEngine::positionChanged, this, [this](qint64 posMs) {
            if (!isUsingEffectsEngine()) return;
            updatePositionUi(posMs, effectsEngine_->durationMs());
        });
        connect(effectsEngine_, &EffectsAudioEngine::durationChanged, this, [this](qint64 durMs) {
            if (!isUsingEffectsEngine()) return;
            seekSlider_->setRange(0, static_cast<int>(durMs));
            if (miniSeekSlider_) miniSeekSlider_->setRange(0, static_cast<int>(durMs));
            totTimeLabel_->setText(formatDurationMs(durMs));
            if (miniTimeLabel_) {
                miniTimeLabel_->setText(QStringLiteral("%1 / %2").arg(formatDurationMs(effectsEngine_->positionMs()), formatDurationMs(durMs)));
            }
            lyricistWidget_->setPosition(effectsEngine_->positionMs(), durMs);
        });
        connect(effectsEngine_, &EffectsAudioEngine::endOfMedia, this, [this]() {
            if (!isUsingEffectsEngine()) return;
            if (hasCurrentTrack_ && !playCountedForCurrent_ && listenedMs_ >= 1500) {
                playCountedForCurrent_ = true;
                statsStore_.recordPlay(currentTrack_);
            }
            playNext(true);
        });
        connect(effectsEngine_, &EffectsAudioEngine::errorOccurred, this, [this](const QString &errStr) {
            if (!isUsingEffectsEngine()) return;
            if (hasCurrentTrack_) {
                model_->markTrackError(currentTrack_.filePath, errStr);
                currentTrack_.hasError = true;
                currentTrack_.errorReason = errStr;
                saveLibraryCache(currentDir_, model_->tracks());
                writeErrorLogFile(model_->tracks());
                updateDetailTab();
            }
            statusBar()->showMessage(QStringLiteral("Effects playback error: %1").arg(errStr), 6000);
        });
    }

    bool MainWindow::isUsingEffectsEngine() const {
        return effectsConfig_.anyActive() && effectsEngine_ != nullptr;
    }

    bool MainWindow::isCurrentlyPlaying() const {
        if (isUsingEffectsEngine()) {
            return effectsEngine_->playbackState() == EffectsAudioEngine::PlaybackState::Playing;
        }
        return player_->playbackState() == QMediaPlayer::PlayingState;
    }

    qint64 MainWindow::currentPositionMs() const {
        if (isUsingEffectsEngine()) return effectsEngine_->positionMs();
        return player_->position();
    }

    qint64 MainWindow::currentDurationMs() const {
        if (isUsingEffectsEngine()) return effectsEngine_->durationMs();
        return player_->duration();
    }

    void MainWindow::playActive() {
        if (!hasCurrentTrack_) return;
        if (isUsingEffectsEngine()) {
            if (effectsEngine_->currentFilePath() != currentTrack_.filePath) {
                effectsEngine_->loadTrack(currentTrack_.filePath, player_->position(), true);
            } else {
                effectsEngine_->play();
            }
        } else {
            player_->play();
        }
    }

    void MainWindow::pauseActive() {
        if (isUsingEffectsEngine()) effectsEngine_->pause();
        else player_->pause();
    }

    void MainWindow::stopActive() {
        if (isUsingEffectsEngine()) effectsEngine_->stop();
        else player_->stop();
    }

    void MainWindow::seekActiveMs(qint64 posMs) {
        if (isUsingEffectsEngine()) effectsEngine_->seekMs(posMs);
        else player_->setPosition(posMs);
    }

    void MainWindow::updatePlaybackStateUi(bool playing, const QString &mprisStatus) {
        const QIcon ic = QIcon::fromTheme(playing ? QStringLiteral("media-playback-pause")
            : QStringLiteral("media-playback-start"),
                                          style()->standardIcon(playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay));
        playBtn_->setIcon(ic);
        if (miniPlayBtn_) miniPlayBtn_->setIcon(ic);
        lyricistWidget_->setPlaybackState(playing);
        if (vizDialog_) vizDialog_->setPlaying(playing);
        mpris_->updatePlaybackStatus(mprisStatus);
        updateTrayMenu();
        if (playing) {
            syncPollTimer_.start();
        } else {
            syncPollTimer_.stop();
            sessionSaveAccumMs_ = 0;
            saveSession();
        }
    }

    void MainWindow::updatePositionUi(qint64 posMs, qint64 durMs) {
        if (!userSeeking_) {
            seekSlider_->setValue(static_cast<int>(posMs));
            if (miniSeekSlider_) miniSeekSlider_->setValue(static_cast<int>(posMs));
        }
        const QString curStr = formatDurationMs(posMs);
        curTimeLabel_->setText(curStr);
        if (miniTimeLabel_) {
            miniTimeLabel_->setText(QStringLiteral("%1 / %2").arg(curStr, formatDurationMs(durMs)));
        }
        lyricistWidget_->setPosition(posMs, durMs);
        mpris_->updatePositionMs(posMs);
    }

    void MainWindow::onEffectsConfigChanged(const AudioEffectsConfig &newCfg) {
        const bool wasActive = effectsConfig_.anyActive();
        const bool nowActive = newCfg.anyActive();
        const qint64 savedPosMs = currentPositionMs();
        const bool wasPlaying = isCurrentlyPlaying();

        effectsConfig_ = newCfg;
        if (effectsEngine_) {
            effectsEngine_->setEffectsConfig(effectsConfig_);
            effectsEngine_->setVolume(currentLinearVolume());
            effectsEngine_->setMuted(audioOutput_->isMuted());
        }

        if (!wasActive && nowActive) {
            // Seamless handoff: QMediaPlayer -> EffectsAudioEngine
            invalidateGaplessPreload();
            player_->pause();
            player_->stop();
            if (hasCurrentTrack_ && effectsEngine_) {
                effectsEngine_->loadTrack(currentTrack_.filePath, savedPosMs, wasPlaying);
            }
            statusBar()->showMessage(QStringLiteral("Audio Effects enabled (real-time DSP active)."), 3000);
        } else if (wasActive && !nowActive) {
            // Seamless handoff: EffectsAudioEngine -> native gapless QMediaPlayer
            if (effectsEngine_) effectsEngine_->stop();
            if (hasCurrentTrack_) {
                pendingSeekAfterLoadMs_ = savedPosMs > 0 ? savedPosMs : -1;
                player_->setSource(QUrl::fromLocalFile(currentTrack_.filePath));
                if (wasPlaying) player_->play();
            }
            statusBar()->showMessage(QStringLiteral("Audio Effects bypassed (native gapless playback)."), 3000);
        }

        updateEffectsButtonUi();
        saveSettings();
    }

    void MainWindow::updateEffectsButtonUi() {
        if (!effectsBtn_) return;
        QStringList tags;
        if (effectsConfig_.speedMode == SpeedEffectMode::Nightcore) {
            tags << QStringLiteral("NC %1×").arg(effectsConfig_.nightcoreSpeed, 0, 'f', 2);
        } else if (effectsConfig_.speedMode == SpeedEffectMode::Daycore) {
            tags << QStringLiteral("DC %1×").arg(effectsConfig_.daycoreSpeed, 0, 'f', 2);
        }
        if (effectsConfig_.reverbEnabled) {
            tags << QStringLiteral("Rev");
        }
        if (tags.isEmpty()) {
            effectsBtn_->setText(QStringLiteral("Effects"));
            effectsBtn_->setChecked(false);
            effectsBtn_->setToolTip(QStringLiteral("Audio Effects (Nightcore, Daycore, Reverb) — Bypassed"));
        } else {
            effectsBtn_->setText(QStringLiteral("FX: %1").arg(tags.join(QStringLiteral("+"))));
            effectsBtn_->setChecked(true);
            effectsBtn_->setToolTip(QStringLiteral("Active Audio Effects: %1 (click to configure)").arg(tags.join(QStringLiteral(" + "))));
        }
    }

    void MainWindow::openAudioEffectsDialog() {
        if (!effectsDialog_) {
            effectsDialog_ = new AudioEffectsDialog(
                effectsConfig_,
                [this](const AudioEffectsConfig &updated) {
                    onEffectsConfigChanged(updated);
                },
                nullptr);
            effectsDialog_->setWindowFlag(Qt::Window, true);
        } else {
            effectsDialog_->setConfig(effectsConfig_);
        }
        effectsDialog_->show();
        effectsDialog_->raise();
        effectsDialog_->activateWindow();
    }

    void MainWindow::openMashupDialog(int preloadSlot, const TrackInfo *preloadTrack) {
        if (!mashupDialog_) {
            mashupDialog_ = new MashupDialog(
                [this]() { return model_ ? model_->tracks() : QVector<TrackInfo>{}; },
                [this]() { pauseActive(); },
                nullptr);
            mashupDialog_->setWindowFlag(Qt::Window, true);
        }
        if (preloadSlot >= 0 && preloadSlot <= 1 && preloadTrack) {
            mashupDialog_->loadTrackIntoSlot(preloadSlot, *preloadTrack);
        }
        mashupDialog_->show();
        mashupDialog_->raise();
        mashupDialog_->activateWindow();
    }

    void MainWindow::applyVolumeToDecks(int volPercent) {
        const float linear = QAudio::convertVolume(volPercent / 100.0f,
                                                   QAudio::LogarithmicVolumeScale,
                                                   QAudio::LinearVolumeScale);
        audioOutput_->setVolume(linear);
        standbyAudio_->setVolume(linear);
        if (effectsEngine_) effectsEngine_->setVolume(linear);
    }

    void MainWindow::setMutedBoth(bool muted) {
        audioOutput_->setMuted(muted);
        standbyAudio_->setMuted(muted);
        if (effectsEngine_) effectsEngine_->setMuted(muted);
    }

    void MainWindow::buildMenus() {
        auto *menuRoot = menuBar()->addMenu(QStringLiteral("Menu"));

        menuRoot->addAction(QIcon::fromTheme(QStringLiteral("folder-open")), QStringLiteral("Open Folder..."),
                            QKeySequence::Open, this, &MainWindow::chooseFolder);
        menuRoot->addAction(QIcon::fromTheme(QStringLiteral("view-refresh")), QStringLiteral("Rescan Library"),
                            this, [this]() {
                                if (!currentDir_.isEmpty()) startScan(currentDir_);
                            });
                                menuRoot->addSeparator();

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("document-open")), QStringLiteral("Load Playlist (M3U/M3U8)..."),
                                                    this, &MainWindow::importM3uDialog);
                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("document-save")), QStringLiteral("Save Current Playlist (M3U/M3U8)..."),
                                                    this, &MainWindow::exportM3uDialog);
                                menuRoot->addSeparator();

                                auto *prefsMenu = menuRoot->addMenu(QIcon::fromTheme(QStringLiteral("configure")), QStringLiteral("Preferences"));

                                showHeaderAction_ = prefsMenu->addAction(QStringLiteral("Show Track Table Header (Title, Artist...)"));
                                showHeaderAction_->setCheckable(true);
                                showHeaderAction_->setChecked(showTableHeader_);
                                connect(showHeaderAction_, &QAction::toggled, this, [this](bool visible) {
                                    showTableHeader_ = visible;
                                    trackTable_->horizontalHeader()->setVisible(visible);
                                    saveSettings();
                                });

                                hideErrorsAction_ = prefsMenu->addAction(QStringLiteral("Hide Error Tracks"));
                                hideErrorsAction_->setCheckable(true);
                                hideErrorsAction_->setChecked(hideErrors_);
                                connect(hideErrorsAction_, &QAction::toggled, this, [this](bool hide) {
                                    hideErrors_ = hide;
                                    proxy_->setHideErrors(hide);
                                    saveSettings();
                                });

                                gaplessAction_ = prefsMenu->addAction(QStringLiteral("Gapless Playback (Dual-Deck)"));
                                gaplessAction_->setCheckable(true);
                                gaplessAction_->setChecked(gaplessEnabled_);
                                connect(gaplessAction_, &QAction::toggled, this, [this](bool enabled) {
                                    gaplessEnabled_ = enabled;
                                    if (!enabled) invalidateGaplessPreload();
                                    else if (player_->playbackState() == QMediaPlayer::PlayingState) preloadNextForGapless();
                                    saveSettings();
                                    statusBar()->showMessage(enabled ? QStringLiteral("Gapless playback enabled.")
                                    : QStringLiteral("Gapless playback disabled."), 3000);
                                });

                                trayAction_ = prefsMenu->addAction(QStringLiteral("Enable System Tray Icon"));
                                trayAction_->setCheckable(true);
                                trayAction_->setChecked(enableTray_);
                                connect(trayAction_, &QAction::toggled, this, [this](bool enabled) {
                                    if (enabled && !QSystemTrayIcon::isSystemTrayAvailable()) {
                                        trayAction_->blockSignals(true);
                                        trayAction_->setChecked(false);
                                        trayAction_->blockSignals(false);
                                        statusBar()->showMessage(QStringLiteral("System tray is not available in this desktop session."), 4000);
                                        return;
                                    }
                                    enableTray_ = enabled;
                                    if (enabled) setupTrayIcon();
                                    else if (trayIcon_) trayIcon_->hide();
                                    saveSettings();
                                });

                                prefsMenu->addAction(QIcon::fromTheme(QStringLiteral("dialog-warning")),
                                                     QStringLiteral("View Error Track Log..."), this, &MainWindow::showErrorLogDialog);

                                prefsMenu->addSeparator();

                                auto *bgMenu = prefsMenu->addMenu(QIcon::fromTheme(QStringLiteral("preferences-desktop-wallpaper")),
                                                                  QStringLiteral("Lyricist Background"));
                                bgMenu->addAction(QStringLiteral("Follow Album Art"), lyricistWidget_, &LyricistWidget::setFollowAlbumArt);
                                bgMenu->addAction(QStringLiteral("Custom Color..."), lyricistWidget_, &LyricistWidget::openBgColorDialog);
                                bgMenu->addAction(QStringLiteral("Custom Image..."), lyricistWidget_, &LyricistWidget::openBgImageDialog);
                                bgMenu->addSeparator();
                                bgMenu->addAction(QStringLiteral("Background Dim..."), lyricistWidget_, &LyricistWidget::openDimDialog);

                                auto *lyrMenu = prefsMenu->addMenu(QIcon::fromTheme(QStringLiteral("view-media-lyrics")),
                                                                   QStringLiteral("Lyrics"));
                                lyrMenu->addAction(QIcon::fromTheme(QStringLiteral("download")),
                                                   QStringLiteral("Fetch Lyrics (LRCLIB)"), this, &MainWindow::requestOnlineLyrics);
                                lyrMenu->addAction(QIcon::fromTheme(QStringLiteral("document-open")),
                                                   QStringLiteral("Load .lrc / .txt..."), this, &MainWindow::loadExternalLyricsFile);

                                menuRoot->addSeparator();
                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("view-restore")), QStringLiteral("Mini Mode"),
                                                    QKeySequence(QStringLiteral("Ctrl+M")), this, &MainWindow::enterMiniMode);
                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("view-fullscreen")), QStringLiteral("Lyricist Mode"),
                                                    this, &MainWindow::enterLyricistMode);
                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("view-statistics"),
                                                                     QIcon::fromTheme(QStringLiteral("office-chart-bar"))),
                                                    QStringLiteral("StereOZ Recap"), this, &MainWindow::showRecapDialog);

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("document-edit")),
                                                    QStringLiteral("Music Tags Editor..."), this, [this]() {
                                                        if (!hasCurrentTrack_) {
                                                            statusBar()->showMessage(QStringLiteral("No track selected."), 3000);
                                                            return;
                                                        }
                                                        const QString oldPath = currentTrack_.filePath;
                                                        TagEditorDialog dlg(currentTrack_, nullptr);
                                                        if (dlg.exec() == QDialog::Accepted) {
                                                            const QString newPath = dlg.resultFilePath();
                                                            if (dlg.fileWasRenamed()) {
                                                                for (auto &qt : queue_) {
                                                                    if (qt.filePath == oldPath) qt.filePath = newPath;
                                                                }
                                                                if (currentTrack_.filePath == oldPath) {
                                                                    const qint64 pos = currentPositionMs();
                                                                    const bool wasPlaying = isCurrentlyPlaying();
                                                                    currentTrack_.filePath = newPath;
                                                                    if (isUsingEffectsEngine()) {
                                                                        effectsEngine_->loadTrack(newPath, pos, wasPlaying);
                                                                    } else {
                                                                        pendingSeekAfterLoadMs_ = pos;
                                                                        player_->setSource(QUrl::fromLocalFile(newPath));
                                                                        if (wasPlaying) player_->play();
                                                                    }
                                                                }
                                                                if (!currentDir_.isEmpty()) startScan(currentDir_);
                                                            }
                                                            currentTrack_ = metadata::readTrackInfo(newPath);
                                                            currentDetails_ = metadata::readMediaDetails(newPath);
                                                            currentExtMeta_ = metadata::readExtendedMeta(newPath);
                                                            updateCurrentSongHeader();
                                                            updateDetailTab();
                                                            updateMiniModeUi();
                                                            lyricistWidget_->setTrack(currentTrack_, currentDetails_);
                                                            refreshQueueListWidget();
                                                            statusBar()->showMessage(QStringLiteral("Music tags updated!"), 4000);
                                                        }
                                                    });

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("view-media-lyrics"),
                                                                     QIcon::fromTheme(QStringLiteral("document-edit"))),
                                                    QStringLiteral("Lyrics Editor..."), this, [this]() {
                                                        if (!hasCurrentTrack_) {
                                                            statusBar()->showMessage(QStringLiteral("No track selected."), 3000);
                                                            return;
                                                        }
                                                        const bool wasPlaying = (player_->playbackState() == QMediaPlayer::PlayingState);
                                                        if (wasPlaying) player_->pause();

                                                        LyricsEditorDialog dlg(currentTrack_, currentDetails_, nullptr);
                                                        if (dlg.exec() == QDialog::Accepted) {
                                                            currentDetails_ = metadata::readMediaDetails(currentTrack_.filePath);
                                                            model_->setLyricsBadge(currentTrack_.filePath, currentDetails_.hasLyrics(), currentDetails_.isSynced);
                                                            saveLibraryCache(currentDir_, model_->tracks());
                                                            updateCurrentSongHeader();
                                                            updateDetailTab();
                                                            lyricistWidget_->updateLyricsOnly(currentDetails_);
                                                            statusBar()->showMessage(QStringLiteral("Lyrics saved & embedded!"), 4000);
                                                        }
                                                    });

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("download")),
                                                    QStringLiteral("Fetch Lyrics (LRCLIB)"), this, &MainWindow::requestOnlineLyrics);

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("image-x-generic")),
                                                    QStringLiteral("Lyric Card Studio..."), this, [this]() {
                                                        if (!hasCurrentTrack_) {
                                                            statusBar()->showMessage(QStringLiteral("No track playing."), 3000);
                                                            return;
                                                        }
                                                        LyricCardDialog dlg(currentTrack_, currentDetails_, nullptr);
                                                        dlg.exec();
                                                    });

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("view-media-playlist")),
                                                    QStringLiteral("Smart Playlists && Auto-Mix..."), this, [this]() {
                                                        SmartPlaylistDialog dlg(model_->tracks(), statsStore_,
                                                                                hasCurrentTrack_ ? &currentTrack_ : nullptr, nullptr);
                                                        if (dlg.exec() == QDialog::Accepted && !dlg.resultQueue().isEmpty()) {
                                                            queue_ = dlg.resultQueue();
                                                            invalidateGaplessPreload();
                                                            refreshQueueListWidget();
                                                            playTrackAtQueueIndex(0);
                                                        }
                                                    });

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("preferences-desktop-sound")),
                                                    QStringLiteral("Audio Effects (Nightcore / Daycore / Reverb)..."), this, [this]() {
                                                        openAudioEffectsDialog();
                                                    });

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("audio-x-generic")),
                                                    QStringLiteral("Mashup Songs..."), this, [this]() {
                                                        openMashupDialog();
                                                    });

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("audio-volume-high")),
                                                    QStringLiteral("Visualizer && 10-Band EQ..."), this, [this]() {
                                                        if (!vizDialog_) {
                                                            vizDialog_ = new VisualizerEqDialog(
                                                                eqConfig_,
                                                                isCurrentlyPlaying(),
                                                                                                [this](const EqConfig &updated) {
                                                                                                    eqConfig_ = updated;
                                                                                                    auto s = makeAppSettings();
                                                                                                    s.setValue(QStringLiteral("eq/preset"), eqConfig_.preset);
                                                                                                    QStringList bandStrs;
                                                                                                    for (int b : eqConfig_.bands) bandStrs << QString::number(b);
                                                                                                    s.setValue(QStringLiteral("eq/bands"), bandStrs.join(QLatin1Char(',')));
                                                                                                    s.sync();
                                                                                                },
                                                                                                nullptr);
                                                            vizDialog_->setWindowFlag(Qt::Window, true);
                                                        }
                                                        vizDialog_->setPlaying(isCurrentlyPlaying());
                                                        vizDialog_->show();
                                                        vizDialog_->raise();
                                                        vizDialog_->activateWindow();
                                                    });

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("download")),
                                                    QStringLiteral("Music Downloader..."), this, [this]() {
                                                        auto *dlg = new MusicDownloaderDialog(currentDir_, [this](const QString &savedDir) {
                                                            if (savedDir == currentDir_ || currentDir_.isEmpty()) {
                                                                startScan(savedDir);
                                                            }
                                                        });
                                                        dlg->show();
                                                        dlg->raise();
                                                        dlg->activateWindow();
                                                    });

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("edit-cut")),
                                                    QStringLiteral("Music Cutter..."), this, [this]() {
                                                        if (!hasCurrentTrack_) {
                                                            statusBar()->showMessage(QStringLiteral("No track selected."), 3000);
                                                            return;
                                                        }
                                                        auto *dlg = new MusicCutterDialog(currentTrack_, currentDetails_, [this](const QString &path, bool overwritten) {
                                                            if (overwritten && path == currentTrack_.filePath) {
                                                                currentTrack_ = metadata::readTrackInfo(path);
                                                                currentDetails_ = metadata::readMediaDetails(path);
                                                                currentExtMeta_ = metadata::readExtendedMeta(path);
                                                                updateCurrentSongHeader();
                                                                updateDetailTab();
                                                                if (isUsingEffectsEngine()) effectsEngine_->loadTrack(path, 0, false);
                                                                else player_->setSource(QUrl::fromLocalFile(path));
                                                            }
                                                            if (!currentDir_.isEmpty()) startScan(currentDir_);
                                                        });
                                                            dlg->show();
                                                            dlg->raise();
                                                            dlg->activateWindow();
                                                    });

                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("network-wireless")),
                                                    QStringLiteral("StereOZ Sync (Local Web Remote)..."), this, [this]() {
                                                        syncServer_.setCallbacks(
                                                            [this]() {
                                                                SyncServer::StateSnapshot st;
                                                                st.title = hasCurrentTrack_ ? currentTrack_.displayTitle() : QStringLiteral("No Track");
                                                                st.artist = hasCurrentTrack_ ? currentTrack_.displayArtist() : QStringLiteral("—");
                                                                st.album = hasCurrentTrack_ ? currentTrack_.displayAlbum() : QString();
                                                                st.filePath = hasCurrentTrack_ ? currentTrack_.filePath : QString();
                                                                st.playing = isCurrentlyPlaying();
                                                                return st;
                                                            },
                                                            [this](const QString &cmd) {
                                                                if (cmd == QStringLiteral("toggle")) togglePlayPause();
                                                                else if (cmd == QStringLiteral("next")) playNext(false);
                                                                else if (cmd == QStringLiteral("prev")) playPrev();
                                                            });

                                                                if (!syncServer_.isRunning()) {
                                                                    if (syncServer_.start(8765)) {
                                                                        QMessageBox::information(
                                                                            nullptr, QStringLiteral("StereOZ Sync"),
                                                                                                 QStringLiteral("Local Web Remote active!\n\nOpen on your phone (same Wi-Fi):\n%1")
                                                                                                 .arg(syncServer_.localUrl()));
                                                                    } else {
                                                                        QMessageBox::warning(nullptr, QStringLiteral("StereOZ Sync"),
                                                                                             QStringLiteral("Failed to start HTTP server on port 8765."));
                                                                    }
                                                                } else {
                                                                    const auto ans = QMessageBox::question(
                                                                        nullptr, QStringLiteral("StereOZ Sync"),
                                                                                                           QStringLiteral("Running at:\n%1\n\nStop StereOZ Sync?").arg(syncServer_.localUrl()));
                                                                    if (ans == QMessageBox::Yes) syncServer_.stop();
                                                                }
                                                    });

                                menuRoot->addSeparator();
                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("help-about")), QStringLiteral("About"),
                                                    this, &MainWindow::showAboutDialog);
                                menuRoot->addAction(QIcon::fromTheme(QStringLiteral("application-exit")), QStringLiteral("Quit"),
                                                    QKeySequence::Quit, this, [this]() {
                                                        forceQuit_ = true;
                                                        saveSession();
                                                        saveSettings();
                                                        QApplication::quit();
                                                    });
    }

    void MainWindow::buildUi() {
        rootStack_ = new QStackedWidget(this);
        setCentralWidget(rootStack_);

        normalPage_ = new QWidget(rootStack_);
        auto *mainLayout = new QVBoxLayout(normalPage_);
        mainLayout->setContentsMargins(10, 10, 10, 8);
        mainLayout->setSpacing(8);

        // ---- 1. Top Current Song Banner ----
        auto *hdrFrame = new QFrame(normalPage_);
        hdrFrame->setFrameShape(QFrame::StyledPanel);
        hdrFrame->setFrameShadow(QFrame::Plain);
        auto *hdrLayout = new QHBoxLayout(hdrFrame);
        hdrLayout->setContentsMargins(12, 10, 12, 10);
        hdrLayout->setSpacing(14);

        hdrArt_ = new QLabel(hdrFrame);
        hdrArt_->setFixedSize(82, 82);
        hdrArt_->setPixmap(makeMiniCover({}, 82, palette().color(QPalette::Highlight)));
        hdrLayout->addWidget(hdrArt_);

        auto *metaCol = new QVBoxLayout();
        metaCol->setSpacing(2);
        hdrTitle_ = new QLabel(QStringLiteral("No Track Selected"), hdrFrame);
        QFont tf = hdrTitle_->font();
        tf.setPointSize(tf.pointSize() + 5);
        tf.setBold(true);
        hdrTitle_->setFont(tf);
        hdrTitle_->setTextInteractionFlags(Qt::TextSelectableByMouse);

        hdrArtist_ = new QLabel(QStringLiteral("—"), hdrFrame);
        QFont af = hdrArtist_->font();
        af.setPointSize(af.pointSize() + 1);
        hdrArtist_->setFont(af);

        hdrAlbum_ = new QLabel(QStringLiteral("—"), hdrFrame);
        hdrAlbum_->setEnabled(false);

        metaCol->addStretch();
        metaCol->addWidget(hdrTitle_);
        metaCol->addWidget(hdrArtist_);
        metaCol->addWidget(hdrAlbum_);
        metaCol->addStretch();
        hdrLayout->addLayout(metaCol, 1);

        auto *hdrActions = new QVBoxLayout();
        hdrActions->setSpacing(6);
        hdrLyricsBadge_ = new QLabel(QStringLiteral("NO LYRICS"), hdrFrame);
        hdrLyricsBadge_->setAlignment(Qt::AlignCenter);
        QFont bf = hdrLyricsBadge_->font();
        bf.setPointSize(std::max(8, bf.pointSize() - 1));
        hdrLyricsBadge_->setFont(bf);
        hdrActions->addWidget(hdrLyricsBadge_);

        auto *hdrBtnRow = new QHBoxLayout();
        hdrBtnRow->setSpacing(6);
        lyricistToggleBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("view-fullscreen")),
                                             QStringLiteral("Lyricist Mode"), hdrFrame);
        lyricistToggleBtn_->setToolTip(QStringLiteral("Fullscreen synced/static lyrics (L or F11)"));
        connect(lyricistToggleBtn_, &QPushButton::clicked, this, &MainWindow::enterLyricistMode);

        auto *miniBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("view-restore")), QString(), hdrFrame);
        miniBtn->setToolTip(QStringLiteral("Mini Mode (Ctrl+M)"));
        miniBtn->setFixedWidth(34);
        connect(miniBtn, &QPushButton::clicked, this, &MainWindow::enterMiniMode);

        effectsBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("preferences-desktop-sound")),
                                      QStringLiteral("Effects"), hdrFrame);
        effectsBtn_->setCheckable(true);
        effectsBtn_->setToolTip(QStringLiteral("Audio Effects (Nightcore, Daycore, Reverb) — Bypassed"));
        connect(effectsBtn_, &QPushButton::clicked, this, [this]() {
            effectsBtn_->setChecked(effectsConfig_.anyActive());
            openAudioEffectsDialog();
        });

        hdrBtnRow->addWidget(effectsBtn_);
        hdrBtnRow->addWidget(lyricistToggleBtn_);
        hdrBtnRow->addWidget(miniBtn);
        hdrActions->addLayout(hdrBtnRow);
        hdrLayout->addLayout(hdrActions);

        mainLayout->addWidget(hdrFrame);

        // ---- 2. Middle Splitter ----
        auto *splitter = new QSplitter(Qt::Horizontal, normalPage_);

        auto *libContainer = new QWidget(splitter);
        auto *libLayout = new QVBoxLayout(libContainer);
        libLayout->setContentsMargins(0, 0, 0, 0);
        libLayout->setSpacing(6);

        auto *libBar = new QHBoxLayout();
        auto *openDirBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("folder-open")), QStringLiteral("Folder"), libContainer);
        connect(openDirBtn, &QPushButton::clicked, this, &MainWindow::chooseFolder);
        auto *rescanBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("view-refresh")), QStringLiteral("Rescan"), libContainer);
        connect(rescanBtn, &QPushButton::clicked, this, [this]() {
            if (!currentDir_.isEmpty()) startScan(currentDir_);
        });

            searchEdit_ = new QLineEdit(libContainer);
            searchEdit_->setPlaceholderText(QStringLiteral("Filter title, artist, or album..."));
            searchEdit_->setClearButtonEnabled(true);
            connect(searchEdit_, &QLineEdit::textChanged, proxy_, &TrackFilterProxy::setSearchQuery);

            dirInfoLabel_ = new QLabel(QStringLiteral("0 tracks"), libContainer);

            libBar->addWidget(openDirBtn);
            libBar->addWidget(rescanBtn);
            libBar->addWidget(searchEdit_, 1);
            libBar->addWidget(dirInfoLabel_);
            libLayout->addLayout(libBar);

            trackTable_ = new QTableView(libContainer);
            trackTable_->setModel(proxy_);
            trackTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
            trackTable_->setSelectionMode(QAbstractItemView::ExtendedSelection);
            trackTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
            trackTable_->setAlternatingRowColors(true);
            trackTable_->setSortingEnabled(true);
            trackTable_->setShowGrid(false);
            trackTable_->verticalHeader()->setVisible(false);
            trackTable_->verticalHeader()->setDefaultSectionSize(28);
            trackTable_->setContextMenuPolicy(Qt::CustomContextMenu);

            auto *hdr = trackTable_->horizontalHeader();
            hdr->setStretchLastSection(false);
            hdr->setSectionResizeMode(TrackTableModel::ColTitle, QHeaderView::Stretch);
            hdr->setSectionResizeMode(TrackTableModel::ColArtist, QHeaderView::Interactive);
            hdr->setSectionResizeMode(TrackTableModel::ColAlbum, QHeaderView::Interactive);
            hdr->setSectionResizeMode(TrackTableModel::ColDuration, QHeaderView::ResizeToContents);
            hdr->setSectionResizeMode(TrackTableModel::ColLyrics, QHeaderView::ResizeToContents);
            trackTable_->setColumnWidth(TrackTableModel::ColArtist, 165);
            trackTable_->setColumnWidth(TrackTableModel::ColAlbum, 165);
            trackTable_->sortByColumn(TrackTableModel::ColTitle, Qt::AscendingOrder);

            connect(trackTable_, &QTableView::doubleClicked, this, [this](const QModelIndex &idx) {
                if (!idx.isValid()) return;
                playFromLibraryRow(proxy_->mapToSource(idx).row());
            });
            connect(trackTable_, &QTableView::customContextMenuRequested, this, &MainWindow::showLibraryContextMenu);
            libLayout->addWidget(trackTable_, 1);

            splitter->addWidget(libContainer);

            // Right Bar: Queue | Playlists | Detail
            rightTabs_ = new QTabWidget(splitter);
            rightTabs_->setMinimumWidth(265);

            auto *queueTab = new QWidget(rightTabs_);
            auto *qLayout = new QVBoxLayout(queueTab);
            qLayout->setContentsMargins(6, 6, 6, 6);
            qLayout->setSpacing(6);

            queueList_ = new QListWidget(queueTab);
            queueList_->setAlternatingRowColors(true);
            connect(queueList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
                playTrackAtQueueIndex(queueList_->row(item));
            });
            qLayout->addWidget(queueList_, 1);

            auto *qBtns = new QHBoxLayout();
            auto *qUp = new QPushButton(QIcon::fromTheme(QStringLiteral("go-up")), QString(), queueTab);
            auto *qDown = new QPushButton(QIcon::fromTheme(QStringLiteral("go-down")), QString(), queueTab);
            auto *qRem = new QPushButton(QIcon::fromTheme(QStringLiteral("list-remove")), QString(), queueTab);
            auto *qClear = new QPushButton(QStringLiteral("Clear"), queueTab);
            qUp->setToolTip(QStringLiteral("Move up"));
            qDown->setToolTip(QStringLiteral("Move down"));
            qRem->setToolTip(QStringLiteral("Remove selected"));

            connect(qUp, &QPushButton::clicked, this, [this]() {
                const int row = queueList_->currentRow();
                if (row <= 0 || row >= queue_.size()) return;
                queue_.move(row, row - 1);
                if (currentQueueIdx_ == row) currentQueueIdx_ = row - 1;
                else if (currentQueueIdx_ == row - 1) currentQueueIdx_ = row;
                invalidateGaplessPreload();
                refreshQueueListWidget();
                queueList_->setCurrentRow(row - 1);
                if (gaplessEnabled_ && player_->playbackState() == QMediaPlayer::PlayingState) preloadNextForGapless();
            });
                connect(qDown, &QPushButton::clicked, this, [this]() {
                    const int row = queueList_->currentRow();
                    if (row < 0 || row >= queue_.size() - 1) return;
                    queue_.move(row, row + 1);
                    if (currentQueueIdx_ == row) currentQueueIdx_ = row + 1;
                    else if (currentQueueIdx_ == row + 1) currentQueueIdx_ = row;
                    invalidateGaplessPreload();
                    refreshQueueListWidget();
                    queueList_->setCurrentRow(row + 1);
                    if (gaplessEnabled_ && player_->playbackState() == QMediaPlayer::PlayingState) preloadNextForGapless();
                });
                    connect(qRem, &QPushButton::clicked, this, [this]() {
                        const int row = queueList_->currentRow();
                        if (row < 0 || row >= queue_.size()) return;
                        queue_.removeAt(row);
                        if (row < currentQueueIdx_) --currentQueueIdx_;
                        else if (row == currentQueueIdx_) currentQueueIdx_ = -1;
                        invalidateGaplessPreload();
                        refreshQueueListWidget();
                        if (gaplessEnabled_ && player_->playbackState() == QMediaPlayer::PlayingState) preloadNextForGapless();
                    });
                        connect(qClear, &QPushButton::clicked, this, [this]() {
                            queue_.clear();
                            currentQueueIdx_ = -1;
                            invalidateGaplessPreload();
                            refreshQueueListWidget();
                        });

                        qBtns->addWidget(qUp);
                        qBtns->addWidget(qDown);
                        qBtns->addWidget(qRem);
                        qBtns->addStretch();
                        qBtns->addWidget(qClear);
                        qLayout->addLayout(qBtns);
                        rightTabs_->addTab(queueTab, QIcon::fromTheme(QStringLiteral("view-media-playlist")), QStringLiteral("Queue"));

                        // Tab 2: Playlists
                        auto *plTab = new QWidget(rightTabs_);
                        auto *pLayout = new QVBoxLayout(plTab);
                        pLayout->setContentsMargins(6, 6, 6, 6);
                        pLayout->setSpacing(6);

                        auto *plTop = new QHBoxLayout();
                        playlistCombo_ = new QComboBox(plTab);
                        connect(playlistCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
                            refreshSelectedPlaylistTracks();
                        });
                        auto *newPlBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("list-add")), QString(), plTab);
                        auto *renPlBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-rename")), QString(), plTab);
                        auto *delPlBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete")), QString(), plTab);

                        connect(newPlBtn, &QPushButton::clicked, this, [this]() {
                            bool ok = false;
                            const QString name = QInputDialog::getText(nullptr, QStringLiteral("New Playlist"), QStringLiteral("Playlist name:"), QLineEdit::Normal, {}, &ok);
                            if (ok && playlistStore_.createPlaylist(name)) {
                                refreshPlaylistsUi();
                                playlistCombo_->setCurrentIndex(playlistStore_.indexOf(name.trimmed()));
                            }
                        });
                        connect(renPlBtn, &QPushButton::clicked, this, [this]() {
                            const int idx = playlistCombo_->currentIndex();
                            if (idx < 0) return;
                            bool ok = false;
                            const QString name = QInputDialog::getText(nullptr, QStringLiteral("Rename Playlist"), QStringLiteral("New name:"),
                                                                       QLineEdit::Normal, playlistStore_.playlists()[idx].name, &ok);
                            if (ok && playlistStore_.renamePlaylist(idx, name)) {
                                refreshPlaylistsUi();
                                playlistCombo_->setCurrentIndex(idx);
                            }
                        });
                        connect(delPlBtn, &QPushButton::clicked, this, [this]() {
                            const int idx = playlistCombo_->currentIndex();
                            if (idx < 0) return;
                            const auto ans = QMessageBox::question(nullptr, QStringLiteral("Delete Playlist"),
                                                                   QStringLiteral("Delete \"%1\"?").arg(playlistStore_.playlists()[idx].name));
                            if (ans == QMessageBox::Yes && playlistStore_.deletePlaylist(idx)) {
                                refreshPlaylistsUi();
                            }
                        });

                        plTop->addWidget(playlistCombo_, 1);
                        plTop->addWidget(newPlBtn);
                        plTop->addWidget(renPlBtn);
                        plTop->addWidget(delPlBtn);
                        pLayout->addLayout(plTop);

                        playlistTracksList_ = new QListWidget(plTab);
                        playlistTracksList_->setAlternatingRowColors(true);
                        connect(playlistTracksList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
                            const int plIdx = playlistCombo_->currentIndex();
                            if (plIdx < 0) return;
                            queue_.clear();
                            for (const QString &fp : playlistStore_.playlists()[plIdx].filePaths) {
                                const int row = model_->findRowByPath(fp);
                                if (row >= 0) queue_.push_back(*model_->trackAt(row));
                                else if (QFileInfo::exists(fp)) queue_.push_back(metadata::readTrackInfo(fp));
                            }
                            invalidateGaplessPreload();
                            refreshQueueListWidget();
                            playTrackAtQueueIndex(playlistTracksList_->row(item));
                        });
                        pLayout->addWidget(playlistTracksList_, 1);

                        auto *plIoRow = new QHBoxLayout();
                        auto *loadM3uBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-open")), QStringLiteral("Load M3U"), plTab);
                        auto *saveM3uBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save")), QStringLiteral("Save M3U"), plTab);
                        connect(loadM3uBtn, &QPushButton::clicked, this, &MainWindow::importM3uDialog);
                        connect(saveM3uBtn, &QPushButton::clicked, this, &MainWindow::exportM3uDialog);
                        plIoRow->addWidget(loadM3uBtn);
                        plIoRow->addWidget(saveM3uBtn);
                        pLayout->addLayout(plIoRow);

                        auto *plBtns = new QHBoxLayout();
                        auto *playAllBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start")), QStringLiteral("Play All"), plTab);
                        auto *remPlTrackBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("list-remove")), QStringLiteral("Remove"), plTab);
                        connect(playAllBtn, &QPushButton::clicked, this, [this]() {
                            const int plIdx = playlistCombo_->currentIndex();
                            if (plIdx < 0 || playlistStore_.playlists()[plIdx].filePaths.isEmpty()) return;
                            queue_.clear();
                            for (const QString &fp : playlistStore_.playlists()[plIdx].filePaths) {
                                const int row = model_->findRowByPath(fp);
                                if (row >= 0) queue_.push_back(*model_->trackAt(row));
                                else if (QFileInfo::exists(fp)) queue_.push_back(metadata::readTrackInfo(fp));
                            }
                            invalidateGaplessPreload();
                            refreshQueueListWidget();
                            if (!queue_.isEmpty()) playTrackAtQueueIndex(0);
                        });
                            connect(remPlTrackBtn, &QPushButton::clicked, this, [this]() {
                                const int plIdx = playlistCombo_->currentIndex();
                                const int tRow = playlistTracksList_->currentRow();
                                if (plIdx >= 0 && tRow >= 0 && playlistStore_.removeTrack(plIdx, tRow)) {
                                    refreshSelectedPlaylistTracks();
                                }
                            });
                            plBtns->addWidget(playAllBtn);
                            plBtns->addStretch();
                            plBtns->addWidget(remPlTrackBtn);
                            pLayout->addLayout(plBtns);

                            rightTabs_->addTab(plTab, QIcon::fromTheme(QStringLiteral("folder-favorites")), QStringLiteral("Playlists"));

                            // Tab 3: Detail
                            auto *detailScroll = new QScrollArea(rightTabs_);
                            detailScroll->setWidgetResizable(true);
                            detailScroll->setFrameShape(QFrame::NoFrame);
                            auto *detailBody = new QWidget(detailScroll);
                            auto *dLayout = new QVBoxLayout(detailBody);
                            dLayout->setContentsMargins(10, 10, 10, 10);
                            dLayout->setSpacing(6);

                            detailArt_ = new QLabel(detailBody);
                            detailArt_->setAlignment(Qt::AlignCenter);
                            detailArt_->setFixedSize(180, 180);
                            detailArt_->setPixmap(makeMiniCover({}, 180, palette().color(QPalette::Highlight)));
                            dLayout->addWidget(detailArt_, 0, Qt::AlignHCenter);

                            detailTitle_ = new QLabel(QStringLiteral("No Track Playing"), detailBody);
                            detailTitle_->setAlignment(Qt::AlignCenter);
                            detailTitle_->setWordWrap(true);
                            QFont dtf = detailTitle_->font();
                            dtf.setBold(true);
                            dtf.setPointSize(dtf.pointSize() + 2);
                            detailTitle_->setFont(dtf);
                            dLayout->addWidget(detailTitle_);

                            detailArtist_ = new QLabel(QStringLiteral("—"), detailBody);
                            detailArtist_->setAlignment(Qt::AlignCenter);
                            detailArtist_->setWordWrap(true);
                            dLayout->addWidget(detailArtist_);

                            detailAlbum_ = new QLabel(detailBody);
                            detailAlbum_->setAlignment(Qt::AlignCenter);
                            detailAlbum_->setWordWrap(true);
                            detailAlbum_->setEnabled(false);
                            detailAlbum_->setVisible(false);
                            dLayout->addWidget(detailAlbum_);

                            detailSpecs_ = new QLabel(QStringLiteral("Select a track to view its technical details."), detailBody);
                            detailSpecs_->setWordWrap(true);
                            detailSpecs_->setTextInteractionFlags(Qt::TextSelectableByMouse);
                            detailSpecs_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
                            dLayout->addWidget(detailSpecs_);
                            dLayout->addStretch();

                            detailScroll->setWidget(detailBody);
                            rightTabs_->addTab(detailScroll, QIcon::fromTheme(QStringLiteral("dialog-information")), QStringLiteral("Detail"));

                            splitter->addWidget(rightTabs_);
                            splitter->setStretchFactor(0, 7);
                            splitter->setStretchFactor(1, 3);
                            mainLayout->addWidget(splitter, 1);

                            // ---- 3. Bottom Transport Bar ----
                            auto *bar = new QFrame(normalPage_);
                            bar->setFrameShape(QFrame::StyledPanel);
                            auto *barLayout = new QVBoxLayout(bar);
                            barLayout->setContentsMargins(10, 6, 10, 6);
                            barLayout->setSpacing(4);

                            auto *seekRow = new QHBoxLayout();
                            curTimeLabel_ = new QLabel(QStringLiteral("0:00"), bar);
                            totTimeLabel_ = new QLabel(QStringLiteral("0:00"), bar);
                            seekSlider_ = new QSlider(Qt::Horizontal, bar);
                            seekSlider_->setRange(0, 0);
                            connect(seekSlider_, &QSlider::sliderPressed, this, [this]() { userSeeking_ = true; });
                            connect(seekSlider_, &QSlider::sliderReleased, this, [this]() {
                                userSeeking_ = false;
                                seekActiveMs(seekSlider_->value());
                            });
                            seekRow->addWidget(curTimeLabel_);
                            seekRow->addWidget(seekSlider_, 1);
                            seekRow->addWidget(totTimeLabel_);
                            barLayout->addLayout(seekRow);

                            auto *ctrlRow = new QHBoxLayout();
                            prevBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-skip-backward"), style()->standardIcon(QStyle::SP_MediaSkipBackward)), QString(), bar);
                            playBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start"), style()->standardIcon(QStyle::SP_MediaPlay)), QString(), bar);
                            stopBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-stop"), style()->standardIcon(QStyle::SP_MediaStop)), QString(), bar);
                            nextBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-skip-forward"), style()->standardIcon(QStyle::SP_MediaSkipForward)), QString(), bar);
                            playBtn_->setFixedSize(42, 34);

                            shuffleBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playlist-shuffle")), QStringLiteral("Shuffle"), bar);
                            shuffleBtn_->setCheckable(true);
                            repeatBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playlist-repeat")), QStringLiteral("Repeat: Off"), bar);

                            muteBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("audio-volume-high")), QString(), bar);
                            volumeSlider_ = new QSlider(Qt::Horizontal, bar);
                            volumeSlider_->setRange(0, 100);
                            volumeSlider_->setFixedWidth(115);

                            connect(prevBtn_, &QPushButton::clicked, this, &MainWindow::playPrev);
                            connect(playBtn_, &QPushButton::clicked, this, &MainWindow::togglePlayPause);
                            connect(stopBtn_, &QPushButton::clicked, this, [this]() { stopActive(); });
                            connect(nextBtn_, &QPushButton::clicked, this, [this]() { playNext(false); });
                            connect(shuffleBtn_, &QPushButton::clicked, this, &MainWindow::toggleShuffle);
                            connect(repeatBtn_, &QPushButton::clicked, this, &MainWindow::cycleRepeat);
                            connect(muteBtn_, &QPushButton::clicked, this, [this]() {
                                setMutedBoth(!audioOutput_->isMuted());
                                updateVolumeIcon();
                            });
                            connect(volumeSlider_, &QSlider::valueChanged, this, [this](int val) {
                                applyVolumeToDecks(val);
                                mpris_->updateVolume(val / 100.0);
                                if (val > 0 && audioOutput_->isMuted()) setMutedBoth(false);
                                updateVolumeIcon();
                                auto s = makeAppSettings();
                                s.setValue(QStringLiteral("audio/volume"), val);
                                s.sync();
                            });

                            ctrlRow->addWidget(prevBtn_);
                            ctrlRow->addWidget(playBtn_);
                            ctrlRow->addWidget(stopBtn_);
                            ctrlRow->addWidget(nextBtn_);
                            ctrlRow->addSpacing(12);
                            ctrlRow->addWidget(shuffleBtn_);
                            ctrlRow->addWidget(repeatBtn_);
                            ctrlRow->addStretch();
                            ctrlRow->addWidget(muteBtn_);
                            ctrlRow->addWidget(volumeSlider_);
                            barLayout->addLayout(ctrlRow);

                            mainLayout->addWidget(bar);

                            rootStack_->addWidget(normalPage_);

                            lyricistWidget_ = new LyricistWidget(rootStack_);
                            connect(lyricistWidget_, &LyricistWidget::exitRequested, this, &MainWindow::exitLyricistMode);
                            connect(lyricistWidget_, &LyricistWidget::playPauseRequested, this, &MainWindow::togglePlayPause);
                            connect(lyricistWidget_, &LyricistWidget::prevRequested, this, &MainWindow::playPrev);
                            connect(lyricistWidget_, &LyricistWidget::nextRequested, this, [this]() { playNext(false); });
                            connect(lyricistWidget_, &LyricistWidget::seekRequested, this, [this](qint64 pos) { seekActiveMs(pos); });
                            connect(lyricistWidget_, &LyricistWidget::fetchLyricsRequested, this, &MainWindow::requestOnlineLyrics);
                            connect(lyricistWidget_, &LyricistWidget::loadLrcFileRequested, this, &MainWindow::loadExternalLyricsFile);
                            connect(lyricistWidget_, &LyricistWidget::backgroundConfigChanged, this, [this](const LyricistBgConfig &) {
                                saveSettings();
                            });
                            rootStack_->addWidget(lyricistWidget_);

                            miniPage_ = new QWidget(rootStack_);
                            auto *miniOuter = new QHBoxLayout(miniPage_);
                            miniOuter->setContentsMargins(8, 8, 8, 8);
                            miniOuter->setSpacing(10);

                            miniArt_ = new QLabel(miniPage_);
                            miniArt_->setFixedSize(68, 68);
                            miniArt_->setPixmap(makeMiniCover({}, 68, palette().color(QPalette::Highlight), 8));
                            miniOuter->addWidget(miniArt_);

                            auto *miniCenter = new QVBoxLayout();
                            miniCenter->setSpacing(2);

                            miniTitle_ = new QLabel(QStringLiteral("No Track Selected"), miniPage_);
                            QFont mtf = miniTitle_->font();
                            mtf.setBold(true);
                            miniTitle_->setFont(mtf);
                            miniTitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

                            miniArtist_ = new QLabel(QStringLiteral("—"), miniPage_);
                            miniArtist_->setEnabled(false);
                            miniArtist_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

                            auto *miniSeekRow = new QHBoxLayout();
                            miniSeekRow->setSpacing(6);
                            miniSeekSlider_ = new QSlider(Qt::Horizontal, miniPage_);
                            miniSeekSlider_->setRange(0, 0);
                            connect(miniSeekSlider_, &QSlider::sliderPressed, this, [this]() { userSeeking_ = true; });
                            connect(miniSeekSlider_, &QSlider::sliderReleased, this, [this]() {
                                userSeeking_ = false;
                                seekActiveMs(miniSeekSlider_->value());
                            });
                            miniTimeLabel_ = new QLabel(QStringLiteral("0:00 / 0:00"), miniPage_);
                            QFont mdf = miniTimeLabel_->font();
                            mdf.setPointSize(std::max(7, mdf.pointSize() - 1));
                            miniTimeLabel_->setFont(mdf);
                            miniSeekRow->addWidget(miniSeekSlider_, 1);
                            miniSeekRow->addWidget(miniTimeLabel_);

                            auto *miniCtrlRow = new QHBoxLayout();
                            miniCtrlRow->setSpacing(4);
                            miniPrevBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-skip-backward"), style()->standardIcon(QStyle::SP_MediaSkipBackward)), QString(), miniPage_);
                            miniPlayBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start"), style()->standardIcon(QStyle::SP_MediaPlay)), QString(), miniPage_);
                            miniNextBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("media-skip-forward"), style()->standardIcon(QStyle::SP_MediaSkipForward)), QString(), miniPage_);
                            miniPinBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("window-pin")), QString(), miniPage_);
                            miniPinBtn_->setCheckable(true);
                            miniPinBtn_->setToolTip(QStringLiteral("Always on Top"));
                            auto *miniLyrBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("view-fullscreen")), QString(), miniPage_);
                            miniLyrBtn->setToolTip(QStringLiteral("Lyricist Mode"));
                            auto *miniExpandBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("view-fullscreen"), style()->standardIcon(QStyle::SP_TitleBarMaxButton)), QStringLiteral("Full"), miniPage_);
                            miniExpandBtn->setToolTip(QStringLiteral("Return to Full View (Ctrl+M)"));

                            for (QPushButton *b : {miniPrevBtn_, miniPlayBtn_, miniNextBtn_, miniPinBtn_, miniLyrBtn}) {
                                b->setFixedSize(28, 24);
                            }
                            miniExpandBtn->setFixedHeight(24);

                            connect(miniPrevBtn_, &QPushButton::clicked, this, &MainWindow::playPrev);
                            connect(miniPlayBtn_, &QPushButton::clicked, this, &MainWindow::togglePlayPause);
                            connect(miniNextBtn_, &QPushButton::clicked, this, [this]() { playNext(false); });
                            connect(miniPinBtn_, &QPushButton::clicked, this, &MainWindow::toggleMiniPin);
                            connect(miniLyrBtn, &QPushButton::clicked, this, &MainWindow::enterLyricistMode);
                            connect(miniExpandBtn, &QPushButton::clicked, this, &MainWindow::exitMiniMode);

                            miniCtrlRow->addWidget(miniPrevBtn_);
                            miniCtrlRow->addWidget(miniPlayBtn_);
                            miniCtrlRow->addWidget(miniNextBtn_);
                            miniCtrlRow->addStretch();
                            miniCtrlRow->addWidget(miniPinBtn_);
                            miniCtrlRow->addWidget(miniLyrBtn);
                            miniCtrlRow->addWidget(miniExpandBtn);

                            miniCenter->addWidget(miniTitle_);
                            miniCenter->addWidget(miniArtist_);
                            miniCenter->addLayout(miniSeekRow);
                            miniCenter->addLayout(miniCtrlRow);
                            miniOuter->addLayout(miniCenter, 1);

                            rootStack_->addWidget(miniPage_);
                            statusBar()->showMessage(QStringLiteral("Ready."));
    }

    void MainWindow::setupShortcuts() {
        auto *scSpace = new QShortcut(QKeySequence(Qt::Key_Space), this);
        scSpace->setContext(Qt::WindowShortcut);
        connect(scSpace, &QShortcut::activated, this, [this]() {
            if (!searchEdit_->hasFocus()) togglePlayPause();
        });

            auto *scLyr = new QShortcut(QKeySequence(Qt::Key_F11), this);
            connect(scLyr, &QShortcut::activated, this, [this]() {
                if (rootStack_->currentWidget() == lyricistWidget_) exitLyricistMode();
                else enterLyricistMode();
            });

                auto *scL = new QShortcut(QKeySequence(Qt::Key_L), this);
                connect(scL, &QShortcut::activated, this, [this]() {
                    if (searchEdit_->hasFocus()) return;
                    if (rootStack_->currentWidget() == lyricistWidget_) exitLyricistMode();
                    else enterLyricistMode();
                });

                    auto *scMini = new QShortcut(QKeySequence(QStringLiteral("Ctrl+M")), this);
                    connect(scMini, &QShortcut::activated, this, &MainWindow::toggleMiniMode);

                    auto *scFind = new QShortcut(QKeySequence::Find, this);
                    connect(scFind, &QShortcut::activated, this, [this]() {
                        if (rootStack_->currentWidget() == normalPage_) {
                            searchEdit_->setFocus();
                            searchEdit_->selectAll();
                        }
                    });

                    auto *scLeft = new QShortcut(QKeySequence(Qt::Key_Left), this);
                    connect(scLeft, &QShortcut::activated, this, [this]() {
                        if (!searchEdit_->hasFocus()) seekActiveMs(std::max<qint64>(0, currentPositionMs() - 5000));
                    });
                        auto *scRight = new QShortcut(QKeySequence(Qt::Key_Right), this);
                        connect(scRight, &QShortcut::activated, this, [this]() {
                            if (!searchEdit_->hasFocus()) seekActiveMs(std::min<qint64>(currentDurationMs(), currentPositionMs() + 5000));
                        });
    }

    void MainWindow::loadSettings() {
        auto s = makeAppSettings();
        currentDir_ = s.value(QStringLiteral("library/lastDir")).toString();

        showTableHeader_ = s.value(QStringLiteral("ui/showTableHeader"), true).toBool();
        trackTable_->horizontalHeader()->setVisible(showTableHeader_);
        if (showHeaderAction_) {
            showHeaderAction_->blockSignals(true);
            showHeaderAction_->setChecked(showTableHeader_);
            showHeaderAction_->blockSignals(false);
        }

        hideErrors_ = s.value(QStringLiteral("ui/hideErrors"), false).toBool();
        proxy_->setHideErrors(hideErrors_);
        if (hideErrorsAction_) {
            hideErrorsAction_->blockSignals(true);
            hideErrorsAction_->setChecked(hideErrors_);
            hideErrorsAction_->blockSignals(false);
        }

        gaplessEnabled_ = s.value(QStringLiteral("audio/gapless"), true).toBool();
        if (gaplessAction_) {
            gaplessAction_->blockSignals(true);
            gaplessAction_->setChecked(gaplessEnabled_);
            gaplessAction_->blockSignals(false);
        }

        enableTray_ = s.value(QStringLiteral("ui/enableTray"), false).toBool();
        if (trayAction_) {
            trayAction_->blockSignals(true);
            trayAction_->setChecked(enableTray_ && QSystemTrayIcon::isSystemTrayAvailable());
            trayAction_->blockSignals(false);
        }

        miniAlwaysOnTop_ = s.value(QStringLiteral("ui/miniAlwaysOnTop"), false).toBool();
        if (miniPinBtn_) {
            miniPinBtn_->blockSignals(true);
            miniPinBtn_->setChecked(miniAlwaysOnTop_);
            miniPinBtn_->blockSignals(false);
        }

        const int vol = std::clamp(s.value(QStringLiteral("audio/volume"), 75).toInt(), 0, 100);
        volumeSlider_->blockSignals(true);
        volumeSlider_->setValue(vol);
        volumeSlider_->blockSignals(false);
        applyVolumeToDecks(vol);
        mpris_->updateVolume(vol / 100.0);

        shuffle_ = s.value(QStringLiteral("audio/shuffle"), false).toBool();
        shuffleBtn_->blockSignals(true);
        shuffleBtn_->setChecked(shuffle_);
        shuffleBtn_->blockSignals(false);

        repeatMode_ = static_cast<RepeatMode>(s.value(QStringLiteral("audio/repeat"), 0).toInt());
        repeatBtn_->setText(repeatMode_ == RepeatMode::One ? QStringLiteral("Repeat: One")
        : repeatMode_ == RepeatMode::All ? QStringLiteral("Repeat: All")
        : QStringLiteral("Repeat: Off"));

        LyricistBgConfig cfg;
        cfg.mode = static_cast<LyricistBgMode>(s.value(QStringLiteral("lyricist/bgMode"), 0).toInt());
        cfg.customColor = QColor(s.value(QStringLiteral("lyricist/customColor"), QStringLiteral("#1a171d")).toString());
        cfg.customImagePath = s.value(QStringLiteral("lyricist/customImage")).toString();
        cfg.dimPercent = s.value(QStringLiteral("lyricist/dimPercent"), 58).toInt();
        lyricistWidget_->setBackgroundConfig(cfg);

        recapConfig_.bgMode = std::clamp(s.value(QStringLiteral("recap/bgMode"), 0).toInt(), 0, 1);
        const QString rc = s.value(QStringLiteral("recap/customColor"), QStringLiteral("#1a171d")).toString();
        recapConfig_.customColor = QColor(rc).isValid() ? QColor(rc) : QColor(QStringLiteral("#1a171d"));

        eqConfig_.preset = s.value(QStringLiteral("eq/preset"), QStringLiteral("Flat")).toString();
        const QString rawBands = s.value(QStringLiteral("eq/bands")).toString();
        if (!rawBands.isEmpty()) {
            QVector<int> parsed;
            for (const QString &part : rawBands.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                parsed.push_back(std::clamp(part.toInt(), -12, 12));
            }
            if (parsed.size() == 10) eqConfig_.bands = parsed;
        }

        const int effMode = std::clamp(s.value(QStringLiteral("effects/speedMode"), 0).toInt(), 0, 2);
        effectsConfig_.speedMode = static_cast<SpeedEffectMode>(effMode);
        effectsConfig_.nightcoreSpeed = std::clamp(s.value(QStringLiteral("effects/nightcoreSpeed"), 1.25).toFloat(), 1.05f, 1.60f);
        effectsConfig_.daycoreSpeed = std::clamp(s.value(QStringLiteral("effects/daycoreSpeed"), 0.80).toFloat(), 0.55f, 0.95f);
        effectsConfig_.reverbEnabled = s.value(QStringLiteral("effects/reverbEnabled"), false).toBool();
        effectsConfig_.reverbRoomSize = std::clamp(s.value(QStringLiteral("effects/reverbRoomSize"), 0.55).toFloat(), 0.0f, 1.0f);
        effectsConfig_.reverbDamping = std::clamp(s.value(QStringLiteral("effects/reverbDamping"), 0.45).toFloat(), 0.0f, 1.0f);
        effectsConfig_.reverbWet = std::clamp(s.value(QStringLiteral("effects/reverbWet"), 0.30).toFloat(), 0.0f, 1.0f);
        effectsConfig_.reverbDry = std::clamp(s.value(QStringLiteral("effects/reverbDry"), 0.85).toFloat(), 0.0f, 1.0f);
        effectsConfig_.reverbDecay = std::clamp(s.value(QStringLiteral("effects/reverbDecay"), 0.55).toFloat(), 0.0f, 1.0f);
        if (effectsEngine_) effectsEngine_->setEffectsConfig(effectsConfig_);
        updateEffectsButtonUi();

        updateVolumeIcon();
    }

    void MainWindow::saveSettings() {
        auto s = makeAppSettings();
        s.setValue(QStringLiteral("library/lastDir"), currentDir_);
        s.setValue(QStringLiteral("ui/showTableHeader"), showTableHeader_);
        s.setValue(QStringLiteral("ui/hideErrors"), hideErrors_);
        s.setValue(QStringLiteral("ui/enableTray"), enableTray_);
        s.setValue(QStringLiteral("ui/miniAlwaysOnTop"), miniAlwaysOnTop_);
        s.setValue(QStringLiteral("audio/volume"), volumeSlider_->value());
        s.setValue(QStringLiteral("audio/shuffle"), shuffle_);
        s.setValue(QStringLiteral("audio/repeat"), static_cast<int>(repeatMode_));
        s.setValue(QStringLiteral("audio/gapless"), gaplessEnabled_);

        const auto cfg = lyricistWidget_->backgroundConfig();
        s.setValue(QStringLiteral("lyricist/bgMode"), static_cast<int>(cfg.mode));
        s.setValue(QStringLiteral("lyricist/customColor"), cfg.customColor.name());
        s.setValue(QStringLiteral("lyricist/customImage"), cfg.customImagePath);
        s.setValue(QStringLiteral("lyricist/dimPercent"), cfg.dimPercent);

        s.setValue(QStringLiteral("recap/bgMode"), recapConfig_.bgMode);
        s.setValue(QStringLiteral("recap/customColor"), recapConfig_.customColor.name());

        s.setValue(QStringLiteral("eq/preset"), eqConfig_.preset);
        QStringList bandStrs;
        for (int b : eqConfig_.bands) bandStrs << QString::number(b);
        s.setValue(QStringLiteral("eq/bands"), bandStrs.join(QLatin1Char(',')));

        s.setValue(QStringLiteral("effects/speedMode"), static_cast<int>(effectsConfig_.speedMode));
        s.setValue(QStringLiteral("effects/nightcoreSpeed"), static_cast<double>(effectsConfig_.nightcoreSpeed));
        s.setValue(QStringLiteral("effects/daycoreSpeed"), static_cast<double>(effectsConfig_.daycoreSpeed));
        s.setValue(QStringLiteral("effects/reverbEnabled"), effectsConfig_.reverbEnabled);
        s.setValue(QStringLiteral("effects/reverbRoomSize"), static_cast<double>(effectsConfig_.reverbRoomSize));
        s.setValue(QStringLiteral("effects/reverbDamping"), static_cast<double>(effectsConfig_.reverbDamping));
        s.setValue(QStringLiteral("effects/reverbWet"), static_cast<double>(effectsConfig_.reverbWet));
        s.setValue(QStringLiteral("effects/reverbDry"), static_cast<double>(effectsConfig_.reverbDry));
        s.setValue(QStringLiteral("effects/reverbDecay"), static_cast<double>(effectsConfig_.reverbDecay));
        s.sync();
    }

    QString MainWindow::sessionFilePath() const {
        const QString cacheDir = QDir::home().filePath(QStringLiteral(".cache/xotic-stereoz"));
        QDir().mkpath(cacheDir);
        return QDir(cacheDir).filePath(QStringLiteral("session.json"));
    }

    void MainWindow::saveSession() {
        QJsonObject obj;
        obj.insert(QStringLiteral("version"), 1);
        obj.insert(QStringLiteral("activeFilePath"), hasCurrentTrack_ ? currentTrack_.filePath : QString());
        obj.insert(QStringLiteral("positionMs"), hasCurrentTrack_ ? currentPositionMs() : 0);
        obj.insert(QStringLiteral("currentQueueIdx"), currentQueueIdx_);
        obj.insert(QStringLiteral("activeTabIdx"), rightTabs_->currentIndex());

        QJsonArray qArr;
        for (const TrackInfo &t : queue_) qArr.append(t.filePath);
        obj.insert(QStringLiteral("queuePaths"), qArr);

        QFile f(sessionFilePath());
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
        }
    }

    void MainWindow::loadSession() {
        QFile f(sessionFilePath());
        if (!f.open(QIODevice::ReadOnly)) return;
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (!doc.isObject()) return;
        const QJsonObject obj = doc.object();

        const int tabIdx = obj.value(QStringLiteral("activeTabIdx")).toInt(0);
        if (tabIdx >= 0 && tabIdx < rightTabs_->count()) rightTabs_->setCurrentIndex(tabIdx);

        const QJsonArray qArr = obj.value(QStringLiteral("queuePaths")).toArray();
        if (!qArr.isEmpty()) {
            QVector<TrackInfo> restoredQ;
            restoredQ.reserve(qArr.size());
            for (const QJsonValue &v : qArr) {
                const QString fp = v.toString();
                if (fp.isEmpty() || !QFileInfo::exists(fp)) continue;
                const int row = model_->findRowByPath(fp);
                if (row >= 0) restoredQ.push_back(*model_->trackAt(row));
                else restoredQ.push_back(metadata::readTrackInfo(fp));
            }
            if (!restoredQ.isEmpty()) {
                queue_ = std::move(restoredQ);
                refreshQueueListWidget();
            }
        }

        const QString activeFp = obj.value(QStringLiteral("activeFilePath")).toString();
        const qint64 savedPosMs = obj.value(QStringLiteral("positionMs")).toVariant().toLongLong();
        if (activeFp.isEmpty() || !QFileInfo::exists(activeFp)) return;

        int foundIdx = -1;
        for (int i = 0; i < queue_.size(); ++i) {
            if (queue_[i].filePath == activeFp) {
                foundIdx = i;
                break;
            }
        }

        if (foundIdx >= 0) {
            currentQueueIdx_ = foundIdx;
            currentTrack_ = queue_[foundIdx];
        } else {
            const int row = model_->findRowByPath(activeFp);
            currentTrack_ = (row >= 0) ? *model_->trackAt(row) : metadata::readTrackInfo(activeFp);
            queue_.prepend(currentTrack_);
            currentQueueIdx_ = 0;
        }

        hasCurrentTrack_ = true;
        playCountedForCurrent_ = false;
        listenedMs_ = 0;
        pendingSeekAfterLoadMs_ = savedPosMs > 1000 ? savedPosMs : -1;

        currentDetails_ = metadata::readMediaDetails(currentTrack_.filePath);
        currentExtMeta_ = metadata::readExtendedMeta(currentTrack_.filePath);
        model_->setActivePath(currentTrack_.filePath);
        model_->setLyricsBadge(currentTrack_.filePath, currentDetails_.hasLyrics(), currentDetails_.isSynced);
        updateCurrentSongHeader();
        updateDetailTab();
        updateMiniModeUi();
        lyricistWidget_->setTrack(currentTrack_, currentDetails_);
        mpris_->updateTrack(currentTrack_, currentDetails_.coverArt, static_cast<qint64>(currentTrack_.durationSec) * 1000);
        refreshQueueListWidget();
        updateTrayMenu();

        if (isUsingEffectsEngine()) {
            effectsEngine_->loadTrack(currentTrack_.filePath, savedPosMs > 1000 ? savedPosMs : 0, false);
        } else {
            player_->setSource(QUrl::fromLocalFile(currentTrack_.filePath));
        }
        if (savedPosMs > 1000) {
            curTimeLabel_->setText(formatDurationMs(savedPosMs));
            if (miniTimeLabel_) {
                miniTimeLabel_->setText(QStringLiteral("%1 / %2").arg(formatDurationMs(savedPosMs),
                                                                      formatDurationSec(currentTrack_.durationSec)));
            }
        }
    }

    void MainWindow::invalidateGaplessPreload() {
        preloadedQueueIdx_ = -1;
        if (standbyPlayer_) {
            standbyPlayer_->stop();
            standbyPlayer_->setSource(QUrl());
        }
    }

    int MainWindow::peekNextQueueIndex() {
        if (queue_.isEmpty()) return -1;
        if (repeatMode_ == RepeatMode::One && currentQueueIdx_ >= 0) return currentQueueIdx_;
        if (shuffle_ && queue_.size() > 1) {
            int nextIdx = currentQueueIdx_;
            while (nextIdx == currentQueueIdx_) {
                nextIdx = QRandomGenerator::global()->bounded(static_cast<int>(queue_.size()));
            }
            return nextIdx;
        }
        int nextIdx = currentQueueIdx_ + 1;
        if (nextIdx >= queue_.size()) {
            return (repeatMode_ == RepeatMode::All) ? 0 : -1;
        }
        return nextIdx;
    }

    void MainWindow::preloadNextForGapless() {
        if (!gaplessEnabled_ || isUsingEffectsEngine() || queue_.isEmpty()) return;
        const int nextIdx = peekNextQueueIndex();
        if (nextIdx < 0 || nextIdx >= queue_.size()) {
            invalidateGaplessPreload();
            return;
        }
        if (preloadedQueueIdx_ == nextIdx &&
            (standbyPlayer_->mediaStatus() == QMediaPlayer::LoadedMedia ||
            standbyPlayer_->mediaStatus() == QMediaPlayer::BufferedMedia)) {
            return;
            }

            preloadedQueueIdx_ = nextIdx;
        standbyAudio_->setVolume(currentLinearVolume());
        standbyAudio_->setMuted(audioOutput_->isMuted());
        standbyPlayer_->setSource(QUrl::fromLocalFile(queue_[nextIdx].filePath));
    }

    void MainWindow::handoffToStandbyDeck() {
        if (preloadedQueueIdx_ < 0 || preloadedQueueIdx_ >= queue_.size()) {
            playNext(true);
            return;
        }

        const int nextIdx = preloadedQueueIdx_;
        preloadedQueueIdx_ = -1;

        standbyAudio_->setVolume(currentLinearVolume());
        standbyAudio_->setMuted(audioOutput_->isMuted());
        standbyPlayer_->setPosition(0);
        standbyPlayer_->play();

        std::swap(player_, standbyPlayer_);
        std::swap(audioOutput_, standbyAudio_);

        standbyPlayer_->stop();
        standbyPlayer_->setSource(QUrl());

        currentQueueIdx_ = nextIdx;
        currentTrack_ = queue_[nextIdx];
        hasCurrentTrack_ = true;
        playCountedForCurrent_ = false;
        listenedMs_ = 0;
        pendingSeekAfterLoadMs_ = -1;

        const QIcon pauseIcon = QIcon::fromTheme(QStringLiteral("media-playback-pause"),
                                                 style()->standardIcon(QStyle::SP_MediaPause));
        playBtn_->setIcon(pauseIcon);
        if (miniPlayBtn_) miniPlayBtn_->setIcon(pauseIcon);
        seekSlider_->setRange(0, static_cast<int>(player_->duration()));
        if (miniSeekSlider_) miniSeekSlider_->setRange(0, static_cast<int>(player_->duration()));
        totTimeLabel_->setText(formatDurationMs(player_->duration()));
        lyricistWidget_->setPlaybackState(true);
        if (vizDialog_) vizDialog_->setPlaying(true);
        mpris_->updatePlaybackStatus(QStringLiteral("Playing"));
        syncPollTimer_.start();

        currentDetails_ = metadata::readMediaDetails(currentTrack_.filePath);
        currentExtMeta_ = metadata::readExtendedMeta(currentTrack_.filePath);
        model_->setActivePath(currentTrack_.filePath);
        model_->setLyricsBadge(currentTrack_.filePath, currentDetails_.hasLyrics(), currentDetails_.isSynced);
        updateCurrentSongHeader();
        updateDetailTab();
        updateMiniModeUi();
        lyricistWidget_->setTrack(currentTrack_, currentDetails_);
        mpris_->updateTrack(currentTrack_, currentDetails_.coverArt, static_cast<qint64>(currentTrack_.durationSec) * 1000);
        refreshQueueListWidget();
        updateTrayMenu();
        saveSession();
        statusBar()->showMessage(QStringLiteral("Playing (gapless): %1 — %2").arg(currentTrack_.displayTitle(), currentTrack_.displayArtist()));

        QTimer::singleShot(400, this, [this]() {
            if (gaplessEnabled_ && player_->playbackState() == QMediaPlayer::PlayingState) {
                preloadNextForGapless();
            }
        });
    }

    void MainWindow::chooseFolder() {
        const QString startDir = currentDir_.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::MusicLocation) : currentDir_;
        const QString picked = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Music Directory"), startDir);
        if (!picked.isEmpty()) startScan(picked);
    }

    void MainWindow::startScan(const QString &dirPath) {
        if (scanWatcher_.isRunning()) return;
        currentDir_ = dirPath;
        saveSettings();
        dirInfoLabel_->setText(QStringLiteral("Scanning..."));
        statusBar()->showMessage(QStringLiteral("Scanning %1 ...").arg(dirPath));
        scanWatcher_.setFuture(QtConcurrent::run(scanDirectoryRecursive, dirPath));
    }

    void MainWindow::onScanFinished() {
        const QVector<TrackInfo> scanned = scanWatcher_.result();
        model_->setTracks(scanned);
        saveLibraryCache(currentDir_, scanned);
        writeErrorLogFile(scanned);

        int errCount = 0;
        for (const auto &t : scanned) if (t.hasError) ++errCount;

        dirInfoLabel_->setText(errCount > 0
        ? QStringLiteral("%1 tracks (%2 err)").arg(scanned.size()).arg(errCount)
        : QStringLiteral("%1 tracks").arg(scanned.size()));
        statusBar()->showMessage(errCount > 0
        ? QStringLiteral("Loaded %1 tracks (%2 unreadable, logged to error_tracks.log).").arg(scanned.size()).arg(errCount)
        : QStringLiteral("Loaded & cached %1 tracks.").arg(scanned.size()), 5000);

        if (queue_.isEmpty() && !scanned.isEmpty()) {
            queue_ = scanned;
            refreshQueueListWidget();
        }

        if (pendingSessionRestore_) {
            pendingSessionRestore_ = false;
            loadSession();
        }
    }

    void MainWindow::playFromLibraryRow(int sourceRow) {
        const TrackInfo *clicked = model_->trackAt(sourceRow);
        if (!clicked) return;

        queue_.clear();
        int targetIdx = 0;
        for (int i = 0; i < proxy_->rowCount(); ++i) {
            const int sRow = proxy_->mapToSource(proxy_->index(i, 0)).row();
            if (const TrackInfo *t = model_->trackAt(sRow)) {
                if (t->filePath == clicked->filePath) targetIdx = static_cast<int>(queue_.size());
                queue_.push_back(*t);
            }
        }
        invalidateGaplessPreload();
        refreshQueueListWidget();
        playTrackAtQueueIndex(targetIdx);
    }

    void MainWindow::playTrackAtQueueIndex(int queueIdx) {
        if (queueIdx < 0 || queueIdx >= queue_.size()) return;
        invalidateGaplessPreload();
        currentQueueIdx_ = queueIdx;
        currentTrack_ = queue_[queueIdx];
        hasCurrentTrack_ = true;
        loadAndPlayCurrentTrack();
    }

    void MainWindow::loadAndPlayCurrentTrack() {
        playCountedForCurrent_ = false;
        listenedMs_ = 0;
        pendingSeekAfterLoadMs_ = -1;

        currentDetails_ = metadata::readMediaDetails(currentTrack_.filePath);
        currentExtMeta_ = metadata::readExtendedMeta(currentTrack_.filePath);
        model_->setActivePath(currentTrack_.filePath);
        model_->setLyricsBadge(currentTrack_.filePath, currentDetails_.hasLyrics(), currentDetails_.isSynced);
        updateCurrentSongHeader();
        updateDetailTab();
        updateMiniModeUi();
        lyricistWidget_->setTrack(currentTrack_, currentDetails_);
        mpris_->updateTrack(currentTrack_, currentDetails_.coverArt, static_cast<qint64>(currentTrack_.durationSec) * 1000);
        refreshQueueListWidget();
        updateTrayMenu();

        if (isUsingEffectsEngine()) {
            effectsEngine_->loadTrack(currentTrack_.filePath, 0, true);
        } else {
            player_->setSource(QUrl::fromLocalFile(currentTrack_.filePath));
            player_->play();
        }
        saveSession();
        statusBar()->showMessage(QStringLiteral("Playing: %1 — %2").arg(currentTrack_.displayTitle(), currentTrack_.displayArtist()));
    }

    void MainWindow::togglePlayPause() {
        if (!hasCurrentTrack_) {
            if (!queue_.isEmpty()) playTrackAtQueueIndex(0);
            return;
        }
        if (isCurrentlyPlaying()) pauseActive();
        else playActive();
    }

    void MainWindow::playNext(bool fromAutoEnd) {
        if (queue_.isEmpty()) return;
        if (fromAutoEnd && repeatMode_ == RepeatMode::One && currentQueueIdx_ >= 0) {
            playCountedForCurrent_ = false;
            listenedMs_ = 0;
            seekActiveMs(0);
            playActive();
            return;
        }
        if (shuffle_ && queue_.size() > 1) {
            int nextIdx = (preloadedQueueIdx_ >= 0 && preloadedQueueIdx_ < queue_.size())
            ? preloadedQueueIdx_
            : currentQueueIdx_;
            while (nextIdx == currentQueueIdx_) {
                nextIdx = QRandomGenerator::global()->bounded(static_cast<int>(queue_.size()));
            }
            playTrackAtQueueIndex(nextIdx);
            return;
        }
        int nextIdx = currentQueueIdx_ + 1;
        if (nextIdx >= queue_.size()) {
            if (repeatMode_ == RepeatMode::All || !fromAutoEnd) nextIdx = 0;
            else {
                stopActive();
                return;
            }
        }
        playTrackAtQueueIndex(nextIdx);
    }

    void MainWindow::playPrev() {
        if (queue_.isEmpty()) return;
        if (currentPositionMs() > 4000) {
            seekActiveMs(0);
            return;
        }
        int prevIdx = currentQueueIdx_ - 1;
        if (prevIdx < 0) prevIdx = static_cast<int>(queue_.size()) - 1;
        playTrackAtQueueIndex(prevIdx);
    }

    void MainWindow::toggleShuffle() {
        shuffle_ = shuffleBtn_->isChecked();
        invalidateGaplessPreload();
        if (gaplessEnabled_ && player_->playbackState() == QMediaPlayer::PlayingState) preloadNextForGapless();
        saveSettings();
    }

    void MainWindow::cycleRepeat() {
        repeatMode_ = static_cast<RepeatMode>((static_cast<int>(repeatMode_) + 1) % 3);
        repeatBtn_->setText(repeatMode_ == RepeatMode::One ? QStringLiteral("Repeat: One")
        : repeatMode_ == RepeatMode::All ? QStringLiteral("Repeat: All")
        : QStringLiteral("Repeat: Off"));
        invalidateGaplessPreload();
        if (gaplessEnabled_ && player_->playbackState() == QMediaPlayer::PlayingState) preloadNextForGapless();
        saveSettings();
    }

    void MainWindow::refreshQueueListWidget() {
        queueList_->clear();
        for (int i = 0; i < queue_.size(); ++i) {
            const TrackInfo &t = queue_[i];
            const QString prefix = (i == currentQueueIdx_) ? QStringLiteral("▶ ") : QStringLiteral("");
            auto *item = new QListWidgetItem(
                QStringLiteral("%1%2\n   %3").arg(prefix, t.displayTitle(), t.displayArtist()), queueList_);
            if (i == currentQueueIdx_) {
                QFont f = item->font();
                f.setBold(true);
                item->setFont(f);
                item->setForeground(palette().color(QPalette::Highlight));
            }
        }
        if (currentQueueIdx_ >= 0 && currentQueueIdx_ < queueList_->count()) {
            queueList_->scrollToItem(queueList_->item(currentQueueIdx_));
        }
    }

    void MainWindow::refreshPlaylistsUi() {
        const int prev = playlistCombo_->currentIndex();
        playlistCombo_->blockSignals(true);
        playlistCombo_->clear();
        for (const Playlist &pl : playlistStore_.playlists()) {
            playlistCombo_->addItem(pl.name);
        }
        playlistCombo_->blockSignals(false);
        if (playlistCombo_->count() > 0) {
            playlistCombo_->setCurrentIndex(std::clamp(prev, 0, playlistCombo_->count() - 1));
        }
        refreshSelectedPlaylistTracks();
    }

    void MainWindow::refreshSelectedPlaylistTracks() {
        playlistTracksList_->clear();
        const int idx = playlistCombo_->currentIndex();
        if (idx < 0 || idx >= playlistStore_.playlists().size()) return;
        for (const QString &fp : playlistStore_.playlists()[idx].filePaths) {
            const int row = model_->findRowByPath(fp);
            if (row >= 0) {
                const TrackInfo *t = model_->trackAt(row);
                playlistTracksList_->addItem(QStringLiteral("%1 — %2").arg(t->displayTitle(), t->displayArtist()));
            } else {
                playlistTracksList_->addItem(QFileInfo(fp).completeBaseName());
            }
        }
    }

    void MainWindow::importM3uDialog() {
        const QString path = QFileDialog::getOpenFileName(
            nullptr, QStringLiteral("Load M3U / M3U8 Playlist"),
                                                          currentDir_.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::MusicLocation) : currentDir_,
                                                          QStringLiteral("M3U Playlists (*.m3u *.m3u8);;All Files (*)"));
        if (path.isEmpty()) return;

        const int newIdx = playlistStore_.importM3u(path);
        if (newIdx < 0) {
            QMessageBox::warning(nullptr, QStringLiteral("Load Playlist"),
                                 QStringLiteral("Could not load any tracks from the selected M3U/M3U8 file."));
            return;
        }
        refreshPlaylistsUi();
        playlistCombo_->setCurrentIndex(newIdx);
        rightTabs_->setCurrentIndex(1);
        statusBar()->showMessage(QStringLiteral("Imported playlist \"%1\".").arg(playlistStore_.playlists()[newIdx].name), 4000);
    }

    void MainWindow::exportM3uDialog() {
        const int idx = playlistCombo_->currentIndex();
        if (idx < 0 || idx >= playlistStore_.playlists().size()) {
            statusBar()->showMessage(QStringLiteral("No playlist selected to export."), 3000);
            return;
        }
        const QString defaultDir = currentDir_.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::MusicLocation) : currentDir_;
        const QString suggested = QDir(defaultDir).filePath(playlistStore_.playlists()[idx].name + QStringLiteral(".m3u8"));
        QString path = QFileDialog::getSaveFileName(
            nullptr, QStringLiteral("Save Playlist as M3U/M3U8"), suggested,
                                                    QStringLiteral("M3U8 Playlist (*.m3u8);;M3U Playlist (*.m3u)"));
        if (path.isEmpty()) return;
        if (!path.endsWith(QStringLiteral(".m3u"), Qt::CaseInsensitive) &&
            !path.endsWith(QStringLiteral(".m3u8"), Qt::CaseInsensitive)) {
            path += QStringLiteral(".m3u8");
            }

            if (playlistStore_.exportM3u(idx, path, model_)) {
                statusBar()->showMessage(QStringLiteral("Saved playlist to %1").arg(QFileInfo(path).fileName()), 4000);
            } else {
                QMessageBox::warning(nullptr, QStringLiteral("Save Playlist"),
                                     QStringLiteral("Failed to write playlist file."));
            }
    }

    void MainWindow::showLibraryContextMenu(const QPoint &pos) {
        const auto selected = trackTable_->selectionModel()->selectedRows();
        if (selected.isEmpty()) return;

        QVector<TrackInfo> picks;
        for (const QModelIndex &pIdx : selected) {
            if (const TrackInfo *t = model_->trackAt(proxy_->mapToSource(pIdx).row()))
                picks.push_back(*t);
        }
        if (picks.isEmpty()) return;

        QMenu menu(this);
        menu.addAction(QIcon::fromTheme(QStringLiteral("media-playback-start")), QStringLiteral("Play Now"), this, [this, selected]() {
            playFromLibraryRow(proxy_->mapToSource(selected.first()).row());
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("go-next")), QStringLiteral("Play Next in Current Queue"), this, [this, picks]() {
            int insertPos = (currentQueueIdx_ >= 0 && currentQueueIdx_ < queue_.size()) ? (currentQueueIdx_ + 1) : 0;
            for (const auto &t : picks) {
                queue_.insert(insertPos++, t);
            }
            invalidateGaplessPreload();
            refreshQueueListWidget();
            rightTabs_->setCurrentIndex(0);
            if (gaplessEnabled_ && player_->playbackState() == QMediaPlayer::PlayingState) preloadNextForGapless();
            statusBar()->showMessage(QStringLiteral("Added %1 track(s) to play next.").arg(picks.size()), 3000);
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("list-add")), QStringLiteral("Add to Queue"), this, [this, picks]() {
            for (const auto &t : picks) queue_.push_back(t);
            invalidateGaplessPreload();
            refreshQueueListWidget();
            rightTabs_->setCurrentIndex(0);
            if (gaplessEnabled_ && player_->playbackState() == QMediaPlayer::PlayingState) preloadNextForGapless();
        });
            menu.addAction(QIcon::fromTheme(QStringLiteral("document-edit")), QStringLiteral("Edit Tags..."), this, [this, picks]() {
                const TrackInfo target = picks.first();
                const QString oldPath = target.filePath;
                TagEditorDialog dlg(target, nullptr);
                if (dlg.exec() == QDialog::Accepted) {
                    const QString newPath = dlg.resultFilePath();
                    if (dlg.fileWasRenamed()) {
                        for (auto &qt : queue_) {
                            if (qt.filePath == oldPath) qt.filePath = newPath;
                        }
                        if (hasCurrentTrack_ && currentTrack_.filePath == oldPath) {
                            const qint64 pos = currentPositionMs();
                            const bool wasPlaying = isCurrentlyPlaying();
                            currentTrack_.filePath = newPath;
                            if (isUsingEffectsEngine()) {
                                effectsEngine_->loadTrack(newPath, pos, wasPlaying);
                            } else {
                                pendingSeekAfterLoadMs_ = pos;
                                player_->setSource(QUrl::fromLocalFile(newPath));
                                if (wasPlaying) player_->play();
                            }
                        }
                        if (!currentDir_.isEmpty()) startScan(currentDir_);
                    } else {
                        if (hasCurrentTrack_ && currentTrack_.filePath == oldPath) {
                            currentTrack_ = metadata::readTrackInfo(newPath);
                            currentDetails_ = metadata::readMediaDetails(newPath);
                            currentExtMeta_ = metadata::readExtendedMeta(newPath);
                            updateCurrentSongHeader();
                            updateDetailTab();
                            updateMiniModeUi();
                            lyricistWidget_->setTrack(currentTrack_, currentDetails_);
                        }
                        if (!currentDir_.isEmpty()) startScan(currentDir_);
                    }
                    refreshQueueListWidget();
                    statusBar()->showMessage(QStringLiteral("Music tags updated!"), 4000);
                }
            });

            auto *plMenu = menu.addMenu(QIcon::fromTheme(QStringLiteral("folder-favorites")), QStringLiteral("Add to Playlist"));
            for (int i = 0; i < playlistStore_.playlists().size(); ++i) {
                plMenu->addAction(playlistStore_.playlists()[i].name, this, [this, i, picks]() {
                    for (const auto &t : picks) playlistStore_.addTrack(i, t.filePath);
                    if (playlistCombo_->currentIndex() == i) refreshSelectedPlaylistTracks();
                });
            }
            if (!playlistStore_.playlists().isEmpty()) plMenu->addSeparator();
            plMenu->addAction(QStringLiteral("New Playlist..."), this, [this, picks]() {
                bool ok = false;
                const QString name = QInputDialog::getText(nullptr, QStringLiteral("New Playlist"), QStringLiteral("Playlist name:"), QLineEdit::Normal, {}, &ok);
                if (ok && playlistStore_.createPlaylist(name)) {
                    const int idx = playlistStore_.indexOf(name.trimmed());
                    for (const auto &t : picks) playlistStore_.addTrack(idx, t.filePath);
                    refreshPlaylistsUi();
                    playlistCombo_->setCurrentIndex(idx);
                    rightTabs_->setCurrentIndex(1);
                }
            });

            menu.addSeparator();
            menu.addAction(QIcon::fromTheme(QStringLiteral("audio-x-generic")), QStringLiteral("Send to Mashup Track A"), this, [this, picks]() {
                openMashupDialog(0, &picks.first());
            });
            menu.addAction(QIcon::fromTheme(QStringLiteral("audio-x-generic")), QStringLiteral("Send to Mashup Track B"), this, [this, picks]() {
                openMashupDialog(1, &picks.first());
            });

            menu.addSeparator();
            menu.addAction(QIcon::fromTheme(QStringLiteral("view-fullscreen")), QStringLiteral("Play in Lyricist Mode"), this, [this, selected]() {
                playFromLibraryRow(proxy_->mapToSource(selected.first()).row());
                enterLyricistMode();
            });
            menu.addAction(QIcon::fromTheme(QStringLiteral("document-open-folder")), QStringLiteral("Open Containing Folder"), this, [picks]() {
                QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(picks.first().filePath).absolutePath()));
            });

            menu.exec(trackTable_->viewport()->mapToGlobal(pos));
    }

    void MainWindow::showErrorLogDialog() {
        writeErrorLogFile(model_->tracks());
        QString logText;
        QFile f(errorLogFilePath());
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            logText = QString::fromUtf8(f.readAll());
        }

        auto *dlg = new QDialog(nullptr, Qt::Window);
        dlg->setAttribute(Qt::WA_DeleteOnClose, true);
        dlg->setWindowTitle(QStringLiteral("Error Track Log"));
        dlg->setWindowIcon(makeAppIcon());
        dlg->resize(620, 380);
        auto *lay = new QVBoxLayout(dlg);

        auto *info = new QLabel(QStringLiteral("Log file: %1").arg(errorLogFilePath()), dlg);
        info->setTextInteractionFlags(Qt::TextSelectableByMouse);
        info->setWordWrap(true);
        lay->addWidget(info);

        auto *view = new QPlainTextEdit(logText, dlg);
        view->setReadOnly(true);
        lay->addWidget(view, 1);

        auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
        connect(bb, &QDialogButtonBox::rejected, dlg, &QDialog::close);
        lay->addWidget(bb);
        dlg->show();
        dlg->raise();
        dlg->activateWindow();
    }

    void MainWindow::showRecapDialog() {
        RecapDialog dlg(statsStore_, model_, recapConfig_, [this](const RecapConfig &updated) {
            recapConfig_ = updated;
            saveSettings();
        }, nullptr);
        dlg.setWindowFlag(Qt::Window, true);
        dlg.exec();
    }

    void MainWindow::showAboutDialog() {
        auto *dlg = new QDialog(nullptr, Qt::Window);
        dlg->setAttribute(Qt::WA_DeleteOnClose, true);
        dlg->setWindowTitle(QStringLiteral("About X.Otic : StereOZ"));
        dlg->setWindowIcon(makeAppIcon());
        dlg->setMinimumWidth(440);

        auto *rootLay = new QVBoxLayout(dlg);
        rootLay->setContentsMargins(16, 16, 16, 14);
        rootLay->setSpacing(10);

        auto *logo = new QLabel(dlg);
        logo->setAlignment(Qt::AlignCenter);
        logo->setPixmap(renderRadioLogo(84, QColor(0x93, 0x5c, 0xd8).lighter(115), true));
        rootLay->addWidget(logo);

        auto *nameLbl = new QLabel(QStringLiteral("X.Otic : StereOZ"), dlg);
        nameLbl->setAlignment(Qt::AlignCenter);
        QFont nf = nameLbl->font();
        nf.setPointSize(nf.pointSize() + 6);
        nf.setBold(true);
        nameLbl->setFont(nf);
        rootLay->addWidget(nameLbl);

        auto *verLbl = new QLabel(QStringLiteral("Version %1").arg(QCoreApplication::applicationVersion()), dlg);
        verLbl->setAlignment(Qt::AlignCenter);
        verLbl->setEnabled(false);
        rootLay->addWidget(verLbl);

        auto *scroll = new QScrollArea(dlg);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

        auto *contentWidget = new QWidget(scroll);
        auto *cLay = new QVBoxLayout(contentWidget);
        cLay->setContentsMargins(4, 4, 4, 4);

        auto *textLbl = new QLabel(kAboutText, contentWidget);
        textLbl->setAlignment(Qt::AlignCenter);
        textLbl->setWordWrap(true);
        textLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
        textLbl->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);
        cLay->addWidget(textLbl);
        cLay->addStretch();

        scroll->setWidget(contentWidget);
        rootLay->addWidget(scroll, 1);

        auto *btnBox = new QDialogButtonBox(QDialogButtonBox::Close, dlg);
        connect(btnBox, &QDialogButtonBox::rejected, dlg, &QDialog::close);
        rootLay->addWidget(btnBox);

        // Auto-expand to fit content without clipping
        dlg->adjustSize();
        const int idealH = std::clamp(textLbl->sizeHint().height() + 240, 320, 640);
        dlg->resize(480, idealH);
        dlg->show();
        dlg->raise();
        dlg->activateWindow();
    }

    void MainWindow::enterLyricistMode() {
        if (rootStack_->currentWidget() == lyricistWidget_) return;
        wasMiniBeforeLyricist_ = (rootStack_->currentWidget() == miniPage_);
        if (!wasMiniBeforeLyricist_) wasMaximizedBeforeLyricist_ = isMaximized();

        if (windowFlags() & Qt::WindowStaysOnTopHint) {
            setWindowFlag(Qt::WindowStaysOnTopHint, false);
        }
        setMinimumSize(0, 0);
        setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);

        menuBar()->hide();
        statusBar()->hide();
        rootStack_->setCurrentWidget(lyricistWidget_);
        showFullScreen();
        lyricistWidget_->setFocus();
    }

    void MainWindow::exitLyricistMode() {
        if (rootStack_->currentWidget() != lyricistWidget_) return;
        if (wasMiniBeforeLyricist_) {
            wasMiniBeforeLyricist_ = false;
            showNormal();
            enterMiniMode();
            return;
        }
        rootStack_->setCurrentWidget(normalPage_);
        menuBar()->show();
        statusBar()->show();
        if (wasMaximizedBeforeLyricist_) showMaximized();
        else showNormal();
    }

    void MainWindow::enterMiniMode() {
        if (rootStack_->currentWidget() == miniPage_) return;
        if (rootStack_->currentWidget() == lyricistWidget_) {
            wasMiniBeforeLyricist_ = false;
            showNormal();
        } else {
            wasMaximizedBeforeMini_ = isMaximized();
            normalGeometry_ = geometry();
            if (wasMaximizedBeforeMini_) showNormal();
        }

        updateMiniModeUi();
        menuBar()->hide();
        statusBar()->hide();
        rootStack_->setCurrentWidget(miniPage_);
        setMinimumSize(360, 108);
        setMaximumSize(QWIDGETSIZE_MAX, 128);
        resize(430, 114);

        if (miniAlwaysOnTop_) {
            setWindowFlag(Qt::WindowStaysOnTopHint, true);
        }
        show();
        raise();
        activateWindow();
    }

    void MainWindow::exitMiniMode() {
        if (rootStack_->currentWidget() != miniPage_) return;
        if (windowFlags() & Qt::WindowStaysOnTopHint) {
            setWindowFlag(Qt::WindowStaysOnTopHint, false);
        }
        setMinimumSize(0, 0);
        setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        menuBar()->show();
        statusBar()->show();
        rootStack_->setCurrentWidget(normalPage_);

        if (wasMaximizedBeforeMini_) {
            showMaximized();
        } else if (normalGeometry_.isValid() && normalGeometry_.width() > 500) {
            showNormal();
            setGeometry(normalGeometry_);
        } else {
            showNormal();
            resize(1120, 680);
        }
    }

    void MainWindow::toggleMiniMode() {
        if (rootStack_->currentWidget() == miniPage_) exitMiniMode();
        else enterMiniMode();
    }

    void MainWindow::toggleMiniPin() {
        miniAlwaysOnTop_ = miniPinBtn_->isChecked();
        saveSettings();
        if (rootStack_->currentWidget() == miniPage_) {
            setWindowFlag(Qt::WindowStaysOnTopHint, miniAlwaysOnTop_);
            show();
            raise();
            activateWindow();
        }
    }

    void MainWindow::updateMiniModeUi() {
        if (!miniTitle_) return;
        if (!hasCurrentTrack_) {
            miniArt_->setPixmap(makeMiniCover({}, 68, palette().color(QPalette::Highlight), 8));
            miniTitle_->setText(QStringLiteral("No Track Selected"));
            miniArtist_->setText(QStringLiteral("—"));
            return;
        }
        miniArt_->setPixmap(makeMiniCover(currentDetails_.coverArt, 68, palette().color(QPalette::Highlight), 8));
        miniTitle_->setText(currentTrack_.displayTitle());
        miniArtist_->setText(currentTrack_.displayArtist());
    }

    void MainWindow::setupTrayIcon() {
        if (!enableTray_ || !QSystemTrayIcon::isSystemTrayAvailable()) return;
        if (!trayIcon_) {
            trayIcon_ = new QSystemTrayIcon(makeAppIcon(), this);
            trayIcon_->setToolTip(QStringLiteral("X.Otic : StereOZ"));

            trayMenu_ = new QMenu(this);
            trayNowPlayingAction_ = trayMenu_->addAction(QStringLiteral("No Track Playing"));
            trayNowPlayingAction_->setEnabled(false);
            trayMenu_->addSeparator();

            trayMenu_->addAction(QIcon::fromTheme(QStringLiteral("window-restore")), QStringLiteral("Show / Hide"), this, [this]() {
                if (isVisible()) hide();
                else { show(); raise(); activateWindow(); }
            });
            trayMenu_->addAction(QIcon::fromTheme(QStringLiteral("view-restore")), QStringLiteral("Mini Mode"), this, [this]() {
                show();
                enterMiniMode();
            });
            trayMenu_->addAction(QIcon::fromTheme(QStringLiteral("view-fullscreen")), QStringLiteral("Lyricist Mode"), this, [this]() {
                show();
                enterLyricistMode();
            });
            trayMenu_->addSeparator();

            trayPlayPauseAction_ = trayMenu_->addAction(QStringLiteral("Play / Pause"), this, &MainWindow::togglePlayPause);
            trayMenu_->addAction(QIcon::fromTheme(QStringLiteral("media-skip-backward")), QStringLiteral("Previous"), this, &MainWindow::playPrev);
            trayMenu_->addAction(QIcon::fromTheme(QStringLiteral("media-skip-forward")), QStringLiteral("Next"), this, [this]() { playNext(false); });
            trayMenu_->addSeparator();

            trayMenu_->addAction(QIcon::fromTheme(QStringLiteral("application-exit")), QStringLiteral("Quit"), this, [this]() {
                forceQuit_ = true;
                saveSession();
                saveSettings();
                QApplication::quit();
            });

            trayIcon_->setContextMenu(trayMenu_);
            connect(trayIcon_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    if (isVisible() && !isMinimized()) hide();
                    else { showNormal(); show(); raise(); activateWindow(); }
                }
            });
        }
        updateTrayMenu();
        trayIcon_->show();
    }

    void MainWindow::updateTrayMenu() {
        if (!trayIcon_) return;
        const bool playing = isCurrentlyPlaying();
        if (trayNowPlayingAction_) {
            trayNowPlayingAction_->setText(hasCurrentTrack_
            ? QStringLiteral("%1 — %2").arg(currentTrack_.displayTitle(), currentTrack_.displayArtist())
            : QStringLiteral("No Track Playing"));
        }
        if (trayPlayPauseAction_) {
            trayPlayPauseAction_->setText(playing ? QStringLiteral("Pause") : QStringLiteral("Play"));
            trayPlayPauseAction_->setIcon(QIcon::fromTheme(playing ? QStringLiteral("media-playback-pause")
            : QStringLiteral("media-playback-start")));
        }
        trayIcon_->setToolTip(hasCurrentTrack_
        ? QStringLiteral("StereOZ — %1 (%2)").arg(currentTrack_.displayTitle(), currentTrack_.displayArtist())
        : QStringLiteral("X.Otic : StereOZ"));
    }

    void MainWindow::requestOnlineLyrics() {
        if (!hasCurrentTrack_) {
            statusBar()->showMessage(QStringLiteral("No track playing."), 3000);
            return;
        }
        statusBar()->showMessage(QStringLiteral("Fetching lyrics for \"%1\"...").arg(currentTrack_.displayTitle()));
        fetcher_.fetch(currentTrack_);
    }

    void MainWindow::loadExternalLyricsFile() {
        if (!hasCurrentTrack_) return;
        const QString path = QFileDialog::getOpenFileName(
            nullptr, QStringLiteral("Load Lyrics File"), QFileInfo(currentTrack_.filePath).absolutePath(),
                                                          QStringLiteral("Lyrics (*.lrc *.txt)"));
        if (path.isEmpty()) return;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return;
        const QString raw = QString::fromUtf8(f.readAll());
        if (metadata::looksLikeLrc(raw)) {
            currentDetails_.isSynced = true;
            currentDetails_.syncedLines = metadata::parseLrcContent(raw);
            currentDetails_.plainLyrics.clear();
            currentDetails_.source = QFileInfo(path).fileName();
        } else {
            currentDetails_.isSynced = false;
            currentDetails_.syncedLines.clear();
            currentDetails_.plainLyrics = raw.trimmed();
            currentDetails_.source = QFileInfo(path).fileName();
        }
        model_->setLyricsBadge(currentTrack_.filePath, currentDetails_.hasLyrics(), currentDetails_.isSynced);
        saveLibraryCache(currentDir_, model_->tracks());
        updateCurrentSongHeader();
        updateDetailTab();
        lyricistWidget_->updateLyricsOnly(currentDetails_);
    }

    void MainWindow::updateCurrentSongHeader() {
        if (!hasCurrentTrack_) return;
        hdrArt_->setPixmap(makeMiniCover(currentDetails_.coverArt, 82, palette().color(QPalette::Highlight)));
        hdrTitle_->setText(currentTrack_.displayTitle());
        hdrArtist_->setText(currentTrack_.displayArtist());
        hdrAlbum_->setText(currentTrack_.displayAlbum());
        if (currentDetails_.hasLyrics()) {
            hdrLyricsBadge_->setText(currentDetails_.isSynced
            ? QStringLiteral("SYNCED • %1").arg(currentDetails_.source)
            : QStringLiteral("STATIC • %1").arg(currentDetails_.source));
        } else {
            hdrLyricsBadge_->setText(QStringLiteral("NO LYRICS"));
        }
    }

    void MainWindow::updateDetailTab() {
        if (!hasCurrentTrack_) return;
        detailArt_->setPixmap(makeMiniCover(currentDetails_.coverArt, 180, palette().color(QPalette::Highlight)));
        detailTitle_->setText(currentTrack_.displayTitle());
        detailArtist_->setText(currentTrack_.displayArtist());
        detailAlbum_->setVisible(!currentTrack_.album.trimmed().isEmpty());
        detailAlbum_->setText(currentTrack_.album);

        const QFileInfo fi(currentTrack_.filePath);
        const QString chStr = currentTrack_.channels == 1 ? QStringLiteral("Mono (1 ch)")
        : currentTrack_.channels == 2 ? QStringLiteral("Stereo (2 ch)")
        : currentTrack_.channels > 2  ? QStringLiteral("%1 channels").arg(currentTrack_.channels)
        : QStringLiteral("Unknown");
        const QString lyrStr = currentDetails_.hasLyrics()
        ? (currentDetails_.isSynced
        ? QStringLiteral("Synced — %1 (%2 lines)").arg(currentDetails_.source).arg(currentDetails_.syncedLines.size())
        : QStringLiteral("Static — %1").arg(currentDetails_.source))
        : QStringLiteral("None");

        const QString coverInfo = currentDetails_.coverArt.isNull()
        ? QStringLiteral("None")
        : QStringLiteral("%1×%2 px").arg(currentDetails_.coverArt.width()).arg(currentDetails_.coverArt.height());

        const QString qualityBadge = currentExtMeta_.isLossless ? QStringLiteral("Lossless") : QStringLiteral("Lossy");
        const QString bitDepthStr = (currentExtMeta_.bitDepth > 0)
        ? QStringLiteral("%1-bit").arg(currentExtMeta_.bitDepth)
        : QStringLiteral("—");
        const QString commentShort = currentExtMeta_.comment.size() > 140
        ? currentExtMeta_.comment.left(140) + QStringLiteral("...")
        : currentExtMeta_.comment;

        const int playsMonth = statsStore_.playCountThisMonth(currentTrack_.filePath);
        const int playsTotal = statsStore_.playCountAllTime(currentTrack_.filePath);

        QString html = QStringLiteral(
            "<hr/>"
            "<b>Audio</b><br/>"
            "<b>Codec:</b> %1 (%2)<br/>"
            "<b>Duration:</b> %3<br/>"
            "<b>Bitrate:</b> %4<br/>"
            "<b>Sample Rate:</b> %5<br/>"
            "<b>Bit Depth:</b> %6<br/>"
            "<b>Channels:</b> %7<br/>"
            "<hr/>"
            "<b>Metadata</b><br/>"
            "<b>Track #:</b> %8<br/>"
            "<b>Year:</b> %9<br/>"
            "<b>Genre:</b> %10<br/>"
            "<b>Cover Art:</b> %11<br/>"
            "<b>Lyrics:</b> %12<br/>")
        .arg(currentExtMeta_.codec.isEmpty() ? fi.suffix().toUpper() : currentExtMeta_.codec,
             qualityBadge,
             formatDurationSec(currentTrack_.durationSec),
                 currentTrack_.bitrateKbps > 0 ? QStringLiteral("%1 kbps").arg(currentTrack_.bitrateKbps) : QStringLiteral("—"),
             currentTrack_.sampleRateHz > 0 ? QStringLiteral("%1 Hz").arg(currentTrack_.sampleRateHz) : QStringLiteral("—"),
             bitDepthStr,
             chStr,
             currentTrack_.trackNumber > 0 ? QString::number(currentTrack_.trackNumber) : QStringLiteral("—"),
             currentExtMeta_.year > 0 ? QString::number(currentExtMeta_.year) : QStringLiteral("—"),
             currentExtMeta_.genre.isEmpty() ? QStringLiteral("—") : currentExtMeta_.genre.toHtmlEscaped(),
             coverInfo,
             lyrStr);

        if (!commentShort.isEmpty()) {
            html += QStringLiteral("<b>Comment:</b> %1<br/>").arg(commentShort.toHtmlEscaped());
        }

        html += QStringLiteral(
            "<hr/>"
            "<b>Listening Stats</b><br/>"
            "<b>This Month:</b> %1 plays<br/>"
            "<b>All Time:</b> %2 plays<br/>"
            "<b>Last Played:</b> %3<br/>"
            "<hr/>"
            "<b>File</b><br/>"
            "<b>File Size:</b> %4<br/>"
            "<b>Modified:</b> %5<br/>"
            "<b>File:</b> %6<br/>"
            "<b>Path:</b> %7")
        .arg(playsMonth)
        .arg(playsTotal)
        .arg(statsStore_.lastPlayedFormatted(currentTrack_.filePath),
             formatFileSize(currentTrack_.fileSizeBytes > 0 ? currentTrack_.fileSizeBytes : fi.size()),
                 fi.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm")),
             fi.fileName().toHtmlEscaped(),
             fi.absolutePath().toHtmlEscaped());

        if (currentTrack_.hasError) {
            html += QStringLiteral("<br/><b style='color:#ff6b6b;'>Error:</b> %1").arg(currentTrack_.errorReason.toHtmlEscaped());
        }
        detailSpecs_->setText(html);
    }

    void MainWindow::updateVolumeIcon() {
        const bool muted = audioOutput_->isMuted() || volumeSlider_->value() == 0;
        const QString icon = muted ? QStringLiteral("audio-volume-muted")
        : volumeSlider_->value() < 40 ? QStringLiteral("audio-volume-low")
        : volumeSlider_->value() < 75 ? QStringLiteral("audio-volume-medium")
        : QStringLiteral("audio-volume-high");
        muteBtn_->setIcon(QIcon::fromTheme(icon));
    }

    void MainWindow::closeEvent(QCloseEvent *event) {
        saveSession();
        saveSettings();
        if (!forceQuit_ && enableTray_ && trayIcon_ && trayIcon_->isVisible()) {
            hide();
            event->ignore();
            return;
        }
        QMainWindow::closeEvent(event);
    }

} // namespace stereoz
