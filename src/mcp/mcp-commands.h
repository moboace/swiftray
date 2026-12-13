#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <command.h>
#include <layer.h>
#include <meta/layer-parameters.h>
#include <shape/shape.h>

namespace McpCommands {

struct LayerSnapshot {
  QString name;
  QColor color;
  Layer::Type type = Layer::Type::Line;
  bool visible = true;
  bool locked = false;
  LayerParameters params;

  static LayerSnapshot capture(const Layer &layer);
  void applyTo(Layer &layer) const;
};

class McpLayerPropsCmd : public Commands::BaseCmd {
public:
  McpLayerPropsCmd(const LayerPtr &layer, const LayerSnapshot &after);

  void undo(Document *doc) override;
  void redo(Document *doc) override;

private:
  LayerPtr layer_;
  LayerSnapshot before_;
  LayerSnapshot after_;
};

class McpMoveShapeLayerCmd : public Commands::BaseCmd {
public:
  McpMoveShapeLayerCmd(const ShapePtr &shape, Layer *target_layer);

  void undo(Document *doc) override;
  void redo(Document *doc) override;

private:
  ShapePtr shape_;
  Layer *from_layer_;
  Layer *to_layer_;
};

class McpImportLayersCmd : public Commands::BaseCmd {
public:
  McpImportLayersCmd(const QList<LayerPtr> &new_layers,
                     const QList<std::pair<Layer *, ShapePtr>> &appended_shapes,
                     const QList<ShapePtr> &new_selections);

  void undo(Document *doc) override;
  void redo(Document *doc) override;

private:
  QList<LayerPtr> new_layers_;
  QList<std::pair<Layer *, ShapePtr>> appended_shapes_;
  QList<ShapePtr> old_selections_;
  QList<ShapePtr> new_selections_;
  QString old_active_layer_name_;
  bool captured_old_selections_ = false;
};

class McpSetDocSettingsCmd : public Commands::BaseCmd {
public:
  McpSetDocSettingsCmd(double new_dpi);

  void undo(Document *doc) override;
  void redo(Document *doc) override;

private:
  double old_dpi_ = 250.0;
  double new_dpi_ = 250.0;
  bool captured_ = false;
};

}  // namespace McpCommands
