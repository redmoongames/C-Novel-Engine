#import <AppKit/AppKit.h>
#import "Studio/Appearance.hpp"
#import "Studio/ContentView.hpp"
#import "Studio/MapView.hpp"
#import "Studio/DockView.hpp"
#include "Studio/DockLayout.hpp"
#include "Studio/TilePalette.hpp"
#include "Core/Project.hpp"
#include "Core/ObjectMetadata.hpp"
#include "Core/ProjectDirectory.hpp"
#include "Core/ProjectCatalog.hpp"
#include "Core/Interface.hpp"
#include "World/Map2D.hpp"
#include "Studio/MapPlacement.hpp"
#include "Studio/SceneEditing.hpp"
#include "stb_image.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <chrono>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using cn::Json;
namespace fs = std::filesystem;
namespace {
constexpr CGFloat inspectorFieldInset=4;

NSRect inspectorTextBounds(NSRect frame,NSFont* font,CGFloat left,CGFloat right) {
    font=font ?: [NSFont systemFontOfSize:cn::studio::defaultFontSize];
    const CGFloat line=std::ceil(font.ascender-font.descender+font.leading);
    const auto top=std::max<CGFloat>(0,std::floor((NSHeight(frame)-line)/2));
    return NSMakeRect(NSMinX(frame)+left,NSMinY(frame)+top,
                      std::max<CGFloat>(0,NSWidth(frame)-left-right),NSHeight(frame)-top*2);
}
}

@interface CNInspectorPopupCell : NSPopUpButtonCell
@end

@implementation CNInspectorPopupCell
- (void)drawWithFrame:(NSRect)frame inView:(NSView*)view {
    using namespace cn::studio;
    if (self.isHighlighted) {
        [color(Surface::InactiveSelection) setFill];
        NSRectFill(NSInsetRect(frame,1,1));
    }
    const auto textColor=color(self.isEnabled?Surface::DropdownText:Surface::Caption);
    auto font=self.font ?: [NSFont systemFontOfSize:defaultFontSize];
    auto paragraph=[NSMutableParagraphStyle new];
    paragraph.lineBreakMode=NSLineBreakByTruncatingTail;
    const auto textRect=inspectorTextBounds(frame,font,8,17);
    auto content=[[NSCell alloc] initTextCell:self.title ?: @""];
    content.font=font;
    content.usesSingleLineMode=YES;
    content.lineBreakMode=NSLineBreakByTruncatingTail;
    content.attributedStringValue=[[NSAttributedString alloc] initWithString:self.title ?: @""
        attributes:@{NSFontAttributeName:font,NSForegroundColorAttributeName:textColor,NSParagraphStyleAttributeName:paragraph}];
    [content drawInteriorWithFrame:textRect inView:view];
    const CGFloat x=NSMaxX(frame)-9,y=NSMidY(frame),down=view.isFlipped?1:-1;
    auto arrow=[NSBezierPath bezierPath];
    [arrow moveToPoint:NSMakePoint(x-3,y-down)];
    [arrow lineToPoint:NSMakePoint(x+3,y-down)];
    [arrow lineToPoint:NSMakePoint(x,y+2*down)];
    [arrow closePath];
    [textColor setFill];
    [arrow fill];
}
@end

@interface CNInspectorPopup : NSPopUpButton
@end

@implementation CNInspectorPopup
+ (Class)cellClass { return CNInspectorPopupCell.class; }
@end

@interface CNInspectorToggleCell : NSButtonCell
@end

@implementation CNInspectorToggleCell
- (void)drawWithFrame:(NSRect)frame inView:(NSView*)view {
    using namespace cn::studio;
    const auto box=NSMakeRect(NSMidX(frame)-6,NSMidY(frame)-6,12,12);
    [color(self.isHighlighted?Surface::InactiveSelection:Surface::Field) setFill];
    NSRectFill(box);
    [color(self.state==NSControlStateValueOn?Surface::Accent:Surface::Caption) setStroke];
    NSFrameRect(box);
    if (self.state==NSControlStateValueOn) {
        const CGFloat x=NSMidX(box),y=NSMidY(box),down=view.isFlipped?1:-1;
        auto check=[NSBezierPath bezierPath];
        check.lineWidth=1.5;
        [check moveToPoint:NSMakePoint(x-3,y)];
        [check lineToPoint:NSMakePoint(x-1,y+2*down)];
        [check lineToPoint:NSMakePoint(x+3,y-3*down)];
        [check stroke];
    }
}
@end

@interface CNInspectorToggle : NSButton
@end

@implementation CNInspectorToggle
+ (Class)cellClass { return CNInspectorToggleCell.class; }
- (NSSize)intrinsicContentSize { return NSMakeSize(16,16); }
@end

@interface CNInspectorFieldCell : NSTextFieldCell
@end

@implementation CNInspectorFieldCell
- (NSRect)drawingRectForBounds:(NSRect)bounds {
    return inspectorTextBounds([super drawingRectForBounds:bounds],self.font,inspectorFieldInset,inspectorFieldInset);
}
- (void)editWithFrame:(NSRect)frame inView:(NSView*)view editor:(NSText*)editor
            delegate:(id)delegate event:(NSEvent*)event {
    [super editWithFrame:inspectorTextBounds(frame,self.font,inspectorFieldInset,inspectorFieldInset)
                  inView:view editor:editor delegate:delegate event:event];
}
- (void)selectWithFrame:(NSRect)frame inView:(NSView*)view editor:(NSText*)editor
              delegate:(id)delegate start:(NSInteger)start length:(NSInteger)length {
    [super selectWithFrame:inspectorTextBounds(frame,self.font,inspectorFieldInset,inspectorFieldInset)
                    inView:view editor:editor delegate:delegate start:start length:length];
}
@end

@interface CNInspectorField : NSTextField
@end

@implementation CNInspectorField
+ (Class)cellClass { return CNInspectorFieldCell.class; }
@end

@interface CNStudioWindow : NSWindow
@end

@implementation CNStudioWindow {
    __weak CNMapView* _spaceCanvas;
}

- (void)sendEvent:(NSEvent*)event {
    auto responder=self.firstResponder;
    auto text=[responder isKindOfClass:NSTextView.class]?(NSTextView*)responder:nil;
    if (text.isFieldEditor && (event.type==NSEventTypeLeftMouseDown ||
        event.type==NSEventTypeRightMouseDown || event.type==NSEventTypeOtherMouseDown)) {
        auto field=[text.delegate isKindOfClass:NSTextField.class]?(NSTextField*)text.delegate:nil;
        if (field.currentEditor==text) {
            const auto click=[field convertPoint:event.locationInWindow fromView:nil];
            if (!NSPointInRect(click,NSIntersectionRect(field.bounds,field.visibleRect))) [self makeFirstResponder:self];
        }
    }
    if (event.type==NSEventTypeKeyUp && event.keyCode==49 && _spaceCanvas) {
        [_spaceCanvas setSpacePan:NO];
        _spaceCanvas=nil;
        return;
    }
    if (event.type==NSEventTypeKeyDown && event.keyCode==49 && !text.isEditable &&
        !(event.modifierFlags&(NSEventModifierFlagCommand|NSEventModifierFlagControl|NSEventModifierFlagOption))) {
        if (_spaceCanvas) return;
        if (!event.isARepeat) {
            auto root=self.contentView;
            const auto pointer=self.mouseLocationOutsideOfEventStream;
            NSView* view=[root hitTest:[root.superview convertPoint:pointer fromView:nil]];
            while (view && ![view isKindOfClass:CNMapView.class]) view=view.superview;
            auto canvas=(CNMapView*)view;
            if (!canvas && [responder isKindOfClass:CNMapView.class]) canvas=(CNMapView*)responder;
            if (canvas && !canvas.isHiddenOrHasHiddenAncestor && canvas.window==self) {
                _spaceCanvas=canvas;
                [canvas setSpacePan:YES];
                return;
            }
        }
    }
    [super sendEvent:event];
}

- (void)resignKeyWindow {
    [super resignKeyWindow];
    [_spaceCanvas setSpacePan:NO];
    _spaceCanvas=nil;
}
@end

namespace {
using cn::studio::Surface;
using cn::studio::color;
using cn::studio::trackFont;

NSString* ns(const std::string& value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding] ?: @"";
}
std::string cpp(NSString* value) { return value.UTF8String ?: ""; }
NSString* const dragLightingRateKey=@"studio-drag-lighting-fps";
NSString* const sceneScrollSensitivityKey=@"studio-scene-scroll-sensitivity";

NSInteger sceneScrollSensitivity() {
    id stored=[NSUserDefaults.standardUserDefaults objectForKey:sceneScrollSensitivityKey];
    return [stored isKindOfClass:NSNumber.class]
        ?std::clamp<NSInteger>([stored integerValue],cn::studio::minSceneScrollSensitivity,cn::studio::maxSceneScrollSensitivity)
        :cn::studio::defaultSceneScrollSensitivity;
}

NSInteger dragLightingRate() {
    id stored=[NSUserDefaults.standardUserDefaults objectForKey:dragLightingRateKey];
    return [stored isKindOfClass:NSNumber.class]?std::clamp<NSInteger>([stored integerValue],0,30):10;
}

std::optional<NSInteger> chooseIndex(NSString* title, NSArray<NSString*>* options, NSInteger initial = 0) {
    if (!options.count) return std::nullopt;
    auto alert = [NSAlert new];
    alert.messageText = title;
    auto choices = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0,0,350,27)];
    [choices addItemsWithTitles:options];
    [choices selectItemAtIndex:std::max<NSInteger>(initial,0)];
    alert.accessoryView = choices;
    [alert addButtonWithTitle:@"Продолжить"];
    [alert addButtonWithTitle:@"Отмена"];
    if ([alert runModal] != NSAlertFirstButtonReturn) return std::nullopt;
    return choices.indexOfSelectedItem;
}

struct VariableOption {
    Json ref, initial;
};

std::vector<VariableOption> variableOptions(const Json& project,const Json& scene,bool onlyBoolean) {
    std::vector<VariableOption> result;
    for (const auto& [scope, document] : {std::pair{"game",&project},std::pair{"scene",&scene}}) {
        const auto defaults=cn::variableDefaults(*document);
        for (const auto& [name, value] : defaults.items())
            if (!onlyBoolean || value.is_boolean()) result.push_back({{{"scope",scope},{"name",name}},value});
    }
    return result;
}

NSString* variableTitle(const Json& ref) {
    return [NSString stringWithFormat:@"%@ · %@",ref.at("scope")=="game"?@"Игра":@"Сцена",ns(ref.at("name"))];
}

NSString* actionTitle(const Json& action) {
    const auto kind=action.at("type").get<std::string>();
    if (kind=="set_variable") return [NSString stringWithFormat:@"%@ = %@",variableTitle(action.at("variable")),ns(action.at("value").dump())];
    if (kind=="toggle_variable") return [NSString stringWithFormat:@"Переключить %@",variableTitle(action.at("variable"))];
    if (kind=="play_audio" || kind=="stop_audio" || kind=="set_audio_enabled") {
        NSString* title=kind=="play_audio"?@"Воспроизвести Audio Source":kind=="stop_audio"?@"Остановить Audio Source":
            action.at("value").get<bool>()?@"Включить Audio Source":@"Выключить Audio Source";
        if (action.contains("target")) return [NSString stringWithFormat:@"%@ · %@",title,ns(action.at("target"))];
        return title;
    }
    NSString* verb=kind=="start_novel"?@"Новелла":kind=="load_scene"?@"Сцена":@"Свет";
    return [NSString stringWithFormat:@"%@ · %@",verb,ns(action.at("target"))];
}

struct StartProjectRow {
    const cn::ProjectSummary* project;
    bool recent;
};

NSTextField* label(NSString* title, CGFloat size=13, BOOL bold=NO) {
    auto field=[NSTextField labelWithString:title];
    trackFont(field,bold?[NSFont boldSystemFontOfSize:size]:[NSFont systemFontOfSize:size]);
    field.textColor=color(Surface::Text);
    field.lineBreakMode=NSLineBreakByTruncatingTail;
    return field;
}
NSButton* button(NSString* title,id target,SEL action) {
    auto item=[NSButton buttonWithTitle:title target:target action:action];
    item.bezelStyle=NSBezelStyleRounded;
    item.bordered=NO;
    item.wantsLayer=YES;
    item.layer.backgroundColor=color(Surface::Button).CGColor;
    item.layer.borderColor=color(Surface::Border).CGColor;
    item.layer.borderWidth=1;
    item.layer.cornerRadius=3;
    item.cell.lineBreakMode=NSLineBreakByTruncatingTail;
    trackFont(item,[NSFont systemFontOfSize:13 weight:NSFontWeightMedium]);
    [item.heightAnchor constraintGreaterThanOrEqualToConstant:28].active=YES;
    return item;
}
NSStackView* stack(NSArray<NSView*>* views,NSUserInterfaceLayoutOrientation axis=NSUserInterfaceLayoutOrientationVertical) {
    NSStackView* view=[NSStackView stackViewWithViews:views];
    view.orientation=axis;
    view.alignment=axis==NSUserInterfaceLayoutOrientationVertical?NSLayoutAttributeLeading:NSLayoutAttributeCenterY;
    view.spacing=7;
    for (NSView* child in views)
        if ([child isKindOfClass:NSControl.class]) trackFont(child);
    return view;
}
NSPopUpButton* inspectorPopup(NSArray<NSString*>* options,NSInteger index) {
    auto control=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    [control addItemsWithTitles:options];
    [control selectItemAtIndex:std::max<NSInteger>(0,index)];
    return control;
}

void inspectorControl(NSControl* control) {
    control.controlSize=NSControlSizeSmall;
    control.wantsLayer=YES;
    control.layer.backgroundColor=color(Surface::Field).CGColor;
    control.layer.borderColor=color(Surface::Border).CGColor;
    control.layer.borderWidth=1;
    control.layer.cornerRadius=2;
    [control setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                      forOrientation:NSLayoutConstraintOrientationHorizontal];
    [control.heightAnchor constraintGreaterThanOrEqualToConstant:18].active=YES;
    trackFont(control);
}

NSPopUpButton* compactPopup(NSArray<NSString*>* options,NSInteger index) {
    auto popup=[[CNInspectorPopup alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [popup addItemsWithTitles:options];
    if (index>=0) [popup selectItemAtIndex:index];
    popup.bordered=NO;
    [popup setContentHuggingPriority:NSLayoutPriorityDefaultLow-2 forOrientation:NSLayoutConstraintOrientationHorizontal];
    inspectorControl(popup);
    popup.layer.backgroundColor=color(Surface::Dropdown).CGColor;
    return popup;
}

NSString* objectKindLabel(cn::FurnitureKind kind) {
    switch (kind) {
    case cn::FurnitureKind::WallTexture: return @"Настенная текстура";
    case cn::FurnitureKind::FloorTexture: return @"Напольная текстура";
    case cn::FurnitureKind::Ceiling: return @"Потолочный объект";
    case cn::FurnitureKind::FloorObject: return @"Напольный объект";
    }
    return @"";
}

struct ObjectSprite {
    fs::path file;
    Json view=Json::object();
};

struct ObjectLibraryEntry {
    std::string path, title;
    cn::FurnitureKind kind;
    SDL_FPoint cells;
    ObjectSprite sprite;
};

NSString* cellDimensions(SDL_FPoint cells) {
    return [NSString stringWithFormat:@"%g × %g кл.",cells.x,cells.y];
}

NSImage* objectThumbnail(const ObjectSprite& sprite) {
    if (sprite.file.empty()) return nil;
    const auto foundRegion=sprite.view.find("spriteRegion");
    const auto region=foundRegion==sprite.view.end()?Json::array():*foundRegion;
    if (!region.is_array() || (!region.empty() && (region.size()!=4 ||
        !std::all_of(region.begin(),region.end(),[](const auto& value){return value.is_number();})))) return nil;
    const auto flip=sprite.view.find("flipX");
    const bool flipped=flip!=sprite.view.end() && flip->is_boolean() && flip->get<bool>();
    std::error_code error;
    const auto stamp=fs::last_write_time(sprite.file,error);
    if (error) return nil;
    NSString* key=ns(sprite.file.string()+"|"+region.dump()+"|"+(flipped?"left":"right")+"|"+
                     std::to_string(std::chrono::duration_cast<std::chrono::nanoseconds>(stamp.time_since_epoch()).count()));
    static NSCache<NSString*,NSImage*>* cache=[] {
        auto result=[NSCache new];
        result.totalCostLimit=6*1024*1024;
        return result;
    }();
    if (auto cached=[cache objectForKey:key]) return cached;
    auto image=[[NSImage alloc] initWithContentsOfFile:ns(sprite.file.string())];
    const auto source=[image CGImageForProposedRect:nullptr context:nil hints:nil];
    if (!source) return nil;
    auto crop=region.size()==4?CGImageCreateWithImageInRect(source,CGRectMake(region.at(0),region.at(1),region.at(2),region.at(3))):nullptr;
    if (!region.empty() && !crop) return nil;
    const auto bitmap=crop?crop:source;
    const auto width=CGImageGetWidth(bitmap),height=CGImageGetHeight(bitmap);
    constexpr CGFloat maxSize=108;
    const auto scale=maxSize/std::max(width,height);
    const auto w=std::max<std::size_t>(1,std::lround(width*scale)),h=std::max<std::size_t>(1,std::lround(height*scale));
    auto space=CGColorSpaceCreateDeviceRGB();
    auto canvas=CGBitmapContextCreate(nullptr,w,h,8,0,space,kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    NSImage* result=nil;
    if (canvas) {
        CGContextSetInterpolationQuality(canvas,kCGInterpolationNone);
        if (flipped) {
            CGContextTranslateCTM(canvas,w,0);
            CGContextScaleCTM(canvas,-1,1);
        }
        CGContextDrawImage(canvas,CGRectMake(0,0,w,h),bitmap);
        auto pixels=CGBitmapContextCreateImage(canvas);
        if (pixels) {
            result=[[NSImage alloc] initWithCGImage:pixels size:NSMakeSize(w,h)];
            CGImageRelease(pixels);
            [cache setObject:result forKey:key cost:w*h*4];
        }
        CGContextRelease(canvas);
    }
    if (crop) CGImageRelease(crop);
    return result;
}

NSImageView* objectPreview() {
    auto view=[NSImageView imageViewWithImage:[NSImage new]];
    view.imageScaling=NSImageScaleProportionallyDown;
    view.wantsLayer=YES;
    view.layer.backgroundColor=color(Surface::List).CGColor;
    view.layer.magnificationFilter=kCAFilterNearest;
    return view;
}

void setObjectPreview(NSImageView* preview,const ObjectSprite& sprite) {
    preview.image=objectThumbnail(sprite) ?: [NSImage imageWithSystemSymbolName:@"shippingbox" accessibilityDescription:@"Объект"];
}


std::vector<ObjectLibraryEntry> objectLibrary(const cn::Project& project) {
    std::vector<ObjectLibraryEntry> entries;
    std::error_code ec;
    fs::recursive_directory_iterator cursor(project.root()/"Assets",fs::directory_options::skip_permission_denied,ec),end;
    while (!ec && cursor!=end) {
        const auto& path=cursor->path();
        if (path.extension()==".furniture") {
            try {
                const auto relative=path.lexically_relative(project.root()).generic_string();
                const auto definition=cn::readJson(project.asset(relative));
                const auto key=cn::studio::furnitureOrientation(project,definition);
                const auto& frame=definition.at("views").at(key);
                entries.push_back({relative,definition.value("name",path.stem().string()),cn::furnitureKind(definition),
                    cn::furnitureCells(definition,key),{project.asset(frame.at("image")),frame}});
            } catch (const std::exception&) {
                // Incomplete catalog assets remain editable in the Assets panel.
            }
        }
        cursor.increment(ec);
    }
    std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b) {
        const auto order=[ns(a.title) localizedStandardCompare:ns(b.title)];
        return order==NSOrderedSame?a.path<b.path:order==NSOrderedAscending;
    });
    return entries;
}

NSURL* draggedFurniture(NSPasteboard* pasteboard) {
    auto urls=[pasteboard readObjectsForClasses:@[NSURL.class]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
    auto url=(NSURL*)urls.firstObject;
    return urls.count==1 && url.isFileURL && [url.pathExtension isEqualToString:@"furniture"]?url:nil;
}

struct ObjectImport {
    std::string asset;
    fs::path newDirectory;
};

ObjectImport importObjectAsset(const cn::Project& project,const fs::path& file) {
    const auto source=fs::canonical(file);
    if (source.extension()!=".furniture" || !fs::is_regular_file(source))
        throw std::runtime_error("Перетащите файл объекта .furniture");
    const auto root=fs::canonical(project.root());
    const auto assets=fs::weakly_canonical(root/"Assets");
    if (cn::containsPath(assets,source) && cn::containsPath(root,source))
        return {source.lexically_relative(root).generic_string(),{}};

    auto definition=cn::readJson(source);
    if (definition.value("name",std::string{}).empty()) definition["name"]=source.stem().string();
    auto& views=definition.at("views");
    cn::furnitureKind(definition);
    cn::furnitureCells(definition,definition.value("defaultView",std::string{"front"}));

    auto sourceRoot=source.parent_path();
    for (auto directory=sourceRoot;directory!=directory.root_path();directory=directory.parent_path()) {
        if (fs::is_regular_file(directory/"project.cnproj")) { sourceRoot=directory; break; }
        if (directory.filename()=="Assets") { sourceRoot=directory.parent_path(); break; }
    }

    const auto folder=fs::path("Assets/Objects/Imported")/(source.stem().string()+"-"+cpp(NSUUID.UUID.UUIDString.lowercaseString));
    const auto relativeFile=(folder/source.filename()).generic_string();
    std::map<fs::path,fs::path> sprites;
    for (auto& [key, frame] : views.items()) {
        cn::furnitureCells(definition,key);
        const auto image=fs::path(frame.at("image").get<std::string>());
        if (image.empty() || image.is_absolute()) throw std::runtime_error("Пути к спрайтам должны быть относительными");
        auto sprite=fs::weakly_canonical(sourceRoot/image);
        if (!cn::containsPath(sourceRoot,sprite) || !fs::is_regular_file(sprite))
            sprite=fs::weakly_canonical(source.parent_path()/image);
        if (!cn::containsPath(sourceRoot,sprite) || !fs::is_regular_file(sprite))
            throw std::runtime_error("Спрайт не найден в папке исходного объекта: "+image.generic_string());
        if (!objectThumbnail({sprite,frame}))
            throw std::runtime_error("Не удалось прочитать спрайт: "+image.generic_string());
        auto [it,inserted]=sprites.try_emplace(sprite);
        if (inserted) {
            const auto bytes=cn::readText(sprite);
            if (bytes.size()>std::numeric_limits<int>::max() ||
                !stbi_info_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),static_cast<int>(bytes.size()),
                                       nullptr,nullptr,nullptr))
                throw std::runtime_error("Для спрайта требуется PNG: "+image.generic_string());
            it->second=folder/"Sprites"/(std::to_string(sprites.size())+"-"+sprite.filename().string());
        }
        frame["image"]=it->second.generic_string();
    }

    const auto target=project.asset(folder.generic_string());
    if (fs::exists(target)) throw std::runtime_error("Папка импорта уже существует");
    try {
        fs::create_directories(target/"Sprites");
        for (const auto& [sprite, destination] : sprites) fs::copy_file(sprite,project.asset(destination.generic_string()));
        cn::writeJson(project.asset(relativeFile),definition);
    } catch (...) {
        std::error_code error;
        fs::remove_all(target,error);
        throw;
    }
    return {relativeFile,target};
}

std::optional<cn::LayerMask> chooseLayerMask(NSString* title,const cn::ObjectMetadata& metadata,cn::LayerMask current,
                                            cn::LayerMask mixed=0,cn::LayerMask* changes=nullptr) {
    auto columns= [NSMutableArray<NSView*> array];
    auto checkboxes=[NSMutableArray<NSButton*> array];
    auto list=[NSMutableArray<NSView*> array];
    for (int slot=0;slot<cn::layerCount;++slot) {
        if (metadata.layers[slot].empty()) continue;
        auto checkbox=[NSButton checkboxWithTitle:ns(metadata.layers[slot]) target:nil action:nil];
        checkbox.tag=slot;
        const auto bit=cn::layerBit(slot);
        checkbox.allowsMixedState=(mixed&bit)!=0;
        checkbox.state=(mixed&bit)?NSControlStateValueMixed:(current&bit)?NSControlStateValueOn:NSControlStateValueOff;
        [checkboxes addObject:checkbox];
        [list addObject:checkbox];
        if (list.count==10) {
            [columns addObject:stack(list)];
            list=[NSMutableArray<NSView*> array];
        }
    }
    if (list.count) [columns addObject:stack(list)];
    auto form=stack(columns,NSUserInterfaceLayoutOrientationHorizontal);
    form.alignment=NSLayoutAttributeTop;
    auto alert=[NSAlert new];
    alert.messageText=title;
    alert.accessoryView=form;
    [alert addButtonWithTitle:@"Применить"];
    [alert addButtonWithTitle:@"Отмена"];
    if ([alert runModal]!=NSAlertFirstButtonReturn) return std::nullopt;
    for (NSButton* checkbox in checkboxes) {
        const auto bit=cn::layerBit(int(checkbox.tag));
        if (checkbox.state==NSControlStateValueMixed) continue;
        const bool enabled=checkbox.state==NSControlStateValueOn;
        if (changes && ((mixed&bit) || enabled!=bool(current&bit))) *changes|=bit;
        if (enabled) current|=bit;
        else current&=~bit;
    }
    return current;
}

void pin(NSView* parent,NSView* child,CGFloat pad=0) {
    child.translatesAutoresizingMaskIntoConstraints=NO;
    [parent addSubview:child];
    [NSLayoutConstraint activateConstraints:@[
        [child.leadingAnchor constraintEqualToAnchor:parent.leadingAnchor constant:pad],
        [child.trailingAnchor constraintEqualToAnchor:parent.trailingAnchor constant:-pad],
        [child.topAnchor constraintEqualToAnchor:parent.topAnchor constant:pad],
        [child.bottomAnchor constraintEqualToAnchor:parent.bottomAnchor constant:-pad]]];
}
NSScrollView* scroll(NSView* document) {
    NSScrollView* view=[NSScrollView new];
    view.documentView=document;
    view.hasVerticalScroller=YES;
    view.autohidesScrollers=YES;
    view.borderType=NSNoBorder;
    view.backgroundColor=color(Surface::Panel);
    return view;
}

NSTableView* table(NSString* idName,id owner) {
    auto view=[NSTableView new];
    auto column=[[NSTableColumn alloc] initWithIdentifier:idName];
    column.width=196;
    [view addTableColumn:column];
    view.headerView=nil;
    view.rowHeight=cn::studio::rowHeight(24);
    view.backgroundColor=color(Surface::Panel);
    view.columnAutoresizingStyle=NSTableViewLastColumnOnlyAutoresizingStyle;
    view.delegate=owner;
    view.dataSource=owner;
    return view;
}

fs::path resourceRoot() { return cpp(NSBundle.mainBundle.resourcePath); }
fs::path exeRoot() { return fs::path(cpp(NSBundle.mainBundle.executablePath)).parent_path(); }
NSURL* prepareProjectsDirectory() {
    try {
        const auto directory = cn::ensureProjectsDirectory();
        return [NSURL fileURLWithFileSystemRepresentation:directory.c_str() isDirectory:YES relativeToURL:nil];
    } catch (const std::exception& error) {
        NSLog(@"Не удалось подготовить папку проектов: %@", ns(error.what()));
        return nil;
    }
}

fs::path compatibleExecutable(const cn::Project& project,bool mapEditor) {
    const auto metadata=project.root()/".cnovels"/"build.json";
    if (fs::is_regular_file(metadata)) {
        const auto build=cn::readJson(metadata);
        if (build.value("phase",std::string{})=="complete") {
            const auto saved=build.value(mapEditor?"editorArtifact":"artifact",std::string{});
            const fs::path bundle(saved);
            if (!saved.empty() && bundle.extension()==".app" && cn::containsPath(project.root(),bundle)) {
                const auto entry=mapEditor?fs::path("locked_tile_editor"):bundle.stem();
                const auto executable=bundle/"Contents"/"MacOS"/entry;
                if (fs::is_regular_file(executable)) return executable;
            }
        }
    }
    const auto package=project.data.value("packageName",std::string("Locked"));
    const auto relative="Output/Dist/macos/"+package+
        (mapEditor?" Map Editor.app/Contents/MacOS/locked_tile_editor":".app/Contents/MacOS/"+package);
    const auto executable=project.asset(relative);
    if (!fs::is_regular_file(executable))
        throw std::runtime_error("Сначала соберите этот проект через File → Build Project.");
    return executable;
}
}

@interface CNItem : NSObject
@property(copy) NSString* key;
@property(copy) NSString* name;
@property(copy) NSString* type;
@property(copy) NSArray<CNItem*>* children;
@property BOOL enabled;
@end
@implementation CNItem
@end

@interface CNSceneViewport : NSView
@property CNMapView* map;
@property CNContentView* content;
@property NSTextView* descriptionView;
@property NSView* previewText;
@end
@implementation CNSceneViewport
@end

@interface CNStudioRow : NSTableRowView
@end
@implementation CNStudioRow
- (void)drawSelectionInRect:(NSRect)dirty {
    if (self.selectionHighlightStyle==NSTableViewSelectionHighlightStyleNone) return;
    [cn::studio::color(self.emphasized ? cn::studio::Surface::Selection : cn::studio::Surface::InactiveSelection) setFill];
    NSRectFill(NSIntersectionRect(self.bounds,dirty));
}
@end

@interface CNFlippedView : NSView
@end
@implementation CNFlippedView
- (BOOL)isFlipped { return YES; }
@end

namespace {
const std::string sceneTabPrefix = "scene:";

std::optional<cn::DockArea> panelHome(std::string_view key) {
    if (key == "hierarchy") return cn::DockArea::Left;
    if (key == "inspector") return cn::DockArea::Right;
    if (key == "assets" || key == "console" || key == "tiles") return cn::DockArea::Bottom;
    return std::nullopt;
}

std::string sceneTab(std::string_view id) { return sceneTabPrefix + std::string(id); }

bool isContentNode(const Json* node) {
    return node && (node->value("type",std::string{})=="Interface" || node->value("type",std::string{})=="VisualNovel");
}

const Json* displayedContent(const Json& nodes, const Json* selected, bool hasMap) {
    if (isContentNode(selected)) return selected;
    if (hasMap) return nullptr;
    for (const auto& node : nodes) {
        if (!node.value("enabled",true)) continue;
        if (isContentNode(&node)) return &node;
        if (node.contains("children")) {
            if (const auto* child=displayedContent(node.at("children"),nullptr,false)) return child;
        }
    }
    return nullptr;
}
std::string tabScene(std::string_view tab) {
    return tab.starts_with(sceneTabPrefix) ? std::string(tab.substr(sceneTabPrefix.size())) : std::string{};
}
}

@interface CNBuildProfileForm : NSObject
@property(readonly) NSView* view;
@property(readonly) NSString* target;
@property(readonly) NSString* config;
@property(readonly) NSString* version;
- (instancetype)initWithProject:(const cn::Project&)project profiles:(const Json&)profiles;
- (Json)profiles;
- (void)bindBuildButton:(NSButton*)button;
@end

@implementation CNBuildProfileForm {
    NSPopUpButton* _platform;
    NSPopUpButton* _configuration;
    NSTextField* _versionField;
    NSTextField* _destination;
    NSTextField* _status;
    __weak NSButton* _buildButton;
    Json _profiles;
    std::string _active;
}
- (instancetype)initWithProject:(const cn::Project&)project profiles:(const Json&)profiles {
    if (!(self=[super init])) return nil;
    _profiles=profiles;
    _platform=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    [_platform addItemsWithTitles:@[@"macOS",@"Windows",@"Linux"]];
    _platform.target=self;
    _platform.action=@selector(platformChanged:);
    _configuration=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    [_configuration addItemsWithTitles:@[@"Release",@"Debug"]];
    _versionField=[NSTextField textFieldWithString:@"0.1.0"];
    _destination=label(@"");
    _status=label(@"");
    const auto& startup=project.data.at("startup");
    auto form=stack(@[label(@"Платформа"),_platform,label(@"Конфигурация"),_configuration,
        label(@"Версия"),_versionField,label(@"Стартовая сцена и скрипт"),
        label(ns(startup.at("scene").get<std::string>()+"  ·  "+startup.at("source").get<std::string>())),
        label(@"Папка сборки в проекте"),_destination,_status]);
    [form.widthAnchor constraintEqualToConstant:365].active=YES;
    [_versionField.widthAnchor constraintGreaterThanOrEqualToConstant:130].active=YES;
    _view=form;
    const auto preferred=_profiles.value("selected",std::string{"macos"});
    if (preferred=="windows") [_platform selectItemWithTitle:@"Windows"];
    if (preferred=="linux") [_platform selectItemWithTitle:@"Linux"];
    [self platformChanged:nil];
    return self;
}
- (NSString*)target { return _platform.titleOfSelectedItem.lowercaseString; }
- (NSString*)config { return _configuration.titleOfSelectedItem; }
- (NSString*)version { return [_versionField.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]; }
- (void)saveCurrent {
    if (_active.empty()) return;
    _profiles["platforms"][_active]={{"config",cpp(self.config)},{"version",cpp(self.version)}};
    _profiles["selected"]=_active;
}
- (Json)profiles {
    [self saveCurrent];
    return _profiles;
}
- (void)bindBuildButton:(NSButton*)button {
    _buildButton=button;
    button.title=_active=="macos"?@"Собрать":@"Сохранить профиль";
}
- (void)platformChanged:(id)sender {
    (void)sender;
    [self saveCurrent];
    _active=cpp(self.target);
    const auto platformProfiles=_profiles.value("platforms",Json::object());
    const auto profile=platformProfiles.value(_active,Json::object());
    [_configuration selectItemWithTitle:@"Release"];
    [_configuration selectItemWithTitle:ns(profile.value("config",std::string{"Release"}))];
    _versionField.stringValue=ns(profile.value("version",std::string{"0.1.0"}));
    _destination.stringValue=ns("Output/Dist/"+_active);
#if defined(__arm64__)
    NSString* architecture=@"arm64";
#else
    NSString* architecture=@"x86_64";
#endif
    _status.stringValue=_active=="macos"
        ? [NSString stringWithFormat:@"Локальная сборка · %@",architecture]
        : [NSString stringWithFormat:@"Собирается на %@",_platform.titleOfSelectedItem];
    if (_buildButton) [self bindBuildButton:_buildButton];
}
@end

@interface CNObjectDropView : NSView
@property(copy) BOOL (^onDrop)(NSURL*);
@end
@implementation CNObjectDropView
- (instancetype)initWithFrame:(NSRect)frame {
    self=[super initWithFrame:frame];
    if (self) {
        self.wantsLayer=YES;
        self.layer.backgroundColor=color(Surface::Field).CGColor;
        self.layer.cornerRadius=3;
        self.layer.borderWidth=1;
        self.layer.borderColor=color(Surface::Border).CGColor;
        [self registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    }
    return self;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    const BOOL supported=draggedFurniture(sender.draggingPasteboard)!=nil &&
        (sender.draggingSourceOperationMask&NSDragOperationCopy)!=0;
    self.layer.borderColor=color(supported?Surface::Accent:Surface::Border).CGColor;
    return supported?NSDragOperationCopy:NSDragOperationNone;
}
- (void)draggingExited:(id<NSDraggingInfo>)sender {
    (void)sender;
    self.layer.borderColor=color(Surface::Border).CGColor;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    [self draggingExited:sender];
    auto url=draggedFurniture(sender.draggingPasteboard);
    auto apply=self.onDrop;
    return url && apply && apply(url);
}
@end

@interface CNObjectGridItem : NSCollectionViewItem
- (void)showEntry:(const ObjectLibraryEntry&)entry;
@end
@implementation CNObjectGridItem {
    NSImageView* _preview;
    NSTextField* _title;
    NSTextField* _kind;
    NSTextField* _cells;
}
- (void)loadView {
    self.view=[NSView new];
    self.view.wantsLayer=YES;
    self.view.layer.cornerRadius=3;
    self.view.layer.borderWidth=1;
    _preview=objectPreview();
    [_preview.heightAnchor constraintEqualToConstant:50].active=YES;
    _title=label(@"",12,YES);
    _kind=label(@"",11);
    _cells=label(@"",11);
    _kind.textColor=_cells.textColor=color(Surface::Caption);
    auto form=stack(@[_preview,_title,_kind,_cells]);
    form.spacing=2;
    for (NSView* row in form.arrangedSubviews) [row.widthAnchor constraintEqualToAnchor:form.widthAnchor].active=YES;
    pin(self.view,form,5);
    [self updateSelectionStyle];
}
- (void)updateSelectionStyle {
    self.view.layer.backgroundColor=color(self.isSelected?Surface::Selection:Surface::List).CGColor;
    self.view.layer.borderColor=color(self.isSelected?Surface::Accent:Surface::Border).CGColor;
}
- (void)setSelected:(BOOL)selected {
    [super setSelected:selected];
    if (self.isViewLoaded) [self updateSelectionStyle];
}
- (void)showEntry:(const ObjectLibraryEntry&)entry {
    (void)self.view;
    setObjectPreview(_preview,entry.sprite);
    _title.stringValue=ns(entry.title);
    _kind.stringValue=objectKindLabel(entry.kind);
    _cells.stringValue=cellDimensions(entry.cells);
    self.view.toolTip=ns(entry.path);
    self.view.accessibilityLabel=[NSString stringWithFormat:@"%@, %@, %@",_title.stringValue,_kind.stringValue,_cells.stringValue];
}
@end

@interface CNObjectLibrary : NSObject <NSTableViewDataSource,NSTableViewDelegate,NSSearchFieldDelegate,
    NSCollectionViewDataSource,NSCollectionViewDelegate>
@property(readonly) NSView* view;
@property(weak) NSButton* confirm;
- (instancetype)initWithEntries:(std::vector<ObjectLibraryEntry>)entries current:(const std::string&)current;
- (std::string)chosenAsset;
- (void)revealSelection;
@end

@implementation CNObjectLibrary {
    NSView* _view;
    NSSearchField* _search;
    NSPopUpButton* _kind;
    NSSegmentedControl* _mode;
    NSTableView* _results;
    NSCollectionView* _grid;
    NSScrollView *_listScroll,*_gridScroll;
    NSTextField* _assetPath;
    NSTextField* _empty;
    std::vector<ObjectLibraryEntry> _entries;
    std::vector<std::size_t> _rows;
    NSInteger _selectedRow;
    BOOL _refreshing;
}

- (instancetype)initWithEntries:(std::vector<ObjectLibraryEntry>)entries current:(const std::string&)current {
    self=[super init];
    if (!self) return nil;
    _entries=std::move(entries);
    _selectedRow=-1;
    _search=[NSSearchField new];
    _search.placeholderString=@"Название или путь к ассету";
    _search.accessibilityLabel=@"Поиск объектов";
    _search.delegate=self;
    _search.sendsSearchStringImmediately=YES;
    _kind=compactPopup(@[@"Все типы",objectKindLabel(cn::FurnitureKind::WallTexture),
        objectKindLabel(cn::FurnitureKind::FloorTexture),objectKindLabel(cn::FurnitureKind::Ceiling),
        objectKindLabel(cn::FurnitureKind::FloorObject)],0);
    _kind.accessibilityLabel=@"Тип объекта";
    _kind.target=self;
    _kind.action=@selector(filter:);
    [_kind.widthAnchor constraintEqualToConstant:178].active=YES;
    _mode=[NSSegmentedControl segmentedControlWithLabels:@[@"Список",@"Иконки"]
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(changeMode:)];
    _mode.accessibilityLabel=@"Вид библиотеки";
    _mode.selectedSegment=[NSUserDefaults.standardUserDefaults boolForKey:@"studio-object-library-icons"]?1:0;
    auto filters=stack(@[_search,_kind,_mode],NSUserInterfaceLayoutOrientationHorizontal);

    _results=table(@"name",self);
    _results.accessibilityLabel=@"Объекты";
    _results.rowHeight=cn::studio::rowHeight(32);
    _results.headerView=[NSTableHeaderView new];
    _results.tableColumns.firstObject.title=@"Объект";
    _results.target=self;
    _results.doubleAction=@selector(chooseTableRow:);
    auto types=[[NSTableColumn alloc] initWithIdentifier:@"kind"];
    types.title=@"Тип";
    types.width=176;
    [_results addTableColumn:types];
    auto sizes=[[NSTableColumn alloc] initWithIdentifier:@"cells"];
    sizes.title=@"Размер";
    sizes.width=105;
    [_results addTableColumn:sizes];
    _results.columnAutoresizingStyle=NSTableViewFirstColumnOnlyAutoresizingStyle;
    _listScroll=scroll(_results);

    auto layout=[NSCollectionViewFlowLayout new];
    layout.itemSize=NSMakeSize(153,cn::studio::rowHeight(113));
    layout.minimumInteritemSpacing=8;
    layout.minimumLineSpacing=8;
    layout.sectionInset=NSEdgeInsetsMake(5,5,5,5);
    _grid=[NSCollectionView new];
    _grid.collectionViewLayout=layout;
    _grid.selectable=YES;
    _grid.dataSource=self;
    _grid.delegate=self;
    _grid.backgroundColors=@[color(Surface::Panel)];
    _grid.accessibilityLabel=@"Иконки объектов";
    [_grid registerClass:CNObjectGridItem.class forItemWithIdentifier:@"object"];
    auto doubleClick=[[NSClickGestureRecognizer alloc] initWithTarget:self action:@selector(chooseGridItem:)];
    doubleClick.numberOfClicksRequired=2;
    doubleClick.delaysPrimaryMouseButtonEvents=NO;
    [_grid addGestureRecognizer:doubleClick];
    _gridScroll=scroll(_grid);

    _assetPath=label(@"",11);
    _assetPath.lineBreakMode=NSLineBreakByTruncatingMiddle;
    _assetPath.textColor=color(Surface::Caption);
    _empty=label(@"Объекты не найдены",13);
    _empty.textColor=color(Surface::Caption);
    _empty.alignment=NSTextAlignmentCenter;
    _view=[[NSView alloc] initWithFrame:NSMakeRect(0,0,660,410)];
    _view.wantsLayer=YES;
    _view.layer.backgroundColor=color(Surface::Panel).CGColor;
    filters.frame=NSMakeRect(0,382,660,26);
    _listScroll.frame=_gridScroll.frame=NSMakeRect(0,24,660,350);
    _empty.frame=NSMakeRect(0,185,660,24);
    _assetPath.frame=NSMakeRect(0,0,660,17);
    for (NSView* child in @[filters,_listScroll,_gridScroll,_empty,_assetPath]) {
        child.translatesAutoresizingMaskIntoConstraints=YES;
        child.autoresizingMask=NSViewWidthSizable;
        [_view addSubview:child];
    }
    [self filter:nil];
    for (std::size_t row=0;row<_rows.size();++row) {
        if (_entries[_rows[row]].path!=current) continue;
        _selectedRow=row;
        break;
    }
    [self changeMode:nil];
    return self;
}

- (std::string)chosenAsset {
    return _selectedRow>=0?_entries[_rows.at(_selectedRow)].path:std::string{};
}

- (void)controlTextDidChange:(NSNotification*)notification { [self filter:notification.object]; }

- (void)filter:(id)sender {
    (void)sender;
    const auto selection=[self chosenAsset];
    const auto text=[_search.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    const auto type=_kind.indexOfSelectedItem;
    _rows.clear();
    _selectedRow=-1;
    for (std::size_t index=0;index<_entries.size();++index) {
        const auto& entry=_entries[index];
        if (type>0 && static_cast<NSInteger>(entry.kind)!=type-1) continue;
        if (text.length && ![ns(entry.title) localizedCaseInsensitiveContainsString:text] &&
            ![ns(entry.path) localizedCaseInsensitiveContainsString:text]) continue;
        if (entry.path==selection) _selectedRow=_rows.size();
        _rows.push_back(index);
    }
    if (_selectedRow<0 && !_rows.empty()) _selectedRow=0;
    [self reloadVisibleResults];
}

- (void)changeMode:(id)sender {
    if (sender) [NSUserDefaults.standardUserDefaults setBool:_mode.selectedSegment==1 forKey:@"studio-object-library-icons"];
    [self reloadVisibleResults];
}

- (void)reloadVisibleResults {
    _refreshing=YES;
    const BOOL icons=_mode.selectedSegment==1;
    _listScroll.hidden=icons;
    _gridScroll.hidden=!icons;
    _empty.hidden=!_rows.empty();
    if (icons) {
        [_grid reloadData];
        if (_selectedRow>=0) {
            auto path=[NSIndexPath indexPathForItem:_selectedRow inSection:0];
            _grid.selectionIndexPaths=[NSSet setWithObject:path];
        } else _grid.selectionIndexPaths=[NSSet set];
    } else {
        [_results reloadData];
        if (_selectedRow>=0) {
            [_results selectRowIndexes:[NSIndexSet indexSetWithIndex:_selectedRow] byExtendingSelection:NO];
        } else [_results deselectAll:nil];
    }
    _refreshing=NO;
    [self updateSelection];
    dispatch_async(dispatch_get_main_queue(),^{ [self revealSelection]; });
}

- (void)revealSelection {
    if (_selectedRow<0 || !_view.window) return;
    [_view layoutSubtreeIfNeeded];
    if (_mode.selectedSegment==1) {
        [_grid layoutSubtreeIfNeeded];
        [_grid scrollToItemsAtIndexPaths:_grid.selectionIndexPaths scrollPosition:NSCollectionViewScrollPositionCenteredVertically];
    } else [_results scrollRowToVisible:_selectedRow];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView { (void)tableView; return _rows.size(); }
- (NSView*)tableView:(NSTableView*)tableView viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    const auto& entry=_entries[_rows.at(row)];
    if ([column.identifier isEqualToString:@"name"]) {
        auto cell=(NSTableCellView*)[tableView makeViewWithIdentifier:column.identifier owner:self];
        if (!cell) {
            cell=[NSTableCellView new];
            cell.identifier=column.identifier;
            auto preview=objectPreview();
            auto title=label(@"",12);
            auto form=stack(@[preview,title],NSUserInterfaceLayoutOrientationHorizontal);
            [preview.widthAnchor constraintEqualToConstant:28].active=YES;
            [preview.heightAnchor constraintEqualToConstant:27].active=YES;
            [title setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                             forOrientation:NSLayoutConstraintOrientationHorizontal];
            pin(cell,form);
            cell.imageView=preview;
            cell.textField=title;
        }
        setObjectPreview(cell.imageView,entry.sprite);
        cell.textField.stringValue=ns(entry.title);
        cell.toolTip=ns(entry.path);
        return cell;
    }
    auto field=(NSTextField*)[tableView makeViewWithIdentifier:column.identifier owner:self];
    if (!field) { field=label(@"",12); field.identifier=column.identifier; }
    field.stringValue=[column.identifier isEqualToString:@"kind"]?objectKindLabel(entry.kind):cellDimensions(entry.cells);
    field.toolTip=field.stringValue;
    return field;
}

- (void)tableViewSelectionDidChange:(NSNotification*)notification {
    (void)notification;
    if (_refreshing || _listScroll.hidden) return;
    _selectedRow=_results.selectedRow;
    [self updateSelection];
}
- (void)chooseTableRow:(id)sender {
    (void)sender;
    if (_results.clickedRow>=0 && self.confirm.enabled) [self.confirm performClick:nil];
}

- (NSInteger)collectionView:(NSCollectionView*)view numberOfItemsInSection:(NSInteger)section {
    (void)view; (void)section;
    return _rows.size();
}
- (__kindof NSCollectionViewItem*)collectionView:(NSCollectionView*)view itemForRepresentedObjectAtIndexPath:(NSIndexPath*)path {
    auto item=(CNObjectGridItem*)[view makeItemWithIdentifier:@"object" forIndexPath:path];
    [item showEntry:_entries[_rows.at(path.item)]];
    return item;
}
- (void)collectionView:(NSCollectionView*)view didSelectItemsAtIndexPaths:(NSSet<NSIndexPath*>*)paths {
    (void)view;
    if (_refreshing || _gridScroll.hidden || !paths.count) return;
    _selectedRow=paths.anyObject.item;
    [self updateSelection];
}
- (void)chooseGridItem:(NSClickGestureRecognizer*)gesture {
    const auto path=[_grid indexPathForItemAtPoint:[gesture locationInView:_grid]];
    if (!path) return;
    _selectedRow=path.item;
    [self updateSelection];
    [self.confirm performClick:nil];
}

- (void)updateSelection {
    const auto selection=[self chosenAsset];
    self.confirm.enabled=!selection.empty();
    _assetPath.stringValue=ns(selection);
    _assetPath.toolTip=ns(selection);
}
@end

@interface CNLightSample : NSView
- (void)showLight:(const cn::SceneLight&)light;
@end

@implementation CNLightSample {
    std::optional<cn::SceneLight> _light;
    std::unique_ptr<SDL_Surface,std::integral_constant<decltype(&SDL_DestroySurface),&SDL_DestroySurface>> _surface;
    std::unique_ptr<SDL_Renderer,std::integral_constant<decltype(&SDL_DestroyRenderer),&SDL_DestroyRenderer>> _renderer;
    cn::SceneLighting _lighting;
    NSImage* _image;
}

- (BOOL)isFlipped { return YES; }
- (void)showLight:(const cn::SceneLight&)light {
    _light=light;
    _image=nil;
    [self setNeedsDisplay:YES];
}

- (NSImage*)raster {
    if (!_light) return nil;
    constexpr int width=224,height=106,tile=12;
    if (!_renderer) {
        _surface.reset(SDL_CreateSurface(width,height,SDL_PIXELFORMAT_RGBA32));
        if (!_surface) return nil;
        _renderer.reset(SDL_CreateSoftwareRenderer(_surface.get()));
        if (!_renderer) return nil;
    }
    SDL_SetRenderDrawColor(_renderer.get(),103,105,109,255);
    SDL_RenderClear(_renderer.get());
    for (int y=0;y<height;y+=tile) for (int x=0;x<width;x+=tile) {
        const auto shade=Uint8((x/tile+y/tile)%2?169:151);
        const SDL_FRect rect{float(x+1),float(y+1),tile-1.f,tile-1.f};
        SDL_SetRenderDrawColor(_renderer.get(),shade,shade,shade,255);
        SDL_RenderFillRect(_renderer.get(),&rect);
    }
    auto light=*_light;
    const auto scale=std::min({.55f,(width-24.f)/(2*light.radius.x),(height-14.f)/(2*light.radius.y)});
    const SDL_FPoint anchor{width*.5f,height*.5f};
    const auto origin=light.shadowOrigin;
    const auto center=light.center;
    light.center=anchor;
    light.shadowOrigin={anchor.x+(origin.x-center.x)*scale,anchor.y+(origin.y-center.y)*scale};
    light.radius={light.radius.x*scale,light.radius.y*scale};
    light.softness*=scale;
    const SDL_FRect obstacle{anchor.x+light.radius.x*.42f,anchor.y-light.radius.y*.44f,6,light.radius.y*.88f};
    SDL_SetRenderDrawColor(_renderer.get(),95,95,95,255);
    SDL_RenderFillRect(_renderer.get(),&obstacle);
    _lighting.clear();
    _lighting.add_occluder(obstacle);
    _lighting.add_light(light);
    if (!_lighting.apply(_renderer.get(),width,height,{47,47,49,255})) return nil;
    SDL_RenderPresent(_renderer.get());
    auto bitmap=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:width pixelsHigh:height
        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:0 bitsPerPixel:32];
    if (!bitmap.bitmapData) return nil;
    for (int row=0;row<height;++row) {
        std::memcpy(bitmap.bitmapData+row*bitmap.bytesPerRow,
                    static_cast<const unsigned char*>(_surface->pixels)+row*_surface->pitch,width*4);
    }
    auto image=[[NSImage alloc] initWithSize:NSMakeSize(width,height)];
    [image addRepresentation:bitmap];
    return image;
}

- (void)drawRect:(NSRect)dirty {
    [NSGraphicsContext saveGraphicsState];
    NSRectClip(self.bounds);
    [cn::studio::color(cn::studio::Surface::Field) setFill];
    NSRectFill(NSIntersectionRect(dirty,self.bounds));
    if (!_image) _image=[self raster];
    if (!_image) { [NSGraphicsContext restoreGraphicsState]; return; }
    const auto scale=std::min(NSWidth(self.bounds)/_image.size.width,NSHeight(self.bounds)/_image.size.height);
    const auto size=NSMakeSize(_image.size.width*scale,_image.size.height*scale);
    [_image drawInRect:NSMakeRect(NSMidX(self.bounds)-size.width/2,NSMidY(self.bounds)-size.height/2,size.width,size.height)
        fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    [NSGraphicsContext restoreGraphicsState];
}
@end

@interface CNLightSlider : NSSlider
@property(readonly,getter=isTrackingGesture) BOOL trackingGesture;
@end
@implementation CNLightSlider
- (void)mouseDown:(NSEvent*)event {
    _trackingGesture=YES;
    [super mouseDown:event];
    _trackingGesture=NO;
    [NSApp sendAction:self.action to:self.target from:self];
}
@end

namespace {
struct BatchNumber {
    double minimum, maximum, scale=1.;
    bool integer=false;
};

struct BatchFacings {
    std::vector<std::string> keys, values;
};

struct BatchInput {
    __strong NSControl* control;
    std::string key;
    std::optional<Json> common;
    std::optional<BatchNumber> numeric;
    std::vector<Json> options;
};

std::optional<Json> sharedSelectionValue(const std::vector<const Json*>& nodes,const auto& read) {
    if (nodes.empty()) return std::nullopt;
    const auto first=read(*nodes.front());
    for (auto node : nodes)
        if (read(*node)!=first) return std::nullopt;
    return first;
}
}

@interface CNStudio : NSObject <NSApplicationDelegate,NSWindowDelegate,NSOutlineViewDelegate,NSOutlineViewDataSource,NSTableViewDelegate,NSTableViewDataSource,NSSplitViewDelegate>
@end

@implementation CNStudio {
    NSWindow* _window;
    NSPanel* _preferences;
    NSPopUpButton* _fontSizePicker;
    NSSlider* _scrollSensitivity;
    NSTextField* _scrollSensitivityValue;
    NSView* _start;
    NSView* _editor;
    cn::ProjectCatalog _startCatalog;
    std::vector<StartProjectRow> _startRows;
    NSTableView* _startTable;
    NSSearchField* _startSearch;
    NSButton* _startOpen;
    NSButton* _startShowRecents;
    BOOL _allStartRecents;
    NSTextField* _startEmpty;
    NSDateFormatter* _startDateFormat;
    NSTextField* _projectTitle;
    NSTextField* _status;
    cn::DockLayout _dock;
    NSArray<CNDockView*>* _dockViews;
    NSMutableDictionary<NSString*, CNSceneViewport*>* _sceneViews;
    NSSplitView *_workSplit,*_topSplit;
    Json _savedDock;
    NSOutlineView* _tree;
    CNItem* _treeRoot;
    CNMapView* _map;
    NSStackView* _inspector;
    CNLightSample* _lightSample;
    NSColorWell* _lightColorWell;
    NSColorSampler* _lightSampler;
    CNLightSlider *_intensitySlider,*_falloffSlider;
    NSStackView *_lightAngleRow,*_lightShadowRow;
    CNObjectDropView* _objectDropView;
    NSTextField *_nameField,*_assetField,*_layoutField,*_xField,*_yField,*_widthField,*_heightField;
    NSButton *_enabled,*_editorVisible,*_editorLocked;
    NSButton *_mapLighting,*_followPlayer,*_castShadows;
    NSTextField *_ambient,*_lightColor,*_radius,*_radiusY,*_intensity,*_angle,*_shadowSoftness,*_falloff,*_triggerAction;
    NSPopUpButton *_lightShape,*_furnitureView,*_doorSize,*_doorAxis,*_doorBinding;
    NSPopUpButton *_tagField,*_objectLayerField,*_playerFacing;
    cn::LayerMask _visibleLayers;
    NSTextField *_objectLightX,*_objectLightY,*_audioSourceField,*_audioVolume,*_audioRange;
    NSButton *_snapToGrid,*_objectLightEnabled,*_audioEnabled,*_audioAutoplay,*_audioLoop,*_audioWhenValue;
    NSPopUpButton* _audioCondition;
    std::vector<Json> _audioRefs;
    NSTextField* _doorOpenAsset;
    NSButton* _doorStartsOpen;
    std::vector<Json> _doorRefs;
    std::vector<std::string> _furnitureViews;
    std::vector<BatchInput> _batchInputs;
    NSMutableDictionary<NSString*,NSString*>* _furnitureNames;
    NSSearchField* _search;
    NSTableView *_folders,*_assets;
    NSTextView* _console;
    NSView *_hierarchyPanel,*_inspectorPanel,*_assetPanel,*_consolePanel,*_tilePanel;
    CNTilePalette* _palette;
    std::string _paletteKey;
    NSArray<NSString*> *_folderEntries,*_assetEntries;
    std::string _folder;
    std::optional<cn::Project> _project;
    std::map<std::string,std::unique_ptr<cn::Document>> _documents;
    std::vector<std::string> _order;
    std::string _active;
    std::map<std::string,std::string> _drafts;
    NSTimer* _timer;
    NSTask* _game;
    NSTask* _build;
    BOOL _refreshing;
    BOOL _quitAfterCapture;
    NSUInteger _ticks;
    Json _lastState;
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    NSApp.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    [self installMenus];
    _window=[[CNStudioWindow alloc] initWithContentRect:NSMakeRect(0,0,1240,805)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    _window.title=@"C-Novel-Studio";
    _window.minSize=NSMakeSize(865,620);
    _window.delegate=self;
    _window.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    _window.backgroundColor=color(Surface::Toolbar);
    [_window center];
    [self showStart];
    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    _timer=[NSTimer scheduledTimerWithTimeInterval:.45 target:self selector:@selector(tick:) userInfo:nil repeats:YES];

    NSArray<NSString*>* args=NSProcessInfo.processInfo.arguments;
    const auto project=[args indexOfObject:@"--project"];
    if (project!=NSNotFound && project+1<args.count) [self openProject:args[project+1]];
    _quitAfterCapture=[args containsObject:@"--quit-after-snapshot"];
    const auto snapshot=[args indexOfObject:@"--snapshot"];
    if (snapshot!=NSNotFound && snapshot+1<args.count) {
        const auto output=args[snapshot+1];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,350*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
            try { [self capture:fs::path(cpp(output))]; }
            catch(const std::exception& error) { std::fprintf(stderr,"%s\n",error.what()); std::exit(1); }
            if (self->_quitAfterCapture) [NSApp terminate:nil];
        });
    }
}
- (void)applicationDidBecomeActive:(NSNotification*)notification {
    (void)notification;
    if (_start && _window.contentView==_start) [self reloadStartProjects];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app { (void)app; return YES; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)app {
    (void)app;
    return [self canCloseDocuments]?NSTerminateNow:NSTerminateCancel;
}
- (void)applicationWillTerminate:(NSNotification*)notification {
    (void)notification;
    [_timer invalidate];
    if (_game.running) [_game terminate];
    [self writeState:NO];
}
- (BOOL)windowShouldClose:(NSWindow*)window { (void)window; return [self canCloseDocuments]; }

- (void)installMenus {
    NSMenu* bar=[NSMenu new];
    NSApp.mainMenu=bar;
    const auto add=^(NSString* title, NSArray<NSArray<NSString*>*>* rows) {
        auto root=[NSMenuItem new];
        [bar addItem:root];
        NSMenu* menu=[[NSMenu alloc] initWithTitle:title];
        root.submenu=menu;
        for (NSArray<NSString*>* row in rows) {
            NSMenuItem* item=[[NSMenuItem alloc] initWithTitle:row[0] action:NSSelectorFromString(row[1]) keyEquivalent:row[2]];
            if ([row[1] isEqualToString:@"terminate:"] || [row[1] isEqualToString:@"orderFrontStandardAboutPanel:"])
                item.target=NSApp;
            else if (![@[@"cut:",@"copy:",@"paste:",@"selectAll:"] containsObject:row[1]]) item.target=self;
            [menu addItem:item];
        }
    };
    add(@"C-Novel-Studio", @[@[@"О программе C-Novel-Studio",@"orderFrontStandardAboutPanel:",@""],
        @[@"Настройки…",@"preferences:",@","],@[@"Quit C-Novel-Studio",@"terminate:",@"q"]]);
    add(@"File", @[@[@"Create New Project…",@"newProject:",@"n"],@[@"Open Project…",@"chooseProject:",@"o"],
        @[@"Save Scene",@"save:",@"s"],@[@"Close Scene",@"closeScene:",@"w"],@[@"Project Settings…",@"projectSettings:",@""],@[@"Теги и слои…",@"editObjectMetadata:",@""],@[@"Переменные игры…",@"editGameVariables:",@""],
        @[@"Build Project…",@"build:",@"b"],@[@"Close Project",@"closeProject:",@""]]);
    add(@"Edit", @[@[@"Undo",@"undo:",@"z"],@[@"Redo",@"redo:",@"Z"],@[@"Cut",@"cut:",@"x"],@[@"Copy",@"copy:",@"c"],
        @[@"Paste",@"paste:",@"v"],@[@"Select All",@"selectAll:",@"a"],@[@"Add Scene Object…",@"addMenu:",@""]]);
    add(@"View", @[@[@"Frame Selection",@"frame:",@"f"],@[@"Paint Walls",@"paintMode:",@""],@[@"Палитра тайлов",@"tileBrush:",@""],@[@"Предпросмотр света",@"toggleLighting:",@""],@[@"Видимые слои…",@"editVisibleLayers:",@""],@[@"Assets",@"showAssets:",@""],@[@"Console",@"showConsole:",@""]]);
    add(@"Window", @[@[@"Иерархия",@"showHierarchy:",@""],@[@"Инспектор",@"showInspector:",@""],
        @[@"Ассеты",@"showAssets:",@""],@[@"Консоль",@"showConsole:",@""],@[@"Палитра тайлов",@"tileBrush:",@""],@[@"Сбросить раскладку",@"resetDock:",@""],
        @[@"Play Project",@"playProject:",@"r"],@[@"Play Current Scene",@"playScene:",@""],@[@"Stop Preview",@"stop:",@""],@[@"Open Map Editor",@"mapEditor:",@""]]);
    add(@"Help", @[@[@"Controls",@"help:",@""]]);
}

- (void)preferences:(id)sender {
    (void)sender;
    if (!_preferences) {
        _preferences=[[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,512,250)
            styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable backing:NSBackingStoreBuffered defer:NO];
        _preferences.title=@"Настройки Studio";
        _preferences.releasedWhenClosed=NO;
        _preferences.backgroundColor=color(Surface::Panel);
        _fontSizePicker=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
        _fontSizePicker.target=self;
        _fontSizePicker.action=@selector(setPreferredFontSize:);
        _fontSizePicker.accessibilityLabel=@"Размер шрифта редактора";
        for (NSInteger size=cn::studio::minFontSize; size<=cn::studio::maxFontSize; ++size) {
            [_fontSizePicker addItemWithTitle:[NSString stringWithFormat:@"%ld пт",(long)size]];
            _fontSizePicker.lastItem.tag=size;
        }
        _scrollSensitivity=[NSSlider sliderWithValue:sceneScrollSensitivity()
            minValue:cn::studio::minSceneScrollSensitivity maxValue:cn::studio::maxSceneScrollSensitivity
            target:self action:@selector(setPreferredScrollSensitivity:)];
        _scrollSensitivity.continuous=YES;
        _scrollSensitivity.accessibilityLabel=@"Чувствительность прокрутки сцены";
        [_scrollSensitivity.widthAnchor constraintEqualToConstant:164].active=YES;
        _scrollSensitivityValue=label(@"",12);
        [_scrollSensitivityValue.widthAnchor constraintGreaterThanOrEqualToConstant:52].active=YES;
        auto form=stack(@[label(@"Внешний вид",16,YES),
            stack(@[label(@"Размер шрифта"),_fontSizePicker,
                button(@"По умолчанию",self,@selector(resetPreferredFontSize:))],NSUserInterfaceLayoutOrientationHorizontal),
            label(@"Иерархия   ·   Ассеты   ·   Инспектор",12),
            label(@"Навигация по сцене",16,YES),
            label(@"Чувствительность прокрутки",12),
            stack(@[_scrollSensitivity,_scrollSensitivityValue,
                button(@"По умолчанию",self,@selector(resetPreferredScrollSensitivity:))],NSUserInterfaceLayoutOrientationHorizontal)]);
        form.spacing=12;
        form.translatesAutoresizingMaskIntoConstraints=NO;
        [_preferences.contentView addSubview:form];
        [NSLayoutConstraint activateConstraints:@[
            [form.leadingAnchor constraintEqualToAnchor:_preferences.contentView.leadingAnchor constant:20],
            [form.trailingAnchor constraintLessThanOrEqualToAnchor:_preferences.contentView.trailingAnchor constant:-20],
            [form.topAnchor constraintEqualToAnchor:_preferences.contentView.topAnchor constant:20]]];
        [_preferences center];
    }
    [_fontSizePicker selectItemWithTag:cn::studio::fontSize()];
    [self showScrollSensitivity:sceneScrollSensitivity()];
    [_preferences makeKeyAndOrderFront:nil];
}

- (void)showScrollSensitivity:(NSInteger)value {
    _scrollSensitivity.integerValue=value;
    _scrollSensitivityValue.stringValue=[NSString stringWithFormat:@"%ld%%",(long)value];
}

- (void)setPreferredScrollSensitivity:(NSSlider*)sender {
    const auto value=sender.integerValue;
    [NSUserDefaults.standardUserDefaults setInteger:value forKey:sceneScrollSensitivityKey];
    [self showScrollSensitivity:value];
    for (CNSceneViewport* viewport in _sceneViews.allValues) viewport.map.scrollSensitivity=value;
}

- (void)resetPreferredScrollSensitivity:(id)sender {
    (void)sender;
    _scrollSensitivity.integerValue=cn::studio::defaultSceneScrollSensitivity;
    [self setPreferredScrollSensitivity:_scrollSensitivity];
}

- (void)setFontSize:(NSInteger)size {
    if (!cn::studio::changeFontSize(size)) return;
    [_fontSizePicker selectItemWithTag:cn::studio::fontSize()];
    _tree.rowHeight=cn::studio::rowHeight(25);
    for (NSTableView* tableView : {_folders,_assets,_startTable}) {
        if (!tableView) continue;
        tableView.rowHeight=cn::studio::rowHeight(24);
        [tableView noteHeightOfRowsWithIndexesChanged:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0,tableView.numberOfRows)]];
    }
    for (CNDockView* dock in _dockViews) [dock updateTypography];
    for (CNSceneViewport* viewport in _sceneViews.allValues) [viewport.map setNeedsDisplay:YES];
    [_window.contentView layoutSubtreeIfNeeded];
    [self writeState:YES];
}

- (void)setPreferredFontSize:(NSPopUpButton*)sender { [self setFontSize:sender.selectedTag]; }
- (void)resetPreferredFontSize:(id)sender { (void)sender; [self setFontSize:cn::studio::defaultFontSize]; }

- (void)performanceSettings:(id)sender {
    (void)sender;
    auto alert=[NSAlert new];
    alert.messageText=@"Производительность";
    auto rates=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    const auto current=dragLightingRate();
    for (const int rate : {0,5,10,15,20,30}) {
        [rates addItemWithTitle:rate?[NSString stringWithFormat:@"%d кадр/с",rate]:@"Выключено"];
        rates.lastItem.tag=rate;
    }
    if ([rates indexOfItemWithTag:current]<0) {
        [rates addItemWithTitle:[NSString stringWithFormat:@"%ld кадр/с",(long)current]];
        rates.lastItem.tag=current;
    }
    [rates selectItemWithTag:current];
    rates.accessibilityLabel=@"Частота обновления света при перетаскивании";
    auto form=stack(@[label(@"Свет при перетаскивании"),rates]);
    [form.widthAnchor constraintEqualToConstant:328].active=YES;
    alert.accessoryView=form;
    [alert addButtonWithTitle:@"Применить"];
    [alert addButtonWithTitle:@"Отмена"];
    [alert beginSheetModalForWindow:_window completionHandler:^(NSModalResponse response) {
        if (response!=NSAlertFirstButtonReturn) return;
        const auto rate=rates.selectedTag;
        [NSUserDefaults.standardUserDefaults setInteger:rate forKey:dragLightingRateKey];
        for (CNSceneViewport* viewport in self->_sceneViews.allValues) viewport.map.dragLightingFPS=rate;
        [self writeState:YES];
    }];
}

- (void)report:(NSString*)message {
    if (_status) _status.stringValue=message;
    if (_console) {
        [_console.textStorage appendAttributedString:[[NSAttributedString alloc] initWithString:[message stringByAppendingString:@"\n"]
            attributes:@{NSFontAttributeName:_console.font, NSForegroundColorAttributeName:color(Surface::Text)}]];
        [_console scrollRangeToVisible:NSMakeRange(_console.string.length,0)];
    }
}

- (void)error:(const std::exception&)error {
    auto text=ns(error.what());
    [self report:text];
    auto alert=[NSAlert new];
    alert.messageText=@"C-Novel-Studio";
    alert.informativeText=text;
    [alert runModal];
}

- (void)showStart {
    _editor=nil;
    _console=nil;
    _status=nil;
    _start=[NSView new];
    _start.wantsLayer=YES;
    _start.layer.backgroundColor=_window.backgroundColor.CGColor;

    auto heading=label(@"C-Novel-Studio",32,YES);
    auto title=label(@"Проекты",16,YES);
    auto create=button(@"Создать проект…",self,@selector(newProject:));
    create.layer.backgroundColor=color(Surface::Selection).CGColor;
    auto browse=button(@"Открыть другой проект…",self,@selector(chooseProject:));
    browse.toolTip=@"Выбрать файл project.cnproj или папку";
    auto folder=button(@"Показать папку проектов",self,@selector(revealProjectsFolder:));
    auto actions=stack(@[create,browse,folder]);
    actions.spacing=8;
    [actions.widthAnchor constraintEqualToConstant:258].active=YES;
    for (NSView* view in actions.arrangedSubviews) [view.widthAnchor constraintEqualToAnchor:actions.widthAnchor].active=YES;

    _startSearch=[NSSearchField new];
    trackFont(_startSearch);
    _startSearch.placeholderString=@"Найти проект по имени или папке";
    _startSearch.accessibilityLabel=@"Поиск проектов";
    _startSearch.target=self;
    _startSearch.action=@selector(filterStartProjects:);
    _startSearch.sendsSearchStringImmediately=YES;

    _startOpen=button(@"Открыть выбранный",self,@selector(openSelectedProject:));
    _startOpen.keyEquivalent=@"\r";
    _startOpen.enabled=NO;
    _allStartRecents=NO;
    _startShowRecents=button(@"Все недавние",self,@selector(toggleStartRecents:));
    _startShowRecents.hidden=YES;
    [_startOpen.widthAnchor constraintGreaterThanOrEqualToConstant:165].active=YES;
    _startTable=table(@"start-project",self);
    _startTable.target=self;
    _startTable.doubleAction=@selector(openSelectedProject:);
    _startTable.allowsEmptySelection=YES;
    _startTable.gridStyleMask=NSTableViewGridNone;
    _startTable.intercellSpacing=NSMakeSize(0,0);
    _startTable.backgroundColor=NSColor.clearColor;
    _startTable.accessibilityLabel=@"Список проектов";
    auto projectList=scroll(_startTable);
    projectList.drawsBackground=NO;
    projectList.automaticallyAdjustsContentInsets=NO;
    auto listBox=[NSView new];
    listBox.wantsLayer=YES;
    listBox.layer.cornerRadius=4;
    listBox.layer.backgroundColor=color(Surface::Panel).CGColor;
    pin(listBox,projectList,7);
    _startEmpty=label(@"",13);
    _startEmpty.textColor=NSColor.secondaryLabelColor;
    _startEmpty.lineBreakMode=NSLineBreakByWordWrapping;
    _startEmpty.maximumNumberOfLines=0;
    _startEmpty.translatesAutoresizingMaskIntoConstraints=NO;
    [listBox addSubview:_startEmpty];

    auto listActions=stack(@[_startOpen,_startShowRecents],NSUserInterfaceLayoutOrientationHorizontal);
    auto list=stack(@[title,_startSearch,listBox,listActions]);
    list.spacing=9;
    for (NSView* wide in @[_startSearch,listBox]) [wide.widthAnchor constraintEqualToAnchor:list.widthAnchor].active=YES;
    auto columns=stack(@[list,actions],NSUserInterfaceLayoutOrientationHorizontal);
    columns.alignment=NSLayoutAttributeTop;
    columns.spacing=26;
    [list setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    auto content=stack(@[heading,columns]);
    content.spacing=21;
    content.translatesAutoresizingMaskIntoConstraints=NO;
    [_start addSubview:content];
    [NSLayoutConstraint activateConstraints:@[
        [_startEmpty.leadingAnchor constraintEqualToAnchor:listBox.leadingAnchor constant:17],
        [_startEmpty.trailingAnchor constraintEqualToAnchor:listBox.trailingAnchor constant:-17],
        [_startEmpty.topAnchor constraintEqualToAnchor:listBox.topAnchor constant:22],
        [listBox.heightAnchor constraintGreaterThanOrEqualToConstant:160],
        [actions.topAnchor constraintEqualToAnchor:columns.topAnchor],
        [list.bottomAnchor constraintEqualToAnchor:columns.bottomAnchor],
        [columns.widthAnchor constraintEqualToAnchor:content.widthAnchor],
        [content.widthAnchor constraintLessThanOrEqualToConstant:1000],
        [content.centerXAnchor constraintEqualToAnchor:_start.centerXAnchor],
        [content.leadingAnchor constraintGreaterThanOrEqualToAnchor:_start.leadingAnchor constant:32],
        [content.topAnchor constraintEqualToAnchor:_start.topAnchor constant:46],
        [content.bottomAnchor constraintEqualToAnchor:_start.bottomAnchor constant:-42]]];
    auto fill=[content.widthAnchor constraintEqualToAnchor:_start.widthAnchor constant:-100];
    fill.priority=NSLayoutPriorityDefaultHigh;
    fill.active=YES;

    _startDateFormat=[NSDateFormatter new];
    _startDateFormat.locale=[NSLocale localeWithLocaleIdentifier:@"ru_RU"];
    _startDateFormat.dateStyle=NSDateFormatterMediumStyle;
    _window.title=@"C-Novel-Studio";
    _window.contentView=_start;
    [self reloadStartProjects];
    [_window makeFirstResponder:_startTable];
}

- (void)reloadStartProjects {
    if (!_startTable) return;
    fs::path directory;
    if (NSURL* url=prepareProjectsDirectory()) directory=url.fileSystemRepresentation;
    std::vector<fs::path> recents;
    for (id value in [[NSUserDefaults standardUserDefaults] arrayForKey:@"recent-projects"]) {
        if ([value isKindOfClass:NSString.class]) recents.emplace_back(cpp(value));
    }
    const auto selected=_startTable.selectedRow;
    fs::path previous;
    if (selected>=0 && static_cast<std::size_t>(selected)<_startRows.size() && _startRows[selected].project)
        previous=_startRows[selected].project->manifest;
    _startRows.clear();
    _startCatalog=cn::projectCatalog(directory,recents);
    [self populateStartRows:previous];
}

- (void)filterStartProjects:(id)sender {
    (void)sender;
    [self populateStartRows:fs::path{}];
}

- (void)toggleStartRecents:(id)sender {
    (void)sender;
    _allStartRecents=!_allStartRecents;
    const auto selected=_startTable.selectedRow;
    fs::path current;
    if (selected>=0 && static_cast<std::size_t>(selected)<_startRows.size() && _startRows[selected].project)
        current=_startRows[selected].project->manifest;
    [self populateStartRows:current];
}

- (void)populateStartRows:(const fs::path&)previous {
    _startRows.clear();
    const auto query=[_startSearch.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    constexpr std::size_t previewCount=4;
    const bool compact=!query.length && !_allStartRecents && !_startCatalog.local.empty();
    _startShowRecents.hidden=query.length || _startCatalog.recent.size()<=previewCount || _startCatalog.local.empty();
    _startShowRecents.title=_allStartRecents?@"Свернуть недавние":@"Все недавние";
    for (const auto& [recent, projects] : {std::pair{false,&_startCatalog.local},std::pair{true,&_startCatalog.recent}}) {
        bool needsHeader=true;
        std::size_t visible=0;
        for (const auto& project : *projects) {
            if (recent && compact && visible>=previewCount) break;
            if (query.length && ![ns(project.name) localizedCaseInsensitiveContainsString:query] &&
                ![ns(project.manifest.parent_path().string()) localizedCaseInsensitiveContainsString:query]) continue;
            if (needsHeader) { _startRows.push_back({nullptr,recent}); needsHeader=false; }
            _startRows.push_back({&project,recent});
            ++visible;
        }
    }
    [_startTable reloadData];
    NSInteger row=-1;
    for (std::size_t i=0; i<_startRows.size(); ++i) {
        if (!_startRows[i].project) continue;
        if (row<0) row=static_cast<NSInteger>(i);
        if (_startRows[i].project->manifest==previous) { row=static_cast<NSInteger>(i); break; }
    }
    if (row>=0) [_startTable selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
    else [_startTable deselectAll:nil];
    _startOpen.enabled=row>=0;
    _startEmpty.hidden=row>=0;
    _startEmpty.stringValue=query.length?@"По этому запросу проекты не найдены.":
        @"Создайте проект или откройте существующий. Проекты из папки «Документы/C-Novel-Projects» появятся здесь.";
}

- (void)openSelectedProject:(id)sender {
    const auto row=sender==_startTable?_startTable.clickedRow:_startTable.selectedRow;
    if (row<0 || static_cast<std::size_t>(row)>=_startRows.size() || !_startRows[row].project) return;
    const auto path=ns(_startRows[row].project->manifest.string());
    [self openProject:path];
}

- (void)revealProjectsFolder:(id)sender {
    (void)sender;
    if (NSURL* directory=prepareProjectsDirectory()) [[NSWorkspace sharedWorkspace] openURL:directory];
}

- (fs::path)engineRoot {
    auto path=exeRoot();
    while (!path.empty()) {
        if (fs::is_regular_file(path/"Tools"/"cnovels") && fs::is_regular_file(path/"CMakeLists.txt")) return path;
        const auto previous=path;
        path=path.parent_path();
        if (path==previous) break;
    }
    return {};
}

- (void)chooseProject:(id)sender {
    (void)sender;
    auto panel=[NSOpenPanel openPanel];
    panel.canChooseDirectories=YES;
    panel.canChooseFiles=YES;
    panel.allowsMultipleSelection=NO;
    panel.message=@"Выберите project.cnproj или папку проекта.";
    if (NSURL* directory = prepareProjectsDirectory()) panel.directoryURL = directory;
    if ([panel runModal]==NSModalResponseOK) [self openProject:panel.URL.path];
}

- (void)newProject:(id)sender {
    (void)sender;
    auto form=[NSAlert new];
    form.messageText=@"Создать проект";
    form.informativeText=@"Шаблон включает меню, первую комнату и пролог.";
    auto name=[[NSTextField alloc] initWithFrame:NSMakeRect(0,0,335,27)];
    name.stringValue=@"Моя новелла";
    form.accessoryView=name;
    [form addButtonWithTitle:@"Выбрать папку…"];
    [form addButtonWithTitle:@"Отмена"];
    if ([form runModal]!=NSAlertFirstButtonReturn) return;
    auto folder=[NSOpenPanel openPanel];
    folder.canChooseDirectories=YES;
    folder.canChooseFiles=NO;
    folder.prompt=@"Создать";
    if (NSURL* directory = prepareProjectsDirectory()) folder.directoryURL = directory;
    if ([folder runModal]!=NSModalResponseOK) return;
    try {
        auto project=cn::Project::create(cpp(folder.URL.path),cpp(name.stringValue),resourceRoot()/"Starter");
        [self openProject:ns(project.manifest.string())];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)openProject:(NSString*)path {
    try {
        auto project=cn::Project::open(cpp(path));
        if (![self canCloseDocuments]) return;
        [self writeState:NO];
        [self stop:nil];
        _documents.clear();
        _active.clear();
        _order.clear();
        _drafts.clear();
        _project=std::move(project);
        [self buildEditor];
        [self restoreDock];
        [self rememberProject];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)rememberProject {
    if (!_project) return;
    auto defaults=[NSUserDefaults standardUserDefaults];
    auto location=ns(_project->manifest.string());
    NSMutableArray* recents=[[defaults arrayForKey:@"recent-projects"] mutableCopy] ?: [NSMutableArray array];
    [recents removeObject:location];
    [recents insertObject:location atIndex:0];
    while (recents.count>12) [recents removeLastObject];
    [defaults setObject:recents forKey:@"recent-projects"];
}

- (void)closeProject:(id)sender {
    (void)sender;
    if (![self canCloseDocuments]) return;
    [self stop:nil];
    [self writeState:NO];
    _project.reset();
    _documents.clear();
    _order.clear();
    _drafts.clear();
    _active.clear();
    [self showStart];
}

- (void)buildEditor {
    _editor=[NSView new];
    _editor.wantsLayer=YES;
    _editor.layer.backgroundColor=_window.backgroundColor.CGColor;
    _window.contentView=_editor;
    _window.title=[@"C-Novel-Studio — " stringByAppendingString:ns(_project->name())];
    _projectTitle=label(ns(_project->name()),15,YES);
    _status=label(@"",11);
    _status.textColor=NSColor.secondaryLabelColor;
    auto toolbar=stack(@[_projectTitle,button(@"Играть",self,@selector(playProject:)),
        button(@"Играть отсюда",self,@selector(playScene:)),button(@"Стоп",self,@selector(stop:)),
        button(@"Собрать…",self,@selector(build:))],NSUserInterfaceLayoutOrientationHorizontal);
    auto performance=button(@"Производительность…",self,@selector(performanceSettings:));
    _dock=cn::DockLayout::defaults();
    _savedDock=Json();
    _map=nil;
    _sceneViews=[NSMutableDictionary dictionary];
    _workSplit=[NSSplitView new];
    _workSplit.vertical=NO;
    _workSplit.dividerStyle=NSSplitViewDividerStyleThin;
    _workSplit.delegate=self;
    _topSplit=[NSSplitView new];
    _topSplit.vertical=YES;
    _topSplit.dividerStyle=NSSplitViewDividerStyleThin;
    _topSplit.delegate=self;
    auto dockViews=[NSMutableArray<CNDockView*> array];
    __weak CNStudio* weakSelf=self;
    for (const auto area : cn::dockAreas) {
        auto dock=[[CNDockView alloc] initWithFrame:NSZeroRect];
        dock.onSelect=^(NSString* key){[weakSelf selectDockTab:cpp(key)];};
        dock.onClose=^(NSString* key){[weakSelf closeDockTab:cpp(key)];};
        dock.onDrag=^(NSString* key,NSPoint location,BOOL completed){[weakSelf dragDockTab:cpp(key) location:location completed:completed];};
        [dockViews addObject:dock];
        if (area!=cn::DockArea::Bottom) [_topSplit addArrangedSubview:dock];
    }
    _dockViews=dockViews;
    [_workSplit addArrangedSubview:_topSplit];
    [_workSplit addArrangedSubview:_dockViews[static_cast<std::size_t>(cn::DockArea::Bottom)]];

    _tree=[NSOutlineView new];
    _tree.allowsMultipleSelection=YES;
    NSTableColumn* hierarchy=[[NSTableColumn alloc] initWithIdentifier:@"tree"];
    [_tree addTableColumn:hierarchy];
    _tree.outlineTableColumn=hierarchy;
    _tree.headerView=nil;
    _tree.rowHeight=cn::studio::rowHeight(25);
    _tree.backgroundColor=color(Surface::List);
    _tree.columnAutoresizingStyle=NSTableViewLastColumnOnlyAutoresizingStyle;
    _tree.dataSource=self;
    _tree.delegate=self;
    _hierarchyPanel=[NSView new];
    auto addObject=button(@"+",self,@selector(addMenu:));
    addObject.toolTip=@"Добавить объект сцены";
    addObject.accessibilityLabel=@"Добавить объект сцены";
    [self panel:_hierarchyPanel header:addObject body:scroll(_tree)];

    _inspector=stack(@[]);
    _inspector.spacing=7;
    auto inspection=[CNFlippedView new];
    _inspector.translatesAutoresizingMaskIntoConstraints=NO;
    [inspection addSubview:_inspector];
    _inspectorPanel=scroll(inspection);
    auto clip=((NSScrollView*)_inspectorPanel).contentView;
    inspection.translatesAutoresizingMaskIntoConstraints=NO;
    [NSLayoutConstraint activateConstraints:@[
        [inspection.leadingAnchor constraintEqualToAnchor:clip.leadingAnchor],
        [inspection.topAnchor constraintEqualToAnchor:clip.topAnchor],
        [inspection.widthAnchor constraintEqualToAnchor:clip.widthAnchor],
        [_inspector.leadingAnchor constraintEqualToAnchor:inspection.leadingAnchor constant:11],
        [_inspector.trailingAnchor constraintEqualToAnchor:inspection.trailingAnchor constant:-11],
        [_inspector.topAnchor constraintEqualToAnchor:inspection.topAnchor constant:10],
        [_inspector.bottomAnchor constraintEqualToAnchor:inspection.bottomAnchor constant:-10]]];

    _assetPanel=[self assetView];
    _console=[NSTextView new];
    _console.editable=NO;
    trackFont(_console,[NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular]);
    _console.backgroundColor=color(Surface::Panel);
    _console.textColor=color(Surface::Text);
    _consolePanel=scroll(_console);
    _tilePanel=[NSView new];
    _palette=nil;
    _paletteKey.clear();

    for (NSView* view in @[toolbar,performance,_workSplit,_status]) { view.translatesAutoresizingMaskIntoConstraints=NO; [_editor addSubview:view]; }
    [NSLayoutConstraint activateConstraints:@[
        [toolbar.leadingAnchor constraintEqualToAnchor:_editor.leadingAnchor constant:10],
        [toolbar.topAnchor constraintEqualToAnchor:_editor.topAnchor constant:6],
        [toolbar.trailingAnchor constraintLessThanOrEqualToAnchor:performance.leadingAnchor constant:-12],
        [performance.trailingAnchor constraintEqualToAnchor:_editor.trailingAnchor constant:-10],
        [performance.topAnchor constraintEqualToAnchor:toolbar.topAnchor],
        [_workSplit.leadingAnchor constraintEqualToAnchor:_editor.leadingAnchor],
        [_workSplit.trailingAnchor constraintEqualToAnchor:_editor.trailingAnchor],
        [_workSplit.topAnchor constraintEqualToAnchor:toolbar.bottomAnchor constant:7],
        [_status.leadingAnchor constraintEqualToAnchor:_editor.leadingAnchor constant:10],
        [_status.trailingAnchor constraintEqualToAnchor:_editor.trailingAnchor constant:-10],
        [_status.bottomAnchor constraintEqualToAnchor:_editor.bottomAnchor constant:-7],
        [_workSplit.bottomAnchor constraintEqualToAnchor:_status.topAnchor constant:-6]]];
    [_editor layoutSubtreeIfNeeded];
    [self setDefaultSplitSizes];
    const auto name=ns(_project->manifest.string());
    _topSplit.autosaveName=[@"CNovelStudio.columns." stringByAppendingString:name];
    _workSplit.autosaveName=[@"CNovelStudio.rows." stringByAppendingString:name];
    [self loadAssets];
}

- (void)setDefaultSplitSizes {
    [_topSplit setPosition:216 ofDividerAtIndex:0];
    [_topSplit setPosition:_topSplit.bounds.size.width-254 ofDividerAtIndex:1];
    [_workSplit setPosition:_workSplit.bounds.size.height-247 ofDividerAtIndex:0];
}

- (CNSceneViewport*)sceneViewport:(const std::string&)idName {
    if (idName.empty()) return nil;
    const auto key=ns(idName);
    if (auto existing=_sceneViews[key]) return existing;
    auto viewport=[CNSceneViewport new];
    viewport.map=[[CNMapView alloc] initWithFrame:NSZeroRect];
    viewport.map.dragLightingFPS=dragLightingRate();
    viewport.map.scrollSensitivity=sceneScrollSensitivity();
    __weak CNStudio* weakSelf=self;
    viewport.map.onFocus=^{[weakSelf selectDockTab:sceneTab(cpp(key))];};
    viewport.map.onSelect=^(NSString* idValue){[weakSelf select:cpp(idValue)];};
    viewport.map.onToggleSelect=^(NSString* idValue){[weakSelf toggleSelection:cpp(idValue)];};
    viewport.map.onClearSelection=^{[weakSelf select:"scene"];};
    viewport.map.onMove=^(NSString* idValue,double x,double y){
        try { [weakSelf moveObject:cpp(idValue) x:x y:y]; }
        catch (const std::exception& error) { [weakSelf report:ns(error.what())]; }
    };
    viewport.map.onLightEdit=^(NSString* idValue,const Json& patch){
        try { [weakSelf editLightOnMap:cpp(idValue) patch:patch]; }
        catch (const std::exception& error) { [weakSelf error:error]; }
    };
    viewport.map.onTile=^(NSString* layer,NSInteger x,NSInteger y,std::uint32_t gid){[weakSelf paintTile:layer x:x y:y gid:gid];};
    viewport.map.onPaint=^(NSInteger x,NSInteger y,BOOL erase){[weakSelf paintX:x y:y erase:erase];};
    viewport.descriptionView=[NSTextView new];
    viewport.descriptionView.editable=NO;
    trackFont(viewport.descriptionView,[NSFont monospacedSystemFontOfSize:13 weight:NSFontWeightRegular]);
    viewport.descriptionView.backgroundColor=color(Surface::Panel);
    viewport.descriptionView.textColor=color(Surface::Text);
    viewport.descriptionView.textContainerInset=NSMakeSize(18,18);
    viewport.previewText=scroll(viewport.descriptionView);
    pin(viewport,viewport.map);
    pin(viewport,viewport.previewText);
    viewport.content=[CNContentView new];
    viewport.content.hidden=YES;
    viewport.content.onEdit=^{
        [weakSelf updateCanvasFor:cpp(key)];
        [weakSelf rememberProject];
        [weakSelf report:@"Ассет сохранён"];
    };
    viewport.content.onEvents=^{
        [weakSelf selectDockTab:sceneTab(cpp(key))];
        [weakSelf buttonEvents:nil];
    };
    pin(viewport,viewport.content);
    _sceneViews[key]=viewport;
    return viewport;
}

- (void)panel:(NSView*)panel header:(NSView*)header body:(NSView*)body {
    for (NSView* view in @[header,body]) {view.translatesAutoresizingMaskIntoConstraints=NO; [panel addSubview:view];}
    [NSLayoutConstraint activateConstraints:@[
        [header.topAnchor constraintEqualToAnchor:panel.topAnchor constant:6],
        [header.leadingAnchor constraintEqualToAnchor:panel.leadingAnchor constant:8],
        [header.trailingAnchor constraintLessThanOrEqualToAnchor:panel.trailingAnchor constant:-8],
        [header.heightAnchor constraintGreaterThanOrEqualToConstant:24],
        [body.topAnchor constraintEqualToAnchor:header.bottomAnchor constant:5],
        [body.leadingAnchor constraintEqualToAnchor:panel.leadingAnchor],
        [body.trailingAnchor constraintEqualToAnchor:panel.trailingAnchor],
        [body.bottomAnchor constraintEqualToAnchor:panel.bottomAnchor]]];
}
- (CGFloat)splitView:(NSSplitView*)split constrainMinCoordinate:(CGFloat)minimum ofSubviewAt:(NSInteger)index {
    (void)index;
    return std::max<CGFloat>(minimum,split.isVertical?115:240);
}
- (CGFloat)splitView:(NSSplitView*)split constrainMaxCoordinate:(CGFloat)maximum ofSubviewAt:(NSInteger)index {
    (void)index;
    return std::min<CGFloat>(maximum,(split.isVertical?split.bounds.size.width:split.bounds.size.height)-115);
}

- (NSView*)assetView {
    auto view=[NSView new];
    auto panes=[NSSplitView new];
    panes.vertical=YES;
    panes.dividerStyle=NSSplitViewDividerStyleThin;
    _folders=table(@"folder",self);
    _assets=table(@"asset",self);
    _assets.target=self;
    _assets.doubleAction=@selector(openAsset:);
    [_assets setDraggingSourceOperationMask:NSDragOperationCopy forLocal:YES];
    [_assets setDraggingSourceOperationMask:NSDragOperationCopy forLocal:NO];
    auto files=[NSView new];
    _search=[[NSSearchField alloc] initWithFrame:NSZeroRect];
    trackFont(_search);
    _search.placeholderString=@"Поиск ассетов";
    _search.target=self;
    _search.action=@selector(filterAssets:);
    _search.sendsSearchStringImmediately=YES;
    [_search setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self panel:files header:_search body:scroll(_assets)];
    [panes addArrangedSubview:scroll(_folders)];
    [panes addArrangedSubview:files];
    pin(view,panes);
    dispatch_async(dispatch_get_main_queue(),^{
        if (NSWidth(panes.bounds)>120) [panes setPosition:std::min<CGFloat>(204,NSWidth(panes.bounds)*.40) ofDividerAtIndex:0];
    });
    return view;
}

- (void)loadAssets {
    _folder="Assets";
    _furnitureNames=[NSMutableDictionary dictionary];
    NSMutableArray<NSString*>* entries=[NSMutableArray arrayWithObject:@"Assets"];
    std::error_code error;
    const auto root=_project->root();
    for (const auto& entry : fs::recursive_directory_iterator(root/"Assets",fs::directory_options::skip_permission_denied,error))
        if (entry.is_directory(error) && !entry.path().filename().string().starts_with("."))
            [entries addObject:ns(entry.path().lexically_relative(root).generic_string())];
    _folderEntries=[entries sortedArrayUsingSelector:@selector(localizedStandardCompare:)];
    [_folders reloadData];
    [self filterAssets:nil];
}

- (NSString*)furnitureName:(NSString*)relative {
    if (auto* stored=_furnitureNames[relative]) return stored;
    try {
        const auto definition=cn::readJson(_project->asset(cpp(relative)));
        auto* title=ns(definition.value("name",cpp(relative.lastPathComponent)));
        _furnitureNames[relative]=title;
        return title;
    } catch (const std::exception&) {
        return relative.lastPathComponent;
    }
}

- (void)filterAssets:(id)sender {
    (void)sender;
    NSMutableArray<NSString*>* entries=[NSMutableArray array];
    if (!_project) return;
    try {
        const auto needle=_search.stringValue;
        const auto root=_project->root();
        const auto folder=_project->asset(_folder);
        const auto add=[&](const fs::directory_entry& entry) {
            if (!entry.is_regular_file() || entry.path().filename().string().starts_with(".")) return;
            auto filename=ns(entry.path().filename().string());
            const auto relative=ns(entry.path().lexically_relative(root).generic_string());
            if (!needle.length || [filename localizedCaseInsensitiveContainsString:needle] ||
                (entry.path().extension()==".furniture" && [[self furnitureName:relative] localizedCaseInsensitiveContainsString:needle]))
                [entries addObject:relative];
        };
        std::error_code error;
        if (needle.length) {
            for (const auto& file : fs::recursive_directory_iterator(root/"Assets",fs::directory_options::skip_permission_denied,error)) add(file);
        } else {
            for (const auto& file : fs::directory_iterator(folder,error)) add(file);
            if (_folder=="Assets") {
                for (const auto& [id,file] : _project->data.at("scenes").items()) { (void)id; [entries addObject:ns(file)]; }
            }
        }
        _assetEntries=[entries sortedArrayUsingSelector:@selector(localizedStandardCompare:)];
        [_assets reloadData];
    } catch(const std::exception& error) { [self report:ns(error.what())]; }
}

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
    if (tableView==_startTable) return static_cast<NSInteger>(_startRows.size());
    return tableView==_folders?_folderEntries.count:_assetEntries.count;
}

- (BOOL)tableView:(NSTableView*)view isGroupRow:(NSInteger)row {
    return view==_startTable && row>=0 && static_cast<std::size_t>(row)<_startRows.size() && !_startRows[row].project;
}
- (BOOL)tableView:(NSTableView*)view shouldSelectRow:(NSInteger)row {
    return ![self tableView:view isGroupRow:row];
}
- (CGFloat)tableView:(NSTableView*)view heightOfRow:(NSInteger)row {
    if (view==_startTable) {
        const auto extra=cn::studio::rowHeight(0);
        return [self tableView:view isGroupRow:row]?33+extra:55+2*extra;
    }
    return view.rowHeight;
}

- (NSTableRowView*)tableView:(NSTableView*)view rowViewForRow:(NSInteger)row {
    (void)view; (void)row;
    return [CNStudioRow new];
}
- (NSTableRowView*)outlineView:(NSOutlineView*)view rowViewForItem:(id)item {
    (void)view; (void)item;
    return [CNStudioRow new];
}

- (NSView*)startRow:(NSInteger)row {
    if (row<0 || static_cast<std::size_t>(row)>=_startRows.size()) return nil;
    const auto& item=_startRows[row];
    if (!item.project) {
        auto group=label(item.recent?@"Недавние проекты":@"В папке проектов",12,YES);
        group.textColor=color(Surface::Caption);
        return group;
    }
    auto cell=[NSTableCellView new];
    const auto path=ns(item.project->manifest.parent_path().string());
    auto name=label(ns(item.project->name),14,YES);
    auto location=label(path.stringByAbbreviatingWithTildeInPath,12);
    location.textColor=NSColor.secondaryLabelColor;
    location.toolTip=path;
    [location setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    auto titles=stack(@[name,location]);
    titles.spacing=3;
    auto changed=label(@"",11);
    changed.textColor=NSColor.secondaryLabelColor;
    if (item.project->edited) {
        using namespace std::chrono;
        const auto now=file_clock::now();
        const auto timestamp=system_clock::now()+duration_cast<system_clock::duration>(*item.project->edited-now);
        const auto seconds=duration<double>(timestamp.time_since_epoch()).count();
        changed.stringValue=[_startDateFormat stringFromDate:[NSDate dateWithTimeIntervalSince1970:seconds]];
        changed.toolTip=@"Последнее изменение файла проекта, стартового скрипта или сцены";
    }
    [changed setContentHuggingPriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    [changed setContentCompressionResistancePriority:NSLayoutPriorityRequired forOrientation:NSLayoutConstraintOrientationHorizontal];
    auto rowView=stack(@[titles,changed],NSUserInterfaceLayoutOrientationHorizontal);
    rowView.spacing=12;
    rowView.distribution=NSStackViewDistributionFill;
    rowView.translatesAutoresizingMaskIntoConstraints=NO;
    [cell addSubview:rowView];
    [location.widthAnchor constraintEqualToAnchor:titles.widthAnchor].active=YES;
    [name.widthAnchor constraintEqualToAnchor:titles.widthAnchor].active=YES;
    [NSLayoutConstraint activateConstraints:@[
        [rowView.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:9],
        [rowView.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-9],
        [rowView.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor]]];
    cell.toolTip=path;
    return cell;
}
- (NSView*)tableView:(NSTableView*)view viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    (void)column;
    if (view==_startTable) return [self startRow:row];
    auto entries=view==_folders?_folderEntries:_assetEntries;
    if (row<0 || row>=static_cast<NSInteger>(entries.count)) return nil;
    const auto file=entries[row];
    auto title=[file.pathExtension isEqualToString:@"furniture"]?[self furnitureName:file]:file.lastPathComponent;
    if (view==_folders) {
        const auto depth=file.pathComponents.count;
        auto indentation=[@"" stringByPaddingToLength:(depth-1)*3 withString:@" " startingAtIndex:0];
        title=[indentation stringByAppendingString:row?file.lastPathComponent:@"▾  Assets"];
    }
    auto field=label(title);
    field.toolTip=file;
    return field;
}
- (id<NSPasteboardWriting>)tableView:(NSTableView*)view pasteboardWriterForRow:(NSInteger)row {
    if (view!=_assets || !_project || row<0 || row>=static_cast<NSInteger>(_assetEntries.count)) return nil;
    const auto asset=_assetEntries[row];
    if (![asset.pathExtension isEqualToString:@"furniture"]) return nil;
    try {
        return [NSURL fileURLWithPath:ns(_project->asset(cpp(asset)).string())];
    } catch (const std::exception&) { return nil; }
}

- (void)tableViewSelectionDidChange:(NSNotification*)notification {
    NSTableView* tableView=notification.object;
    if (tableView==_startTable) {
        _startOpen.enabled=_startTable.selectedRow>=0;
        return;
    }
    if (tableView==_folders && _folders.selectedRow>=0) {
        _folder=cpp(_folderEntries[_folders.selectedRow]);
        _search.stringValue=@"";
        [self filterAssets:nil];
    } else if (tableView==_assets && _assets.selectedRow>=0) {
        const auto item=_assetEntries[_assets.selectedRow];
        const bool furniture=[item.pathExtension isEqualToString:@"furniture"];
        // Keep the drop target visible when a catalog asset is selected at the start of a drag.
        if (furniture && _objectDropView) return;
        [self clearInspector];
        [self field:label(furniture?[self furnitureName:item]:item.lastPathComponent,15,YES)];
        [self field:label(item,11)];
        if (furniture) {
            try {
                const auto definition=cn::readJson(_project->asset(cpp(item)));
                const auto key=definition.value("defaultView",std::string("front"));
                const auto& view=definition.at("views").at(key);
                [self field:label(objectKindLabel(cn::furnitureKind(definition)),12,YES)];
                [self field:label(cellDimensions(cn::furnitureCells(definition,key)),13)];
                auto preview=objectPreview();
                setObjectPreview(preview,{_project->asset(view.at("image")),view});
                [self field:preview];
                [preview.heightAnchor constraintEqualToConstant:94].active=YES;
                if ([self document] && cn::findMap2D([self document]->data.at("objects")))
                    [self field:button(@"Добавить на карту",self,@selector(addSelectedFurniture:))];
            } catch (const std::exception& error) { [self report:ns(error.what())]; }
        }
    }
}
- (void)openAsset:(id)sender {
    (void)sender;
    if (_assets.clickedRow<0) return;
    const auto file=cpp(_assetEntries[_assets.clickedRow]);
    try {
        for (const auto& [id,path] : _project->data.at("scenes").items()) {
            if (path==file) { [self openScene:id]; return; }
        }
        if (fs::path(file).extension()==".furniture") { [self placeFurniture:file]; return; }
        if (fs::path(file).extension()==".tmj" && _project->locked()) { [self launchMap:_project->asset(file)]; return; }
        [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:ns(_project->asset(file).string())]];
    } catch (const std::exception& error) { [self error:error]; }
}

- (cn::Document*)document {
    const auto it=_documents.find(_active);
    return it==_documents.end()?nullptr:it->second.get();
}

- (void)loadSceneDocument:(const std::string&)idName {
    if (!_project) throw std::runtime_error("Open a project first");
    if (!_documents.contains(idName)) {
        auto doc=std::make_unique<cn::Document>(_project->scenePath(idName));
        const auto draft=_project->root()/".cnovels"/"Recovery"/doc->path.filename();
        if (fs::exists(draft)) {
            const auto prior=cn::readJson(draft);
            if (prior.value("base",std::string{})==cn::readText(doc->path) && prior.contains("scene")) {
                doc->change([&](Json& data){data=prior.at("scene");});
                [self report:@"Восстановлен черновик сцены"];
            }
        }
        _documents.emplace(idName,std::move(doc));
        _order.push_back(idName);
    }
}

- (void)openScene:(const std::string&)idName {
    [self loadSceneDocument:idName];
    const auto key=sceneTab(idName);
    _dock.open(key,cn::DockArea::Center);
    _active=idName;
    [self refresh];
}

- (void)dragDockTab:(const std::string&)tab location:(NSPoint)point completed:(BOOL)completed {
    if (!_dock.areaOf(tab)) return;
    for (const auto area : cn::dockAreas) {
        auto view=_dockViews[static_cast<std::size_t>(area)];
        const auto inside=[view containsWindowPoint:point];
        const auto index=inside?[view insertionAtWindowPoint:point]:0;
        [view highlightDrop:inside && !completed index:index];
        if (inside && completed) [self moveDockTab:tab to:area position:index];
    }
}

- (void)selectDockTab:(const std::string&)tab {
    const auto area=_dock.areaOf(tab);
    if (!area) return;
    const auto scene=tabScene(tab);
    if (_dock.group(*area).selected==tab && (scene.empty() || _active==scene)) return;
    _dock.select(tab);
    if (!scene.empty()) _active=scene;
    [self refresh];
}

- (void)closeDockTab:(const std::string&)tab {
    if (!_dock.areaOf(tab)) return;
    const auto scene=tabScene(tab);
    if (!scene.empty()) { [self closeDocument:scene]; return; }
    _dock.close(tab);
    [self refresh];
}

- (void)moveDockTab:(const std::string&)tab to:(cn::DockArea)area position:(NSUInteger)position {
    if (!_dock.areaOf(tab)) return;
    _dock.move(tab,area,position);
    if (const auto scene=tabScene(tab); !scene.empty()) _active=scene;
    [self refresh];
}

- (void)openPanel:(const std::string&)panel {
    if (!_project) return;
    if (const auto home=panelHome(panel)) {
        _dock.open(panel,*home);
        [self refresh];
    }
}

- (void)saveDock {
    if (!_project) return;
    try {
        auto state=_dock.toJson();
        state["activeScene"]=_active;
        state["visibleLayers"]=_visibleLayers;
        if (state==_savedDock) return;
        cn::writeJson(_project->root()/".cnovels"/"dock-layout.json",state);
        _savedDock=std::move(state);
    } catch (const std::exception& error) { [self report:ns(error.what())]; }
}

- (void)restoreDock {
    _visibleLayers=cn::allLayers;
    const auto file=_project->root()/".cnovels"/"dock-layout.json";
    if (fs::exists(file)) {
        try {
            const auto data=cn::readJson(file);
            _visibleLayers=cn::readLayerMask(data,"visibleLayers");
            _dock=cn::DockLayout::fromJson(data,[&](std::string_view key) {
                if (panelHome(key)) return true;
                const auto scene=tabScene(key);
                return !scene.empty() && _project->data.at("scenes").contains(scene);
            });
            for (const auto area : cn::dockAreas) {
                const auto tabs=_dock.group(area).tabs;
                for (const auto& tab : tabs) {
                    const auto scene=tabScene(tab);
                    if (scene.empty()) continue;
                    try { [self loadSceneDocument:scene]; }
                    catch (const std::exception& error) { _dock.close(tab); [self report:ns(error.what())]; }
                }
            }
            const auto active=data.value("activeScene",std::string{});
            if (_documents.contains(active)) _active=active;
            else [self chooseSceneFocus];
            _savedDock=data;
            [self refresh];
            return;
        } catch (const std::exception& error) {
            [self report:ns(error.what())];
            _dock=cn::DockLayout::defaults();
            _documents.clear();
            _order.clear();
        }
    }
    [self openScene:_project->startupScene()];
}

- (void)chooseSceneFocus {
    const auto activeTab=sceneTab(_active);
    const auto current=_dock.areaOf(activeTab);
    if (current && _dock.group(*current).selected==activeTab) return;
    for (const auto area : {cn::DockArea::Center,cn::DockArea::Left,cn::DockArea::Right,cn::DockArea::Bottom}) {
        const auto candidate=tabScene(_dock.group(area).selected);
        if (!candidate.empty()) { _active=candidate; return; }
    }
    if (!_documents.contains(_active)) _active=_order.empty()?std::string{}:_order.back();
}

- (void)resetDock:(id)sender {
    (void)sender;
    if (!_project) return;
    _dock=cn::DockLayout::defaults();
    for (const auto& idName : _order) _dock.open(sceneTab(idName),cn::DockArea::Center);
    if (!_active.empty()) _dock.select(sceneTab(_active));
    [self setDefaultSplitSizes];
    [self refresh];
}

- (void)closeScene:(id)sender { (void)sender; if (!_active.empty()) [self closeDocument:_active]; }

- (BOOL)confirmDocument:(cn::Document&)document {
    if (!document.dirty()) return YES;
    auto alert=[NSAlert new];
    alert.messageText=[@"Сохранить " stringByAppendingString:ns(document.path.filename().string())];
    [alert addButtonWithTitle:@"Сохранить"];
    [alert addButtonWithTitle:@"Отмена"];
    [alert addButtonWithTitle:@"Не сохранять"];
    const auto choice=[alert runModal];
    if (choice==NSAlertSecondButtonReturn) return NO;
    try {
        if (choice==NSAlertFirstButtonReturn) { document.save(); [self rememberProject]; }
        [self removeDraft:document];
        return YES;
    } catch(const std::exception& error) { [self error:error]; return NO; }
}
- (BOOL)canCloseDocuments {
    for (const auto& [idName,doc] : _documents) { (void)idName; if (![self confirmDocument:*doc]) return NO; }
    return YES;
}
- (void)closeDocument:(const std::string&)idName {
    const auto id=idName;
    auto it=_documents.find(id);
    if (it==_documents.end() || ![self confirmDocument:*it->second]) return;
    _documents.erase(it);
    _order.erase(std::remove(_order.begin(),_order.end(),id),_order.end());
    _dock.close(sceneTab(id));
    [_sceneViews removeObjectForKey:ns(id)];
    if (_active==id) [self chooseSceneFocus];
    [self refresh];
}

- (CNItem*)item:(const Json&)node activeParent:(BOOL)activeParent {
    auto item=[CNItem new];
    item.key=ns(node.at("id"));
    item.name=ns(node.value("name",node.at("id").get<std::string>()));
    item.type=ns(node.value("type",std::string{}));
    item.enabled=activeParent && node.value("enabled",true);
    NSMutableArray<CNItem*>* children=[NSMutableArray array];
    for (const auto& child : node.value("children",Json::array())) [children addObject:[self item:child activeParent:item.enabled]];
    item.children=children;
    return item;
}
- (NSString*)titleForDockTab:(const std::string&)key {
    if (key=="hierarchy") return @"Иерархия";
    if (key=="inspector") return @"Инспектор";
    if (key=="assets") return @"Ассеты";
    if (key=="console") return @"Консоль";
    if (key=="tiles") return @"Палитра тайлов";
    const auto* doc=_documents.at(tabScene(key)).get();
    auto title=ns(doc->path.filename().string());
    return doc->dirty()?[title stringByAppendingString:@" •"]:title;
}

- (NSView*)bodyForDockTab:(const std::string&)key {
    if (key.empty()) return nil;
    if (key=="hierarchy") return _hierarchyPanel;
    if (key=="inspector") return _inspectorPanel;
    if (key=="assets") return _assetPanel;
    if (key=="console") return _consolePanel;
    if (key=="tiles") return _tilePanel;
    return [self sceneViewport:tabScene(key)];
}

- (void)updateDockViews {
    const auto focus=_active.empty()?std::string{}:sceneTab(_active);
    for (const auto area : cn::dockAreas) {
        const auto& group=_dock.group(area);
        auto keys=[NSMutableArray<NSString*> array];
        auto titles=[NSMutableArray<NSString*> array];
        for (const auto& key : group.tabs) {
            [keys addObject:ns(key)];
            [titles addObject:[self titleForDockTab:key]];
        }
        [_dockViews[static_cast<std::size_t>(area)] showKeys:keys titles:titles selected:ns(group.selected)
                                                       focus:ns(focus) body:[self bodyForDockTab:group.selected]];
    }
    _map=[self sceneViewport:_active].map;
    [self updateTilePanel];
}

- (void)refresh {
    if (!_project || !_editor) return;
    [_map cancelMove];
    [self chooseSceneFocus];
    [self updateDockViews];
    auto doc=[self document];
    NSMutableSet<NSString*>* open=[NSMutableSet set];
    CNItem* oldRoot=_treeRoot;
    for (NSInteger row=0; row<_tree.numberOfRows; ++row) {
        CNItem* item=[_tree itemAtRow:row];
        if ([_tree isItemExpanded:item]) [open addObject:item.key];
    }
    _refreshing=YES;
    _treeRoot=doc?[self item:{{"id","scene"},{"name",doc->path.filename().string()},{"children",doc->data.at("objects")}} activeParent:YES]:nil;
    [_tree reloadData];
    if (_treeRoot) {
        [_tree expandItem:_treeRoot];
        for (CNItem* item in _treeRoot.children) if (!oldRoot || [open containsObject:item.key]) [_tree expandItem:item];
        doc->retainExistingSelection();
        [self revealSelection:*doc];
    }
    _refreshing=NO;
    [self updateInspector];
    for (const auto area : cn::dockAreas) {
        const auto scene=tabScene(_dock.group(area).selected);
        if (!scene.empty()) [self updateCanvasFor:scene];
    }
    [self saveDock];
    [self writeState:YES];
}
- (NSInteger)outlineView:(NSOutlineView*)outline numberOfChildrenOfItem:(id)item { (void)outline; return item?[(CNItem*)item children].count:(_treeRoot?1:0); }
- (id)outlineView:(NSOutlineView*)outline child:(NSInteger)index ofItem:(id)item { (void)outline; return item?[(CNItem*)item children][index]:_treeRoot; }
- (BOOL)outlineView:(NSOutlineView*)outline isItemExpandable:(id)item { (void)outline; return [(CNItem*)item children].count>0; }
- (NSView*)outlineView:(NSOutlineView*)view viewForTableColumn:(NSTableColumn*)column item:(CNItem*)item {
    (void)view; (void)column;
    auto field=label(item.name);
    field.toolTip=item.type;
    if (!item.enabled) field.textColor=NSColor.secondaryLabelColor;
    return field;
}
- (void)outlineViewSelectionDidChange:(NSNotification*)notification {
    (void)notification;
    auto doc=[self document];
    if (_refreshing || !doc) return;
    std::vector<std::string> ids;
    const auto selectedRows=_tree.selectedRowIndexes;
    for (auto index=selectedRows.firstIndex;index!=NSNotFound;index=[selectedRows indexGreaterThanIndex:index])
        ids.push_back(cpp(((CNItem*)[_tree itemAtRow:index]).key));
    if (ids.size()>1) std::erase(ids,std::string{"scene"});
    if (ids.empty()) doc->selectObject("scene");
    else {
        const auto row=_tree.clickedRow>=0 && [selectedRows containsIndex:_tree.clickedRow]
            ?_tree.clickedRow:_tree.selectedRow;
        auto nativePrimary=cpp(((CNItem*)[_tree itemAtRow:row]).key);
        auto primary=std::find(ids.begin(),ids.end(),nativePrimary);
        if (primary==ids.end()) primary=std::find(ids.begin(),ids.end(),doc->selected);
        if (primary==ids.end()) primary=ids.begin();
        doc->selected=*primary;
        ids.erase(primary);
        doc->additionalSelected=std::move(ids);
    }
    if ([selectedRows containsIndex:0] && doc->selected!="scene") {
        _refreshing=YES;
        [self revealSelection:*doc];
        _refreshing=NO;
    }
    [self updateInspector];
    [self updateCanvas];
    [self writeState:YES];
}

- (CNItem*)revealItem:(CNItem*)item key:(NSString*)key parents:(NSArray<CNItem*>*)parents {
    if ([item.key isEqualToString:key]) {
        for (CNItem* parent in parents) [_tree expandItem:parent];
        return item;
    }
    for (CNItem* child in item.children)
        if (auto match=[self revealItem:child key:key parents:[parents arrayByAddingObject:item]]) return match;
    return nil;
}
- (void)revealSelection:(const cn::Document&)doc {
    auto items=[NSMutableArray<CNItem*> array];
    for (const auto& id : doc.selection())
        if (auto item=[self revealItem:_treeRoot key:ns(id) parents:@[]]) [items addObject:item];
    auto rows=[NSMutableIndexSet indexSet];
    for (CNItem* item in items) {
        const auto index=[_tree rowForItem:item];
        if (index>=0) [rows addIndex:index];
    }
    [_tree selectRowIndexes:rows byExtendingSelection:NO];
    const auto primary=items.count?[_tree rowForItem:items.firstObject]:-1;
    if (primary>=0) [_tree scrollRowToVisible:primary];
}
- (void)selectionChanged:(const cn::Document&)doc {
    _refreshing=YES;
    [self revealSelection:doc];
    _refreshing=NO;
    [self updateInspector];
    [self updateCanvas];
    [self writeState:YES];
}
- (void)select:(const std::string&)idName {
    auto doc=[self document];
    if (!doc || (idName!="scene" && !cn::findNode(doc->data.at("objects"),idName))) return;
    doc->selectObject(idName);
    [self selectionChanged:*doc];
}
- (void)toggleSelection:(const std::string&)idName {
    auto doc=[self document];
    if (!doc || !cn::findNode(doc->data.at("objects"),idName)) return;
    if (doc->selected=="scene") doc->selectObject(idName);
    else if (doc->selected==idName) {
        if (doc->additionalSelected.empty()) doc->selectObject("scene");
        else {
            doc->selected=std::move(doc->additionalSelected.back());
            doc->additionalSelected.pop_back();
        }
    } else if (std::erase(doc->additionalSelected,idName)==0) {
        doc->additionalSelected.push_back(std::exchange(doc->selected,idName));
    }
    [self selectionChanged:*doc];
}

- (void)clearInspector {
    _batchInputs.clear();
    _lightSample=nil;
    _lightColorWell=nil;
    _intensitySlider=_falloffSlider=nil;
    _lightAngleRow=_lightShadowRow=nil;
    _objectDropView=nil;
    for (NSView* view in [_inspector.arrangedSubviews copy]) { [_inspector removeArrangedSubview:view]; [view removeFromSuperview]; }
    _nameField=_assetField=_layoutField=_xField=_yField=_widthField=_heightField=nil;
    _enabled=_editorVisible=_editorLocked=nil;
    _mapLighting=_followPlayer=_castShadows=nil;
    _ambient=_lightColor=_radius=_radiusY=_intensity=_angle=_shadowSoftness=_falloff=_triggerAction=nil;
    _lightShape=_furnitureView=_doorSize=_doorAxis=_doorBinding=nil;
    _tagField=_objectLayerField=_playerFacing=nil;
    _objectLightX=_objectLightY=_audioSourceField=_audioVolume=_audioRange=nil;
    _snapToGrid=_objectLightEnabled=_audioEnabled=_audioAutoplay=_audioLoop=_audioWhenValue=nil;
    _audioCondition=nil;
    _audioRefs.clear();
    _doorOpenAsset=nil;
    _doorStartsOpen=nil;
    _doorRefs.clear();
    _furnitureViews.clear();
}
- (void)field:(NSView*)view {
    if ([view isKindOfClass:NSControl.class]) trackFont(view);
    [_inspector addArrangedSubview:view];
    [view.widthAnchor constraintEqualToAnchor:_inspector.widthAnchor].active=YES;
}
- (NSTextField*)textEntry:(NSString*)name value:(NSString*)value {
    auto field=[[CNInspectorField alloc] initWithFrame:NSZeroRect];
    field.stringValue=value;
    field.bezeled=NO;
    inspectorControl(field);
    field.lineBreakMode=NSLineBreakByTruncatingMiddle;
    field.drawsBackground=YES;
    field.backgroundColor=color(Surface::Field);
    field.textColor=color(Surface::Text);
    field.accessibilityLabel=name;
    [field setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    trackFont(field);
    return field;
}
- (NSTextField*)entry:(NSString*)name value:(NSString*)value {
    [self field:label(name,11)];
    auto field=[self textEntry:name value:value];
    [self field:field];
    return field;
}

- (void)inspectorSection:(NSString*)title {
    auto separator=[NSBox new];
    separator.boxType=NSBoxSeparator;
    [self field:separator];
    [self field:label(title,14,YES)];
}

- (NSButton*)check:(NSString*)title value:(bool)value {
    auto field = [NSButton checkboxWithTitle:title target:nil action:nil];
    field.state = value ? NSControlStateValueOn : NSControlStateValueOff;
    [self field:field];
    return field;
}

- (NSPopUpButton*)choices:(NSString*)title options:(NSArray<NSString*>*)options index:(NSInteger)index {
    [self field:label(title,11)];
    auto control=compactPopup(options,index);
    [self field:control];
    return control;
}

- (NSTextField*)lightEntry:(NSString*)title value:(double)value {
    auto field=[self textEntry:title value:[NSString stringWithFormat:@"%.6g",value]];
    field.target=self;
    field.action=@selector(editLightProperty:);
    return field;
}

- (CNLightSlider*)lightSlider:(NSString*)title value:(double)value {
    auto slider=[[CNLightSlider alloc] initWithFrame:NSZeroRect];
    slider.minValue=0;
    slider.maxValue=100;
    slider.doubleValue=value;
    slider.continuous=YES;
    slider.target=self;
    slider.action=@selector(editLightProperty:);
    slider.accessibilityLabel=title;
    [slider setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [slider setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    return slider;
}

- (NSStackView*)lightPercentRow:(NSString*)title slider:(CNLightSlider*)slider entry:(NSTextField*)entry {
    auto row=stack(@[label(title,11),slider,entry,label(@"%",11)],NSUserInterfaceLayoutOrientationHorizontal);
    row.spacing=4;
    [entry.widthAnchor constraintEqualToConstant:43].active=YES;
    return row;
}

- (void)buildLightInspector:(const Json&)node {
    const auto emitter=cn::readMapLight(node).emitter;
    _lightSample=[[CNLightSample alloc] initWithFrame:NSZeroRect];
    _lightSample.accessibilityLabel=@"Образец текущего света";
    [_lightSample.heightAnchor constraintEqualToConstant:100].active=YES;
    [self field:_lightSample];

    const auto shape=node.value("shape",std::string{"point"});
    _lightShape=compactPopup(@[@"Точечный",@"Прожектор",@"Окно"],shape=="spot"?1:shape=="window"?2:0);
    _lightShape.target=self;
    _lightShape.action=@selector(editLightProperty:);
    _lightShape.accessibilityLabel=@"Форма света";
    [self field:stack(@[label(@"Форма",11),_lightShape],NSUserInterfaceLayoutOrientationHorizontal)];

    _lightColor=[self textEntry:@"Цвет света HEX" value:ns(node.value("color",std::string{"#FFDDA6"}))];
    _lightColor.target=self;
    _lightColor.action=@selector(editLightProperty:);
    _lightColorWell=[[NSColorWell alloc] initWithFrame:NSZeroRect];
    _lightColorWell.target=self;
    _lightColorWell.action=@selector(editLightProperty:);
    _lightColorWell.continuous=NO;
    _lightColorWell.accessibilityLabel=@"Палитра цвета света";
    [_lightColorWell.widthAnchor constraintEqualToConstant:28].active=YES;
    auto pipette=button(@"Пипетка",self,@selector(sampleLightColor:));
    pipette.image=[NSImage imageWithSystemSymbolName:@"eyedropper" accessibilityDescription:nil];
    pipette.imagePosition=NSImageLeft;
    pipette.accessibilityLabel=@"Взять цвет с экрана";
    pipette.toolTip=@"Выберите пиксель на экране";
    [self field:stack(@[_lightColorWell,_lightColor,pipette],NSUserInterfaceLayoutOrientationHorizontal)];

    _radius=[self lightEntry:@"Радиус X" value:emitter.radius.x];
    _radiusY=[self lightEntry:@"Радиус Y" value:emitter.radius.y];
    auto radiusRow=stack(@[label(@"Радиус",11),label(@"X",11),_radius,label(@"Y",11),_radiusY],
                         NSUserInterfaceLayoutOrientationHorizontal);
    radiusRow.spacing=4;
    [_radius.widthAnchor constraintEqualToAnchor:_radiusY.widthAnchor].active=YES;
    [self field:radiusRow];

    const auto intensity=node.value("intensity",1.)*100;
    _intensity=[self lightEntry:@"Интенсивность в процентах" value:intensity];
    _intensitySlider=[self lightSlider:@"Интенсивность" value:intensity];
    [self field:[self lightPercentRow:@"Интенсивность" slider:_intensitySlider entry:_intensity]];
    _falloff=[self lightEntry:@"Рассеивание в процентах" value:emitter.edgeSoftness];
    _falloffSlider=[self lightSlider:@"Рассеивание" value:emitter.edgeSoftness];
    [self field:[self lightPercentRow:@"Рассеивание" slider:_falloffSlider entry:_falloff]];

    _angle=[self lightEntry:@"Направление прожектора" value:node.value("angle",90.)];
    _lightAngleRow=stack(@[label(@"Направление",11),_angle,label(@"°",11)],NSUserInterfaceLayoutOrientationHorizontal);
    [self field:_lightAngleRow];
    _castShadows=[NSButton checkboxWithTitle:@"Тени от преград" target:self action:@selector(editLightProperty:)];
    _castShadows.state=emitter.castsShadows?NSControlStateValueOn:NSControlStateValueOff;
    [self field:_castShadows];
    _shadowSoftness=[self lightEntry:@"Мягкость теней" value:emitter.softness];
    _lightShadowRow=stack(@[label(@"Мягкость теней",11),_shadowSoftness,label(@"px",11)],NSUserInterfaceLayoutOrientationHorizontal);
    [self field:_lightShadowRow];
    [self showLightInspector:node];
}

- (void)showLightInspector:(const Json&)node {
    const auto light=cn::readMapLight(node).emitter;
    _lightAngleRow.hidden=light.shape!=cn::LightShape::Flashlight;
    _lightShadowRow.hidden=!light.castsShadows;
    _lightColorWell.color=[NSColor colorWithSRGBRed:light.color.r green:light.color.g blue:light.color.b alpha:1];
    [_lightSample showLight:light];
}

- (Json)lightInspectorPatch:(id)sender {
    Json patch=Json::object();
    const auto add=[&](NSTextField* field,const char* key,double minimum,double maximum,double scale=1.) {
        if (sender && sender!=field) return;
        auto value=cpp([field.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
        std::replace(value.begin(),value.end(),',','.');
        std::size_t end=0;
        double parsed=std::numeric_limits<double>::quiet_NaN();
        try { parsed=std::stod(value,&end); } catch (const std::exception&) {}
        if (end!=value.size() || !std::isfinite(parsed) || parsed<minimum || parsed>maximum)
            throw std::runtime_error(cpp(field.accessibilityLabel)+": укажите число от "+std::to_string(int(minimum))+
                                     " до "+std::to_string(int(maximum)));
        patch[key]=parsed*scale;
    };
    if (!sender || sender==_lightShape) patch["shape"]=cpp(@[@"point",@"spot",@"window"][_lightShape.indexOfSelectedItem]);
    if (!sender || sender==_lightColor) patch["color"]=cpp(_lightColor.stringValue.uppercaseString);
    if (_objectLightX) {
        if (!sender || sender==_objectLightEnabled) patch["enabled"]=_objectLightEnabled.state==NSControlStateValueOn;
        add(_objectLightX,"offsetX",-4096,4096);
        add(_objectLightY,"offsetY",-4096,4096);
    }
    add(_radius,"radius",1,4096);
    add(_radiusY,"radius_y",1,4096);
    add(_intensity,"intensity",0,100,.01);
    if (_lightShape.indexOfSelectedItem==1) add(_angle,"angle",-3600,3600);
    add(_falloff,"edge_softness",0,100);
    if (patch.contains("edge_softness")) patch["edge_softness"]=int(std::lround(patch["edge_softness"].get<double>()));
    if (_castShadows.state==NSControlStateValueOn) add(_shadowSoftness,"softness",0,64);
    if (!sender || sender==_castShadows) patch["castsShadows"]=_castShadows.state==NSControlStateValueOn;
    return patch;
}

- (void)setLightColorValue:(NSColor*)colorValue {
    auto color=[colorValue colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    if (!color) return;
    _lightColor.stringValue=[NSString stringWithFormat:@"#%02X%02X%02X",
        unsigned(std::clamp(std::lround(color.redComponent*255),0L,255L)),
        unsigned(std::clamp(std::lround(color.greenComponent*255),0L,255L)),
        unsigned(std::clamp(std::lround(color.blueComponent*255),0L,255L))];
    [self editLightProperty:_lightColor];
}

- (void)sampleLightColor:(id)sender {
    (void)sender;
    auto doc=[self document];
    if (!doc || !_lightColor) return;
    const auto scene=_active;
    const auto selected=doc->selected;
    __weak CNStudio* weakSelf=self;
    _lightSampler=[NSColorSampler new];
    [_lightSampler showSamplerWithSelectionHandler:^(NSColor* value) {
        CNStudio* studio=weakSelf;
        if (!studio) return;
        studio->_lightSampler=nil;
        auto document=[studio document];
        if (value && document==doc && studio->_active==scene && document->selected==selected && studio->_lightColor)
            [studio setLightColorValue:value];
    }];
}

- (void)editLightProperty:(id)sender {
    auto doc=[self document];
    if (!doc || !_lightShape) return;
    if (sender==_lightColorWell) { [self setLightColorValue:_lightColorWell.color]; return; }
    auto slider=[sender isKindOfClass:CNLightSlider.class]?(CNLightSlider*)sender:nil;
    if (slider) {
        if (slider!=_intensitySlider && slider!=_falloffSlider) return;
        auto field=slider==_intensitySlider?_intensity:_falloff;
        field.doubleValue=slider.integerValue;
        sender=field;
    }
    const auto idName=doc->selected;
    try {
        const auto patch=[self lightInspectorPatch:sender];
        const auto* node=cn::findNode(doc->data.at("objects"),idName);
        if (!node) return;
        auto preview=*node;
        auto& properties=preview.at("type")=="Object"?preview.at("lightSource"):preview;
        if (sender==_radius && !properties.contains("radius_y")) properties["radius_y"]=properties.value("radius",100.);
        properties.update(patch);
        auto sample=properties;
        sample["id"]=idName;
        [self showLightInspector:sample];
        if (slider.isTrackingGesture) return;
        const auto light=cn::readMapLight(preview).emitter;
        _intensitySlider.doubleValue=light.color.a*100;
        _falloffSlider.doubleValue=light.edgeSoftness;
        doc->change([&](Json& data) { *cn::findNode(data.at("objects"),idName)=preview; });
        [self updateCanvas];
        [self writeState:YES];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)editLightOnMap:(const std::string&)idName patch:(const Json&)patch {
    auto doc=[self document];
    if (!doc || _project->locked() || doc->editorLocked.contains(idName) || doc->editorHidden.contains(idName)) return;
    doc->change([&](Json& data) {
        auto* light=cn::findNode(data.at("objects"),idName);
        if (!light || !light->value("enabled",true)) return;
        const auto type=light->value("type",std::string{});
        if (type=="Object" && light->contains("lightSource")) {
            light->at("lightSource").update(patch);
            cn::readObjectLight(*light);
        } else if (type=="Light" || type=="Light2D") {
            light->update(patch);
            cn::readMapLight(*light);
        }
    });
    [self refresh];
}

- (NSStackView*)batchRow:(NSString*)title value:(NSView*)value {
    auto titleField=label(title,11);
    [titleField setContentCompressionResistancePriority:NSLayoutPriorityDefaultHigh forOrientation:NSLayoutConstraintOrientationHorizontal];
    auto row=stack(@[titleField,value],NSUserInterfaceLayoutOrientationHorizontal);
    row.spacing=5;
    return row;
}

- (NSTextField*)batchEntry:(NSString*)title key:(const std::string&)key common:(const std::optional<Json>&)common
                  numeric:(std::optional<BatchNumber>)numeric {
    NSString* value=@"";
    if (common) {
        if (numeric) value=[NSString stringWithFormat:@"%.10g",common->get<double>()/numeric->scale];
        else value=ns(common->get<std::string>());
    }
    auto control=[self textEntry:title value:value];
    if (!common) control.placeholderString=@"—";
    control.target=self;
    control.action=@selector(editBatchInspector:);
    _batchInputs.push_back({control,key,common,numeric,{}});
    return control;
}

- (NSPopUpButton*)batchPopup:(NSString*)title key:(const std::string&)key common:(const std::optional<Json>&)common
                 choices:(const std::vector<std::pair<NSString*,Json>>&)choices {
    auto popup=compactPopup(@[],-1);
    popup.accessibilityLabel=title;
    popup.target=self;
    popup.action=@selector(editBatchInspector:);
    popup.menu.autoenablesItems=NO;
    std::vector<Json> values;
    NSInteger selected=0;
    [popup addItemWithTitle:@"—"];
    popup.lastItem.enabled=NO;
    values.push_back(nullptr);
    for (const auto& [name,value] : choices) {
        [popup addItemWithTitle:name];
        values.push_back(value);
        if (common && *common==value) selected=values.size()-1;
    }
    if (!selected && common) popup.itemArray.firstObject.title=ns(common->is_string()?common->get<std::string>():common->dump());
    [popup selectItemAtIndex:selected];
    _batchInputs.push_back({popup,key,common,std::nullopt,std::move(values)});
    return popup;
}

- (void)batchToggle:(NSString*)title key:(const std::string&)key common:(const std::optional<Json>&)common {
    auto toggle=[NSButton checkboxWithTitle:title target:self action:@selector(editBatchInspector:)];
    toggle.allowsMixedState=!common;
    toggle.state=common?(common->get<bool>()?NSControlStateValueOn:NSControlStateValueOff):NSControlStateValueMixed;
    _batchInputs.push_back({toggle,key,common,std::nullopt,{}});
    [self field:toggle];
}

- (BatchFacings)availableFacings:(const std::vector<const Json*>&)nodes {
    BatchFacings shared;
    for (const auto* node : nodes) {
        std::vector<std::string> keys;
        const auto type=node->at("type").get<std::string>();
        if (type=="Player") keys={"front","right","left"};
        else if (type=="Furniture") {
            const auto path=node->value("asset",std::string{});
            if (fs::path(path).extension()!=".furniture") return {};
            const auto asset=cn::readJson(_project->asset(path));
            for (const auto& [key,unused] : asset.at("views").items()) {
                (void)unused;
                keys.push_back(key);
            }
            shared.values.push_back(node->value("orientation",asset.value("defaultView",std::string{"front"})));
        } else return {};
        if (type=="Player") shared.values.push_back(node->value("orientation",std::string{"front"}));
        if (shared.values.size()==1) shared.keys=std::move(keys);
        else std::erase_if(shared.keys,[&](const auto& key) { return std::find(keys.begin(),keys.end(),key)==keys.end(); });
        if (shared.keys.empty()) return {};
    }
    return shared;
}

- (void)buildBatchInspector:(const cn::Document&)doc {
    std::vector<const Json*> nodes;
    for (const auto& id : doc.selection())
        if (const auto* node=cn::findNode(doc.data.at("objects"),id)) nodes.push_back(node);
    if (nodes.size()<2) return;
    [self field:label([NSString stringWithFormat:@"Выбрано объектов · %lu",(unsigned long)nodes.size()],14,YES)];

    const auto common=[&](const std::string& key,const Json& fallback) {
        return sharedSelectionValue(nodes,[&](const Json& node) {
            if (key=="radius_y") return node.value(key,node.value("radius",fallback));
            if (key=="x" || key=="y") {
                const auto dimension=key=="x"?"width":"height";
                const double size=key=="x"?480.:270.;
                return node.value(key,node.at("type")=="Camera"?Json(node.value(dimension,size)/2):fallback);
            }
            return node.value(key,fallback);
        });
    };
    const auto text=[&](NSString* title,const std::string& key,const std::string& fallback={}) {
        [self field:[self batchRow:title value:[self batchEntry:title key:key common:common(key,fallback) numeric:std::nullopt]]];
    };
    const auto number=[&](NSString* title,const std::string& key,double fallback,BatchNumber limits) {
        [self field:[self batchRow:title value:[self batchEntry:title key:key common:common(key,fallback) numeric:limits]]];
    };
    const auto choose=[&](NSString* title,const std::string& key,const Json& fallback,const std::vector<std::pair<NSString*,Json>>& choices) {
        [self field:[self batchRow:title value:[self batchPopup:title key:key common:common(key,fallback) choices:choices]]];
    };
    const auto every=[&](const auto& predicate) { return std::all_of(nodes.begin(),nodes.end(),[&](const auto* node){return predicate(*node);}); };
    const auto type=nodes.front()->at("type").get<std::string>();
    const bool sameType=every([&](const Json& node){return node.at("type")==type;});

    text(@"Название","name");
    [self batchToggle:@"Активен в игре" key:"enabled" common:common("enabled",true)];
    try {
        const auto metadata=cn::objectMetadata(_project->data);
        std::vector<std::pair<NSString*,Json>> tags,layers;
        for (const auto& tag : metadata.tags) tags.emplace_back(ns(tag),tag);
        for (int slot=0;slot<cn::layerCount;++slot) {
            if (!metadata.layers[slot].empty()) layers.emplace_back(ns(metadata.layers[slot]),slot);
        }
        auto tag=[self batchPopup:@"Тег" key:"tag" common:sharedSelectionValue(nodes,[](const Json& node){return Json(cn::objectTag(node));}) choices:tags];
        auto layer=[self batchPopup:@"Слой" key:"layer" common:sharedSelectionValue(nodes,[](const Json& node){return Json(cn::objectLayer(node));}) choices:layers];
        auto row=stack(@[[self batchRow:@"Тег" value:tag],[self batchRow:@"Слой" value:layer]],NSUserInterfaceLayoutOrientationHorizontal);
        row.distribution=NSStackViewDistributionFillEqually;
        [self field:row];
    } catch (const std::exception& error) { [self report:ns(error.what())]; }

    const bool positioned=every([](const Json& node) {
        const auto type=node.at("type").get<std::string>();
        return node.contains("x") || type=="Camera" || type=="Player" || type=="Furniture" ||
            type=="Light" || type=="Light2D" || type=="ShadowCaster2D" || type=="Trigger" || type=="Door2D" || type=="Interaction2D";
    });
    if (positioned) {
        [self inspectorSection:@"Transform"];
        constexpr BatchNumber coordinates{-1e7,1e7};
        auto x=[self batchEntry:@"Положение X" key:"x" common:common("x",0.) numeric:coordinates];
        auto y=[self batchEntry:@"Положение Y" key:"y" common:common("y",0.) numeric:coordinates];
        auto row=stack(@[label(@"Положение",11),label(@"X",11),x,label(@"Y",11),y],NSUserInterfaceLayoutOrientationHorizontal);
        [x.widthAnchor constraintEqualToAnchor:y.widthAnchor].active=YES;
        row.spacing=4;
        [self field:row];
        if (!_project->locked() && cn::findMap2D(doc.data.at("objects")))
            [self batchToggle:@"Привязать к сетке" key:"snapToGrid"
                        common:sharedSelectionValue(nodes,[](const Json& node){return Json(cn::studio::snapsToGrid(node));})];
        try {
            const auto facings=[self availableFacings:nodes];
            if (!facings.keys.empty()) {
                std::vector<std::pair<NSString*,Json>> choices;
                for (const auto& key : facings.keys)
                    choices.emplace_back(key=="front"?@"Прямо":key=="right"?@"Направо":key=="left"?@"Налево":ns(key),key);
                const auto& values=facings.values;
                const std::optional<Json> facing=std::all_of(values.begin(),values.end(),[&](const auto& item){return item==values.front();})
                    ?std::optional<Json>{values.front()}:std::nullopt;
                [self field:[self batchRow:@"Направление" value:[self batchPopup:@"Направление" key:"orientation" common:facing choices:choices]]];
            }
        } catch (const std::exception& error) { [self report:ns(error.what())]; }
    }

    if (sameType && type=="Furniture" && !_project->locked()) {
        [self inspectorSection:@"Object"];
        const auto asset=common("asset","");
        NSString* title=@"—";
        if (asset) {
            const auto path=ns(asset->get<std::string>());
            title=path.length?(fs::path(cpp(path)).extension()==".furniture"?[self furnitureName:path]:path.lastPathComponent):@"Ассет не выбран";
        }
        auto card=stack(@[[self batchRow:@"Ассет" value:label(title,12,YES)],
            button(@"Сменить ассет…",self,@selector(openObjectLibrary:))]);
        for (NSView* row in card.arrangedSubviews) [row.widthAnchor constraintEqualToAnchor:card.widthAnchor].active=YES;
        _objectDropView=[[CNObjectDropView alloc] initWithFrame:NSZeroRect];
        _objectDropView.toolTip=@"Перетащите файл .furniture для всей группы";
        pin(_objectDropView,card,5);
        [self field:_objectDropView];
        const auto scene=_active;
        const auto ids=doc.selection();
        __weak CNStudio* weakSelf=self;
        _objectDropView.onDrop=^BOOL(NSURL* url) {
            CNStudio* studio=weakSelf;
            return studio && [studio dropFurniture:url scene:scene objects:ids];
        };
    }
    if (every([](const Json& node){return node.at("type")=="Light2D" || node.at("type")=="Light";})) {
        [self inspectorSection:@"Источник света"];
        choose(@"Форма","shape","point",{{@"Точечный","point"},{@"Прожектор","spot"},{@"Окно","window"}});
        text(@"Цвет HEX","color","#FFDDA6");
        number(@"Радиус X","radius",100,{1,4096});
        number(@"Радиус Y","radius_y",100,{1,4096});
        number(@"Интенсивность, %","intensity",1,{0,100,.01});
        number(@"Рассеивание, %","edge_softness",cn::defaultLightEdgeSoftness,{0,100,1,true});
        if (every([](const Json& node){return node.value("shape",std::string{"point"})=="spot";}))
            number(@"Направление, °","angle",90,{-3600,3600});
        [self batchToggle:@"Тени от преград" key:"castsShadows" common:common("castsShadows",true)];
        number(@"Мягкость теней","softness",2,{0,64});
    }
    if (sameType && (type=="Camera" || type=="Trigger" || type=="Interaction2D" || type=="ShadowCaster2D")) {
        [self inspectorSection:type=="Camera"?@"Камера":type=="Trigger"?@"Триггер":type=="ShadowCaster2D"?@"Преграда света":@"Взаимодействие"];
        number(@"Ширина","width",type=="Camera"?480:16,{1,type=="Camera"?4096.:1e6,1,true});
        number(@"Высота","height",type=="Camera"?270:16,{1,type=="Camera"?4096.:1e6,1,true});
        if (type=="Camera") {
            [self batchToggle:@"Следовать за игроком" key:"follow" common:common("follow",true)];
            const auto mask=sharedSelectionValue(nodes,[](const Json& node){return Json(cn::readLayerMask(node,"cullingMask"));});
            auto description=mask?[NSString stringWithFormat:@"Слоёв: %d",std::popcount(mask->get<cn::LayerMask>())]:@"—";
            [self field:[self batchRow:@"Маска слоёв" value:label(description,11)]];
            [self field:button(@"Маска слоёв камеры…",self,@selector(editCameraLayers:))];
        }
        if (type=="Trigger") text(@"Действие по E","action");
    }
    if (sameType && type=="Door2D") {
        [self inspectorSection:@"Дверь 2D"];
        [self batchToggle:@"Открыта при запуске" key:"open" common:common("open",false)];
        if (every([](const Json& node){return node.contains("widthCells");})) {
            choose(@"Размер","widthCells",2,{{@"2 × 2",2},{@"3 × 2",3},{@"4 × 2",4}});
            choose(@"Стена","axis","horizontal",{{@"Горизонтальная","horizontal"},{@"Вертикальная","vertical"}});
        }
        text(@"Спрайт открытой двери","openAsset");
        std::vector<std::pair<NSString*,Json>> vars{{@"Без привязки",nullptr}};
        for (const auto& option : variableOptions(_project->data,doc.data,true))
            vars.emplace_back(variableTitle(option.ref),option.ref);
        choose(@"Переменная","openWhen",nullptr,vars);
    }
    if (sameType && (type=="Map2D" || type=="Interface" || type=="VisualNovel" || type=="Player" || type=="Door2D" || type=="Interaction2D")) {
        [self inspectorSection:@"Ресурсы"];
        text(@"Путь к ассету","asset");
        if (type=="VisualNovel") text(@"Вёрстка","layout");
        if (type=="Map2D") {
            [self batchToggle:@"Освещение 2D" key:"lighting" common:common("lighting",true)];
            text(@"Фоновый свет HEX","ambient","#504858");
        }
    }
    if (!_project->locked() && every([](const Json& node){
        const auto type=node.at("type").get<std::string>();
        return type=="Furniture" || type=="Door2D" || type=="Trigger" || type=="Interaction2D";
    })) {
        [self inspectorSection:@"При взаимодействии"];
        const auto actions=common("on_interaction",Json::array());
        if (!actions) [self field:label(@"—",12)];
        else if (actions->empty()) [self field:label(@"Действий пока нет",11)];
        else for (const auto& action : *actions) [self field:label(actionTitle(action),11)];
        [self field:button(actions?@"Настроить действия…":@"Задать общий список…",self,@selector(editInteraction:))];
    }
    if (every([](const Json& node){return node.contains("x");})) {
        [self inspectorSection:@"На холсте"];
        const auto visibility=sharedSelectionValue(nodes,[&](const Json& node){
            return Json(!doc.editorHidden.contains(node.at("id").get<std::string>()));
        });
        const auto locking=sharedSelectionValue(nodes,[&](const Json& node){
            return Json(doc.editorLocked.contains(node.at("id").get<std::string>()));
        });
        [self batchToggle:@"Виден на холсте" key:"editorVisible" common:visibility];
        [self batchToggle:@"Блокировать выбор" key:"editorLocked" common:locking];
    }
    [self field:button(@"Применить",self,@selector(applyBatchInspector:))];
}

- (Json)readBatchInput:(const BatchInput&)input {
    if (auto popup=[input.control isKindOfClass:NSPopUpButton.class]?(NSPopUpButton*)input.control:nil) {
        const auto selected=popup.indexOfSelectedItem;
        if (selected<=0) return {};
        const auto& value=input.options.at(selected);
        return input.key=="openWhen" && value.is_null()?Json::object():value;
    }
    if (auto toggle=[input.control isKindOfClass:NSButton.class]?(NSButton*)input.control:nil)
        return toggle.state==NSControlStateValueMixed?Json():Json(toggle.state==NSControlStateValueOn);
    auto field=(NSTextField*)input.control;
    auto value=cpp([field.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
    if (value.empty() && (!input.common || input.numeric || input.key=="name")) return {};
    if (!input.numeric) return value;
    if (input.common && [field.stringValue isEqualToString:[NSString stringWithFormat:@"%.10g",input.common->get<double>()/input.numeric->scale]])
        return *input.common;
    std::replace(value.begin(),value.end(),',','.');
    const auto& number=*input.numeric;
    std::size_t end=0;
    double parsed=std::numeric_limits<double>::quiet_NaN();
    try { parsed=std::stod(value,&end); } catch (const std::exception&) {}
    if (end!=value.size() || !std::isfinite(parsed) || parsed<number.minimum || parsed>number.maximum ||
        (number.integer && parsed!=std::trunc(parsed)))
        throw std::runtime_error(cpp(field.accessibilityLabel)+": значение вне допустимого диапазона");
    return number.integer?Json(static_cast<std::int64_t>(parsed)):Json(parsed*number.scale);
}

- (void)applyBatchInspector:(id)sender { (void)sender; [self editBatchInspector:nil]; }

- (void)editBatchInspector:(id)sender {
    auto doc=[self document];
    if (!doc || doc->additionalSelected.empty()) return;
    try {
        Json patch=Json::object();
        for (const auto& input : _batchInputs) {
            if (sender && input.control!=sender) continue;
            const auto value=[self readBatchInput:input];
            if (!value.is_null() && (!input.common || *input.common!=value)) patch[input.key]=value;
        }
        if (patch.empty()) return;
        const auto ids=doc->selection();
        const auto visible=patch.contains("editorVisible")?std::optional<bool>{patch.at("editorVisible")}:std::nullopt;
        const auto locked=patch.contains("editorLocked")?std::optional<bool>{patch.at("editorLocked")}:std::nullopt;
        patch.erase("editorVisible");
        patch.erase("editorLocked");
        auto coordinate=[&](const char* axis)->std::optional<double> {
            return patch.contains(axis)?std::optional<double>{patch.at(axis)}:std::nullopt;
        };
        const auto x=coordinate("x"),y=coordinate("y");
        patch.erase("x");
        patch.erase("y");
        if (patch.contains("color")) patch["color"]=cpp(ns(patch.at("color")).uppercaseString);
        for (const auto* key : {"asset","layout","openAsset"})
            if (patch.contains(key) && patch.at(key)!="" && !fs::is_regular_file(_project->asset(patch.at(key))))
                throw std::runtime_error("Ассет не найден в проекте");
        if (x || y || !patch.empty()) doc->change([&](Json& data) {
            const auto* map=cn::findMap2D(data.at("objects"));
            std::optional<cn::Map2D> grid;
            for (const auto& id : ids) {
                auto* node=cn::findNode(data.at("objects"),id);
                if (!node) throw std::runtime_error("Объект больше не находится в сцене");
                if (patch.contains("radius") && !patch.contains("radius_y") && !node->contains("radius_y"))
                    (*node)["radius_y"]=node->value("radius",100.);
                node->update(patch);
                if (patch.contains("openWhen") && patch.at("openWhen").empty()) node->erase("openWhen");
                const bool align=patch.value("snapToGrid",false);
                if (map && (align || x || y) && cn::studio::snapsToGrid(*node)) {
                    if (!grid) grid=cn::loadMap2D(*_project,*map);
                    const auto position=cn::studio::snapToGrid(*grid,*node,x.value_or(node->value("x",0.)),y.value_or(node->value("y",0.)));
                    cn::studio::setObjectPosition(*node,align || x?std::optional<double>{position.x}:std::nullopt,
                                                        align || y?std::optional<double>{position.y}:std::nullopt);
                } else cn::studio::setObjectPosition(*node,x,y);
                const auto type=node->at("type").get<std::string>();
                if (type=="Light2D" || type=="Light") cn::readMapLight(*node);
                if (type=="Map2D" && !node->value("asset",std::string{}).empty()) cn::loadMap2D(*_project,*node);
                if (type=="Camera" && (node->value("width",480)<64 || node->value("height",270)<64))
                    throw std::runtime_error("Размер камеры должен быть не меньше 64 пикселей");
            }
        });
        for (const auto& id : ids) {
            if (visible) {
                if (*visible) doc->editorHidden.erase(id);
                else doc->editorHidden.insert(id);
            }
            if (locked) {
                if (*locked) doc->editorLocked.insert(id);
                else doc->editorLocked.erase(id);
            }
        }
        [self refresh];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)validateObjectAudio:(const Json&)node scene:(const Json&)scene {
    cn::studio::validateObjectAudio(*_project,node,scene);
}

- (void)buildObjectComponents:(const Json&)node {
    if (node.value("collider",false)) {
        [self inspectorSection:@"Collider 2D"];
        [self field:label(@"Блокирует проход по основанию спрайта",11)];
    }
    if (const auto audio=cn::readAudioSource(node)) {
        [self inspectorSection:@"Audio Source"];
        _audioEnabled=[self check:@"Включён" value:audio->enabled];
        _audioSourceField=[self entry:@"Файл WAV" value:ns(audio->asset)];
        [self field:button(@"Выбрать WAV…",self,@selector(pickObjectAudio:))];
        _audioAutoplay=[self check:@"Автозапуск (Play On Awake)" value:audio->playOnAwake];
        _audioLoop=[self check:@"По кругу (Loop)" value:audio->loop];
        _audioVolume=[self entry:@"Громкость · 0–100 %" value:[NSString stringWithFormat:@"%g",double(audio->volume)*100.]];
        _audioRange=[self entry:@"Дальность · px, 0 — вся сцена" value:[NSString stringWithFormat:@"%g",double(audio->range)]];
        const auto& spec=node.at("audioSource");
        auto titles=[NSMutableArray arrayWithObject:@"Без условия"];
        _audioRefs.push_back(nullptr);
        auto selection=NSInteger(0);
        for (const auto& entry : variableOptions(_project->data,[self document]->data,true)) {
            if (spec.contains("enabledWhen") && spec.at("enabledWhen")==entry.ref) selection=_audioRefs.size();
            [titles addObject:variableTitle(entry.ref)];
            _audioRefs.push_back(entry.ref);
        }
        if (spec.contains("enabledWhen") && !selection) {
            selection=_audioRefs.size();
            [titles addObject:@"Отсутствующая переменная"];
            _audioRefs.push_back(spec.at("enabledWhen"));
        }
        _audioCondition=[self choices:@"Включён по переменной" options:titles index:selection];
        _audioWhenValue=[self check:@"Значение переменной — true" value:audio->enabledWhenValue];
        _audioWhenValue.hidden=selection==0;
        for (NSControl* control in @[_audioEnabled,_audioSourceField,_audioAutoplay,_audioLoop,_audioVolume,_audioRange,_audioCondition,_audioWhenValue]) {
            control.target=self;
            control.action=@selector(apply:);
        }
    }
    if (node.contains("lightSource")) {
        [self inspectorSection:@"Light Source"];
        auto properties=node.at("lightSource");
        properties["id"]=node.at("id");
        _objectLightEnabled=[self check:@"Включён" value:properties.value("enabled",true)];
        _objectLightEnabled.target=self;
        _objectLightEnabled.action=@selector(editLightProperty:);
        _objectLightX=[self lightEntry:@"Смещение света X" value:properties.value("offsetX",0.)];
        _objectLightY=[self lightEntry:@"Смещение света Y" value:properties.value("offsetY",0.)];
        auto row=stack(@[label(@"Смещение",11),label(@"X",11),_objectLightX,label(@"Y",11),_objectLightY],
                       NSUserInterfaceLayoutOrientationHorizontal);
        row.spacing=4;
        [_objectLightX.widthAnchor constraintEqualToAnchor:_objectLightY.widthAnchor].active=YES;
        [self field:row];
        [self buildLightInspector:properties];
    }
    if (!_project->locked()) [self field:button(@"Компоненты…",self,@selector(objectComponentMenu:))];
}

- (void)pickObjectAudio:(id)sender {
    const auto previous=_audioSourceField.stringValue;
    [self pickAssetForField:_audioSourceField];
    if (![_audioSourceField.stringValue isEqualToString:previous]) [self apply:sender];
}

- (void)objectComponentMenu:(NSButton*)sender {
    const auto doc=[self document];
    if (!doc) return;
    const auto* node=cn::findNode(doc->data.at("objects"),doc->selected);
    if (!node || node->at("type")!="Object") return;
    auto menu=[NSMenu new];
    for (NSArray* component in @[@[@"Sprite",@"sprite"],@[@"Collider 2D",@"collider"],@[@"Audio Source",@"audioSource"],
                                  @[@"Light Source",@"lightSource"],@[@"Interaction",@"on_interaction"]]) {
        const auto key=cpp(component[1]);
        const bool present=key=="collider"?node->value(key,false):node->contains(key);
        auto title=[NSString stringWithFormat:present?@"Удалить %@":@"Добавить %@",component[0]];
        auto item=[[NSMenuItem alloc] initWithTitle:title action:@selector(toggleObjectComponent:) keyEquivalent:@""];
        item.target=self;
        item.representedObject=component[1];
        item.tag=present;
        [menu addItem:item];
    }
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0,NSHeight(sender.bounds)+1) inView:sender];
}

- (void)toggleObjectComponent:(NSMenuItem*)item {
    const auto doc=[self document];
    if (!doc) return;
    const auto key=cpp(item.representedObject);
    Json value;
    if (!item.tag) {
        if (key=="sprite") value=Json::object();
        if (key=="collider") value=true;
        if (key=="audioSource") value={{"asset",""}};
        if (key=="lightSource") value={{"offsetX",8},{"offsetY",8},{"radius",56},{"intensity",0.65},{"color","#FFDDA6"}};
        if (key=="on_interaction") value=Json::array();
    }
    try { [self setObjectComponent:doc->selected key:key value:value]; }
    catch (const std::exception& error) { [self error:error]; }
}

- (void)setObjectComponent:(const std::string&)idName key:(const std::string&)key value:(const Json&)value {
    auto doc=[self document];
    if (!doc || _project->locked()) throw std::runtime_error("Откройте редактируемую 2D-карту");
    cn::studio::setObjectComponent(*_project,*doc,idName,key,value);
    [self refresh];
}

- (void)convertSelectedObject:(id)sender {
    (void)sender;
    const auto doc=[self document];
    if (!doc) return;
    try { [self convertObject:doc->selected]; }
    catch (const std::exception& error) { [self error:error]; }
}

- (void)convertObject:(const std::string&)idName {
    auto doc=[self document];
    if (!doc) return;
    cn::studio::convertFurniture(*_project,*doc,idName);
    [self refresh];
}

- (void)updateInspector {
    [self clearInspector];
    auto doc=[self document];
    if (!doc) { [self field:label(@"Откройте сцену",13,YES)]; return; }
    if (!doc->additionalSelected.empty()) { [self buildBatchInspector:*doc]; return; }
    const auto* node=doc->selected=="scene"?&doc->data:cn::findNode(doc->data.at("objects"),doc->selected);
    if (!node) return;
    const auto root=doc->selected=="scene";
    if (root) [self field:label(@"Сцена",15,YES)];
    if (!root) {
        const auto type=cn::sceneObjectType(*node);
        _enabled=[[CNInspectorToggle alloc] initWithFrame:NSZeroRect];
        [_enabled setButtonType:NSButtonTypeSwitch];
        _enabled.title=@"";
        _enabled.target=self;
        _enabled.action=@selector(applyIdentity:);
        _enabled.controlSize=NSControlSizeSmall;
        _enabled.accessibilityLabel=@"Активен в игре";
        _enabled.toolTip=_enabled.accessibilityLabel;
        _enabled.state=node->value("enabled",true)?NSControlStateValueOn:NSControlStateValueOff;
        _nameField=[self textEntry:@"Название объекта" value:ns(node->value("name",std::string{}))];
        _nameField.target=self;
        _nameField.action=@selector(applyIdentity:);
        _nameField.toolTip=ns(type);
        auto identity=stack(@[],NSUserInterfaceLayoutOrientationVertical);
        identity.spacing=4;
        [self field:identity];
        auto nameRow=stack(@[_enabled,_nameField],NSUserInterfaceLayoutOrientationHorizontal);
        nameRow.spacing=5;
        [identity addArrangedSubview:nameRow];
        [nameRow.widthAnchor constraintEqualToAnchor:identity.widthAnchor].active=YES;

        try {
            const auto metadata=cn::objectMetadata(_project->data);
            auto tags=[NSMutableArray<NSString*> array];
            for (const auto& tag : metadata.tags) [tags addObject:ns(tag)];
            const auto selectedTag=ns(cn::objectTag(*node));
            if (![tags containsObject:selectedTag]) [tags addObject:selectedTag];
            _tagField=compactPopup(tags,[tags indexOfObject:selectedTag]);
            _tagField.target=self;
            _tagField.action=@selector(applyIdentity:);
            _tagField.accessibilityLabel=@"Тег";

            _objectLayerField=compactPopup(@[],-1);
            const auto selectedLayer=cn::objectLayer(*node);
            for (int slot=0;slot<cn::layerCount;++slot) {
                if (metadata.layers[slot].empty() && slot!=selectedLayer) continue;
                const auto title=metadata.layers[slot].empty()?std::to_string(slot):metadata.layers[slot];
                [_objectLayerField addItemWithTitle:ns(title)];
                _objectLayerField.lastItem.tag=slot;
            }
            [_objectLayerField selectItemWithTag:selectedLayer];
            _objectLayerField.target=self;
            _objectLayerField.action=@selector(applyIdentity:);
            _objectLayerField.accessibilityLabel=@"Слой";
            auto tagGroup=stack(@[label(@"Тег",11),_tagField],NSUserInterfaceLayoutOrientationHorizontal);
            auto layerGroup=stack(@[label(@"Слой",11),_objectLayerField],NSUserInterfaceLayoutOrientationHorizontal);
            tagGroup.spacing=layerGroup.spacing=4;
            auto metadataRow=stack(@[tagGroup,layerGroup],NSUserInterfaceLayoutOrientationHorizontal);
            metadataRow.distribution=NSStackViewDistributionFillEqually;
            metadataRow.spacing=6;
            [identity addArrangedSubview:metadataRow];
            [metadataRow.widthAnchor constraintEqualToAnchor:identity.widthAnchor].active=YES;
        } catch (const std::exception& error) { [self report:ns(error.what())]; }

        const bool object=node->at("type")=="Object";
        const bool spriteArtwork=node->contains("sprite") || type=="Furniture";
        const auto& artwork=object && spriteArtwork?node->at("sprite"):*node;
        const auto hasPosition=object || node->contains("x") || type=="Camera" || type=="Player" || type=="Furniture" ||
            type=="Light" || type=="Light2D" || type=="ShadowCaster2D" || type=="Trigger" || type=="Door2D" || type=="Interaction2D";
        NSStackView* transform=nil;
        NSTextField* positionLabel=nil;
        if (hasPosition) {
            auto separator=[NSBox new];
            separator.boxType=NSBoxSeparator;
            transform=stack(@[separator,label(@"Transform",13,YES)]);
            transform.spacing=3;
            transform.accessibilityLabel=@"Transform";
            [self field:transform];
            [separator.widthAnchor constraintEqualToAnchor:transform.widthAnchor].active=YES;
            const auto x=node->value("x",type=="Camera"?node->value("width",480.)/2:0.);
            const auto y=node->value("y",type=="Camera"?node->value("height",270.)/2:0.);
            _xField=[self textEntry:@"Положение X" value:[NSString stringWithFormat:@"%.12g",x]];
            _yField=[self textEntry:@"Положение Y" value:[NSString stringWithFormat:@"%.12g",y]];
            for (NSTextField* axis in @[_xField,_yField]) {
                axis.target=self;
                axis.action=@selector(apply:);
            }
            positionLabel=label(@"Положение",11);
            positionLabel.toolTip=@"Координаты в пикселях";
            [positionLabel setContentCompressionResistancePriority:NSLayoutPriorityDefaultHigh
                                                      forOrientation:NSLayoutConstraintOrientationHorizontal];
            auto row=stack(@[positionLabel,label(@"X",11),_xField,label(@"Y",11),_yField],NSUserInterfaceLayoutOrientationHorizontal);
            row.spacing=4;
            [transform addArrangedSubview:row];
            auto axisWidth=[_xField.widthAnchor constraintGreaterThanOrEqualToConstant:34];
            axisWidth.priority=NSLayoutPriorityDefaultHigh+1;
            [NSLayoutConstraint activateConstraints:@[
                [row.widthAnchor constraintEqualToAnchor:transform.widthAnchor],
                [_xField.widthAnchor constraintEqualToAnchor:_yField.widthAnchor],
                axisWidth]];
            if (!_project->locked() && cn::findMap2D(doc->data.at("objects"))) {
                _snapToGrid=[NSButton checkboxWithTitle:@"Привязать к сетке" target:self action:@selector(apply:)];
                _snapToGrid.state=cn::studio::snapsToGrid(*node)?NSControlStateValueOn:NSControlStateValueOff;
                _snapToGrid.toolTip=@"Snap to Grid · шаг по размеру тайла";
                [transform addArrangedSubview:_snapToGrid];
            }
        }
        const auto isCatalogFurniture = spriteArtwork && fs::path(artwork.value("asset",std::string{})).extension()==".furniture";
        NSString* footprintLabel=nil;
        NSString* libraryName=nil;
        NSString* libraryType=nil;
        ObjectSprite objectSprite;
        if (isCatalogFurniture) {
            try {
                const auto furniture=cn::readJson(_project->asset(artwork.at("asset")));
                const auto& views=furniture.at("views");
                const auto key=artwork.value("orientation",furniture.value("defaultView", std::string("front")));
                const auto kind=cn::furnitureKind(furniture);
                libraryType=objectKindLabel(kind);
                libraryName=ns(furniture.value("name",fs::path(artwork.at("asset").get<std::string>()).stem().string()));
                const auto cells=cn::furnitureCells(furniture,key);
                const bool solid=node->value("enabled",true) && (object ? node->value("collider",false) : node->value("solid",kind==cn::FurnitureKind::FloorObject));
                footprintLabel=solid?[cellDimensions(cells) stringByAppendingString:@" · Блокирует проход"]:cellDimensions(cells);
                const auto& view=views.at(key);
                objectSprite={_project->asset(view.at("image")),view};
                if (kind==cn::FurnitureKind::FloorObject || views.size()>1) {
                    _furnitureViews={"front","right","left"};
                    auto options=[NSMutableArray arrayWithArray:@[@"Прямо",@"Направо",@"Налево"]];
                    for (const auto& [id, value] : views.items()) {
                        (void)value;
                        if (std::find(_furnitureViews.begin(),_furnitureViews.end(),id)!=_furnitureViews.end()) continue;
                        _furnitureViews.push_back(id);
                        [options addObject:ns(id)];
                    }
                    const auto selected=std::find(_furnitureViews.begin(),_furnitureViews.end(),key);
                    _furnitureView=compactPopup(options,selected-_furnitureViews.begin());
                    _furnitureView.target=self;
                    _furnitureView.action=@selector(apply:);
                    _furnitureView.accessibilityLabel=@"Направление";
                    _furnitureView.menu.autoenablesItems=NO;
                    for (std::size_t i=0;i<_furnitureViews.size();++i) {
                        auto option=[_furnitureView itemAtIndex:i];
                        option.enabled=views.contains(_furnitureViews[i]);
                        if (!option.enabled) option.toolTip=@"У ассета нет этого ракурса";
                    }
                }
            } catch (const std::exception& error) { [self report:ns(error.what())]; }
        }
        if (type=="Player") {
            footprintLabel=@"Площадь на карте · 1 × 1 клетка";
            const auto facing=node->value("orientation",std::string{"front"});
            _playerFacing=compactPopup(@[@"Прямо",@"Направо",@"Налево"],facing=="right"?1:facing=="left"?2:0);
            _playerFacing.target=self;
            _playerFacing.action=@selector(apply:);
            _playerFacing.accessibilityLabel=@"Направление при старте";
        }
        if (auto direction=_furnitureView ?: _playerFacing) {
            auto title=label(@"Направление",11);
            title.toolTip=direction.accessibilityLabel;
            [direction setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                                forOrientation:NSLayoutConstraintOrientationHorizontal];
            auto row=stack(@[title,direction],NSUserInterfaceLayoutOrientationHorizontal);
            row.spacing=4;
            [transform addArrangedSubview:row];
            [NSLayoutConstraint activateConstraints:@[
                [row.widthAnchor constraintEqualToAnchor:transform.widthAnchor],
                [title.widthAnchor constraintEqualToAnchor:positionLabel.widthAnchor]]];
        }
        if (spriteArtwork && !_project->locked()) {
            const auto path=artwork.value("asset",std::string{});
            if (!isCatalogFurniture && !path.empty()) {
                libraryName=ns(fs::path(path).stem().string());
                libraryType=objectKindLabel(cn::FurnitureKind::FloorObject);
                try {
                    objectSprite={_project->asset(path),artwork};
                    if (const auto* map=cn::findMap2D(doc->data.at("objects"))) {
                        const auto layout=cn::readJson(_project->asset(map->at("asset")));
                        const auto tileWidth=layout.value("tilewidth",layout.value("tileSize",16.f));
                        const auto tileHeight=layout.value("tileheight",tileWidth);
                        if (tileWidth>0 && tileHeight>0)
                            footprintLabel=cellDimensions({artwork.value("width",32.f)/tileWidth,artwork.value("height",16.f)/tileHeight});
                    }
                } catch (const std::exception& error) { [self report:ns(error.what())]; }
            }
            [self inspectorSection:object?@"Sprite":@"Object"];
            _objectDropView=[[CNObjectDropView alloc] initWithFrame:NSZeroRect];
            _objectDropView.accessibilityLabel=@"Назначенный объект";
            _objectDropView.toolTip=@"Перетащите файл .furniture из «Ассетов» или Finder";
            auto preview=objectPreview();
            setObjectPreview(preview,objectSprite);
            preview.accessibilityLabel=@"Иконка объекта";
            [preview.widthAnchor constraintEqualToConstant:48].active=YES;
            [preview.heightAnchor constraintEqualToConstant:48].active=YES;
            auto assetTitle=label(libraryName ?: @"Ассет не выбран",12,YES);
            assetTitle.toolTip=ns(path);
            [assetTitle setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                                   forOrientation:NSLayoutConstraintOrientationHorizontal];
            auto dimensions=label(footprintLabel ?: @"",11);
            dimensions.toolTip=footprintLabel;
            auto details=stack(@[assetTitle,label(libraryType ?: @"",11),dimensions]);
            details.spacing=2;
            auto summary=stack(@[preview,details],NSUserInterfaceLayoutOrientationHorizontal);
            summary.spacing=6;
            auto selection=button(libraryName ? @"Сменить…" : @"Выбрать…",self,@selector(openObjectLibrary:));
            selection.accessibilityLabel=@"Выбрать объект из библиотеки";
            auto form=stack(@[summary,selection]);
            form.spacing=4;
            for (NSView* row in form.arrangedSubviews) [row.widthAnchor constraintEqualToAnchor:form.widthAnchor].active=YES;
            pin(_objectDropView,form,5);
            [self field:_objectDropView];
            const auto scene=_active;
            const auto ids=doc->selection();
            __weak CNStudio* weakSelf=self;
            _objectDropView.onDrop=^BOOL(NSURL* url) {
                CNStudio* studio=weakSelf;
                return studio && [studio dropFurniture:url scene:scene objects:ids];
            };
        }
        const bool light=type=="Light2D" || type=="Light";
        if (light) {
            [self inspectorSection:@"Источник света"];
            try { [self buildLightInspector:*node]; }
            catch (const std::exception& error) { [self report:ns(error.what())]; }
        } else if (hasPosition && !object) [self inspectorSection:@"Свойства объекта"];
        if (footprintLabel && !spriteArtwork) [self field:label(footprintLabel,11)];
        if (node->contains("x")) {
            _editorVisible=[NSButton checkboxWithTitle:@"Виден на холсте" target:self action:@selector(editorFlags:)];
            _editorVisible.state=doc->editorHidden.contains(doc->selected)?NSControlStateValueOff:NSControlStateValueOn;
            [self field:_editorVisible];
            _editorLocked=[NSButton checkboxWithTitle:@"Блокировать выбор на холсте" target:self action:@selector(editorFlags:)];
            _editorLocked.state=doc->editorLocked.contains(doc->selected)?NSControlStateValueOn:NSControlStateValueOff;
            [self field:_editorLocked];
        }
        if (!isCatalogFurniture && (node->contains("asset") || type=="Map2D" || type=="Interface" || type=="VisualNovel" || spriteArtwork || type=="Player" || type=="Door2D" || type=="Interaction2D"))
            _assetField=[self entry:@"Путь к ассету" value:ns(artwork.value("asset",std::string{}))];
        if (_assetField && (type=="Map2D" || spriteArtwork || type=="Player" || type=="Door2D" || type=="Interaction2D"))
            [self field:button(@"Выбрать ассет…",self,@selector(pickObjectAsset:))];
        if (type=="Interface" && !node->value("asset",std::string{}).empty())
            [self field:button(@"События кнопок…",self,@selector(buttonEvents:))];
        if (type=="VisualNovel") _layoutField=[self entry:@"Вёрстка" value:ns(node->value("layout",std::string{}))];
        if (type=="Camera" || (spriteArtwork && !isCatalogFurniture) || type=="Trigger" || type=="ShadowCaster2D" || type=="Interaction2D") {
            const auto& dimensions=type=="Camera"?*node:artwork;
            _widthField=[self entry:@"Ширина" value:ns(std::to_string(dimensions.value("width",type=="Camera"?480:16)))];
            _heightField=[self entry:@"Высота" value:ns(std::to_string(dimensions.value("height",type=="Camera"?270:16)))];
        }
        if (type == "Map2D") {
            if (!_project->locked()) [self field:button(@"Добавить объект из библиотеки…",self,@selector(openObjectLibrary:))];
            _mapLighting = [self check:@"Освещение 2D" value:node->value("lighting",true)];
            _ambient = [self entry:@"Фоновый свет · #RRGGBB" value:ns(node->value("ambient",std::string("#504858")))];
        }
        if (type == "Camera") _followPlayer = [self check:@"Следовать за игроком" value:node->value("follow", true)];
        if (type=="Camera" && !_project->locked())
            [self field:button(@"Маска слоёв камеры…",self,@selector(editCameraLayers:))];
        if (type == "Door2D") {
            if (node->contains("widthCells")) {
                _doorSize=[self choices:@"Размер · тайлы" options:@[@"2 × 2",@"3 × 2",@"4 × 2"]
                                  index:std::clamp(node->value("widthCells",2)-2,0,2)];
                _doorAxis=[self choices:@"Стена" options:@[@"Горизонтальная",@"Вертикальная"]
                                  index:node->value("axis",std::string{"horizontal"})=="vertical"?1:0];
            }
            _doorStartsOpen=[self check:@"Изначально открыта в ручном режиме" value:node->value("open",false)];
            _doorOpenAsset=[self entry:@"Спрайт открытой двери" value:ns(node->value("openAsset",std::string{}))];
            [self field:button(@"Выбрать открытый спрайт…",self,@selector(pickDoorOpenAsset:))];
            auto titles=[NSMutableArray arrayWithObject:@"Ручное открытие по E"];
            _doorRefs.push_back(nullptr);
            auto selected=NSInteger(0);
            for (const auto& entry : variableOptions(_project->data,doc->data,true)) {
                if (node->contains("openWhen") && node->at("openWhen")==entry.ref) selected=NSInteger(_doorRefs.size());
                [titles addObject:variableTitle(entry.ref)];
                _doorRefs.push_back(entry.ref);
            }
            if (node->contains("openWhen") && selected==0) {
                selected=NSInteger(_doorRefs.size());
                [titles addObject:@"Отсутствующая переменная"];
                _doorRefs.push_back(node->at("openWhen"));
            }
            _doorBinding=[self choices:@"Открыта, когда переменная включена" options:titles index:selected];
        }
        if (!_project->locked() && type=="Furniture")
            [self field:button(@"Преобразовать в Object",self,@selector(convertSelectedObject:))];
        if (object) [self buildObjectComponents:*node];
        if (!_project->locked() && (type=="Door2D" || type=="Furniture" || type=="Trigger" || type=="Interaction2D" ||
                                    (object && node->contains("on_interaction")))) {
            if (object) [self inspectorSection:@"Interaction"];
            [self field:label(@"При взаимодействии · E / клик",11,YES)];
            for (const auto& action : node->value("on_interaction",Json::array()))
                [self field:label(actionTitle(action),11)];
            [self field:button(@"Настроить действия…",self,@selector(editInteraction:))];
        }
        if (type == "Trigger") _triggerAction = [self entry:@"Действие по E" value:ns(node->value("action",std::string{}))];

    } else {
        _nameField=[self entry:@"Название" value:ns(node->value("name",std::string{}))];
        [self field:label(ns(doc->path.filename().string()),11)];
        if (!_project->locked()) [self field:button(@"Переменные сцены…",self,@selector(editSceneVariables:))];
    }
    [self field:button(@"Применить",self,@selector(apply:))];
}
- (void)pickObjectAsset:(id)sender {
    (void)sender;
    [self pickAssetForField:_assetField];
}
- (void)pickDoorOpenAsset:(id)sender {
    (void)sender;
    [self pickAssetForField:_doorOpenAsset];
}
- (void)pickAssetForField:(NSTextField*)field {
    if (!_project || !field) return;
    auto panel = [NSOpenPanel openPanel];
    panel.allowsMultipleSelection = NO;
    panel.directoryURL = [NSURL fileURLWithPath:ns((_project->root() / "Assets").string()) isDirectory:YES];
    if ([panel runModal] != NSModalResponseOK) return;
    const auto selected = fs::path(cpp(panel.URL.path));
    if (!cn::containsPath(_project->root(), selected)) {
        [self report:@"Выберите файл внутри проекта"];
        return;
    }
    field.stringValue = ns(fs::relative(selected, _project->root()).generic_string());
}

- (void)editorFlags:(id)sender {
    (void)sender;
    auto doc=[self document];
    if (!doc) return;
    if (_editorVisible.state==NSControlStateValueOn) doc->editorHidden.erase(doc->selected);
    else doc->editorHidden.insert(doc->selected);
    if (_editorLocked.state==NSControlStateValueOn) doc->editorLocked.insert(doc->selected);
    else doc->editorLocked.erase(doc->selected);
    [self updateCanvas];
    [self writeState:YES];
}
- (void)applyIdentityTo:(Json&)node {
    const auto name=cpp([_nameField.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
    if (!name.empty()) node["name"]=name;
    if (_enabled) {
        const bool enabled=_enabled.state==NSControlStateValueOn;
        if (node.value("enabled",true)!=enabled) node["enabled"]=enabled;
    }
    if (_tagField) {
        const auto tag=cpp(_tagField.titleOfSelectedItem);
        if (cn::objectTag(node)!=tag) node["tag"]=tag;
    }
    if (_objectLayerField && cn::objectLayer(node)!=_objectLayerField.selectedTag)
        node["layer"]=_objectLayerField.selectedTag;
}

- (void)applyIdentity:(id)sender {
    (void)sender;
    auto doc=[self document];
    if (!doc || doc->selected=="scene") return;
    try {
        doc->change([&](Json& data) {
            if (auto* object=cn::findNode(data.at("objects"),doc->selected)) [self applyIdentityTo:*object];
        });
        [self refresh];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)apply:(id)sender {
    (void)sender;
    auto doc=[self document];
    if (!doc) return;
    try {
        const auto idName=doc->selected;
        doc->change([&](Json& data) {
            auto* node=idName=="scene"?&data:cn::findNode(data.at("objects"),idName);
            if (!node) return;
            const bool object=node->value("type",std::string{})=="Object";
            auto& artwork=object && node->contains("sprite")?node->at("sprite"):*node;
            const auto previousAsset=artwork.value("asset",std::string{});
            [self applyIdentityTo:*node];
            if (_playerFacing) {
                const auto facing=cpp(@[@"front",@"right",@"left"][_playerFacing.indexOfSelectedItem]);
                if (node->value("orientation",std::string{"front"})!=facing) (*node)["orientation"]=facing;
            }
            for (const auto& [field,key] : std::initializer_list<std::pair<NSTextField*,const char*>>{
                {_assetField,"asset"},{_layoutField,"layout"}}) {
                if (!field) continue;
                const auto filename=cpp(field.stringValue);
                if (!filename.empty()) _project->asset(filename);
                auto& fields=field==_assetField?artwork:*node;
                fields[key]=filename;
            }
            if (_xField) {
                const auto camera=cn::sceneObjectType(*node)=="Camera";
                const auto x=node->value("x",camera?node->value("width",480.)/2:0.);
                const auto y=node->value("y",camera?node->value("height",270.)/2:0.);
                const auto edited=[](NSTextField* field,double previous)->std::optional<double> {
                    const auto value=cpp([field.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
                    if (value==cpp([NSString stringWithFormat:@"%.12g",previous])) return std::nullopt;
                    std::size_t end=0;
                    const auto coordinate=std::stod(value,&end);
                    if (end!=value.size() || !std::isfinite(coordinate)) throw std::runtime_error("Укажите числовые координаты X и Y");
                    return coordinate;
                };
                auto nextX=edited(_xField,x),nextY=edited(_yField,y);
                const bool snap=_snapToGrid && _snapToGrid.state==NSControlStateValueOn;
                const bool changeSnap=_snapToGrid && snap!=cn::studio::snapsToGrid(*node);
                if (changeSnap) (*node)["snapToGrid"]=snap;
                if (snap && (changeSnap || nextX || nextY)) {
                    if (const auto* map=cn::findMap2D(data.at("objects"))) {
                        const auto grid=cn::loadMap2D(*_project,*map);
                        const auto position=cn::studio::snapToGrid(grid,*node,nextX.value_or(x),nextY.value_or(y));
                        if (changeSnap || nextX) nextX=position.x;
                        if (changeSnap || nextY) nextY=position.y;
                    }
                }
                cn::studio::setObjectPosition(*node,nextX,nextY);
            }
            if (_widthField) {
                if (_widthField.integerValue<1 || _heightField.integerValue<1) throw std::runtime_error("Размер должен быть положительным");
                auto& dimensions=cn::sceneObjectType(*node)=="Camera"?*node:artwork;
                dimensions["width"]=_widthField.integerValue;
                dimensions["height"]=_heightField.integerValue;
            }
            if (_mapLighting) {
                (*node)["lighting"] = _mapLighting.state == NSControlStateValueOn;
                (*node)["ambient"] = cpp(_ambient.stringValue);
                if (!node->value("asset", std::string{}).empty()) cn::loadMap2D(*_project, *node);
            }
            if (_followPlayer) (*node)["follow"] = _followPlayer.state == NSControlStateValueOn;
            if (node->value("type",std::string{})=="Furniture" || (object && node->contains("sprite"))) {
                const auto filename=artwork.value("asset",std::string{});
                if (filename != previousAsset) {
                    if (object && !filename.empty()) {
                        const auto ext=fs::path(filename).extension();
                        if ((ext!=".png" && ext!=".PNG" && ext!=".furniture") || !fs::is_regular_file(_project->asset(filename)))
                            throw std::runtime_error("Выберите PNG или .furniture внутри проекта");
                    }
                    for (const char* key : {"orientation","spriteOffset","spriteRegion","overlayAsset","flipX"}) artwork.erase(key);
                    if (fs::path(filename).extension()==".furniture") {
                        const auto asset=cn::readJson(_project->asset(filename));
                        const auto key=asset.value("defaultView",std::string("front"));
                        if (!asset.at("views").contains(key)) throw std::runtime_error("У мебели отсутствует основной вид");
                        artwork["orientation"]=key;
                    }
                } else if (_furnitureView) {
                    const auto& orientation=_furnitureViews.at(_furnitureView.indexOfSelectedItem);
                    if (artwork.value("orientation",orientation)!=orientation ||
                        (!artwork.contains("orientation") && sender==_furnitureView)) artwork["orientation"]=orientation;
                }
            }
            if (_triggerAction) (*node)["action"] = cpp(_triggerAction.stringValue);
            if (_doorBinding) {
                const auto& ref=_doorRefs.at(_doorBinding.indexOfSelectedItem);
                if (ref.is_null()) node->erase("openWhen");
                else {
                    if (!cn::variable(cn::readVariableRef(ref),cn::variableDefaults(_project->data),cn::variableDefaults(data)).is_boolean())
                        throw std::runtime_error("Двери требуется логическая переменная");
                    (*node)["openWhen"]=ref;
                }
                (*node)["open"]=_doorStartsOpen.state==NSControlStateValueOn;
                const auto sprite=cpp(_doorOpenAsset.stringValue);
                if (!sprite.empty() && !fs::is_regular_file(_project->asset(sprite))) throw std::runtime_error("Спрайт двери не найден");
                (*node)["openAsset"]=sprite;
                if (_doorSize) {
                    (*node)["widthCells"]=_doorSize.indexOfSelectedItem+2;
                    (*node)["axis"]=_doorAxis.indexOfSelectedItem==0?"horizontal":"vertical";
                }
                if (const auto* map=cn::findMap2D(data.at("objects"))) cn::loadMap2D(*_project,*map);
            }
            if (_audioSourceField) {
                const auto number=[](NSTextField* field) {
                    auto text=cpp([field.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
                    std::replace(text.begin(),text.end(),',','.');
                    std::size_t end=0;
                    const auto value=std::stod(text,&end);
                    if (end!=text.size() || !std::isfinite(value))
                        throw std::runtime_error(cpp(field.accessibilityLabel)+": укажите число");
                    return value;
                };
                auto& audio=node->at("audioSource");
                audio.update({{"asset",cpp(_audioSourceField.stringValue)},
                              {"enabled",_audioEnabled.state==NSControlStateValueOn},
                              {"playOnAwake",_audioAutoplay.state==NSControlStateValueOn},
                              {"loop",_audioLoop.state==NSControlStateValueOn},
                              {"volume",number(_audioVolume)/100.},{"range",number(_audioRange)}});
                const auto& ref=_audioRefs.at(_audioCondition.indexOfSelectedItem);
                if (ref.is_null()) { audio.erase("enabledWhen"); audio.erase("enabledWhenValue"); }
                else {
                    audio["enabledWhen"]=ref;
                    audio["enabledWhenValue"]=_audioWhenValue.state==NSControlStateValueOn;
                }
                [self validateObjectAudio:*node scene:data];
            }
            if (_lightShape) {
                const auto patch=[self lightInspectorPatch:nil];
                if (object) {
                    node->at("lightSource").update(patch);
                    cn::readObjectLight(*node);
                } else {
                    node->update(patch);
                    cn::readMapLight(*node);
                }
            }
        });
        [self refresh];
    } catch(const std::exception& error) { [self error:error]; }
}

- (void)storeVariable:(const std::string&)name value:(const Json&)value game:(BOOL)game {
    if (game) {
        auto updated=cn::readJson(_project->manifest);
        if (updated!=_project->data) throw std::runtime_error("Настройки изменились на диске. Откройте проект заново.");
        updated["variables"][name]=value;
        cn::variableDefaults(updated);
        cn::writeJson(_project->manifest,updated);
        _project->data=std::move(updated);
        [self rememberProject];
    } else {
        auto doc=[self document];
        if (!doc) throw std::runtime_error("Откройте сцену");
        doc->change([&](Json& data) {
            data["variables"][name]=value;
            cn::variableDefaults(data);
        });
    }
    if ([self document]) [self refresh];
}

- (void)editVariables:(BOOL)game {
    if (!_project || _project->locked()) return;
    auto doc=[self document];
    if (!game && !doc) return;
    try {
        const auto values=cn::variableDefaults(game?_project->data:doc->data);
        std::vector<std::string> names;
        auto options=[NSMutableArray arrayWithObject:@"Добавить переменную…"];
        for (const auto& [key, value] : values.items()) {
            names.push_back(key);
            [options addObject:[NSString stringWithFormat:@"%@ = %@",ns(key),ns(value.dump())]];
        }
        const auto selected=chooseIndex(game?@"Переменные игры":@"Переменные сцены",options);
        if (!selected) return;
        const auto creating=*selected==0;
        Json current;
        if (creating) {
            const auto type=chooseIndex(@"Тип переменной",@[@"Флаг · да / нет",@"Целое число",@"Строка"]);
            if (!type) return;
            current=*type==0?Json(false):*type==1?Json(0):Json("");
        } else current=values.at(names.at(*selected-1));
        auto alert=[NSAlert new];
        alert.messageText=creating?@"Новая переменная":@"Начальное значение";
        auto name=[NSTextField textFieldWithString:creating?@"":ns(names.at(*selected-1))];
        name.placeholderString=@"medical_door_open";
        name.editable=creating;
        auto initial=[NSTextField textFieldWithString:ns(current.is_string()?current.get<std::string>():current.dump())];
        auto boolean=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
        [boolean addItemsWithTitles:@[@"Нет · false",@"Да · true"]];
        if (current.is_boolean()) [boolean selectItemAtIndex:current.get<bool>()?1:0];
        NSView* valueField=current.is_boolean()?static_cast<NSView*>(boolean):static_cast<NSView*>(initial);
        auto form=stack(@[label(@"Имя"),name,label(@"Начальное значение"),valueField]);
        [form.widthAnchor constraintEqualToConstant:380].active=YES;
        [name.widthAnchor constraintEqualToAnchor:form.widthAnchor].active=YES;
        [valueField.widthAnchor constraintEqualToAnchor:form.widthAnchor].active=YES;
        alert.accessoryView=form;
        [alert addButtonWithTitle:@"Сохранить"];
        [alert addButtonWithTitle:@"Отмена"];
        if ([alert runModal]!=NSAlertFirstButtonReturn) return;
        const auto key=cpp(name.stringValue);
        if (creating && values.contains(key)) throw std::runtime_error("Переменная с таким именем уже есть");
        Json value=current.is_boolean()?Json(boolean.indexOfSelectedItem==1):
                   current.is_string()?Json(cpp(initial.stringValue)):Json::parse(cpp(initial.stringValue));
        if (current.is_number_integer() && !value.is_number_integer()) throw std::runtime_error("Укажите целое число");
        [self storeVariable:key value:value game:game];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)editGameVariables:(id)sender { (void)sender; [self editVariables:YES]; }
- (void)editSceneVariables:(id)sender { (void)sender; [self editVariables:NO]; }

- (std::optional<Json>)chooseInteraction:(const Json&)scene current:(const Json&)current {
    std::vector<std::string> kinds{"set_variable","toggle_variable","start_novel","load_scene","toggle_light"};
    auto titles=[NSMutableArray arrayWithArray:@[@"Установить переменную",@"Переключить флаг",@"Запустить новеллу",@"Загрузить сцену",@"Переключить свет"]];
    kinds.insert(kinds.end(),{"play_audio","stop_audio","enable_audio","disable_audio"});
    [titles addObjectsFromArray:@[@"Воспроизвести Audio Source",@"Остановить Audio Source",
                                 @"Включить Audio Source",@"Выключить Audio Source"]];
    auto old=current.value("type",std::string{});
    if (old=="set_audio_enabled") old=current.at("value").get<bool>()?"enable_audio":"disable_audio";
    const auto match=std::find(kinds.begin(),kinds.end(),old);
    const auto type=chooseIndex(@"Действие при взаимодействии",titles,
                                match==kinds.end()?0:std::distance(kinds.begin(),match));
    if (!type) return std::nullopt;
    const auto kind=kinds.at(*type);
    Json result{{"type",kind}};
    if (kind=="enable_audio" || kind=="disable_audio") {
        result["type"]="set_audio_enabled";
        result["value"]=kind=="enable_audio";
    }
    auto labels=[NSMutableArray<NSString*> array];
    if (*type<=1) {
        const auto vars=variableOptions(_project->data,scene,*type==1);
        if (vars.empty()) throw std::runtime_error("Сначала создайте переменную игры или сцены");
        auto initial=NSInteger(0);
        for (const auto& option : vars) {
            if (current.contains("variable") && current.at("variable")==option.ref) initial=NSInteger(labels.count);
            [labels addObject:variableTitle(option.ref)];
        }
        const auto picked=chooseIndex(@"Переменная",labels,initial);
        if (!picked) return std::nullopt;
        const auto& option=vars.at(*picked);
        result["variable"]=option.ref;
        if (*type==1) return result;
        const auto value=old=="set_variable" && current.at("variable")==option.ref ? current.at("value") : option.initial;
        if (option.initial.is_boolean()) {
            const auto toggle=chooseIndex(@"Новое значение",@[@"Нет · false",@"Да · true"],value.get<bool>()?1:0);
            if (!toggle) return std::nullopt;
            result["value"]=*toggle==1;
        } else {
            auto alert=[NSAlert new];
            alert.messageText=@"Новое значение";
            auto text=[[NSTextField alloc] initWithFrame:NSMakeRect(0,0,350,27)];
            text.stringValue=ns(value.is_string()?value.get<std::string>():value.dump());
            alert.accessoryView=text;
            [alert addButtonWithTitle:@"Сохранить"];
            [alert addButtonWithTitle:@"Отмена"];
            if ([alert runModal]!=NSAlertFirstButtonReturn) return std::nullopt;
            result["value"]=option.initial.is_string()?Json(cpp(text.stringValue)):Json::parse(cpp(text.stringValue));
        }
        return result;
    }
    std::vector<std::string> targets;
    const auto add=[&](const std::string& id,const std::string& title) {
        targets.push_back(id);
        [labels addObject:ns(title)];
    };
    if (*type==2) {
        const auto collect=[&](const auto& visit,const Json& nodes) -> void {
            for (const auto& node : nodes) {
                if (!node.value("enabled",true)) continue;
                if (node.at("type")=="VisualNovel" && !node.value("asset",std::string{}).empty())
                    add(node.at("id"),node.value("name",node.at("id").get<std::string>()));
                if (node.contains("children")) visit(visit,node.at("children"));
            }
        };
        collect(collect,scene.at("objects"));
    } else if (*type==3) {
        for (const auto& [id, file] : _project->data.at("scenes").items()) add(id,fs::path(file.get<std::string>()).stem().string());
    } else if (kind=="toggle_light") {
        if (const auto* map=cn::findMap2D(scene.at("objects")))
            for (const auto& light : cn::loadMap2D(*_project,*map).lights) add(light.id,light.id);
    } else {
        const auto collect=[&](const auto& visit,const Json& nodes) -> void {
            for (const auto& node : nodes) {
                if (!node.value("enabled",true)) continue;
                if (const auto audio=cn::readAudioSource(node); audio && (kind!="play_audio" || !audio->asset.empty())) {
                    const auto id=node.at("id").get<std::string>();
                    add(id,node.value("name",id)+" · "+id);
                }
                if (node.contains("children")) visit(visit,node.at("children"));
            }
        };
        collect(collect,scene.at("objects"));
    }
    if (targets.empty()) throw std::runtime_error("В проекте нет подходящих целей для этого действия");
    const auto found=std::find(targets.begin(),targets.end(),current.value("target",[self document]->selected));
    const auto picked=chooseIndex(@"Цель действия",labels,found==targets.end()?0:std::distance(targets.begin(),found));
    if (!picked) return std::nullopt;
    result["target"]=targets.at(*picked);
    return result;
}

- (void)storeInteraction:(const std::string&)idName actions:(const Json&)actions {
    [self storeInteractionSelection:std::vector<std::string>{idName} actions:actions];
}

- (void)storeInteractionSelection:(const std::vector<std::string>&)ids actions:(const Json&)actions {
    auto doc=[self document];
    if (!doc || _project->locked()) throw std::runtime_error("Выберите объект редактируемой карты");
    doc->change([&](Json& data) {
        const auto game=cn::variableDefaults(_project->data),scene=cn::variableDefaults(data);
        for (const auto& idName : ids) {
            auto* node=cn::findNode(data.at("objects"),idName);
            if (!node || !node->contains("x") || !node->contains("y")) throw std::runtime_error("Выберите объект на карте");
            (*node)["on_interaction"]=actions;
            cn::readInteraction(*_project,*node,game,scene);
        }
    });
    [self refresh];
}

- (void)editInteraction:(id)sender {
    (void)sender;
    auto doc=[self document];
    if (!doc || _project->locked()) return;
    try {
        const auto ids=doc->selection();
        std::vector<const Json*> nodes;
        for (const auto& id : ids)
            if (const auto* node=cn::findNode(doc->data.at("objects"),id)) nodes.push_back(node);
        if (nodes.size()!=ids.size()) return;
        const auto shared=sharedSelectionValue(nodes,[](const Json& node){return node.value("on_interaction",Json::array());});
        auto actions=shared.value_or(Json::array());
        auto alert=[NSAlert new];
        alert.messageText=@"При взаимодействии";
        if (!shared) alert.informativeText=@"Новый список заменит действия у всех выбранных объектов.";
        auto choices=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(0,0,410,27)];
        for (const auto& action : actions) [choices addItemWithTitle:actionTitle(action)];
        if (actions.empty()) { [choices addItemWithTitle:@"Действий пока нет"]; choices.enabled=NO; }
        alert.accessoryView=choices;
        [alert addButtonWithTitle:@"Добавить…"];
        [alert addButtonWithTitle:@"Изменить…"].enabled=!actions.empty();
        [alert addButtonWithTitle:@"Удалить"].enabled=!actions.empty();
        [alert addButtonWithTitle:@"Закрыть"];
        const auto response=[alert runModal];
        const auto index=choices.indexOfSelectedItem;
        if (response==NSAlertFirstButtonReturn || response==NSAlertSecondButtonReturn) {
            const auto create=response==NSAlertFirstButtonReturn;
            const auto picked=[self chooseInteraction:doc->data current:create?Json::object():actions.at(index)];
            if (!picked) return;
            if (create) actions.push_back(*picked);
            else actions.at(index)=*picked;
        } else if (response==NSAlertThirdButtonReturn) actions.erase(index);
        else return;
        [self storeInteractionSelection:ids actions:actions];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)buttonEvents:(id)sender {
    (void)sender;
    const auto doc=[self document];
    if (!doc) return;
    try {
        const auto& objects=doc->data.at("objects");
        const auto* node=displayedContent(objects,cn::findNode(objects,doc->selected),cn::findMap2D(objects)!=nullptr);
        if (!node || node->at("type")!="Interface") return;
        const auto file=_project->asset(node->at("asset"));
        const auto buttons=cn::interfaceButtons(file);
        if (buttons.empty()) { [self report:@"В разметке этого интерфейса нет кнопок с ID"]; return; }
        auto prompt=[NSAlert new];
        prompt.messageText=@"Событие кнопки";
        auto names=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
        for (const auto& item:buttons) [names addItemWithTitle:ns(item.text.empty()?item.id:item.text+" ["+item.id+"]")];
        const auto preferred=cpp([self sceneViewport:_active].content.selectedButton);
        const auto match=std::find_if(buttons.begin(),buttons.end(),[&](const auto& item){return item.id==preferred;});
        if (match!=buttons.end()) [names selectItemAtIndex:std::distance(buttons.begin(),match)];
        auto events=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
        [events addItemsWithTitles:@[@"on_click",@"on_hover",@"on_down",@"on_up"]];
        auto fields=stack(@[label(@"Кнопка"),names,label(@"Событие"),events]);
        [fields.widthAnchor constraintEqualToConstant:385].active=YES;
        prompt.accessoryView=fields;
        [prompt addButtonWithTitle:@"Далее"];
        [prompt addButtonWithTitle:@"Отмена"];
        if ([prompt runModal]!=NSAlertFirstButtonReturn) return;
        const auto idName=buttons[names.indexOfSelectedItem].id;
        const auto event=cpp(events.titleOfSelectedItem);
        const auto current=cn::interfaceAction(file,idName,event);
        auto action=[NSAlert new];
        action.messageText=ns(idName+" · "+event);
        action.informativeText=current.empty()?@"Выберите действие и сцену.":ns("Текущее действие · "+current);
        auto actions=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
        const std::vector<std::string> keys{"","new_game","load_scene","quit","command","start_novel","continue","toggle_light","custom"};
        [actions addItemsWithTitles:@[@"Без действия",@"Начать новую игру",@"Загрузить сцену",@"Выйти из игры",@"Команда C++",@"Запустить новеллу",@"Продолжить сохранённую игру",@"Переключить свет",@"Другое действие"]];
        const auto split=current.find(' ');
        const auto kind=current.substr(0,split);
        const auto active=std::find(keys.begin(),keys.end(),kind);
        if (active!=keys.end()) [actions selectItemAtIndex:std::distance(keys.begin(),active)];
        auto scenes=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
        for (const auto& [id,unused]:_project->data.at("scenes").items()) { (void)unused; [scenes addItemWithTitle:ns(id)]; }
        const auto parameter=split==std::string::npos?std::string{}:current.substr(split+1);
        [scenes selectItemWithTitle:ns(parameter)];
        auto argument=[NSTextField textFieldWithString:ns(active==keys.end()?current:parameter)];
        if (active==keys.end()) [actions selectItemAtIndex:keys.size()-1];
        auto form=stack(@[label(@"Действие"),actions,label(@"Целевая сцена для перехода"),scenes,
            label(@"Аргумент команды, ID новеллы или света"),argument]);
        [form.widthAnchor constraintEqualToConstant:385].active=YES;
        [argument.widthAnchor constraintGreaterThanOrEqualToConstant:180].active=YES;
        action.accessoryView=form;
        [action addButtonWithTitle:@"Сохранить"];
        [action addButtonWithTitle:@"Отмена"];
        if ([action runModal]!=NSAlertFirstButtonReturn) return;
        auto binding=keys[actions.indexOfSelectedItem];
        if (binding=="new_game" || binding=="load_scene") binding+=" "+cpp(scenes.titleOfSelectedItem);
        const auto input=cpp([argument.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
        if (binding=="command" || binding=="start_novel" || binding=="toggle_light") {
            if (input.empty()) throw std::runtime_error("Укажите аргумент действия");
            binding+=" "+input;
        }
        if (binding=="continue" && !input.empty()) binding+=" "+input;
        if (binding=="custom") binding=input;
        cn::setInterfaceAction(file,idName,event,binding);
        [self rememberProject];
        [self updateCanvas];
        [self report:@"Действие кнопки сохранено в ассете"];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)updateCanvas { if (!_active.empty()) [self updateCanvasFor:_active]; }

- (void)updateCanvasFor:(const std::string&)idName {
    const auto found=_documents.find(idName);
    if (found==_documents.end()) return;
    auto doc=found->second.get();
    auto viewport=[self sceneViewport:idName];
    const auto* node=doc && doc->additionalSelected.empty()?cn::findNode(doc->data.at("objects"),doc->selected):nullptr;
    const auto hasMap=doc && std::any_of(doc->data.at("objects").begin(),doc->data.at("objects").end(),
                    [](const auto& item){return item.at("type")=="Map2D" && item.value("enabled",true);});
    const auto* content=doc?displayedContent(doc->data.at("objects"),node,hasMap):nullptr;
    const auto displayMap=hasMap && !content;
    viewport.content.hidden=YES;
    viewport.map.hidden=!displayMap;
    viewport.map.visibleLayers=_visibleLayers;
    viewport.previewText.hidden=displayMap;
    if (displayMap) {
        try { [viewport.map showProject:*_project document:*doc]; }
        catch (const std::exception& error) {
            viewport.map.hidden=YES;
            viewport.previewText.hidden=NO;
            viewport.descriptionView.string=ns(error.what());
            [self report:viewport.descriptionView.string];
        }
        return;
    }
    if (!doc) { viewport.descriptionView.string=@"Откройте сцену двойным щелчком в «Ассетах»."; return; }
    if (content && content->contains("asset") && !_project->locked()) {
        try {
            [viewport.content showProject:*_project node:*content];
            viewport.content.hidden=NO;
            viewport.previewText.hidden=YES;
        } catch (const std::exception& error) {
            viewport.descriptionView.string=ns(error.what());
            [self report:viewport.descriptionView.string];
        }
        return;
    }
    std::string output;
    if (node && node->contains("asset")) {
        try {
            output=cn::readText(_project->asset(node->at("asset")));
            if (output.size()>30000) output.resize(30000);
        } catch(const std::exception& error) { output=error.what(); }
    } else {
        output=doc->data.dump(2);
    }
    viewport.descriptionView.string=ns(output);
}

- (void)addMenu:(id)sender {
    if (![self document]) return;
    if (![sender isKindOfClass:NSButton.class]) {
        auto form=[NSAlert new];
        form.messageText=@"Добавить объект сцены";
        auto types=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(0,0,260,26)];
        [types addItemsWithTitles:@[@"Tile-Map",@"Интерфейс",@"Визуальная новелла",@"Группа",
                                    @"Камера 2D",@"Object",@"Источник света 2D",@"Преграда света",@"Триггер",@"Дверь 2D",@"Интерактивный объект"]];
        form.accessoryView=types;
        [form addButtonWithTitle:@"Добавить"];
        [form addButtonWithTitle:@"Отмена"];
        if ([form runModal]==NSAlertFirstButtonReturn) {
            try { [self addObject:cpp(@[@"Map2D",@"Interface",@"VisualNovel",@"Group",@"Camera",@"Object",@"Light2D",@"ShadowCaster2D",@"Trigger",@"Door2D",@"Interaction2D"][types.indexOfSelectedItem]) name:types.titleOfSelectedItem]; }
            catch (const std::exception& error) { [self error:error]; }
        }
        return;
    }
    auto menu=[NSMenu new];
    for (NSArray* pair in @[@[@"Tile-Map",@"Map2D"],@[@"Интерфейс",@"Interface"],@[@"Визуальная новелла",@"VisualNovel"],@[@"Группа",@"Group"],@[@"Камера 2D",@"Camera"],@[@"Object",@"Object"],
                           @[@"Источник света 2D",@"Light2D"],@[@"Преграда света",@"ShadowCaster2D"],@[@"Триггер",@"Trigger"],@[@"Дверь 2D",@"Door2D"],@[@"Интерактивный объект",@"Interaction2D"]]) {
        auto item=[[NSMenuItem alloc] initWithTitle:pair[0] action:@selector(addFromMenu:) keyEquivalent:@""];
        item.target=self;
        item.representedObject=pair[1];
        [menu addItem:item];
    }
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0,NSHeight([sender bounds])+1) inView:sender];
}
- (void)addFromMenu:(NSMenuItem*)item {
    try { [self addObject:cpp(item.representedObject) name:item.title]; }
    catch (const std::exception& error) { [self error:error]; }
}
- (std::string)addObject:(const std::string&)type name:(NSString*)name {
    auto doc = [self document];
    const bool child = type=="Camera" || type=="Furniture" || type=="Object" || type=="Light2D" || type=="ShadowCaster2D" || type=="Trigger" || type=="Door2D" || type=="Interaction2D";
    if (!doc || (!child && type!="Map2D" && type!="Interface" && type!="VisualNovel" && type!="Group"))
        throw std::runtime_error("Choose a supported scene object type");
    const auto key = cpp(NSUUID.UUID.UUIDString.lowercaseString);
    doc->change([&](Json& data) {
        auto& root = data.at("objects");
        Json item{{"id",key},{"name",name.length?cpp(name):type},{"type",type},{"enabled",true},{"children",Json::array()}};
        if (!child) { root.push_back(std::move(item)); return; }
        const auto* map = cn::findMap2D(root);
        if (!map || _project->locked()) throw std::runtime_error("Сначала откройте редактируемую 2D-карту");
        auto* target = cn::findNode(root, map->at("id").get<std::string>());
        const auto world = cn::loadMap2D(*_project, *target);
        item["x"] = int(world.spawn.x);
        item["y"] = int(world.spawn.y);
        if (type!="Furniture") item["type"]="Object";
        if (type=="Camera") {
            item["camera"]=Json::object();
            item["width"]=480; item["height"]=270; item["follow"]=true;
        }
        if (type=="Light2D") {
            item["lightSource"]=Json::object();
            item["snapToGrid"]=false;
            item["x"]=world.spawn.x;
            item["y"]=world.spawn.y;
        }
        if (type=="ShadowCaster2D") item["shadowCaster"]=Json::object();
        if (type=="Trigger") item["trigger"]=Json::object();
        if (type=="Interaction2D") item["on_interaction"]=Json::array();
        if (type=="Door2D") {
            item["door"]=Json::object();
            if (world.columns<2 || world.rows<2) throw std::runtime_error("На карте требуется место для проёма 2 × 2");
            const auto x=std::clamp(int(world.spawn.x/world.tileWidth)+1,0,world.columns-2);
            const auto y=std::clamp(int(world.spawn.y/world.tileHeight),0,world.rows-2);
            item.update({{"x",x*world.tileWidth},{"y",y*world.tileHeight},{"widthCells",2},{"axis","horizontal"},{"open",false}});
        }
        if (type=="Interaction2D") item.update({{"width",16},{"height",16}});
        auto& children = (*target)["children"];
        if (type=="Camera" && std::any_of(children.begin(), children.end(), [](const auto& entry){return cn::sceneObjectType(entry)=="Camera";}))
            throw std::runtime_error("У карты уже есть камера. Выберите её в иерархии.");
        children.push_back(std::move(item));
    });
    doc->selectObject(key);
    [self refresh];
    return key;
}

- (void)addSelectedFurniture:(id)sender {
    (void)sender;
    if (_assets.selectedRow<0) return;
    try { [self placeFurniture:cpp(_assetEntries[_assets.selectedRow])]; }
    catch (const std::exception& error) { [self error:error]; }
}

- (void)openObjectLibrary:(id)sender {
    (void)sender;
    auto doc=[self document];
    if (!doc || _project->locked()) return;
    const auto* node=cn::findNode(doc->data.at("objects"),doc->selected);
    const auto type=node?node->value("type",std::string{}):std::string{};
    if (type!="Furniture" && type!="Object" && type!="Map2D") return;
    auto entries=objectLibrary(*_project);
    if (entries.empty()) { [self report:@"В папке Assets нет готовых объектов .furniture"]; return; }
    const auto scene=_active;
    const auto selected=type=="Map2D"?std::vector<std::string>{}:doc->selection();
    auto current=selected.empty()?std::string{}:node->value("asset",std::string{});
    for (const auto& id : selected) {
        const auto* item=cn::findNode(doc->data.at("objects"),id);
        if (!item || item->at("type")!="Furniture") return;
        if (item->value("asset",std::string{})!=current) current.clear();
    }
    auto picker=[[CNObjectLibrary alloc] initWithEntries:std::move(entries) current:current];
    auto alert=[NSAlert new];
    alert.messageText=@"Библиотека объектов";
    alert.accessoryView=picker.view;
    picker.confirm=[alert addButtonWithTitle:selected.empty()?@"Добавить":@"Выбрать"];
    [alert addButtonWithTitle:@"Отмена"];
    [alert beginSheetModalForWindow:_window completionHandler:^(NSModalResponse response) {
        if (response!=NSAlertFirstButtonReturn || self->_active!=scene || [self document]!=doc) return;
        const auto file=[picker chosenAsset];
        if (file.empty()) return;
        try {
            if (selected.empty()) [self placeFurniture:file];
            else if (doc->selection()==selected) [self replaceFurnitureSelection:selected asset:file];
        } catch (const std::exception& error) { [self error:error]; }
    }];
    [picker revealSelection];
}

- (BOOL)dropFurniture:(NSURL*)url scene:(const std::string&)scene objects:(const std::vector<std::string>&)ids {
    auto doc=[self document];
    if (!doc || _active!=scene || doc->selection()!=ids || _project->locked()) return NO;
    const auto* map=cn::findMap2D(doc->data.at("objects"));
    if (!map || !map->contains("children")) return NO;
    for (const auto& id : ids) {
        const auto* item=cn::findNode(map->at("children"),id);
        if (!item || item->at("type")!="Furniture") return NO;
    }
    ObjectImport imported;
    try {
        imported=importObjectAsset(*_project,fs::path(cpp(url.path)));
        [self replaceFurnitureSelection:ids asset:imported.asset];
    } catch (const std::exception& error) {
        if (!imported.newDirectory.empty()) {
            std::error_code cleanup;
            fs::remove_all(imported.newDirectory,cleanup);
        }
        [self error:error];
        return NO;
    }
    if (!imported.newDirectory.empty()) {
        [self loadAssets];
        [self report:[NSString stringWithFormat:@"Объект импортирован · %@",ns(imported.asset)]];
    }
    return YES;
}

- (void)replaceFurnitureSelection:(const std::vector<std::string>&)ids asset:(const std::string&)file {
    auto doc=[self document];
    const auto asset=cn::readJson(_project->asset(file));
    const auto orientation=cn::studio::furnitureOrientation(*_project,asset);
    const auto cells=cn::furnitureCells(asset,orientation);
    const auto kind=cn::furnitureKind(asset);
    bool moved=false;
    doc->change([&](Json& data) {
        auto& root=data.at("objects");
        const auto* map=cn::findMap2D(root);
        if (!map || !map->contains("children")) throw std::runtime_error("Откройте редактируемую 2D-карту");
        for (const auto& idName : ids) {
            auto* item=cn::findNode(root,idName);
            if (!item || (item->at("type")!="Furniture" && item->at("type")!="Object"))
                throw std::runtime_error("Выберите Object или мебель на карте");
            auto& artwork=item->at("type")=="Object"?(*item)["sprite"]:*item;
            if (!artwork.is_object()) artwork=Json::object();
            if (artwork.value("asset",std::string{})==file) continue;
            auto vacant=cn::loadMap2D(*_project,*map,idName);
            cn::studio::applyPlacementVariables(vacant,cn::variableDefaults(_project->data),cn::variableDefaults(data));
            const SDL_FPoint anchor{item->value("x",0.f),item->value("y",0.f)};
            const auto position=cn::studio::nearestFurniturePosition(vacant,kind,cells,anchor,
                item->at("type")=="Furniture" || !cn::studio::snapsToGrid(*item));
            if (!position) throw std::runtime_error("Рядом с объектом нет подходящего места для этого ассета");
            for (const char* key : {"spriteOffset","spriteRegion","overlayAsset","flipX","solid","depthOffset","overhead","castsShadows"})
                artwork.erase(key);
            artwork["asset"]=file;
            artwork["orientation"]=orientation;
            if (position->x!=anchor.x || position->y!=anchor.y) {
                moved=true;
                cn::studio::setObjectPosition(*item,position->x,position->y);
            }
        }
    });
    [self refresh];
    if (moved) [self report:@"Для нового ассета выбрана ближайшая подходящая позиция"];
}

- (void)placeFurniture:(const std::string&)file {
    auto doc=[self document];
    if (!doc || _project->locked()) throw std::runtime_error("Откройте редактируемую 2D-карту");
    cn::studio::placeFurnitureAsset(*_project,*doc,file,cpp(NSUUID.UUID.UUIDString.lowercaseString));
    [self refresh];
}

- (void)moveObject:(const std::string&)idName x:(double)x y:(double)y {
    auto doc=[self document];
    if (!doc) throw std::runtime_error("Откройте редактируемую 2D-карту");
    if (cn::studio::moveSceneObject(*_project,*doc,idName,x,y)) [self refresh];
}

- (void)toggleLighting:(id)sender {
    (void)sender;
    if (!_project || _project->locked() || _map.hidden) return;
    _map.previewLighting = !_map.previewLighting;
    [self writeState:YES];
}

- (void)updateTilePanel {
    const auto dock=_dock.areaOf("tiles");
    if (!dock || _dock.group(*dock).selected!="tiles") return;
    auto doc=[self document];
    const auto* node=doc?cn::findMap2D(doc->data.at("objects")):nullptr;
    const auto asset=node?node->value("asset",std::string{}):std::string{};
    const auto key=_active+"|"+asset;
    if (key==_paletteKey) return;
    _paletteKey=key;
    for (NSView* child in _tilePanel.subviews.copy) [child removeFromSuperview];
    _palette=nil;
    if (node && fs::path(asset).extension()==".tmj" && !_project->locked()) {
        try {
            _palette=[[CNTilePalette alloc] initWithProject:*_project map:cn::loadMap2D(*_project,*node)];
            __weak CNStudio* weakSelf=self;
            _palette.onBrush=^(NSString* layer,std::uint32_t gid){ [weakSelf useTileBrush:layer gid:gid]; };
            pin(_tilePanel,_palette.view);
            return;
        } catch (const std::exception& error) { [self report:ns(error.what())]; }
    }
    auto hint=label(@"Выберите сцену с картой Tiled.");
    hint.alignment=NSTextAlignmentCenter;
    pin(_tilePanel,hint,8);
}

- (void)useTileBrush:(NSString*)layer gid:(std::uint32_t)gid {
    if (layer && _map.hidden) {
        if (auto* doc=[self document]) {
            if (const auto* node=cn::findMap2D(doc->data.at("objects")))
                [self select:node->at("id").get<std::string>()];
        }
    }
    _map.paintMode=NO;
    [_map startTileBrush:layer gid:gid];
    [self report:layer?@"Кисть тайлов · щелчок рисует, Shift берёт образец, Option стирает":@"Выбор объектов"];
}

- (void)tileBrush:(id)sender {
    (void)sender;
    [self openPanel:"tiles"];
}

- (void)paintTile:(NSString*)layer x:(NSInteger)x y:(NSInteger)y gid:(std::uint32_t)gid {
    auto doc=[self document];
    if (!doc || _project->locked()) return;
    try {
        cn::studio::paintTile(*_project,*doc,cpp(layer),x,y,gid);
        [self refresh];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)paintMode:(id)sender {
    (void)sender;
    if (!_project || _project->locked() || _map.hidden) return;
    if ([_map paintableLayers].count) { [self tileBrush:sender]; return; }
    _map.tileBrushLayer=nil;
    _map.paintMode=!_map.paintMode;
    [self report:_map.paintMode?@"Стены: щелчок ставит тайл, Option + щелчок стирает":@"Выбор объектов"];
}
- (void)paintX:(NSInteger)x y:(NSInteger)y erase:(BOOL)erase {
    auto doc=[self document];
    if (!doc || _project->locked()) return;
    try {
        doc->change([&](Json& data) {
            for (auto& node : data.at("objects")) {
                if (node.at("type")!="Map2D" || !node.value("enabled",true)) continue;
                const auto map=cn::readJson(_project->asset(node.at("asset")));
                const auto columns=map.at("width").get<int>(),rows=map.at("height").get<int>();
                if (x<0 || y<0 || x>=columns || y>=rows) return;
                const auto index=std::to_string(y*columns+x);
                node["wallCells"][index]=!erase;
                break;
            }
        });
        [self refresh];
    } catch (const std::exception& error) { [self error:error]; }
}
- (void)frame:(id)sender { (void)sender; [_map frameSelection]; }
- (void)undo:(id)sender { (void)sender; if (auto doc=[self document]; doc && doc->undo()) {
    if (doc->additionalSelected.empty()) doc->selectObject("scene");
    [self refresh];
} }
- (void)redo:(id)sender { (void)sender; if (auto doc=[self document]; doc && doc->redo()) [self refresh]; }
- (void)save:(id)sender {
    (void)sender;
    if (auto doc=[self document]) {
        try { [self saveDocument:*doc]; [self refresh]; [self report:@"Сцена сохранена"]; }
        catch(const std::exception& error) { [self error:error]; }
    }
}
- (void)saveDocument:(cn::Document&)document {
    const auto edited=document.dirty();
    document.save();
    if (edited) [self rememberProject];
    [self removeDraft:document];
}
- (void)removeDraft:(const cn::Document&)doc {
    if (!_project) return;
    std::error_code error;
    fs::remove(_project->root()/".cnovels"/"Recovery"/doc.path.filename(),error);
    _drafts.erase(doc.path.string());
}
- (void)showHierarchy:(id)sender { (void)sender; [self openPanel:"hierarchy"]; }
- (void)showInspector:(id)sender { (void)sender; [self openPanel:"inspector"]; }
- (void)showAssets:(id)sender { (void)sender; [self openPanel:"assets"]; }
- (void)showConsole:(id)sender { (void)sender; [self openPanel:"console"]; }

- (void)editObjectMetadata:(id)sender {
    (void)sender;
    if (!_project) return;
    try {
        const auto metadata=cn::objectMetadata(_project->data);
        const auto section=chooseIndex(@"Теги и слои проекта",@[@"Теги",@"Слои"]);
        if (!section) return;
        const bool tag=*section==0;
        std::optional<NSInteger> slot;
        if (!tag) {
            auto options=[NSMutableArray<NSString*> array];
            for (int i=cn::firstUserLayer;i<cn::layerCount;++i) {
                const auto& name=metadata.layers[i];
                [options addObject:[NSString stringWithFormat:@"%d · %@",i,name.empty()?@"Свободный слот":ns(name)]];
            }
            slot=chooseIndex(@"Пользовательские слои",options);
            if (!slot) return;
            *slot+=cn::firstUserLayer;
        }
        auto alert=[NSAlert new];
        alert.messageText=tag?@"Добавить тег":[NSString stringWithFormat:@"Слой %ld",(long)*slot];
        if (tag) {
            auto names=[NSMutableArray<NSString*> array];
            for (const auto& name : metadata.tags) [names addObject:ns(name)];
            alert.informativeText=[@"Доступные теги\n" stringByAppendingString:[names componentsJoinedByString:@", "]];
        }
        auto name=[NSTextField textFieldWithString:tag?@"":ns(metadata.layers[*slot])];
        [name.widthAnchor constraintEqualToConstant:320].active=YES;
        alert.accessoryView=name;
        [alert addButtonWithTitle:@"Сохранить"];
        [alert addButtonWithTitle:@"Отмена"];
        if ([alert runModal]!=NSAlertFirstButtonReturn) return;
        const auto value=cpp([name.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
        auto updated=cn::readJson(_project->manifest);
        if (updated!=_project->data) throw std::runtime_error("Настройки изменились на диске. Откройте проект заново.");
        if (tag) updated["tags"].push_back(value);
        else updated["layers"][std::to_string(*slot)]=value;
        cn::objectMetadata(updated);
        cn::writeJson(_project->manifest,updated);
        _project->data=std::move(updated);
        [self rememberProject];
        [self refresh];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)editVisibleLayers:(id)sender {
    (void)sender;
    if (!_project) return;
    try {
        const auto mask=chooseLayerMask(@"Видимые слои на холсте",cn::objectMetadata(_project->data),_visibleLayers);
        if (!mask || *mask==_visibleLayers) return;
        _visibleLayers=*mask;
        for (CNSceneViewport* viewport in _sceneViews.allValues) viewport.map.visibleLayers=_visibleLayers;
        [self saveDock];
        [self writeState:YES];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)editCameraLayers:(id)sender {
    (void)sender;
    auto doc=[self document];
    if (!doc) return;
    try {
        const auto ids=doc->selection();
        auto common=cn::allLayers;
        cn::LayerMask any=0,changes=0;
        for (const auto& id : ids) {
            const auto* camera=cn::findNode(doc->data.at("objects"),id);
            if (!camera || camera->at("type")!="Camera") return;
            const auto mask=cn::readLayerMask(*camera,"cullingMask");
            common&=mask;
            any|=mask;
        }
        const auto mask=chooseLayerMask(@"Слои, которые видит камера",cn::objectMetadata(_project->data),common,any^common,&changes);
        if (!mask || !changes) return;
        doc->change([&](Json& data) {
            for (const auto& id : ids) {
                auto& camera=*cn::findNode(data.at("objects"),id);
                const auto current=cn::readLayerMask(camera,"cullingMask");
                const auto updated=(current&~changes)|(*mask&changes);
                if (updated!=current) camera["cullingMask"]=updated;
            }
        });
        [self refresh];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)projectSettings:(id)sender {
    (void)sender;
    if (!_project) return;
    auto alert=[NSAlert new];
    alert.messageText=@"Запуск проекта";
    auto source=[NSTextField textFieldWithString:ns(_project->data.at("startup").at("source"))];
    auto choices=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    for(const auto& [idName,file]:_project->data.at("scenes").items()) { (void)file; [choices addItemWithTitle:ns(idName)]; }
    [choices selectItemWithTitle:ns(_project->startupScene())];
    auto form=stack(@[label(@"Стартовый исходник"),source,label(@"Начальная сцена"),choices]);
    [form.widthAnchor constraintEqualToConstant:380].active=YES;
    [source.widthAnchor constraintEqualToAnchor:form.widthAnchor].active=YES;
    alert.accessoryView=form;
    [alert addButtonWithTitle:@"Сохранить"];
    [alert addButtonWithTitle:@"Отмена"];
    if ([alert runModal]!=NSAlertFirstButtonReturn) return;
    try {
        const auto filename=cpp(source.stringValue);
        if (!fs::is_regular_file(_project->asset(filename))) throw std::runtime_error("Файл стартового исходника не найден");
        auto updated=_project->data;
        updated["startup"]={{"source",filename},{"scene",cpp(choices.titleOfSelectedItem)}};
        cn::writeJson(_project->manifest,updated);
        _project->data=std::move(updated);
        [self rememberProject];
        [self writeState:YES];
    } catch(const std::exception& error){[self error:error];}
}

- (NSTask*)launch:(const fs::path&)binary args:(NSArray<NSString*>*)args log:(const fs::path&)log environment:(NSDictionary*)changes {
    if (!fs::is_regular_file(binary)) throw std::runtime_error("Executable unavailable: "+binary.string());
    fs::create_directories(log.parent_path());
    const auto path=ns(log.string());
    [[NSFileManager defaultManager] createFileAtPath:path contents:nil attributes:nil];
    auto output=[NSFileHandle fileHandleForWritingAtPath:path];
    auto task=[NSTask new];
    task.executableURL=[NSURL fileURLWithPath:ns(binary.string())];
    task.arguments=args;
    task.standardOutput=output;
    task.standardError=output;
    NSMutableDictionary* env=[NSProcessInfo.processInfo.environment mutableCopy];
    [env addEntriesFromDictionary:changes];
    task.environment=env;
    NSError* error=nil;
    if (![task launchAndReturnError:&error]) throw std::runtime_error(cpp(error.localizedDescription));
    return task;
}

- (void)startPreview:(const std::string&)scene {
    if (!_project) throw std::runtime_error("Open a project first");
    const auto locked=_project->locked();
    const auto binary=locked?compatibleExecutable(*_project,false):exeRoot()/"cnovels_player";
    auto args=[NSMutableArray arrayWithArray:@[locked?@"--cn-project":@"--project",ns(_project->manifest.string())]];
    if (!scene.empty()) [args addObjectsFromArray:@[@"--scene",ns(scene)]];
    if (locked && !scene.empty() && scene!="start" && scene!="mansion" && scene!="prologue") {
        if (scene=="upper-floor") [args addObjectsFromArray:@[@"--spawn",@"upper_landing"]];
        else throw std::runtime_error("Enter this floor through the mansion during playtest");
    }
    if (!locked && !fs::exists(_project->root()/"Assets/Fonts/Montserrat-Regular.ttf"))
        [args addObjectsFromArray:@[@"--font",ns((resourceRoot()/"Starter/Assets/Fonts/Montserrat-Regular.ttf").string())]];
    [self stop:nil];
    const auto local=_project->root()/".cnovels";
    if (!locked && _project->data.value("saveGame",false))
        [args addObjectsFromArray:@[@"--save",ns((local/"Playtest"/"save.json").string())]];
    const auto stateFile=local/"player.json";
    std::error_code error;
    fs::remove(stateFile,error);
    [args addObjectsFromArray:@[locked?@"--cn-state":@"--state",ns(stateFile.string())]];
    _game=[self launch:binary args:args log:local/"player.log"
        environment:@{@"CNE_LOCKED_DATA":ns((local/"Playtest").string())}];
    [self report:@"Запущен игровой просмотр"];
    [self writeState:YES];
}
- (void)playProject:(id)sender { (void)sender; try {[self startPreview:""];} catch(const std::exception& error){[self error:error];} }
- (void)playScene:(id)sender { (void)sender; try {[self startPreview:_active];} catch(const std::exception& error){[self error:error];} }
- (void)stop:(id)sender { (void)sender; if (_game.running) [_game terminate]; _game=nil; if (_project) [self writeState:YES]; }

- (void)launchMap:(const fs::path&)map {
    if (!_project || !_project->locked()) throw std::runtime_error("The detailed map editor opens Tiled maps from the imported project");
    [self launch:compatibleExecutable(*_project,true) args:@[ns(map.string())] log:_project->root()/".cnovels"/"map-editor.log"
        environment:@{@"VZ_ASSETS":ns((_project->root()/"Assets").string())}];
    [self report:@"Открыт детальный редактор карты"];
}
- (void)mapEditor:(id)sender {
    (void)sender;
    try {
        auto doc=[self document];
        if (!doc || !_project) return;
        const auto& nodes=doc->data.at("objects");
        const auto map=std::find_if(nodes.begin(),nodes.end(),[](const auto& node){return node.at("type")=="Map2D";});
        if (map==nodes.end()) throw std::runtime_error("В сцене нет 2D-карты");
        [self launchMap:_project->asset(map->at("asset"))];
    } catch(const std::exception& error){[self error:error];}
}
- (void)build:(id)sender {
    (void)sender;
    if (!_project || _build.running) return;
    try {
        const auto profilesPath=_project->root()/".cnovels"/"build-profiles.json";
        const auto saved=fs::exists(profilesPath)?cn::readJson(profilesPath):Json::object();
        auto profile=[[CNBuildProfileForm alloc] initWithProject:*_project profiles:saved];
        auto alert=[NSAlert new];
        alert.messageText=@"Профили сборки";
        alert.accessoryView=profile.view;
        [profile bindBuildButton:[alert addButtonWithTitle:@"Собрать"]];
        [alert addButtonWithTitle:@"Отмена"];
        [alert beginSheetModalForWindow:_window completionHandler:^(NSModalResponse response) {
            if (response==NSAlertFirstButtonReturn) [self runBuildProfile:profile];
        }];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)runBuildProfile:(CNBuildProfileForm*)profile {
    try {
        const auto profilesPath=_project->root()/".cnovels"/"build-profiles.json";
        const auto target=profile.target;
        const auto config=profile.config;
        const auto version=profile.version;
        if ([version rangeOfString:@"^[0-9]+\\.[0-9]+\\.[0-9]+$" options:NSRegularExpressionSearch].location==NSNotFound)
            throw std::runtime_error("Укажите версию в формате 1.2.3");
        cn::writeJson(profilesPath,[profile profiles]);
        if (![target isEqualToString:@"macos"]) {
            [self showConsole:nil];
            [self report:[NSString stringWithFormat:
                @"Профиль %@ сохранён. Команда для целевой машины: Tools/cnovels build project.cnproj --platform %@ --config %@ --version %@",
                target,target,config,version]];
            return;
        }
        const auto engine=[self engineRoot];
        if (engine.empty()) { [self report:@"Не найдены исходники движка рядом с установленной Studio"]; return; }
        for (const auto& [idName,doc]:_documents) { (void)idName; [self saveDocument:*doc]; }
        [self refresh];
        _build=[self launch:"/usr/bin/python3"
            args:@[ns((engine/"Tools"/"cnovels").string()),@"build",ns(_project->manifest.string()),@"--platform",target,
                    @"--config",config,@"--version",version]
            log:_project->root()/".cnovels"/"build-result.json"
            environment:@{@"PATH":@"/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"}];
        [self showConsole:nil];
        [self report:@"Сборка запущена"];
    } catch (const std::exception& error) { [self error:error]; }
}
- (void)help:(id)sender {
    (void)sender;
    auto alert=[NSAlert new];
    alert.messageText=@"C-Novel-Studio";
    alert.informativeText=@"Холст: колесо приближает, средняя кнопка или пробел с перетаскиванием перемещают вид, F помещает выделение в кадр.\n\n"
                           "Команды для автоматизации находятся в Tools/cnovels. Состояние открытого проекта записывается в .cnovels/studio.json.";
    [alert runModal];
}

- (Json)state:(BOOL)running {
    Json docs=Json::array();
    for (const auto& idName:_order) {
        const auto& doc=*_documents.at(idName);
        docs.push_back({{"id",idName},{"path",doc.path.string()},{"dirty",doc.dirty()},{"selection",doc.selected}});
    }
    auto docks=_dock.toJson();
    const auto bounds=[_dockViews[static_cast<std::size_t>(cn::DockArea::Center)] tabBarFrameInWindow];
    for (const auto area : cn::dockAreas) {
        auto view=_dockViews[static_cast<std::size_t>(area)];
        auto& entry=docks["areas"][cn::dockAreaName(area)];
        const auto frame=[view convertRect:view.bounds toView:nil];
        entry["frame"]={frame.origin.x,frame.origin.y,frame.size.width,frame.size.height};
        auto tabs=Json::array();
        for (NSDictionary* record in [view tabFramesInWindow]) {
            const auto rect=[record[@"frame"] rectValue];
            tabs.push_back({{"key",cpp(record[@"key"])},{"frame",{rect.origin.x,rect.origin.y,rect.size.width,rect.size.height}}});
        }
        entry["tabFrames"]=std::move(tabs);
    }
    const auto doc=[self document];
    const auto version=cpp([NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"");
    return {{"schema",1},{"version",version},{"running",static_cast<bool>(running)},{"pid",NSProcessInfo.processInfo.processIdentifier},
            {"project",_project?_project->manifest.string():""},{"scene",_active},
            {"fontSize",cn::studio::fontSize()},
            {"selection",doc?doc->selected:""},{"selectedObjects",doc?Json(doc->selection()):Json::array()},{"documents",docs},{"gameRunning",static_cast<bool>(_game.running)},
            {"gamePID",_game.running?_game.processIdentifier:0},{"buildRunning",static_cast<bool>(_build.running)},
            {"mapView",_map?[_map viewState]:Json::object()},
            {"tabsFrame",{bounds.origin.x,bounds.origin.y,bounds.size.width,bounds.size.height}},
            {"tabsCount",_documents.size()},{"docks",std::move(docks)},
            {"hidden",doc?Json(doc->editorHidden):Json::array()},{"locked",doc?Json(doc->editorLocked):Json::array()}};
}
- (void)writeState:(BOOL)running {
    if (!_project) return;
    try {
        auto updated=[self state:running];
        if (updated==_lastState && fs::exists(_project->root()/".cnovels"/"studio.json")) return;
        cn::writeJson(_project->root()/".cnovels"/"studio.json",updated);
        _lastState=std::move(updated);
    }
    catch (const std::exception& error) { [self report:ns(error.what())]; }
}
- (void)capture:(const fs::path&)path {
    fs::create_directories(path.parent_path());
    [_window.contentView layoutSubtreeIfNeeded];
    [_window displayIfNeeded];
    const auto bounds=_window.contentView.bounds;
    auto bitmap=[_window.contentView bitmapImageRepForCachingDisplayInRect:bounds];
    [_window.contentView cacheDisplayInRect:bounds toBitmapImageRep:bitmap];
    auto png=[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    if (![png writeToFile:ns(path.string()) atomically:YES]) throw std::runtime_error("Cannot write Studio screenshot");
}
- (Json)request:(const Json&)request token:(const std::string&)token {
    const auto action=request.at("action").get<std::string>();
    const auto scene=request.value("scene",std::string{});
    const auto idName=request.value("node",std::string{});
    const auto value=request.value("value",std::string{});
    if (action=="open") [self openScene:scene];
    else if (action=="play") [self startPreview:scene];
    else if (action=="stop") [self stop:nil];
    else if (action=="open-panel") {
        if (!panelHome(idName)) throw std::runtime_error("Unknown Studio panel");
        [self openPanel:idName];
    } else if (action=="move-tab") {
        const auto area=cn::parseDockArea(value);
        if (!area || !_dock.areaOf(idName)) throw std::runtime_error("Choose an open tab and a dock area");
        [self moveDockTab:idName to:*area position:_dock.group(*area).tabs.size()];
    } else if (action=="select-tab") {
        if (!_dock.areaOf(idName)) throw std::runtime_error("Choose an open tab");
        [self selectDockTab:idName];
    } else if (action=="close-tab") {
        if (!_dock.areaOf(idName)) throw std::runtime_error("Choose an open tab");
        [self closeDockTab:idName];
    } else if (action=="reset-layout") [self resetDock:nil];
    else if (action=="snapshot") {
        const auto image=_project->root()/".cnovels"/"Frames"/(token+".png");
        [self capture:image];
        return {{"ok",true},{"path",image.string()},{"state",[self state:YES]}};
    } else {
        if (!scene.empty() && scene!=_active) [self openScene:scene];
        auto doc=[self document];
        if (!doc) throw std::runtime_error("No open scene");
        if (action=="document") return {{"ok",true},{"document",doc->data},{"state",[self state:YES]}};
        if (action=="select") {
            if (idName!="scene" && !cn::findNode(doc->data.at("objects"),idName)) throw std::runtime_error("Unknown node: "+idName);
            [self select:idName];
        } else if (action=="add") {
            auto id=[self addObject:request.value("type",std::string("Group")) name:ns(value)];
            return {{"ok",true},{"node",id},{"state",[self state:YES]}};
        } else if (action=="set-variable") {
            if (_project->locked()) throw std::runtime_error("Variables require the C-Novel runtime");
            const auto spec=Json::parse(value);
            const auto ref=cn::readVariableRef(spec);
            [self storeVariable:ref.name value:spec.at("value") game:ref.scope==cn::VariableRef::Scope::Game];
        } else if (action=="convert-object") {
            [self convertObject:idName];
        } else if (action=="set-snap-to-grid") {
            if (_project->locked() || (value!="true" && value!="false"))
                throw std::runtime_error("Use true or false on an editable 2D map");
            doc->change([&](Json& data) {
                auto& objects=data.at("objects");
                const auto* map=cn::findMap2D(objects);
                auto* node=cn::findNode(objects,idName);
                if (!map || !node || !node->contains("x") || !node->contains("y"))
                    throw std::runtime_error("Choose a spatial object");
                const bool enabled=value=="true";
                (*node)["snapToGrid"]=enabled;
                if (enabled) {
                    const auto grid=cn::loadMap2D(*_project,*map);
                    const auto position=cn::studio::snapToGrid(grid,*node,node->at("x"),node->at("y"));
                    cn::studio::setObjectPosition(*node,position.x,position.y);
                }
            });
            [self refresh];
        } else if (action=="set-object-component") {
            const auto spec=Json::parse(value);
            [self setObjectComponent:idName key:spec.at("component") value:spec.at("value")];
        } else if (action=="set-interaction") {
            [self storeInteraction:idName actions:Json::parse(value)];
        } else if (action=="bind-door") {
            if (_project->locked()) throw std::runtime_error("Door binding requires the C-Novel runtime");
            const auto ref=Json::parse(value);
            doc->change([&](Json& data) {
                auto* node=cn::findNode(data.at("objects"),idName);
                if (!node || cn::sceneObjectType(*node)!="Door2D") throw std::runtime_error("Choose a Door2D object");
                if (ref.is_null()) node->erase("openWhen");
                else {
                    if (!cn::variable(cn::readVariableRef(ref),cn::variableDefaults(_project->data),cn::variableDefaults(data)).is_boolean())
                        throw std::runtime_error("Door binding requires a boolean variable");
                    (*node)["openWhen"]=ref;
                }
            });
            [self refresh];
        } else if (action=="move") {
            if (_project->locked()) throw std::runtime_error("Move requires a project using the C-Novel runtime");
            if (!cn::findNode(doc->data.at("objects"),idName)) throw std::runtime_error("Unknown scene object: "+idName);
            const auto point = Json::parse(value);
            if (!point.is_array() || point.size()!=2 || !point.at(0).is_number() || !point.at(1).is_number())
                throw std::runtime_error("Use [x,y] for the position");
            [self moveObject:idName x:point.at(0).get<double>() y:point.at(1).get<double>()];
        } else if (action=="rename" || action=="enabled") {
            doc->change([&](Json& data) {
                auto* node=cn::findNode(data.at("objects"),idName);
                if (!node) throw std::runtime_error("Unknown scene object: "+idName);
                if (action=="rename" && !value.empty()) (*node)["name"]=value;
                if (action=="enabled") {
                    if (value!="true" && value!="false") throw std::runtime_error("Use true or false");
                    (*node)["enabled"]=value=="true";
                }
            });
            [self refresh];
        } else if (action=="save") { [self saveDocument:*doc]; [self refresh]; }
        else if (action=="undo") [self undo:nil];
        else if (action=="redo") [self redo:nil];
        else throw std::runtime_error("Unsupported Studio action");
    }
    return {{"ok",true},{"state",[self state:YES]}};
}
- (void)tick:(NSTimer*)timer {
    (void)timer;
    if (!_project) return;
    const auto folder=_project->root()/".cnovels";
    std::error_code error;
    if (_game && !_game.running) {
        [self report:ns("Игровой просмотр завершён · "+std::to_string(_game.terminationStatus))];
        _game=nil;
        [self writeState:YES];
    }
    if (_build && !_build.running) {
        if (fs::exists(folder/"build-result.json"))
            try { [self report:ns(cn::readText(folder/"build-result.json"))]; } catch(...) {}
        _build=nil;
        [self writeState:YES];
    }
    for (const auto& entry:fs::directory_iterator(folder/"Requests",error)) {
        if (!entry.is_regular_file() || entry.path().extension()!=".json") continue;
        const auto token=entry.path().stem().string();
        if (token.size()!=32 || token.find_first_not_of("0123456789abcdef")!=std::string::npos) continue;
        Json response;
        try { response=[self request:cn::readJson(entry.path()) token:token]; }
        catch (const std::exception& e) { response={{"ok",false},{"error",e.what()}}; }
        try {
            cn::writeJson(folder/"Responses"/entry.path().filename(),response);
            fs::remove(entry.path(),error);
        } catch(const std::exception& e) { [self report:ns(e.what())]; }
    }
    if (++_ticks%3==0) {
        for (const auto& [idName,doc]:_documents) {
            (void)idName;
            if (!doc->dirty()) {
                [self removeDraft:*doc];
                continue;
            }
            const auto data=doc->data.dump();
            auto& last=_drafts[doc->path.string()];
            if (data==last) continue;
            try {
                cn::writeJson(folder/"Recovery"/doc->path.filename(),{{"base",doc->baseRevision()},{"scene",doc->data}});
                last=data;
            } catch(const std::exception& e) { [self report:ns(e.what())]; }
        }
        if (_map && !_map.hidden) [self updateCanvas];
        [self writeState:YES];
    }
}
@end

int main(int argc,char** argv) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        auto app=[NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        CNStudio* studio=[CNStudio new];
        app.delegate=studio;
        [app run];
    }
}
