#pragma once

#import <AppKit/AppKit.h>
#include "World/Map2D.hpp"

@interface CNTilePalette : NSObject
@property(readonly) NSView* view;
@property(copy) void (^onBrush)(NSString* layer, std::uint32_t gid);
- (instancetype)initWithProject:(const cn::Project&)project map:(cn::Map2D)map;
@end
