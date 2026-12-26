#pragma once

#include "types.hpp"

#include <QDBusAbstractAdaptor>
#include <QDBusObjectPath>
#include <QObject>
#include <QVariantMap>

namespace stereoz {

    class MprisService;

    class MprisRootAdaptor : public QDBusAbstractAdaptor {
        Q_OBJECT
        Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")
        Q_PROPERTY(bool CanQuit READ canQuit CONSTANT)
        Q_PROPERTY(bool CanRaise READ canRaise CONSTANT)
        Q_PROPERTY(bool HasTrackList READ hasTrackList CONSTANT)
        Q_PROPERTY(QString Identity READ identity CONSTANT)
        Q_PROPERTY(QString DesktopEntry READ desktopEntry CONSTANT)
        Q_PROPERTY(QStringList SupportedUriSchemes READ supportedUriSchemes CONSTANT)
        Q_PROPERTY(QStringList SupportedMimeTypes READ supportedMimeTypes CONSTANT)

    public:
        explicit MprisRootAdaptor(MprisService *parent);
        bool canQuit() const { return true; }
        bool canRaise() const { return true; }
        bool hasTrackList() const { return false; }
        QString identity() const { return QStringLiteral("X.Otic : StereOZ"); }
        QString desktopEntry() const { return QStringLiteral("xotic-stereoz"); }
        QStringList supportedUriSchemes() const { return {QStringLiteral("file")}; }
        QStringList supportedMimeTypes() const {
            return {QStringLiteral("audio/mpeg"), QStringLiteral("audio/flac"),
                QStringLiteral("audio/ogg"), QStringLiteral("audio/mp4"),
                QStringLiteral("audio/x-wav"), QStringLiteral("audio/opus")};
        }

    public slots:
        void Raise();
        void Quit();

    private:
        MprisService *service_;
    };

    class MprisPlayerAdaptor : public QDBusAbstractAdaptor {
        Q_OBJECT
        Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")
        Q_PROPERTY(QString PlaybackStatus READ playbackStatus)
        Q_PROPERTY(double Rate READ rate WRITE setRate)
        Q_PROPERTY(QVariantMap Metadata READ metadata)
        Q_PROPERTY(double Volume READ volume WRITE setVolume)
        Q_PROPERTY(qlonglong Position READ position)
        Q_PROPERTY(double MinimumRate READ minimumRate CONSTANT)
        Q_PROPERTY(double MaximumRate READ maximumRate CONSTANT)
        Q_PROPERTY(bool CanGoNext READ canGoNext CONSTANT)
        Q_PROPERTY(bool CanGoPrevious READ canGoPrevious CONSTANT)
        Q_PROPERTY(bool CanPlay READ canPlay CONSTANT)
        Q_PROPERTY(bool CanPause READ canPause CONSTANT)
        Q_PROPERTY(bool CanSeek READ canSeek CONSTANT)
        Q_PROPERTY(bool CanControl READ canControl CONSTANT)

    public:
        explicit MprisPlayerAdaptor(MprisService *parent);
        QString playbackStatus() const;
        double rate() const { return 1.0; }
        void setRate(double) {}
        QVariantMap metadata() const;
        double volume() const;
        void setVolume(double v);
        qlonglong position() const;
        double minimumRate() const { return 1.0; }
        double maximumRate() const { return 1.0; }
        bool canGoNext() const { return true; }
        bool canGoPrevious() const { return true; }
        bool canPlay() const { return true; }
        bool canPause() const { return true; }
        bool canSeek() const { return true; }
        bool canControl() const { return true; }

    public slots:
        void Next();
        void Previous();
        void Pause();
        void PlayPause();
        void Stop();
        void Play();
        void Seek(qlonglong offsetUs);
        void SetPosition(const QDBusObjectPath &trackId, qlonglong positionUs);
        void OpenUri(const QString &uri);

    signals:
        void Seeked(qlonglong positionUs);

    private:
        MprisService *service_;
    };

    class MprisService : public QObject {
        Q_OBJECT
    public:
        explicit MprisService(QObject *parent = nullptr);
        ~MprisService() override;

        bool registerService();
        void updateTrack(const TrackInfo &track, const QImage &coverArt, qint64 durationMs);
        void updatePlaybackStatus(const QString &status); // "Playing", "Paused", "Stopped"
        void updatePositionMs(qint64 posMs, bool emitSeeked = false);
        void updateVolume(double vol);

        QString playbackStatus() const { return status_; }
        QVariantMap metadata() const { return metadata_; }
        double volume() const { return volume_; }
        qlonglong positionUs() const { return posMs_ * 1000; }

    signals:
        void raiseRequested();
        void quitRequested();
        void playRequested();
        void pauseRequested();
        void playPauseRequested();
        void stopRequested();
        void nextRequested();
        void prevRequested();
        void seekRequestedMs(qint64 posMs);
        void volumeChangeRequested(double vol);

    private:
        void emitPropertiesChanged(const QString &interfaceName, const QVariantMap &changed);

        MprisRootAdaptor *rootAdaptor_ = nullptr;
        MprisPlayerAdaptor *playerAdaptor_ = nullptr;
        QString status_ = QStringLiteral("Stopped");
        QVariantMap metadata_;
        qint64 posMs_ = 0;
        double volume_ = 0.75;
        QString cachedCoverPath_;
    };

} // namespace stereoz
