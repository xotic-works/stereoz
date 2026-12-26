#pragma once

#include "app_icon.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <functional>

namespace stereoz {

    class MusicDownloaderDialog : public QDialog {
    public:
        MusicDownloaderDialog(const QString &defaultOutDir,
                              std::function<void(const QString &savedDir)> onDownloadFinished = nullptr)
        : QDialog(nullptr, Qt::Window),
        defaultOutDir_(defaultOutDir),
        onDownloadFinished_(std::move(onDownloadFinished)) {
            setAttribute(Qt::WA_DeleteOnClose, true);
            setWindowTitle(QStringLiteral("Music Downloader — X.Otic : StereOZ"));
            setWindowIcon(makeAppIcon());
            setMinimumSize(680, 520);

            auto *root = new QVBoxLayout(this);
            root->setContentsMargins(14, 14, 14, 14);
            root->setSpacing(10);

            // Warning / Optional notice
            auto *warnLbl = new QLabel(
                QStringLiteral("<b>Note (Optional Feature):</b> Membutuhkan backend <code>yt-dlp</code> dan "
                "<code>ffmpeg</code> di <code>$PATH</code>. Kamu tidak wajib menginstall keduanya "
                "jika hanya ingin memutar musik lokal."),
                this);
            warnLbl->setWordWrap(true);
            warnLbl->setStyleSheet(QStringLiteral(
                "background:#28232d; border:1px solid #935cd8; border-radius:8px; padding:8px; color:#e9e1f5;"));
            root->addWidget(warnLbl);

            // Backend checker row
            auto *chkRow = new QHBoxLayout();
            checkBackendBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("dialog-ok-apply")),
                                               QStringLiteral("Check Backend (yt-dlp && ffmpeg)"), this);
            backendStatusLbl_ = new QLabel(QStringLiteral("Status: Not checked yet"), this);
            backendStatusLbl_->setWordWrap(true);
            chkRow->addWidget(checkBackendBtn_);
            chkRow->addWidget(backendStatusLbl_, 1);
            root->addLayout(chkRow);

            // URL row
            auto *urlRow = new QHBoxLayout();
            urlEdit_ = new QLineEdit(this);
            urlEdit_->setPlaceholderText(QStringLiteral("Paste link YouTube / SoundCloud / sumber musik lainnya..."));
            checkMusicBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-find")),
                                             QStringLiteral("Check Music"), this);
            urlRow->addWidget(new QLabel(QStringLiteral("URL:"), this));
            urlRow->addWidget(urlEdit_, 1);
            urlRow->addWidget(checkMusicBtn_);
            root->addLayout(urlRow);

            // Detected info label
            detectedLbl_ = new QLabel(QStringLiteral("Masukkan URL lalu klik <b>Check Music</b> untuk verifikasi."), this);
            detectedLbl_->setWordWrap(true);
            root->addWidget(detectedLbl_);

            // Options row (checkboxes)
            auto *optRow = new QHBoxLayout();
            fetchThumbCheck_ = new QCheckBox(QStringLiteral("Fetch Thumbnail (Embed Cover)"), this);
            fetchThumbCheck_->setChecked(true);
            fetchMetaCheck_ = new QCheckBox(QStringLiteral("Fetch Metadata"), this);
            fetchMetaCheck_->setChecked(true);
            optRow->addWidget(fetchThumbCheck_);
            optRow->addWidget(fetchMetaCheck_);
            optRow->addStretch();
            root->addLayout(optRow);

            // Format + Output folder row
            auto *fmtRow = new QHBoxLayout();
            fmtRow->addWidget(new QLabel(QStringLiteral("Save as Format:"), this));
            formatCombo_ = new QComboBox(this);
            formatCombo_->addItems({
                QStringLiteral("mp3"),
                                   QStringLiteral("flac"),
                                   QStringLiteral("ogg"),
                                   QStringLiteral("opus"),
                                   QStringLiteral("m4a"),
                                   QStringLiteral("wav")
            });
            fmtRow->addWidget(formatCombo_);

            fmtRow->addSpacing(12);
            fmtRow->addWidget(new QLabel(QStringLiteral("Output Folder:"), this));
            outDirEdit_ = new QLineEdit(
                !defaultOutDir_.isEmpty() && QDir(defaultOutDir_).exists()
                ? defaultOutDir_
                : QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
                                        this);
            auto *browseBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("folder-open")), QStringLiteral("Browse..."), this);
            fmtRow->addWidget(outDirEdit_, 1);
            fmtRow->addWidget(browseBtn);
            root->addLayout(fmtRow);

            // Console log
            root->addWidget(new QLabel(QStringLiteral("Console Log (yt-dlp / ffmpeg):"), this));
            logView_ = new QPlainTextEdit(this);
            logView_->setReadOnly(true);
            QFont mono(QStringLiteral("Monospace"));
            mono.setStyleHint(QFont::TypeWriter);
            mono.setPointSize(std::max(8, mono.pointSize() - 1));
            logView_->setFont(mono);
            logView_->setMinimumHeight(180);
            logView_->setStyleSheet(QStringLiteral("background:#151218; color:#e6dff0; border-radius:6px;"));
            root->addWidget(logView_, 1);

            // Bottom actions
            auto *botRow = new QHBoxLayout();
            downloadBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("download")),
                                           QStringLiteral("Download"), this);
            downloadBtn_->setEnabled(false);
            cancelBtn_ = new QPushButton(QIcon::fromTheme(QStringLiteral("process-stop")),
                                         QStringLiteral("Cancel Process"), this);
            cancelBtn_->setEnabled(false);
            auto *clearLogBtn = new QPushButton(QStringLiteral("Clear Log"), this);
            auto *closeBtn = new QPushButton(QStringLiteral("Close"), this);

            botRow->addWidget(downloadBtn_);
            botRow->addWidget(cancelBtn_);
            botRow->addWidget(clearLogBtn);
            botRow->addStretch();
            botRow->addWidget(closeBtn);
            root->addLayout(botRow);

            // Connections
            connect(checkBackendBtn_, &QPushButton::clicked, this, [this]() { checkBackends(); });
            connect(checkMusicBtn_, &QPushButton::clicked, this, [this]() { checkMusicUrl(); });
            connect(browseBtn, &QPushButton::clicked, this, [this]() {
                const QString picked = QFileDialog::getExistingDirectory(
                    this, QStringLiteral("Select Output Music Folder"), outDirEdit_->text());
                if (!picked.isEmpty()) outDirEdit_->setText(picked);
            });
                connect(urlEdit_, &QLineEdit::textChanged, this, [this]() {
                    musicVerified_ = false;
                    downloadBtn_->setEnabled(false);
                });
                connect(downloadBtn_, &QPushButton::clicked, this, [this]() { startDownload(); });
                connect(cancelBtn_, &QPushButton::clicked, this, [this]() {
                    if (activeProc_) {
                        appendLog(QStringLiteral("\n[StereOZ] Cancelling process...\n"));
                        activeProc_->kill();
                    }
                });
                connect(clearLogBtn, &QPushButton::clicked, logView_, &QPlainTextEdit::clear);
                connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);

                // Auto-check backend on open
                checkBackends();
                adjustSize();
        }

        ~MusicDownloaderDialog() override {
            if (activeProc_) {
                activeProc_->kill();
                activeProc_->waitForFinished(1000);
            }
        }

    private:
        void appendLog(const QString &text) {
            logView_->moveCursor(QTextCursor::End);
            logView_->insertPlainText(text);
            logView_->moveCursor(QTextCursor::End);
        }

        void checkBackends() {
            const QString ytdlp = QStandardPaths::findExecutable(QStringLiteral("yt-dlp"));
            const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));

            ytdlpReady_ = !ytdlp.isEmpty();
            ffmpegReady_ = !ffmpeg.isEmpty();

            QStringList parts;
            parts << (ytdlpReady_
            ? QStringLiteral("<span style='color:#6ee7b7;'>yt-dlp: READY</span>")
            : QStringLiteral("<span style='color:#f87171;'>yt-dlp: MISSING</span>"));
            parts << (ffmpegReady_
            ? QStringLiteral("<span style='color:#6ee7b7;'>ffmpeg: READY</span>")
            : QStringLiteral("<span style='color:#f87171;'>ffmpeg: MISSING</span>"));
            backendStatusLbl_->setText(parts.join(QStringLiteral("  |  ")));

            appendLog(QStringLiteral("[Backend Check]\n  yt-dlp : %1\n  ffmpeg : %2\n\n")
            .arg(ytdlpReady_ ? ytdlp : QStringLiteral("NOT FOUND in $PATH"),
                 ffmpegReady_ ? ffmpeg : QStringLiteral("NOT FOUND in $PATH")));

            if (!ytdlpReady_ || !ffmpegReady_) {
                downloadBtn_->setEnabled(false);
            } else if (musicVerified_) {
                downloadBtn_->setEnabled(true);
            }
        }

        void setBusy(bool busy) {
            checkMusicBtn_->setEnabled(!busy);
            checkBackendBtn_->setEnabled(!busy);
            downloadBtn_->setEnabled(!busy && musicVerified_ && ytdlpReady_ && ffmpegReady_);
            cancelBtn_->setEnabled(busy);
        }

        void checkMusicUrl() {
            const QString url = urlEdit_->text().trimmed();
            if (url.isEmpty()) {
                detectedLbl_->setText(QStringLiteral("<span style='color:#f87171;'>URL masih kosong.</span>"));
                return;
            }
            if (!ytdlpReady_) {
                QMessageBox::warning(this, QStringLiteral("Music Downloader"),
                                     QStringLiteral("yt-dlp tidak ditemukan di $PATH.\nInstall dulu jika ingin menggunakan fitur ini."));
                return;
            }

            if (activeProc_) return;
            musicVerified_ = false;
            downloadBtn_->setEnabled(false);
            detectedLbl_->setText(QStringLiteral("Memeriksa sumber musik..."));
            appendLog(QStringLiteral("[Check Music] %1\n").arg(url));

            auto *proc = new QProcess(this);
            activeProc_ = proc;
            setBusy(true);

            const auto stdoutBuf = std::make_shared<QByteArray>();
            connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc, stdoutBuf]() {
                const QByteArray data = proc->readAllStandardOutput();
                stdoutBuf->append(data);
            });
            connect(proc, &QProcess::readyReadStandardError, this, [this, proc]() {
                appendLog(QString::fromUtf8(proc->readAllStandardError()));
            });
            connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                    this, [this, proc, stdoutBuf](int code, QProcess::ExitStatus status) {
                        activeProc_ = nullptr;
                        const QString out = QString::fromUtf8(*stdoutBuf).trimmed();
                        if (status == QProcess::NormalExit && code == 0 && !out.isEmpty()) {
                            musicVerified_ = true;
                            const QString preview = out.left(260).toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
                            detectedLbl_->setText(QStringLiteral("<span style='color:#6ee7b7;'><b>Terdeteksi:</b></span><br/>%1").arg(preview));
                            appendLog(QStringLiteral("[OK] Detected:\n%1\n\n").arg(out));
                        } else {
                            musicVerified_ = false;
                            detectedLbl_->setText(QStringLiteral("<span style='color:#f87171;'><b>Gagal:</b> Tidak ada musik terdeteksi atau link tidak valid.</span>"));
                            appendLog(QStringLiteral("[FAILED] Check Music exit code=%1\n\n").arg(code));
                        }
                        setBusy(false);
                        proc->deleteLater();
                    });

            proc->start(QStringLiteral("yt-dlp"), {
                QStringLiteral("--no-playlist"),
                        QStringLiteral("--skip-download"),
                        QStringLiteral("--print"),
                        QStringLiteral("%(title)s — %(uploader)s (%(duration_string)s)"),
                        url
            });
        }

        void startDownload() {
            if (!musicVerified_) return;
            if (!ytdlpReady_ || !ffmpegReady_) {
                QMessageBox::warning(this, QStringLiteral("Music Downloader"),
                                     QStringLiteral("Backend yt-dlp dan ffmpeg harus tersedia di $PATH."));
                return;
            }
            const QString url = urlEdit_->text().trimmed();
            const QString outDir = outDirEdit_->text().trimmed();
            if (outDir.isEmpty() || !QDir().mkpath(outDir)) {
                QMessageBox::warning(this, QStringLiteral("Music Downloader"),
                                     QStringLiteral("Output folder tidak valid atau tidak bisa dibuat."));
                return;
            }

            const QString fmt = formatCombo_->currentText();
            QStringList args;
            args << QStringLiteral("--no-playlist")
            << QStringLiteral("--newline")
            << QStringLiteral("-x")
            << QStringLiteral("--audio-format") << fmt
            << QStringLiteral("--audio-quality") << QStringLiteral("0");

            if (fetchThumbCheck_->isChecked()) {
                args << QStringLiteral("--embed-thumbnail");
            }
            if (fetchMetaCheck_->isChecked()) {
                args << QStringLiteral("--embed-metadata");
            }

            args << QStringLiteral("-o") << QDir(outDir).filePath(QStringLiteral("%(title)s.%(ext)s"));
            args << url;

            appendLog(QStringLiteral("[Download] yt-dlp %1\n").arg(args.join(QLatin1Char(' '))));

            auto *proc = new QProcess(this);
            activeProc_ = proc;
            setBusy(true);

            connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
                appendLog(QString::fromUtf8(proc->readAllStandardOutput()));
            });
            connect(proc, &QProcess::readyReadStandardError, this, [this, proc]() {
                appendLog(QString::fromUtf8(proc->readAllStandardError()));
            });
            connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                    this, [this, proc, outDir](int code, QProcess::ExitStatus status) {
                        activeProc_ = nullptr;
                        if (status == QProcess::NormalExit && code == 0) {
                            appendLog(QStringLiteral("\n[DONE] Download selesai di: %1\n\n").arg(outDir));
                            QMessageBox::information(this, QStringLiteral("Music Downloader"),
                                                     QStringLiteral("Download selesai!\nDisimpan di:\n%1").arg(outDir));
                            if (onDownloadFinished_) onDownloadFinished_(outDir);
                        } else {
                            appendLog(QStringLiteral("\n[ERROR] Download gagal (exit code=%1)\n\n").arg(code));
                        }
                        setBusy(false);
                        proc->deleteLater();
                    });

            proc->start(QStringLiteral("yt-dlp"), args);
        }

        QString defaultOutDir_;
        std::function<void(const QString &)> onDownloadFinished_;
        bool ytdlpReady_ = false;
        bool ffmpegReady_ = false;
        bool musicVerified_ = false;
        QProcess *activeProc_ = nullptr;

        QPushButton *checkBackendBtn_ = nullptr;
        QLabel *backendStatusLbl_ = nullptr;
        QLineEdit *urlEdit_ = nullptr;
        QPushButton *checkMusicBtn_ = nullptr;
        QLabel *detectedLbl_ = nullptr;
        QCheckBox *fetchThumbCheck_ = nullptr;
        QCheckBox *fetchMetaCheck_ = nullptr;
        QComboBox *formatCombo_ = nullptr;
        QLineEdit *outDirEdit_ = nullptr;
        QPlainTextEdit *logView_ = nullptr;
        QPushButton *downloadBtn_ = nullptr;
        QPushButton *cancelBtn_ = nullptr;
    };

} // namespace stereoz
