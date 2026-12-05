#pragma once

#import <AppKit/AppKit.h>

namespace cn::studio {

constexpr NSInteger defaultFontSize = 12;
constexpr NSInteger minFontSize = 11;
constexpr NSInteger maxFontSize = 21;

enum class Surface : uint32_t {
    Toolbar = 0x191919,
    Tabs = 0x282828,
    Panel = 0x383838,
    List = 0x2D2D2D,
    Field = 0x2A2A2A,
    Dropdown = 0x464646,
    Border = 0x232323,
    Button = 0x585858,
    Selection = 0x2C5D87,
    InactiveSelection = 0x424242,
    Accent = 0x69A7DC,
    Text = 0xD2D2D2,
    DropdownText = 0xC5C5C5,
    Caption = 0xADADAD
};

inline NSColor* color(Surface surface) {
    const auto rgb = static_cast<uint32_t>(surface);
    return [NSColor colorWithSRGBRed:((rgb >> 16) & 255) / 255.0
                              green:((rgb >> 8) & 255) / 255.0 blue:(rgb & 255) / 255.0 alpha:1];
}

NSInteger fontSize();
CGFloat textSize(CGFloat base);
CGFloat rowHeight(CGFloat base);
bool changeFontSize(NSInteger size);
void trackFont(NSView* view, NSFont* base = nil);

}
