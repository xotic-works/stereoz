#include "metadata.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>
#include <algorithm>

#include <taglib/taglib.h>
#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/audioproperties.h>
#include <taglib/mpegfile.h>
#include <taglib/id3v2tag.h>
#include <taglib/attachedpictureframe.h>
#include <taglib/unsynchronizedlyricsframe.h>
#include <taglib/synchronizedlyricsframe.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>
#include <taglib/flacproperties.h>
#include <taglib/xiphcomment.h>
#include <taglib/vorbisfile.h>
#include <taglib/opusfile.h>
#include <taglib/mp4file.h>
#include <taglib/mp4tag.h>
#include <taglib/mp4coverart.h>
#include <taglib/mp4item.h>

namespace stereoz::metadata {
    namespace {

        QString tlToQString(const TagLib::String &s) {
            if (s.isEmpty()) return {};
            return QString::fromUtf8(s.toCString(true));
        }

        QString decodeTextBytes(const QByteArray &raw) {
            if (raw.isEmpty()) return {};
            QStringDecoder utf8(QStringDecoder::Utf8);
            QString decoded = utf8.decode(raw);
            if (!utf8.hasError()) return decoded;
            return QString::fromLatin1(raw);
        }

        QString readTextFile(const QString &path) {
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly)) return {};
            return decodeTextBytes(f.readAll());
        }

        QImage imageFromByteVector(const TagLib::ByteVector &bv) {
            if (bv.isEmpty()) return {};
            QImage img;
            img.loadFromData(reinterpret_cast<const uchar *>(bv.data()), static_cast<int>(bv.size()));
            return img;
        }

        QString sidecarPath(const QString &audioPath, const QString &ext) {
            const QFileInfo fi(audioPath);
            return fi.dir().filePath(fi.completeBaseName() + ext);
        }

        QImage findSidecarCover(const QString &audioPath) {
            const QDir dir = QFileInfo(audioPath).dir();
            static const QStringList kNames = {
                QStringLiteral("cover.jpg"), QStringLiteral("cover.png"), QStringLiteral("cover.webp"),
                QStringLiteral("folder.jpg"), QStringLiteral("folder.png"),
                QStringLiteral("album.jpg"), QStringLiteral("album.png"),
                QStringLiteral("front.jpg"), QStringLiteral("front.png")
            };
            const QString base = QFileInfo(audioPath).completeBaseName();
            for (const QString &ext : {QStringLiteral(".jpg"), QStringLiteral(".png"), QStringLiteral(".webp")}) {
                const QString p = dir.filePath(base + ext);
                if (QFileInfo::exists(p)) {
                    QImage img(p);
                    if (!img.isNull()) return img;
                }
            }
            for (const QString &name : kNames) {
                const QString p = dir.filePath(name);
                if (QFileInfo::exists(p)) {
                    QImage img(p);
                    if (!img.isNull()) return img;
                }
            }
            return {};
        }

        QImage pickFlacPicture(const TagLib::List<TagLib::FLAC::Picture *> &pics) {
            const TagLib::FLAC::Picture *chosen = nullptr;
            for (const auto *pic : pics) {
                if (!pic || pic->data().isEmpty()) continue;
                if (pic->type() == TagLib::FLAC::Picture::FrontCover) {
                    chosen = pic;
                    break;
                }
                if (!chosen) chosen = pic;
            }
            return chosen ? imageFromByteVector(chosen->data()) : QImage{};
        }

        QString xiphLyricsValue(const TagLib::Ogg::XiphComment *xiph, bool *likelySynced) {
            if (!xiph) return {};
            const auto &fields = xiph->fieldListMap();
            static const char *kSyncedKeys[] = {"SYNCEDLYRICS", "LYRICS_SYNCED"};
            static const char *kPlainKeys[] = {"LYRICS", "UNSYNCEDLYRICS", "UNSYNCED LYRICS"};

            for (const char *key : kSyncedKeys) {
                if (fields.contains(key) && !fields[key].isEmpty()) {
                    *likelySynced = true;
                    return tlToQString(fields[key].front());
                }
            }
            for (const char *key : kPlainKeys) {
                if (fields.contains(key) && !fields[key].isEmpty()) {
                    const QString val = tlToQString(fields[key].front());
                    *likelySynced = looksLikeLrc(val);
                    return val;
                }
            }
            return {};
        }

        void assignLyricsText(TrackMediaDetails &out, const QString &raw, const QString &source) {
            const QString cleaned = raw.trimmed();
            if (cleaned.isEmpty()) return;
            if (looksLikeLrc(cleaned)) {
                auto lines = parseLrcContent(cleaned);
                if (!lines.isEmpty()) {
                    out.isSynced = true;
                    out.syncedLines = std::move(lines);
                    out.source = source + QStringLiteral(" (synced)");
                    return;
                }
            }
            out.isSynced = false;
            out.plainLyrics = cleaned;
            out.source = source;
        }

        bool probeQuickLyrics(const QString &filePath, const QString &ext, bool *syncedOut) {
            *syncedOut = false;
            if (QFileInfo::exists(sidecarPath(filePath, QStringLiteral(".lrc")))) {
                *syncedOut = true;
                return true;
            }
            if (QFileInfo::exists(sidecarPath(filePath, QStringLiteral(".txt")))) {
                return true;
            }

            const QByteArray encoded = QFile::encodeName(filePath);
            if (ext == QStringLiteral("mp3")) {
                TagLib::MPEG::File f(encoded.constData(), false);
                if (auto *id3 = f.ID3v2Tag(false)) {
                    if (!id3->frameList("SYLT").isEmpty()) {
                        *syncedOut = true;
                        return true;
                    }
                    const auto &uslt = id3->frameList("USLT");
                    if (!uslt.isEmpty()) {
                        if (auto *frame = dynamic_cast<const TagLib::ID3v2::UnsynchronizedLyricsFrame *>(uslt.front())) {
                            const QString txt = tlToQString(frame->text());
                            if (!txt.trimmed().isEmpty()) {
                                *syncedOut = looksLikeLrc(txt);
                                return true;
                            }
                        }
                    }
                }
            } else if (ext == QStringLiteral("flac")) {
                TagLib::FLAC::File f(encoded.constData(), false);
                bool s = false;
                const QString val = xiphLyricsValue(f.xiphComment(false), &s);
                if (!val.trimmed().isEmpty()) {
                    *syncedOut = s;
                    return true;
                }
            } else if (ext == QStringLiteral("ogg")) {
                TagLib::Ogg::Vorbis::File f(encoded.constData(), false);
                bool s = false;
                const QString val = xiphLyricsValue(f.tag(), &s);
                if (!val.trimmed().isEmpty()) {
                    *syncedOut = s;
                    return true;
                }
            } else if (ext == QStringLiteral("opus")) {
                TagLib::Ogg::Opus::File f(encoded.constData(), false);
                bool s = false;
                const QString val = xiphLyricsValue(f.tag(), &s);
                if (!val.trimmed().isEmpty()) {
                    *syncedOut = s;
                    return true;
                }
            } else if (ext == QStringLiteral("m4a") || ext == QStringLiteral("mp4") || ext == QStringLiteral("aac")) {
                TagLib::MP4::File f(encoded.constData(), false);
                if (auto *mp4Tag = f.tag()) {
                    const char *kLyrAtom = "\xC2\xA9lyr";
                    #if TAGLIB_MAJOR_VERSION >= 2
                    if (mp4Tag->contains(kLyrAtom)) {
                        const auto sl = mp4Tag->item(kLyrAtom).toStringList();
                        if (!sl.isEmpty()) {
                            const QString txt = tlToQString(sl.front());
                            if (!txt.trimmed().isEmpty()) {
                                *syncedOut = looksLikeLrc(txt);
                                return true;
                            }
                        }
                    }
                    #else
                    const auto &map = mp4Tag->itemListMap();
                    if (map.contains(kLyrAtom)) {
                        const auto sl = map[kLyrAtom].toStringList();
                        if (!sl.isEmpty()) {
                            const QString txt = tlToQString(sl.front());
                            if (!txt.trimmed().isEmpty()) {
                                *syncedOut = looksLikeLrc(txt);
                                return true;
                            }
                        }
                    }
                    #endif
                }
            }
            return false;
        }

    } // namespace

    bool isSupportedAudioFile(const QString &filePath) {
        static const QSet<QString> kExts = {
            QStringLiteral("mp3"), QStringLiteral("flac"), QStringLiteral("ogg"),
            QStringLiteral("opus"), QStringLiteral("m4a"), QStringLiteral("mp4"),
            QStringLiteral("wav"), QStringLiteral("aac"), QStringLiteral("wma"),
            QStringLiteral("wv"), QStringLiteral("ape")
        };
        return kExts.contains(QFileInfo(filePath).suffix().toLower());
    }

    TrackInfo readTrackInfo(const QString &filePath) {
        const QFileInfo fi(filePath);
        TrackInfo info;
        info.filePath = fi.absoluteFilePath();
        info.title = fi.completeBaseName();
        info.fileSizeBytes = fi.size();

        if (!fi.exists() || fi.size() == 0) {
            info.hasError = true;
            info.errorReason = !fi.exists() ? QStringLiteral("File does not exist")
            : QStringLiteral("Empty file (0 bytes)");
            return info;
        }

        const QByteArray encoded = QFile::encodeName(info.filePath);
        TagLib::FileRef ref(encoded.constData(), true, TagLib::AudioProperties::Fast);
        if (ref.isNull()) {
            info.hasError = true;
            info.errorReason = QStringLiteral("Unreadable or corrupt audio container (TagLib failed to open)");
            return info;
        }

        if (auto *tag = ref.tag()) {
            const QString t = tlToQString(tag->title()).trimmed();
            const QString a = tlToQString(tag->artist()).trimmed();
            const QString al = tlToQString(tag->album()).trimmed();
            if (!t.isEmpty()) info.title = t;
            info.artist = a;
            info.album = al;
            info.trackNumber = static_cast<int>(tag->track());
        }
        if (auto *props = ref.audioProperties()) {
            info.durationSec = props->lengthInSeconds();
            info.bitrateKbps = props->bitrate();
            info.sampleRateHz = props->sampleRate();
            info.channels = props->channels();
            if (info.durationSec <= 0 && info.bitrateKbps <= 0) {
                info.hasError = true;
                info.errorReason = QStringLiteral("Invalid audio stream (0s duration / 0 kbps bitrate)");
            }
        } else {
            info.hasError = true;
            info.errorReason = QStringLiteral("Missing audio properties");
        }

        bool synced = false;
        info.hasLyrics = probeQuickLyrics(info.filePath, fi.suffix().toLower(), &synced);
        info.lyricsSynced = synced;
        return info;
    }

    QImage readCoverArtOnly(const QString &filePath) {
        QImage cover;
        const QFileInfo fi(filePath);
        if (!fi.exists()) return cover;
        const QString ext = fi.suffix().toLower();
        const QByteArray encoded = QFile::encodeName(filePath);

        if (ext == QStringLiteral("mp3")) {
            TagLib::MPEG::File f(encoded.constData(), false);
            if (auto *id3 = f.ID3v2Tag(false)) {
                const TagLib::ID3v2::AttachedPictureFrame *chosenPic = nullptr;
                for (auto *frame : id3->frameList("APIC")) {
                    if (auto *pic = dynamic_cast<const TagLib::ID3v2::AttachedPictureFrame *>(frame)) {
                        if (pic->picture().isEmpty()) continue;
                        if (pic->type() == TagLib::ID3v2::AttachedPictureFrame::FrontCover) {
                            chosenPic = pic;
                            break;
                        }
                        if (!chosenPic) chosenPic = pic;
                    }
                }
                if (chosenPic) cover = imageFromByteVector(chosenPic->picture());
            }
        } else if (ext == QStringLiteral("flac")) {
            TagLib::FLAC::File f(encoded.constData(), false);
            cover = pickFlacPicture(f.pictureList());
        } else if (ext == QStringLiteral("ogg")) {
            TagLib::Ogg::Vorbis::File f(encoded.constData(), false);
            if (auto *xiph = f.tag()) cover = pickFlacPicture(xiph->pictureList());
        } else if (ext == QStringLiteral("opus")) {
            TagLib::Ogg::Opus::File f(encoded.constData(), false);
            if (auto *xiph = f.tag()) cover = pickFlacPicture(xiph->pictureList());
        } else if (ext == QStringLiteral("m4a") || ext == QStringLiteral("mp4") || ext == QStringLiteral("aac")) {
            TagLib::MP4::File f(encoded.constData(), false);
            if (auto *mp4Tag = f.tag()) {
                #if TAGLIB_MAJOR_VERSION >= 2
                if (mp4Tag->contains("covr")) {
                    const auto covr = mp4Tag->item("covr").toCoverArtList();
                    if (!covr.isEmpty()) cover = imageFromByteVector(covr.front().data());
                }
                #else
                const auto &map = mp4Tag->itemListMap();
                if (map.contains("covr")) {
                    const auto covr = map["covr"].toCoverArtList();
                    if (!covr.isEmpty()) cover = imageFromByteVector(covr.front().data());
                }
                #endif
            }
        }

        if (cover.isNull()) cover = findSidecarCover(filePath);
        return cover;
    }

    ExtendedTrackMeta readExtendedMeta(const QString &filePath) {
        ExtendedTrackMeta out;
        const QFileInfo fi(filePath);
        if (!fi.exists()) return out;

        const QString ext = fi.suffix().toLower();
        if (ext == QStringLiteral("mp3")) {
            out.codec = QStringLiteral("MPEG Audio Layer III (MP3)");
        } else if (ext == QStringLiteral("flac")) {
            out.codec = QStringLiteral("FLAC");
            out.isLossless = true;
        } else if (ext == QStringLiteral("ogg")) {
            out.codec = QStringLiteral("Ogg Vorbis");
        } else if (ext == QStringLiteral("opus")) {
            out.codec = QStringLiteral("Ogg Opus");
        } else if (ext == QStringLiteral("m4a") || ext == QStringLiteral("mp4") || ext == QStringLiteral("aac")) {
            out.codec = QStringLiteral("AAC / MP4 Container");
        } else if (ext == QStringLiteral("wav")) {
            out.codec = QStringLiteral("PCM WAV");
            out.isLossless = true;
        } else if (ext == QStringLiteral("wv")) {
            out.codec = QStringLiteral("WavPack");
            out.isLossless = true;
        } else if (ext == QStringLiteral("ape")) {
            out.codec = QStringLiteral("Monkey's Audio (APE)");
            out.isLossless = true;
        } else if (ext == QStringLiteral("wma")) {
            out.codec = QStringLiteral("Windows Media Audio");
        } else {
            out.codec = ext.toUpper();
        }

        const QByteArray encoded = QFile::encodeName(filePath);
        TagLib::FileRef ref(encoded.constData(), false);
        if (!ref.isNull() && ref.tag()) {
            out.year = static_cast<int>(ref.tag()->year());
            out.genre = tlToQString(ref.tag()->genre()).trimmed();
            out.comment = tlToQString(ref.tag()->comment()).trimmed();
        }

        if (ext == QStringLiteral("flac")) {
            TagLib::FLAC::File f(encoded.constData(), true);
            if (auto *props = f.audioProperties()) {
                out.bitDepth = props->bitsPerSample();
            }
        }

        return out;
    }

    bool looksLikeLrc(const QString &text) {
        static const QRegularExpression re(QStringLiteral(R"(\[\d{1,3}:\d{2}(?:[.:]\d{1,3})?\])"));
    return re.match(text).hasMatch();
    }

QVector<LyricLine> parseLrcContent(const QString &text) {
    static const QRegularExpression tsRe(QStringLiteral(R"(\[(\d{1,3}):(\d{1,2})(?:[.:](\d{1,3}))?\])"));
    static const QRegularExpression offsetRe(QStringLiteral(R"(^\[offset:\s*([+-]?\d+)\s*\])"),
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression metaRe(QStringLiteral(R"(^\[[a-zA-Z]{2,}:[^\]]*\]$)"));

    qint64 globalOffsetMs = 0;
    QVector<LyricLine> lines;
    const QStringList rawLines = text.split(QRegularExpression(QStringLiteral(R"(\r?\n)")));

    for (const QString &raw : rawLines) {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty()) continue;

        if (auto om = offsetRe.match(trimmed); om.hasMatch()) {
            globalOffsetMs = om.captured(1).toLongLong();
            continue;
        }

        QVector<qint64> timestamps;
        auto it = tsRe.globalMatch(trimmed);
        int lastEnd = 0;
        while (it.hasNext()) {
            const auto m = it.next();
            const qint64 mins = m.captured(1).toLongLong();
            const qint64 secs = m.captured(2).toLongLong();
            qint64 fracMs = 0;
            const QString fracStr = m.captured(3);
            if (!fracStr.isEmpty()) {
                if (fracStr.size() == 1) fracMs = fracStr.toLongLong() * 100;
                else if (fracStr.size() == 2) fracMs = fracStr.toLongLong() * 10;
                else fracMs = fracStr.left(3).toLongLong();
            }
            const qint64 tMs = mins * 60000 + secs * 1000 + fracMs;
            timestamps.push_back(tMs);
            lastEnd = m.capturedEnd();
        }

        if (timestamps.isEmpty()) {
            if (metaRe.match(trimmed).hasMatch()) continue;
            continue;
        }

        const QString lyricText = trimmed.mid(lastEnd).trimmed();
        for (qint64 tMs : timestamps) {
            lines.push_back({std::max<qint64>(0, tMs + globalOffsetMs), lyricText});
        }
    }

    std::stable_sort(lines.begin(), lines.end(), [](const LyricLine &a, const LyricLine &b) {
        return a.timeMs < b.timeMs;
    });
    return lines;
}

TrackMediaDetails readMediaDetails(const QString &filePath) {
    TrackMediaDetails details;
    const QFileInfo fi(filePath);
    const QString ext = fi.suffix().toLower();
    const QByteArray encoded = QFile::encodeName(filePath);

    if (ext == QStringLiteral("mp3")) {
        TagLib::MPEG::File f(encoded.constData(), false);
        if (auto *id3 = f.ID3v2Tag(false)) {
            const TagLib::ID3v2::AttachedPictureFrame *chosenPic = nullptr;
            for (auto *frame : id3->frameList("APIC")) {
                if (auto *pic = dynamic_cast<const TagLib::ID3v2::AttachedPictureFrame *>(frame)) {
                    if (pic->picture().isEmpty()) continue;
                    if (pic->type() == TagLib::ID3v2::AttachedPictureFrame::FrontCover) {
                        chosenPic = pic;
                        break;
                    }
                    if (!chosenPic) chosenPic = pic;
                }
            }
            if (chosenPic) details.coverArt = imageFromByteVector(chosenPic->picture());

            for (auto *frame : id3->frameList("SYLT")) {
                if (auto *sylt = dynamic_cast<const TagLib::ID3v2::SynchronizedLyricsFrame *>(frame)) {
                    if (sylt->timestampFormat() != TagLib::ID3v2::SynchronizedLyricsFrame::AbsoluteMilliseconds)
                        continue;
                    QVector<LyricLine> parsed;
                    for (const auto &entry : sylt->synchedText()) {
                        parsed.push_back({static_cast<qint64>(entry.time), tlToQString(entry.text).trimmed()});
                    }
                    if (!parsed.isEmpty()) {
                        std::stable_sort(parsed.begin(), parsed.end(), [](const LyricLine &a, const LyricLine &b) {
                            return a.timeMs < b.timeMs;
                        });
                        details.isSynced = true;
                        details.syncedLines = std::move(parsed);
                        details.source = QStringLiteral("SYLT");
                        break;
                    }
                }
            }

            if (!details.hasLyrics()) {
                const auto &uslt = id3->frameList("USLT");
                if (!uslt.isEmpty()) {
                    if (auto *frame = dynamic_cast<const TagLib::ID3v2::UnsynchronizedLyricsFrame *>(uslt.front())) {
                        assignLyricsText(details, tlToQString(frame->text()), QStringLiteral("USLT"));
                    }
                }
            }
        }
    } else if (ext == QStringLiteral("flac")) {
        TagLib::FLAC::File f(encoded.constData(), false);
        details.coverArt = pickFlacPicture(f.pictureList());
        bool likelySynced = false;
        const QString val = xiphLyricsValue(f.xiphComment(false), &likelySynced);
        if (!val.isEmpty()) assignLyricsText(details, val, QStringLiteral("FLAC"));
    } else if (ext == QStringLiteral("ogg")) {
        TagLib::Ogg::Vorbis::File f(encoded.constData(), false);
        if (auto *xiph = f.tag()) {
            details.coverArt = pickFlacPicture(xiph->pictureList());
            bool likelySynced = false;
            const QString val = xiphLyricsValue(xiph, &likelySynced);
            if (!val.isEmpty()) assignLyricsText(details, val, QStringLiteral("Vorbis"));
        }
    } else if (ext == QStringLiteral("opus")) {
        TagLib::Ogg::Opus::File f(encoded.constData(), false);
        if (auto *xiph = f.tag()) {
            details.coverArt = pickFlacPicture(xiph->pictureList());
            bool likelySynced = false;
            const QString val = xiphLyricsValue(xiph, &likelySynced);
            if (!val.isEmpty()) assignLyricsText(details, val, QStringLiteral("Opus"));
        }
    } else if (ext == QStringLiteral("m4a") || ext == QStringLiteral("mp4") || ext == QStringLiteral("aac")) {
        TagLib::MP4::File f(encoded.constData(), false);
        if (auto *mp4Tag = f.tag()) {
            const char *kLyrAtom = "\xC2\xA9lyr";
            #if TAGLIB_MAJOR_VERSION >= 2
            if (mp4Tag->contains("covr")) {
                const auto covr = mp4Tag->item("covr").toCoverArtList();
                if (!covr.isEmpty()) details.coverArt = imageFromByteVector(covr.front().data());
            }
            if (mp4Tag->contains(kLyrAtom)) {
                const auto sl = mp4Tag->item(kLyrAtom).toStringList();
                if (!sl.isEmpty()) assignLyricsText(details, tlToQString(sl.front()), QStringLiteral("MP4"));
            }
            #else
            const auto &map = mp4Tag->itemListMap();
            if (map.contains("covr")) {
                const auto covr = map["covr"].toCoverArtList();
                if (!covr.isEmpty()) details.coverArt = imageFromByteVector(covr.front().data());
            }
            if (map.contains(kLyrAtom)) {
                const auto sl = map[kLyrAtom].toStringList();
                if (!sl.isEmpty()) assignLyricsText(details, tlToQString(sl.front()), QStringLiteral("MP4"));
            }
            #endif
        }
    }

    const QString lrcFile = sidecarPath(filePath, QStringLiteral(".lrc"));
    if (QFileInfo::exists(lrcFile)) {
        const QString raw = readTextFile(lrcFile);
        auto parsed = parseLrcContent(raw);
        if (!parsed.isEmpty()) {
            details.isSynced = true;
            details.syncedLines = std::move(parsed);
            details.plainLyrics.clear();
            details.source = QStringLiteral(".lrc");
        }
    }

    if (!details.hasLyrics()) {
        const QString txtFile = sidecarPath(filePath, QStringLiteral(".txt"));
        if (QFileInfo::exists(txtFile)) {
            assignLyricsText(details, readTextFile(txtFile), QStringLiteral(".txt"));
        }
    }

    if (details.coverArt.isNull()) {
        details.coverArt = findSidecarCover(filePath);
    }

    return details;
}

bool saveSidecarLyrics(const QString &audioPath, const QString &content, bool isSynced, QString *savedPathOut) {
    const QString target = sidecarPath(audioPath, isSynced ? QStringLiteral(".lrc") : QStringLiteral(".txt"));
    QFile f(target);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
    f.write(content.toUtf8());
    f.close();
    if (savedPathOut) *savedPathOut = target;
    return true;
}

} // namespace stereoz::metadata
