#include <mcp/mcp-commands.h>
#include <document.h>

namespace McpCommands {

LayerSnapshot LayerSnapshot::capture(const Layer &layer) {
  LayerSnapshot snap;
  snap.name = layer.name();
  snap.color = layer.color();
  snap.type = layer.type();
  snap.visible = layer.isVisible();
  snap.locked = layer.isLocked();
  snap.params.strength = layer.power();
  snap.params.speed = layer.speed();
  snap.params.repeat = layer.repeat();
  snap.params.backlash = layer.xBacklash();
  snap.params.frequency = layer.frequency();
  snap.params.pulse_width = layer.pulseWidth();
  snap.params.fill_interval = layer.fillInterval();
  snap.params.fill_angle = layer.fillAngle();
  return snap;
}

void LayerSnapshot::applyTo(Layer &layer) const {
  layer.setName(name);
  layer.setColor(color);
  layer.setType(type);
  layer.setVisible(visible);
  layer.setLocked(locked);
  layer.setParameters(params);
}

McpLayerPropsCmd::McpLayerPropsCmd(const LayerPtr &layer, const LayerSnapshot &after)
    : layer_(layer),
      before_(LayerSnapshot::capture(*layer)),
      after_(after) {}

void McpLayerPropsCmd::undo(Document *doc) {
  Q_UNUSED(doc);
  if (layer_) {
    after_ = LayerSnapshot::capture(*layer_);
    before_.applyTo(*layer_);
  }
}

void McpLayerPropsCmd::redo(Document *doc) {
  Q_UNUSED(doc);
  if (layer_) {
    after_.applyTo(*layer_);
  }
}

McpMoveShapeLayerCmd::McpMoveShapeLayerCmd(const ShapePtr &shape, Layer *target_layer)
    : shape_(shape),
      from_layer_(shape->hasLayer() ? shape->layer() : nullptr),
      to_layer_(target_layer) {}

void McpMoveShapeLayerCmd::undo(Document *doc) {
  Q_UNUSED(doc);
  if (shape_ && to_layer_ && from_layer_) {
    to_layer_->removeShape(shape_);
    from_layer_->addShape(shape_);
  }
}

void McpMoveShapeLayerCmd::redo(Document *doc) {
  Q_UNUSED(doc);
  if (shape_ && to_layer_ && from_layer_) {
    from_layer_->removeShape(shape_);
    to_layer_->addShape(shape_);
  }
}

McpImportLayersCmd::McpImportLayersCmd(const QList<LayerPtr> &new_layers,
                                       const QList<std::pair<Layer *, ShapePtr>> &appended_shapes,
                                       const QList<ShapePtr> &new_selections)
    : new_layers_(new_layers),
      appended_shapes_(appended_shapes),
      new_selections_(new_selections) {}

void McpImportLayersCmd::undo(Document *doc) {
  if (!doc) {
    return;
  }
  doc->setSelections(old_selections_);
  for (const auto &pair : appended_shapes_) {
    if (pair.first && pair.second) {
      pair.first->removeShape(pair.second);
    }
  }
  for (auto layer : new_layers_) {
    if (layer) {
      doc->removeLayer(layer);
    }
  }
  if (!doc->layers().isEmpty()) {
    if (!old_active_layer_name_.isEmpty()) {
      doc->setActiveLayer(old_active_layer_name_);
    } else {
      LayerPtr last = doc->layers().last();
      doc->setActiveLayer(last);
    }
  }
}

void McpImportLayersCmd::redo(Document *doc) {
  if (!doc) {
    return;
  }
  if (!captured_old_selections_) {
    old_selections_ = doc->selections();
    if (!doc->layers().isEmpty() && doc->activeLayer()) {
      old_active_layer_name_ = doc->activeLayer()->name();
    }
    captured_old_selections_ = true;
  }
  for (auto layer : new_layers_) {
    if (layer) {
      doc->addLayer(layer);
    }
  }
  for (const auto &pair : appended_shapes_) {
    if (pair.first && pair.second) {
      pair.first->addShape(pair.second);
    }
  }
  doc->setSelections(new_selections_);
}

McpSetDocSettingsCmd::McpSetDocSettingsCmd(double new_dpi)
    : new_dpi_(new_dpi) {}

void McpSetDocSettingsCmd::undo(Document *doc) {
  if (doc) {
    doc->settings().dpi = static_cast<float>(old_dpi_);
  }
}

void McpSetDocSettingsCmd::redo(Document *doc) {
  if (doc) {
    if (!captured_) {
      old_dpi_ = doc->settings().dpi;
      captured_ = true;
    }
    doc->settings().dpi = static_cast<float>(new_dpi_);
  }
}

}  // namespace McpCommands
