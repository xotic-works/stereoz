#pragma once

#include "types.hpp"

namespace stereoz::metadata {

    struct ExtendedTrackMeta {
        int year = 0;
        QString genre;
        QString comment;
        QString codec;
        bool isLossless = false;
        int bitDepth = 0;
    };

    bool isSupportedAudioFile(const QString &filePath);
    TrackInfo readTrackInfo(const QString &filePath);
    QImage readCoverArtOnly(const QString &filePath);
    TrackMediaDetails readMediaDetails(const QString &filePath);
    ExtendedTrackMeta readExtendedMeta(const QString &filePath);

    QVector<LyricLine> parseLrcContent(const QString &text);
    bool looksLikeLrc(const QString &text);
    bool saveSidecarLyrics(const QString &audioPath, const QString &content, bool isSynced, QString *savedPathOut = nullptr);

} // namespace stereoz::metadata
