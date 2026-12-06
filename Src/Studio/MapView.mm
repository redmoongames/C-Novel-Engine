#import "Studio/MapView.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include "World/Map2D.hpp"
#include "Studio/MapPlacement.hpp"
#import "Studio/Appearance.hpp"

using cn::Json;
namespace fs = std::filesystem;
namespace studio = cn::studio;
namespace {
NSString* str(const std::string& value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding] ?: @"";
}

NSColor* rgb(int r,int g,int b,CGFloat alpha=1) {
    return [NSColor colorWithSRGBRed:r/255. green:g/255. blue:b/255. alpha:alpha];
}

struct Atlas {
    int first, columns, tile, stride, margin;
    __strong NSImage* image;
};

NSRect cocoaRect(SDL_FRect rect) { return NSMakeRect(rect.x, rect.y, rect.w, rect.h); }

struct SceneMarker {
    std::string id, type;
    NSRect rect;
    int layer;
    bool light;
};

struct SelectionVisual {
    std::string id;
    studio::MoveObject object;
    SDL_FRect footprint;
    int layer;
    bool player;
};

enum class LightHandle { RadiusX, RadiusY, Intensity, Falloff };

struct LightGizmo {
    NSRect bounds;
    NSPoint xHandle, yHandle;
    NSRect panel;
    NSRect track(CGFloat y) const { return NSMakeRect(panel.origin.x+8,panel.origin.y+y,panel.size.width-16,3); }
};
struct LightHandleDrag {
    std::size_t index;
    LightHandle handle;
    cn::SceneLight original, value;
    LightGizmo controls;
    NSPoint pointer;
    bool inside=true;
};

bool sameLightControls(const cn::SceneLight& a,const cn::SceneLight& b) {
    return a.radius.x==b.radius.x && a.radius.y==b.radius.y &&
        a.color.a==b.color.a && a.edgeSoftness==b.edgeSoftness;
}

void markers(const Json& nodes,const std::set<std::string>& hidden,std::vector<SceneMarker>& output) {
    for (const auto& node : nodes) {
        if (!node.value("enabled",true) || hidden.contains(node.at("id").get<std::string>())) continue;
        if (node.contains("x") && node.contains("y")) {
            const auto type=cn::sceneObjectType(node);
            const CGFloat side=type=="Furniture"?24:12;
            const auto x=node.at("x").get<double>(), y=node.at("y").get<double>();
            const auto width=type=="Camera"?side:node.value("width",side);
            const auto height=type=="Camera"?side:node.value("height",side);
            const bool light = type=="Light" || type=="Light2D" || (type=="Object" && node.contains("lightSource") && !node.contains("sprite"));
            output.push_back({node.at("id"),type,NSMakeRect(light ? x-width/2 : x,light ? y-height/2 : y,width,height),
                              cn::objectLayer(node),light});
        }
        if (node.contains("children")) markers(node.at("children"),hidden,output);
    }
}
}

@implementation CNMapView {
    Json _map;
    fs::path _file;
    fs::path _project;
    fs::file_time_type _modified;
    std::vector<Atlas> _atlases;
    std::vector<std::uint8_t> _walls;
    std::set<std::string> _locked;
    std::vector<NSRect> _hiddenFurniture;
    std::vector<SceneMarker> _markers;
    std::vector<SelectionVisual> _selectionVisuals;
    std::set<std::string,std::less<>> _selection;
    NSMutableDictionary<NSString*,NSImage*>* _images;
    NSString* _playerMaskPath;
    NSBitmapImageRep* _playerMask;
    NSString* _selected;
    NSInteger _tile,_columns,_rows;
    CGFloat _zoom;
    NSPoint _offset, _drag;
    BOOL _tiled;
    BOOL _hasView;
    BOOL _space;
    BOOL _spacePanDrag;
    std::optional<cn::Map2D> _world;
    std::unique_ptr<SDL_Surface, std::integral_constant<decltype(&SDL_DestroySurface), &SDL_DestroySurface>> _worldSurface;
    std::unique_ptr<SDL_Renderer, std::integral_constant<decltype(&SDL_DestroyRenderer), &SDL_DestroyRenderer>> _worldRenderer;
    std::unique_ptr<cn::MapRenderer> _worldDraw;
    NSString* _moveID;
    NSPoint _moveStart;
    std::optional<studio::MoveObject> _moving;
    std::optional<studio::MovePosition> _destination;
    std::optional<cn::Map2D> _moveBackdrop, _moveCollisions;
    std::optional<std::size_t> _dragLightIndex;
    std::optional<LightHandleDrag> _lightDrag;
    cn::SceneLight _dragLightOriginal;
    SDL_FPoint _dragLightPosition;
    NSTimeInterval _lastDragLightUpdate;
    NSTimer* _dragLightTimer;
    NSImage* _moveBackground;
    NSRect _moveBackgroundFrame;
    CGFloat _moveBackgroundZoom;
    BOOL _moveBackgroundLit;
    std::optional<cn::Project> _moveProject;
    Json _sourceMap, _visibleMap, _gameVariables, _sceneVariables;
    NSPoint _lastMovePointer;
    BOOL _pointerOnCanvas;
    id _moveMonitor;
    std::optional<NSRect> _cameraFrame;
    std::uint32_t _brushTile;
}

- (instancetype)initWithFrame:(NSRect)frame {
    if ((self=[super initWithFrame:frame])) {
        _zoom=1;
        _previewLighting=YES;
        _dragLightingFPS=10;
        _scrollSensitivity=studio::defaultSceneScrollSensitivity;
        _visibleLayers=cn::allLayers;
        _images=[NSMutableDictionary dictionary];
    }
    return self;
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)resignFirstResponder {
    [self cancelMove];
    [self setSpacePan:NO];
    return [super resignFirstResponder];
}
- (void)dealloc {
    [_dragLightTimer invalidate];
    if (_moveMonitor) [NSEvent removeMonitor:_moveMonitor];
    [NSNotificationCenter.defaultCenter removeObserver:self];
}
- (void)setHidden:(BOOL)hidden {
    if (hidden) {
        [self cancelMove];
        [self setSpacePan:NO];
    }
    [super setHidden:hidden];
}
- (void)viewWillMoveToWindow:(NSWindow*)window {
    if (window!=self.window) {
        [self cancelMove];
        [self setSpacePan:NO];
    }
    [super viewWillMoveToWindow:window];
}
- (void)showProject:(const cn::Project&)project document:(const cn::Document&)document {
    if (_lightDrag) [self cancelMove];
    _selected=str(document.selected);
    _selection.clear();
    for (const auto& id : document.selection()) _selection.insert(id);
    _selectionVisuals.clear();
    _locked=document.editorLocked;
    const auto* node=cn::findMap2D(document.data.at("objects"));
    _cameraFrame.reset();
    if (node && !project.locked()) {
        auto preview = *node;
        const auto hide = [&](const auto& visit, Json& entries) -> void {
            for (auto& item : entries) {
                if (document.editorHidden.contains(item.at("id").get<std::string>())) item["enabled"] = false;
                if (item.contains("children")) visit(visit, item.at("children"));
            }
        };
        if (preview.contains("children")) hide(hide, preview.at("children"));
        const auto game = cn::variableDefaults(project.data);
        const auto local = cn::variableDefaults(document.data);
        if (_moveID && ![_moveID isEqualToString:_selected]) [self cancelMove];
        if (_moving && (_sourceMap!=*node || _visibleMap!=preview || _gameVariables!=game ||
                        _sceneVariables!=local || _locked.contains(_moveID.UTF8String))) {
            [self cancelMove];
        }
        _sourceMap=*node;
        _visibleMap=std::move(preview);
        _moveProject=project;
        _gameVariables=game;
        _sceneVariables=local;
        _world=cn::loadMap2D(project,_visibleMap);
        studio::applyPlacementVariables(*_world,game,local);
        if (const auto* camera = cn::findNode(document.data.at("objects"), document.selected);
            camera && cn::sceneObjectType(*camera) == "Camera") {
            const auto width = camera->value("width",480.f), height = camera->value("height",270.f);
            const auto center = camera->value("follow", true)
                ? _world->spawn : SDL_FPoint{camera->value("x", width / 2), camera->value("y", height / 2)};
            const auto x = cn::cameraOffset(center.x, width, _world->columns * _world->tileWidth);
            const auto y = cn::cameraOffset(center.y, height, _world->rows * _world->tileHeight);
            _cameraFrame = NSMakeRect(x,y,width,height);
        }
    } else {
        [self cancelMove];
        _world.reset();
        _moveProject.reset();
    }
    if (!node) {
        _map=Json();
        _file.clear();
        _markers.clear();
        [self setNeedsDisplay:YES];
        return;
    }
    const auto file=project.asset(node->at("asset"));
    const auto modified=fs::last_write_time(file);
    const auto changed=file!=_file;
    if (changed || modified!=_modified) {
        [self cancelMove];
        auto data=cn::readJson(file);
        std::vector<Atlas> atlases;
        const auto tiled=file.extension()==".tmj";
        if (tiled) {
            for (const auto& item : data.at("tilesets")) {
                if (!item.contains("source")) continue;
                const auto definition=fs::weakly_canonical(file.parent_path()/item.at("source").get<std::string>());
                if (!cn::containsPath(project.root(),definition)) continue;
                const auto info=cn::readJson(definition);
                if (!info.contains("image")) continue;
                const auto image=fs::weakly_canonical(definition.parent_path()/info.at("image").get<std::string>());
                if (!cn::containsPath(project.root(),image)) continue;
                const auto tile=info.at("tilewidth").get<int>();
                atlases.push_back({item.at("firstgid"),info.at("columns"),tile,tile+info.value("spacing",0),info.value("margin",0),
                                   [[NSImage alloc] initWithContentsOfFile:str(image.string())]});
            }
            std::sort(atlases.begin(),atlases.end(),[](auto& a,auto& b){return a.first>b.first;});
        }
        _tile=data.at(tiled?"tilewidth":"tileSize");
        _columns=data.at("width");
        _rows=data.at("height");
        if (_tile<=0 || _columns<=0 || _rows<=0) throw std::runtime_error("Invalid map dimensions");
        _map=std::move(data);
        _tiled=tiled;
        _atlases=std::move(atlases);
        _modified=modified;
        _file=file;
        _project=project.root();
        [_images removeAllObjects];
    }
    if (!_tiled) _walls=cn::wallCells(_map,node->value("wallCells",Json::object()));
    _markers.clear();
    if (node->contains("children")) {
        markers(node->at("children"),document.editorHidden,_markers);
        std::vector<SceneMarker> all;
        markers(node->at("children"),{},all);
        if (_world) for (auto& marker : _markers) {
            if (const auto view = _world->furniture.find(marker.id); view != _world->furniture.end()) {
                marker.rect=cocoaRect(view->second.artwork);
            }
            if (marker.type=="Player")
                marker.rect=cocoaRect(studio::playerCellBounds(*_world,_world->spawn));
            if (marker.type=="Door2D") {
                const auto door=std::find_if(_world->doors.begin(),_world->doors.end(),[&](const auto& entry){return entry.id==marker.id;});
                if (door!=_world->doors.end()) marker.rect=NSMakeRect(door->bounds.x,door->bounds.y,door->bounds.w,door->bounds.h);
            }
            if (_selection.contains(marker.id) && (marker.type=="Furniture" || marker.type=="Object" || marker.type=="Player" ||
                marker.type=="Door2D" || marker.type=="Interaction2D")) {
                if (const auto* selected=cn::findNode(node->at("children"),marker.id)) {
                    auto object=studio::movingObject(*_world,*selected);
                    const bool player=marker.type=="Player";
                    const auto footprint=player?studio::playerCellBounds(*_world,_world->spawn):object.footprint;
                    _selectionVisuals.push_back({marker.id,std::move(object),footprint,marker.layer,player});
                }
            }
        }
        _hiddenFurniture.clear();
        for (const auto& marker : all)
            if (marker.type=="Furniture" && document.editorHidden.contains(marker.id)) _hiddenFurniture.push_back(marker.rect);
    }
    if (changed) {
        self.tileBrushLayer = nil;
        if (_worldRenderer) _worldDraw = std::make_unique<cn::MapRenderer>();
        _hasView=NO;
        [self frameSelection];
    }
    [self setNeedsDisplay:YES];
}

- (void)frameSelection {
    const auto width=_columns*_tile;
    const auto height=_rows*_tile;
    const auto bounds=self.bounds;
    if (!width || !height || bounds.size.width<20 || bounds.size.height<20) return;
    const auto found=std::find_if(_markers.begin(),_markers.end(),[&](const auto& marker){return [str(marker.id) isEqualToString:_selected];});
    NSRect groupBounds=NSZeroRect;
    if (_selection.size()>1) for (const auto& marker : _markers) {
        if (_selection.contains(marker.id) && (self.visibleLayers&cn::layerBit(marker.layer)))
            groupBounds=NSUnionRect(groupBounds,marker.rect);
    }
    if (!NSIsEmptyRect(groupBounds)) {
        _zoom=std::clamp<CGFloat>(std::min((NSWidth(bounds)-36)/(NSWidth(groupBounds)+48),
                                         (NSHeight(bounds)-36)/(NSHeight(groupBounds)+48)),.025,4.);
        _offset=NSMakePoint(NSMidX(bounds)-NSMidX(groupBounds)*_zoom,NSMidY(bounds)-NSMidY(groupBounds)*_zoom);
    } else if (const auto index=[self selectedLightIndex]) {
        const auto& light=_world->lights[*index].emitter;
        _zoom=std::clamp<CGFloat>(std::min((NSWidth(bounds)-36)/(2*light.radius.x),
                                         (NSHeight(bounds)-36)/(2*light.radius.y)),.025,4.);
        _offset=NSMakePoint(NSMidX(bounds)-light.center.x*_zoom,NSMidY(bounds)-light.center.y*_zoom);
    } else if (found != _markers.end()) {
        _zoom=std::min<CGFloat>(4,std::max<CGFloat>(0.5,bounds.size.width/(found->rect.size.width+160)));
        _offset=NSMakePoint(NSMidX(bounds)-NSMidX(found->rect)*_zoom,NSMidY(bounds)-NSMidY(found->rect)*_zoom);
    } else if (_tiled && width>960) {
        const auto player=std::find_if(_markers.begin(),_markers.end(),[](const auto& marker){return marker.type=="Player";});
        _zoom=1;
        _offset=player==_markers.end()?NSMakePoint(NSMidX(bounds)-width/2.,NSMidY(bounds)-height/2.):
            NSMakePoint(NSMidX(bounds)-NSMidX(player->rect),NSMidY(bounds)-NSMidY(player->rect));
    } else {
        _zoom=std::clamp<CGFloat>(std::min((bounds.size.width-24)/width,(bounds.size.height-24)/height),.15,3.);
        _offset=NSMakePoint(NSMidX(bounds)-width*_zoom/2,NSMidY(bounds)-height*_zoom/2);
    }
    _hasView=YES;
    [self setNeedsDisplay:YES];
}

- (void)drawTiled:(NSRect)visible {
    for (const auto& layer : _map.at("layers")) {
        const auto name=layer.value("name",std::string{});
        if (layer.value("type",std::string{}) == "tilelayer" && layer.contains("data") && layer.at("data").is_array()) {
            const auto& data=layer.at("data");
            const auto left=std::max<NSInteger>(0,std::floor(NSMinX(visible)/_tile));
            const auto top=std::max<NSInteger>(0,std::floor(NSMinY(visible)/_tile));
            const auto right=std::min<NSInteger>(_columns,std::ceil(NSMaxX(visible)/_tile));
            const auto bottom=std::min<NSInteger>(_rows,std::ceil(NSMaxY(visible)/_tile));
            for (auto y=top;y<bottom;++y) for (auto x=left;x<right;++x) {
                const auto index=static_cast<std::size_t>(y*_columns+x);
                if (index>=data.size()) continue;
                const auto flags=data[index].get<std::uint32_t>();
                const auto gid=static_cast<int>(flags&0x0FFFFFFF);
                if (!gid) continue;
                for (const auto& atlas : _atlases) {
                    if (gid<atlas.first || !atlas.columns || !atlas.image) continue;
                    const auto id=gid-atlas.first;
                    const auto sx=atlas.margin+(id%atlas.columns)*atlas.stride;
                    const auto sy=atlas.margin+(id/atlas.columns)*atlas.stride;
                    const auto src=NSMakeRect(sx,atlas.image.size.height-sy-atlas.tile,atlas.tile,atlas.tile);
                    const auto dst=NSMakeRect(x*_tile,y*_tile,_tile,_tile);
                    if (flags&0xC0000000U) {
                        [NSGraphicsContext saveGraphicsState];
                        const auto cg=NSGraphicsContext.currentContext.CGContext;
                        CGContextTranslateCTM(cg,NSMidX(dst),NSMidY(dst));
                        CGContextScaleCTM(cg,flags&0x80000000U?-1:1,flags&0x40000000U?-1:1);
                        [atlas.image drawInRect:NSMakeRect(-_tile/2.,-_tile/2.,_tile,_tile) fromRect:src
                            operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
                        [NSGraphicsContext restoreGraphicsState];
                    } else {
                        [atlas.image drawInRect:dst fromRect:src operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
                    }
                    break;
                }
            }
        }
        if (name!="props_depth" || !layer.contains("objects")) continue;
        for (const auto& object : layer.at("objects")) {
            const auto rect=NSMakeRect(object.value("x",0.),object.value("y",0.),object.value("width",0.),object.value("height",0.));
            if (!NSIntersectsRect(rect,visible)) continue;
            if (std::any_of(_hiddenFurniture.begin(),_hiddenFurniture.end(),[&](NSRect hidden){return NSEqualRects(rect,hidden);})) continue;
            for (const auto& prop : object.value("properties",Json::array())) {
                if (prop.at("name")!="sprite" || !prop.at("value").is_string()) continue;
                const auto file=fs::weakly_canonical(_project/"Assets"/"Mansion"/prop.at("value").get<std::string>());
                if (!cn::containsPath(_project,file)) continue;
                NSString* key=str(file.string());
                NSImage* image=_images[key];
                if (!image) {
                    image=[[NSImage alloc] initWithContentsOfFile:key];
                    if (image) _images[key]=image;
                }
                if (!image) continue;
                const auto src=NSMakeRect(0,std::max<CGFloat>(0,image.size.height-rect.size.height),
                    std::min(image.size.width,rect.size.width),std::min(image.size.height,rect.size.height));
                [image drawInRect:rect fromRect:src operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
            }
        }
    }
}

- (BOOL)showsObjectSelection:(const SelectionVisual&)visual {
    return !_moving && (self.visibleLayers&cn::layerBit(visual.layer))!=0;
}

- (void)drawWorld:(NSRect)visible {
    const auto width = int(std::ceil(self.bounds.size.width)), height = int(std::ceil(self.bounds.size.height));
    if (width < 1 || height < 1) return;
    if (_moveBackground && NSEqualRects(visible,_moveBackgroundFrame) && _zoom==_moveBackgroundZoom &&
        self.previewLighting==_moveBackgroundLit) {
        [_moveBackground drawInRect:visible fromRect:NSZeroRect operation:NSCompositingOperationCopy
                           fraction:1 respectFlipped:YES hints:nil];
        return;
    }
    if (!_worldSurface || _worldSurface->w != width || _worldSurface->h != height) {
        _worldDraw.reset();
        _worldRenderer.reset();
        _worldSurface.reset(SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGBA32));
        if (!_worldSurface) throw std::runtime_error(SDL_GetError());
        _worldRenderer.reset(SDL_CreateSoftwareRenderer(_worldSurface.get()));
        if (!_worldRenderer) throw std::runtime_error(SDL_GetError());
        _worldDraw = std::make_unique<cn::MapRenderer>();
    }
    SDL_SetRenderDrawColor(_worldRenderer.get(), 42, 42, 42, 255);
    SDL_RenderClear(_worldRenderer.get());
    const auto& world=_moveBackdrop?*_moveBackdrop:*_world;
    std::vector<std::string_view> suppressed;
    for (const auto& visual : _selectionVisuals)
        if ([self showsObjectSelection:visual]) suppressed.push_back(visual.id);
    std::sort(suppressed.begin(),suppressed.end());
    _worldDraw->draw(_worldRenderer.get(), world,
                     {{float(visible.origin.x), float(visible.origin.y)}, width, height, float(_zoom), self.visibleLayers, {}, suppressed},
                     world.spawn, world.playerFacing, self.previewLighting);
    SDL_RenderPresent(_worldRenderer.get());
    auto bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:width pixelsHigh:height
        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:0 bitsPerPixel:32];
    if (!bitmap.bitmapData) throw std::runtime_error("Could not allocate map preview");
    for (int row = 0; row < height; ++row) {
        std::memcpy(bitmap.bitmapData + row * bitmap.bytesPerRow,
                    static_cast<const unsigned char*>(_worldSurface->pixels) + row * _worldSurface->pitch, width * 4);
    }
    const NSRect frame{visible.origin, {width / _zoom, height / _zoom}};
    auto image = [[NSImage alloc] initWithSize:NSMakeSize(width, height)];
    [image addRepresentation:bitmap];
    if (_moving || _lightDrag) {
        _moveBackground=image;
        _moveBackgroundFrame=visible;
        _moveBackgroundZoom=_zoom;
        _moveBackgroundLit=self.previewLighting;
    }
    [image drawInRect:frame fromRect:NSZeroRect operation:NSCompositingOperationCopy fraction:1 respectFlipped:YES hints:nil];
}

- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    [NSGraphicsContext saveGraphicsState];
    const auto context=NSGraphicsContext.currentContext.CGContext;
    CGContextClipToRect(context,self.bounds);
    [cn::studio::color(cn::studio::Surface::Field) setFill];
    NSRectFill(self.bounds);
    if (_map.is_null()) { [NSGraphicsContext restoreGraphicsState]; return; }
    if (!_hasView) [self frameSelection];
    NSGraphicsContext.currentContext.imageInterpolation=NSImageInterpolationNone;
    CGContextTranslateCTM(context,_offset.x,_offset.y);
    CGContextScaleCTM(context,_zoom,_zoom);
    const auto visible=NSMakeRect(-_offset.x/_zoom,-_offset.y/_zoom,self.bounds.size.width/_zoom,self.bounds.size.height/_zoom);
    if (_world) {
        try {
            [self drawWorld:visible];
        } catch (const std::exception& error) {
            [str(error.what()) drawAtPoint:visible.origin withAttributes:@{NSForegroundColorAttributeName:NSColor.systemRedColor,
                NSFontAttributeName:[NSFont systemFontOfSize:cn::studio::textSize(13)]}];
        }
    } else if (_tiled) {
        [self drawTiled:visible];
    } else {
        [cn::studio::color(cn::studio::Surface::Panel) setFill];
        NSRectFill(NSMakeRect(0,0,_columns*_tile,_rows*_tile));
        [rgb(150,150,150,.25) setStroke];
        NSBezierPath* grid=[NSBezierPath bezierPath];
        grid.lineWidth=.6/_zoom;
        for (NSInteger x=0;x<=_columns;++x) {
            [grid moveToPoint:NSMakePoint(x*_tile,0)];
            [grid lineToPoint:NSMakePoint(x*_tile,_rows*_tile)];
        }
        for (NSInteger y=0;y<=_rows;++y) {
            [grid moveToPoint:NSMakePoint(0,y*_tile)];
            [grid lineToPoint:NSMakePoint(_columns*_tile,y*_tile)];
        }
        [grid stroke];
        [rgb(83,83,83) setFill];
        for (NSInteger y=0;y<_rows;++y) for (NSInteger x=0;x<_columns;++x)
            if (_walls[y*_columns+x]) NSRectFill(NSMakeRect(x*_tile,y*_tile,_tile,_tile));
    }
    if (_cameraFrame) {
        [cn::studio::color(cn::studio::Surface::Accent) setStroke];
        auto outline = [NSBezierPath bezierPathWithRect:*_cameraFrame];
        outline.lineWidth = 1.5 / _zoom;
        [outline stroke];
    }
    for (const auto& marker : _markers) {
        if (!(self.visibleLayers & cn::layerBit(marker.layer))) continue;
        if (_moving && [str(marker.id) isEqualToString:_moveID]) continue;
        if (_world && marker.light) {
            [rgb(255,209,139) setStroke];
            [[NSBezierPath bezierPathWithOvalInRect:NSInsetRect(marker.rect, 2, 2)] stroke];
        } else if (_world && marker.type=="Object" && !_world->furniture.contains(marker.id)) {
            [rgb(238,186,122) setStroke];
            [NSBezierPath strokeRect:NSInsetRect(marker.rect,3,3)];
        } else if (!_world && (marker.type!="Furniture" || !_tiled)) {
            [(marker.type=="Player"?rgb(111,199,177):marker.type=="Furniture"?rgb(159,112,71):rgb(238,186,122)) setFill];
            NSRectFill(marker.rect);
        }
        if (_selection.contains(marker.id) &&
            std::none_of(_selectionVisuals.begin(),_selectionVisuals.end(),[&](const auto& visual) {
                return visual.id==marker.id && [self showsObjectSelection:visual];
            })) {
            [cn::studio::color(cn::studio::Surface::Accent) setStroke];
            NSBezierPath* outline=[NSBezierPath bezierPathWithRect:NSInsetRect(marker.rect,-2,-2)];
            outline.lineWidth=2/_zoom;
            [outline stroke];
        }
    }
    for (const auto& visual : _selectionVisuals)
        if ([self showsObjectSelection:visual]) [self drawObjectSelection:visual];
    if (_moving && _destination && _pointerOnCanvas) [self drawMove];
    [NSGraphicsContext restoreGraphicsState];
    if (_moving) [self drawMoveHint];
    [self drawLightGizmo];
}

- (void)drawGhostSprites:(const studio::MoveObject&)object offset:(NSPoint)offset tint:(NSColor*)tint {
    const auto context=NSGraphicsContext.currentContext.CGContext;
    for (const auto& sprite : object.sprites) {
        const auto path=str(sprite.image.string());
        auto image=_images[path];
        if (!image) {
            image=[[NSImage alloc] initWithContentsOfFile:path];
            if (image) _images[path]=image;
        }
        if (!image) continue;
        auto destination=NSOffsetRect(cocoaRect(sprite.bounds),offset.x,offset.y);
        auto source=NSZeroRect;
        if (sprite.source) {
            source=cocoaRect(*sprite.source);
            source.origin.y=image.size.height-NSMaxY(source);
        }
        [NSGraphicsContext saveGraphicsState];
        CGContextSetAlpha(context,.66);
        CGContextBeginTransparencyLayer(context,nullptr);
        if (sprite.flipX) {
            CGContextTranslateCTM(context,NSMidX(destination),0);
            CGContextScaleCTM(context,-1,1);
            destination.origin.x=-destination.size.width/2;
        }
        [image drawInRect:destination fromRect:source operation:NSCompositingOperationSourceOver
                 fraction:1 respectFlipped:YES hints:nil];
        [[tint colorWithAlphaComponent:.68] setFill];
        NSRectFillUsingOperation(destination,NSCompositingOperationSourceAtop);
        CGContextEndTransparencyLayer(context);
        [NSGraphicsContext restoreGraphicsState];
    }
}

- (void)drawGhostDoor:(const studio::MoveObject&)object footprint:(NSRect)footprint tint:(NSColor*)tint {
    if (object.rule==studio::MoveObject::Rule::WallOpening && object.sprites.empty()) {
        auto leaf=footprint;
        if (object.vertical) { leaf.origin.x=NSMidX(footprint)-3; leaf.size.width=6; }
        else { leaf.origin.y=NSMidY(footprint)-3; leaf.size.height=6; }
        [[tint colorWithAlphaComponent:.5] setFill];
        NSRectFillUsingOperation(leaf,NSCompositingOperationSourceOver);
    }
}

- (void)drawObjectSelection:(const SelectionVisual&)selection {
    const auto& object=selection.object;
    const auto tint=cn::studio::color(cn::studio::Surface::Accent);
    const auto footprint=cocoaRect(selection.footprint);
    [self drawGhostSprites:object offset:NSZeroPoint tint:tint];
    [self drawGhostDoor:object footprint:footprint tint:tint];
    if (selection.player && object.sprites.empty()) {
        const auto origin=object.origin;
        [[tint colorWithAlphaComponent:.62] setFill];
        NSRectFillUsingOperation(NSMakeRect(origin.x-4,origin.y-8,8,12),NSCompositingOperationSourceOver);
        [[tint colorWithAlphaComponent:.8] setFill];
        NSRectFillUsingOperation(NSMakeRect(origin.x-3,origin.y-11,6,6),NSCompositingOperationSourceOver);
    }

    auto outline=[NSBezierPath bezierPathWithRect:footprint];
    outline.lineWidth=1.5/_zoom;
    [tint setStroke];
    [outline stroke];

    auto subdivisions=[NSBezierPath bezierPath];
    subdivisions.lineWidth=.8/_zoom;
    for (int col=1;col<_world->columns;++col) {
        const auto x=NSMinX(footprint)+col*_world->tileWidth;
        if (x>=NSMaxX(footprint)) break;
        [subdivisions moveToPoint:NSMakePoint(x,NSMinY(footprint))];
        [subdivisions lineToPoint:NSMakePoint(x,NSMaxY(footprint))];
    }
    for (int row=1;row<_world->rows;++row) {
        const auto y=NSMinY(footprint)+row*_world->tileHeight;
        if (y>=NSMaxY(footprint)) break;
        [subdivisions moveToPoint:NSMakePoint(NSMinX(footprint),y)];
        [subdivisions lineToPoint:NSMakePoint(NSMaxX(footprint),y)];
    }
    [[tint colorWithAlphaComponent:.65] setStroke];
    [subdivisions stroke];
}

- (void)drawMove {
    const auto& object=*_moving;
    const auto& target=*_destination;
    const auto tint=target.problem.empty()?rgb(82,229,146):rgb(252,103,109);
    const auto dx=target.position.x-object.origin.x, dy=target.position.y-object.origin.y;
    [self drawGhostSprites:object offset:NSMakePoint(dx,dy) tint:tint];
    auto footprint=cocoaRect(target.footprint);
    [self drawGhostDoor:object footprint:footprint tint:tint];
    if (footprint.size.width<5 && footprint.size.height<5) footprint=NSInsetRect(footprint,-5,-5);
    [[tint colorWithAlphaComponent:.23] setFill];
    NSRectFillUsingOperation(footprint,NSCompositingOperationSourceOver);
    auto outline=[NSBezierPath bezierPathWithRect:footprint];
    outline.lineWidth=1.5/_zoom;
    if (!target.problem.empty()) {
        const CGFloat dash[]={4/_zoom,3/_zoom};
        [outline setLineDash:dash count:2 phase:0];
    }
    [tint setStroke];
    [outline stroke];
}

- (void)drawMoveHint {
    NSString* hint=@"Отпускание за пределами холста отменит перенос";
    if (_pointerOnCanvas && _destination) {
        const auto problem=_destination->problem;
        hint=problem.empty()?@"Отпустите ЛКМ, чтобы поставить · Esc — отменить":
            [NSString stringWithFormat:@"%@ · отпускание ЛКМ отменит перенос",str(std::string(problem))];
    }
    const auto style=@{NSFontAttributeName:[NSFont systemFontOfSize:studio::textSize(13)],
                       NSForegroundColorAttributeName:NSColor.whiteColor};
    const auto size=[hint sizeWithAttributes:style];
    const auto width=std::min(NSWidth(self.bounds)-16,size.width+20);
    const auto rect=NSMakeRect(8,NSHeight(self.bounds)-size.height-21,width,size.height+12);
    if (width<=0) return;
    [rgb(19,22,22,.92) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:4 yRadius:4] fill];
    [hint drawInRect:NSInsetRect(rect,10,5) withAttributes:style];
}

- (NSPoint)mapPoint:(NSEvent*)event {
    const auto point=[self convertPoint:event.locationInWindow fromView:nil];
    return NSMakePoint((point.x-_offset.x)/_zoom,(point.y-_offset.y)/_zoom);
}

- (NSArray<NSString*>*)paintableLayers {
    auto layers = [NSMutableArray<NSString*> array];
    if (_world && _world->tiled) {
        for (const auto* group : {&_world->back, &_world->front})
            for (const auto& layer : *group)
                [layers addObject:str(layer.name)];
    }
    return layers;
}

- (void)setTileBrushLayer:(NSString*)layer {
    if (layer.length) [self cancelMove];
    _tileBrushLayer = [layer copy];
    _brushTile = 0;
}

- (void)startTileBrush:(NSString*)layer gid:(std::uint32_t)gid {
    self.tileBrushLayer = layer;
    _brushTile = gid;
}

- (BOOL)hitsPlayerSprite:(NSPoint)point {
    if (!_world || _world->playerImage.empty()) return NO;
    const auto sprite=cn::playerSprite(*_world,_world->spawn,_world->playerFacing);
    if (!NSPointInRect(point,cocoaRect(sprite.bounds))) return NO;
    const auto path=str(sprite.image.string());
    if (![_playerMaskPath isEqualToString:path]) {
        _playerMaskPath=path;
        auto raw=[NSData dataWithContentsOfFile:path];
        _playerMask=raw?[NSBitmapImageRep imageRepWithData:raw]:nil;
    }
    if (!_playerMask) return NO;
    const auto source=sprite.source.value_or(SDL_FRect{0,0,float(_playerMask.pixelsWide),float(_playerMask.pixelsHigh)});
    const auto x=NSInteger(source.x+(point.x-sprite.bounds.x)*source.w/sprite.bounds.w);
    const auto y=NSInteger(source.y+(point.y-sprite.bounds.y)*source.h/sprite.bounds.h);
    if (x<0 || y<0 || x>=_playerMask.pixelsWide || y>=_playerMask.pixelsHigh) return NO;
    return [_playerMask colorAtX:x y:y].alphaComponent>=.5;
}

- (std::optional<std::size_t>)selectedLightIndex {
    if (!_world || _selection.size()!=1 || !_selected.length || _locked.contains(_selected.UTF8String) || self.tileBrushLayer.length || self.paintMode) return std::nullopt;
    const auto selected=std::string_view(_selected.UTF8String);
    const auto marker=std::find_if(_markers.begin(),_markers.end(),[&](const auto& entry) {
        return entry.id==selected;
    });
    if (marker==_markers.end()) return std::nullopt;
    const auto light=std::find_if(_world->lights.begin(),_world->lights.end(),[&](const auto& entry) { return entry.id==selected; });
    if (light==_world->lights.end() || !(self.visibleLayers&cn::layerBit(light->layer))) return std::nullopt;
    return std::size_t(light-_world->lights.begin());
}

- (LightGizmo)lightGizmo:(const cn::SceneLight&)light {
    const auto center=NSMakePoint(light.center.x*_zoom+_offset.x,light.center.y*_zoom+_offset.y);
    const auto rx=light.radius.x*_zoom,ry=light.radius.y*_zoom;
    constexpr CGFloat panelWidth=158,panelHeight=58;
    const auto range=NSIntersectionRect(self.bounds,self.visibleRect);
    const auto insetX=std::max(NSMinX(range)+6,NSMaxX(range)-panelWidth-6);
    const auto insetY=std::max(NSMinY(range)+6,NSMaxY(range)-panelHeight-6);
    const auto x=std::clamp(center.x+15,NSMinX(range)+6,insetX);
    const auto y=std::clamp(center.y-panelHeight-12,NSMinY(range)+6,insetY);
    return {NSMakeRect(center.x-rx,center.y-ry,rx*2,ry*2),
            NSMakePoint(center.x+std::max<CGFloat>(rx,12),center.y),
            NSMakePoint(center.x,center.y+std::max<CGFloat>(ry,12)),
            NSMakeRect(x,y,panelWidth,panelHeight)};
}

- (void)drawLightGizmo {
    const auto index=[self selectedLightIndex];
    if (!index || _moving || _space) return;
    const auto& light=_lightDrag?_lightDrag->value:_world->lights[*index].emitter;
    const auto gizmo=_lightDrag?_lightDrag->controls:[self lightGizmo:light];
    const auto live=[self lightGizmo:light];
    auto outline=[NSBezierPath bezierPathWithOvalInRect:live.bounds];
    outline.lineWidth=1;
    const CGFloat dash[]{5,4};
    [outline setLineDash:dash count:2 phase:0];
    [rgb(12,12,12,.75) setStroke];
    outline.lineWidth=3;
    [outline stroke];
    [rgb(255,215,145,.9) setStroke];
    outline.lineWidth=1;
    [outline stroke];

    for (const auto& [point,title] : {std::pair{live.xHandle,@"X"},std::pair{live.yHandle,@"Y"}}) {
        [rgb(22,22,22) setFill];
        NSRectFill(NSMakeRect(point.x-5,point.y-5,10,10));
        [rgb(255,213,147) setFill];
        NSRectFill(NSMakeRect(point.x-3,point.y-3,6,6));
        [title drawAtPoint:NSMakePoint(point.x+8,point.y-7)
            withAttributes:@{NSFontAttributeName:[NSFont boldSystemFontOfSize:11],NSForegroundColorAttributeName:rgb(255,227,181)}];
    }
    [rgb(33,33,33,.98) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:gizmo.panel xRadius:4 yRadius:4] fill];
    auto text=@{NSFontAttributeName:[NSFont systemFontOfSize:11],NSForegroundColorAttributeName:rgb(224,224,224)};
    const auto track=[&](CGFloat base,NSString* title,double value) {
        const auto row=gizmo.track(base);
        [title drawAtPoint:NSMakePoint(NSMinX(row),NSMinY(row)-13) withAttributes:text];
        auto percent=[NSString stringWithFormat:@"%d%%",int(std::lround(100*value))];
        [percent drawAtPoint:NSMakePoint(NSMaxX(row)-[percent sizeWithAttributes:text].width,NSMinY(row)-13) withAttributes:text];
        [rgb(80,80,80) setFill];
        NSRectFill(row);
        [rgb(225,166,96) setFill];
        NSRectFill(NSMakeRect(row.origin.x,row.origin.y,row.size.width*value,row.size.height));
        NSRectFill(NSMakeRect(row.origin.x+row.size.width*value-2,row.origin.y-2,4,row.size.height+4));
    };
    track(20,@"Интенсивность",light.color.a);
    track(46,@"Рассеивание",light.edgeSoftness/100.);
}

- (BOOL)beginLightHandle:(NSEvent*)event {
    const auto index=[self selectedLightIndex];
    if (!index) return NO;
    const auto point=[self convertPoint:event.locationInWindow fromView:nil];
    const auto original=_world->lights[*index].emitter;
    const auto controls=[self lightGizmo:original];
    std::optional<LightHandle> handle;
    if (NSPointInRect(point,NSInsetRect(controls.track(20),-4,-6))) handle=LightHandle::Intensity;
    else if (NSPointInRect(point,NSInsetRect(controls.track(46),-4,-6))) handle=LightHandle::Falloff;
    else if (!NSPointInRect(point,controls.panel)) {
        if (std::hypot(point.x-controls.xHandle.x,point.y-controls.xHandle.y)<=9) handle=LightHandle::RadiusX;
        else if (std::hypot(point.x-controls.yHandle.x,point.y-controls.yHandle.y)<=9) handle=LightHandle::RadiusY;
    }
    if (!handle) return NO;
    _lightDrag=LightHandleDrag{*index,*handle,original,original,controls,point};
    _lastDragLightUpdate=0;
    [self observeMoveInterruptions];
    [self dragLightHandle:event];
    return YES;
}

- (void)dragLightHandle:(NSEvent*)event {
    auto& drag=*_lightDrag;
    const auto point=[self convertPoint:event.locationInWindow fromView:nil];
    drag.inside=NSPointInRect(point,NSIntersectionRect(self.bounds,self.visibleRect));
    if (!drag.inside) return;
    const auto prev=drag.value;
    switch (drag.handle) {
    case LightHandle::RadiusX:
    case LightHandle::RadiusY: {
        const auto axis=drag.handle==LightHandle::RadiusX;
        const auto initial=axis?drag.original.radius.x:drag.original.radius.y;
        const auto delta=axis?point.x-drag.pointer.x:point.y-drag.pointer.y;
        auto& current=axis?drag.value.radius.x:drag.value.radius.y;
        auto& paired=axis?drag.value.radius.y:drag.value.radius.x;
        const auto other=axis?drag.original.radius.y:drag.original.radius.x;
        const auto shift=!axis && drag.original.shape==cn::LightShape::Window?1.36:1.;
        current=std::clamp(initial+float(std::round(delta/(_zoom*shift))),1.f,4096.f);
        paired=(event.modifierFlags&NSEventModifierFlagShift)?std::clamp(other*current/initial,1.f,4096.f):other;
        if (drag.original.shape==cn::LightShape::Window)
            drag.value.center.y=drag.original.center.y+(drag.value.radius.y-drag.original.radius.y)*.36f;
        break;
    }
    case LightHandle::Intensity:
    case LightHandle::Falloff: {
        const auto intensity=drag.handle==LightHandle::Intensity;
        const auto rect=drag.controls.track(intensity?20:46);
        const auto percent=std::clamp(int(std::lround(100*(point.x-NSMinX(rect))/NSWidth(rect))),0,100);
        if (intensity) drag.value.color.a=percent/100.f;
        else drag.value.edgeSoftness=percent;
        break;
    }
    }
    if (!sameLightControls(prev,drag.value)) {
        [self updateLightHandlePreview];
        [self setNeedsDisplay:YES];
    }
}

- (void)updateLightHandlePreview {
    if (!_lightDrag || !_lightDrag->inside || !self.dragLightingFPS || !self.previewLighting || !_world->lighting) return;
    auto& drag=*_lightDrag;
    auto& light=_world->lights[drag.index];
    if (!light.enabled || sameLightControls(light.emitter,drag.value) || ![self takeDragLightingFrame]) return;
    light.emitter=drag.value;
    _moveBackground=nil;
    [self setNeedsDisplay:YES];
}

- (void)finishLightHandle:(NSEvent*)event {
    [self dragLightHandle:event];
    const auto drag=*_lightDrag;
    NSString* idValue=str(_world->lights[drag.index].id);
    [self cancelMove];
    if (!drag.inside || !self.onLightEdit || sameLightControls(drag.value,drag.original)) return;
    Json patch=Json::object();
    if (drag.value.radius.x!=drag.original.radius.x || drag.value.radius.y!=drag.original.radius.y) {
        patch["radius"]=drag.value.radius.x;
        patch["radius_y"]=drag.value.radius.y;
    }
    if (drag.value.color.a!=drag.original.color.a) patch["intensity"]=std::round(drag.value.color.a*100)/100.;
    if (drag.value.edgeSoftness!=drag.original.edgeSoftness) patch["edge_softness"]=drag.value.edgeSoftness;
    self.onLightEdit(idValue,patch);
}

- (void)mouseDown:(NSEvent*)event {
    if (self.onFocus) self.onFocus();
    [self.window makeFirstResponder:self];
    if (_space) {
        _drag=event.locationInWindow;
        _spacePanDrag=YES;
        [self updatePanCursor];
        return;
    }
    [self cancelMove];
    if ([self beginLightHandle:event]) return;
    const auto point=[self mapPoint:event];
    if (_world && self.tileBrushLayer.length) {
        const auto x = NSInteger(std::floor(point.x / _world->tileWidth));
        const auto y = NSInteger(std::floor(point.y / _world->tileHeight));
        if (x < 0 || y < 0 || x >= _world->columns || y >= _world->rows) return;
        for (const auto* layers : {&_world->back, &_world->front}) {
            for (const auto& layer : *layers) {
                if (![str(layer.name) isEqualToString:self.tileBrushLayer]) continue;
                const auto cell = layer.cells[y * layer.width + x];
                const bool wall = layer.name == "walls";
                if (event.modifierFlags & NSEventModifierFlagShift) _brushTile = cell;
                else if (self.onTile && (!wall || cell)) {
                    if (event.modifierFlags & NSEventModifierFlagOption) {
                        if (!wall && cell) self.onTile(self.tileBrushLayer, x, y, 0);
                    } else if (_brushTile && _brushTile != cell) self.onTile(self.tileBrushLayer, x, y, _brushTile);
                }
                return;
            }
        }
        return;
    }
    if (self.paintMode && !_tiled && !_map.is_null() && self.onPaint) {
        const NSInteger x=std::floor(point.x/_tile),y=std::floor(point.y/_tile);
        if (x>=0 && x<_columns && y>=0 && y<_rows) self.onPaint(x,y,(event.modifierFlags&NSEventModifierFlagOption)!=0);
        return;
    }
    const auto hit=[&](const SceneMarker& marker) {
        return (self.visibleLayers&cn::layerBit(marker.layer)) && !_locked.contains(marker.id) &&
            (NSPointInRect(point,marker.rect) || (marker.type=="Player" && [self hitsPlayerSprite:point]));
    };
    const auto selected=std::string(_selected.UTF8String ?: "");
    auto marker=std::find_if(_markers.rbegin(),_markers.rend(),[&](const auto& entry) {
        return entry.id==selected && hit(entry);
    });
    if (marker==_markers.rend()) marker=std::find_if(_markers.rbegin(),_markers.rend(),hit);
    const bool extend=(event.modifierFlags&NSEventModifierFlagShift)!=0;
    if (marker==_markers.rend()) {
        if (!extend && self.onClearSelection) self.onClearSelection();
        return;
    }
    NSString* key=str(marker->id);
    if (extend) {
        if (self.onToggleSelect) self.onToggleSelect(key);
        return;
    }
    const bool movable=_world && marker->type!="Camera";
    if (self.onSelect) self.onSelect(key);
    if (movable) {
        _moveID=key;
        _moveStart=point;
    }
}

- (void)otherMouseDown:(NSEvent*)event {
    if (_lightDrag) [self cancelMove];
    if (self.onFocus) self.onFocus();
    _drag=event.locationInWindow;
}
- (void)otherMouseDragged:(NSEvent*)event { [self pan:event]; }
- (void)beginMove {
    if (!_moveID || !_moveProject || !_world) return;
    try {
        const auto id=std::string(_moveID.UTF8String);
        const auto* node=cn::findNode(_sourceMap.at("children"),id);
        if (!node || _locked.contains(id)) { [self cancelMove]; return; }
        _moving=studio::movingObject(*_world,*node);
        _moveBackdrop=cn::loadMap2D(*_moveProject,_visibleMap,id);
        studio::applyPlacementVariables(*_moveBackdrop,_gameVariables,_sceneVariables);
        const auto light=std::find_if(_world->lights.begin(),_world->lights.end(),[&](const auto& entry){return entry.id==id;});
        if (light!=_world->lights.end()) {
            _dragLightIndex=_moveBackdrop->lights.size();
            _dragLightOriginal=light->emitter;
            _dragLightPosition=_moving->origin;
            _lastDragLightUpdate=0;
            _moveBackdrop->lights.push_back(*light);
        }
        if (_visibleMap!=_sourceMap) {
            _moveCollisions=cn::loadMap2D(*_moveProject,_sourceMap,id);
            studio::applyPlacementVariables(*_moveCollisions,_gameVariables,_sceneVariables);
        }
        [self observeMoveInterruptions];
    } catch (const std::exception& error) {
        NSLog(@"Не удалось начать перемещение: %@",str(error.what()));
        [self cancelMove];
    }
}

- (void)observeMoveInterruptions {
    if (_moveMonitor) return;
    __weak CNMapView* weakSelf=self;
    _moveMonitor=[NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown|NSEventMaskRightMouseDown|
                NSEventMaskOtherMouseDown|NSEventMaskScrollWheel handler:^NSEvent*(NSEvent* event) {
            CNMapView* view=weakSelf;
            if (view) {
                NSView* root=event.window.contentView;
                const auto point=root.superview?[root.superview convertPoint:event.locationInWindow fromView:nil]:event.locationInWindow;
                NSView* hit=[root hitTest:point];
                if (event.window!=view.window || (hit!=view && ![hit isDescendantOf:view])) [view cancelMove];
            }
            return event;
        }];
    auto center=NSNotificationCenter.defaultCenter;
    [center addObserver:self selector:@selector(moveInterrupted:) name:NSWindowDidResignKeyNotification object:self.window];
    [center addObserver:self selector:@selector(moveInterrupted:) name:NSMenuDidBeginTrackingNotification object:nil];
}

- (void)cancelMove {
    const bool redraw=_moving.has_value() || _lightDrag.has_value();
    if (_lightDrag && _world) _world->lights[_lightDrag->index].emitter=_lightDrag->original;
    _lightDrag.reset();
    _moveID=nil;
    _moving.reset();
    _destination.reset();
    [_dragLightTimer invalidate];
    _dragLightTimer=nil;
    _dragLightIndex.reset();
    _moveBackdrop.reset();
    _moveBackground=nil;
    _moveCollisions.reset();
    _pointerOnCanvas=NO;
    if (_moveMonitor) {
        [NSEvent removeMonitor:_moveMonitor];
        _moveMonitor=nil;
        auto center=NSNotificationCenter.defaultCenter;
        [center removeObserver:self name:NSWindowDidResignKeyNotification object:nil];
        [center removeObserver:self name:NSMenuDidBeginTrackingNotification object:nil];
    }
    if (redraw) [self setNeedsDisplay:YES];
}

- (void)moveInterrupted:(NSNotification*)notification { (void)notification; [self cancelMove]; }

- (void)updateMoveAt:(NSPoint)point {
    if (!_moving) return;
    _lastMovePointer=point;
    _pointerOnCanvas=NSPointInRect(point,self.visibleRect);
    if (_pointerOnCanvas) {
        const auto x=(point.x-_offset.x)/_zoom, y=(point.y-_offset.y)/_zoom;
        const auto origin=_moving->origin;
        const auto& world=_moveCollisions?*_moveCollisions:*_moveBackdrop;
        _destination=studio::movePosition(world,*_moving,origin.x+x-_moveStart.x,origin.y+y-_moveStart.y);
        if (x<0 || y<0 || x>=world.columns*world.tileWidth || y>=world.rows*world.tileHeight)
            _destination->problem="За пределами карты";
        [self updateDraggedLighting];
    }
    [self setNeedsDisplay:YES];
}

- (void)updateDraggedLighting {
    if (!_dragLightIndex || !self.dragLightingFPS || !self.previewLighting || !_moveBackdrop->lighting ||
        !_pointerOnCanvas || !_destination || !_destination->problem.empty()) return;
    auto& light=_moveBackdrop->lights[*_dragLightIndex];
    if (!light.enabled || !(self.visibleLayers&cn::layerBit(light.layer))) return;
    const auto position=_destination->position;
    if (position.x==_dragLightPosition.x && position.y==_dragLightPosition.y) return;
    if (![self takeDragLightingFrame]) return;
    const auto origin=_moving->origin;
    const float dx=position.x-origin.x,dy=position.y-origin.y;
    light.emitter.center={_dragLightOriginal.center.x+dx,_dragLightOriginal.center.y+dy};
    light.emitter.shadowOrigin={_dragLightOriginal.shadowOrigin.x+dx,_dragLightOriginal.shadowOrigin.y+dy};
    _dragLightPosition=position;
    _moveBackground=nil;
    [self setNeedsDisplay:YES];
}

- (BOOL)takeDragLightingFrame {
    const auto now=NSProcessInfo.processInfo.systemUptime;
    const auto delay=1./self.dragLightingFPS-(now-_lastDragLightUpdate);
    if (delay>0) {
        if (!_dragLightTimer) {
            __weak CNMapView* weakSelf=self;
            _dragLightTimer=[NSTimer timerWithTimeInterval:delay repeats:NO block:^(NSTimer* timer) {
                (void)timer;
                CNMapView* view=weakSelf;
                if (view) {
                    view->_dragLightTimer=nil;
                    if (view->_lightDrag) [view updateLightHandlePreview];
                    else [view updateDraggedLighting];
                }
            }];
            [NSRunLoop.mainRunLoop addTimer:_dragLightTimer forMode:NSRunLoopCommonModes];
        }
        return NO;
    }
    [_dragLightTimer invalidate];
    _dragLightTimer=nil;
    _lastDragLightUpdate=now;
    return YES;
}

- (void)setDragLightingFPS:(NSInteger)fps {
    _dragLightingFPS=std::clamp<NSInteger>(fps,0,30);
    if (!_dragLightingFPS) {
        [_dragLightTimer invalidate];
        _dragLightTimer=nil;
        if (_lightDrag) {
            _world->lights[_lightDrag->index].emitter=_lightDrag->original;
            _moveBackground=nil;
            [self setNeedsDisplay:YES];
        } else if (_dragLightIndex) {
            _moveBackdrop->lights[*_dragLightIndex].emitter=_dragLightOriginal;
            _dragLightPosition=_moving->origin;
            _moveBackground=nil;
            [self setNeedsDisplay:YES];
        }
    } else if (_lightDrag) {
        [self updateLightHandlePreview];
    } else {
        [self updateDraggedLighting];
    }
}

- (void)trackMove:(NSEvent*)event {
    [self updateMoveAt:[self convertPoint:event.locationInWindow fromView:nil]];
}

- (void)mouseDragged:(NSEvent*)event {
    if (_lightDrag) { [self dragLightHandle:event]; return; }
    if (_space) {
        if (_spacePanDrag) [self pan:event];
        return;
    }
    if (_moveID && !_moving) {
        const auto point=[self mapPoint:event];
        if (std::hypot(point.x-_moveStart.x,point.y-_moveStart.y)*_zoom>3) [self beginMove];
    }
    [self trackMove:event];
}
- (void)mouseUp:(NSEvent*)event {
    if (_lightDrag) { [self finishLightHandle:event]; return; }
    if (_spacePanDrag) {
        _spacePanDrag=NO;
        [self updatePanCursor];
        return;
    }
    [self trackMove:event];
    if (!_moving || !_pointerOnCanvas || !_destination || !_destination->problem.empty()) {
        [self cancelMove];
        return;
    }
    const auto chosen=_destination->position;
    const auto origin=_moving->origin;
    NSString* key=_moveID;
    [self cancelMove];
    if (self.onMove && (chosen.x!=origin.x || chosen.y!=origin.y)) self.onMove(key,chosen.x,chosen.y);
}
- (void)rightMouseDown:(NSEvent*)event {
    if (_moveID || _lightDrag) [self cancelMove];
    else [super rightMouseDown:event];
}
- (void)setVisibleLayers:(cn::LayerMask)layers {
    if (_visibleLayers==layers) return;
    [self cancelMove];
    _visibleLayers=layers;
    [self setNeedsDisplay:YES];
}
- (void)setPreviewLighting:(BOOL)value {
    _previewLighting = value;
    [self setNeedsDisplay:YES];
}
- (void)pan:(NSEvent*)event {
    const auto point=event.locationInWindow;
    _offset.x+=point.x-_drag.x;
    _offset.y-=(point.y-_drag.y);
    _drag=point;
    [self trackMove:event];
    [self setNeedsDisplay:YES];
}
- (void)scrollWheel:(NSEvent*)event {
    if (_lightDrag) [self cancelMove];
    if (self.onFocus) self.onFocus();
    const auto point=[self mapPoint:event];
    const auto view=[self convertPoint:event.locationInWindow fromView:nil];
    constexpr CGFloat baseZoomRate=.035;
    const auto rate=baseZoomRate*self.scrollSensitivity/100.;
    _zoom=std::clamp<CGFloat>(_zoom*std::exp(event.scrollingDeltaY*rate),.025,8);
    _offset=NSMakePoint(view.x-point.x*_zoom,view.y-point.y*_zoom);
    [self trackMove:event];
    [self setNeedsDisplay:YES];
}
- (void)keyDown:(NSEvent*)event {
    if (event.keyCode==53 && (_moveID || _lightDrag)) { [self cancelMove]; return; }
    if ([event.charactersIgnoringModifiers isEqualToString:@"f"]) {
        if (_lightDrag) [self cancelMove];
        [self frameSelection];
        if (_moving && _pointerOnCanvas) [self updateMoveAt:_lastMovePointer];
        return;
    }
    if (event.keyCode==49 && !(event.modifierFlags&(NSEventModifierFlagCommand|NSEventModifierFlagControl|NSEventModifierFlagOption))) {
        if (!event.isARepeat) [self setSpacePan:YES];
        return;
    }
    if (event.keyCode>=123 && event.keyCode<=126) {
        const auto key=event.keyCode;
        _offset.x+=(key==123?20:key==124?-20:0);
        _offset.y+=(key==126?20:key==125?-20:0);
        if (_moving && _pointerOnCanvas) [self updateMoveAt:_lastMovePointer];
        [self setNeedsDisplay:YES];
        return;
    }
    [super keyDown:event];
}
- (void)keyUp:(NSEvent*)event {
    if (event.keyCode==49 && _space) [self setSpacePan:NO];
    else [super keyUp:event];
}
- (cn::Json)viewState {
    Json state{{"zoom",_zoom},{"offset",{_offset.x,_offset.y}},{"lighting",static_cast<bool>(self.previewLighting)},{"visibleLayers",self.visibleLayers},{"dragLightingFPS",self.dragLightingFPS},{"scrollSensitivity",self.scrollSensitivity}};
    if (_moving && _destination) state["move"]={{"id",_moveID.UTF8String},
        {"position",{_destination->position.x,_destination->position.y}},{"visible",bool(_pointerOnCanvas)},
        {"valid",bool(_pointerOnCanvas) && _destination->problem.empty()},{"problem",std::string(_destination->problem)}};
    if (_lightDrag) state["lightPreview"]={{"radius",_lightDrag->value.radius.x},{"radius_y",_lightDrag->value.radius.y},
        {"intensity",_lightDrag->value.color.a},{"edge_softness",_lightDrag->value.edgeSoftness}};
    if (_dragLightIndex) state["move"]["lightPreviewPosition"]={_dragLightPosition.x,_dragLightPosition.y};
    return state;
}
- (void)setScrollSensitivity:(NSInteger)value {
    _scrollSensitivity=std::clamp(value,studio::minSceneScrollSensitivity,studio::maxSceneScrollSensitivity);
}

- (NSCursor*)sceneCursor {
    if (_spacePanDrag) return NSCursor.closedHandCursor;
    return _space?NSCursor.openHandCursor:NSCursor.crosshairCursor;
}

- (void)updatePanCursor {
    auto window=self.window;
    [window invalidateCursorRectsForView:self];
    if (!window.isKeyWindow || self.isHiddenOrHasHiddenAncestor) return;
    auto root=window.contentView;
    const auto pointer=window.mouseLocationOutsideOfEventStream;
    auto hit=[root hitTest:[root.superview convertPoint:pointer fromView:nil]];
    if (hit==self || [hit isDescendantOf:self]) [[self sceneCursor] set];
}

- (void)setSpacePan:(BOOL)pressed {
    if (_space==pressed) return;
    _space=pressed;
    _spacePanDrag=NO;
    if (pressed) [self cancelMove];
    [self updatePanCursor];
    if ([self selectedLightIndex]) [self setNeedsDisplay:YES];
}

- (void)resetCursorRects {
    [self addCursorRect:NSIntersectionRect(self.bounds,self.visibleRect) cursor:[self sceneCursor]];
}
@end
