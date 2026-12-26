#include "library_store.hpp"
#include "metadata.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>
#include <algorithm>

namespace stereoz {

    TrackTableModel::TrackTableModel(QObject *parent) : QAbstractTableModel(parent) {}

    void TrackTableModel::setTracks(QVector<TrackInfo> tracks) {
        beginResetModel();
        tracks_ = std::move(tracks);
        pathToRow_.clear();
        for (int i = 0; i < tracks_.size(); ++i) {
            pathToRow_.insert(tracks_[i].filePath, i);
        }
        endResetModel();
    }

    const TrackInfo *TrackTableModel::trackAt(int row) const {
        if (row < 0 || row >= tracks_.size()) return nullptr;
        return &tracks_[row];
    }

    int TrackTableModel::findRowByPath(const QString &filePath) const {
        return pathToRow_.value(filePath, -1);
    }

    void TrackTableModel::setLyricsBadge(const QString &filePath, bool hasLyrics, bool synced) {
        const int row = findRowByPath(filePath);
        if (row < 0) return;
        tracks_[row].hasLyrics = hasLyrics;
        tracks_[row].lyricsSynced = synced;
        const QModelIndex idx = index(row, ColLyrics);
        emit dataChanged(idx, idx, {Qt::DisplayRole, Qt::UserRole});
    }

    void TrackTableModel::setActivePath(const QString &filePath) {
        if (activePath_ == filePath) return;
        const int prevRow = findRowByPath(activePath_);
        activePath_ = filePath;
        const int newRow = findRowByPath(activePath_);
        if (prevRow >= 0) emit dataChanged(index(prevRow, 0), index(prevRow, ColCount - 1), {Qt::FontRole, Qt::ForegroundRole});
        if (newRow >= 0) emit dataChanged(index(newRow, 0), index(newRow, ColCount - 1), {Qt::FontRole, Qt::ForegroundRole});
    }

    void TrackTableModel::markTrackError(const QString &filePath, const QString &reason) {
        const int row = findRowByPath(filePath);
        if (row < 0) return;
        tracks_[row].hasError = true;
        tracks_[row].errorReason = reason;
        emit dataChanged(index(row, 0), index(row, ColCount - 1), {Qt::DisplayRole, Qt::ForegroundRole, Qt::ToolTipRole});
    }

    int TrackTableModel::rowCount(const QModelIndex &parent) const {
        return parent.isValid() ? 0 : static_cast<int>(tracks_.size());
    }

    int TrackTableModel::columnCount(const QModelIndex &parent) const {
        return parent.isValid() ? 0 : ColCount;
    }

    QVariant TrackTableModel::data(const QModelIndex &index, int role) const {
        if (!index.isValid() || index.row() >= tracks_.size()) return {};
        const TrackInfo &t = tracks_[index.row()];
        const bool isActive = (t.filePath == activePath_);

        if (role == Qt::DisplayRole) {
            switch (index.column()) {
                case ColTitle: {
                    QString prefix;
                    if (isActive) prefix += QStringLiteral("▶ ");
                    if (t.hasError) prefix += QStringLiteral("⚠ ");
                    return prefix + t.displayTitle();
                }
                case ColArtist: return t.displayArtist();
                case ColAlbum: return t.displayAlbum();
                case ColDuration: return formatDurationSec(t.durationSec);
                case ColLyrics: return t.hasLyrics ? (t.lyricsSynced ? QStringLiteral("LRC") : QStringLiteral("TXT")) : QStringLiteral("—");
                default: break;
            }
        } else if (role == Qt::UserRole) {
            switch (index.column()) {
                case ColTitle: return t.displayTitle().toLower();
                case ColArtist: return t.displayArtist().toLower();
                case ColAlbum: return t.displayAlbum().toLower();
                case ColDuration: return t.durationSec;
                case ColLyrics: return t.hasLyrics ? (t.lyricsSynced ? 2 : 1) : 0;
                default: break;
            }
        } else if (role == Qt::TextAlignmentRole) {
            if (index.column() == ColDuration || index.column() == ColLyrics)
                return QVariant(Qt::AlignCenter);
            return QVariant(Qt::AlignVCenter | Qt::AlignLeft);
        } else if (role == Qt::FontRole && isActive) {
            QFont f;
            f.setBold(true);
            return f;
        } else if (role == Qt::ForegroundRole) {
            if (isActive) return QPalette().color(QPalette::Highlight);
            if (t.hasError) return QColor(0xff, 0x6b, 0x6b);
        } else if (role == Qt::ToolTipRole) {
            if (t.hasError) return QStringLiteral("%1\nError: %2").arg(t.filePath, t.errorReason);
            return t.filePath;
        }
        return {};
    }

    QVariant TrackTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
        switch (section) {
            case ColTitle: return QStringLiteral("Title");
            case ColArtist: return QStringLiteral("Artist");
            case ColAlbum: return QStringLiteral("Album");
            case ColDuration: return QStringLiteral("Time");
            case ColLyrics: return QStringLiteral("Lyrics");
            default: return {};
        }
    }

    TrackFilterProxy::TrackFilterProxy(QObject *parent) : QSortFilterProxyModel(parent) {
        setSortRole(Qt::UserRole);
        setFilterCaseSensitivity(Qt::CaseInsensitive);
        setDynamicSortFilter(true);
    }

    void TrackFilterProxy::setSearchQuery(const QString &query) {
        query_ = query.trimmed().toLower();
        invalidateFilter();
    }

    void TrackFilterProxy::setHideErrors(bool hide) {
        if (hideErrors_ == hide) return;
        hideErrors_ = hide;
        invalidateFilter();
    }

    bool TrackFilterProxy::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const {
        const auto *m = qobject_cast<TrackTableModel *>(sourceModel());
        if (!m) return QSortFilterProxyModel::filterAcceptsRow(sourceRow, sourceParent);
        const TrackInfo *t = m->trackAt(sourceRow);
        if (!t) return false;
        if (hideErrors_ && t->hasError) return false;
        if (query_.isEmpty()) return true;
        return t->displayTitle().toLower().contains(query_) ||
        t->displayArtist().toLower().contains(query_) ||
        t->displayAlbum().toLower().contains(query_) ||
        t->filePath.toLower().contains(query_);
    }

    PlaylistStore::PlaylistStore() { load(); }

    QString PlaylistStore::storagePath() const {
        const QString cfg = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QDir().mkpath(cfg);
        return QDir(cfg).filePath(QStringLiteral("playlists.json"));
    }

    void PlaylistStore::load() {
        playlists_.clear();
        QFile f(storagePath());
        if (!f.open(QIODevice::ReadOnly)) return;
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (!doc.isArray()) return;
        for (const QJsonValue &val : doc.array()) {
            if (!val.isObject()) continue;
            const QJsonObject obj = val.toObject();
            Playlist pl;
            pl.name = obj.value(QStringLiteral("name")).toString().trimmed();
            if (pl.name.isEmpty()) continue;
            for (const QJsonValue &pv : obj.value(QStringLiteral("tracks")).toArray()) {
                const QString p = pv.toString();
                if (!p.isEmpty()) pl.filePaths.push_back(p);
            }
            playlists_.push_back(std::move(pl));
        }
    }

    bool PlaylistStore::save() const {
        QJsonArray arr;
        for (const Playlist &pl : playlists_) {
            QJsonObject obj;
            obj.insert(QStringLiteral("name"), pl.name);
            QJsonArray tracks;
            for (const QString &p : pl.filePaths) tracks.append(p);
            obj.insert(QStringLiteral("tracks"), tracks);
            arr.append(obj);
        }
        QFile f(storagePath());
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        f.write(QJsonDocument(arr).toJson(QJsonDocument::Indented));
        return true;
    }

    int PlaylistStore::indexOf(const QString &name) const {
        for (int i = 0; i < playlists_.size(); ++i) {
            if (playlists_[i].name.compare(name, Qt::CaseInsensitive) == 0) return i;
        }
        return -1;
    }

    bool PlaylistStore::createPlaylist(const QString &name) {
        const QString cleaned = name.trimmed();
        if (cleaned.isEmpty() || indexOf(cleaned) >= 0) return false;
        playlists_.push_back({cleaned, {}});
        return save();
    }

    bool PlaylistStore::renamePlaylist(int index, const QString &newName) {
        const QString cleaned = newName.trimmed();
        if (index < 0 || index >= playlists_.size() || cleaned.isEmpty()) return false;
        const int existing = indexOf(cleaned);
        if (existing >= 0 && existing != index) return false;
        playlists_[index].name = cleaned;
        return save();
    }

    bool PlaylistStore::deletePlaylist(int index) {
        if (index < 0 || index >= playlists_.size()) return false;
        playlists_.removeAt(index);
        return save();
    }

    bool PlaylistStore::addTrack(int index, const QString &filePath) {
        if (index < 0 || index >= playlists_.size() || filePath.isEmpty()) return false;
        playlists_[index].filePaths.push_back(filePath);
        return save();
    }

    bool PlaylistStore::removeTrack(int index, int trackPos) {
        if (index < 0 || index >= playlists_.size()) return false;
        auto &list = playlists_[index].filePaths;
        if (trackPos < 0 || trackPos >= list.size()) return false;
        list.removeAt(trackPos);
        return save();
    }

    bool PlaylistStore::moveTrack(int index, int fromPos, int toPos) {
        if (index < 0 || index >= playlists_.size()) return false;
        auto &list = playlists_[index].filePaths;
        if (fromPos < 0 || fromPos >= list.size() || toPos < 0 || toPos >= list.size() || fromPos == toPos)
            return false;
        list.move(fromPos, toPos);
        return save();
    }

    int PlaylistStore::importM3u(const QString &m3uPath, const QString &preferredName) {
        QFile f(m3uPath);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return -1;

        const QFileInfo m3uInfo(m3uPath);
        const QDir baseDir = m3uInfo.dir();
        const QString raw = QString::fromUtf8(f.readAll());
        const QStringList lines = raw.split(QRegularExpression(QStringLiteral(R"(\r?\n)")));

        QStringList parsedTracks;
        for (QString line : lines) {
            line = line.trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;

            QString resolved;
            if (line.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)) {
                resolved = QUrl(line).toLocalFile();
            } else if (QFileInfo(line).isAbsolute()) {
                resolved = QFileInfo(line).absoluteFilePath();
            } else {
                resolved = baseDir.absoluteFilePath(line);
            }
            resolved = QDir::cleanPath(resolved);
            if (!resolved.isEmpty()) parsedTracks.push_back(resolved);
        }

        if (parsedTracks.isEmpty()) return -1;

        QString baseName = preferredName.trimmed().isEmpty() ? m3uInfo.completeBaseName() : preferredName.trimmed();
        QString finalName = baseName;
        int suffix = 2;
        while (indexOf(finalName) >= 0) {
            finalName = QStringLiteral("%1 (%2)").arg(baseName).arg(suffix++);
        }

        playlists_.push_back({finalName, std::move(parsedTracks)});
        save();
        return static_cast<int>(playlists_.size()) - 1;
    }

    bool PlaylistStore::exportM3u(int index, const QString &m3uPath, const TrackTableModel *metaModel) const {
        if (index < 0 || index >= playlists_.size()) return false;
        QFile f(m3uPath);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;

        const Playlist &pl = playlists_[index];
        QByteArray out;
        out.append("#EXTM3U\n");
        out.append("#PLAYLIST:" + pl.name.toUtf8() + "\n");

        for (const QString &fp : pl.filePaths) {
            int dur = -1;
            QString label = QFileInfo(fp).completeBaseName();
            if (metaModel) {
                const int row = metaModel->findRowByPath(fp);
                if (row >= 0) {
                    if (const TrackInfo *t = metaModel->trackAt(row)) {
                        dur = t->durationSec > 0 ? t->durationSec : -1;
                        if (!t->artist.isEmpty())
                            label = QStringLiteral("%1 - %2").arg(t->artist, t->displayTitle());
                        else
                            label = t->displayTitle();
                    }
                }
            }
            out.append("#EXTINF:" + QByteArray::number(dur) + "," + label.toUtf8() + "\n");
            out.append(fp.toUtf8() + "\n");
        }

        f.write(out);
        return true;
    }

    QString libraryCacheFilePath() {
        const QString cacheDir = QDir::home().filePath(QStringLiteral(".cache/xotic-stereoz"));
        QDir().mkpath(cacheDir);
        return QDir(cacheDir).filePath(QStringLiteral("library.json"));
    }

    bool saveLibraryCache(const QString &rootDir, const QVector<TrackInfo> &tracks) {
        QJsonObject root;
        root.insert(QStringLiteral("version"), 2);
        root.insert(QStringLiteral("rootDir"), rootDir);

        QJsonArray arr;
        for (const TrackInfo &t : tracks) {
            QJsonObject obj;
            obj.insert(QStringLiteral("filePath"), t.filePath);
            obj.insert(QStringLiteral("title"), t.title);
            obj.insert(QStringLiteral("artist"), t.artist);
            obj.insert(QStringLiteral("album"), t.album);
            obj.insert(QStringLiteral("trackNumber"), t.trackNumber);
            obj.insert(QStringLiteral("durationSec"), t.durationSec);
            obj.insert(QStringLiteral("bitrateKbps"), t.bitrateKbps);
            obj.insert(QStringLiteral("sampleRateHz"), t.sampleRateHz);
            obj.insert(QStringLiteral("channels"), t.channels);
            obj.insert(QStringLiteral("fileSizeBytes"), static_cast<qint64>(t.fileSizeBytes));
            obj.insert(QStringLiteral("hasLyrics"), t.hasLyrics);
            obj.insert(QStringLiteral("lyricsSynced"), t.lyricsSynced);
            obj.insert(QStringLiteral("hasError"), t.hasError);
            obj.insert(QStringLiteral("errorReason"), t.errorReason);
            arr.append(obj);
        }
        root.insert(QStringLiteral("tracks"), arr);

        QFile f(libraryCacheFilePath());
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
        return true;
    }

    bool loadLibraryCache(const QString &expectedDir, QVector<TrackInfo> &outTracks, QString *cachedDirOut) {
        outTracks.clear();
        QFile f(libraryCacheFilePath());
        if (!f.open(QIODevice::ReadOnly)) return false;

        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (!doc.isObject()) return false;
        const QJsonObject root = doc.object();
        const QString cachedDir = root.value(QStringLiteral("rootDir")).toString();
        if (cachedDirOut) *cachedDirOut = cachedDir;

        if (!expectedDir.isEmpty() && QDir::cleanPath(cachedDir) != QDir::cleanPath(expectedDir)) {
            return false;
        }

        const QJsonArray arr = root.value(QStringLiteral("tracks")).toArray();
        outTracks.reserve(arr.size());
        for (const QJsonValue &v : arr) {
            if (!v.isObject()) continue;
            const QJsonObject obj = v.toObject();
            const QString fp = obj.value(QStringLiteral("filePath")).toString();
            if (fp.isEmpty() || !QFileInfo::exists(fp)) continue;

            TrackInfo t;
            t.filePath = fp;
            t.title = obj.value(QStringLiteral("title")).toString();
            t.artist = obj.value(QStringLiteral("artist")).toString();
            t.album = obj.value(QStringLiteral("album")).toString();
            t.trackNumber = obj.value(QStringLiteral("trackNumber")).toInt();
            t.durationSec = obj.value(QStringLiteral("durationSec")).toInt();
            t.bitrateKbps = obj.value(QStringLiteral("bitrateKbps")).toInt();
            t.sampleRateHz = obj.value(QStringLiteral("sampleRateHz")).toInt();
            t.channels = obj.value(QStringLiteral("channels")).toInt();
            t.fileSizeBytes = obj.value(QStringLiteral("fileSizeBytes")).toVariant().toLongLong();
            t.hasLyrics = obj.value(QStringLiteral("hasLyrics")).toBool();
            t.lyricsSynced = obj.value(QStringLiteral("lyricsSynced")).toBool();
            t.hasError = obj.value(QStringLiteral("hasError")).toBool();
            t.errorReason = obj.value(QStringLiteral("errorReason")).toString();
            outTracks.push_back(std::move(t));
        }
        return !outTracks.isEmpty();
    }

    QString errorLogFilePath() {
        const QString cacheDir = QDir::home().filePath(QStringLiteral(".cache/xotic-stereoz"));
        QDir().mkpath(cacheDir);
        return QDir(cacheDir).filePath(QStringLiteral("error_tracks.log"));
    }

    bool writeErrorLogFile(const QVector<TrackInfo> &tracks) {
        QFile f(errorLogFilePath());
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
        int errCount = 0;
        for (const TrackInfo &t : tracks) {
            if (!t.hasError) continue;
            ++errCount;
            f.write(QStringLiteral("[%1] %2 — %3\n")
            .arg(errCount)
            .arg(t.filePath, t.errorReason.isEmpty() ? QStringLiteral("Unknown error") : t.errorReason)
            .toUtf8());
        }
        if (errCount == 0) {
            f.write("No unreadable or error tracks detected.\n");
        }
        return true;
    }

    QVector<TrackInfo> scanDirectoryRecursive(const QString &rootDir) {
        QVector<TrackInfo> result;
        if (rootDir.isEmpty() || !QDir(rootDir).exists()) return result;

        QStringList files;
        QDirIterator it(rootDir, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            if (metadata::isSupportedAudioFile(path)) files.push_back(path);
        }
        std::sort(files.begin(), files.end(), [](const QString &a, const QString &b) {
            return a.compare(b, Qt::CaseInsensitive) < 0;
        });

        result.reserve(files.size());
        for (const QString &path : files) {
            result.push_back(metadata::readTrackInfo(path));
        }
        return result;
    }

} // namespace stereoz
