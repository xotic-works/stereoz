#pragma once

#include "types.hpp"

#include <QNetworkAccessManager>
#include <QObject>

namespace stereoz {

    class LyricsFetcher : public QObject {
        Q_OBJECT
    public:
        explicit LyricsFetcher(QObject *parent = nullptr);
        void fetch(const TrackInfo &track);

    signals:
        void lyricsFetched(const QString &filePath, const QString &content, bool isSynced);
        void fetchFailed(const QString &filePath, const QString &reason);

    private:
        QNetworkAccessManager nam_;
    };

} // namespace stereoz
