#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <mcp/mcp-bridge.h>
#include <mcp/mcp-commands.h>

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QTemporaryDir>
#include <QxPotrace/include/qxpotrace.h>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <config.h>
#include <constants.h>
#include <document.h>
#include <main_application.h>
#include <parser/dxf_reader.h>
#include <parser/mysvg/mysvg-types.h>
#include <parser/pdf2svg.h>
#include <private/qsvgtinydocument_p.h>
#include <parser/my_qsvg_handler_qt6.h>
#include <settings/machine-settings.h>
#include <settings/preset-settings.h>
#include <shape/bitmap-shape.h>
#include <shape/group-shape.h>
#include <shape/path-shape.h>
#include <shape/text-shape.h>
#include <windows/image-sharpen-dialog.h>

namespace {

constexpr double kUnitsPerMm = 10.0;

QString shapeTypeString(Shape::Type t) {
  switch (t) {
    case Shape::Type::Path: return QStringLiteral("path");
    case Shape::Type::Bitmap: return QStringLiteral("bitmap");
    case Shape::Type::Text: return QStringLiteral("text");
    case Shape::Type::Group: return QStringLiteral("group");
    default: return QStringLiteral("none");
  }
}

QString layerTypeString(Layer::Type t) {
  switch (t) {
    case Layer::Type::Line: return QStringLiteral("line");
    case Layer::Type::Fill: return QStringLiteral("fill");
    case Layer::Type::FillLine: return QStringLiteral("fill_line");
    case Layer::Type::Mixed: return QStringLiteral("mixed");
  }
  return QStringLiteral("line");
}

QString originTypeString(MachineSettings::MachineParam::OriginType o) {
  switch (o) {
    case MachineSettings::MachineParam::OriginType::RearLeft: return QStringLiteral("rear_left");
    case MachineSettings::MachineParam::OriginType::RearRight: return QStringLiteral("rear_right");
    case MachineSettings::MachineParam::OriginType::FrontLeft: return QStringLiteral("front_left");
    case MachineSettings::MachineParam::OriginType::FrontRight: return QStringLiteral("front_right");
  }
  return QStringLiteral("rear_left");
}

QString boardTypeString(MachineSettings::MachineParam::BoardType b) {
  switch (b) {
    case MachineSettings::MachineParam::BoardType::GRBL_2020: return QStringLiteral("GRBL_2020");
    case MachineSettings::MachineParam::BoardType::BSL_2024: return QStringLiteral("BSL_2024");
    case MachineSettings::MachineParam::BoardType::FLUX_2020: return QStringLiteral("FLUX_2020");
    case MachineSettings::MachineParam::BoardType::M2NANO_7: return QStringLiteral("M2NANO_7");
    case MachineSettings::MachineParam::BoardType::RUIDA_2020: return QStringLiteral("RUIDA_2020");
  }
  return QStringLiteral("GRBL_2020");
}

QJsonObject bboxMmJson(const QRectF &canvas_bbox) {
  return QJsonObject{
      {"x", canvas_bbox.x() / kUnitsPerMm},
      {"y", canvas_bbox.y() / kUnitsPerMm},
      {"width", canvas_bbox.width() / kUnitsPerMm},
      {"height", canvas_bbox.height() / kUnitsPerMm},
  };
}

bool parseSvgLayerMode(const QString &mode, MySVG::ReadType *out) {
  if (mode == "by_layers") {
    *out = MySVG::ByLayers;
    return true;
  }
  if (mode == "by_colors" || mode.isEmpty()) {
    *out = MySVG::ByColors;
    return true;
  }
  if (mode == "single_layer") {
    *out = MySVG::InSingleLayer;
    return true;
  }
  return false;
}

bool parseDxfLayerMode(const QString &mode, DXFReader::ReadType *out) {
  if (mode == "by_layers") {
    *out = DXFReader::ByLayers;
    return true;
  }
  if (mode == "by_colors" || mode.isEmpty()) {
    *out = DXFReader::ByColors;
    return true;
  }
  if (mode == "single_layer") {
    *out = DXFReader::InSingleLayer;
    return true;
  }
  return false;
}

QImage toGrayscaleArgb32(QImage image) {
  if (image.format() != QImage::Format_ARGB32) {
    image = image.convertToFormat(QImage::Format_ARGB32);
  }
  for (int yy = 0; yy < image.height(); yy++) {
    uchar *scan = image.scanLine(yy);
    for (int xx = 0; xx < image.width(); xx++) {
      QRgb *rgb_pixel = reinterpret_cast<QRgb *>(scan + xx * 4);
      int luma = qRound(0.299 * qRed(*rgb_pixel) + 0.587 * qGreen(*rgb_pixel) + 0.114 * qBlue(*rgb_pixel));
      int alpha = qAlpha(*rgb_pixel);
      int gray = qRound(255.0 - alpha / 255.0 * (255 - luma));
      *rgb_pixel = qRgba(gray, gray, gray, alpha);
    }
  }
  return image;
}

}  // namespace

QJsonObject McpBridge::shapeToJson(const ShapePtr &shape) {
  QJsonObject obj;
  obj["shape_id"] = registry_.idForShape(shape);
  obj["type"] = shapeTypeString(shape->type());
  obj["bbox_mm"] = bboxMmJson(shape->boundingRect());
  obj["rotation_deg"] = shape->rotation();
  obj["selected"] = shape->selected();
  obj["filled"] = shape->isFilled();
  if (shape->hasLayer()) {
    for (const auto &layer : canvas_->document().layers()) {
      if (layer.get() == shape->layer()) {
        obj["layer_id"] = registry_.idForLayer(layer);
        obj["layer_name"] = layer->name();
        break;
      }
    }
  }
  if (shape->type() == Shape::Type::Text) {
    auto *ts = static_cast<TextShape *>(shape.get());
    obj["text"] = ts->text();
    obj["font_family"] = ts->font().family();
    obj["point_size"] = ts->font().pointSize();
    obj["line_height"] = ts->lineHeight();
  } else if (shape->type() == Shape::Type::Bitmap) {
    auto *bs = static_cast<BitmapShape *>(shape.get());
    obj["image_width_px"] = bs->sourceImage().width();
    obj["image_height_px"] = bs->sourceImage().height();
    obj["gradient"] = bs->gradient();
    obj["thrsh_brightness"] = bs->thrsh_brightness();
    obj["pwm"] = bs->pwm();
  } else if (shape->type() == Shape::Type::Group) {
    auto *gs = static_cast<GroupShape *>(shape.get());
    QJsonArray child_ids;
    for (const auto &child : gs->children()) {
      child_ids.append(registry_.idForShape(child));
    }
    obj["children_ids"] = child_ids;
  }
  return obj;
}

QJsonObject McpBridge::layerToJson(const LayerPtr &layer, bool include_shapes) {
  QJsonObject obj;
  obj["layer_id"] = registry_.idForLayer(layer);
  obj["name"] = layer->name();
  obj["color"] = layer->color().name();
  obj["type"] = layerTypeString(layer->type());
  obj["power"] = layer->power();
  obj["speed"] = layer->speed();
  obj["repeat"] = layer->repeat();
  obj["x_backlash"] = layer->xBacklash();
  obj["visible"] = layer->isVisible();
  obj["locked"] = layer->isLocked();
  obj["fill_interval"] = layer->fillInterval();
  obj["fill_angle"] = layer->fillAngle();
  obj["shape_count"] = layer->children().size();
  if (include_shapes) {
    QJsonArray shapes_arr;
    for (const auto &shape : layer->children()) {
      shapes_arr.append(shapeToJson(shape));
    }
    obj["shapes"] = shapes_arr;
  }
  return obj;
}

QJsonObject McpBridge::handleSystemPing(const QJsonObject &params, int *err_code, QString *err_msg) {
  Q_UNUSED(params);
  Q_UNUSED(err_code);
  Q_UNUSED(err_msg);
  return QJsonObject{
      {"ok", true},
      {"swiftray_version", VERSION_STRING},
      {"bridge_protocol_version", kProtocolVersion},
      {"canvas_ready", canvas_ != nullptr}
  };
}

QJsonObject McpBridge::handleMachineGetInfo(const QJsonObject &params, int *err_code, QString *err_msg) {
  Q_UNUSED(params);
  if (!mainApp) {
    *err_code = -32000;
    *err_msg = QStringLiteral("MainApplication is not initialized");
    return QJsonObject();
  }
  const MachineSettings::MachineParam mp = mainApp->getMachineParam();
  const RotarySettings::RotaryParam rp = mainApp->getRotaryParam();
  const QSize range = mainApp->getWorkingRange();

  return QJsonObject{
      {"machine_index", mainApp->getMachineIndex()},
      {"name", mp.name},
      {"brand", mp.brand},
      {"model", mp.model},
      {"board_type", boardTypeString(mp.board_type)},
      {"origin", originTypeString(mp.origin)},
      {"width_mm", mp.width},
      {"height_mm", mp.height},
      {"working_range_width_mm", range.width()},
      {"working_range_height_mm", range.height()},
      {"travel_speed_mm_s", mainApp->getTravelSpeed()},
      {"is_high_speed_mode", mainApp->isHighSpeedMode()},
      {"start_with_home", mainApp->getStartWithHome()},
      {"job_origin", mainApp->getJobOrigin()},
      {"start_from", mainApp->getStartFrom()},
      {"rotary_mode", mainApp->isRotaryMode()},
      {"rotary_axis", QString(QChar(mainApp->getRotaryAxis()))},
      {"rotary_mirror_mode", mainApp->isMirrorMode()},
      {"rotary_scale", mainApp->getRotaryScale()},
      {"rotary_circumference_mm", mainApp->getRotaryCircumference()},
      {"rotary_name", rp.name}
  };
}

QJsonObject McpBridge::handleMachineGetPresets(const QJsonObject &params, int *err_code, QString *err_msg) {
  Q_UNUSED(params);
  Q_UNUSED(err_code);
  Q_UNUSED(err_msg);
  QJsonArray presets_arr;
  const auto &presets = PresetSettings::getInstance().presets();
  for (int i = 0; i < presets.size(); ++i) {
    const auto &preset = presets.at(i);
    QJsonArray params_arr;
    for (int j = 0; j < preset.params.size(); ++j) {
      const auto &p = preset.params.at(j);
      params_arr.append(QJsonObject{
          {"param_index", j},
          {"name", p.name},
          {"power", p.power},
          {"speed", p.speed},
          {"repeat", p.repeat},
          {"step_height", p.step_height},
          {"target_height", p.target_height},
          {"use_diode", p.use_diode},
          {"use_autofocus", p.use_autofocus}
      });
    }
    presets_arr.append(QJsonObject{
        {"preset_index", i},
        {"name", preset.name},
        {"framing_power", preset.framing_power},
        {"pulse_power", preset.pulse_power},
        {"params", params_arr}
    });
  }
  return QJsonObject{
      {"active_preset_index", mainApp ? mainApp->getPresetIndex() : -1},
      {"active_param_index", mainApp ? mainApp->getParamIndex() : -1},
      {"presets", presets_arr}
  };
}

QJsonObject McpBridge::handleCanvasGetState(const QJsonObject &params, int *err_code, QString *err_msg) {
  Q_UNUSED(params);
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  registry_.pruneExpired();
  Document &doc = canvas_->document();
  QString active_layer_id;
  QString active_layer_name;
  if (!doc.layers().isEmpty() && doc.activeLayer()) {
    active_layer_name = doc.activeLayer()->name();
    for (const auto &l : doc.layers()) {
      if (l.get() == doc.activeLayer()) {
        active_layer_id = registry_.idForLayer(l);
        break;
      }
    }
  }
  QJsonArray layers_arr;
  int total_shapes = 0;
  for (const auto &layer : doc.layers()) {
    total_shapes += layer->children().size();
    layers_arr.append(layerToJson(layer, true));
  }
  return QJsonObject{
      {"width_mm", doc.width() / kUnitsPerMm},
      {"height_mm", doc.height() / kUnitsPerMm},
      {"dpi", doc.settings().dpi},
      {"dpmm", doc.settings().dpmm()},
      {"active_layer_id", active_layer_id},
      {"active_layer_name", active_layer_name},
      {"total_shapes", total_shapes},
      {"layers", layers_arr}
  };
}

QJsonObject McpBridge::handleCanvasRenderPreview(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const double doc_w_mm = std::max(1.0, doc.width() / kUnitsPerMm);
  const double doc_h_mm = std::max(1.0, doc.height() / kUnitsPerMm);
  const bool include_grid = params.value("include_grid").toBool(true);
  int max_size_px = params.value("max_size_px").toInt(1024);
  max_size_px = std::clamp(max_size_px, 128, 2048);

  const double max_mm = std::max(doc_w_mm, doc_h_mm);
  const double px_per_mm = static_cast<double>(max_size_px) / max_mm;
  const int img_w = std::max(1, static_cast<int>(std::round(doc_w_mm * px_per_mm)));
  const int img_h = std::max(1, static_cast<int>(std::round(doc_h_mm * px_per_mm)));

  QImage img(img_w, img_h, QImage::Format_ARGB32);
  img.fill(Qt::white);

  QPainter painter(&img);
  painter.setRenderHint(QPainter::Antialiasing, true);

  if (include_grid) {
    QPen minor_pen(QColor("#EBEBEB"), 1.0);
    QPen major_pen(QColor("#D0D0D0"), 1.2);
    for (int x_mm = 0; x_mm <= static_cast<int>(doc_w_mm); x_mm += 10) {
      painter.setPen((x_mm % 50 == 0) ? major_pen : minor_pen);
      double px = x_mm * px_per_mm;
      painter.drawLine(QPointF(px, 0), QPointF(px, img_h));
    }
    for (int y_mm = 0; y_mm <= static_cast<int>(doc_h_mm); y_mm += 10) {
      painter.setPen((y_mm % 50 == 0) ? major_pen : minor_pen);
      double py = y_mm * px_per_mm;
      painter.drawLine(QPointF(0, py), QPointF(img_w, py));
    }
    painter.setPen(QColor("#666666"));
    QFont label_font("Sans", 9);
    painter.setFont(label_font);
    for (int x_mm = 50; x_mm < static_cast<int>(doc_w_mm); x_mm += 50) {
      painter.drawText(QPointF(x_mm * px_per_mm + 2, 12), QString::number(x_mm));
    }
    for (int y_mm = 50; y_mm < static_cast<int>(doc_h_mm); y_mm += 50) {
      painter.drawText(QPointF(3, y_mm * px_per_mm - 3), QString::number(y_mm));
    }
  }

  painter.save();
  const double scale_per_canvas_unit = px_per_mm / kUnitsPerMm;
  painter.scale(scale_per_canvas_unit, scale_per_canvas_unit);
  doc.paintUnselected(&painter, 1.5);
  doc.paintSelected(&painter, 1.5);
  painter.restore();

  painter.setPen(QPen(QColor("#333333"), 2.0));
  painter.drawRect(QRectF(0.5, 0.5, img_w - 1.0, img_h - 1.0));
  painter.end();

  QByteArray png_bytes;
  QBuffer buffer(&png_bytes);
  buffer.open(QIODevice::WriteOnly);
  if (!img.save(&buffer, "PNG")) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Failed to encode PNG preview");
    return QJsonObject();
  }

  return QJsonObject{
      {"png_base64", QString::fromLatin1(png_bytes.toBase64())},
      {"width_px", img_w},
      {"height_px", img_h},
      {"width_mm", doc_w_mm},
      {"height_mm", doc_h_mm},
      {"scale_px_per_mm", px_per_mm}
  };
}

QJsonObject McpBridge::handleCanvasImportSvgData(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  const QString svg_content = params.value("svg_content").toString();
  if (svg_content.trimmed().isEmpty()) {
    *err_code = -32602;
    *err_msg = QStringLiteral("svg_content must not be empty");
    return QJsonObject();
  }
  MySVG::ReadType read_type;
  if (!parseSvgLayerMode(params.value("layer_mode").toString("by_colors"), &read_type)) {
    *err_code = -32602;
    *err_msg = QStringLiteral("Invalid layer_mode (expected by_layers, by_colors, or single_layer)");
    return QJsonObject();
  }

  qputenv("QT_SVG_ASSUME_TRUSTED_SOURCE", "1");
  QByteArray data = svg_content.toUtf8();
  QBuffer io(&data);
  io.open(QIODevice::ReadOnly);

  Document &doc = canvas_->document();
  QList<LayerPtr> svg_layers;
  MyQSvgHandler handler(&io, &doc, &svg_layers, read_type);
  if (!handler.ok()) {
    *err_code = -32003;
    *err_msg = QStringLiteral("SVG parse failed: ") + handler.errorString();
    delete handler.document();
    return QJsonObject();
  }

  // MyQSvgHandler already adds non-BVG layers to doc; re-route through McpImportLayersCmd for Undo support.
  QList<ShapePtr> all_shapes;
  for (auto &layer : svg_layers) {
    all_shapes.append(layer->children());
    doc.removeLayer(layer);
  }
  doc.execute(std::make_shared<McpCommands::McpImportLayersCmd>(svg_layers, QList<std::pair<Layer *, ShapePtr>>{}, all_shapes));

  QJsonArray imported_layers;
  QJsonArray imported_shapes;
  for (const auto &layer : svg_layers) {
    imported_layers.append(layerToJson(layer, false));
  }
  for (const auto &shape : all_shapes) {
    imported_shapes.append(shapeToJson(shape));
  }
  notifyCanvasChanged();

  return QJsonObject{
      {"imported_layers", imported_layers},
      {"imported_shapes", imported_shapes},
      {"shape_count", all_shapes.size()}
  };
}

QJsonObject McpBridge::handleCanvasImportFile(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  const QString file_path = params.value("file_path").toString();
  if (file_path.isEmpty() || !QFile::exists(file_path)) {
    *err_code = -32602;
    *err_msg = QStringLiteral("File does not exist: ") + file_path;
    return QJsonObject();
  }
  const QString ext = QFileInfo(file_path).suffix().toLower();
  const QString layer_mode = params.value("layer_mode").toString("by_colors");
  Document &doc = canvas_->document();

  if (ext == "svg") {
    QFile file(file_path);
    if (!file.open(QFile::ReadOnly)) {
      *err_code = -32003;
      *err_msg = QStringLiteral("Failed to open SVG file");
      return QJsonObject();
    }
    QJsonObject sub_params{
        {"svg_content", QString::fromUtf8(file.readAll())},
        {"layer_mode", layer_mode}
    };
    return handleCanvasImportSvgData(sub_params, err_code, err_msg);
  }

  if (ext == "pdf" || ext == "ai") {
    QTemporaryDir dir;
    if (!dir.isValid()) {
      *err_code = -32000;
      *err_msg = QStringLiteral("Failed to create temporary directory for PDF conversion");
      return QJsonObject();
    }
    QString temp_svg = dir.filePath("converted.svg");
    Parser::PDF2SVG pdf_converter;
    pdf_converter.convertPDFFile(file_path, temp_svg);
    QFile file(temp_svg);
    if (!file.open(QFile::ReadOnly)) {
      *err_code = -32003;
      *err_msg = QStringLiteral("Failed to convert PDF/AI to SVG");
      return QJsonObject();
    }
    QJsonObject sub_params{
        {"svg_content", QString::fromUtf8(file.readAll())},
        {"layer_mode", layer_mode}
    };
    return handleCanvasImportSvgData(sub_params, err_code, err_msg);
  }

  if (ext == "dxf") {
    DXFReader::ReadType read_type;
    if (!parseDxfLayerMode(layer_mode, &read_type)) {
      *err_code = -32602;
      *err_msg = QStringLiteral("Invalid layer_mode");
      return QJsonObject();
    }
    DXFReader reader;
    QList<LayerPtr> dxf_layers;
    reader.openFile(file_path, dxf_layers, read_type);
    QList<ShapePtr> all_shapes;
    for (const auto &layer : dxf_layers) {
      all_shapes.append(layer->children());
    }
    doc.execute(std::make_shared<McpCommands::McpImportLayersCmd>(dxf_layers, QList<std::pair<Layer *, ShapePtr>>{}, all_shapes));

    QJsonArray imported_layers;
    QJsonArray imported_shapes;
    for (const auto &layer : dxf_layers) {
      imported_layers.append(layerToJson(layer, false));
    }
    for (const auto &shape : all_shapes) {
      imported_shapes.append(shapeToJson(shape));
    }
    notifyCanvasChanged();
    return QJsonObject{
        {"imported_layers", imported_layers},
        {"imported_shapes", imported_shapes},
        {"shape_count", all_shapes.size()}
    };
  }

  if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp") {
    QImage image;
    if (!image.load(file_path)) {
      *err_code = -32003;
      *err_msg = QStringLiteral("Failed to decode image file");
      return QJsonObject();
    }
    image = toGrayscaleArgb32(image);
    ShapePtr new_shape = std::make_shared<BitmapShape>(image);
    qreal scale = std::min(1.0, std::min(doc.height() / image.height(), doc.width() / image.width()));
    doc.execute(
        Commands::SetTransform(new_shape.get(), QTransform().scale(scale, scale)),
        Commands::AddShape(doc.activeLayer(), new_shape),
        Commands::Select(&doc, {new_shape}));
    notifyCanvasChanged();
    return QJsonObject{
        {"imported_layers", QJsonArray{}},
        {"imported_shapes", QJsonArray{shapeToJson(new_shape)}},
        {"shape_count", 1}
    };
  }

  *err_code = -32602;
  *err_msg = QStringLiteral("Unsupported file extension: ") + ext;
  return QJsonObject();
}

QJsonObject McpBridge::handleCanvasAddText(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  const QString text = params.value("text").toString();
  if (text.isEmpty()) {
    *err_code = -32602;
    *err_msg = QStringLiteral("text must not be empty");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  Layer *target_layer = doc.activeLayer();
  if (params.contains("layer_id") && !params.value("layer_id").toString().isEmpty()) {
    LayerPtr lp = registry_.layerForId(doc, params.value("layer_id").toString());
    if (!lp) {
      *err_code = -32001;
      *err_msg = QStringLiteral("Layer not found");
      return QJsonObject();
    }
    target_layer = lp.get();
  }
  if (!target_layer || target_layer->isLocked()) {
    *err_code = -32002;
    *err_msg = QStringLiteral("Target layer is missing or locked");
    return QJsonObject();
  }

  const QString font_family = params.value("font_family").toString(FONT_TYPE);
  const int point_size = std::max(4, params.value("point_size").toInt(72));
  const double line_height = params.value("line_height").toDouble(LINE_HEIGHT);
  const double x_mm = params.value("x_mm").toDouble(0.0);
  const double y_mm = params.value("y_mm").toDouble(0.0);

  QFont font(font_family, point_size);
  auto text_shape = std::make_shared<TextShape>(text, font, line_height);
  text_shape->setEditing(false);
  const QRectF bbox = text_shape->boundingRect();
  const qreal target_x = x_mm * kUnitsPerMm;
  const qreal target_y = y_mm * kUnitsPerMm;
  text_shape->setTransform(QTransform().translate(target_x - bbox.left(), target_y - bbox.top()));

  doc.execute(
      Commands::AddShape(target_layer, text_shape),
      Commands::Select(&doc, {text_shape}));
  notifyCanvasChanged();

  return shapeToJson(text_shape);
}

QJsonObject McpBridge::handleCanvasAddPrimitive(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  Layer *target_layer = doc.activeLayer();
  if (params.contains("layer_id") && !params.value("layer_id").toString().isEmpty()) {
    LayerPtr lp = registry_.layerForId(doc, params.value("layer_id").toString());
    if (!lp) {
      *err_code = -32001;
      *err_msg = QStringLiteral("Layer not found");
      return QJsonObject();
    }
    target_layer = lp.get();
  }
  if (!target_layer || target_layer->isLocked()) {
    *err_code = -32002;
    *err_msg = QStringLiteral("Target layer is missing or locked");
    return QJsonObject();
  }

  const QString kind = params.value("kind").toString().toLower();
  const double x_mm = params.value("x_mm").toDouble(10.0);
  const double y_mm = params.value("y_mm").toDouble(10.0);
  const double w_mm = params.value("width_mm").toDouble(50.0);
  const double h_mm = params.value("height_mm").toDouble(50.0);

  QPainterPath path;
  if (kind == "rect") {
    if (w_mm <= 0 || h_mm <= 0) {
      *err_code = -32602;
      *err_msg = QStringLiteral("width_mm and height_mm must be > 0");
      return QJsonObject();
    }
    const double corner_mm = std::max(0.0, params.value("corner_radius_mm").toDouble(0.0));
    if (corner_mm > 0) {
      path.addRoundedRect(x_mm * kUnitsPerMm, y_mm * kUnitsPerMm, w_mm * kUnitsPerMm, h_mm * kUnitsPerMm,
                          corner_mm * kUnitsPerMm, corner_mm * kUnitsPerMm);
    } else {
      path.addRect(x_mm * kUnitsPerMm, y_mm * kUnitsPerMm, w_mm * kUnitsPerMm, h_mm * kUnitsPerMm);
    }
  } else if (kind == "circle") {
    const double r_mm = params.contains("radius_mm") ? params.value("radius_mm").toDouble(25.0) : (w_mm / 2.0);
    if (r_mm <= 0) {
      *err_code = -32602;
      *err_msg = QStringLiteral("radius_mm must be > 0");
      return QJsonObject();
    }
    path.addEllipse(QRectF(x_mm * kUnitsPerMm, y_mm * kUnitsPerMm, r_mm * 2.0 * kUnitsPerMm, r_mm * 2.0 * kUnitsPerMm));
  } else if (kind == "ellipse") {
    if (w_mm <= 0 || h_mm <= 0) {
      *err_code = -32602;
      *err_msg = QStringLiteral("width_mm and height_mm must be > 0");
      return QJsonObject();
    }
    path.addEllipse(QRectF(x_mm * kUnitsPerMm, y_mm * kUnitsPerMm, w_mm * kUnitsPerMm, h_mm * kUnitsPerMm));
  } else if (kind == "line") {
    const double x2_mm = params.value("x2_mm").toDouble(x_mm + w_mm);
    const double y2_mm = params.value("y2_mm").toDouble(y_mm + h_mm);
    path.moveTo(x_mm * kUnitsPerMm, y_mm * kUnitsPerMm);
    path.lineTo(x2_mm * kUnitsPerMm, y2_mm * kUnitsPerMm);
  } else if (kind == "polygon") {
    const int sides = std::clamp(params.value("sides").toInt(6), 3, 64);
    const double r_mm = params.contains("radius_mm") ? params.value("radius_mm").toDouble(25.0) : (std::min(w_mm, h_mm) / 2.0);
    if (r_mm <= 0) {
      *err_code = -32602;
      *err_msg = QStringLiteral("radius_mm must be > 0");
      return QJsonObject();
    }
    const double cx = (x_mm + r_mm) * kUnitsPerMm;
    const double cy = (y_mm + r_mm) * kUnitsPerMm;
    const double r = r_mm * kUnitsPerMm;
    QPolygonF poly;
    for (int i = 0; i < sides; ++i) {
      const double angle = -M_PI / 2.0 + (2.0 * M_PI * i) / sides;
      poly << QPointF(cx + r * std::cos(angle), cy + r * std::sin(angle));
    }
    path.addPolygon(poly);
    path.closeSubpath();
  } else {
    *err_code = -32602;
    *err_msg = QStringLiteral("Unsupported primitive kind: ") + kind;
    return QJsonObject();
  }

  auto shape = std::make_shared<PathShape>(path);
  doc.execute(
      Commands::AddShape(target_layer, shape),
      Commands::Select(&doc, {shape}));
  notifyCanvasChanged();

  return shapeToJson(shape);
}

QJsonObject McpBridge::handleCanvasTransformShapes(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QJsonArray ids = params.value("shape_ids").toArray();
  if (ids.isEmpty()) {
    *err_code = -32602;
    *err_msg = QStringLiteral("shape_ids must not be empty");
    return QJsonObject();
  }

  QList<ShapePtr> targets;
  for (const auto &v : ids) {
    ShapePtr s = registry_.shapeForId(doc, v.toString());
    if (!s) {
      *err_code = -32001;
      *err_msg = QStringLiteral("Shape not found: ") + v.toString();
      return QJsonObject();
    }
    if (s->isLayerLocked()) {
      *err_code = -32002;
      *err_msg = QStringLiteral("Cannot transform shape on a locked layer");
      return QJsonObject();
    }
    targets.append(s);
  }

  const bool has_x = params.contains("x_mm") && !params.value("x_mm").isNull();
  const bool has_y = params.contains("y_mm") && !params.value("y_mm").isNull();
  const bool has_w = params.contains("width_mm") && !params.value("width_mm").isNull();
  const bool has_h = params.contains("height_mm") && !params.value("height_mm").isNull();
  const bool has_r = params.contains("rotation_deg") && !params.value("rotation_deg").isNull();
  const bool keep_aspect = params.value("keep_aspect").toBool(true);
  const double dx_units = params.value("dx_mm").toDouble(0.0) * kUnitsPerMm;
  const double dy_units = params.value("dy_mm").toDouble(0.0) * kUnitsPerMm;

  auto joined = Commands::Joined();
  for (const auto &s : targets) {
    QTransform t = s->transform();
    const QRectF bbox = s->boundingRect();

    if (has_w || has_h) {
      double sx = (has_w && bbox.width() > 1e-6) ? (params.value("width_mm").toDouble() * kUnitsPerMm / bbox.width()) : 1.0;
      double sy = (has_h && bbox.height() > 1e-6) ? (params.value("height_mm").toDouble() * kUnitsPerMm / bbox.height()) : 1.0;
      if (keep_aspect) {
        if (has_w && !has_h) sy = sx;
        else if (has_h && !has_w) sx = sy;
      }
      const QPointF c = bbox.center();
      t = t * QTransform().translate(c.x(), c.y()).scale(sx, sy).translate(-c.x(), -c.y());
    }

    if (has_r) {
      const double target_deg = params.value("rotation_deg").toDouble();
      const double delta_deg = target_deg - s->rotation();
      const QPointF c = t.map(QRectF(bbox)).boundingRect().center();
      t = t * QTransform().translate(c.x(), c.y()).rotate(delta_deg).translate(-c.x(), -c.y());
      joined << Commands::SetRotation(s.get(), target_deg);
    }

    // Compute exact post-scale/rotate bounding box on the shape before adding translation
    const QTransform orig_t = s->transform();
    s->setTransform(t);
    const QRectF new_bbox = s->boundingRect();
    s->setTransform(orig_t);
    double move_x = dx_units;
    double move_y = dy_units;
    if (has_x) {
      move_x = params.value("x_mm").toDouble() * kUnitsPerMm - new_bbox.left();
    }
    if (has_y) {
      move_y = params.value("y_mm").toDouble() * kUnitsPerMm - new_bbox.top();
    }
    if (std::abs(move_x) > 1e-9 || std::abs(move_y) > 1e-9) {
      t = t * QTransform().translate(move_x, move_y);
    }

    joined << Commands::SetTransform(s.get(), t);
  }

  doc.execute(joined);
  notifyCanvasChanged();

  QJsonArray updated;
  for (const auto &s : targets) {
    updated.append(shapeToJson(s));
  }
  return QJsonObject{{"shapes", updated}};
}

QJsonObject McpBridge::handleCanvasAlignShapes(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QJsonArray ids = params.value("shape_ids").toArray();
  if (ids.isEmpty()) {
    *err_code = -32602;
    *err_msg = QStringLiteral("shape_ids must not be empty");
    return QJsonObject();
  }
  QList<ShapePtr> targets;
  for (const auto &v : ids) {
    ShapePtr s = registry_.shapeForId(doc, v.toString());
    if (!s) {
      *err_code = -32001;
      *err_msg = QStringLiteral("Shape not found: ") + v.toString();
      return QJsonObject();
    }
    if (s->isLayerLocked()) {
      *err_code = -32002;
      *err_msg = QStringLiteral("Cannot align/flip shape on a locked layer");
      return QJsonObject();
    }
    targets.append(s);
  }

  const QString action = params.value("action").toString().toLower();
  doc.setSelections(targets);

  if (action == "left") canvas_->editAlignHLeft();
  else if (action == "h_center") canvas_->editAlignHCenter();
  else if (action == "right") canvas_->editAlignHRight();
  else if (action == "top") canvas_->editAlignVTop();
  else if (action == "v_center") canvas_->editAlignVCenter();
  else if (action == "bottom") canvas_->editAlignVBottom();
  else if (action == "h_flip") canvas_->editHFlip();
  else if (action == "v_flip") canvas_->editVFlip();
  else {
    *err_code = -32602;
    *err_msg = QStringLiteral("Invalid align action: ") + action;
    return QJsonObject();
  }

  notifyCanvasChanged();
  QJsonArray updated;
  for (const auto &s : targets) {
    updated.append(shapeToJson(s));
  }
  return QJsonObject{{"shapes", updated}};
}

QJsonObject McpBridge::handleCanvasGroupShapes(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QJsonArray ids = params.value("shape_ids").toArray();
  if (ids.size() < 2) {
    *err_code = -32602;
    *err_msg = QStringLiteral("At least 2 shape_ids are required to group");
    return QJsonObject();
  }
  QList<ShapePtr> targets;
  for (const auto &v : ids) {
    ShapePtr s = registry_.shapeForId(doc, v.toString());
    if (!s) {
      *err_code = -32001;
      *err_msg = QStringLiteral("Shape not found: ") + v.toString();
      return QJsonObject();
    }
    targets.append(s);
  }
  doc.setSelections(targets);
  canvas_->editGroup();
  notifyCanvasChanged();
  QJsonArray res;
  for (const auto &s : doc.selections()) {
    res.append(shapeToJson(s));
  }
  return QJsonObject{{"shapes", res}};
}

QJsonObject McpBridge::handleCanvasUngroupShapes(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QJsonArray ids = params.value("shape_ids").toArray();
  QList<ShapePtr> targets;
  for (const auto &v : ids) {
    ShapePtr s = registry_.shapeForId(doc, v.toString());
    if (!s) {
      *err_code = -32001;
      *err_msg = QStringLiteral("Shape not found: ") + v.toString();
      return QJsonObject();
    }
    if (s->type() != Shape::Type::Group) {
      *err_code = -32602;
      *err_msg = QStringLiteral("Shape is not a group: ") + v.toString();
      return QJsonObject();
    }
    targets.append(s);
  }
  if (targets.isEmpty()) {
    *err_code = -32602;
    *err_msg = QStringLiteral("shape_ids must not be empty");
    return QJsonObject();
  }
  doc.setSelections(targets);
  canvas_->editUngroup();
  notifyCanvasChanged();
  QJsonArray res;
  for (const auto &s : doc.selections()) {
    res.append(shapeToJson(s));
  }
  return QJsonObject{{"shapes", res}};
}

QJsonObject McpBridge::handleCanvasDeleteShapes(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QJsonArray ids = params.value("shape_ids").toArray();
  QList<ShapePtr> targets;
  for (const auto &v : ids) {
    ShapePtr s = registry_.shapeForId(doc, v.toString());
    if (!s) {
      *err_code = -32001;
      *err_msg = QStringLiteral("Shape not found: ") + v.toString();
      return QJsonObject();
    }
    if (s->isLayerLocked()) {
      *err_code = -32002;
      *err_msg = QStringLiteral("Cannot delete shape on a locked layer");
      return QJsonObject();
    }
    targets.append(s);
  }
  if (targets.isEmpty()) {
    return QJsonObject{{"deleted_count", 0}};
  }
  doc.execute(
      Commands::Select(&doc, {}),
      Commands::RemoveShapes(targets));
  notifyCanvasChanged();
  return QJsonObject{{"deleted_count", targets.size()}};
}

QJsonObject McpBridge::handleCanvasClear(const QJsonObject &params, int *err_code, QString *err_msg) {
  Q_UNUSED(params);
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  QList<ShapePtr> all_shapes;
  for (const auto &layer : doc.layers()) {
    all_shapes.append(layer->children());
  }
  if (!all_shapes.isEmpty()) {
    doc.execute(
        Commands::Select(&doc, {}),
        Commands::RemoveShapes(all_shapes));
    notifyCanvasChanged();
  }
  return QJsonObject{{"deleted_count", all_shapes.size()}};
}

QJsonObject McpBridge::handleCanvasImageTrace(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QString shape_id = params.value("shape_id").toString();
  ShapePtr shape = registry_.shapeForId(doc, shape_id);
  if (!shape || shape->type() != Shape::Type::Bitmap) {
    *err_code = -32001;
    *err_msg = QStringLiteral("Bitmap shape not found: ") + shape_id;
    return QJsonObject();
  }
  auto *bitmap = static_cast<BitmapShape *>(shape.get());
  const int cutoff = std::clamp(params.value("cutoff").toInt(0), 0, 255);
  const int threshold = std::clamp(params.value("threshold").toInt(128), cutoff, 255);
  const int ignore_area = std::max(0, params.value("ignore_area").toInt(2));
  const double smoothness = std::max(0.0, params.value("smoothness").toDouble(1.0));
  const double optimize = std::max(0.0, params.value("optimize").toDouble(0.2));
  const bool delete_original = params.value("delete_original").toBool(false);

  QxPotrace potrace;
  if (!potrace.trace(bitmap->sourceImage(), cutoff, threshold, ignore_area, smoothness, optimize)) {
    *err_code = -32000;
    *err_msg = QStringLiteral("QxPotrace trace failed");
    return QJsonObject();
  }
  QPainterPath traced_path = potrace.getContours();
  auto new_shape = std::make_shared<PathShape>(traced_path);
  new_shape->applyTransform(bitmap->transform());
  Layer *target_layer = bitmap->hasLayer() ? bitmap->layer() : doc.activeLayer();

  if (delete_original) {
    doc.execute(
        Commands::AddShape(target_layer, new_shape),
        Commands::Select(&doc, {new_shape}),
        Commands::RemoveShape(shape));
  } else {
    doc.execute(
        Commands::AddShape(target_layer, new_shape),
        Commands::Select(&doc, {new_shape}));
  }
  notifyCanvasChanged();

  QJsonObject result = shapeToJson(new_shape);
  result["element_count"] = traced_path.elementCount();
  return result;
}

QJsonObject McpBridge::handleCanvasImageProcess(const QJsonObject &params, int *err_code, QString *err_msg) {
  if (!canvas_) {
    *err_code = -32000;
    *err_msg = QStringLiteral("Canvas is not ready");
    return QJsonObject();
  }
  Document &doc = canvas_->document();
  const QString shape_id = params.value("shape_id").toString();
  ShapePtr shape = registry_.shapeForId(doc, shape_id);
  if (!shape || shape->type() != Shape::Type::Bitmap) {
    *err_code = -32001;
    *err_msg = QStringLiteral("Bitmap shape not found: ") + shape_id;
    return QJsonObject();
  }
  if (shape->isLayerLocked()) {
    *err_code = -32002;
    *err_msg = QStringLiteral("Bitmap layer is locked");
    return QJsonObject();
  }
  auto *bitmap = static_cast<BitmapShape *>(shape.get());
  Layer *target_layer = bitmap->hasLayer() ? bitmap->layer() : doc.activeLayer();
  const QString op = params.value("operation").toString().toLower();

  if (op == "invert") {
    ShapePtr inverted = shape->clone();
    static_cast<BitmapShape *>(inverted.get())->invertPixels();
    doc.execute(
        Commands::Select(&doc, {}),
        Commands::RemoveShape(target_layer, shape),
        Commands::AddShape(target_layer, inverted),
        Commands::Select(&doc, {inverted}));
    notifyCanvasChanged();
    return shapeToJson(inverted);
  }
  if (op == "sharpen") {
    const int sharpness = std::clamp(params.value("sharpness").toInt(2), 0, 20);
    const int radius = std::clamp(params.value("radius").toInt(2), 0, 20);
    QImage out_img = ImageSharpenDialog::sharpenGrayscale(bitmap->sourceImage(), sharpness, radius);
    if (out_img.isNull()) {
      *err_code = -32000;
      *err_msg = QStringLiteral("Failed to sharpen bitmap");
      return QJsonObject();
    }
    auto sharpened = std::make_shared<BitmapShape>(out_img);
    sharpened->applyTransform(bitmap->transform());
    doc.execute(
        Commands::AddShape(target_layer, sharpened),
        Commands::Select(&doc, {sharpened}),
        Commands::RemoveShape(shape));
    notifyCanvasChanged();
    return shapeToJson(sharpened);
  }
  if (op == "set_dither") {
    if (params.contains("gradient")) {
      bitmap->setGradient(params.value("gradient").toBool());
    }
    if (params.contains("threshold")) {
      bitmap->setThrshBrightness(std::clamp(params.value("threshold").toInt(128), 0, 255));
    }
    if (params.contains("pwm")) {
      bitmap->setPwm(params.value("pwm").toBool());
    }
    notifyCanvasChanged();
    return shapeToJson(shape);
  }

  *err_code = -32602;
  *err_msg = QStringLiteral("Unsupported bitmap operation: ") + op;
  return QJsonObject();
}

QJsonObject McpBridge::handleCanvasUndo(const QJsonObject &params, int *err_code, QString *err_msg) {
  Q_UNUSED(err_code);
  Q_UNUSED(err_msg);
  if (!canvas_) {
    return QJsonObject{{"steps_executed", 0}};
  }
  const int steps = std::clamp(params.value("steps").toInt(1), 1, 50);
  for (int i = 0; i < steps; ++i) {
    canvas_->editUndo();
  }
  notifyCanvasChanged();
  return QJsonObject{{"steps_executed", steps}};
}

QJsonObject McpBridge::handleCanvasRedo(const QJsonObject &params, int *err_code, QString *err_msg) {
  Q_UNUSED(err_code);
  Q_UNUSED(err_msg);
  if (!canvas_) {
    return QJsonObject{{"steps_executed", 0}};
  }
  const int steps = std::clamp(params.value("steps").toInt(1), 1, 50);
  for (int i = 0; i < steps; ++i) {
    canvas_->editRedo();
  }
  notifyCanvasChanged();
  return QJsonObject{{"steps_executed", steps}};
}
