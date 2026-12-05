#import <AppKit/AppKit.h>
#import "Studio/MapView.hpp"
#include "Core/Project.hpp"
#include "Core/Interface.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <vector>

using cn::Json;
namespace fs = std::filesystem;
namespace {
NSString* ns(const std::string& value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding] ?: @"";
}
std::string cpp(NSString* value) { return value.UTF8String ?: ""; }
NSTextField* label(NSString* title, CGFloat size=13, BOOL bold=NO) {
    auto field=[NSTextField labelWithString:title];
    field.font=bold?[NSFont boldSystemFontOfSize:size]:[NSFont systemFontOfSize:size];
    field.lineBreakMode=NSLineBreakByTruncatingTail;
    return field;
}
NSButton* button(NSString* title,id target,SEL action) {
    auto item=[NSButton buttonWithTitle:title target:target action:action];
    item.bezelStyle=NSBezelStyleRounded;
    item.bordered=NO;
    item.wantsLayer=YES;
    item.layer.backgroundColor=[NSColor colorWithSRGBRed:.20 green:.18 blue:.21 alpha:1].CGColor;
    item.layer.cornerRadius=5;
    item.attributedTitle=[[NSAttributedString alloc] initWithString:title attributes:@{
        NSForegroundColorAttributeName:[NSColor colorWithSRGBRed:.96 green:.91 blue:.87 alpha:1],
        NSFontAttributeName:[NSFont systemFontOfSize:13 weight:NSFontWeightMedium]}];
    [item.heightAnchor constraintGreaterThanOrEqualToConstant:28].active=YES;
    return item;
}
NSStackView* stack(NSArray<NSView*>* views,NSUserInterfaceLayoutOrientation axis=NSUserInterfaceLayoutOrientationVertical) {
    NSStackView* view=[NSStackView stackViewWithViews:views];
    view.orientation=axis;
    view.alignment=axis==NSUserInterfaceLayoutOrientationVertical?NSLayoutAttributeLeading:NSLayoutAttributeCenterY;
    view.spacing=7;
    return view;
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
    return view;
}

NSTableView* table(NSString* idName,id owner) {
    auto view=[NSTableView new];
    auto column=[[NSTableColumn alloc] initWithIdentifier:idName];
    column.width=196;
    [view addTableColumn:column];
    view.headerView=nil;
    view.rowHeight=24;
    view.columnAutoresizingStyle=NSTableViewLastColumnOnlyAutoresizingStyle;
    view.delegate=owner;
    view.dataSource=owner;
    return view;
}

fs::path resourceRoot() { return cpp(NSBundle.mainBundle.resourcePath); }
fs::path exeRoot() { return fs::path(cpp(NSBundle.mainBundle.executablePath)).parent_path(); }
fs::path projectsDirectory() {
    return fs::path(cpp(NSHomeDirectory()))/"Documents"/"C-Novel-Projects";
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

@interface CNSceneTabs : NSView
@property(copy) NSArray<NSString*>* titles;
@property NSInteger selectedIndex;
@property CGFloat scrollOffset;
@property(copy) void (^onAction)(NSInteger,BOOL);
@end

@implementation CNSceneTabs
- (BOOL)isFlipped { return YES; }
- (CGFloat)widthFor:(NSString*)title {
    return std::clamp<CGFloat>([title sizeWithAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:13]}].width+48,125,240);
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    [NSGraphicsContext saveGraphicsState];
    NSRectClip(self.bounds);
    [[NSColor colorWithSRGBRed:.10 green:.09 blue:.11 alpha:1] setFill];
    NSRectFill(self.bounds);
    CGFloat x=-self.scrollOffset;
    for (NSInteger i=0;i<static_cast<NSInteger>(self.titles.count);++i) {
        auto title=self.titles[i];
        const CGFloat width=[self widthFor:title];
        const BOOL active=i==self.selectedIndex;
        [(active?[NSColor colorWithSRGBRed:.45 green:.28 blue:.18 alpha:1]:
            [NSColor colorWithSRGBRed:.18 green:.16 blue:.19 alpha:1]) setFill];
        [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x,1,width-3,26) xRadius:5 yRadius:5] fill];
        NSDictionary* style=@{NSFontAttributeName:[NSFont systemFontOfSize:13],
            NSForegroundColorAttributeName:[NSColor colorWithSRGBRed:.97 green:.93 blue:.87 alpha:1]};
        [title drawInRect:NSMakeRect(x+8,5,width-35,20) withAttributes:style];
        [@"×" drawAtPoint:NSMakePoint(x+width-22,5) withAttributes:style];
        x+=width;
    }
    [NSGraphicsContext restoreGraphicsState];
}
- (void)mouseDown:(NSEvent*)event {
    const auto location=[self convertPoint:event.locationInWindow fromView:nil];
    CGFloat x=-self.scrollOffset;
    for (NSInteger i=0;i<static_cast<NSInteger>(self.titles.count);++i) {
        const auto width=[self widthFor:self.titles[i]];
        if (location.x>=x && location.x<x+width && self.onAction) {
            self.onAction(i,location.x>x+width-27);
            return;
        }
        x+=width;
    }
}
- (void)scrollWheel:(NSEvent*)event {
    CGFloat total=0;
    for (NSString* title in self.titles) total+=[self widthFor:title];
    self.scrollOffset=std::clamp<CGFloat>(self.scrollOffset-(event.scrollingDeltaX!=0?event.scrollingDeltaX:event.scrollingDeltaY),
                                         0,std::max<CGFloat>(0,total-self.bounds.size.width));
    [self setNeedsDisplay:YES];
}
@end

@interface CNStudio : NSObject <NSApplicationDelegate,NSWindowDelegate,NSOutlineViewDelegate,NSOutlineViewDataSource,NSTableViewDelegate,NSTableViewDataSource,NSSplitViewDelegate>
@end

@implementation CNStudio {
    NSWindow* _window;
    NSView* _start;
    NSView* _editor;
    NSStackView* _recent;
    NSTextField* _projectTitle;
    NSTextField* _status;
    CNSceneTabs* _tabs;
    NSOutlineView* _tree;
    CNItem* _treeRoot;
    CNMapView* _map;
    NSTextView* _description;
    NSView* _previewText;
    NSStackView* _inspector;
    NSTextField *_nameField,*_assetField,*_layoutField,*_xField,*_yField,*_widthField,*_heightField;
    NSButton *_enabled,*_editorVisible,*_editorLocked;
    NSSearchField* _search;
    NSTableView *_folders,*_assets;
    NSTextView* _console;
    NSView *_assetPanel,*_consolePanel;
    NSButton *_assetTab,*_consoleTab;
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
    [self installMenus];
    _window=[[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,1240,805)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    _window.title=@"C-Novel Engine";
    _window.minSize=NSMakeSize(865,620);
    _window.delegate=self;
    _window.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    _window.backgroundColor=[NSColor colorWithSRGBRed:.10 green:.09 blue:.11 alpha:1];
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
            item.target=[row[1] isEqualToString:@"terminate:"]?NSApp:self;
            [menu addItem:item];
        }
    };
    add(@"C-Novel Engine", @[@[@"Quit C-Novel Engine",@"terminate:",@"q"]]);
    add(@"File", @[@[@"Create New Project…",@"newProject:",@"n"],@[@"Open Project…",@"chooseProject:",@"o"],
        @[@"Save Scene",@"save:",@"s"],@[@"Close Scene",@"closeScene:",@"w"],@[@"Project Settings…",@"projectSettings:",@""],
        @[@"Build Project…",@"build:",@"b"],@[@"Close Project",@"closeProject:",@""]]);
    add(@"Edit", @[@[@"Undo",@"undo:",@"z"],@[@"Redo",@"redo:",@"Z"],@[@"Add Scene Object…",@"addMenu:",@""]]);
    add(@"View", @[@[@"Frame Selection",@"frame:",@"f"],@[@"Paint Walls",@"paintMode:",@""],@[@"Assets",@"showAssets:",@""],@[@"Console",@"showConsole:",@""]]);
    add(@"Window", @[@[@"Play Project",@"playProject:",@"r"],@[@"Play Current Scene",@"playScene:",@""],@[@"Stop Preview",@"stop:",@""],@[@"Open Map Editor",@"mapEditor:",@""]]);
    add(@"Help", @[@[@"Controls",@"help:",@""]]);
}

- (void)report:(NSString*)message {
    if (_status) _status.stringValue=message;
    if (_console) {
        [_console.textStorage appendAttributedString:[[NSAttributedString alloc] initWithString:[message stringByAppendingString:@"\n"]]];
        [_console scrollRangeToVisible:NSMakeRange(_console.string.length,0)];
    }
}

- (void)error:(const std::exception&)error {
    auto text=ns(error.what());
    [self report:text];
    auto alert=[NSAlert new];
    alert.messageText=@"C-Novel Engine";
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
    auto heading=label(@"C-Novel Engine",34,YES);
    auto subtitle=label(@"Проекты",16,YES);
    subtitle.textColor=[NSColor colorWithSRGBRed:.93 green:.72 blue:.51 alpha:1];
    auto create=button(@"Создать проект…",self,@selector(newProject:));
    create.keyEquivalent=@"\r";
    create.layer.backgroundColor=[NSColor colorWithSRGBRed:.52 green:.32 blue:.20 alpha:1].CGColor;
    auto open=button(@"Открыть проект…",self,@selector(chooseProject:));
    auto actions=stack(@[label(@"Начало работы",16,YES),create,open]);
    actions.spacing=8;
    for(NSView* item in @[create,open]) [item.widthAnchor constraintEqualToConstant:245].active=YES;
    _recent=stack(@[label(@"Недавние проекты",16,YES)]);
    _recent.spacing=8;
    NSMutableSet<NSString*>* shown=[NSMutableSet set];
    for (NSString* path in [[NSUserDefaults standardUserDefaults] arrayForKey:@"recent-projects"]) {
        if (!fs::is_regular_file(cpp(path))) continue;
        NSString* title=path.stringByDeletingLastPathComponent.lastPathComponent;
        try { title=ns(cn::Project::open(cpp(path)).name()); } catch(...) {}
        auto shortcut=button(title,self,@selector(openRecent:));
        shortcut.identifier=path;
        shortcut.toolTip=path;
        [shortcut.widthAnchor constraintEqualToConstant:310].active=YES;
        [_recent addArrangedSubview:shortcut];
        [shown addObject:path];
    }
    if (!shown.count) {
        auto empty=label(@"Здесь появятся открытые проекты.",13);
        empty.textColor=NSColor.secondaryLabelColor;
        [_recent addArrangedSubview:empty];
    }
    auto columns=stack(@[_recent,actions],NSUserInterfaceLayoutOrientationHorizontal);
    columns.alignment=NSLayoutAttributeTop;
    columns.spacing=50;
    [_recent.widthAnchor constraintEqualToConstant:310].active=YES;
    auto content=stack(@[heading,subtitle,columns]);
    content.spacing=18;
    content.translatesAutoresizingMaskIntoConstraints=NO;
    [_start addSubview:content];
    [NSLayoutConstraint activateConstraints:@[
        [content.centerXAnchor constraintEqualToAnchor:_start.centerXAnchor],
        [content.centerYAnchor constraintEqualToAnchor:_start.centerYAnchor constant:-20]]];
    _window.title=@"C-Novel Engine";
    _window.contentView=_start;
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

- (void)openRecent:(NSButton*)sender { [self openProject:sender.identifier]; }

- (void)chooseProject:(id)sender {
    (void)sender;
    auto panel=[NSOpenPanel openPanel];
    panel.canChooseDirectories=YES;
    panel.canChooseFiles=YES;
    panel.allowsMultipleSelection=NO;
    panel.message=@"Выберите project.cnproj или папку проекта.";
    const auto folder=projectsDirectory();
    if (fs::is_directory(folder)) panel.directoryURL=[NSURL fileURLWithPath:ns(folder.string()) isDirectory:YES];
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
    const auto defaultFolder=projectsDirectory();
    std::error_code folderError;
    fs::create_directories(defaultFolder,folderError);
    if (!folderError) folder.directoryURL=[NSURL fileURLWithPath:ns(defaultFolder.string()) isDirectory:YES];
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
        auto defaults=[NSUserDefaults standardUserDefaults];
        NSMutableArray<NSString*>* recents=[[defaults arrayForKey:@"recent-projects"] mutableCopy] ?: [NSMutableArray array];
        auto location=ns(_project->manifest.string());
        [recents removeObject:location];
        [recents insertObject:location atIndex:0];
        while(recents.count>12) [recents removeLastObject];
        [defaults setObject:recents forKey:@"recent-projects"];
        [self buildEditor];
        [self openScene:_project->startupScene()];
        [self writeState:YES];
    } catch (const std::exception& error) { [self error:error]; }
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
    _window.title=[@"C-Novel Engine — " stringByAppendingString:ns(_project->name())];
    _projectTitle=label(ns(_project->name()),15,YES);
    _status=label(@"",11);
    _status.textColor=NSColor.secondaryLabelColor;
    auto toolbar=stack(@[_projectTitle,button(@"Играть",self,@selector(playProject:)),
        button(@"Играть отсюда",self,@selector(playScene:)),button(@"Стоп",self,@selector(stop:)),
        button(@"Собрать…",self,@selector(build:))],NSUserInterfaceLayoutOrientationHorizontal);
    auto split=[NSSplitView new];
    split.vertical=NO;
    split.dividerStyle=NSSplitViewDividerStyleThin;
    split.delegate=self;
    auto top=[NSSplitView new];
    top.vertical=YES;
    top.dividerStyle=NSSplitViewDividerStyleThin;
    top.delegate=self;
    auto left=[NSView new], center=[NSView new], right=[NSView new], bottom=[NSView new];
    for (NSView* item : @[left,center,right]) [top addArrangedSubview:item];
    [split addArrangedSubview:top];
    [split addArrangedSubview:bottom];

    _tree=[NSOutlineView new];
    NSTableColumn* hierarchy=[[NSTableColumn alloc] initWithIdentifier:@"tree"];
    [_tree addTableColumn:hierarchy];
    _tree.outlineTableColumn=hierarchy;
    _tree.headerView=nil;
    _tree.rowHeight=25;
    _tree.columnAutoresizingStyle=NSTableViewLastColumnOnlyAutoresizingStyle;
    _tree.dataSource=self;
    _tree.delegate=self;
    auto treeHeader=stack(@[label(@"Иерархия",13,YES),button(@"+",self,@selector(addMenu:))],NSUserInterfaceLayoutOrientationHorizontal);
    [self panel:left header:treeHeader body:scroll(_tree)];

    auto tabHeader=[NSView new];
    [tabHeader.heightAnchor constraintEqualToConstant:29].active=YES;
    _tabs=[CNSceneTabs new];
    _tabs.wantsLayer=YES;
    __weak CNStudio* weakStudio=self;
    _tabs.onAction=^(NSInteger index,BOOL close){[weakStudio tabAt:index close:close];};
    auto viewport=[NSView new];
    _map=[[CNMapView alloc] initWithFrame:NSZeroRect];
    __weak CNStudio* weakSelf=self;
    _map.onSelect=^(NSString* idName){[weakSelf select:cpp(idName)];};
    _map.onPaint=^(NSInteger x,NSInteger y,BOOL erase){[weakSelf paintX:x y:y erase:erase];};
    pin(viewport,_map);
    _description=[NSTextView new];
    _description.editable=NO;
    _description.font=[NSFont monospacedSystemFontOfSize:13 weight:NSFontWeightRegular];
    _description.textContainerInset=NSMakeSize(18,18);
    _previewText=scroll(_description);
    pin(viewport,_previewText);
    [self panel:center header:tabHeader body:viewport];
    [tabHeader.trailingAnchor constraintEqualToAnchor:center.trailingAnchor constant:-8].active=YES;

    _inspector=stack(@[]);
    _inspector.spacing=7;
    auto inspection=[NSView new];
    _inspector.translatesAutoresizingMaskIntoConstraints=NO;
    [inspection addSubview:_inspector];
    [NSLayoutConstraint activateConstraints:@[
        [_inspector.leadingAnchor constraintEqualToAnchor:inspection.leadingAnchor constant:11],
        [_inspector.trailingAnchor constraintEqualToAnchor:inspection.trailingAnchor constant:-11],
        [_inspector.topAnchor constraintEqualToAnchor:inspection.topAnchor constant:10]]];
    [self panel:right header:label(@"Инспектор",13,YES) body:inspection];

    auto lowerTabs=[NSView new];
    _assetTab=button(@"Ассеты",self,@selector(showAssets:));
    _consoleTab=button(@"Консоль",self,@selector(showConsole:));
    auto lowerHeader=stack(@[_assetTab,_consoleTab],NSUserInterfaceLayoutOrientationHorizontal);
    _assetPanel=[self assetView];
    _console=[NSTextView new];
    _console.editable=NO;
    _console.font=[NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    _consolePanel=scroll(_console);
    pin(lowerTabs,_assetPanel);
    pin(lowerTabs,_consolePanel);
    [self panel:bottom header:lowerHeader body:lowerTabs];
    [self showAssets:nil];

    for (NSView* view in @[toolbar,split,_status]) { view.translatesAutoresizingMaskIntoConstraints=NO; [_editor addSubview:view]; }
    _tabs.translatesAutoresizingMaskIntoConstraints=NO;
    [_editor addSubview:_tabs positioned:NSWindowAbove relativeTo:split];
    [NSLayoutConstraint activateConstraints:@[
        [_tabs.leadingAnchor constraintEqualToAnchor:tabHeader.leadingAnchor],
        [_tabs.trailingAnchor constraintEqualToAnchor:tabHeader.trailingAnchor],
        [_tabs.topAnchor constraintEqualToAnchor:tabHeader.topAnchor],
        [_tabs.bottomAnchor constraintEqualToAnchor:tabHeader.bottomAnchor],
        [toolbar.leadingAnchor constraintEqualToAnchor:_editor.leadingAnchor constant:10],
        [toolbar.topAnchor constraintEqualToAnchor:_editor.topAnchor constant:6],
        [toolbar.trailingAnchor constraintLessThanOrEqualToAnchor:_editor.trailingAnchor constant:-10],
        [split.leadingAnchor constraintEqualToAnchor:_editor.leadingAnchor],
        [split.trailingAnchor constraintEqualToAnchor:_editor.trailingAnchor],
        [split.topAnchor constraintEqualToAnchor:toolbar.bottomAnchor constant:7],
        [_status.leadingAnchor constraintEqualToAnchor:_editor.leadingAnchor constant:10],
        [_status.trailingAnchor constraintEqualToAnchor:_editor.trailingAnchor constant:-10],
        [_status.bottomAnchor constraintEqualToAnchor:_editor.bottomAnchor constant:-7],
        [split.bottomAnchor constraintEqualToAnchor:_status.topAnchor constant:-6]]];
    [_editor layoutSubtreeIfNeeded];
    [top setPosition:216 ofDividerAtIndex:0];
    [top setPosition:top.bounds.size.width-254 ofDividerAtIndex:1];
    [split setPosition:split.bounds.size.height-247 ofDividerAtIndex:0];
    [self loadAssets];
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
    auto files=[NSView new];
    _search=[[NSSearchField alloc] initWithFrame:NSZeroRect];
    _search.placeholderString=@"Поиск ассетов";
    _search.target=self;
    _search.action=@selector(filterAssets:);
    _search.sendsSearchStringImmediately=YES;
    [_search.widthAnchor constraintGreaterThanOrEqualToConstant:250].active=YES;
    [self panel:files header:_search body:scroll(_assets)];
    [panes addArrangedSubview:scroll(_folders)];
    [panes addArrangedSubview:files];
    pin(view,panes);
    dispatch_async(dispatch_get_main_queue(),^{[panes setPosition:204 ofDividerAtIndex:0];});
    return view;
}

- (void)loadAssets {
    _folder="Assets";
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
            if (!needle.length || [filename localizedCaseInsensitiveContainsString:needle])
                [entries addObject:ns(entry.path().lexically_relative(root).generic_string())];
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
    return tableView==_folders?_folderEntries.count:_assetEntries.count;
}
- (NSView*)tableView:(NSTableView*)view viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    (void)column;
    auto entries=view==_folders?_folderEntries:_assetEntries;
    if (row<0 || row>=static_cast<NSInteger>(entries.count)) return nil;
    const auto file=entries[row];
    auto title=file.lastPathComponent;
    if (view==_folders) {
        const auto depth=file.pathComponents.count;
        auto indentation=[@"" stringByPaddingToLength:(depth-1)*3 withString:@" " startingAtIndex:0];
        title=[indentation stringByAppendingString:row?file.lastPathComponent:@"▾  Assets"];
    }
    auto field=label(title);
    field.toolTip=file;
    return field;
}
- (void)tableViewSelectionDidChange:(NSNotification*)notification {
    NSTableView* tableView=notification.object;
    if (tableView==_folders && _folders.selectedRow>=0) {
        _folder=cpp(_folderEntries[_folders.selectedRow]);
        _search.stringValue=@"";
        [self filterAssets:nil];
    } else if (tableView==_assets && _assets.selectedRow>=0) {
        [self clearInspector];
        [self field:label(_assetEntries[_assets.selectedRow].lastPathComponent,15,YES)];
        [self field:label(_assetEntries[_assets.selectedRow],11)];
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
        if (fs::path(file).extension()==".tmj" && _project->locked()) { [self launchMap:_project->asset(file)]; return; }
        [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:ns(_project->asset(file).string())]];
    } catch (const std::exception& error) { [self error:error]; }
}

- (cn::Document*)document {
    const auto it=_documents.find(_active);
    return it==_documents.end()?nullptr:it->second.get();
}

- (void)openScene:(const std::string&)idName {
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
    _active=idName;
    [self refresh];
}

- (void)tabAt:(NSInteger)index close:(BOOL)close {
    if (index<0 || index>=static_cast<NSInteger>(_order.size())) return;
    const auto idName=_order[index];
    if (close) [self closeDocument:idName];
    else [self openScene:idName];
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
        if (choice==NSAlertFirstButtonReturn) document.save();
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
    if (_active==id) _active=_order.empty()?std::string{}:_order.back();
    [self refresh];
}

- (CNItem*)item:(const Json&)node {
    auto item=[CNItem new];
    item.key=ns(node.at("id"));
    item.name=ns(node.value("name",node.at("id").get<std::string>()));
    item.type=ns(node.value("type",std::string{}));
    item.enabled=node.value("enabled",true);
    NSMutableArray<CNItem*>* children=[NSMutableArray array];
    for (const auto& child : node.value("children",Json::array())) [children addObject:[self item:child]];
    item.children=children;
    return item;
}
- (void)refresh {
    if (!_project || !_editor) return;
    NSMutableArray<NSString*>* titles=[NSMutableArray array];
    NSInteger active=-1;
    for (const auto& idName : _order) {
        auto title=ns(_documents.at(idName)->path.filename().string());
        if (_documents.at(idName)->dirty()) title=[title stringByAppendingString:@" •"];
        if (idName==_active) active=titles.count;
        [titles addObject:title];
    }
    _tabs.titles=titles;
    _tabs.selectedIndex=active;
    [_tabs setNeedsDisplay:YES];
    auto doc=[self document];
    NSMutableSet<NSString*>* open=[NSMutableSet set];
    CNItem* oldRoot=_treeRoot;
    for (NSInteger row=0; row<_tree.numberOfRows; ++row) {
        CNItem* item=[_tree itemAtRow:row];
        if ([_tree isItemExpanded:item]) [open addObject:item.key];
    }
    _refreshing=YES;
    _treeRoot=doc?[self item:{{"id","scene"},{"name",doc->path.filename().string()},{"children",doc->data.at("objects")}}]:nil;
    [_tree reloadData];
    if (_treeRoot) {
        [_tree expandItem:_treeRoot];
        for (CNItem* item in _treeRoot.children) if (!oldRoot || [open containsObject:item.key]) [_tree expandItem:item];
        [self reveal:doc->selected];
    }
    _refreshing=NO;
    [self updateInspector];
    [self updateCanvas];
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
    if (_refreshing || _tree.selectedRow<0) return;
    auto item=(CNItem*)[_tree itemAtRow:_tree.selectedRow];
    auto doc=[self document];
    if (!doc) return;
    doc->selected=cpp(item.key);
    [self updateInspector];
    [self updateCanvas];
    [self writeState:YES];
}

- (BOOL)revealItem:(CNItem*)item key:(NSString*)key parents:(NSArray<CNItem*>*)parents {
    if ([item.key isEqualToString:key]) {
        for (CNItem* parent in parents) [_tree expandItem:parent];
        const auto row=[_tree rowForItem:item];
        if (row>=0) { [_tree selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO]; [_tree scrollRowToVisible:row]; }
        return YES;
    }
    for (CNItem* child in item.children)
        if ([self revealItem:child key:key parents:[parents arrayByAddingObject:item]]) return YES;
    return NO;
}
- (void)reveal:(const std::string&)idName { if (_treeRoot) [self revealItem:_treeRoot key:ns(idName) parents:@[]]; }
- (void)select:(const std::string&)idName {
    auto doc=[self document];
    if (!doc || (idName!="scene" && !cn::findNode(doc->data.at("objects"),idName))) return;
    doc->selected=idName;
    _refreshing=YES;
    [self reveal:idName];
    _refreshing=NO;
    [self updateInspector];
    [self updateCanvas];
    [self writeState:YES];
}

- (void)clearInspector {
    for (NSView* view in [_inspector.arrangedSubviews copy]) { [_inspector removeArrangedSubview:view]; [view removeFromSuperview]; }
    _nameField=_assetField=_layoutField=_xField=_yField=_widthField=_heightField=nil;
    _enabled=_editorVisible=_editorLocked=nil;
}
- (void)field:(NSView*)view {
    [_inspector addArrangedSubview:view];
    [view.widthAnchor constraintEqualToAnchor:_inspector.widthAnchor].active=YES;
}
- (NSTextField*)entry:(NSString*)name value:(NSString*)value {
    [self field:label(name,11)];
    auto field=[NSTextField textFieldWithString:value];
    field.lineBreakMode=NSLineBreakByTruncatingMiddle;
    [self field:field];
    return field;
}
- (void)updateInspector {
    [self clearInspector];
    auto doc=[self document];
    if (!doc) { [self field:label(@"Откройте сцену",13,YES)]; return; }
    const auto* node=doc->selected=="scene"?&doc->data:cn::findNode(doc->data.at("objects"),doc->selected);
    if (!node) return;
    const auto root=doc->selected=="scene";
    [self field:label(ns(node->value("type",std::string("Сцена"))),15,YES)];
    _nameField=[self entry:@"Название" value:ns(node->value("name",std::string{}))];
    if (!root) {
        _enabled=[NSButton checkboxWithTitle:@"Активно в игре" target:self action:@selector(apply:)];
        _enabled.state=node->value("enabled",true)?NSControlStateValueOn:NSControlStateValueOff;
        [self field:_enabled];
        const auto type=node->at("type").get<std::string>();
        if (node->contains("x")) {
            _editorVisible=[NSButton checkboxWithTitle:@"Виден на холсте" target:self action:@selector(editorFlags:)];
            _editorVisible.state=doc->editorHidden.contains(doc->selected)?NSControlStateValueOff:NSControlStateValueOn;
            [self field:_editorVisible];
            _editorLocked=[NSButton checkboxWithTitle:@"Блокировать выбор на холсте" target:self action:@selector(editorFlags:)];
            _editorLocked.state=doc->editorLocked.contains(doc->selected)?NSControlStateValueOn:NSControlStateValueOff;
            [self field:_editorLocked];
        }
        if (node->contains("asset") || type=="Map2D" || type=="Interface" || type=="VisualNovel")
            _assetField=[self entry:@"Путь к ассету" value:ns(node->value("asset",std::string{}))];
        if (type=="Interface" && !node->value("asset",std::string{}).empty())
            [self field:button(@"События кнопок…",self,@selector(buttonEvents:))];
        if (type=="VisualNovel") _layoutField=[self entry:@"Вёрстка" value:ns(node->value("layout",std::string{}))];
        if (node->contains("x") || type=="Camera" || type=="Player" || type=="Furniture" || type=="Light" || type=="Trigger") {
            _xField=[self entry:@"X" value:ns(std::to_string(node->value("x",0)))];
            _yField=[self entry:@"Y" value:ns(std::to_string(node->value("y",0)))];
        }
        if (type=="Camera" || type=="Furniture" || type=="Trigger") {
            _widthField=[self entry:@"Ширина" value:ns(std::to_string(node->value("width",type=="Camera"?480:16)))];
            _heightField=[self entry:@"Высота" value:ns(std::to_string(node->value("height",type=="Camera"?270:16)))];
        }
    } else {
        [self field:label(ns(doc->path.filename().string()),11)];
    }
    [self field:button(@"Применить",self,@selector(apply:))];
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
- (void)apply:(id)sender {
    (void)sender;
    auto doc=[self document];
    if (!doc) return;
    try {
        const auto idName=doc->selected;
        doc->change([&](Json& data) {
            auto* node=idName=="scene"?&data:cn::findNode(data.at("objects"),idName);
            if (!node) return;
            if (_nameField.stringValue.length) (*node)["name"]=cpp(_nameField.stringValue);
            if (_enabled) (*node)["enabled"]=_enabled.state==NSControlStateValueOn;
            for (const auto& [field,key] : std::initializer_list<std::pair<NSTextField*,const char*>>{
                {_assetField,"asset"},{_layoutField,"layout"}}) {
                if (!field) continue;
                const auto filename=cpp(field.stringValue);
                if (!filename.empty()) _project->asset(filename);
                (*node)[key]=filename;
            }
            if (_xField) { (*node)["x"]=_xField.integerValue; (*node)["y"]=_yField.integerValue; }
            if (_widthField) {
                if (_widthField.integerValue<1 || _heightField.integerValue<1) throw std::runtime_error("Размер должен быть положительным");
                (*node)["width"]=_widthField.integerValue;
                (*node)["height"]=_heightField.integerValue;
            }
        });
        [self refresh];
    } catch(const std::exception& error) { [self error:error]; }
}

- (void)buttonEvents:(id)sender {
    (void)sender;
    const auto doc=[self document];
    if (!doc) return;
    try {
        const auto* node=cn::findNode(doc->data.at("objects"),doc->selected);
        if (!node || node->at("type")!="Interface") return;
        const auto file=_project->asset(node->at("asset"));
        const auto buttons=cn::interfaceButtons(file);
        if (buttons.empty()) { [self report:@"В разметке этого интерфейса нет кнопок с ID"]; return; }
        auto prompt=[NSAlert new];
        prompt.messageText=@"Событие кнопки";
        auto names=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
        for (const auto& item:buttons) [names addItemWithTitle:ns(item.text.empty()?item.id:item.text+" ["+item.id+"]")];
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
        const std::vector<std::string> keys{"","new_game","load_scene","quit","command","start_novel"};
        [actions addItemsWithTitles:@[@"Без действия",@"Начать новую игру",@"Загрузить сцену",@"Выйти из игры",@"Команда game.start",@"Запустить новеллу"]];
        const auto split=current.find(' ');
        const auto kind=current.substr(0,split);
        const auto active=std::find(keys.begin(),keys.end(),kind);
        if (active!=keys.end()) [actions selectItemAtIndex:std::distance(keys.begin(),active)];
        auto scenes=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
        for (const auto& [id,unused]:_project->data.at("scenes").items()) { (void)unused; [scenes addItemWithTitle:ns(id)]; }
        const auto parameter=split==std::string::npos?std::string{}:current.substr(split+1);
        [scenes selectItemWithTitle:ns(kind=="command" && parameter.starts_with("game.start ")?parameter.substr(11):parameter)];
        auto novel=[NSTextField textFieldWithString:kind=="start_novel"?ns(parameter):@"dialogue"];
        auto form=stack(@[label(@"Действие"),actions,label(@"Целевая сцена для перехода"),scenes,label(@"ID для действия «Запустить новеллу»"),novel]);
        [form.widthAnchor constraintEqualToConstant:385].active=YES;
        [novel.widthAnchor constraintGreaterThanOrEqualToConstant:180].active=YES;
        action.accessoryView=form;
        [action addButtonWithTitle:@"Сохранить"];
        [action addButtonWithTitle:@"Отмена"];
        if ([action runModal]!=NSAlertFirstButtonReturn) return;
        auto binding=keys[actions.indexOfSelectedItem];
        if (binding=="new_game" || binding=="load_scene") binding+=" "+cpp(scenes.titleOfSelectedItem);
        if (binding=="command") binding+=" game.start "+cpp(scenes.titleOfSelectedItem);
        if (binding=="start_novel") {
            if (!novel.stringValue.length) throw std::runtime_error("Укажите ID объекта новеллы");
            binding+=" "+cpp(novel.stringValue);
        }
        cn::setInterfaceAction(file,idName,event,binding);
        [self updateCanvas];
        [self report:@"Действие кнопки сохранено в ассете"];
    } catch (const std::exception& error) { [self error:error]; }
}

- (void)updateCanvas {
    auto doc=[self document];
    const auto* node=doc?cn::findNode(doc->data.at("objects"),doc->selected):nullptr;
    const auto type=node?node->value("type",std::string{}):std::string{};
    const auto hasMap=doc && std::any_of(doc->data.at("objects").begin(),doc->data.at("objects").end(),
                    [](const auto& item){return item.at("type")=="Map2D" && item.value("enabled",true);});
    const auto displayMap=hasMap && type!="Interface" && type!="VisualNovel";
    _map.hidden=!displayMap;
    _previewText.hidden=displayMap;
    if (displayMap) {
        try { [_map showProject:*_project document:*doc]; }
        catch (const std::exception& error) {
            _map.hidden=YES;
            _previewText.hidden=NO;
            _description.string=ns(error.what());
            [self report:_description.string];
        }
        return;
    }
    if (!doc) { _description.string=@"Откройте сцену двойным щелчком в «Ассетах»."; return; }
    std::string output;
    if (node && node->contains("asset")) {
        try {
            output=cn::readText(_project->asset(node->at("asset")));
            if (output.size()>30000) output.resize(30000);
        } catch(const std::exception& error) { output=error.what(); }
    } else {
        output=doc->data.dump(2);
    }
    _description.string=ns(output);
}

- (void)addMenu:(id)sender {
    if (![self document]) return;
    if (![sender isKindOfClass:NSButton.class]) {
        auto form=[NSAlert new];
        form.messageText=@"Добавить объект сцены";
        auto types=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(0,0,260,26)];
        [types addItemsWithTitles:@[@"2D-карта",@"Интерфейс",@"Визуальная новелла",@"Группа"]];
        form.accessoryView=types;
        [form addButtonWithTitle:@"Добавить"];
        [form addButtonWithTitle:@"Отмена"];
        if ([form runModal]==NSAlertFirstButtonReturn)
            [self addObject:cpp(@[@"Map2D",@"Interface",@"VisualNovel",@"Group"][types.indexOfSelectedItem]) name:@""];
        return;
    }
    auto menu=[NSMenu new];
    for (NSArray* pair in @[@[@"2D-карта",@"Map2D"],@[@"Интерфейс",@"Interface"],@[@"Визуальная новелла",@"VisualNovel"],@[@"Группа",@"Group"]]) {
        auto item=[[NSMenuItem alloc] initWithTitle:pair[0] action:@selector(addFromMenu:) keyEquivalent:@""];
        item.target=self;
        item.representedObject=pair[1];
        [menu addItem:item];
    }
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0,NSHeight([sender bounds])+1) inView:sender];
}
- (void)addFromMenu:(NSMenuItem*)item { [self addObject:cpp(item.representedObject) name:item.title]; }
- (std::string)addObject:(const std::string&)type name:(NSString*)name {
    auto doc=[self document];
    if (!doc || (type!="Map2D" && type!="Interface" && type!="VisualNovel" && type!="Group"))
        throw std::runtime_error("Choose a supported scene object type");
    const auto key=cpp(NSUUID.UUID.UUIDString.lowercaseString);
    doc->change([&](Json& data) {data.at("objects").push_back({
        {"id",key},{"name",name.length?cpp(name):type},{"type",type},{"enabled",true},{"children",Json::array()}});});
    doc->selected=key;
    [self refresh];
    return key;
}

- (void)paintMode:(id)sender {
    (void)sender;
    if (!_project || _project->locked() || _map.hidden) return;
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
- (void)undo:(id)sender { (void)sender; if (auto doc=[self document]; doc && doc->undo()) { doc->selected="scene"; [self refresh]; } }
- (void)redo:(id)sender { (void)sender; if (auto doc=[self document]; doc && doc->redo()) [self refresh]; }
- (void)save:(id)sender {
    (void)sender;
    if (auto doc=[self document]) {
        try { doc->save(); [self removeDraft:*doc]; [self refresh]; [self report:@"Сцена сохранена"]; }
        catch(const std::exception& error) { [self error:error]; }
    }
}
- (void)removeDraft:(const cn::Document&)doc {
    if (!_project) return;
    std::error_code error;
    fs::remove(_project->root()/".cnovels"/"Recovery"/doc.path.filename(),error);
    _drafts.erase(doc.path.string());
}
- (void)showAssets:(id)sender { (void)sender; [self showBottomConsole:NO]; }
- (void)showConsole:(id)sender { (void)sender; [self showBottomConsole:YES]; }
- (void)showBottomConsole:(BOOL)console {
    _assetPanel.hidden=console;
    _consolePanel.hidden=!console;
    const auto selected=[NSColor colorWithSRGBRed:.50 green:.31 blue:.20 alpha:1].CGColor;
    const auto idle=[NSColor colorWithSRGBRed:.20 green:.18 blue:.21 alpha:1].CGColor;
    _assetTab.layer.backgroundColor=console?idle:selected;
    _consoleTab.layer.backgroundColor=console?selected:idle;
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
    const auto engine=[self engineRoot];
    if (engine.empty()) { [self report:@"Не найдены исходники движка рядом с установленной Studio"]; return; }
    auto alert=[NSAlert new];
    alert.messageText=@"Build Project";
    alert.informativeText=@"Для Windows и Linux запустите тот же профиль на машине целевой платформы.";
    auto platform=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    [platform addItemsWithTitles:@[@"macOS",@"Windows",@"Linux"]];
    auto config=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    [config addItemsWithTitles:@[@"Release",@"Debug"]];
    auto version=[NSTextField textFieldWithString:@"0.1.0"];
    auto form=stack(@[label(@"Платформа"),platform,label(@"Конфигурация"),config,label(@"Версия"),version]);
    [form.widthAnchor constraintEqualToConstant:325].active=YES;
    [version.widthAnchor constraintEqualToConstant:130].active=YES;
    alert.accessoryView=form;
    [alert addButtonWithTitle:@"Собрать"];
    [alert addButtonWithTitle:@"Отмена"];
    if ([alert runModal]!=NSAlertFirstButtonReturn) return;
    const auto target=platform.titleOfSelectedItem.lowercaseString;
    if (![target isEqualToString:@"macos"]) {
        [self showConsole:nil];
        [self report:[NSString stringWithFormat:@"Профиль %@ выбран. Запустите Tools/cnovels build --platform %@ на соответствующей машине.",target,target]];
        return;
    }
    try {
        for (const auto& [idName,doc]:_documents) { (void)idName; doc->save(); [self removeDraft:*doc]; }
        [self refresh];
        _build=[self launch:"/usr/bin/python3"
            args:@[ns((engine/"Tools"/"cnovels").string()),@"build",ns(_project->manifest.string()),@"--platform",target,
                    @"--config",config.titleOfSelectedItem,@"--version",version.stringValue]
            log:_project->root()/".cnovels"/"build-result.json"
            environment:@{@"PATH":@"/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin"}];
        [self showConsole:nil];
        [self report:@"Сборка запущена"];
    } catch(const std::exception& error){[self error:error];}
}
- (void)help:(id)sender {
    (void)sender;
    auto alert=[NSAlert new];
    alert.messageText=@"C-Novel Engine";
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
    const auto doc=[self document];
    return {{"schema",1},{"running",static_cast<bool>(running)},{"pid",NSProcessInfo.processInfo.processIdentifier},
            {"project",_project?_project->manifest.string():""},{"scene",_active},
            {"selection",doc?doc->selected:""},{"documents",docs},{"gameRunning",static_cast<bool>(_game.running)},
            {"gamePID",_game.running?_game.processIdentifier:0},{"buildRunning",static_cast<bool>(_build.running)},
            {"mapView",_map?[_map viewState]:Json::object()},
            {"tabsFrame",{_tabs.frame.origin.x,_tabs.frame.origin.y,_tabs.frame.size.width,_tabs.frame.size.height}},
            {"tabsCount",_tabs.titles.count},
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
        } else if (action=="save") { doc->save(); [self removeDraft:*doc]; [self refresh]; }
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
