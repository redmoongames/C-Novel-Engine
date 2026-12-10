#include "Studio/Qt/MapCanvas.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Studio/Qt/GizmoIcon.hpp"

#include <QApplication>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QUrl>
#include <QImage>
#include <QKeyEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cn::studio::qt {
namespace {
QRectF rectangle(SDL_FRect area) { return {area.x, area.y, area.w, area.h}; }
constexpr int gizmoSize=20;
QRect gizmoBounds(QPointF center) {
    return {center.toPoint()-QPoint(gizmoSize/2,gizmoSize/2),QSize(gizmoSize,gizmoSize)};
}
}

MapCanvas::MapCanvas(QWidget* parent) : QWidget(parent) {
    setObjectName("mapCanvas");
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320,180);
    setAcceptDrops(true);
    tileAnimation_.setInterval(16);
    connect(&tileAnimation_,&QTimer::timeout,this,[this]{
        if (!isVisible()) return;
        frameDirty_=true;
        update();
    });
}

void MapCanvas::setMap(std::optional<Map2D> map,const Json& nodes,bool recenter,
                       const std::set<std::string>& hidden,const std::set<std::string>& locked) {
    objectSprites_.clear();
    map_ = std::move(map);
    if (map_ && map_->animatedTiles) {
        if (!tileAnimation_.isActive()) tileAnimation_.start();
    } else tileAnimation_.stop();
    colorPreview_.reset();
    cancelInteraction();
    ghostImages_.clear();
    markers_.clear();
    gizmos_.clear();
    rootGizmos_.clear();
    cameraGuides_.clear();
    hidden_=hidden;
    if (map_) {
        if (recenter) {
            center_ = {map_->spawn.x,map_->spawn.y};
            zoom_ = 1.;
        }
        for (const auto& sprite : map_->sprites)
            if (!sprite.objectId.empty()) objectSprites_[sprite.objectId].push_back(&sprite);
        collectMarkers(nodes,nodes,locked);
        std::erase_if(map_->lights,[this](const auto& light){ return hidden_.contains(light.id); });
    }
    frameDirty_ = true;
    update();
}

void MapCanvas::setColorPreview(std::optional<ColorPreview> preview) {
    if (!preview && !colorPreview_) return;
    colorPreview_=std::move(preview);
    frameDirty_=true;
    update();
}

void MapCanvas::setRootGizmos(const Json& scene,const Json* map) {
    rootGizmos_.clear();
    if (!map_) cameraGuides_.clear();
    if (scene.value("enabled",true) && !hidden_.contains("scene")) {
        const auto add=[&](const Json& node,QPointF anchor){
            if (!node.value("enabled",true)) return;
            auto icon=gizmoIcon(node.value("editorIcon",std::string{}));
            if (!icon.isNull()) rootGizmos_.push_back({anchor,std::move(icon)});
        };
        const auto left=map_?map_->tileWidth*1.5:0.;
        const auto top=map_&&map_->room?(roomTopPadding-map_->room->plan.requiredClearance())*map_->tileHeight:0.;
        add(scene,{left,top});
        if (map && map_) add(*map,{left*2,top});
        if (!map_) {
            const auto collect=[&](auto& self,const Json& nodes)->void {
                for (const auto& node:nodes) {
                    if (!node.value("enabled",true) || hidden_.contains(node.at("id").get<std::string>())) continue;
                    const auto type=sceneObjectType(node);
                    if (hasCameraComponent(node)) addCameraGuide(node,scene.at("objects"));
                    if (type=="Map2D" || (type=="TopDownMechanic" && mechanicMember(node,"Map2D"))) continue;
                    if (node.contains("children")) self(self,node.at("children"));
                }
            };
            if (scene.contains("objects")) collect(collect,scene.at("objects"));
        }
    }
    update();
}

void MapCanvas::collectMarkers(const Json& nodes,const Json& roots,const std::set<std::string>& locked,bool suppressed) {
    for (const auto& node : nodes) {
        const auto id=node.at("id").get<std::string>();
        const auto type=sceneObjectType(node);
        const bool hide=suppressed || hidden_.contains(id);
        if (hide) hidden_.insert(id);
        if (!node.value("enabled",true)) continue;
        if (isTileObject(node) && !hide) {
            const auto& cell=node.at("tile");
            const QPointF origin(cell.at("x").get<int>()*map_->tileWidth,cell.at("y").get<int>()*map_->tileHeight);
            const auto area=QRectF(origin,QSizeF(map_->tileWidth,map_->tileHeight));
            markers_.push_back({id,origin,area,area,false});
            auto icon=gizmoIcon(node.value("editorIcon",std::string{}));
            if (!icon.isNull()) gizmos_.push_back({area.center(),std::move(icon)});
            continue;
        }
        if (!hide && hasCameraComponent(node)) addCameraGuide(node,roots);
        else if (!hide) {
            auto icon=gizmoIcon(objectGizmo(node));
            if (!icon.isNull()) gizmos_.push_back({{node.value("x",double(map_->spawn.x)),node.value("y",double(map_->spawn.y))},std::move(icon)});
        }
        if (!hide && type!="Camera" && node.contains("x") && node.contains("y")) {
            const QPointF origin=type=="Player" && node.value("useMapSpawn",false)?
                QPointF(map_->spawn.x,map_->spawn.y):QPointF(node.at("x").get<double>(),node.at("y").get<double>());
            QRectF artwork{origin,QSizeF{node.value("width",12.),node.value("height",12.)}};
            std::optional<QRectF> footprint;
            std::optional<MapSprite> auxiliarySprite;
            const auto item=map_->furniture.find(id);
            if (item!=map_->furniture.end()) {
                artwork=rectangle(item->second.artwork);
            } else if (type=="Player") {
                artwork=rectangle(playerCellBounds(*map_,map_->spawn));
                if (!map_->playerImage.empty())
                    auxiliarySprite=playerSprite(*map_,map_->spawn,map_->playerFacing);
            } else if (type=="Door2D") {
                artwork=rectangle(doorBounds(node,map_->tileWidth,map_->tileHeight));
                const auto door=std::ranges::find(map_->doors,id,&MapDoor::id);
                if (door!=map_->doors.end()) auxiliarySprite=door->open?door->openSprite:door->closedSprite;
            } else if (type=="Light" || type=="Light2D" || node.contains("lightSource")) {
                artwork.moveCenter(origin);
            }
            if (item!=map_->furniture.end() || objectSprites_.contains(id) || type=="Player" ||
                type=="Door2D" || (type=="Interaction2D" && node.contains("footprint"))) {
                const auto placement=movingObject(*map_,node,false);
                footprint=rectangle(placement.snap==MoveObject::Snap::TileCenter?
                    playerCellBounds(*map_,placement.origin):placement.footprint);
            }
            double radius=0.;
            if (const auto spawn=node.find("spawner");spawn!=node.end() && spawn->is_object() &&
                spawn->value("enabled",true) && !spawn->value("asset",std::string{}).empty())
                radius=std::clamp(spawn->value("radius",96.),8.,4096.);
            std::optional<LightMarker> lightMarker;
            if (type=="Light" || type=="Light2D" || node.contains("lightSource")) {
                const auto light=std::ranges::find(map_->lights,id,&MapLight::id);
                if (light!=map_->lights.end()) lightMarker=LightMarker{{light->position.x,light->position.y},light->active()};
            }
            markers_.push_back({id,origin,artwork,footprint,!locked.contains(id),radius,
                                std::move(auxiliarySprite),lightMarker});
        }
        if (node.contains("children")) collectMarkers(node.at("children"),roots,locked,hide);
    }
}

const MapCanvas::Marker* MapCanvas::selectedMarker() const {
    const auto selected=std::find_if(markers_.begin(),markers_.end(),[&](const auto& marker){return !selection_.empty() && marker.id==selection_.front();});
    return selected==markers_.end()?nullptr:&*selected;
}

void MapCanvas::selectObject(const std::string& id) {
    selectObjects({id});
}

void MapCanvas::selectObjects(const std::vector<std::string>& ids) {
    selection_=ids;
    update();
}

void MapCanvas::showCombatGuides(bool visible) {
    combatGuidesVisible_=visible;
    update();
}

void MapCanvas::showMapGeometry(bool visible) {
    mapGeometryVisible_=visible;
    frameDirty_=true;
    update();
}

void MapCanvas::setCombatPreview(const Json& combat) {
    if (combat.is_null() && actorRoutes_.empty()) return;
    actorRoutes_.clear();
    if (combat.is_object() && combat.contains("actors")) {
        const auto point=[](const Json& value) {
            return QPointF{value.at(0).get<double>(),value.at(1).get<double>()};
        };
        for (const auto& actor : combat.at("actors")) {
            if (actor.value("health",0)<=0 || actor.value("opacity",1.f)<=0.f) continue;
            ActorRoute route;
            route.position=point(actor.at("position"));
            route.name=QString::fromStdString(actor.value("name",std::string{}));
            route.ranged=actor.value("mode",std::string{"melee"})!="melee";
            if (actor.contains("route"))
                for (const auto& waypoint : actor.at("route")) route.waypoints.push_back(point(waypoint));
            actorRoutes_.push_back(std::move(route));
        }
    }
    update();
}

void MapCanvas::frameSelection() {
    if (const auto* marker=selectedMarker()) {
        center_=marker->light?marker->light->position:marker->artwork.center();
        frameDirty_=true;
        update();
    }
}

void MapCanvas::frameMap() {
    if (!map_ || map_->columns<=0 || map_->rows<=0) return;
    const auto top=map_->room?(roomTopPadding-map_->room->plan.requiredClearance())*map_->tileHeight:0;
    const auto bounds=QRectF(0,top,map_->columns*map_->tileWidth,map_->rows*map_->tileHeight-top);
    center_=bounds.center();
    zoom_=std::clamp(std::min(std::max(width()-32,1)/bounds.width(),std::max(height()-32,1)/bounds.height()),.05,4.);
    frameDirty_=true;
    update();
}

void MapCanvas::showSceneOrigin() {
    cancelInteraction();
    center_={};
    sceneOriginVisible_=true;
    frameDirty_=true;
    update();
}

void MapCanvas::setHandTool(bool enabled) {
    if (handTool_==enabled) return;
    cancelInteraction();
    handTool_=enabled;
    setCursor(enabled?Qt::OpenHandCursor:Qt::ArrowCursor);
}

void MapCanvas::setTileSelection(QRect area) {
    if (tileSelection_==area) return;
    tileSelection_=area;
    update();
}

QPointF MapCanvas::canvasToMap(QPointF position) const {
    return center_+(position-QPointF{width()/2.,height()/2.})/zoom_;
}

QPointF MapCanvas::mapToCanvas(QPointF world) const {
    return (world-center_)*zoom_+QPointF{width()/2.,height()/2.};
}

void MapCanvas::setMapReference(fs::path image,QPointF position,float opacity,int grid,bool showTiles) {
    if (referenceImage_==image && referencePosition_==position && referenceOpacity_==opacity &&
        referenceGrid_==grid && showReferenceTiles_==showTiles) return;
    referenceImage_=std::move(image);
    referencePosition_=position;
    referenceOpacity_=opacity;
    referenceGrid_=grid;
    showReferenceTiles_=showTiles;
    frameDirty_=true;
    update();
}

void MapCanvas::renderMap() {
    if (!surface_ || surface_->w!=width() || surface_->h!=height()) {
        mapRenderer_.reset();
        renderer_.reset();
        surface_.reset(SDL_CreateSurface(width(),height(),SDL_PIXELFORMAT_RGBA32));
        if (!surface_) throw std::runtime_error(SDL_GetError());
        renderer_.reset(SDL_CreateSoftwareRenderer(surface_.get()));
        if (!renderer_) throw std::runtime_error(SDL_GetError());
        mapRenderer_=std::make_unique<MapRenderer>();
        frameDirty_=true;
    }
    if (!frameDirty_) return;
    auto* renderer=renderer_.get();
    const auto origin=canvasToMap({0.,0.});
    SDL_SetRenderDrawColor(renderer,30,30,30,255);
    SDL_RenderClear(renderer);
    const auto& frame=drag_ && drag_->move && drag_->target?drag_->move->preview():*map_;
    std::vector<std::string_view> hidden(hidden_.begin(),hidden_.end());
    MapViewport view{{float(origin.x()),float(origin.y())},width(),height(),float(zoom_),allLayers,{},hidden};
    view.showImplicitPlayer=false;
    view.referenceImage=referenceImage_;
    view.referencePosition={float(referencePosition_.x()),float(referencePosition_.y())};
    view.referenceOpacity=referenceOpacity_;
    view.showTiles=showReferenceTiles_;
    using Field=ColorPreview::Field;
    if (colorPreview_) switch (colorPreview_->field) {
    case Field::Floor: view.colors.floor=colorPreview_->color; break;
    case Field::Grid: break;
    case Field::Light:
        view.colors.light=colorPreview_->color;
        view.colors.lightIds=colorPreview_->lightIds;
        break;
    }
    mapRenderer_->draw(renderer,frame,view,frame.spawn,frame.playerFacing);
    if (mapGeometryVisible_) drawMapGeometry(renderer,frame,view,frame.spawn,frame.authoredInteractionAreas);
    SDL_RenderPresent(renderer);
    frameDirty_=false;
}

void MapCanvas::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(),palette().window());
    painter.setPen(palette().windowText().color());
    if (!map_ || width()==0 || height()==0) {
        if (!sceneOriginVisible_) painter.drawText(rect(),Qt::AlignCenter,tr("В сцене нет 2D-карты"));
        drawGizmos(painter);
        drawSceneOrigin(painter);
        return;
    }
    try {
        renderMap();
        const QImage frame(static_cast<const uchar*>(surface_->pixels),surface_->w,surface_->h,
                           surface_->pitch,QImage::Format_RGBA8888);
        painter.drawImage(QPoint{0,0},frame);
        if (map_->room) drawRoomGuides(painter);
        else drawGrid(painter,{0,0,double(map_->columns*map_->tileWidth),double(map_->rows*map_->tileHeight)});
        drawTileSelection(painter);
        if (gridStroke_) drawGridStroke(painter);
        if (combatGuidesVisible_) drawCombatGuides(painter);
        if (drag_ && drag_->move && drag_->target) {
            const auto& target=*drag_->target;
            const auto tint=target.problem.empty()?QColor(82,229,146):QColor(252,103,109);
            const auto& object=drag_->move->object;
            const QPointF delta(target.position.x-object.origin.x,target.position.y-object.origin.y);
            for (const auto& sprite : object.sprites) drawGhost(painter,sprite,delta,tint);
            drawOverlay(painter,rectangle(target.footprint),tint,!target.problem.empty());
        } else {
            drawSelection(painter);
        }
        drawLightMarkers(painter);
        drawGizmos(painter);
    } catch (const std::exception& error) {
        painter.drawText(rect(),Qt::AlignCenter,studioDiagnostic(error.what()));
    }
    drawSceneOrigin(painter);
}

void MapCanvas::drawSceneOrigin(QPainter& painter) {
    if (!sceneOriginVisible_) return;
    const auto origin=mapToCanvas({});
    if (!QRectF(rect()).contains(origin)) return;
    const QLineF axes[]{QLineF(origin-QPointF(9,0),origin+QPointF(9,0)),
                        QLineF(origin-QPointF(0,9),origin+QPointF(0,9))};
    const auto label=QStringLiteral("(0, 0)");
    auto labelBounds=painter.fontMetrics().boundingRect(label).adjusted(-4,-2,4,2);
    labelBounds.translate(origin.toPoint()+QPoint(12,-5));
    painter.save();
    painter.fillRect(labelBounds,QColor(25,27,30,225));
    painter.setPen(QPen(QColor(25,27,30),3));
    painter.drawLines(axes,2);
    painter.setPen(QColor(231,237,245));
    painter.drawLines(axes,2);
    painter.drawText(labelBounds,Qt::AlignCenter,label);
    painter.restore();
}

void MapCanvas::drawGrid(QPainter& painter,QRectF bounds) {
    const auto ink=referenceGrid_?SDL_Color{218,232,245,110}:
        colorPreview_ && colorPreview_->field==ColorPreview::Field::Grid?colorPreview_->color:map_->gridColor;
    const auto w=referenceGrid_?referenceGrid_:map_->tileWidth,h=referenceGrid_?referenceGrid_:map_->tileHeight;
    if (!ink.a || (!referenceGrid_ && map_->gridWidth<=0) || std::min(w,h)*zoom_<6) return;
    const auto begin=canvasToMap({0,0}),end=canvasToMap({double(width()),double(height())});
    painter.save();
    painter.setPen(QPen(QColor(ink.r,ink.g,ink.b,ink.a),referenceGrid_?1.:map_->gridWidth));
    const auto first=[](double min,double edge,int step){return edge+std::max(0.,std::ceil((min-edge)/step))*step;};
    for (double x=first(begin.x(),bounds.left(),w);x<=std::min(end.x(),bounds.right());x+=w)
        painter.drawLine(mapToCanvas({x,bounds.top()}),mapToCanvas({x,bounds.bottom()}));
    for (double y=first(begin.y(),bounds.top(),h);y<=std::min(end.y(),bounds.bottom());y+=h)
        painter.drawLine(mapToCanvas({bounds.left(),y}),mapToCanvas({bounds.right(),y}));
    if (referenceGrid_) {
        const auto every=std::max(1,int(std::ceil(30/(w*zoom_))));
        const auto xStep=w*every,yStep=h*every;
        const auto left=std::max(0.,mapToCanvas({bounds.left(),0}).x());
        const auto top=std::max(0.,mapToCanvas({0,bounds.top()}).y());
        painter.setPen(palette().brightText().color());
        for (double x=first(begin.x(),bounds.left(),xStep);x<=std::min(end.x(),bounds.right());x+=xStep)
            painter.drawText(mapToCanvas({x,0}).x()+3,top+14,QString::number(int(x/w)));
        for (double y=first(begin.y()+h,bounds.top(),yStep);y<=std::min(end.y(),bounds.bottom());y+=yStep)
            painter.drawText(left+3,mapToCanvas({0,y}).y()+14,QString::number(int(y/h)));
    }
    painter.restore();
}

void MapCanvas::drawGizmos(QPainter& painter) {
    for (const auto& camera:cameraGuides_) {
        const auto bounds=QRectF(mapToCanvas(camera.view.topLeft()),mapToCanvas(camera.view.bottomRight()));
        const bool selected=std::ranges::find(selection_,camera.id)!=selection_.end();
        painter.save();
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(19,38,53,210),selected?4:3));
        painter.drawRect(bounds);
        painter.setPen(QPen(selected?QColor("#B0E4FF"):QColor("#77B4D6"),selected?2:1));
        painter.drawRect(bounds);
        painter.restore();
        if (!camera.icon.isNull()) camera.icon.paint(&painter,gizmoBounds({bounds.center().x(),bounds.top()}));
    }
    for (const auto* icons:{&rootGizmos_,&gizmos_}) for (const auto& item:*icons) {
        const auto point=map_?mapToCanvas(item.anchor):QPointF(26,26);
        item.icon.paint(&painter,gizmoBounds(point));
    }
}

void MapCanvas::addCameraGuide(const Json& node,const Json& roots) {
    const auto& camera=componentSettings(node,"camera");
    const float width=std::clamp(camera.value("width",480),64,4096);
    const float height=std::clamp(camera.value("height",270),64,4096);
    auto center=SDL_FPoint{node.value("x",width/2),node.value("y",height/2)};
    if (map_ && cameraFollowsLegacyPlayer(node)) center=map_->spawn;
    else if (map_)
        if (const auto* target=cameraFollowTarget(roots,node)) center=cameraTargetPosition(*map_,*target);
    const QPointF origin=map_?QPointF(
        cameraOffset(center.x,width,map_->columns*map_->tileWidth),
        cameraOffset(center.y,height,map_->rows*map_->tileHeight)):
        QPointF(center.x-width/2,center.y-height/2);
    cameraGuides_.push_back({node.at("id"),QRectF(origin,QSizeF(width,height)),gizmoIcon(objectGizmo(node))});
}

bool MapCanvas::selectCameraGizmo(QPointF point,Qt::KeyboardModifiers modifiers) {
    const auto item=std::find_if(cameraGuides_.rbegin(),cameraGuides_.rend(),[&](const auto& camera){
        const auto anchor=mapToCanvas({camera.view.center().x(),camera.view.top()});
        return !camera.icon.isNull() && gizmoBounds(anchor).contains(point.toPoint());
    });
    if (item==cameraGuides_.rend()) return false;
    const auto id=item->id;
    setFocus();
    if (modifiers.testFlag(Qt::ShiftModifier)) { if (onToggleSelect) onToggleSelect(id); }
    else if (onSelect) onSelect(id);
    return true;
}

void MapCanvas::setRoomHighlight(bool plan,bool visible,std::optional<RoomCell> wall,std::string zone) {
    showRoomPlan_=plan;
    showRoomSelection_=visible;
    roomWall_=wall;
    roomZone_=std::move(zone);
    update();
}

void MapCanvas::drawRoomGuides(QPainter& painter) {
    const auto& room=*map_->room;
    const int size=map_->tileWidth;
    const auto cellRect=[&](RoomCell cell,int w=1,int h=1) {
        return QRectF(cell.x*size,cell.y*size,w*size,h*size);
    };
    if (showRoomPlan_) drawGrid(painter,cellRect({roomSidePadding,roomTopPadding},room.plan.columns,room.plan.rows));
    if (showRoomSelection_) {
        if (roomWall_) {
            for (const auto& face:room.faces) {
                if (face.start.y!=roomWall_->y || roomWall_->x<face.start.x || roomWall_->x>=face.start.x+face.length) continue;
                drawOverlay(painter,cellRect({face.start.x+roomSidePadding,face.start.y+roomTopPadding-room.plan.wallHeight},
                    face.length,room.plan.wallHeight),QColor(96,187,255),false);
            }
        } else if (!roomZone_.empty()) {
            painter.save();
            painter.setBrush(QColor(104,195,255,36));
            painter.setPen(Qt::NoPen);
            for (int y=0;y<room.plan.rows;++y) for (int x=0;x<room.plan.columns;++x) {
                if (room.plan.zone({x,y})!=roomZone_) continue;
                const auto cell=cellRect({x+roomSidePadding,y+roomTopPadding});
                painter.drawRect(QRectF(mapToCanvas(cell.topLeft()),mapToCanvas(cell.bottomRight())));
            }
            painter.restore();
        }
    }
    for (const auto& issue:room.conflicts) {
        const auto bounds=issue.blocker?
            cellRect({issue.blocker->x+roomSidePadding,issue.blocker->y+roomTopPadding}):
            cellRect({issue.lower.x+roomSidePadding,issue.lower.y+roomTopPadding-issue.gap},1,issue.gap);
        drawOverlay(painter,bounds,QColor(252,103,109),true);
    }
    for (const auto& [id,item]:map_->furniture) {
        if (item.kind!=FurnitureKind::FloorObject || hidden_.contains(id)) continue;
        const auto box=item.footprint;
        const auto x0=int(std::floor(box.x/size)),y0=int(std::floor(box.y/size));
        const auto x1=int(std::ceil((box.x+box.w)/size)),y1=int(std::ceil((box.y+box.h)/size));
        bool valid=true;
        for (int y=y0;valid&&y<y1;++y) for (int x=x0;valid&&x<x1;++x)
            valid=room.plan.walkable(room.atMapCell(x,y));
        if (!valid) drawOverlay(painter,rectangle(box),QColor(252,103,109),true);
    }
    if (roomGhost_) {
        const bool invalid=!roomGhost_->problem.empty();
        const auto tint=invalid?QColor(252,103,109):QColor(82,229,146);
        drawGhost(painter,roomGhost_->sprite,{},tint);
        drawOverlay(painter,rectangle(roomGhost_->footprint),tint,invalid);
    }
}

void MapCanvas::drawGridStroke(QPainter& painter) {
    const auto& stroke=*gridStroke_;
    const auto tint=stroke.modifiers.testFlag(Qt::AltModifier)?QColor(252,103,109):QColor(82,229,146);
    const auto grid=gestureGridSize();
    const auto w=grid.width(),h=grid.height();
    if (stroke.rectangle) {
        const auto a=stroke.cells.front(),b=stroke.cells.back();
        drawOverlay(painter,{std::min(a.x,b.x)*double(w),std::min(a.y,b.y)*double(h),
            (std::abs(a.x-b.x)+1)*double(w),(std::abs(a.y-b.y)+1)*double(h)},tint,false);
    } else for (const auto cell:stroke.cells)
        drawOverlay(painter,{cell.x*double(w),cell.y*double(h),double(w),double(h)},tint,false);
}

void MapCanvas::drawTileSelection(QPainter& painter) {
    if (!tileSelection_.isValid()) return;
    const auto grid=gestureGridSize();
    const auto w=grid.width(),h=grid.height();
    drawOverlay(painter,{tileSelection_.x()*double(w),tileSelection_.y()*double(h),
                         tileSelection_.width()*double(w),tileSelection_.height()*double(h)},QColor(70,157,251),false);
}

void MapCanvas::drawLightMarkers(QPainter& painter) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    for (const auto& marker : markers_) {
        if (!marker.light) continue;
        auto position=marker.light->position;
        if (drag_ && drag_->target && drag_->marker.id==marker.id)
            position+=QPointF{drag_->target->position.x,drag_->target->position.y}-marker.origin;
        const auto center=mapToCanvas(position);
        if (!rect().adjusted(-6,-6,6,6).contains(center.toPoint())) continue;
        const bool selected=std::ranges::find(selection_,marker.id)!=selection_.end();
        const auto tint=selected?QColor(70,157,251):marker.light->active?QColor(255,209,139):QColor(155,146,127);
        painter.setPen(QPen(QColor(19,22,25),3));
        painter.setBrush(QColor(19,22,25,210));
        painter.drawEllipse(center,4.5,4.5);
        painter.setPen(QPen(tint,1.3));
        painter.drawEllipse(center,4.5,4.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(tint);
        painter.drawEllipse(center,1.7,1.7);
    }
    painter.restore();
}

void MapCanvas::drawSelection(QPainter& painter) {
    const QColor tint(70,157,251);
    for (const auto& marker : markers_) {
        if (std::ranges::find(selection_,marker.id)==selection_.end()) continue;
        bool drawn=marker.auxiliarySprite && drawGhost(painter,*marker.auxiliarySprite,{},tint);
        if (const auto it=objectSprites_.find(marker.id);it!=objectSprites_.end())
            for (const auto* sprite : it->second) drawn|=drawGhost(painter,*sprite,{},tint);
        if (marker.footprint) {
            drawOverlay(painter,*marker.footprint,tint,false);
            drawFootprintCells(painter,*marker.footprint,tint);
        }
        if (drawn || marker.footprint || marker.light) continue;
        const auto center=mapToCanvas(marker.artwork.center());
        painter.setPen(QPen(tint,1.5));
        painter.setBrush(QColor(70,157,251,70));
        painter.drawPolygon(QPolygonF{center+QPointF{0,-5},center+QPointF{5,0},
                                      center+QPointF{0,5},center+QPointF{-5,0}});
    }
}

void MapCanvas::drawCombatGuides(QPainter& painter) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    for (const auto& marker : markers_) {
        if (marker.spawnRadius<=0.) continue;
        const auto selected=std::ranges::find(selection_,marker.id)!=selection_.end();
        const auto origin=drag_ && drag_->marker.id==marker.id && drag_->target?
            drag_->target->position:SDL_FPoint{float(marker.origin.x()),float(marker.origin.y())};
        const auto center=mapToCanvas({origin.x,origin.y});
        const auto radius=marker.spawnRadius*zoom_;
        painter.setPen(QPen(QColor(246,192,103,selected?255:145),selected?2.:1.25,Qt::DashLine));
        painter.setBrush(selected?QBrush(QColor(246,192,103,28)):QBrush(Qt::NoBrush));
        painter.drawEllipse(center,radius,radius);
        painter.setBrush(QColor(246,192,103));
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(center,3.5,3.5);
    }
    for (const auto& actor : actorRoutes_) {
        const auto color=actor.ranged?QColor(99,222,239):QColor(247,153,99);
        const auto start=mapToCanvas(actor.position);
        QPolygonF points{start};
        for (const auto& waypoint : actor.waypoints) points.append(mapToCanvas(waypoint));
        painter.setBrush(Qt::NoBrush);
        if (points.size()>1) {
            painter.setPen(QPen(QColor(12,12,16,215),4,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
            painter.drawPolyline(points);
            painter.setPen(QPen(color,2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
            painter.drawPolyline(points);
            for (qsizetype i=1;i<points.size();++i) painter.drawEllipse(points.at(i),2.5,2.5);
        }
        painter.setPen(QPen(QColor(12,12,16),2));
        painter.setBrush(color);
        painter.drawEllipse(start,4.,4.);
        if (actor.name.isEmpty()) continue;
        auto label=QRectF(painter.fontMetrics().boundingRect(actor.name)).adjusted(-4,-2,4,2);
        label.moveBottomLeft(start+QPointF{7.,-4.});
        painter.fillRect(label,QColor(19,18,24,235));
        painter.setPen(color);
        painter.drawText(label,Qt::AlignCenter,actor.name);
    }
    painter.restore();
}

void MapCanvas::drawOverlay(QPainter& painter,QRectF footprint,const QColor& tint,bool invalid) {
    auto bounds=QRectF(mapToCanvas(footprint.topLeft()),mapToCanvas(footprint.bottomRight()));
    if (bounds.width()<5 && bounds.height()<5) bounds.adjust(-5,-5,5,5);
    auto fill=tint;
    fill.setAlpha(60);
    auto outline=QPen(tint,2);
    if (invalid) outline.setStyle(Qt::DashLine);
    painter.setPen(outline);
    painter.setBrush(fill);
    painter.drawRect(bounds);
}

void MapCanvas::drawFootprintCells(QPainter& painter,QRectF footprint,const QColor& tint) {
    auto grid=tint;
    grid.setAlpha(165);
    painter.setPen(QPen(grid,1));
    for (int col=1;col<map_->columns;++col) {
        const auto x=footprint.left()+double(col)*map_->tileWidth;
        if (x>=footprint.right()) break;
        painter.drawLine(mapToCanvas({x,footprint.top()}),mapToCanvas({x,footprint.bottom()}));
    }
    for (int row=1;row<map_->rows;++row) {
        const auto y=footprint.top()+double(row)*map_->tileHeight;
        if (y>=footprint.bottom()) break;
        painter.drawLine(mapToCanvas({footprint.left(),y}),mapToCanvas({footprint.right(),y}));
    }
}

bool MapCanvas::drawGhost(QPainter& painter,const MapSprite& sprite,QPointF offset,const QColor& tint) {
    if (sprite.image.empty()) return false;
    auto [entry,inserted]=ghostImages_.try_emplace(sprite.image);
    if (inserted) entry->second.load(QString::fromStdU16String(sprite.image.u16string()));
    if (entry->second.isNull()) return false;
    QImage ghost=sprite.source?entry->second.copy(rectangle(*sprite.source).toRect()):entry->second;
    ghost=ghost.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    {
        QPainter ink(&ghost);
        ink.setCompositionMode(QPainter::CompositionMode_SourceAtop);
        auto color=tint;
        color.setAlpha(168);
        ink.fillRect(ghost.rect(),color);
    }
    const auto bounds=rectangle(sprite.bounds).translated(offset);
    const auto target=QRectF(mapToCanvas(bounds.topLeft()),mapToCanvas(bounds.bottomRight()));
    painter.save();
    painter.setOpacity(.70);
    const QPointF pivot(sprite.rotationCenter.x*zoom_,sprite.rotationCenter.y*zoom_);
    painter.translate(target.topLeft()+pivot);
    painter.rotate(sprite.rotation);
    painter.translate(-pivot);
    painter.translate(sprite.flipX?target.width():0.,sprite.flipY?target.height():0.);
    painter.scale(sprite.flipX?-1.:1.,sprite.flipY?-1.:1.);
    painter.drawImage(QRectF(QPointF{},target.size()),ghost);
    painter.restore();
    return true;
}

bool MapCanvas::cancelInteraction() {
    if (gridStroke_ || roomGhost_) {
        gridStroke_.reset();
        roomGhost_.reset();
        update();
        return true;
    }
    const bool active=drag_ || pan_ || spacePan_;
    if (drag_ && drag_->move) frameDirty_=true;
    drag_.reset();
    pan_.reset();
    if (handTool_) setCursor(Qt::OpenHandCursor);
    panButton_=Qt::NoButton;
    spacePan_=false;
    if (active) update();
    return active;
}

void MapCanvas::updateMove(QPointF pointer) {
    if (!drag_) return;
    const auto delta=pointer-drag_->start;
    if (!drag_->move) {
        if (std::hypot(delta.x(),delta.y())<=3 || !onPrepareMove) return;
        auto move=onPrepareMove(drag_->marker.id);
        if (!move) { cancelInteraction(); return; }
        auto& preview=move->preview();
        std::erase_if(preview.lights,[this](const auto& light){ return hidden_.contains(light.id); });
        const auto light=std::ranges::find(map_->lights,drag_->marker.id,&MapLight::id);
        if (preview.lighting && light!=map_->lights.end() && light->active()) {
            drag_->light=&*light;
            preview.lights.push_back(*light);
        }
        drag_->move=std::move(move);
        frameDirty_=true;
    }
    const auto& move=*drag_->move;
    if (!rect().contains(pointer.toPoint())) {
        if (drag_->target) frameDirty_=true;
        drag_->target.reset();
        update();
        return;
    }
    if (!drag_->target) frameDirty_=true;
    auto target=movePosition(move.backdrop,move.object,move.object.origin.x+delta.x()/zoom_,move.object.origin.y+delta.y()/zoom_);
    const auto world=canvasToMap(pointer);
    if (world.x()<0 || world.y()<0 || world.x()>=move.backdrop.columns*move.backdrop.tileWidth ||
        world.y()>=move.backdrop.rows*move.backdrop.tileHeight)
        target.problem="За пределами карты";
    if (drag_->light && (!drag_->target || target.position.x!=drag_->target->position.x ||
                        target.position.y!=drag_->target->position.y || target.problem!=drag_->target->problem)) {
        auto& light=drag_->move->preview().lights.back();
        light=*drag_->light;
        light.enabled=target.problem.empty();
        light.translate({target.position.x-move.object.origin.x, target.position.y-move.object.origin.y});
        frameDirty_=true;
    }
    drag_->target=target;
    update();
}

void MapCanvas::mousePressEvent(QMouseEvent* event) {
    if (event->button()==Qt::RightButton && cancelInteraction()) return;
    if (event->button()==Qt::MiddleButton || ((spacePan_ || handTool_) && event->button()==Qt::LeftButton)) {
        const auto space=spacePan_;
        cancelInteraction();
        setFocus();
        spacePan_=space;
        pan_=event->position();
        panButton_=event->button();
        if (handTool_) setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (event->button()!=Qt::LeftButton) return;
    if (!map_) { selectCameraGizmo(event->position(),event->modifiers()); return; }
    const auto point=canvasToMap(event->position());
    if (const auto mode=onGridStart?onGridStart(event->modifiers()):GridGesture::None;mode!=GridGesture::None) {
        setFocus();
        auto cell=mapCell(event->position());
        const auto grid=gestureGridSize();
        cell.x=std::clamp(cell.x,-1,(map_->columns*map_->tileWidth+grid.width()-1)/grid.width());
        cell.y=std::clamp(cell.y,-1,(map_->rows*map_->tileHeight+grid.height()-1)/grid.height());
        gridStroke_=GridStroke{{cell},mode==GridGesture::Rectangle,event->modifiers()};
        update();
        return;
    }
    if (onTile && onTile(static_cast<int>(std::floor(point.x()/map_->tileWidth)),
                         static_cast<int>(std::floor(point.y()/map_->tileHeight)),event->modifiers())) {
        setFocus();
        return;
    }
    if (selectCameraGizmo(event->position(),event->modifiers())) return;
    const auto hitsLight=[&](const auto& entry) {
        if (!entry.light) return false;
        const auto delta=event->position()-mapToCanvas(entry.light->position);
        return std::hypot(delta.x(),delta.y())<=7.;
    };
    const auto* marker=selectedMarker();
    if (!marker || !hitsLight(*marker)) {
        const auto light=std::find_if(markers_.rbegin(),markers_.rend(),hitsLight);
        if (light!=markers_.rend()) marker=&*light;
        else if (!marker || !marker->artwork.contains(point)) {
            const auto hit=std::find_if(markers_.rbegin(),markers_.rend(),[&](const auto& entry){return entry.artwork.contains(point);});
            marker=hit==markers_.rend()?nullptr:&*hit;
        }
    }
    setFocus();
    if (event->modifiers() & Qt::ShiftModifier) {
        if (marker && onToggleSelect) onToggleSelect(marker->id);
        return;
    }
    if (!marker) { if (onSelect) onSelect("scene"); return; }
    if (marker->movable) drag_=Drag{*marker,event->position(),{},{}};
    if (onSelect) onSelect(marker->id);
}

void MapCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (pan_) {
        center_-=(event->position()-*pan_)/zoom_;
        pan_=event->position();
        frameDirty_=true;
        update();
        return;
    }
    if (gridStroke_) { addGridPoint(mapCell(event->position())); return; }
    updateMove(event->position());
}

void MapCanvas::mouseReleaseEvent(QMouseEvent* event) {
    if (pan_ && event->button()==panButton_) {
        pan_.reset();
        panButton_=Qt::NoButton;
        if (handTool_) setCursor(Qt::OpenHandCursor);
        return;
    }
    if (gridStroke_ && event->button()==Qt::LeftButton) {
        addGridPoint(mapCell(event->position()));
        auto stroke=std::move(*gridStroke_);
        gridStroke_.reset();
        update();
        if (onGridStroke) onGridStroke(stroke.cells,stroke.modifiers);
        return;
    }
    if (!drag_ || event->button()!=Qt::LeftButton) return;
    updateMove(event->position());
    if (!drag_) return;
    const auto id=drag_->marker.id;
    const auto target=drag_->target;
    cancelInteraction();
    if (onMove && target && target->problem.empty())
        onMove(id,target->position.x,target->position.y);
}

QSize MapCanvas::gestureGridSize() const {
    if (objectGrid_ && referenceGrid_) return {referenceGrid_,referenceGrid_};
    return {map_->tileWidth,map_->tileHeight};
}

RoomCell MapCanvas::mapCell(QPointF point) const {
    const auto world=canvasToMap(point);
    const auto grid=gestureGridSize();
    return {int(std::floor(world.x()/grid.width())),int(std::floor(world.y()/grid.height()))};
}

void MapCanvas::addGridPoint(RoomCell cell) {
    auto& stroke=*gridStroke_;
    const auto grid=gestureGridSize();
    cell.x=std::clamp(cell.x,-1,(map_->columns*map_->tileWidth+grid.width()-1)/grid.width());
    cell.y=std::clamp(cell.y,-1,(map_->rows*map_->tileHeight+grid.height()-1)/grid.height());
    if (cell==stroke.cells.back()) return;
    if (stroke.rectangle) {
        if (stroke.cells.size()==1) stroke.cells.push_back(cell);
        else stroke.cells.back()=cell;
    } else {
        auto last=stroke.cells.back();
        const int dx=std::abs(cell.x-last.x),dy=-std::abs(cell.y-last.y);
        const int sx=last.x<cell.x?1:-1,sy=last.y<cell.y?1:-1;
        int error=dx+dy;
        while (last!=cell) {
            const int twice=2*error;
            if (twice>=dy) { error+=dy; last.x+=sx; }
            if (twice<=dx) { error+=dx; last.y+=sy; }
            stroke.cells.push_back(last);
        }
    }
    update();
}

namespace {
fs::path draggedFurniture(const QMimeData* mime) {
    const auto urls=mime->urls();
    if (urls.size()!=1 || !urls.front().isLocalFile()) return {};
    const fs::path path(urls.front().toLocalFile().toStdU16String());
    return path.extension()==".furniture"?path:fs::path{};
}
}

void MapCanvas::dragEnterEvent(QDragEnterEvent* event) {
    if (map_&&map_->room&&onRoomFurnitureGhost&&!draggedFurniture(event->mimeData()).empty())
        event->acceptProposedAction();
}

void MapCanvas::dragMoveEvent(QDragMoveEvent* event) {
    if (!map_||!map_->room||!onRoomFurnitureGhost) return;
    const auto file=draggedFurniture(event->mimeData());
    roomGhost_=file.empty()?std::nullopt:onRoomFurnitureGhost(file,mapCell(event->position()));
    if (roomGhost_) event->acceptProposedAction();
    update();
}

void MapCanvas::dragLeaveEvent(QDragLeaveEvent* event) {
    roomGhost_.reset();
    update();
    event->accept();
}

void MapCanvas::dropEvent(QDropEvent* event) {
    if (!map_||!map_->room||!onRoomFurnitureGhost||!onRoomFurnitureDrop) return;
    const auto file=draggedFurniture(event->mimeData());
    const auto cell=mapCell(event->position());
    const auto target=file.empty()?std::nullopt:onRoomFurnitureGhost(file,cell);
    roomGhost_.reset();
    update();
    if (target && target->problem.empty()) {
        event->acceptProposedAction();
        onRoomFurnitureDrop(file,cell);
    }
}

void MapCanvas::keyPressEvent(QKeyEvent* event) {
    if ((event->key()==Qt::Key_Delete || event->key()==Qt::Key_Backspace) && map_ && onDeleteSelection &&
        !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
        if (!event->isAutoRepeat()) {
            cancelInteraction();
            onDeleteSelection();
        }
        event->accept();
        return;
    }
    if (event->key()==Qt::Key_Escape && cancelInteraction()) { event->accept(); return; }
    if (event->key()==Qt::Key_Escape && tileSelection_.isValid()) {
        setTileSelection({});
        event->accept();
        return;
    }
    if (event->key()==Qt::Key_Space && !event->isAutoRepeat()) { spacePan_=true; event->accept(); return; }
    if (event->key()==Qt::Key_F && event->modifiers()==Qt::NoModifier) { frameSelection(); event->accept(); return; }
    QWidget::keyPressEvent(event);
}

void MapCanvas::keyReleaseEvent(QKeyEvent* event) {
    if (event->key()==Qt::Key_Space && !event->isAutoRepeat()) { spacePan_=false; event->accept(); return; }
    QWidget::keyReleaseEvent(event);
}

void MapCanvas::focusOutEvent(QFocusEvent* event) {
    cancelInteraction();
    QWidget::focusOutEvent(event);
}

void MapCanvas::hideEvent(QHideEvent* event) {
    cancelInteraction();
    QWidget::hideEvent(event);
}

void MapCanvas::wheelEvent(QWheelEvent* event) {
    if ((!map_ && !sceneOriginVisible_) || drag_) return;
    const auto anchor=canvasToMap(event->position());
    zoom_=std::clamp(zoom_*std::pow(1.15,event->angleDelta().y()/120.),.05,6.);
    center_+=anchor-canvasToMap(event->position());
    frameDirty_=true;
    update();
}

}
