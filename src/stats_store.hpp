#pragma once

#include "types.hpp"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QString>
#include <QVector>
#include <algorithm>

namespace stereoz {

    struct RecapEntry {
        QString filePath;
        QString title;
        QString artist;
        int plays = 0;
        QString lastPlayedIso;
    };

    class StatsStore {
    public:
        StatsStore() { load(); }

        static QString currentYearMonth() {
            return QDate::currentDate().toString(QStringLiteral("yyyy-MM"));
        }

        QString storagePath() const {
            const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
            QDir().mkpath(dir);
            return QDir(dir).filePath(QStringLiteral("play_stats.json"));
        }

        void load() {
            root_ = QJsonObject();
            QFile f(storagePath());
            if (!f.open(QIODevice::ReadOnly)) return;
            const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
            if (doc.isObject()) root_ = doc.object();
        }

        bool save() const {
            QFile f(storagePath());
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
            f.write(QJsonDocument(root_).toJson(QJsonDocument::Compact));
            return true;
        }

        void recordPlay(const TrackInfo &track) {
            if (track.filePath.isEmpty()) return;
            const QString ym = currentYearMonth();
            const QString nowIso = QDateTime::currentDateTime().toString(Qt::ISODate);

            QJsonObject months = root_.value(QStringLiteral("months")).toObject();
            QJsonObject monthObj = months.value(ym).toObject();
            QJsonObject entry = monthObj.value(track.filePath).toObject();
            entry.insert(QStringLiteral("plays"), entry.value(QStringLiteral("plays")).toInt(0) + 1);
            entry.insert(QStringLiteral("title"), track.displayTitle());
            entry.insert(QStringLiteral("artist"), track.displayArtist());
            entry.insert(QStringLiteral("lastPlayed"), nowIso);
            monthObj.insert(track.filePath, entry);
            months.insert(ym, monthObj);
            root_.insert(QStringLiteral("months"), months);

            QJsonObject totals = root_.value(QStringLiteral("totals")).toObject();
            QJsonObject tEntry = totals.value(track.filePath).toObject();
            tEntry.insert(QStringLiteral("plays"), tEntry.value(QStringLiteral("plays")).toInt(0) + 1);
            tEntry.insert(QStringLiteral("lastPlayed"), nowIso);
            totals.insert(track.filePath, tEntry);
            root_.insert(QStringLiteral("totals"), totals);

            save();
        }

        int playCountAllTime(const QString &filePath) const {
            return root_.value(QStringLiteral("totals")).toObject()
            .value(filePath).toObject()
            .value(QStringLiteral("plays")).toInt(0);
        }

        int playCountThisMonth(const QString &filePath) const {
            return root_.value(QStringLiteral("months")).toObject()
            .value(currentYearMonth()).toObject()
            .value(filePath).toObject()
            .value(QStringLiteral("plays")).toInt(0);
        }

        QString lastPlayedFormatted(const QString &filePath) const {
            const QString iso = root_.value(QStringLiteral("totals")).toObject()
            .value(filePath).toObject()
            .value(QStringLiteral("lastPlayed")).toString();
            if (iso.isEmpty()) return QStringLiteral("Never");
            const QDateTime dt = QDateTime::fromString(iso, Qt::ISODate);
            return dt.isValid() ? dt.toString(QStringLiteral("yyyy-MM-dd HH:mm")) : iso;
        }

        QVector<RecapEntry> topTracksForMonth(const QString &yearMonth, int limit = 10) const {
            QVector<RecapEntry> list;
            const QJsonObject monthObj = root_.value(QStringLiteral("months")).toObject()
            .value(yearMonth).toObject();

            list.reserve(monthObj.size());
            for (auto it = monthObj.constBegin(); it != monthObj.constEnd(); ++it) {
                const QJsonObject obj = it.value().toObject();
                const int plays = obj.value(QStringLiteral("plays")).toInt(0);
                if (plays <= 0) continue;
                RecapEntry e;
                e.filePath = it.key();
                e.title = obj.value(QStringLiteral("title")).toString();
                e.artist = obj.value(QStringLiteral("artist")).toString();
                e.plays = plays;
                e.lastPlayedIso = obj.value(QStringLiteral("lastPlayed")).toString();
                list.push_back(std::move(e));
            }

            std::sort(list.begin(), list.end(), [](const RecapEntry &a, const RecapEntry &b) {
                if (a.plays != b.plays) return a.plays > b.plays;
                return a.lastPlayedIso > b.lastPlayedIso;
            });

            if (limit > 0 && list.size() > limit) list.resize(limit);
            return list;
        }

    private:
        QJsonObject root_;
    };

} // namespace stereoz
