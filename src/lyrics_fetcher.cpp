#include "lyrics_fetcher.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QUrlQuery>

namespace stereoz {

    LyricsFetcher::LyricsFetcher(QObject *parent) : QObject(parent) {}

    void LyricsFetcher::fetch(const TrackInfo &track) {
        if (track.title.trimmed().isEmpty()) {
            emit fetchFailed(track.filePath, QStringLiteral("Track title is empty."));
            return;
        }

        QUrl url(QStringLiteral("https://lrclib.net/api/get"));
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("track_name"), track.title);
        if (!track.artist.trimmed().isEmpty())
            query.addQueryItem(QStringLiteral("artist_name"), track.artist);
        if (!track.album.trimmed().isEmpty())
            query.addQueryItem(QStringLiteral("album_name"), track.album);
        if (track.durationSec > 0)
            query.addQueryItem(QStringLiteral("duration"), QString::number(track.durationSec));
        url.setQuery(query);

        QNetworkRequest req(url);
        req.setRawHeader("User-Agent", "X.Otic-StereOZ/1.0 (Linux Qt6 Desktop Player)");
        req.setTransferTimeout(10000);

        const QString targetPath = track.filePath;
        QNetworkReply *reply = nam_.get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply, targetPath]() {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError) {
                if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404) {
                    emit fetchFailed(targetPath, QStringLiteral("Lyrics not found on LRCLIB."));
                } else {
                    emit fetchFailed(targetPath, reply->errorString());
                }
                return;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            if (!doc.isObject()) {
                emit fetchFailed(targetPath, QStringLiteral("Invalid response from lyrics server."));
                return;
            }
            const QJsonObject obj = doc.object();
            const QString synced = obj.value(QStringLiteral("syncedLyrics")).toString().trimmed();
            if (!synced.isEmpty()) {
                emit lyricsFetched(targetPath, synced, true);
                return;
            }
            const QString plain = obj.value(QStringLiteral("plainLyrics")).toString().trimmed();
            if (!plain.isEmpty()) {
                emit lyricsFetched(targetPath, plain, false);
                return;
            }
            emit fetchFailed(targetPath, QStringLiteral("No synced or plain lyrics available."));
        });
    }

} // namespace stereoz
