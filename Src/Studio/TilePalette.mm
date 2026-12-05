#import <AppKit/AppKit.h>
#import "Studio/Appearance.hpp"
#include "Studio/TilePalette.hpp"

#include <algorithm>
#include <set>

namespace {
NSString* string(const std::string& value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
}

const char* role(const std::string& layer) {
    if (layer == "floor" || layer == "walls") return layer.c_str();
    return "decor";
}

NSString* label(const std::string& layer) {
    if (layer == "floor") return @"Пол и земля";
    if (layer == "walls") return @"Стены";
    if (layer == "carpets") return @"Ковры";
    if (layer == "props_back") return @"Декор за персонажем";
    if (layer == "props_front") return @"Декор перед персонажем";
    if (layer == "overhead") return @"Верхний декор";
    return string(layer);
}

struct PaletteAtlas {
    const cn::TileAtlas* atlas;
    std::string name;
    std::vector<std::uint32_t> tiles;
};
}

@implementation CNTilePalette {
    cn::Map2D _map;
    std::vector<const cn::TileLayer*> _layers;
    std::map<cn::fs::path, cn::Json> _catalog;
    std::vector<PaletteAtlas> _choices;
    NSPopUpButton* _layer;
    NSPopUpButton* _atlas;
    NSScrollView* _scroll;

    NSButton* _selectedTile;
    std::uint32_t _selected;
}

- (instancetype)initWithProject:(const cn::Project&)project map:(cn::Map2D)map {
    if (!(self = [super init])) return nil;
    _map = std::move(map);
    for (const auto* group : {&_map.back, &_map.front})
        for (const auto& layer : *group) _layers.push_back(&layer);
    if (const auto path = project.data.value("tileCatalog", std::string{}); !path.empty()) {
        const auto catalog = cn::readJson(project.asset(path));
        for (const auto& entry : catalog.at("tilesets"))
            _catalog.emplace(project.asset(entry.at("asset")).lexically_normal(), entry);
    }
    [self buildView];
    return self;
}

- (void)selectTile:(NSButton*)sender {
    _selectedTile.state = NSControlStateValueOff;
    _selectedTile = sender;
    _selectedTile.state = NSControlStateValueOn;
    _selected = static_cast<std::uint32_t>(sender.tag);
    if (self.onBrush) self.onBrush(string(_layers.at(_layer.indexOfSelectedItem)->name),_selected);
}

- (void)atlasChanged:(id)sender {
    (void)sender;
    _selected = 0;
    _selectedTile = nil;
    if (self.onBrush) self.onBrush(nil,0);
    constexpr int columns = 10, step = 38;
    const auto index = _atlas.indexOfSelectedItem;
    const auto entry = index < 0 || _choices.empty() ? nullptr : &_choices.at(index);
    const auto count = entry ? int(entry->tiles.size()) : 0;
    const auto height = std::max(210, ((count + columns - 1) / columns) * step + 12);
    auto grid = [[NSView alloc] initWithFrame:NSMakeRect(0,0,columns * step,height)];
    _scroll.documentView = grid;
    [_scroll.contentView scrollToPoint:NSMakePoint(0,height - _scroll.contentView.bounds.size.height)];
    [_scroll reflectScrolledClipView:_scroll.contentView];
    if (!entry) return;
    const auto& atlas = *entry->atlas;
    auto image = [[NSImage alloc] initWithContentsOfFile:string(atlas.image.string())];
    const auto bitmap = [image CGImageForProposedRect:nullptr context:nil hints:nil];
    if (!bitmap) return;
    for (int i = 0; i < count; ++i) {
        const auto tile = entry->tiles[i] - atlas.first;
        const auto x = atlas.margin + (tile % atlas.columns) * (atlas.width + atlas.spacing);
        const auto y = atlas.margin + (tile / atlas.columns) * (atlas.height + atlas.spacing);
        const auto piece = CGImageCreateWithImageInRect(bitmap, CGRectMake(x,y,atlas.width,atlas.height));
        if (!piece) continue;
        auto button = [[NSButton alloc] initWithFrame:NSMakeRect((i%columns)*step+2,height-(i/columns+1)*step,34,32)];
        button.buttonType = NSButtonTypePushOnPushOff;
        button.bezelStyle = NSBezelStyleSmallSquare;
        button.image = [[NSImage alloc] initWithCGImage:piece size:NSMakeSize(atlas.width,atlas.height)];
        CGImageRelease(piece);
        button.imagePosition = NSImageOnly;
        button.tag = entry->tiles[i];
        button.toolTip = [NSString stringWithFormat:@"%@ · #%u", string(entry->name), tile];
        [button setAccessibilityLabel:button.toolTip];
        button.target = self;
        button.action = @selector(selectTile:);
        [grid addSubview:button];
    }
}

- (void)layerChanged:(id)sender {
    (void)sender;
    const auto& layer = *_layers.at(_layer.indexOfSelectedItem);
    _choices.clear();
    [_atlas removeAllItems];
    for (const auto& atlas : _map.atlases) {
        if (atlas.width != _map.tileWidth || atlas.height != _map.tileHeight) continue;
        std::set<std::uint32_t> tiles;
        auto name = atlas.definition.stem().string();
        if (const auto item = _catalog.find(atlas.definition); item != _catalog.end()) {
            name = item->second.at("name");
            const auto& roles = item->second.at("roles");
            if (const auto list = roles.find(role(layer.name)); list != roles.end()) {
                for (const auto& value : *list) {
                    const auto id = value.get<int>();
                    if (id >= 0 && id < atlas.count) tiles.insert(atlas.first + id);
                }
            }
        }
        for (auto raw : layer.cells) {
            const auto id = raw & 0x0FFFFFFFu;
            if (id >= atlas.first && id - atlas.first < std::uint32_t(atlas.count)) tiles.insert(id);
        }
        if (!tiles.empty()) _choices.push_back({&atlas,std::move(name),{tiles.begin(),tiles.end()}});
    }
    std::sort(_choices.begin(),_choices.end(),[](const auto& a, const auto& b){return a.name < b.name;});
    for (const auto& entry : _choices) [_atlas.menu addItem:[[NSMenuItem alloc] initWithTitle:string(entry.name) action:nil keyEquivalent:@""]];
    if (_choices.empty()) {
        [_atlas addItemWithTitle:@"Нет тайлов для слоя"];
        _atlas.enabled = NO;
    } else {
        _atlas.enabled = YES;
        [_atlas selectItemAtIndex:0];
    }
    [self atlasChanged:nil];
}

- (void)selectObjects:(id)sender {
    (void)sender;
    _selectedTile.state=NSControlStateValueOff;
    _selectedTile=nil;
    _selected=0;
    if (self.onBrush) self.onBrush(nil,0);
}

- (void)buildView {
    _view=[NSView new];
    if (_layers.empty()) return;
    _layer=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    cn::studio::trackFont(_layer);
    [_layer setAccessibilityLabel:@"Слой карты"];
    for (const auto* layer : _layers)
        [_layer.menu addItem:[[NSMenuItem alloc] initWithTitle:label(layer->name) action:nil keyEquivalent:@""]];
    const auto floor = std::find_if(_layers.begin(),_layers.end(),[](const auto* layer){return layer->name=="floor";});
    [_layer selectItemAtIndex:floor == _layers.end() ? 0 : floor - _layers.begin()];
    _layer.target=self;
    _layer.action=@selector(layerChanged:);
    _atlas=[[NSPopUpButton alloc] initWithFrame:NSZeroRect];
    cn::studio::trackFont(_atlas);
    [_atlas setAccessibilityLabel:@"Набор тайлов"];
    _atlas.target=self;
    _atlas.action=@selector(atlasChanged:);
    auto select=[NSButton buttonWithTitle:@"Выбор объектов" target:self action:@selector(selectObjects:)];
    cn::studio::trackFont(select);
    auto controls=[NSStackView stackViewWithViews:@[_layer,_atlas,select]];
    controls.distribution=NSStackViewDistributionFill;
    controls.orientation=NSUserInterfaceLayoutOrientationHorizontal;
    _scroll=[NSScrollView new];
    _scroll.hasVerticalScroller=YES;
    _scroll.hasHorizontalScroller=YES;
    _scroll.autohidesScrollers=YES;
    _scroll.backgroundColor=cn::studio::color(cn::studio::Surface::Field);
    for (NSView* view in @[controls,_scroll]) {
        view.translatesAutoresizingMaskIntoConstraints=NO;
        [_view addSubview:view];
    }
    [NSLayoutConstraint activateConstraints:@[
        [controls.leadingAnchor constraintEqualToAnchor:_view.leadingAnchor constant:8],
        [controls.trailingAnchor constraintLessThanOrEqualToAnchor:_view.trailingAnchor constant:-8],
        [controls.topAnchor constraintEqualToAnchor:_view.topAnchor constant:5],
        [_scroll.leadingAnchor constraintEqualToAnchor:_view.leadingAnchor],
        [_scroll.trailingAnchor constraintEqualToAnchor:_view.trailingAnchor],
        [_scroll.topAnchor constraintEqualToAnchor:controls.bottomAnchor constant:5],
        [_scroll.bottomAnchor constraintEqualToAnchor:_view.bottomAnchor]]];
    [self layerChanged:nil];
}
@end
