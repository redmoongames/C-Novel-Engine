#pragma once

#include "Studio/MapPlacement.hpp"

#include <QImage>
#include <QIcon>

#include <QPointF>
#include <QRectF>
#include <QTimer>
#include <QWidget>

#include <functional>

class QPainter;

namespace cn::studio::qt {

class MapCanvas final : public QWidget {
public:
    struct RoomGhost {
        MapSprite sprite;
        SDL_FRect footprint;
        std::string problem;
    };
    explicit MapCanvas(QWidget* parent = nullptr);

    void setMap(std::optional<Map2D> map, const Json& nodes, bool recenter,
                const std::set<std::string>& hidden={}, const std::set<std::string>& locked={});
    struct ColorPreview {
        enum class Field { Floor, Grid, Light };
        Field field;
        SDL_Color color;
        std::vector<std::string> lightIds;
    };
    void setColorPreview(std::optional<ColorPreview> preview);
    void setRootGizmos(const Json& scene,const Json* map);
    void selectObject(const std::string& id);
    void showCombatGuides(bool visible);
    void showMapGeometry(bool visible);
    void setCombatPreview(const Json& combat);
    void frameSelection();
    void frameMap();
    void showSceneOrigin();
    void setHandTool(bool enabled);
    void setTileSelection(QRect area);
    void setMapReference(fs::path image,QPointF position,float opacity,int grid,bool showTiles);
    void setObjectGrid(bool enabled) { objectGrid_=enabled; }
    QSize gestureGridSize() const;
    QRect tileSelection() const { return tileSelection_; }
    void selectObjects(const std::vector<std::string>& ids);
    bool cancelInteraction();
    QPointF mapToCanvas(QPointF world) const;
    const std::optional<Map2D>& world() const { return map_; }
    std::function<bool(int,int,Qt::KeyboardModifiers)> onTile;
    enum class GridGesture { None, Stroke, Rectangle };
    std::function<GridGesture(Qt::KeyboardModifiers)> onGridStart;
    std::function<void(const std::vector<RoomCell>&,Qt::KeyboardModifiers)> onGridStroke;
    std::function<std::optional<RoomGhost>(const fs::path&,RoomCell)> onRoomFurnitureGhost;
    std::function<void(const fs::path&,RoomCell)> onRoomFurnitureDrop;
    void setRoomHighlight(bool plan,bool visible,std::optional<RoomCell> wall,std::string zone);

    std::function<void(const std::string&)> onSelect, onToggleSelect;
    std::function<void()> onDeleteSelection;
    std::function<void(const std::string&, double, double)> onMove;
    std::function<std::optional<SceneObjectMove>(const std::string&)> onPrepareMove;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    struct LightMarker {
        QPointF position;
        bool active;
    };
    struct Marker {
        std::string id;
        QPointF origin;
        QRectF artwork;
        std::optional<QRectF> footprint;
        bool movable = true;
        double spawnRadius=0.;
        std::optional<MapSprite> auxiliarySprite;
        std::optional<LightMarker> light;
    };
    struct ActorRoute {
        QPointF position;
        std::vector<QPointF> waypoints;
        QString name;
        bool ranged=false;
    };
    struct Drag {
        Marker marker;
        QPointF start;
        std::optional<SceneObjectMove> move;
        std::optional<MovePosition> target;
        const MapLight* light = nullptr;
    };

    void collectMarkers(const Json& nodes,const Json& roots,const std::set<std::string>& locked,bool suppressed=false);
    void renderMap();
    void drawCombatGuides(QPainter& painter);
    void drawLightMarkers(QPainter& painter);
    void drawSelection(QPainter& painter);
    void drawGrid(QPainter& painter,QRectF bounds);
    void drawGizmos(QPainter& painter);
    void addCameraGuide(const Json& node,const Json& roots);
    bool selectCameraGizmo(QPointF point,Qt::KeyboardModifiers modifiers);
    void drawSceneOrigin(QPainter& painter);
    void updateMove(QPointF pointer);
    void drawOverlay(QPainter& painter, QRectF footprint, const QColor& tint, bool invalid);
    void drawFootprintCells(QPainter& painter,QRectF footprint,const QColor& tint);
    bool drawGhost(QPainter& painter,const MapSprite& sprite,QPointF offset,const QColor& tint);
    QPointF canvasToMap(QPointF position) const;
    const Marker* selectedMarker() const;
    RoomCell mapCell(QPointF point) const;
    void addGridPoint(RoomCell cell);
    void drawGridStroke(QPainter& painter);
    void drawTileSelection(QPainter& painter);
    void drawRoomGuides(QPainter& painter);

    std::optional<Map2D> map_;
    fs::path referenceImage_;
    QPointF referencePosition_;
    float referenceOpacity_=1.f;
    int referenceGrid_=0;
    bool showReferenceTiles_=true;
    bool objectGrid_=false;
    std::vector<Marker> markers_;
    struct Gizmo { QPointF anchor; QIcon icon; };
    std::vector<Gizmo> gizmos_,rootGizmos_;
    struct CameraGuide { std::string id; QRectF view; QIcon icon; };
    std::vector<CameraGuide> cameraGuides_;
    std::vector<ActorRoute> actorRoutes_;
    bool combatGuidesVisible_=true;
    bool mapGeometryVisible_=false;
    std::vector<std::string> selection_;
    std::set<std::string> hidden_;
    std::map<std::string_view,std::vector<const MapSprite*>> objectSprites_;
    std::map<fs::path,QImage> ghostImages_;
    std::optional<Drag> drag_;
    struct GridStroke {
        std::vector<RoomCell> cells;
        bool rectangle;
        Qt::KeyboardModifiers modifiers;
    };
    std::optional<GridStroke> gridStroke_;
    std::optional<RoomGhost> roomGhost_;
    bool showRoomPlan_=false,showRoomSelection_=false;
    std::optional<RoomCell> roomWall_;
    std::string roomZone_;
    std::optional<QPointF> pan_;
    Qt::MouseButton panButton_=Qt::NoButton;
    bool spacePan_=false;
    QPointF center_;
    double zoom_ = 1.;
    bool sceneOriginVisible_=false;
    bool handTool_=false;
    QRect tileSelection_;
    bool frameDirty_ = true;
    QTimer tileAnimation_;
    std::optional<ColorPreview> colorPreview_;
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface_{nullptr, SDL_DestroySurface};
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer_{nullptr, SDL_DestroyRenderer};
    std::unique_ptr<MapRenderer> mapRenderer_;
};

}
