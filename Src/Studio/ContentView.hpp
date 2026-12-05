#pragma once

#import <AppKit/AppKit.h>
#include "Core/Project.hpp"

@interface CNContentView : NSView
@property(copy) void (^onEdit)(void);
@property(copy) void (^onEvents)(void);
@property(copy) NSString* selectedButton;
- (void)showProject:(const cn::Project&)project node:(const cn::Json&)node;
@end
