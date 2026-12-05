#pragma once

#import <AppKit/AppKit.h>

@interface CNDockView : NSView
@property(copy) void (^onSelect)(NSString* key);
@property(copy) void (^onClose)(NSString* key);
@property(copy) void (^onDrag)(NSString* key, NSPoint windowPoint, BOOL completed);

- (void)showKeys:(NSArray<NSString*>*)keys titles:(NSArray<NSString*>*)titles
       selected:(NSString*)selected focus:(NSString*)focus body:(NSView*)body;
- (BOOL)containsWindowPoint:(NSPoint)point;
- (NSUInteger)insertionAtWindowPoint:(NSPoint)point;
- (void)highlightDrop:(BOOL)highlight index:(NSUInteger)index;
- (void)updateTypography;
- (NSRect)tabBarFrameInWindow;
- (NSArray<NSDictionary*>*)tabFramesInWindow;
@end
