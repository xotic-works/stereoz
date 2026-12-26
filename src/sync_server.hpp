#pragma once

#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonObject>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <functional>

namespace stereoz {

    class SyncServer : public QObject {
    public:
        struct StateSnapshot {
            QString title;
            QString artist;
            QString album;
            QString filePath;
            bool playing = false;
        };

        explicit SyncServer(QObject *parent = nullptr) : QObject(parent) {
            server_ = new QTcpServer(this);
            connect(server_, &QTcpServer::newConnection, this, [this]() {
                while (auto *sock = server_->nextPendingConnection()) {
                    connect(sock, &QTcpSocket::readyRead, this, [this, sock]() { handleClient(sock); });
                    connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
                }
            });
        }

        void setCallbacks(std::function<StateSnapshot()> getState,
                          std::function<void(const QString &)> onCommand) {
            getState_ = std::move(getState);
            onCommand_ = std::move(onCommand);
                          }

                          bool start(quint16 port = 8765) {
                              if (server_->isListening()) return true;
                              return server_->listen(QHostAddress::AnyIPv4, port);
                          }

                          void stop() {
                              if (server_->isListening()) server_->close();
                          }

                          bool isRunning() const { return server_->isListening(); }
                          quint16 port() const { return server_->serverPort(); }

                          QString localUrl() const {
                              for (const QHostAddress &addr : QNetworkInterface::allAddresses()) {
                                  if (addr.protocol() == QAbstractSocket::IPv4Protocol && !addr.isLoopback()) {
                                      return QStringLiteral("http://%1:%2").arg(addr.toString()).arg(port());
                                  }
                              }
                              return QStringLiteral("http://127.0.0.1:%1").arg(port());
                          }

    private:
        static QByteArray httpResponse(const QByteArray &status,
                                       const QByteArray &contentType,
                                       const QByteArray &body) {
            return "HTTP/1.1 " + status + "\r\n"
            "Content-Type: " + contentType + "\r\n"
            "Content-Length: " + QByteArray::number(body.size()) + "\r\n"
            "Connection: close\r\n"
            "Access-Control-Allow-Origin: *\r\n\r\n" + body;
                                       }

                                       void handleClient(QTcpSocket *sock) {
                                           const QByteArray req = sock->readAll();
                                           const int firstLineEnd = req.indexOf("\r\n");
                                           if (firstLineEnd < 0) { sock->disconnectFromHost(); return; }

                                           const QList<QByteArray> parts = req.left(firstLineEnd).split(' ');
                                           if (parts.size() < 2) { sock->disconnectFromHost(); return; }
                                           const QString path = QString::fromUtf8(parts[1]);

                                           if (path == QStringLiteral("/api/state")) {
                                               const StateSnapshot st = getState_ ? getState_() : StateSnapshot{};
                                               QJsonObject obj;
                                               obj.insert(QStringLiteral("title"), st.title);
                                               obj.insert(QStringLiteral("artist"), st.artist);
                                               obj.insert(QStringLiteral("album"), st.album);
                                               obj.insert(QStringLiteral("playing"), st.playing);
                                               sock->write(httpResponse("200 OK", "application/json",
                                                                        QJsonDocument(obj).toJson(QJsonDocument::Compact)));
                                               sock->disconnectFromHost();
                                               return;
                                           }

                                           if (path.startsWith(QStringLiteral("/api/cmd/"))) {
                                               const QString cmd = path.mid(QStringLiteral("/api/cmd/").size());
                                               if (onCommand_) onCommand_(cmd);
                                               sock->write(httpResponse("200 OK", "application/json", "{\"ok\":true}"));
                                               sock->disconnectFromHost();
                                               return;
                                           }

                                           if (path == QStringLiteral("/stream")) {
                                               const StateSnapshot st = getState_ ? getState_() : StateSnapshot{};
                                               QFile f(st.filePath);
                                               if (st.filePath.isEmpty() || !f.open(QIODevice::ReadOnly)) {
                                                   sock->write(httpResponse("404 Not Found", "text/plain", "No active track"));
                                                   sock->disconnectFromHost();
                                                   return;
                                               }
                                               const QString ext = QFileInfo(st.filePath).suffix().toLower();
                                               const QByteArray mime = (ext == QStringLiteral("flac")) ? "audio/flac"
                                               : (ext == QStringLiteral("ogg"))  ? "audio/ogg"
                                               : (ext == QStringLiteral("m4a"))  ? "audio/mp4"
                                               : (ext == QStringLiteral("wav"))  ? "audio/wav"
                                               : "audio/mpeg";
                                               const QByteArray data = f.readAll();
                                               sock->write(httpResponse("200 OK", mime, data));
                                               sock->disconnectFromHost();
                                               return;
                                           }

                                           // Minimal mobile-friendly dark-purple web remote
                                           const QByteArray html =
                                           "<!doctype html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                                           "<title>StereOZ Sync</title>"
                                           "<style>"
                                           "body{font-family:system-ui,sans-serif;background:#1a171d;color:#f4f0fa;margin:0;padding:24px;text-align:center}"
                                           ".card{max-width:380px;margin:auto;background:#28232d;border-radius:16px;padding:22px;box-shadow:0 8px 24px #0006}"
                                           "h2{margin:0 0 6px;font-size:20px}p{margin:0 0 18px;color:#a899bc}"
                                           "button{background:#935cd8;color:#fff;border:0;border-radius:10px;padding:12px 16px;margin:4px;font-size:15px;font-weight:600}"
                                           "audio{width:100%;margin-top:16px}"
                                           "</style></head><body><div class='card'>"
                                           "<h2 id='t'>StereOZ Sync</h2><p id='a'>Connecting...</p>"
                                           "<div><button onclick=\"cmd('prev')\">Prev</button>"
                                           "<button onclick=\"cmd('toggle')\" id='pb'>Play / Pause</button>"
                                           "<button onclick=\"cmd('next')\">Next</button></div>"
                                           "<audio controls src='/stream'></audio>"
                                           "</div><script>"
                                           "async function refresh(){try{let r=await fetch('/api/state');let d=await r.json();"
                                           "document.getElementById('t').textContent=d.title||'No Track';"
                                           "document.getElementById('a').textContent=d.artist||'—';"
                                           "document.getElementById('pb').textContent=d.playing?'Pause':'Play';}catch(e){}}"
                                           "async function cmd(c){await fetch('/api/cmd/'+c);setTimeout(refresh,150);}"
                                           "refresh();setInterval(refresh,2000);"
                                           "</script></body></html>";

                                           sock->write(httpResponse("200 OK", "text/html; charset=utf-8", html));
                                           sock->disconnectFromHost();
                                       }

                                       QTcpServer *server_ = nullptr;
                                       std::function<StateSnapshot()> getState_;
                                       std::function<void(const QString &)> onCommand_;
    };

} // namespace stereoz
