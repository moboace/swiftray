#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <functional>
#include <mcp/mcp-id-registry.h>

class Canvas;

class McpBridge : public QObject {
  Q_OBJECT

public:
  static constexpr const char *kProtocolVersion = "1.0.0";
  static constexpr quint16 kDefaultPort = 6622;
  static constexpr qint64 kMaxBodyBytes = 32 * 1024 * 1024;  // 32 MB

  using GcodeSyncCallback = std::function<void(const QString &gcode)>;

  explicit McpBridge(Canvas *canvas, QObject *parent = nullptr);
  ~McpBridge() override;

  void setCanvas(Canvas *canvas);
  void setGcodeSyncCallback(GcodeSyncCallback callback);

  bool start(quint16 port, const QString &bearer_token, QString *error_out = nullptr);
  void stop();
  bool isListening() const;
  quint16 port() const;

  void applySettingsFromEnvOrQSettings();
  static QString ensureTokenConfigured();

Q_SIGNALS:
  void statusChanged(bool running, quint16 port);

private Q_SLOTS:
  void onNewConnection();
  void onSocketReadyRead();
  void onSocketDisconnected();

private:
  struct ClientBuffer {
    QByteArray raw;
  };

  void processHttpBuffer(QTcpSocket *socket);
  void handleHttpRequest(QTcpSocket *socket,
                         const QString &method,
                         const QString &target,
                         const QHash<QString, QString> &headers,
                         const QByteArray &body);
  void sendHttpJson(QTcpSocket *socket,
                    int status_code,
                    const QByteArray &status_text,
                    const QJsonObject &payload);
  bool constantTimeTokenEquals(const QByteArray &provided, const QByteArray &expected) const;
  bool isAllowedHost(const QString &host_header) const;

  QJsonObject dispatchRpc(const QString &method, const QJsonObject &params, int *rpc_err_code, QString *rpc_err_msg);

  // Canvas & read-only machine handlers (mcp-handlers-canvas.cpp)
  QJsonObject handleSystemPing(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleMachineGetInfo(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleMachineGetPresets(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasGetState(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasRenderPreview(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasImportFile(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasImportSvgData(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasAddText(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasAddPrimitive(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasTransformShapes(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasAlignShapes(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasGroupShapes(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasUngroupShapes(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasDeleteShapes(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasClear(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasImageTrace(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasImageProcess(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasUndo(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCanvasRedo(const QJsonObject &params, int *err_code, QString *err_msg);

  // Layer & CAM handlers (mcp-handlers-cam.cpp)
  QJsonObject handleLayerCreate(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleLayerUpdate(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleLayerDelete(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleLayerSetActive(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleLayerReorder(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleLayerMoveShapes(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleLayerDivideByColor(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCamCheckBounds(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCamSetDocSettings(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleCamExportGcode(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleDocumentSave(const QJsonObject &params, int *err_code, QString *err_msg);
  QJsonObject handleDocumentOpen(const QJsonObject &params, int *err_code, QString *err_msg);

  // Helpers
  void notifyCanvasChanged();
  QJsonObject shapeToJson(const ShapePtr &shape);
  QJsonObject layerToJson(const LayerPtr &layer, bool include_shapes);

  Canvas *canvas_ = nullptr;
  GcodeSyncCallback on_gcode_synced_;
  QTcpServer *server_ = nullptr;
  quint16 port_ = kDefaultPort;
  QByteArray bearer_token_;
  bool is_busy_ = false;
  McpIdRegistry registry_;
  QHash<QTcpSocket *, ClientBuffer> client_buffers_;
};
