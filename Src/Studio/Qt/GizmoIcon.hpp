#pragma once

#include "Core/Project.hpp"

#include <QIcon>
#include <QPainter>
#include <QPixmap>

#include <array>
#include <algorithm>
#include <string_view>

namespace cn::studio::qt {

inline constexpr std::array<std::string_view,9> gizmoIcons{
    "circle","square","diamond","triangle","pin","flag","cross","star","camera"
};

inline std::string objectGizmo(const Json& node) {
    return node.value("editorIcon",hasCameraComponent(node)?std::string{"camera"}:std::string{});
}

inline QIcon gizmoIcon(std::string_view id) {
    if (std::ranges::find(gizmoIcons,id)==gizmoIcons.end()) return {};
    QPixmap image(40,40);
    image.setDevicePixelRatio(2);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor("#172333"),2));
    painter.setBrush(QColor("#9FD0F7"));
    if (id=="circle") painter.drawEllipse(QRectF(3,3,14,14));
    else if (id=="square") painter.drawRoundedRect(QRectF(3,3,14,14),2,2);
    else if (id=="diamond") painter.drawPolygon(QPolygonF{{10,2},{18,10},{10,18},{2,10}});
    else if (id=="triangle") painter.drawPolygon(QPolygonF{{10,2},{18,17},{2,17}});
    else if (id=="pin") {
        painter.drawPolygon(QPolygonF{{4,8},{16,8},{10,18}});
        painter.drawEllipse(QRectF(4,2,12,12));
    } else if (id=="flag") {
        painter.drawLine(QPointF(4,3),QPointF(4,18));
        painter.drawPolygon(QPolygonF{{4,3},{17,3},{14,8},{17,12},{4,12}});
    } else if (id=="camera") {
        painter.drawPolygon(QPolygonF{{12,8},{18,5},{18,15},{12,12}});
        painter.drawRoundedRect(QRectF(2,5,12,10),2,2);
        painter.setBrush(QColor("#315273"));
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(QRectF(6,8,4,4));
    } else if (id=="cross")
        painter.drawPolygon(QPolygonF{{7,2},{13,2},{13,7},{18,7},{18,13},{13,13},{13,18},{7,18},{7,13},{2,13},{2,7},{7,7}});
    else painter.drawPolygon(QPolygonF{{10,2},{12,7},{18,7},{14,11},{16,17},{10,14},{4,17},{6,11},{2,7},{8,7}});
    return QIcon(image);
}

}
