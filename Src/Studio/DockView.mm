#import "Studio/DockView.hpp"
#import "Studio/Appearance.hpp"

#include <algorithm>
#include <cmath>

namespace {
using cn::studio::Surface;
using cn::studio::color;
CGFloat tabBarHeight() { return cn::studio::rowHeight(32); }
NSFont* tabFont() { return [NSFont systemFontOfSize:cn::studio::textSize(13)]; }
}

@interface CNDockTabs : NSView
@property(copy) NSArray<NSString*>* keys;
@property(copy) NSArray<NSString*>* titles;
@property(copy) NSString* selected;
@property(copy) NSString* focused;
@property(copy) void (^onSelect)(NSString*);
@property(copy) void (^onClose)(NSString*);
@property(copy) void (^onDrag)(NSString*, NSPoint, BOOL);
@property NSInteger dropIndex;
- (NSUInteger)insertionAt:(NSPoint)point;
- (NSArray<NSDictionary*>*)tabFramesInWindow;
- (void)revealSelection;
@end

@implementation CNDockTabs {
    CGFloat _offset;
    NSString* _pressed;
    NSPoint _pressPoint;
    BOOL _pressedClose;
    BOOL _dragging;
}

- (BOOL)isFlipped { return YES; }
- (CGFloat)widthFor:(NSString*)title {
    return std::clamp<CGFloat>([title sizeWithAttributes:@{NSFontAttributeName:tabFont()}].width+44,100,280);
}
- (CGFloat)widthBefore:(NSUInteger)index {
    CGFloat total = 0;
    for (NSUInteger i=0; i<std::min(index,self.titles.count); ++i) total += [self widthFor:self.titles[i]];
    return total;
}
- (void)clampOffset {
    _offset = std::clamp<CGFloat>(_offset, 0, std::max<CGFloat>(0,[self widthBefore:self.titles.count]-NSWidth(self.bounds)));
}
- (void)revealSelection {
    const auto selected = [self.keys indexOfObject:self.selected ?: @""];
    if (selected != NSNotFound && NSWidth(self.bounds) > 0) {
        const auto start = [self widthBefore:selected], end = [self widthBefore:selected+1];
        if (start < _offset) _offset = start;
        else if (end > _offset+NSWidth(self.bounds)) _offset = std::max(start, end-NSWidth(self.bounds));
    }
    [self clampOffset];
    [self setNeedsDisplay:YES];
}
- (void)setFrameSize:(NSSize)size {
    [super setFrameSize:size];
    [self revealSelection];
}
- (NSRect)tabRect:(NSUInteger)index {
    return NSMakeRect([self widthBefore:index]-_offset, 3, [self widthFor:self.titles[index]]-2, tabBarHeight()-5);
}
- (NSUInteger)indexAt:(NSPoint)point {
    for (NSUInteger i=0; i<self.keys.count; ++i) if (NSPointInRect(point,[self tabRect:i])) return i;
    return NSNotFound;
}
- (NSUInteger)insertionAt:(NSPoint)point {
    for (NSUInteger i=0; i<self.keys.count; ++i) if (point.x<NSMidX([self tabRect:i])) return i;
    return self.keys.count;
}
- (NSArray<NSDictionary*>*)tabFramesInWindow {
    auto frames = [NSMutableArray<NSDictionary*> array];
    for (NSUInteger i=0; i<self.keys.count; ++i) {
        const auto visible = NSIntersectionRect([self tabRect:i],self.bounds);
        if (!NSIsEmptyRect(visible)) [frames addObject:@{@"key":self.keys[i],@"frame":[NSValue valueWithRect:[self convertRect:visible toView:nil]]}];
    }
    return frames;
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    [color(Surface::Tabs) setFill];
    NSRectFill(self.bounds);
    NSRectClip(self.bounds);
    auto paragraph = [NSMutableParagraphStyle new];
    paragraph.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary* style = @{NSFontAttributeName:tabFont(),
        NSForegroundColorAttributeName:color(Surface::Text),NSParagraphStyleAttributeName:paragraph};
    const auto lineHeight = [@"Ag" sizeWithAttributes:style].height;
    for (NSUInteger i=0; i<self.keys.count; ++i) {
        const auto rect = [self tabRect:i];
        if (!NSIntersectsRect(rect,self.bounds)) continue;
        const auto selected = [self.keys[i] isEqualToString:self.selected];
        const auto focus = [self.keys[i] isEqualToString:self.focused];
        [color(selected ? Surface::Panel : Surface::Tabs) setFill];
        NSRectFill(rect);
        [color(selected && focus ? Surface::Accent : Surface::Border) setFill];
        NSRectFill(NSMakeRect(NSMinX(rect), NSMinY(rect), NSWidth(rect), selected && focus ? 2 : 1));
        const auto top = std::floor(NSMidY(rect) - lineHeight / 2);
        [self.titles[i] drawInRect:NSMakeRect(NSMinX(rect)+8,top,NSWidth(rect)-33,lineHeight+1) withAttributes:style];
        [@"×" drawAtPoint:NSMakePoint(NSMaxX(rect)-18,top) withAttributes:style];
    }
    if (self.dropIndex >= 0) {
        [color(Surface::Accent) setFill];
        const auto x = std::clamp<CGFloat>([self widthBefore:self.dropIndex]-_offset, 1, std::max<CGFloat>(1,NSWidth(self.bounds)-3));
        NSRectFill(NSMakeRect(x,2,2,tabBarHeight()-4));
    }
}
- (void)mouseDown:(NSEvent*)event {
    _dragging = NO;
    _pressPoint = [self convertPoint:event.locationInWindow fromView:nil];
    const auto index = [self indexAt:_pressPoint];
    _pressed = index == NSNotFound ? nil : self.keys[index];
    _pressedClose = _pressed && _pressPoint.x >= NSMaxX([self tabRect:index])-24;
}
- (void)mouseUp:(NSEvent*)event {
    NSString* key = _pressed;
    _pressed = nil;
    if (!key) return;
    if (_dragging) {
        _dragging = NO;
        if (self.onDrag) self.onDrag(key,event.locationInWindow,YES);
        return;
    }
    const auto point = [self convertPoint:event.locationInWindow fromView:nil];
    const auto index = [self indexAt:point];
    if (index == NSNotFound || ![self.keys[index] isEqualToString:key]) return;
    if (_pressedClose) {
        if (point.x >= NSMaxX([self tabRect:index])-24 && self.onClose) self.onClose(key);
    } else if (self.onSelect) self.onSelect(key);
}
- (void)mouseDragged:(NSEvent*)event {
    if (!_pressed || _pressedClose || !self.onDrag) return;
    const auto point = [self convertPoint:event.locationInWindow fromView:nil];
    if (!_dragging && std::abs(point.x-_pressPoint.x) < 4 && std::abs(point.y-_pressPoint.y) < 4) return;
    _dragging = YES;
    self.onDrag(_pressed,event.locationInWindow,NO);
}
- (void)rightMouseDown:(NSEvent*)event {
    const auto index = [self indexAt:[self convertPoint:event.locationInWindow fromView:nil]];
    if (index == NSNotFound) { [super rightMouseDown:event]; return; }
    auto menu = [NSMenu new];
    auto item = [[NSMenuItem alloc] initWithTitle:@"Закрыть вкладку" action:@selector(closeTab:) keyEquivalent:@""];
    item.target = self;
    item.representedObject = self.keys[index];
    [menu addItem:item];
    [NSMenu popUpContextMenu:menu withEvent:event forView:self];
}
- (void)closeTab:(NSMenuItem*)item { if (self.onClose) self.onClose(item.representedObject); }
- (void)scrollWheel:(NSEvent*)event {
    _offset -= event.scrollingDeltaX != 0 ? event.scrollingDeltaX : event.scrollingDeltaY;
    [self clampOffset];
    [self setNeedsDisplay:YES];
}
@end

@implementation CNDockView {
    CNDockTabs* _tabs;
    NSView* _bodyHost;
    NSView* _current;
    NSTextField* _empty;
    CALayer* _outline;
    NSLayoutConstraint* _barHeight;
}
- (instancetype)initWithFrame:(NSRect)rect {
    if ((self = [super initWithFrame:rect])) {
        self.wantsLayer = YES;
        self.layer.backgroundColor = color(Surface::Panel).CGColor;
        _tabs = [CNDockTabs new];
        _tabs.dropIndex = -1;
        _bodyHost = [NSView new];
        _empty = [NSTextField labelWithString:@"Перетащите вкладку"];
        _empty.textColor = color(Surface::Caption);
        cn::studio::trackFont(_empty);
        _empty.lineBreakMode = NSLineBreakByTruncatingTail;
        _empty.maximumNumberOfLines = 1;
        for (NSView* view in @[_tabs,_bodyHost,_empty]) view.translatesAutoresizingMaskIntoConstraints = NO;
        [self addSubview:_tabs];
        [self addSubview:_bodyHost];
        [_bodyHost addSubview:_empty];
        _barHeight = [_tabs.heightAnchor constraintEqualToConstant:tabBarHeight()];
        [NSLayoutConstraint activateConstraints:@[
            [_tabs.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:4],
            [_tabs.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-2],
            [_tabs.topAnchor constraintEqualToAnchor:self.topAnchor],
            _barHeight,
            [_bodyHost.topAnchor constraintEqualToAnchor:_tabs.bottomAnchor],
            [_bodyHost.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
            [_bodyHost.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
            [_bodyHost.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
            [_empty.centerXAnchor constraintEqualToAnchor:_bodyHost.centerXAnchor],
            [_empty.centerYAnchor constraintEqualToAnchor:_bodyHost.centerYAnchor],
            [_empty.leadingAnchor constraintGreaterThanOrEqualToAnchor:_bodyHost.leadingAnchor constant:5],
            [_empty.trailingAnchor constraintLessThanOrEqualToAnchor:_bodyHost.trailingAnchor constant:-5]]];
        _outline = [CALayer layer];
        _outline.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
        _outline.frame = self.bounds;
        _outline.borderColor = color(Surface::Accent).CGColor;
        _outline.borderWidth = 2;
        _outline.hidden = YES;
        _outline.zPosition = 100;
        [self.layer addSublayer:_outline];
    }
    return self;
}
- (void)showKeys:(NSArray<NSString*>*)keys titles:(NSArray<NSString*>*)titles
       selected:(NSString*)selected focus:(NSString*)focus body:(NSView*)body {
    const BOOL reveal = ![_tabs.keys isEqualToArray:keys] || ![_tabs.selected isEqualToString:selected];
    _tabs.keys = keys;
    _tabs.titles = titles;
    _tabs.selected = selected;
    _tabs.focused = focus;
    _tabs.onSelect = self.onSelect;
    _tabs.onClose = self.onClose;
    _tabs.onDrag = self.onDrag;
    if (reveal) [_tabs revealSelection];
    else [_tabs setNeedsDisplay:YES];
    if (_current != body || (body && body.superview != _bodyHost)) {
        if (_current.superview == _bodyHost) [_current removeFromSuperview];
        _current = body;
        if (body) {
            body.translatesAutoresizingMaskIntoConstraints = NO;
            [_bodyHost addSubview:body];
            [NSLayoutConstraint activateConstraints:@[
                [body.topAnchor constraintEqualToAnchor:_bodyHost.topAnchor],
                [body.leadingAnchor constraintEqualToAnchor:_bodyHost.leadingAnchor],
                [body.trailingAnchor constraintEqualToAnchor:_bodyHost.trailingAnchor],
                [body.bottomAnchor constraintEqualToAnchor:_bodyHost.bottomAnchor]]];
        }
    }
    _empty.hidden = body != nil;
}
- (void)updateTypography {
    _barHeight.constant = tabBarHeight();
    [_tabs revealSelection];
}
- (NSRect)tabBarFrameInWindow { return [_tabs convertRect:_tabs.bounds toView:nil]; }
- (NSArray<NSDictionary*>*)tabFramesInWindow { return [_tabs tabFramesInWindow]; }

- (BOOL)containsWindowPoint:(NSPoint)point { return NSPointInRect([self convertPoint:point fromView:nil],self.bounds); }
- (NSUInteger)insertionAtWindowPoint:(NSPoint)point {
    const auto location = [_tabs convertPoint:point fromView:nil];
    return NSPointInRect(location,_tabs.bounds) ? [_tabs insertionAt:location] : _tabs.keys.count;
}
- (void)highlightDrop:(BOOL)highlight index:(NSUInteger)index {
    _outline.hidden = !highlight;
    _tabs.dropIndex = highlight ? static_cast<NSInteger>(index) : -1;
    [_tabs setNeedsDisplay:YES];
}
@end
