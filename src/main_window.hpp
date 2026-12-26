#pragma once

#include "audio_effects_dialog.hpp"
#include "effects_audio_engine.hpp"
#include "lyrics_editor_dialog.hpp"
#include "library_store.hpp"
#include "lyrics_fetcher.hpp"
#include "lyricist_widget.hpp"
#include "mashup_dialog.hpp"
#include "mpris_service.hpp"
#include "metadata.hpp"
#include "recap_dialog.hpp"
#include "stats_store.hpp"
#include "lyric_card_dialog.hpp"
#include "smart_playlist_dialog.hpp"
#include "sync_server.hpp"
#include "tag_editor_dialog.hpp"
#include "visualizer_eq_dialog.hpp"

#include <QRect>
#include <QSystemTrayIcon>
#include <QAction>
#include <QAudioOutput>
#include <QComboBox>
#include <QFutureWatcher>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMediaPlayer>
#include <QPushButton>
#include <QSlider>
#include <QStackedWidget>
#include <QTableView>
#include <QTabWidget>
#include <QTimer>

namespace stereoz {

    enum class RepeatMode {
        Off = 0,
        All = 1,
        One = 2
    };

    class MainWindow : public QMainWindow {
        Q_OBJECT
    public:
        explicit MainWindow(const QString &initialDir = {}, QWidget *parent = nullptr);
        ~MainWindow() override;

    protected:
        void closeEvent(QCloseEvent *event) override;

    private:
        EqConfig eqConfig_;
        AudioEffectsConfig effectsConfig_;
        SyncServer syncServer_;
        VisualizerEqDialog *vizDialog_ = nullptr;
        EffectsAudioEngine *effectsEngine_ = nullptr;
        AudioEffectsDialog *effectsDialog_ = nullptr;
        MashupDialog *mashupDialog_ = nullptr;
        QPushButton *effectsBtn_ = nullptr;

        void hookDeckSignals(QMediaPlayer *deck);
        void hookEffectsEngineSignals();
        bool isUsingEffectsEngine() const;
        bool isCurrentlyPlaying() const;
        qint64 currentPositionMs() const;
        qint64 currentDurationMs() const;
        void playActive();
        void pauseActive();
        void stopActive();
        void seekActiveMs(qint64 posMs);
        void onEffectsConfigChanged(const AudioEffectsConfig &newCfg);
        void updateEffectsButtonUi();
        void openAudioEffectsDialog();
        void openMashupDialog(int preloadSlot = -1, const TrackInfo *preloadTrack = nullptr);
        void updatePlaybackStateUi(bool playing, const QString &mprisStatus);
        void updatePositionUi(qint64 posMs, qint64 durMs);
        float currentLinearVolume() const;
        void applyVolumeToDecks(int volPercent);
        void setMutedBoth(bool muted);

        void saveSession();
        void loadSession();
        QString sessionFilePath() const;

        void invalidateGaplessPreload();
        int peekNextQueueIndex();
        void preloadNextForGapless();
        void handoffToStandbyDeck();

        void enterMiniMode();
        void exitMiniMode();
        void toggleMiniMode();
        void toggleMiniPin();
        void updateMiniModeUi();

        void setupTrayIcon();
        void updateTrayMenu();
        void showRecapDialog();

        QMediaPlayer *standbyPlayer_ = nullptr;
        QAudioOutput *standbyAudio_ = nullptr;
        int preloadedQueueIdx_ = -1;
        bool gaplessEnabled_ = true;

        bool enableTray_ = false;
        bool forceQuit_ = false;
        QSystemTrayIcon *trayIcon_ = nullptr;
        QMenu *trayMenu_ = nullptr;
        QAction *trayNowPlayingAction_ = nullptr;
        QAction *trayPlayPauseAction_ = nullptr;
        QAction *gaplessAction_ = nullptr;
        QAction *trayAction_ = nullptr;

        QWidget *miniPage_ = nullptr;
        QLabel *miniArt_ = nullptr;
        QLabel *miniTitle_ = nullptr;
        QLabel *miniArtist_ = nullptr;
        QLabel *miniTimeLabel_ = nullptr;
        QSlider *miniSeekSlider_ = nullptr;
        QPushButton *miniPrevBtn_ = nullptr;
        QPushButton *miniPlayBtn_ = nullptr;
        QPushButton *miniNextBtn_ = nullptr;
        QPushButton *miniPinBtn_ = nullptr;
        bool miniAlwaysOnTop_ = false;
        bool wasMaximizedBeforeMini_ = false;
        bool wasMiniBeforeLyricist_ = false;
        QRect normalGeometry_;

        bool pendingSessionRestore_ = false;
        qint64 pendingSeekAfterLoadMs_ = -1;
        bool playCountedForCurrent_ = false;
        qint64 listenedMs_ = 0;
        qint64 sessionSaveAccumMs_ = 0;
        metadata::ExtendedTrackMeta currentExtMeta_;
        StatsStore statsStore_;
        RecapConfig recapConfig_;

        void buildMenus();
        void buildUi();
        void setupShortcuts();
        void loadSettings();
        void saveSettings();

        void chooseFolder();
        void startScan(const QString &dirPath);
        void onScanFinished();

        void playFromLibraryRow(int sourceRow);
        void playTrackAtQueueIndex(int queueIdx);
        void loadAndPlayCurrentTrack();
        void togglePlayPause();
        void playNext(bool fromAutoEnd = false);
        void playPrev();
        void toggleShuffle();
        void cycleRepeat();

        void refreshQueueListWidget();
        void refreshPlaylistsUi();
        void refreshSelectedPlaylistTracks();
        void importM3uDialog();
        void exportM3uDialog();
        void showLibraryContextMenu(const QPoint &pos);
        void showErrorLogDialog();
        void showAboutDialog();

        void enterLyricistMode();
        void exitLyricistMode();
        void requestOnlineLyrics();
        void loadExternalLyricsFile();
        void updateCurrentSongHeader();
        void updateDetailTab();
        void updateVolumeIcon();

        QMediaPlayer *player_ = nullptr;
        QAudioOutput *audioOutput_ = nullptr;
        MprisService *mpris_ = nullptr;
        QTimer syncPollTimer_;

        TrackTableModel *model_ = nullptr;
        TrackFilterProxy *proxy_ = nullptr;
        PlaylistStore playlistStore_;
        LyricsFetcher fetcher_;
        QFutureWatcher<QVector<TrackInfo>> scanWatcher_;

        QString currentDir_;
        QVector<TrackInfo> queue_;
        int currentQueueIdx_ = -1;
        TrackInfo currentTrack_;
        TrackMediaDetails currentDetails_;
        bool hasCurrentTrack_ = false;

        bool shuffle_ = false;
        RepeatMode repeatMode_ = RepeatMode::Off;
        bool showTableHeader_ = true;
        bool hideErrors_ = false;
        bool userSeeking_ = false;
        bool wasMaximizedBeforeLyricist_ = false;

        QAction *showHeaderAction_ = nullptr;
        QAction *hideErrorsAction_ = nullptr;

        QStackedWidget *rootStack_ = nullptr;
        QWidget *normalPage_ = nullptr;
        LyricistWidget *lyricistWidget_ = nullptr;

        QLabel *hdrArt_ = nullptr;
        QLabel *hdrTitle_ = nullptr;
        QLabel *hdrArtist_ = nullptr;
        QLabel *hdrAlbum_ = nullptr;
        QLabel *hdrLyricsBadge_ = nullptr;
        QPushButton *lyricistToggleBtn_ = nullptr;

        QLineEdit *searchEdit_ = nullptr;
        QLabel *dirInfoLabel_ = nullptr;
        QTableView *trackTable_ = nullptr;

        QTabWidget *rightTabs_ = nullptr;
        QListWidget *queueList_ = nullptr;
        QComboBox *playlistCombo_ = nullptr;
        QListWidget *playlistTracksList_ = nullptr;

        QLabel *detailArt_ = nullptr;
        QLabel *detailTitle_ = nullptr;
        QLabel *detailArtist_ = nullptr;
        QLabel *detailAlbum_ = nullptr;
        QLabel *detailSpecs_ = nullptr;

        QPushButton *prevBtn_ = nullptr;
        QPushButton *playBtn_ = nullptr;
        QPushButton *nextBtn_ = nullptr;
        QPushButton *stopBtn_ = nullptr;
        QPushButton *shuffleBtn_ = nullptr;
        QPushButton *repeatBtn_ = nullptr;
        QPushButton *muteBtn_ = nullptr;
        QSlider *seekSlider_ = nullptr;
        QSlider *volumeSlider_ = nullptr;
        QLabel *curTimeLabel_ = nullptr;
        QLabel *totTimeLabel_ = nullptr;
    };

} // namespace stereoz
