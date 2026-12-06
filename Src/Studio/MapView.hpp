#pragma once

#import <AppKit/AppKit.h>
#include "Core/ObjectMetadata.hpp"

namespace cn::studio {
inline constexpr NSInteger defaultSceneScrollSensitivity=50;
inline constexpr NSInteger minSceneScrollSensitivity=10;
inline constexpr NSInteger maxSceneScrollSensitivity=200;
}

@interface CNMapView : NSView
@property(copy) void (^onFocus)(void);
@property(copy) void (^onSelect)(NSString*);
@property(copy) void (^onToggleSelect)(NSString*);
@property(copy) void (^onClearSelection)(void);
@property(copy) void (^onPaint)(NSInteger, NSInteger, BOOL);
@property(copy) void (^onMove)(NSString*, double, double);
@property(copy) void (^onLightEdit)(NSString*, const cn::Json&);
@property(nonatomic,copy) NSString* tileBrushLayer;
@property(copy) void (^onTile)(NSString*, NSInteger, NSInteger, std::uint32_t);
@property BOOL paintMode;
@property(nonatomic) BOOL previewLighting;
@property(nonatomic) NSInteger dragLightingFPS;
@property(nonatomic) NSInteger scrollSensitivity;
@property(nonatomic) cn::LayerMask visibleLayers;
- (void)showProject:(const cn::Project&)project document:(const cn::Document&)document;
- (void)frameSelection;
- (void)cancelMove;
- (void)setSpacePan:(BOOL)pressed;
- (NSArray<NSString*>*)paintableLayers;
- (void)startTileBrush:(NSString*)layer gid:(std::uint32_t)gid;
- (cn::Json)viewState;
@end
