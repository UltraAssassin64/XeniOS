/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_CONSOLE_STYLE_IOS_H_
#define XENIA_UI_CONSOLE_STYLE_IOS_H_

// The look the Xbox-style prompts and the console-style screens share: the
// palette, fonts, labels and controller glyphs. Included by those .mm files
// only (MRC).

#import <UIKit/UIKit.h>

#include <algorithm>
#include <cmath>

#import "xenia/ui/console_prompts_ios.h"

namespace {

// ---------------------------------------------------------------------------
// Colours. Kept as numbers and turned into UIColors where they're used, so
// nothing here owns a colour.
// ---------------------------------------------------------------------------
struct PromptPalette {
  uint32_t panel;
  uint32_t border;
  uint32_t row;
  uint32_t text;
  uint32_t muted;
  uint32_t footer;
  uint32_t foot_text;
  uint32_t key;
  uint32_t key_text;
  uint32_t field;
  uint32_t field_border;
  uint32_t pill;
  uint32_t pill_text;
  uint32_t track;
  uint32_t slot;
  uint32_t slot_text;
  uint32_t tile;
  uint32_t tile_text;
};

constexpr uint32_t kAccent = 0x6CC24A;
constexpr uint32_t kAccentText = 0x0B1A04;
constexpr uint32_t kAccentMuted = 0x1D3009;

inline PromptPalette PaletteFor(XeniaPromptTheme theme) {
  if (theme == XeniaPromptThemeLight) {
    return {0xF4F5F7, 0xD5DAE1, 0xFFFFFF, 0x14181F, 0x56606E, 0xE7EAEE,
            0x2A313C, 0xFFFFFF, 0x14181F, 0xFFFFFF, 0xB9C1CC, 0x2A313C,
            0xFFFFFF, 0xD5DAE1, 0xD5DAE1, 0x3A4350, 0xE7EAEE, 0x3A4350};
  }
  return {0x1B2029, 0x2E3744, 0x222935, 0xF2F5F8, 0xA9B3C1, 0x161B23,
          0xC9D1DB, 0x262E3A, 0xF2F5F8, 0x0F1319, 0x3A4554, 0x11151B,
          0xDDE3EA, 0x11151B, 0x2E3744, 0xA9B3C1, 0x2B333F, 0xDDE3EA};
}

inline UIColor* Color(uint32_t rgb, CGFloat alpha = 1.0) {
  return [UIColor colorWithRed:((rgb >> 16) & 0xFF) / 255.0
                         green:((rgb >> 8) & 0xFF) / 255.0
                          blue:(rgb & 0xFF) / 255.0
                         alpha:alpha];
}

inline UIFont* RoundedFont(CGFloat size, UIFontWeight weight) {
  UIFont* font = [UIFont systemFontOfSize:size weight:weight];
  UIFontDescriptor* descriptor =
      [font.fontDescriptor fontDescriptorWithDesign:UIFontDescriptorSystemDesignRounded];
  return descriptor ? [UIFont fontWithDescriptor:descriptor size:size] : font;
}

inline UILabel* MakeLabel(NSString* text, UIFont* font, uint32_t rgb) {
  UILabel* label = [[[UILabel alloc] init] autorelease];
  label.text = text ?: @"";
  label.font = font;
  label.textColor = Color(rgb);
  label.backgroundColor = [UIColor clearColor];
  return label;
}

inline CGFloat TextHeight(NSString* text, UIFont* font, CGFloat width) {
  if (text.length == 0) {
    return 0;
  }
  CGRect rect = [text boundingRectWithSize:CGSizeMake(width, CGFLOAT_MAX)
                                   options:NSStringDrawingUsesLineFragmentOrigin
                                attributes:@{NSFontAttributeName : font}
                                   context:nil];
  return std::ceil(rect.size.height);
}

inline CGFloat TextWidth(NSString* text, UIFont* font) {
  if (text.length == 0) {
    return 0;
  }
  return std::ceil([text sizeWithAttributes:@{NSFontAttributeName : font}].width);
}

// A controller button as drawn in the legend and on the keys: the face
// buttons as coloured circles, the rest as dark pills.
inline UIView* MakeGlyph(NSString* name, const PromptPalette& palette, CGFloat size) {
  uint32_t fill = 0;
  uint32_t ink = 0;
  bool face = true;
  if ([name isEqualToString:@"A"]) {
    fill = 0x6CC24A;
    ink = 0x0B1A04;
  } else if ([name isEqualToString:@"B"]) {
    fill = 0xF2777B;
    ink = 0x2A0507;
  } else if ([name isEqualToString:@"X"]) {
    fill = 0x6EA8FF;
    ink = 0x04122B;
  } else if ([name isEqualToString:@"Y"]) {
    fill = 0xF5C542;
    ink = 0x2A1F02;
  } else {
    face = false;
    fill = palette.pill;
    ink = palette.pill_text;
  }
  UIFont* font = [UIFont systemFontOfSize:size * 0.5 weight:UIFontWeightBold];
  UILabel* label = MakeLabel(name, font, ink);
  label.textAlignment = NSTextAlignmentCenter;
  label.backgroundColor = Color(fill);
  label.clipsToBounds = YES;
  if (face) {
    label.frame = CGRectMake(0, 0, size, size);
    label.layer.cornerRadius = size / 2;
  } else {
    CGFloat height = std::round(size * 0.8);
    label.frame = CGRectMake(0, 0, TextWidth(name, font) + 10, height);
    label.layer.cornerRadius = 4;
  }
  label.isAccessibilityElement = NO;
  return label;
}

}  // namespace

// The four-player ring: quadrant |litSlot| lit (0..3), the rest off.
@interface XeniaPlayerRingView : UIView
@property(nonatomic, assign) NSInteger litSlot;
@property(nonatomic, assign) uint32_t litRGB;
@property(nonatomic, assign) uint32_t litTextRGB;
@property(nonatomic, assign) uint32_t offRGB;
@property(nonatomic, assign) uint32_t offTextRGB;
@property(nonatomic, assign) uint32_t gapRGB;
@end

#endif  // XENIA_UI_CONSOLE_STYLE_IOS_H_
