#include <mcp/mcp-id-registry.h>
#include <QUuid>
#include <document.h>
#include <shape/group-shape.h>

namespace {

QString generateShortId(const QString &prefix) {
  QString raw = QUuid::createUuid().toString(QUuid::Id128);
  return prefix + "_" + raw.left(12);
}

ShapePtr findShapeRecursive(const QList<ShapePtr> &shapes, const Shape *target) {
  for (const auto &s : shapes) {
    if (s.get() == target) {
      return s;
    }
    if (s->type() == Shape::Type::Group) {
      auto *grp = static_cast<const GroupShape *>(s.get());
      ShapePtr nested = findShapeRecursive(grp->children(), target);
      if (nested) {
        return nested;
      }
    }
  }
  return nullptr;
}

bool shapeInDocument(const Document &doc, const Shape *target) {
  for (const auto &layer : doc.layers()) {
    if (findShapeRecursive(layer->children(), target)) {
      return true;
    }
  }
  return false;
}

bool layerInDocument(const Document &doc, const Layer *target) {
  for (const auto &layer : doc.layers()) {
    if (layer.get() == target) {
      return true;
    }
  }
  return false;
}

}  // namespace

QString McpIdRegistry::idForShape(const ShapePtr &shape) {
  if (!shape) {
    return QString();
  }
  auto it = id_by_shape_.find(shape.get());
  if (it != id_by_shape_.end()) {
    auto existing = shape_by_id_.value(it.value()).lock();
    if (existing.get() == shape.get()) {
      return it.value();
    }
    shape_by_id_.remove(it.value());
    id_by_shape_.erase(it);
  }
  QString id = generateShortId("shp");
  shape_by_id_.insert(id, shape);
  id_by_shape_.insert(shape.get(), id);
  return id;
}

ShapePtr McpIdRegistry::shapeForId(const Document &doc, const QString &id) {
  auto it = shape_by_id_.find(id);
  if (it == shape_by_id_.end()) {
    return nullptr;
  }
  ShapePtr ptr = it.value().lock();
  if (!ptr || !shapeInDocument(doc, ptr.get())) {
    if (ptr) {
      id_by_shape_.remove(ptr.get());
    }
    shape_by_id_.erase(it);
    return nullptr;
  }
  return ptr;
}

QString McpIdRegistry::idForLayer(const LayerPtr &layer) {
  if (!layer) {
    return QString();
  }
  auto it = id_by_layer_.find(layer.get());
  if (it != id_by_layer_.end()) {
    auto existing = layer_by_id_.value(it.value()).lock();
    if (existing.get() == layer.get()) {
      return it.value();
    }
    layer_by_id_.remove(it.value());
    id_by_layer_.erase(it);
  }
  QString id = generateShortId("lyr");
  layer_by_id_.insert(id, layer);
  id_by_layer_.insert(layer.get(), id);
  return id;
}

LayerPtr McpIdRegistry::layerForId(const Document &doc, const QString &id) {
  auto it = layer_by_id_.find(id);
  if (it == layer_by_id_.end()) {
    return nullptr;
  }
  LayerPtr ptr = it.value().lock();
  if (!ptr || !layerInDocument(doc, ptr.get())) {
    if (ptr) {
      id_by_layer_.remove(ptr.get());
    }
    layer_by_id_.erase(it);
    return nullptr;
  }
  return ptr;
}

void McpIdRegistry::pruneExpired() {
  for (auto it = shape_by_id_.begin(); it != shape_by_id_.end();) {
    if (it.value().expired()) {
      it = shape_by_id_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = id_by_shape_.begin(); it != id_by_shape_.end();) {
    if (!shape_by_id_.contains(it.value())) {
      it = id_by_shape_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = layer_by_id_.begin(); it != layer_by_id_.end();) {
    if (it.value().expired()) {
      it = layer_by_id_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = id_by_layer_.begin(); it != id_by_layer_.end();) {
    if (!layer_by_id_.contains(it.value())) {
      it = id_by_layer_.erase(it);
    } else {
      ++it;
    }
  }
}

void McpIdRegistry::clear() {
  shape_by_id_.clear();
  id_by_shape_.clear();
  layer_by_id_.clear();
  id_by_layer_.clear();
}
