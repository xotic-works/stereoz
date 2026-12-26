#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>

namespace stereoz {

    struct TrackInfo {
        QString filePath;
        QString title;
        QString artist;
        QString album;
        int trackNumber = 0;
        int durationSec = 0;
        int bitrateKbps = 0;
        int sampleRateHz = 0;
        int channels = 0;
        qint64 fileSizeBytes = 0;
        bool hasLyrics = false;
        bool lyricsSynced = false;
        bool hasError = false;
        QString errorReason;

        QString displayTitle() const { return title.isEmpty() ? filePath : title; }
        QString displayArtist() const { return artist.isEmpty() ? QStringLiteral("Unknown Artist") : artist; }
        QString displayAlbum() const { return album.isEmpty() ? QStringLiteral("Unknown Album") : album; }
    };

    struct LyricLine {
        qint64 timeMs = 0;
        QString text;
    };

    struct TrackMediaDetails {
        QImage coverArt;
        bool isSynced = false;
        QVector<LyricLine> syncedLines;
        QString plainLyrics;
        QString source;

        bool hasLyrics() const {
            return isSynced ? !syncedLines.isEmpty() : !plainLyrics.trimmed().isEmpty();
        }
    };

    struct Playlist {
        QString name;
        QStringList filePaths;
    };

    enum class LyricistBgMode {
        FollowAlbumArt = 0,
        CustomColor = 1,
        CustomImage = 2
    };

    struct LyricistBgConfig {
        LyricistBgMode mode = LyricistBgMode::FollowAlbumArt;
        QColor customColor = QColor(0x1a, 0x17, 0x1d);
        QString customImagePath;
        int dimPercent = 58;
    };

    inline QString formatDurationMs(qint64 ms) {
        if (ms < 0) ms = 0;
        const qint64 totalSec = ms / 1000;
        const qint64 hours = totalSec / 3600;
        const qint64 mins = (totalSec % 3600) / 60;
        const qint64 secs = totalSec % 60;
        if (hours > 0) {
            return QStringLiteral("%1:%2:%3")
            .arg(hours)
            .arg(mins, 2, 10, QChar('0'))
            .arg(secs, 2, 10, QChar('0'));
        }
        return QStringLiteral("%1:%2").arg(mins).arg(secs, 2, 10, QChar('0'));
    }

    inline QString formatDurationSec(int sec) {
        return formatDurationMs(static_cast<qint64>(sec) * 1000);
    }

    inline QString formatFileSize(qint64 bytes) {
        if (bytes <= 0) return QStringLiteral("0 B");
        const double kb = bytes / 1024.0;
        if (kb < 1024.0) return QStringLiteral("%1 KB").arg(kb, 0, 'f', 1);
        const double mb = kb / 1024.0;
        if (mb < 1024.0) return QStringLiteral("%1 MB").arg(mb, 0, 'f', 2);
        return QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 2);
    }

} // namespace stereoz
