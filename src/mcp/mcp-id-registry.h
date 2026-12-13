#pragma once

#include <QHash>
#include <QString>
#include <layer.h>
#include <shape/shape.h>

class Document;

class McpIdRegistry {
public:
  QString idForShape(const ShapePtr &shape);
  ShapePtr shapeForId(const Document &doc, const QString &id);

  QString idForLayer(const LayerPtr &layer);
  LayerPtr layerForId(const Document &doc, const QString &id);

  void pruneExpired();
  void clear();

private:
  QHash<QString, std::weak_ptr<Shape>> shape_by_id_;
  QHash<const Shape *, QString> id_by_shape_;

  QHash<QString, std::weak_ptr<Layer>> layer_by_id_;
  QHash<const Layer *, QString> id_by_layer_;
};
