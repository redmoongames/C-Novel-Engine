#pragma once

#import <AppKit/AppKit.h>
#include "Core/Project.hpp"

@interface CNMapView : NSView
@property(copy) void (^onSelect)(NSString*);
@property(copy) void (^onPaint)(NSInteger, NSInteger, BOOL);
@property BOOL paintMode;
- (void)showProject:(const cn::Project&)project document:(const cn::Document&)document;
- (void)frameSelection;
- (cn::Json)viewState;
@end
