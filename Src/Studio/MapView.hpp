#pragma once

#import <AppKit/AppKit.h>
#include "Core/ObjectMetadata.hpp"

@interface CNMapView : NSView
@property(copy) void (^onFocus)(void);
@property(copy) void (^onSelect)(NSString*);
@property(copy) void (^onPaint)(NSInteger, NSInteger, BOOL);
@property(copy) void (^onMove)(NSString*, double, double);
@property(nonatomic,copy) NSString* tileBrushLayer;
@property(copy) void (^onTile)(NSString*, NSInteger, NSInteger, std::uint32_t);
@property BOOL paintMode;
@property(nonatomic) BOOL previewLighting;
@property(nonatomic) NSInteger dragLightingFPS;
@property(nonatomic) cn::LayerMask visibleLayers;
- (void)showProject:(const cn::Project&)project document:(const cn::Document&)document;
- (void)frameSelection;
- (void)cancelMove;
- (NSArray<NSString*>*)paintableLayers;
- (void)startTileBrush:(NSString*)layer gid:(std::uint32_t)gid;
- (cn::Json)viewState;
@end
