#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <mcp/mcp-bridge.h>
#include <mcp/mcp-commands.h>

#include <QColor>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTextStream>
#include <algorithm>
#include <canvas/canvas.h>
#include <constants.h>
#include <document.h>
#include <executor/machine_job/machine_job.h>
#include <main_application.h>
#include <meta/layer-parameters.h>
#include <shape/bitmap-shape.h>
#include <shape/group-shape.h>
#include <shape/path-shape.h>
#include <shape/text-shape.h>
#include <document-serializer.h>
#include <toolpath_exporter/generators/gcode-generator.h>
#include <toolpath_exporter/toolpath-exporter.h>

namespace {

constexpr double kUnitsPerMm = 10.0;

bool parseLayerType(const QString &type_str, Layer::Type *out) {
  const QString lower = type_str.trimmed().toLower();
  if (lower == "line") {
    *out = Layer::Type::Line;
    return true;
  }
  if (lower == "fill") {
    *out = Layer::Type::Fill;
    return true;
  }
  if (lower == "fill_line" || lower == "fillline") {
    *out = Layer::Type::FillLine;
    return true;
  }
  if (lower == "mixed") {
    *out = Layer::Type::Mixed;
    return true;
  }
  return false;
}

bool parsePathSort(const QString &sort_str, PathSort *out) {
  const QString lower = sort_str.trimmed().toLower();
  if (lower == "mergesort" || lower == "merge_sort" || lower == "ascending") {
    *out = PathSort::MergeSort;
    return true;
  }
  if (lower == "nestedsort" || lower == "nested_sort" || lower == "nested") {
    *out = PathSort::NestedSort;
    return true;
  }
  if (lower == "nosort" || lower == "no_sort" || lower == "importing") {
    *out = PathSort::NoSort;
    return true;
  }
  return false;
}

}  // namespace

QJsonObject McpBridge::handleLayerCreate(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();

  int idx = doc.layers().size() + 1;
  QString name = params.value("name").toString().trimmed();
  if (name.isEmpty()) {
    int n = idx;
    while (doc.findLayerByName(QObject::tr("Layer") + " " + QString::number(n)) != nullptr) {
      ++n;
    }
    name = QObject::tr("Layer") + " " + QString::number(n);
  }
  QColor color(params.value("color").toString("#3F51B5"));
  if (!color.isValid()) {
    color = QColor("#3F51B5");
  }

  LayerPtr layer = std::make_shared<Layer>(&doc, color, name);
  LayerParameters lp;
  lp.strength = params.value("power").toDouble(30.0);
  lp.speed = params.value("speed").toDouble(20.0);
  lp.repeat = std::max(1, params.value("repeat").toInt(1));
  lp.backlash = params.value("x_backlash").toDouble(0.0);
  lp.fill_interval = params.value("fill_interval").toDouble(0.1);
  lp.fill_angle = params.value("fill_angle").toDouble(0.0);
  layer->setParameters(lp);

  if (params.contains("type")) {
    Layer::Type t;
    if (!parseLayerType(params.value("type").toString(), &t)) {
      *err_code = -32602;
      *err_msg = QStringLiteral("Invalid layer type (expected line, fill, fill_line)");
      return QJsonObject();
    }
    layer->setType(t);
  }
  if (params.contains("visible")) {
    layer->setVisible(params.value("visible").toBool(true));
  }
  if (params.contains("locked")) {
    layer->setLocked(params.value("locked").toBool(false));
  }

  doc.execute(Commands::AddLayer(layer));
  doc.setActiveLayer(layer);
  notifyCanvasChanged();

  return layerToJson(layer, false);
}

QJsonObject McpBridge::handleLayerUpdate(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QString layer_id = params.value("layer_id").toString();
  LayerPtr layer = registry_.layerForId(doc, layer_id);
  if (!layer) {
    *err_code = -32001;
    *err_msg = QStringLiteral("Layer not found: ") + layer_id;
    return QJsonObject();
  }

  McpCommands::LayerSnapshot next = McpCommands::LayerSnapshot::capture(*layer);
  if (params.contains("name") && !params.value("name").toString().trimmed().isEmpty()) {
    next.name = params.value("name").toString().trimmed();
  }
  if (params.contains("color")) {
    QColor c(params.value("color").toString());
    if (!c.isValid()) {
      *err_code = -32602;
      *err_msg = QStringLiteral("Invalid hex color");
      return QJsonObject();
    }
    next.color = c;
  }
  if (params.contains("type")) {
    if (!parseLayerType(params.value("type").toString(), &next.type)) {
      *err_code = -32602;
      *err_msg = QStringLiteral("Invalid layer type");
      return QJsonObject();
    }
  }
  if (params.contains("power")) {
    next.params.strength = std::clamp(params.value("power").toDouble(), 0.0, 100.0);
  }
  if (params.contains("speed")) {
    next.params.speed = std::max(0.1, params.value("speed").toDouble());
  }
  if (params.contains("repeat")) {
    next.params.repeat = std::max(1, params.value("repeat").toInt());
  }
  if (params.contains("x_backlash")) {
    next.params.backlash = params.value("x_backlash").toDouble();
  }
  if (params.contains("fill_interval")) {
    next.params.fill_interval = std::max(0.01, params.value("fill_interval").toDouble());
  }
  if (params.contains("fill_angle")) {
    next.params.fill_angle = params.value("fill_angle").toDouble();
  }
  if (params.contains("visible")) {
    next.visible = params.value("visible").toBool();
  }
  if (params.contains("locked")) {
    next.locked = params.value("locked").toBool();
  }

  doc.execute(std::make_shared<McpCommands::McpLayerPropsCmd>(layer, next));
  notifyCanvasChanged();
  return layerToJson(layer, false);
}

QJsonObject McpBridge::handleLayerDelete(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  if (doc.layers().size() <= 1) {
    *err_code = -32002;
    *err_msg = QStringLiteral("Cannot delete the last remaining layer");
    return QJsonObject();
  }
  const QString layer_id = params.value("layer_id").toString();
  LayerPtr layer = registry_.layerForId(doc, layer_id);
  if (!layer) {
    *err_code = -32001;
    *err_msg = QStringLiteral("Layer not found: ") + layer_id;
    return QJsonObject();
  }

  const bool was_active = (doc.activeLayer() == layer.get());
  doc.execute(Commands::RemoveLayer(layer));
  if (was_active && !doc.layers().isEmpty()) {
    LayerPtr fallback = doc.layers().last();
    doc.setActiveLayer(fallback);
  }
  notifyCanvasChanged();
  return QJsonObject{{"deleted_layer_id", layer_id}};
}

QJsonObject McpBridge::handleLayerSetActive(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QString layer_id = params.value("layer_id").toString();
  LayerPtr layer = registry_.layerForId(doc, layer_id);
  if (!layer) {
    *err_code = -32001;
    *err_msg = QStringLiteral("Layer not found: ") + layer_id;
    return QJsonObject();
  }
  canvas_->setActiveLayer(layer);
  notifyCanvasChanged();
  return layerToJson(layer, false);
}

QJsonObject McpBridge::handleLayerReorder(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QJsonArray order_arr = params.value("order").toArray();
  if (order_arr.size() != doc.layers().size()) {
    *err_code = -32602;
    *err_msg = QStringLiteral("order must include every layer ID exactly once");
    return QJsonObject();
  }
  QList<LayerPtr> new_order;
  for (const auto &v : order_arr) {
    LayerPtr l = registry_.layerForId(doc, v.toString());
    if (!l || new_order.contains(l)) {
      *err_code = -32602;
      *err_msg = QStringLiteral("Invalid or duplicate layer_id in order");
      return QJsonObject();
    }
    new_order.append(l);
  }
  canvas_->setLayerOrder(new_order);
  notifyCanvasChanged();

  QJsonArray layers_out;
  for (const auto &l : doc.layers()) {
    layers_out.append(layerToJson(l, false));
  }
  return QJsonObject{{"layers", layers_out}};
}

QJsonObject McpBridge::handleLayerMoveShapes(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QString target_layer_id = params.value("target_layer_id").toString();
  LayerPtr target_layer = registry_.layerForId(doc, target_layer_id);
  if (!target_layer) {
    *err_code = -32001;
    *err_msg = QStringLiteral("Target layer not found: ") + target_layer_id;
    return QJsonObject();
  }
  if (target_layer->isLocked()) {
    *err_code = -32002;
    *err_msg = QStringLiteral("Target layer is locked");
    return QJsonObject();
  }
  const QJsonArray shape_ids = params.value("shape_ids").toArray();
  if (shape_ids.isEmpty()) {
    *err_code = -32602;
    *err_msg = QStringLiteral("shape_ids must not be empty");
    return QJsonObject();
  }

  QList<ShapePtr> targets;
  auto joined = Commands::Joined();
  for (const auto &v : shape_ids) {
    ShapePtr s = registry_.shapeForId(doc, v.toString());
    if (!s) {
      *err_code = -32001;
      *err_msg = QStringLiteral("Shape not found: ") + v.toString();
      return QJsonObject();
    }
    if (s->isLayerLocked()) {
      *err_code = -32002;
      *err_msg = QStringLiteral("Source layer is locked");
      return QJsonObject();
    }
    if (s->hasLayer() && s->layer() != target_layer.get()) {
      joined << std::make_shared<McpCommands::McpMoveShapeLayerCmd>(s, target_layer.get());
    }
    targets.append(s);
  }
  doc.execute(joined);
  notifyCanvasChanged();

  QJsonArray moved_out;
  for (const auto &s : targets) {
    moved_out.append(shapeToJson(s));
  }
  return QJsonObject{{"shapes", moved_out}};
}

QJsonObject McpBridge::handleLayerDivideByColor(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  QList<LayerPtr> scope_layers;
  if (params.contains("layer_id") && !params.value("layer_id").toString().isEmpty()) {
    LayerPtr lp = registry_.layerForId(doc, params.value("layer_id").toString());
    if (!lp) {
      *err_code = -32001;
      *err_msg = QStringLiteral("Layer not found");
      return QJsonObject();
    }
    scope_layers.append(lp);
  } else {
    scope_layers = doc.layers();
  }

  QHash<QString, QList<ShapePtr>> by_color;
  QStringList color_order;
  for (const auto &layer : scope_layers) {
    for (const auto &shape : layer->children()) {
      QColor c = layer->color();
      if (shape->type() == Shape::Type::Bitmap) {
        auto *bs = static_cast<BitmapShape *>(shape.get());
        if (bs->color().isValid()) {
          c = bs->color();
        }
      }
      const QString key = c.name();
      if (!by_color.contains(key)) {
        color_order.append(key);
      }
      by_color[key].append(shape);
    }
  }

  if (color_order.size() <= 1) {
    QJsonArray layers_out;
    for (const auto &l : doc.layers()) {
      layers_out.append(layerToJson(l, false));
    }
    return QJsonObject{
        {"created_layers", QJsonArray{}},
        {"layers", layers_out}
    };
  }

  auto joined = Commands::Joined();
  QList<LayerPtr> created_layers;
  for (const QString &hex : color_order) {
    const QList<ShapePtr> &shapes = by_color[hex];
    // Find an existing layer matching this color, or create one
    LayerPtr dest_layer = nullptr;
    for (const auto &existing : doc.layers()) {
      if (existing->color().name() == hex) {
        dest_layer = existing;
        break;
      }
    }
    if (!dest_layer) {
      dest_layer = std::make_shared<Layer>(&doc, QColor(hex), QString("Color %1").arg(hex));
      dest_layer->setParameters(LayerParameters{});
      joined << Commands::AddLayer(dest_layer);
      created_layers.append(dest_layer);
    }
    for (const auto &s : shapes) {
      if (s->hasLayer() && s->layer() != dest_layer.get()) {
        joined << std::make_shared<McpCommands::McpMoveShapeLayerCmd>(s, dest_layer.get());
      }
    }
  }
  doc.execute(joined);
  notifyCanvasChanged();

  QJsonArray created_arr;
  for (const auto &l : created_layers) {
    created_arr.append(layerToJson(l, false));
  }
  QJsonArray all_layers_arr;
  for (const auto &l : doc.layers()) {
    all_layers_arr.append(layerToJson(l, false));
  }
  return QJsonObject{
      {"created_layers", created_arr},
      {"layers", all_layers_arr}
  };
}

QJsonObject McpBridge::handleCamCheckBounds(const QJsonObject &params, int *err_code, QString *err_msg) {
  Q_UNUSED(params);
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const double work_w_mm = doc.width() / kUnitsPerMm;
  const double work_h_mm = doc.height() / kUnitsPerMm;
  const double eps = 1e-4;

  QJsonArray out_of_bounds;
  int visible_shapes = 0;
  for (const auto &layer : doc.layers()) {
    if (!layer->isVisible()) {
      continue;
    }
    for (const auto &shape : layer->children()) {
      ++visible_shapes;
      const QRectF b = shape->boundingRect();
      const double left = b.left() / kUnitsPerMm;
      const double top = b.top() / kUnitsPerMm;
      const double right = b.right() / kUnitsPerMm;
      const double bottom = b.bottom() / kUnitsPerMm;

      QJsonArray violations;
      if (left < -eps) violations.append("left");
      if (top < -eps) violations.append("top");
      if (right > work_w_mm + eps) violations.append("right");
      if (bottom > work_h_mm + eps) violations.append("bottom");

      if (!violations.isEmpty()) {
        out_of_bounds.append(QJsonObject{
            {"shape_id", registry_.idForShape(shape)},
            {"layer_name", layer->name()},
            {"violations", violations},
            {"bbox_mm", QJsonObject{
                {"x", left},
                {"y", top},
                {"width", b.width() / kUnitsPerMm},
                {"height", b.height() / kUnitsPerMm}
            }}
        });
      }
    }
  }

  return QJsonObject{
      {"within_bounds", out_of_bounds.isEmpty()},
      {"work_area_mm", QJsonObject{{"width", work_w_mm}, {"height", work_h_mm}}},
      {"checked_shapes", visible_shapes},
      {"out_of_bounds_items", out_of_bounds}
  };
}

QJsonObject McpBridge::handleCamSetDocSettings(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  if (params.contains("dpi")) {
    const double dpi = params.value("dpi").toDouble();
    if (dpi < 50.0 || dpi > 2000.0) {
      *err_code = -32602;
      *err_msg = QStringLiteral("dpi must be between 50 and 2000");
      return QJsonObject();
    }
    doc.execute(std::make_shared<McpCommands::McpSetDocSettingsCmd>(dpi));
  }
  if (params.contains("path_sort") && mainApp) {
    PathSort sort_val;
    if (!parsePathSort(params.value("path_sort").toString(), &sort_val)) {
      *err_code = -32602;
      *err_msg = QStringLiteral("Invalid path_sort (expected merge_sort, nested_sort, or no_sort)");
      return QJsonObject();
    }
    mainApp->updatePathSort(static_cast<int>(sort_val));
  }
  notifyCanvasChanged();
  return QJsonObject{
      {"dpi", doc.settings().dpi},
      {"dpmm", doc.settings().dpmm()},
      {"path_sort", mainApp ? static_cast<int>(mainApp->getPathSort()) : 1}
  };
}

QJsonObject McpBridge::handleCamExportGcode(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_ || !mainApp) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas or MainApplication is not ready");
    return QJsonObject();
  }
  if (is_busy_) {
    *err_code = -32005;
    *err_msg = QStringLiteral("MCP Bridge is busy running another CAM export");
    return QJsonObject();
  }
  is_busy_ = true;
  auto clear_busy = qScopeGuard([this] { is_busy_ = false; });

  Document &doc = canvas_->document();
  bool has_visible_shape = false;
  for (const auto &layer : doc.layers()) {
    if (layer->isVisible() && !layer->children().isEmpty()) {
      has_visible_shape = true;
      break;
    }
  }
  if (!has_visible_shape) {
    *err_code = -32004;
    *err_msg = QStringLiteral("Canvas has no visible shapes to export");
    return QJsonObject();
  }

  const double prev_dpi = doc.settings().dpi;
  if (params.contains("dpi") && !params.value("dpi").isNull()) {
    const double dpi = params.value("dpi").toDouble();
    if (dpi < 50.0 || dpi > 2000.0) {
      *err_code = -32602;
      *err_msg = QStringLiteral("dpi must be between 50 and 2000");
      return QJsonObject();
    }
    doc.settings().dpi = static_cast<float>(dpi);
  }

  const QString output_path = params.value("output_path").toString().trimmed();
  if (!output_path.isEmpty()) {
    const QString ext = QFileInfo(output_path).suffix().toLower();
    if (ext != "gcode" && ext != "gc" && ext != "nc" && ext != "txt") {
      doc.settings().dpi = static_cast<float>(prev_dpi);
      *err_code = -32602;
      *err_msg = QStringLiteral("output_path must have .gcode, .gc, .nc, or .txt extension");
      return QJsonObject();
    }
  }

  GCodeGenerator generator(mainApp->getMachineParam(), mainApp->isRotaryMode());
  QTransform move_translate = mainApp->calcMoveTransform();
  ToolpathExporter exporter(
      &generator,
      doc.settings().dpmm(),
      mainApp->getTravelSpeed(),
      mainApp->getEndPoint(),
      ToolpathExporter::PaddingType::kFixedPadding,
      move_translate);
  exporter.setSortRule(mainApp->getPathSort());
  exporter.setWorkAreaSize(QRectF(0, 0, doc.width() / kUnitsPerMm, doc.height() / kUnitsPerMm));

  const bool ok = exporter.convertStack(
      doc.layers(),
      mainApp->isHighSpeedMode(),
      mainApp->getStartWithHome());

  if (!ok) {
    *err_code = -32004;
    *err_msg = QStringLiteral("ToolpathExporter failed or was cancelled");
    return QJsonObject();
  }

  const QString gcode = QString::fromStdString(generator.toString());
  if (gcode.trimmed().isEmpty()) {
    *err_code = -32004;
    *err_msg = QStringLiteral("Generated G-code is empty");
    return QJsonObject();
  }

  const QStringList lines = gcode.split('\n');
  MachineJob estimator(QStringLiteral("McpEstimate"));
  const double est_sec = estimator.calcTotalTimeLegacy(lines);

  bool synced_to_panel = false;
  if (params.value("sync_to_panel").toBool(true) && on_gcode_synced_) {
    on_gcode_synced_(gcode);
    synced_to_panel = true;
  }

  if (!output_path.isEmpty()) {
    QFile file(output_path);
    if (!file.open(QFile::WriteOnly | QFile::Truncate)) {
      *err_code = -32000;
      *err_msg = QStringLiteral("Failed to write G-code file: ") + output_path;
      return QJsonObject();
    }
    QTextStream out(&file);
    out << gcode;
    file.close();
  }

  const qsizetype line_count = lines.size();
  const qsizetype max_preview = std::clamp<qsizetype>(params.value("max_preview_lines").toInt(40), 5, 200);
  QStringList head_lines;
  QStringList tail_lines;
  for (qsizetype i = 0; i < std::min<qsizetype>(max_preview, line_count); ++i) {
    head_lines.append(lines.at(i));
  }
  const qsizetype tail_start = std::max<qsizetype>(0, line_count - max_preview);
  for (qsizetype i = tail_start; i < line_count; ++i) {
    tail_lines.append(lines.at(i));
  }

  QJsonObject res{
      {"line_count", lines.size()},
      {"estimated_time_sec", est_sec},
      {"exceeds_boundary", exporter.isExceedingBoundary()},
      {"synced_to_panel", synced_to_panel},
      {"output_path", output_path},
      {"gcode_preview_head", head_lines.join('\n')},
      {"gcode_preview_tail", tail_lines.join('\n')}
  };
  if (params.value("return_content").toBool(false)) {
    res["gcode"] = gcode;
  }
  return res;
}

QJsonObject McpBridge::handleDocumentSave(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  const QString output_path = params.value("output_path").toString().trimmed();
  if (output_path.isEmpty() || !output_path.toLower().endsWith(".bb")) {
    *err_code = -32602;
    *err_msg = QStringLiteral("output_path must be a non-empty .bb file path");
    return QJsonObject();
  }

  QFileInfo fi(output_path);
  if (!QDir().mkpath(fi.absolutePath())) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Failed to create parent directory for: ") + output_path;
    return QJsonObject();
  }

  canvas_->exitCurrentMode();
  canvas_->document().setSelection(nullptr);

  QFile file(output_path);
  if (!file.open(QFile::WriteOnly | QFile::Truncate)) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Failed to open .bb file for writing: ") + output_path;
    return QJsonObject();
  }
  QDataStream stream(&file);
  canvas_->save(stream);
  file.close();

  canvas_->document().setCurrentFile(output_path);

  Document &doc = canvas_->document();
  int total_shapes = 0;
  for (const auto &layer : doc.layers()) {
    total_shapes += layer->children().size();
  }

  return QJsonObject{
      {"output_path", fi.absoluteFilePath()},
      {"size_bytes", QFileInfo(output_path).size()},
      {"layer_count", doc.layers().size()},
      {"total_shapes", total_shapes},
  };
}

QJsonObject McpBridge::handleDocumentOpen(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  const QString file_path = params.value("file_path").toString().trimmed();
  if (file_path.isEmpty() || !file_path.toLower().endsWith(".bb") || !QFile::exists(file_path)) {
    *err_code = -32602;
    *err_msg = QStringLiteral("file_path must point to an existing .bb file");
    return QJsonObject();
  }

  QFile file(file_path);
  if (!file.open(QFile::ReadOnly)) {
    *err_code = -32003;
    *err_msg = QStringLiteral("Failed to read .bb file: ") + file_path;
    return QJsonObject();
  }
  const QByteArray data = file.readAll();
  file.close();

  QDataStream stream(data);
  DocumentSerializer ds(stream);
  Document *new_doc = ds.deserializeDocument();
  if (!new_doc) {
    *err_code = -32003;
    *err_msg = QStringLiteral("Invalid or unsupported .bb document format");
    return QJsonObject();
  }

  canvas_->exitCurrentMode();
  canvas_->setDocument(new_doc);
  canvas_->document().setCurrentFile(file_path);
  registry_.clear();
  notifyCanvasChanged();

  Document &doc = canvas_->document();
  int total_shapes = 0;
  for (const auto &layer : doc.layers()) {
    total_shapes += layer->children().size();
  }

  return QJsonObject{
      {"file_path", QFileInfo(file_path).absoluteFilePath()},
      {"layer_count", doc.layers().size()},
      {"total_shapes", total_shapes},
      {"width_mm", doc.width() / kUnitsPerMm},
      {"height_mm", doc.height() / kUnitsPerMm},
  };
}
