#import "Studio/MapView.hpp"

#include <algorithm>
#include <cmath>

using cn::Json;
namespace fs = std::filesystem;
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

struct SceneMarker {
    std::string id, type;
    NSRect rect;
};

const Json* mapNode(const Json& nodes) {
    for (const auto& node : nodes) {
        if (!node.value("enabled",true)) continue;
        if (node.at("type") == "Map2D" && !node.value("asset",std::string{}).empty()) return &node;
        if (node.contains("children"))
            if (const auto* child = mapNode(node.at("children"))) return child;
    }
    return nullptr;
}

void markers(const Json& nodes,const std::set<std::string>& hidden,std::vector<SceneMarker>& output) {
    for (const auto& node : nodes) {
        if (!node.value("enabled",true) || hidden.contains(node.at("id").get<std::string>())) continue;
        if (node.contains("x") && node.contains("y")) {
            const auto type=node.at("type").get<std::string>();
            const CGFloat side=type=="Furniture"?24:12;
            const auto x=node.at("x").get<double>(), y=node.at("y").get<double>();
            const auto width=type=="Camera"?side:node.value("width",side);
            const auto height=type=="Camera"?side:node.value("height",side);
            output.push_back({node.at("id"),type,NSMakeRect(x,y,width,height)});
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
    NSMutableDictionary<NSString*,NSImage*>* _images;
    NSString* _selected;
    NSInteger _tile,_columns,_rows;
    CGFloat _zoom;
    NSPoint _offset, _drag;
    BOOL _tiled;
    BOOL _hasView;
    BOOL _space;
}

- (instancetype)initWithFrame:(NSRect)frame {
    if ((self=[super initWithFrame:frame])) {
        _zoom=1;
        _images=[NSMutableDictionary dictionary];
    }
    return self;
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }

- (void)showProject:(const cn::Project&)project document:(const cn::Document&)document {
    _selected=str(document.selected);
    _locked=document.editorLocked;
    const auto* node=mapNode(document.data.at("objects"));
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
        _hiddenFurniture.clear();
        for (const auto& marker : all)
            if (marker.type=="Furniture" && document.editorHidden.contains(marker.id)) _hiddenFurniture.push_back(marker.rect);
    }
    if (changed) {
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
    if (found != _markers.end()) {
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

- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    [NSGraphicsContext saveGraphicsState];
    const auto context=NSGraphicsContext.currentContext.CGContext;
    CGContextClipToRect(context,self.bounds);
    [rgb(29,25,31) setFill];
    NSRectFill(self.bounds);
    if (_map.is_null()) { [NSGraphicsContext restoreGraphicsState]; return; }
    if (!_hasView) [self frameSelection];
    NSGraphicsContext.currentContext.imageInterpolation=NSImageInterpolationNone;
    CGContextTranslateCTM(context,_offset.x,_offset.y);
    CGContextScaleCTM(context,_zoom,_zoom);
    const auto visible=NSMakeRect(-_offset.x/_zoom,-_offset.y/_zoom,self.bounds.size.width/_zoom,self.bounds.size.height/_zoom);
    if (_tiled) {
        [self drawTiled:visible];
    } else {
        [rgb(61,48,51) setFill];
        NSRectFill(NSMakeRect(0,0,_columns*_tile,_rows*_tile));
        [rgb(120,103,103,.25) setStroke];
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
        [rgb(89,80,104) setFill];
        for (NSInteger y=0;y<_rows;++y) for (NSInteger x=0;x<_columns;++x)
            if (_walls[y*_columns+x]) NSRectFill(NSMakeRect(x*_tile,y*_tile,_tile,_tile));
    }
    for (const auto& marker : _markers) {
        if (marker.type!="Furniture" || !_tiled) {
            [(marker.type=="Player"?rgb(111,199,177):marker.type=="Furniture"?rgb(159,112,71):rgb(238,186,122)) setFill];
            NSRectFill(marker.rect);
        }
        if ([str(marker.id) isEqualToString:_selected]) {
            [rgb(255,209,139) setStroke];
            NSBezierPath* outline=[NSBezierPath bezierPathWithRect:NSInsetRect(marker.rect,-2,-2)];
            outline.lineWidth=2/_zoom;
            [outline stroke];
        }
    }
    [NSGraphicsContext restoreGraphicsState];
}

- (NSPoint)mapPoint:(NSEvent*)event {
    const auto point=[self convertPoint:event.locationInWindow fromView:nil];
    return NSMakePoint((point.x-_offset.x)/_zoom,(point.y-_offset.y)/_zoom);
}

- (void)mouseDown:(NSEvent*)event {
    [self.window makeFirstResponder:self];
    if (_space) { _drag=event.locationInWindow; return; }
    const auto point=[self mapPoint:event];
    if (self.paintMode && !_tiled && !_map.is_null() && self.onPaint) {
        const NSInteger x=std::floor(point.x/_tile),y=std::floor(point.y/_tile);
        if (x>=0 && x<_columns && y>=0 && y<_rows) self.onPaint(x,y,(event.modifierFlags&NSEventModifierFlagOption)!=0);
        return;
    }
    for (auto marker=_markers.rbegin();marker!=_markers.rend();++marker)
        if (!_locked.contains(marker->id) && NSPointInRect(point,marker->rect)) { if (self.onSelect) self.onSelect(str(marker->id)); return; }
}

- (void)otherMouseDown:(NSEvent*)event { _drag=event.locationInWindow; }
- (void)otherMouseDragged:(NSEvent*)event { [self pan:event]; }
- (void)mouseDragged:(NSEvent*)event { if (_space) [self pan:event]; }
- (void)pan:(NSEvent*)event {
    const auto point=event.locationInWindow;
    _offset.x+=point.x-_drag.x;
    _offset.y-=(point.y-_drag.y);
    _drag=point;
    [self setNeedsDisplay:YES];
}
- (void)scrollWheel:(NSEvent*)event {
    const auto point=[self mapPoint:event];
    const auto view=[self convertPoint:event.locationInWindow fromView:nil];
    _zoom=std::clamp<CGFloat>(_zoom*std::exp(event.scrollingDeltaY*.035),.12,8);
    _offset=NSMakePoint(view.x-point.x*_zoom,view.y-point.y*_zoom);
    [self setNeedsDisplay:YES];
}
- (void)keyDown:(NSEvent*)event {
    if ([event.charactersIgnoringModifiers isEqualToString:@"f"]) { [self frameSelection]; return; }
    if (event.keyCode==49) { _space=YES; return; }
    if (event.keyCode>=123 && event.keyCode<=126) {
        const auto key=event.keyCode;
        _offset.x+=(key==123?20:key==124?-20:0);
        _offset.y+=(key==126?20:key==125?-20:0);
        [self setNeedsDisplay:YES];
        return;
    }
    [super keyDown:event];
}
- (void)keyUp:(NSEvent*)event {
    if (event.keyCode==49) _space=NO;
    else [super keyUp:event];
}
- (cn::Json)viewState { return {{"zoom",_zoom},{"offset",{_offset.x,_offset.y}}}; }
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:NSCursor.crosshairCursor]; }
@end
