#import "Studio/Appearance.hpp"
#import <objc/runtime.h>

#include <algorithm>

namespace cn::studio {
namespace {

NSString* const fontSizeKey = @"studio-font-size";
constexpr CGFloat typographyReferenceSize = 13;
char originalFont;

NSHashTable<NSView*>* textViews() {
    static NSHashTable<NSView*>* views = [NSHashTable weakObjectsHashTable];
    return views;
}

void applyFont(NSView* view, NSFont* base) {
    id control = view;
    [control setFont:[NSFontManager.sharedFontManager convertFont:base toSize:textSize(base.pointSize)]];
    [view invalidateIntrinsicContentSize];
}

}

NSInteger fontSize() {
    const auto stored = [NSUserDefaults.standardUserDefaults objectForKey:fontSizeKey];
    return [stored isKindOfClass:NSNumber.class]
        ? std::clamp([stored integerValue], minFontSize, maxFontSize)
        : defaultFontSize;
}

CGFloat textSize(CGFloat base) { return base + fontSize() - typographyReferenceSize; }
CGFloat rowHeight(CGFloat base) { return base + std::max<NSInteger>(0, fontSize() - defaultFontSize); }

void trackFont(NSView* view, NSFont* base) {
    if (!view) return;
    if (!base) base = objc_getAssociatedObject(view, &originalFont);
    if (!base) base = [NSFont systemFontOfSize:typographyReferenceSize];
    objc_setAssociatedObject(view, &originalFont, base, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    [textViews() addObject:view];
    applyFont(view, base);
}

bool changeFontSize(NSInteger size) {
    size = std::clamp(size, minFontSize, maxFontSize);
    if (size == fontSize()) return false;
    [NSUserDefaults.standardUserDefaults setInteger:size forKey:fontSizeKey];
    for (NSView* view in textViews().allObjects)
        applyFont(view, objc_getAssociatedObject(view, &originalFont));
    return true;
}

}
