#import "Studio/ContentView.hpp"
#import "Studio/Appearance.hpp"
#include "Core/Interface.hpp"

#include <algorithm>
#include <cmath>

using cn::Json;
namespace fs = std::filesystem;
using cn::studio::Surface;
using cn::studio::color;
using cn::studio::trackFont;
namespace {

NSString* str(const std::string& value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding] ?: @"";
}

std::string cpp(NSString* value) { return value.UTF8String ?: ""; }

NSRect rect(const std::array<float,4>& box) { return NSMakeRect(box[0],box[1],box[2],box[3]); }

NSButton* button(NSString* title,id owner,SEL action) {
    auto field=[NSButton buttonWithTitle:title target:owner action:action];
    trackFont(field);
    return field;
}

NSTextField* nameField(NSString* title) {
    auto field=[NSTextField labelWithString:title];
    trackFont(field);
    return field;
}

NSTextField* editField(NSString* value) {
    auto field=[NSTextField textFieldWithString:value];
    trackFont(field);
    field.drawsBackground=YES;
    field.backgroundColor=color(Surface::Field);
    return field;
}

NSStackView* form(NSArray<NSView*>* controls,CGFloat width=410) {
    auto group=[NSStackView stackViewWithViews:controls];
    group.orientation=NSUserInterfaceLayoutOrientationVertical;
    group.alignment=NSLayoutAttributeLeading;
    group.spacing=5;
    [group.widthAnchor constraintEqualToConstant:width].active=YES;
    for (NSView* field in controls)
        [field.widthAnchor constraintEqualToAnchor:group.widthAnchor].active=YES;
    return group;
}

void alertError(const std::exception& error) {
    auto alert=[NSAlert new];
    alert.messageText=@"Не удалось изменить ассет";
    alert.informativeText=str(error.what());
    [alert runModal];
}

}

@interface CNContentCanvas : NSView
@property(copy) void (^pick)(NSUInteger);
@property(copy) NSArray<NSString*>* labels;
@property NSSize previewSize;
@property NSArray<NSImage*>* images;
@property std::vector<cn::InterfaceElement> elements;
@property NSInteger selected;
@property BOOL novel;
@property(copy) NSString* speaker;
@property(copy) NSString* line;
@property NSImage* backdrop;
@property NSImage* portrait;
@property NSImage* pose;
@property NSRect dialogueBox;
@end

@implementation CNContentCanvas
- (BOOL)isFlipped { return YES; }
- (NSRect)previewRect {
    const auto size=self.previewSize;
    const auto scale=std::max<CGFloat>(.1,std::min((NSWidth(self.bounds)-30)/size.width,(NSHeight(self.bounds)-26)/size.height));
    return NSMakeRect(NSMidX(self.bounds)-size.width*scale/2,NSMidY(self.bounds)-size.height*scale/2,
                      size.width*scale,size.height*scale);
}
- (void)mouseDown:(NSEvent*)event {
    if (self.novel) return;
    auto point=[self convertPoint:event.locationInWindow fromView:nil];
    const auto stage=[self previewRect];
    if (!NSPointInRect(point,stage)) return;
    const auto scale=stage.size.width/self.previewSize.width;
    point=NSMakePoint((point.x-stage.origin.x)/scale,(point.y-stage.origin.y)/scale);
    const auto elements=self.elements;
    for (std::size_t i=elements.size();i>0;--i) {
        if (NSPointInRect(point,rect(elements[i-1].bounds))) { if (self.pick) self.pick(i-1); break; }
    }
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    [color(Surface::Field) setFill];
    NSRectFill(self.bounds);
    const auto stage=[self previewRect];
    [color(Surface::Border) setFill];
    NSRectFill(NSInsetRect(stage,-1,-1));
    [[NSColor colorWithSRGBRed:32/255.0 green:25/255.0 blue:32/255.0 alpha:1] setFill];
    NSRectFill(stage);
    [NSGraphicsContext saveGraphicsState];
    NSRectClip(stage);
    const auto ctx=NSGraphicsContext.currentContext.CGContext;
    CGContextTranslateCTM(ctx,stage.origin.x,stage.origin.y);
    const auto scale=stage.size.width/self.previewSize.width;
    CGContextScaleCTM(ctx,scale,scale);
    NSGraphicsContext.currentContext.imageInterpolation=NSImageInterpolationNone;
    const auto text=[&](NSString* value,NSRect frame,CGFloat size,BOOL centered) {
        if (!value.length) return;
        auto style=[NSMutableParagraphStyle new];
        style.alignment=centered?NSTextAlignmentCenter:NSTextAlignmentLeft;
        const auto attributes=@{NSFontAttributeName:[NSFont systemFontOfSize:size],
            NSForegroundColorAttributeName:[NSColor colorWithSRGBRed:.96 green:.91 blue:.83 alpha:1],
            NSParagraphStyleAttributeName:style};
        [value drawWithRect:frame options:NSStringDrawingUsesLineFragmentOrigin attributes:attributes];
    };
    const auto renderImage=[](NSImage* image,NSRect box,bool fit) {
        if (!image || image.size.width<=0 || image.size.height<=0) return;
        if (fit) {
            const auto scale=std::min(box.size.width/image.size.width,box.size.height/image.size.height);
            const auto width=image.size.width*scale,height=image.size.height*scale;
            box=NSMakeRect(NSMidX(box)-width/2,NSMidY(box)-height/2,width,height);
        }
        [image drawInRect:box fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    };
    if (self.novel) {
        auto box=self.dialogueBox;
        renderImage(self.backdrop,NSMakeRect(0,0,self.previewSize.width,std::max<CGFloat>(1,NSMinY(box))),true);
        renderImage(self.pose,NSMakeRect(70,0,self.previewSize.width-140,NSMinY(box)+13),true);
        [[NSColor colorWithSRGBRed:.14 green:.10 blue:.15 alpha:.96] setFill];
        NSRectFill(box);
        renderImage(self.portrait,NSMakeRect(NSMinX(box)+5,NSMinY(box)+5,64,NSHeight(box)-10),true);
        const auto inset=self.portrait?74:9;
        text(self.speaker,NSMakeRect(NSMinX(box)+inset,NSMinY(box)+6,NSWidth(box)-inset-9,20),13,NO);
        text(self.line,NSMakeRect(NSMinX(box)+inset,NSMinY(box)+28,NSWidth(box)-inset-9,NSHeight(box)-29),13,NO);
    } else {
        const auto elements=self.elements;
        for (std::size_t i=0;i<elements.size();++i) {
            const auto& item=elements[i];
            auto box=rect(item.bounds);
            if (item.background) {
                const auto& rgb=*item.background;
                [[NSColor colorWithSRGBRed:rgb[0]/255.0 green:rgb[1]/255.0 blue:rgb[2]/255.0 alpha:rgb[3]/255.0] setFill];
                NSRectFillUsingOperation(box,NSCompositingOperationSourceOver);
            }
            if (item.tag=="img") {
                if (i<self.images.count && [self.images[i] isKindOfClass:NSImage.class]) renderImage(self.images[i],box,false);
                continue;
            }
            const auto isButton=item.tag=="button";
            if (isButton) { [[NSColor colorWithSRGBRed:.24 green:.18 blue:.19 alpha:1] setFill]; NSRectFill(box); }
            const auto value=i<self.labels.count?self.labels[i]:@"";
            if (isButton) { box.origin.y+=5; box.size.height-=5; }
            text(value,box,item.tag=="h1"?28:13,isButton || item.tag=="h1");
        }
        if (self.selected>=0 && static_cast<std::size_t>(self.selected)<elements.size()) {
            [color(Surface::Accent) setStroke];
            auto border=[NSBezierPath bezierPathWithRect:rect(elements[self.selected].bounds)];
            border.lineWidth=1.5/scale;
            [border stroke];
        }
    }
    [NSGraphicsContext restoreGraphicsState];
}
@end

@implementation CNContentView {
    CNContentCanvas* _canvas;
    NSPopUpButton* _entries;
    NSPopUpButton* _lines;
    NSPopUpButton* _sizes;
    NSButton* _edit;
    NSButton* _events;
    NSButton* _audio;
    NSButton* _layoutButton;
    fs::path _file, _root, _layout;
    std::string _mode, _novelMode, _snapshot, _layoutSnapshot, _projectName;
    Json _novel, _strings;
    std::vector<std::string> _blocks;
    std::vector<cn::InterfaceElement> _elements;
    NSRect _dialogueBox;
    NSSound* _sound;
}

- (instancetype)initWithFrame:(NSRect)frame {
    if (!(self=[super initWithFrame:frame])) return nil;
    self.wantsLayer=YES;
    self.layer.backgroundColor=color(Surface::Panel).CGColor;
    _canvas=[CNContentCanvas new];
    _canvas.previewSize=NSMakeSize(480,270);
    _entries=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    _entries.target=self;
    _entries.action=@selector(entryChanged:);
    _lines=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    _lines.target=self;
    _lines.action=@selector(selectionChanged:);
    _lines.accessibilityLabel=@"Реплика";
    _sizes=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    [_sizes addItemsWithTitles:@[@"480 × 270",@"320 × 180"]];
    _sizes.target=self;
    _sizes.action=@selector(selectionChanged:);
    _sizes.accessibilityLabel=@"Размер предпросмотра";
    for (NSView* control in @[_entries,_lines,_sizes]) trackFont(control);
    _edit=button(@"Изменить…",self,@selector(edit:));
    _events=button(@"События…",self,@selector(events:));
    _audio=button(@"Звук",self,@selector(audio:));
    _layoutButton=button(@"Разметка…",self,@selector(editLayout:));
    auto bar=[NSStackView stackViewWithViews:@[_entries,_lines,_sizes,_edit,_events,_audio,_layoutButton]];
    bar.orientation=NSUserInterfaceLayoutOrientationHorizontal;
    bar.spacing=5;
    for (NSView* child in @[bar,_canvas]) { child.translatesAutoresizingMaskIntoConstraints=NO; [self addSubview:child]; }
    [_entries setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
    [NSLayoutConstraint activateConstraints:@[
        [bar.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:7],
        [bar.trailingAnchor constraintLessThanOrEqualToAnchor:self.trailingAnchor constant:-7],
        [bar.topAnchor constraintEqualToAnchor:self.topAnchor constant:5],
        [_canvas.topAnchor constraintEqualToAnchor:bar.bottomAnchor constant:4],
        [_canvas.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
        [_canvas.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [_canvas.trailingAnchor constraintEqualToAnchor:self.trailingAnchor]]];
    __weak CNContentView* weakSelf=self;
    _canvas.pick=^(NSUInteger index){ [weakSelf selectElement:index]; };
    return self;
}

- (NSImage*)image:(const std::string&)relative {
    if (relative.empty()) return nil;
    const fs::path file=_root/relative;
    if (fs::path(relative).is_absolute() || !cn::containsPath(_root,file)) return nil;
    return [[NSImage alloc] initWithContentsOfFile:str(file.string())];
}

- (void)showProject:(const cn::Project&)project node:(const Json&)node {
    const auto type=node.at("type").get<std::string>();
    const auto file=project.asset(node.at("asset"));
    const auto layout=node.value("layout",std::string{});
    const auto layoutFile=layout.empty()?fs::path{}:project.asset(layout);
    const auto disk=cn::readText(file);
    const auto layoutDisk=layoutFile.empty()?std::string{}:cn::readText(layoutFile);
    const auto novelMode=node.value("mode",std::string{"modal"});
    const auto language=project.data.value("language",std::string{});
    auto strings=Json::object();
    if (!language.empty() && language.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-")==std::string::npos) {
        const auto locale=project.asset("Assets/Locales/"+language+".json");
        if (fs::exists(locale)) {
            auto values=cn::readJson(locale);
            if (values.is_object()) strings=std::move(values);
        }
    }
    const auto name=project.name();
    if (_file==file && _layout==layoutFile && _mode==type && _novelMode==novelMode &&
        _snapshot==disk && _layoutSnapshot==layoutDisk && _strings==strings && _projectName==name) return;
    const auto sameFile=_file==file && !_snapshot.empty();
    const auto oldEntry=sameFile?_entries.indexOfSelectedItem:0;
    const auto oldLine=sameFile?_lines.indexOfSelectedItem:0;
    _root=project.root();
    _file=file;
    _layout=layoutFile;
    _mode=type;
    _novelMode=novelMode;
    _strings=std::move(strings);
    _projectName=name;
    const auto isNovel=type=="VisualNovel";
    _canvas.novel=isNovel;
    _entries.accessibilityLabel=isNovel?@"Узел новеллы":@"Элемент интерфейса";
    _lines.hidden=!isNovel;
    _audio.hidden=!isNovel;
    _layoutButton.hidden=!isNovel || _layout.empty();
    _events.hidden=isNovel;
    _elements.clear();
    _blocks.clear();
    [_entries removeAllItems];
    if (isNovel) {
        _novel=Json::parse(disk);
        if (_novel.contains("blocks")) {
            for (const auto& [key,script] : _novel.at("blocks").items()) {
                if (!script.contains("lines")) continue;
                _blocks.push_back(key);
                [_entries.menu addItem:[[NSMenuItem alloc] initWithTitle:str(key) action:nil keyEquivalent:@""]];
            }
        } else {
            if (!_novel.contains("lines")) throw std::runtime_error("В новелле нет списка реплик");
            _blocks.push_back("");
            [_entries addItemWithTitle:@"Реплики"];
        }
        _entries.hidden=_blocks.size()<=1;
        int index=int(oldEntry);
        if (!sameFile || oldEntry<0) {
            const auto key=_novel.value("entry",std::string{});
            const auto found=std::find(_blocks.begin(),_blocks.end(),key);
            index=found==_blocks.end()?0:int(found-_blocks.begin());
        }
        if (_entries.numberOfItems>0) [_entries selectItemAtIndex:std::clamp<NSInteger>(index,0,_entries.numberOfItems-1)];
        _dialogueBox=NSMakeRect(14,168,452,89);
        if (!_layout.empty()) {
            const auto elements=cn::interfaceElements(_layout,cn::novelUiRole(novelMode));
            if (!elements.empty()) _dialogueBox=rect(elements.front().bounds);
        }
        [self entryChanged:nil];
        if (_lines.numberOfItems>0) [_lines selectItemAtIndex:std::clamp<NSInteger>(oldLine,0,_lines.numberOfItems-1)];
    } else {
        _elements=cn::interfaceElements(file,cn::UiRole::Rpg);
        _entries.hidden=NO;
        auto images=[NSMutableArray array];
        auto captions=[NSMutableArray<NSString*> array];
        for (const auto& element : _elements) {
            auto title=element.id.empty()?element.tag:element.id;
            [_entries.menu addItem:[[NSMenuItem alloc] initWithTitle:str(title) action:nil keyEquivalent:@""]];
            auto image=element.tag=="img"?[self image:element.text]:nil;
            [images addObject:image ? (id)image : NSNull.null];
            auto caption=element.id=="game-title"?name:element.text;
            if (element.id=="new-game") caption=[self translated:@"new_game" fallback:caption];
            [captions addObject:str([self translated:str(caption) fallback:caption])];
        }
        _canvas.elements=_elements;
        _canvas.images=images;
        _canvas.labels=captions;
        if (_entries.numberOfItems>0) [_entries selectItemAtIndex:std::clamp<NSInteger>(oldEntry,0,_entries.numberOfItems-1)];
    }
    _layoutSnapshot=layoutDisk;
    _snapshot=disk;
    [self selectionChanged:nil];
}

- (Json*)block {
    if (_entries.indexOfSelectedItem<0 || _blocks.empty()) return nullptr;
    if (!_novel.contains("blocks")) return &_novel;
    return &_novel["blocks"].at(_blocks.at(_entries.indexOfSelectedItem));
}

- (void)entryChanged:(id)sender {
    (void)sender;
    if (_canvas.novel) {
        [_lines removeAllItems];
        if (const auto* block=[self block]) {
            for (NSUInteger i=0;i<block->at("lines").size();++i)
                [_lines addItemWithTitle:[NSString stringWithFormat:@"Реплика %lu", (unsigned long)i+1]];
        }
    }
    [self selectionChanged:nil];
}

- (void)selectElement:(NSUInteger)index {
    if (index>=_elements.size()) return;
    [_entries selectItemAtIndex:index];
    [self selectionChanged:nil];
}

- (std::string)translated:(NSString*)key fallback:(const std::string&)fallback {
    const auto value=_strings.find(cpp(key));
    return value!=_strings.end() && value->is_string()?value->get<std::string>():fallback;
}

- (void)selectionChanged:(id)sender {
    (void)sender;
    const auto isSmall=_sizes.indexOfSelectedItem==1;
    _canvas.previewSize=isSmall?NSMakeSize(320,180):NSMakeSize(480,270);
    if (_canvas.novel) {
        const auto* block=[self block];
        const auto line=_lines.indexOfSelectedItem;
        _edit.enabled=block && line>=0;
        _audio.hidden=!block || block->value("sound",std::string{}).empty();
        if (block && line>=0) {
            const auto& item=block->at("lines").at(line);
            const auto speaker=item.value("speaker",std::string{});
            const auto lineText=item.value("text",std::string{});
            _canvas.speaker=str([self translated:str(speaker) fallback:speaker]);
            _canvas.line=str([self translated:str(lineText) fallback:lineText]);
            _canvas.backdrop=[self image:item.value("artwork",std::string{})];
            _canvas.portrait=[self image:item.value("portrait",std::string{})];
            _canvas.pose=[self image:item.value("pose",std::string{})];
        } else {
            _canvas.speaker=@"";
            _canvas.line=@"";
            _canvas.backdrop=_canvas.portrait=_canvas.pose=nil;
        }
        auto box=_dialogueBox;
        if (isSmall) {
            if (_novelMode=="modal") box.origin.y-=90;
            box.size.width=std::min<CGFloat>(box.size.width,320-box.origin.x-10);
        }
        _canvas.dialogueBox=box;
    } else {
        const auto index=_entries.indexOfSelectedItem;
        _canvas.selected=index;
        _edit.enabled=index>=0;
        const auto hasButton=index>=0 && _elements.at(index).tag=="button" && !_elements.at(index).id.empty();
        _events.enabled=hasButton;
        self.selectedButton=hasButton?str(_elements.at(index).id):nil;
    }
    [_canvas setNeedsDisplay:YES];
}

- (void)events:(id)sender { (void)sender; if (self.onEvents) self.onEvents(); }

- (void)audio:(id)sender {
    (void)sender;
    if (const auto* block=[self block]) {
        const auto sound=_root/block->value("sound",std::string{});
        if (!cn::containsPath(_root,sound) || !fs::is_regular_file(sound)) return;
        [_sound stop];
        _sound=[[NSSound alloc] initWithContentsOfFile:str(sound.string()) byReference:YES];
        [_sound play];
    }
}

- (void)edit:(id)sender {
    (void)sender;
    try {
        if (cn::readText(_file)!=_snapshot) throw std::runtime_error("Файл изменился на диске. Повторно откройте объект.");
        if (_canvas.novel) [self editLine]; else [self editElement];
    } catch (const std::exception& error) { alertError(error); }
}

- (void)editElement {
    const auto index=_entries.indexOfSelectedItem;
    if (index<0) return;
    [self editGeometry:_elements.at(index) index:index file:_file snapshot:_snapshot];
}

- (void)editLayout:(id)sender {
    (void)sender;
    try {
        if (cn::readText(_layout)!=_layoutSnapshot) throw std::runtime_error("Разметка изменилась на диске");
        const auto elements=cn::interfaceElements(_layout);
        if (elements.empty()) throw std::runtime_error("В разметке нет блока реплики");
        [self editGeometry:elements.front() index:0 file:_layout snapshot:_layoutSnapshot];
    } catch (const std::exception& error) { alertError(error); }
}

- (void)editGeometry:(cn::InterfaceElement)item index:(std::size_t)index file:(fs::path)file snapshot:(std::string)snapshot {
    auto fields=[NSMutableArray array];
    auto text=editField(str(item.text));
    if (item.editableText) [fields addObjectsFromArray:@[nameField(@"Текст"),text]];
    NSArray* labels=@[@"X",@"Y",@"Ширина",@"Высота"];
    auto bounds=[NSMutableArray<NSTextField*> array];
    for (int i=0;i<4;++i) {
        [fields addObject:nameField(labels[i])];
        auto field=editField([NSString stringWithFormat:@"%g",item.bounds[i]]);
        [bounds addObject:field];
        [fields addObject:field];
    }
    auto dialog=[NSAlert new];
    dialog.messageText=file==_layout?@"Область реплики":@"Элемент интерфейса";
    if (file==_layout) dialog.informativeText=@"Эту разметку используют все объекты, которые ссылаются на тот же RML.";
    dialog.accessoryView=form(fields);
    [dialog addButtonWithTitle:@"Сохранить"];
    [dialog addButtonWithTitle:@"Отмена"];
    if ([dialog runModal]!=NSAlertFirstButtonReturn) return;
    for (int i=0;i<4;++i) {
        const auto value=cpp(bounds[i].stringValue);
        std::size_t end=0;
        item.bounds[i]=std::stof(value,&end);
        if (end!=value.size()) throw std::runtime_error("Укажите координаты и размеры числами");
    }
    item.text=cpp(text.stringValue);
    if (cn::readText(file)!=snapshot) throw std::runtime_error("Файл изменился на диске");
    cn::setInterfaceElement(file,index,item);
    if (self.onEdit) self.onEdit();
}

- (void)editLine {
    auto* block=[self block];
    const auto index=_lines.indexOfSelectedItem;
    if (!block || index<0) return;
    auto& line=block->at("lines").at(index);
    auto text=editField(str(line.value("text",std::string{})));
    auto speaker=editField(str(line.value("speaker",std::string{})));
    auto portrait=editField(str(line.value("portrait",std::string{})));
    auto pose=editField(str(line.value("pose",std::string{})));
    auto artwork=editField(str(line.value("artwork",std::string{})));
    auto sound=editField(str(block->value("sound",std::string{})));
    auto dialog=[NSAlert new];
    dialog.messageText=@"Реплика";
    dialog.accessoryView=form(@[nameField(@"Герой"),speaker,nameField(@"Текст"),text,
        nameField(@"Портрет"),portrait,nameField(@"Поза"),pose,nameField(@"Фон"),artwork,nameField(@"Звук блока"),sound]);
    [dialog addButtonWithTitle:@"Сохранить"];
    [dialog addButtonWithTitle:@"Отмена"];
    if ([dialog runModal]!=NSAlertFirstButtonReturn) return;
    if (cn::readText(_file)!=_snapshot) throw std::runtime_error("Файл изменился на диске");
    auto updated=_novel;
    auto& current=updated.contains("blocks")?updated["blocks"].at(_blocks.at(_entries.indexOfSelectedItem)):updated;
    auto& entry=current["lines"].at(index);
    entry["text"]=cpp(text.stringValue);
    entry["speaker"]=cpp(speaker.stringValue);
    for (const auto& [field,key] : {std::pair{portrait,"portrait"},std::pair{pose,"pose"},std::pair{artwork,"artwork"},std::pair{sound,"sound"}}) {
        auto& target=field==sound?current:entry;
        const auto filename=cpp(field.stringValue);
        if (filename.empty()) { target.erase(key); continue; }
        if (fs::path(filename).is_absolute() || !cn::containsPath(_root,_root/filename) || !fs::is_regular_file(_root/filename))
            throw std::runtime_error("Указанный ассет не найден внутри проекта");
        target[key]=filename;
    }
    cn::writeJson(_file,updated);
    if (self.onEdit) self.onEdit();
}
@end
