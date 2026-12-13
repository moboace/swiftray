#include <mcp/mcp-bridge.h>

#include <QCoreApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRandomGenerator>
#include <QSettings>
#include <QUuid>
#include <canvas/canvas.h>
#include <config.h>
#include <document.h>

namespace {

constexpr const char *kSettingsEnabled = "mcp/enabled";
constexpr const char *kSettingsPort = "mcp/port";
constexpr const char *kSettingsToken = "mcp/token";

QByteArray httpStatusLine(int code, const QByteArray &text) {
  return QByteArray("HTTP/1.1 ") + QByteArray::number(code) + " " + text + "\r\n";
}

}  // namespace

McpBridge::McpBridge(Canvas *canvas, QObject *parent)
    : QObject(parent),
      canvas_(canvas),
      server_(new QTcpServer(this)) {
  connect(server_, &QTcpServer::newConnection, this, &McpBridge::onNewConnection);
}

McpBridge::~McpBridge() {
  stop();
}

void McpBridge::setCanvas(Canvas *canvas) {
  canvas_ = canvas;
  registry_.clear();
}

void McpBridge::setGcodeSyncCallback(GcodeSyncCallback callback) {
  on_gcode_synced_ = std::move(callback);
}

QString McpBridge::ensureTokenConfigured() {
  QSettings settings("flux", "swiftray");
  QString token = settings.value(kSettingsToken).toString().trimmed();
  if (token.isEmpty()) {
    token = QUuid::createUuid().toString(QUuid::Id128) +
            QUuid::createUuid().toString(QUuid::Id128).left(16);
    settings.setValue(kSettingsToken, token);
  }
  return token;
}

bool McpBridge::start(quint16 port, const QString &bearer_token, QString *error_out) {
  stop();
  if (bearer_token.trimmed().isEmpty()) {
    if (error_out) {
      *error_out = QStringLiteral("Bearer token must not be empty");
    }
    return false;
  }
  port_ = port;
  bearer_token_ = bearer_token.trimmed().toUtf8();
  if (!server_->listen(QHostAddress::LocalHost, port_)) {
    if (error_out) {
      *error_out = server_->errorString();
    }
    qWarning() << "[McpBridge] Failed to listen on 127.0.0.1:" << port_ << server_->errorString();
    return false;
  }
  port_ = server_->serverPort();
  qInfo() << "[McpBridge] Listening on 127.0.0.1:" << port_;
  Q_EMIT statusChanged(true, port_);
  return true;
}

void McpBridge::stop() {
  for (auto it = client_buffers_.begin(); it != client_buffers_.end(); ++it) {
    if (it.key()) {
      it.key()->disconnect();
      it.key()->close();
      it.key()->deleteLater();
    }
  }
  client_buffers_.clear();
  if (server_->isListening()) {
    server_->close();
    qInfo() << "[McpBridge] Stopped";
    Q_EMIT statusChanged(false, port_);
  }
}

bool McpBridge::isListening() const {
  return server_->isListening();
}

quint16 McpBridge::port() const {
  return port_;
}

void McpBridge::applySettingsFromEnvOrQSettings() {
  const QByteArray env_enable = qgetenv("SWIFTRAY_MCP_ENABLE");
  if (!env_enable.isEmpty()) {
    const bool enable = (env_enable == "1" || env_enable.toLower() == "true");
    if (!enable) {
      stop();
      return;
    }
    bool ok = false;
    quint16 env_port = static_cast<quint16>(qEnvironmentVariableIntValue("SWIFTRAY_MCP_PORT", &ok));
    if (!ok || env_port < 1024) {
      env_port = kDefaultPort;
    }
    QString env_token = qEnvironmentVariable("SWIFTRAY_MCP_TOKEN");
    if (env_token.isEmpty()) {
      env_token = ensureTokenConfigured();
    }
    QString err;
    start(env_port, env_token, &err);
    return;
  }

  QSettings settings("flux", "swiftray");
  const bool enabled = settings.value(kSettingsEnabled, false).toBool();
  if (!enabled) {
    stop();
    return;
  }
  quint16 cfg_port = static_cast<quint16>(settings.value(kSettingsPort, kDefaultPort).toUInt());
  if (cfg_port < 1024) {
    cfg_port = kDefaultPort;
  }
  const QString token = ensureTokenConfigured();
  QString err;
  start(cfg_port, token, &err);
}

void McpBridge::onNewConnection() {
  while (server_->hasPendingConnections()) {
    QTcpSocket *socket = server_->nextPendingConnection();
    client_buffers_.insert(socket, ClientBuffer{});
    connect(socket, &QTcpSocket::readyRead, this, &McpBridge::onSocketReadyRead);
    connect(socket, &QTcpSocket::disconnected, this, &McpBridge::onSocketDisconnected);
  }
}

void McpBridge::onSocketDisconnected() {
  QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
  if (!socket) {
    return;
  }
  client_buffers_.remove(socket);
  socket->deleteLater();
}

void McpBridge::onSocketReadyRead() {
  QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
  if (!socket || !client_buffers_.contains(socket)) {
    return;
  }
  ClientBuffer &buf = client_buffers_[socket];
  buf.raw.append(socket->readAll());
  if (buf.raw.size() > kMaxBodyBytes + 65536) {
    sendHttpJson(socket, 413, "Payload Too Large", QJsonObject{{"error", "Request too large"}});
    buf.raw.clear();
    return;
  }
  processHttpBuffer(socket);
}

void McpBridge::processHttpBuffer(QTcpSocket *socket) {
  ClientBuffer &buf = client_buffers_[socket];
  while (true) {
    int header_end = buf.raw.indexOf("\r\n\r\n");
    int sep_len = 4;
    if (header_end < 0) {
      header_end = buf.raw.indexOf("\n\n");
      sep_len = 2;
    }
    if (header_end < 0) {
      return;
    }

    const QByteArray header_bytes = buf.raw.left(header_end);
    const QList<QByteArray> lines = header_bytes.split('\n');
    if (lines.isEmpty()) {
      sendHttpJson(socket, 400, "Bad Request", QJsonObject{{"error", "Malformed HTTP request"}});
      buf.raw.clear();
      return;
    }

    const QByteArray request_line = lines.first().trimmed();
    const QList<QByteArray> parts = request_line.split(' ');
    if (parts.size() < 2) {
      sendHttpJson(socket, 400, "Bad Request", QJsonObject{{"error", "Invalid request line"}});
      buf.raw.clear();
      return;
    }
    const QString method = QString::fromLatin1(parts[0]).toUpper();
    const QString target = QString::fromUtf8(parts[1]);

    QHash<QString, QString> headers;
    for (int i = 1; i < lines.size(); ++i) {
      const QByteArray line = lines[i].trimmed();
      int colon = line.indexOf(':');
      if (colon > 0) {
        QString key = QString::fromLatin1(line.left(colon)).trimmed().toLower();
        QString val = QString::fromUtf8(line.mid(colon + 1)).trimmed();
        headers.insert(key, val);
      }
    }

    qint64 content_length = 0;
    if (headers.contains("content-length")) {
      bool ok = false;
      content_length = headers.value("content-length").toLongLong(&ok);
      if (!ok || content_length < 0 || content_length > kMaxBodyBytes) {
        sendHttpJson(socket, 413, "Payload Too Large", QJsonObject{{"error", "Invalid or oversized Content-Length"}});
        buf.raw.clear();
        return;
      }
    }

    const int total_needed = header_end + sep_len + static_cast<int>(content_length);
    if (buf.raw.size() < total_needed) {
      return;
    }

    const QByteArray body = buf.raw.mid(header_end + sep_len, static_cast<int>(content_length));
    buf.raw.remove(0, total_needed);

    handleHttpRequest(socket, method, target, headers, body);
  }
}

bool McpBridge::isAllowedHost(const QString &host_header) const {
  if (host_header.isEmpty()) {
    return false;
  }
  const QString lower = host_header.trimmed().toLower();
  const QString port_str = QString::number(port_);
  return lower == ("127.0.0.1:" + port_str) ||
         lower == ("localhost:" + port_str) ||
         lower == "127.0.0.1" ||
         lower == "localhost";
}

bool McpBridge::constantTimeTokenEquals(const QByteArray &provided, const QByteArray &expected) const {
  if (provided.size() != expected.size() || expected.isEmpty()) {
    return false;
  }
  unsigned char diff = 0;
  for (int i = 0; i < expected.size(); ++i) {
    diff |= static_cast<unsigned char>(provided.at(i) ^ expected.at(i));
  }
  return diff == 0;
}

void McpBridge::sendHttpJson(QTcpSocket *socket,
                             int status_code,
                             const QByteArray &status_text,
                             const QJsonObject &payload) {
  if (!socket || socket->state() != QAbstractSocket::ConnectedState) {
    return;
  }
  const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
  QByteArray resp = httpStatusLine(status_code, status_text);
  resp += "Content-Type: application/json; charset=utf-8\r\n";
  resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
  resp += "Cache-Control: no-store\r\n";
  resp += "Connection: close\r\n\r\n";
  resp += body;
  socket->write(resp);
  socket->flush();
  socket->disconnectFromHost();
}

void McpBridge::handleHttpRequest(QTcpSocket *socket,
                                  const QString &method,
                                  const QString &target,
                                  const QHash<QString, QString> &headers,
                                  const QByteArray &body) {
  if (!isAllowedHost(headers.value("host"))) {
    sendHttpJson(socket, 403, "Forbidden", QJsonObject{{"error", "Invalid Host header"}});
    return;
  }
  if (headers.contains("origin")) {
    sendHttpJson(socket, 403, "Forbidden", QJsonObject{{"error", "Browser Origin not allowed"}});
    return;
  }

  const QString path = target.section('?', 0, 0);

  if (method == "GET" && path == "/health") {
    sendHttpJson(socket, 200, "OK", QJsonObject{
        {"status", "ok"},
        {"swiftray_version", VERSION_STRING},
        {"bridge_protocol_version", kProtocolVersion},
        {"canvas_ready", canvas_ != nullptr}
    });
    return;
  }

  if (method != "POST" || path != "/rpc") {
    sendHttpJson(socket, 404, "Not Found", QJsonObject{{"error", "Endpoint not found"}});
    return;
  }

  const QString auth = headers.value("authorization");
  if (!auth.startsWith("Bearer ", Qt::CaseInsensitive)) {
    sendHttpJson(socket, 401, "Unauthorized", QJsonObject{{"error", "Missing Bearer token"}});
    return;
  }
  const QByteArray provided = auth.mid(7).trimmed().toUtf8();
  if (!constantTimeTokenEquals(provided, bearer_token_)) {
    sendHttpJson(socket, 401, "Unauthorized", QJsonObject{{"error", "Invalid Bearer token"}});
    return;
  }

  QJsonParseError parse_err;
  const QJsonDocument req_doc = QJsonDocument::fromJson(body, &parse_err);
  if (parse_err.error != QJsonParseError::NoError || !req_doc.isObject()) {
    sendHttpJson(socket, 200, "OK", QJsonObject{
        {"jsonrpc", "2.0"},
        {"id", QJsonValue::Null},
        {"error", QJsonObject{{"code", -32700}, {"message", "Parse error: " + parse_err.errorString()}}}
    });
    return;
  }

  const QJsonObject req = req_doc.object();
  const QJsonValue id_val = req.value("id");
  const QString rpc_method = req.value("method").toString();
  const QJsonObject params = req.value("params").toObject();

  int err_code = 0;
  QString err_msg;
  const QJsonObject result = dispatchRpc(rpc_method, params, &err_code, &err_msg);

  QJsonObject rpc_resp;
  rpc_resp["jsonrpc"] = "2.0";
  rpc_resp["id"] = id_val.isUndefined() ? QJsonValue(QJsonValue::Null) : id_val;
  if (err_code != 0) {
    rpc_resp["error"] = QJsonObject{{"code", err_code}, {"message", err_msg}};
  } else {
    rpc_resp["result"] = result;
  }
  sendHttpJson(socket, 200, "OK", rpc_resp);
}

QJsonObject McpBridge::dispatchRpc(const QString &method,
                                   const QJsonObject &params,
                                   int *err_code,
                                   QString *err_msg) {
  if (method == "system.ping") return handleSystemPing(params, err_code, err_msg);
  if (method == "machine.getInfo") return handleMachineGetInfo(params, err_code, err_msg);
  if (method == "machine.getPresets") return handleMachineGetPresets(params, err_code, err_msg);
  if (method == "canvas.getState") return handleCanvasGetState(params, err_code, err_msg);
  if (method == "canvas.renderPreview") return handleCanvasRenderPreview(params, err_code, err_msg);
  if (method == "canvas.importFile") return handleCanvasImportFile(params, err_code, err_msg);
  if (method == "canvas.importSvgData") return handleCanvasImportSvgData(params, err_code, err_msg);
  if (method == "canvas.addText") return handleCanvasAddText(params, err_code, err_msg);
  if (method == "canvas.addPrimitive") return handleCanvasAddPrimitive(params, err_code, err_msg);
  if (method == "canvas.transformShapes") return handleCanvasTransformShapes(params, err_code, err_msg);
  if (method == "canvas.alignShapes") return handleCanvasAlignShapes(params, err_code, err_msg);
  if (method == "canvas.groupShapes") return handleCanvasGroupShapes(params, err_code, err_msg);
  if (method == "canvas.ungroupShapes") return handleCanvasUngroupShapes(params, err_code, err_msg);
  if (method == "canvas.deleteShapes") return handleCanvasDeleteShapes(params, err_code, err_msg);
  if (method == "canvas.clear") return handleCanvasClear(params, err_code, err_msg);
  if (method == "canvas.imageTrace") return handleCanvasImageTrace(params, err_code, err_msg);
  if (method == "canvas.imageProcess") return handleCanvasImageProcess(params, err_code, err_msg);
  if (method == "canvas.undo") return handleCanvasUndo(params, err_code, err_msg);
  if (method == "canvas.redo") return handleCanvasRedo(params, err_code, err_msg);

  if (method == "layer.create") return handleLayerCreate(params, err_code, err_msg);
  if (method == "layer.update") return handleLayerUpdate(params, err_code, err_msg);
  if (method == "layer.delete") return handleLayerDelete(params, err_code, err_msg);
  if (method == "layer.setActive") return handleLayerSetActive(params, err_code, err_msg);
  if (method == "layer.reorder") return handleLayerReorder(params, err_code, err_msg);
  if (method == "layer.moveShapes") return handleLayerMoveShapes(params, err_code, err_msg);
  if (method == "layer.divideByColor") return handleLayerDivideByColor(params, err_code, err_msg);
  if (method == "cam.checkBounds") return handleCamCheckBounds(params, err_code, err_msg);
  if (method == "cam.setDocSettings") return handleCamSetDocSettings(params, err_code, err_msg);
  if (method == "cam.exportGcode") return handleCamExportGcode(params, err_code, err_msg);
  if (method == "document.save") return handleDocumentSave(params, err_code, err_msg);
  if (method == "document.open") return handleDocumentOpen(params, err_code, err_msg);

  *err_code = -32601;
  *err_msg = QString("Method not found or disabled in Phase 1: %1").arg(method);
  return QJsonObject();
}

void McpBridge::notifyCanvasChanged() {
  if (!canvas_) {
    return;
  }
  canvas_->document().setScreenChanged();
  canvas_->emitAllChanges();
  Q_EMIT canvas_->selectionsChanged(canvas_->document().selections());
  canvas_->update();
}
