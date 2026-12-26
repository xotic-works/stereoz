#pragma once

#include "app_icon.hpp"
#include "metadata.hpp"
#include "types.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>

#include <taglib/taglib.h>
#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/mpegfile.h>
#include <taglib/id3v2tag.h>
#include <taglib/attachedpictureframe.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>
#include <taglib/mp4file.h>
#include <taglib/mp4tag.h>
#include <taglib/mp4coverart.h>
#include <taglib/mp4item.h>

namespace stereoz {

    class TagEditorDialog : public QDialog {
    public:
        explicit TagEditorDialog(const TrackInfo &track, QWidget *parent = nullptr)
        : QDialog(parent, Qt::Window), track_(track), filePath_(track.filePath), resultFilePath_(track.filePath) {
            setWindowTitle(QStringLiteral("Music Tags Editor — %1").arg(track.displayTitle()));
            setWindowIcon(makeAppIcon());
            setMinimumSize(600, 520);

            const TrackMediaDetails details = metadata::readMediaDetails(filePath_);
            const auto extMeta = metadata::readExtendedMeta(filePath_);
            currentCover_ = details.coverArt;

            auto *root = new QVBoxLayout(this);
            root->setContentsMargins(14, 14, 14, 14);
            root->setSpacing(12);

            auto *topRow = new QHBoxLayout();
            topRow->setSpacing(14);

            // Cover art column
            auto *coverCol = new QVBoxLayout();
            coverCol->setSpacing(6);
            coverLabel_ = new QLabel(this);
            coverLabel_->setFixedSize(160, 160);
            coverLabel_->setAlignment(Qt::AlignCenter);
            coverLabel_->setFrameShape(QFrame::StyledPanel);
            updateCoverPreview();
            coverCol->addWidget(coverLabel_, 0, Qt::AlignHCenter);

            auto *changeCoverBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("image-x-generic")),
                                                   QStringLiteral("Change Cover..."), this);
            exportCoverBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save")),
                                              QStringLiteral("Export Cover..."), this);
            exportCoverBtn_->setEnabled(!currentCover_.isNull());
            removeCoverBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete")),
                                              QStringLiteral("Remove Cover"), this);
            removeCoverBtn_->setEnabled(!currentCover_.isNull());

            coverCol->addWidget(changeCoverBtn);
            coverCol->addWidget(exportCoverBtn_);
            coverCol->addWidget(removeCoverBtn_);
            coverCol->addStretch();
            topRow->addLayout(coverCol);

            // Metadata form column
            auto *form = new QFormLayout();
            form->setSpacing(8);

            titleEdit_ = new QLineEdit(track_.title, this);
            artistEdit_ = new QLineEdit(track_.artist, this);
            albumEdit_ = new QLineEdit(track_.album, this);
            genreEdit_ = new QLineEdit(extMeta.genre, this);

            trackNumSpin_ = new QSpinBox(this);
            trackNumSpin_->setRange(0, 999);
            trackNumSpin_->setValue(std::max(0, track_.trackNumber));

            yearSpin_ = new QSpinBox(this);
            yearSpin_->setRange(0, 9999);
            yearSpin_->setValue(std::max(0, extMeta.year));

            commentEdit_ = new QPlainTextEdit(extMeta.comment, this);
            commentEdit_->setMaximumHeight(90);

            const QFileInfo fi(filePath_);
            fileNameEdit_ = new QLineEdit(fi.completeBaseName(), this);
            auto *fileExtLbl = new QLabel(QStringLiteral(".%1").arg(fi.suffix()), this);
            auto *fnRow = new QHBoxLayout();
            fnRow->addWidget(fileNameEdit_, 1);
            fnRow->addWidget(fileExtLbl);

            form->addRow(QStringLiteral("Title:"), titleEdit_);
            form->addRow(QStringLiteral("Artist:"), artistEdit_);
            form->addRow(QStringLiteral("Album:"), albumEdit_);
            form->addRow(QStringLiteral("Genre:"), genreEdit_);
            form->addRow(QStringLiteral("Track #:"), trackNumSpin_);
            form->addRow(QStringLiteral("Year:"), yearSpin_);
            form->addRow(QStringLiteral("Comment:"), commentEdit_);
            form->addRow(QStringLiteral("File Name (Disk):"), fnRow);
            topRow->addLayout(form, 1);

            root->addLayout(topRow, 1);

            auto *fileLbl = new QLabel(
                QStringLiteral("<span style='opacity:0.7;'>Folder: %1</span>")
                .arg(fi.absolutePath().toHtmlEscaped()),
                                       this);
            fileLbl->setWordWrap(true);
            root->addWidget(fileLbl);

            auto *bb = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
            bb->button(QDialogButtonBox::Save)->setText(QStringLiteral("Save Changes"));
            root->addWidget(bb);

            connect(changeCoverBtn, &QPushButton::clicked, this, [this]() { chooseNewCover(); });
            connect(exportCoverBtn_, &QPushButton::clicked, this, [this]() { exportCoverArt(); });
            connect(removeCoverBtn_, &QPushButton::clicked, this, [this]() {
                currentCover_ = QImage();
                newCoverBytes_.clear();
                newCoverMime_.clear();
                coverRemoved_ = true;
                coverChanged_ = true;
                updateCoverPreview();
            });

            connect(bb, &QDialogButtonBox::accepted, this, [this]() {
                if (saveTags()) accept();
            });
                connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);

                adjustSize();
        }

        QString resultFilePath() const { return resultFilePath_; }
        bool fileWasRenamed() const { return resultFilePath_ != filePath_; }

    private:
        void updateCoverPreview() {
            if (!currentCover_.isNull()) {
                coverLabel_->setPixmap(QPixmap::fromImage(
                    currentCover_.scaled(156, 156, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
                coverLabel_->setText(QString());
            } else {
                coverLabel_->setPixmap(QPixmap());
                coverLabel_->setText(QStringLiteral("No Cover Art"));
            }
            if (exportCoverBtn_) exportCoverBtn_->setEnabled(!currentCover_.isNull());
            if (removeCoverBtn_) removeCoverBtn_->setEnabled(!currentCover_.isNull());
        }

        void chooseNewCover() {
            const QString imgPath = QFileDialog::getOpenFileName(
                this, QStringLiteral("Select Cover Image"),
                                                                 QStandardPaths::writableLocation(QStandardPaths::PicturesLocation),
                                                                 QStringLiteral("Images (*.jpg *.jpeg *.png *.webp)"));
            if (imgPath.isEmpty()) return;

            QImage loaded(imgPath);
            if (loaded.isNull()) {
                QMessageBox::warning(this, QStringLiteral("Cover Art"),
                                     QStringLiteral("Could not read the selected image file."));
                return;
            }

            QFile f(imgPath);
            if (!f.open(QIODevice::ReadOnly)) return;
            newCoverBytes_ = f.readAll();

            const QString ext = QFileInfo(imgPath).suffix().toLower();
            if (ext == QStringLiteral("png")) newCoverMime_ = "image/png";
            else if (ext == QStringLiteral("webp")) newCoverMime_ = "image/webp";
            else newCoverMime_ = "image/jpeg";

            currentCover_ = loaded;
            coverChanged_ = true;
            coverRemoved_ = false;
            updateCoverPreview();
        }

        void exportCoverArt() {
            if (currentCover_.isNull()) {
                QMessageBox::information(this, QStringLiteral("Export Cover Art"),
                                         QStringLiteral("This track has no embedded cover art to export."));
                return;
            }

            QString baseName = QStringLiteral("%1 - %2").arg(track_.displayArtist(), track_.displayTitle());
            baseName.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
            const QString defaultDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
            const QString suggested = QDir(defaultDir.isEmpty() ? QFileInfo(filePath_).absolutePath() : defaultDir)
            .filePath(baseName + QStringLiteral(".png"));

            QString savePath = QFileDialog::getSaveFileName(
                this, QStringLiteral("Export Album Art"), suggested,
                                                            QStringLiteral("PNG Image (*.png);;JPEG Image (*.jpg *.jpeg);;WebP Image (*.webp)"));
            if (savePath.isEmpty()) return;

            const QString ext = QFileInfo(savePath).suffix().toLower();
            const char *fmt = (ext == QStringLiteral("jpg") || ext == QStringLiteral("jpeg")) ? "JPG"
            : (ext == QStringLiteral("webp")) ? "WEBP"
            : "PNG";

            if (QFileInfo(savePath).suffix().isEmpty()) {
                savePath += QStringLiteral(".png");
                fmt = "PNG";
            }

            if (currentCover_.save(savePath, fmt, 95)) {
                QMessageBox::information(this, QStringLiteral("Export Cover Art"),
                                         QStringLiteral("Album art exported to:\n%1").arg(savePath));
            } else {
                QMessageBox::warning(this, QStringLiteral("Export Cover Art"),
                                     QStringLiteral("Failed to save album art image."));
            }
        }

        bool saveTags() {
            const QByteArray encoded = QFile::encodeName(filePath_);
            TagLib::FileRef ref(encoded.constData(), false);
            if (ref.isNull() || !ref.tag()) {
                QMessageBox::warning(this, QStringLiteral("Music Tags Editor"),
                                     QStringLiteral("Could not open audio file for writing tags."));
                return false;
            }

            auto *tag = ref.tag();
            tag->setTitle(TagLib::String(titleEdit_->text().toUtf8().constData(), TagLib::String::UTF8));
            tag->setArtist(TagLib::String(artistEdit_->text().toUtf8().constData(), TagLib::String::UTF8));
            tag->setAlbum(TagLib::String(albumEdit_->text().toUtf8().constData(), TagLib::String::UTF8));
            tag->setGenre(TagLib::String(genreEdit_->text().toUtf8().constData(), TagLib::String::UTF8));
            tag->setTrack(static_cast<unsigned int>(trackNumSpin_->value()));
            tag->setYear(static_cast<unsigned int>(yearSpin_->value()));
            tag->setComment(TagLib::String(commentEdit_->toPlainText().toUtf8().constData(), TagLib::String::UTF8));

            if (!ref.save()) {
                QMessageBox::warning(this, QStringLiteral("Music Tags Editor"),
                                     QStringLiteral("Failed to save text metadata."));
                return false;
            }

            if (coverChanged_) {
                saveCoverArt(encoded);
            }

            // Handle Rename File on Disk
            const QFileInfo fi(filePath_);
            const QString newBase = fileNameEdit_->text().trimmed();
            if (!newBase.isEmpty() && newBase != fi.completeBaseName()) {
                if (newBase.contains(QLatin1Char('/')) || newBase.contains(QLatin1Char('\\'))) {
                    QMessageBox::warning(this, QStringLiteral("Rename File"),
                                         QStringLiteral("Nama file tidak boleh mengandung karakter / atau \\."));
                    return false;
                }
                const QString newPath = QDir(fi.absolutePath()).filePath(newBase + QLatin1Char('.') + fi.suffix());
                if (QFileInfo::exists(newPath)) {
                    QMessageBox::warning(this, QStringLiteral("Rename File"),
                                         QStringLiteral("File dengan nama tersebut sudah ada:\n%1").arg(newPath));
                    return false;
                }
                if (!QFile::rename(filePath_, newPath)) {
                    QMessageBox::warning(this, QStringLiteral("Rename File"),
                                         QStringLiteral("Gagal mengganti nama file di disk."));
                    return false;
                }
                resultFilePath_ = newPath;
            }

            return true;
        }

        void saveCoverArt(const QByteArray &encoded) {
            const QString ext = QFileInfo(filePath_).suffix().toLower();

            if (ext == QStringLiteral("mp3")) {
                TagLib::MPEG::File f(encoded.constData(), false);
                auto *id3 = f.ID3v2Tag(true);
                if (!id3) return;
                auto oldPics = id3->frameList("APIC");
                for (auto *fr : oldPics) id3->removeFrame(fr, true);
                if (!coverRemoved_ && !newCoverBytes_.isEmpty()) {
                    auto *apic = new TagLib::ID3v2::AttachedPictureFrame();
                    apic->setMimeType(TagLib::String(newCoverMime_.constData(), TagLib::String::UTF8));
                    apic->setType(TagLib::ID3v2::AttachedPictureFrame::FrontCover);
                    apic->setPicture(TagLib::ByteVector(newCoverBytes_.constData(),
                                                        static_cast<unsigned int>(newCoverBytes_.size())));
                    id3->addFrame(apic);
                }
                f.save();
                return;
            }

            if (ext == QStringLiteral("flac")) {
                TagLib::FLAC::File f(encoded.constData(), false);
                f.removePictures();
                if (!coverRemoved_ && !newCoverBytes_.isEmpty()) {
                    auto *pic = new TagLib::FLAC::Picture();
                    pic->setType(TagLib::FLAC::Picture::FrontCover);
                    pic->setMimeType(TagLib::String(newCoverMime_.constData(), TagLib::String::UTF8));
                    pic->setData(TagLib::ByteVector(newCoverBytes_.constData(),
                                                    static_cast<unsigned int>(newCoverBytes_.size())));
                    f.addPicture(pic);
                }
                f.save();
                return;
            }

            if (ext == QStringLiteral("m4a") || ext == QStringLiteral("mp4")) {
                TagLib::MP4::File f(encoded.constData(), false);
                auto *mp4Tag = f.tag();
                if (!mp4Tag) return;
                if (coverRemoved_) {
                    mp4Tag->removeItem("covr");
                } else if (!newCoverBytes_.isEmpty()) {
                    TagLib::MP4::CoverArt::Format fmt =
                    (newCoverMime_ == "image/png") ? TagLib::MP4::CoverArt::PNG
                    : TagLib::MP4::CoverArt::JPEG;
                    TagLib::MP4::CoverArtList list;
                    list.append(TagLib::MP4::CoverArt(
                        fmt, TagLib::ByteVector(newCoverBytes_.constData(),
                                                static_cast<unsigned int>(newCoverBytes_.size()))));
                    mp4Tag->setItem("covr", TagLib::MP4::Item(list));
                }
                f.save();
            }
        }

        TrackInfo track_;
        QString filePath_;
        QString resultFilePath_;
        QImage currentCover_;
        QByteArray newCoverBytes_;
        QByteArray newCoverMime_;
        bool coverChanged_ = false;
        bool coverRemoved_ = false;

        QLabel *coverLabel_ = nullptr;
        QPushButton *exportCoverBtn_ = nullptr;
        QPushButton *removeCoverBtn_ = nullptr;
        QLineEdit *titleEdit_ = nullptr;
        QLineEdit *artistEdit_ = nullptr;
        QLineEdit *albumEdit_ = nullptr;
        QLineEdit *genreEdit_ = nullptr;
        QSpinBox *trackNumSpin_ = nullptr;
        QSpinBox *yearSpin_ = nullptr;
        QPlainTextEdit *commentEdit_ = nullptr;
        QLineEdit *fileNameEdit_ = nullptr;
    };

} // namespace stereoz
