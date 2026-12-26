#include "mpris_service.hpp"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUrl>

namespace stereoz {
    namespace {
        const char *kServiceName = "org.mpris.MediaPlayer2.xotic_stereoz";
        const char *kObjectPath  = "/org/mpris/MediaPlayer2";
    } // namespace

    MprisRootAdaptor::MprisRootAdaptor(MprisService *parent)
    : QDBusAbstractAdaptor(parent), service_(parent) {}

    void MprisRootAdaptor::Raise() { emit service_->raiseRequested(); }
    void MprisRootAdaptor::Quit()  { emit service_->quitRequested(); }

    MprisPlayerAdaptor::MprisPlayerAdaptor(MprisService *parent)
    : QDBusAbstractAdaptor(parent), service_(parent) {}

    QString MprisPlayerAdaptor::playbackStatus() const { return service_->playbackStatus(); }
    QVariantMap MprisPlayerAdaptor::metadata() const { return service_->metadata(); }
    double MprisPlayerAdaptor::volume() const { return service_->volume(); }
    void MprisPlayerAdaptor::setVolume(double v) { emit service_->volumeChangeRequested(v); }
    qlonglong MprisPlayerAdaptor::position() const { return service_->positionUs(); }

    void MprisPlayerAdaptor::Next()      { emit service_->nextRequested(); }
    void MprisPlayerAdaptor::Previous()  { emit service_->prevRequested(); }
    void MprisPlayerAdaptor::Pause()     { emit service_->pauseRequested(); }
    void MprisPlayerAdaptor::PlayPause() { emit service_->playPauseRequested(); }
    void MprisPlayerAdaptor::Stop()      { emit service_->stopRequested(); }
    void MprisPlayerAdaptor::Play()      { emit service_->playRequested(); }

    void MprisPlayerAdaptor::Seek(qlonglong offsetUs) {
        emit service_->seekRequestedMs(qMax<qint64>(0, (service_->positionUs() + offsetUs) / 1000));
    }

    void MprisPlayerAdaptor::SetPosition(const QDBusObjectPath &, qlonglong positionUs) {
        emit service_->seekRequestedMs(qMax<qint64>(0, positionUs / 1000));
    }

    void MprisPlayerAdaptor::OpenUri(const QString &) {}

    MprisService::MprisService(QObject *parent) : QObject(parent) {
        rootAdaptor_ = new MprisRootAdaptor(this);
        playerAdaptor_ = new MprisPlayerAdaptor(this);
    }

    MprisService::~MprisService() {
        if (!cachedCoverPath_.isEmpty() && QFileInfo::exists(cachedCoverPath_)) {
            QFile::remove(cachedCoverPath_);
        }
        auto bus = QDBusConnection::sessionBus();
        bus.unregisterObject(QString::fromLatin1(kObjectPath));
        bus.unregisterService(QString::fromLatin1(kServiceName));
    }

    bool MprisService::registerService() {
        auto bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) return false;
        if (!bus.registerService(QString::fromLatin1(kServiceName))) return false;
        return bus.registerObject(QString::fromLatin1(kObjectPath), this);
    }

    void MprisService::updateTrack(const TrackInfo &track, const QImage &coverArt, qint64 durationMs) {
        QVariantMap meta;
        const QString trackHash = QString::number(qHash(track.filePath));
        meta.insert(QStringLiteral("mpris:trackid"),
                    QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/mpris/MediaPlayer2/track/") + trackHash)));
        meta.insert(QStringLiteral("mpris:length"), static_cast<qlonglong>(durationMs * 1000));
        meta.insert(QStringLiteral("xesam:title"), track.displayTitle());
        meta.insert(QStringLiteral("xesam:artist"), QStringList{track.displayArtist()});
        meta.insert(QStringLiteral("xesam:album"), track.displayAlbum());
        meta.insert(QStringLiteral("xesam:url"), QUrl::fromLocalFile(track.filePath).toString());

        const QString cacheDir = QDir::home().filePath(QStringLiteral(".cache/xotic-stereoz"));
        QDir().mkpath(cacheDir);

        if (!cachedCoverPath_.isEmpty() && QFileInfo::exists(cachedCoverPath_)) {
            QFile::remove(cachedCoverPath_);
            cachedCoverPath_.clear();
        }

        if (!coverArt.isNull()) {
            // Nama file unik per lagu supaya cache gambar PlasMusic Toolbar / KDE selalu ikut update
            const QString newCoverPath = QDir(cacheDir).filePath(QStringLiteral("mpris_cover_%1.png").arg(trackHash));
            if (coverArt.scaled(320, 320, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(newCoverPath, "PNG")) {
                cachedCoverPath_ = newCoverPath;
                meta.insert(QStringLiteral("mpris:artUrl"), QUrl::fromLocalFile(cachedCoverPath_).toString());
            }
        }

        metadata_ = meta;
        emitPropertiesChanged(QStringLiteral("org.mpris.MediaPlayer2.Player"),
                              {{QStringLiteral("Metadata"), metadata_}});
    }

    void MprisService::updatePlaybackStatus(const QString &status) {
        if (status_ == status) return;
        status_ = status;
        emitPropertiesChanged(QStringLiteral("org.mpris.MediaPlayer2.Player"),
                              {{QStringLiteral("PlaybackStatus"), status_}});
    }

    void MprisService::updatePositionMs(qint64 posMs, bool emitSeeked) {
        posMs_ = posMs;
        if (emitSeeked && playerAdaptor_) {
            emit playerAdaptor_->Seeked(posMs_ * 1000);
        }
    }

    void MprisService::updateVolume(double vol) {
        volume_ = vol;
        emitPropertiesChanged(QStringLiteral("org.mpris.MediaPlayer2.Player"),
                              {{QStringLiteral("Volume"), volume_}});
    }

    void MprisService::emitPropertiesChanged(const QString &interfaceName, const QVariantMap &changed) {
        QDBusMessage msg = QDBusMessage::createSignal(
            QString::fromLatin1(kObjectPath),
                                                      QStringLiteral("org.freedesktop.DBus.Properties"),
                                                      QStringLiteral("PropertiesChanged"));
        msg << interfaceName << changed << QStringList{};
        QDBusConnection::sessionBus().send(msg);
    }

} // namespace stereoz
