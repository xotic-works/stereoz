#pragma once

#include "types.hpp"

#include <QAbstractTableModel>
#include <QHash>
#include <QSortFilterProxyModel>

namespace stereoz {

    class TrackTableModel : public QAbstractTableModel {
        Q_OBJECT
    public:
        enum Column {
            ColTitle = 0,
            ColArtist,
            ColAlbum,
            ColDuration,
            ColLyrics,
            ColCount
        };

        explicit TrackTableModel(QObject *parent = nullptr);

        void setTracks(QVector<TrackInfo> tracks);
        const QVector<TrackInfo> &tracks() const { return tracks_; }
        const TrackInfo *trackAt(int row) const;
        int findRowByPath(const QString &filePath) const;
        void setLyricsBadge(const QString &filePath, bool hasLyrics, bool synced);
        void setActivePath(const QString &filePath);
        void markTrackError(const QString &filePath, const QString &reason);

        int rowCount(const QModelIndex &parent = {}) const override;
        int columnCount(const QModelIndex &parent = {}) const override;
        QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
        QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    private:
        QVector<TrackInfo> tracks_;
        QHash<QString, int> pathToRow_;
        QString activePath_;
    };

    class TrackFilterProxy : public QSortFilterProxyModel {
        Q_OBJECT
    public:
        explicit TrackFilterProxy(QObject *parent = nullptr);
        void setSearchQuery(const QString &query);
        void setHideErrors(bool hide);

    protected:
        bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

    private:
        QString query_;
        bool hideErrors_ = false;
    };

    class PlaylistStore {
    public:
        PlaylistStore();

        void load();
        bool save() const;

        const QVector<Playlist> &playlists() const { return playlists_; }
        int indexOf(const QString &name) const;
        bool createPlaylist(const QString &name);
        bool renamePlaylist(int index, const QString &newName);
        bool deletePlaylist(int index);
        bool addTrack(int index, const QString &filePath);
        bool removeTrack(int index, int trackPos);
        bool moveTrack(int index, int fromPos, int toPos);

        int importM3u(const QString &m3uPath, const QString &preferredName = {});
        bool exportM3u(int index, const QString &m3uPath, const TrackTableModel *metaModel = nullptr) const;

    private:
        QString storagePath() const;
        QVector<Playlist> playlists_;
    };

    QString libraryCacheFilePath();
    bool saveLibraryCache(const QString &rootDir, const QVector<TrackInfo> &tracks);
    bool loadLibraryCache(const QString &expectedDir, QVector<TrackInfo> &outTracks, QString *cachedDirOut = nullptr);

    QString errorLogFilePath();
    bool writeErrorLogFile(const QVector<TrackInfo> &tracks);

    QVector<TrackInfo> scanDirectoryRecursive(const QString &rootDir);

} // namespace stereoz
