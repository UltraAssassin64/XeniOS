/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Compiled under MRC (manual reference counting), like the rest of the iOS
// app: every alloc/copy/retain here is balanced by hand.

#import "xenia/ui/console_prompts_ios.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <vector>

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

PromptPalette PaletteFor(XeniaPromptTheme theme) {
  if (theme == XeniaPromptThemeLight) {
    return {0xF4F5F7, 0xD5DAE1, 0xFFFFFF, 0x14181F, 0x56606E, 0xE7EAEE,
            0x2A313C, 0xFFFFFF, 0x14181F, 0xFFFFFF, 0xB9C1CC, 0x2A313C,
            0xFFFFFF, 0xD5DAE1, 0xD5DAE1, 0x3A4350, 0xE7EAEE, 0x3A4350};
  }
  return {0x1B2029, 0x2E3744, 0x222935, 0xF2F5F8, 0xA9B3C1, 0x161B23,
          0xC9D1DB, 0x262E3A, 0xF2F5F8, 0x0F1319, 0x3A4554, 0x11151B,
          0xDDE3EA, 0x11151B, 0x2E3744, 0xA9B3C1, 0x2B333F, 0xDDE3EA};
}

UIColor* Color(uint32_t rgb, CGFloat alpha = 1.0) {
  return [UIColor colorWithRed:((rgb >> 16) & 0xFF) / 255.0
                         green:((rgb >> 8) & 0xFF) / 255.0
                          blue:(rgb & 0xFF) / 255.0
                         alpha:alpha];
}

UIFont* RoundedFont(CGFloat size, UIFontWeight weight) {
  UIFont* font = [UIFont systemFontOfSize:size weight:weight];
  UIFontDescriptor* descriptor =
      [font.fontDescriptor fontDescriptorWithDesign:UIFontDescriptorSystemDesignRounded];
  return descriptor ? [UIFont fontWithDescriptor:descriptor size:size] : font;
}

UILabel* MakeLabel(NSString* text, UIFont* font, uint32_t rgb) {
  UILabel* label = [[[UILabel alloc] init] autorelease];
  label.text = text ?: @"";
  label.font = font;
  label.textColor = Color(rgb);
  label.backgroundColor = [UIColor clearColor];
  return label;
}

CGFloat TextHeight(NSString* text, UIFont* font, CGFloat width) {
  if (text.length == 0) {
    return 0;
  }
  CGRect rect = [text boundingRectWithSize:CGSizeMake(width, CGFLOAT_MAX)
                                   options:NSStringDrawingUsesLineFragmentOrigin
                                attributes:@{NSFontAttributeName : font}
                                   context:nil];
  return std::ceil(rect.size.height);
}

CGFloat TextWidth(NSString* text, UIFont* font) {
  if (text.length == 0) {
    return 0;
  }
  return std::ceil([text sizeWithAttributes:@{NSFontAttributeName : font}].width);
}

NSString* ControlName(XeniaPromptControl control) {
  switch (control) {
    case XeniaPromptControlRT:
      return @"RT";
    case XeniaPromptControlL3:
      return @"L3";
    case XeniaPromptControlR3:
      return @"R3";
    case XeniaPromptControlLT:
    default:
      return @"LT";
  }
}

bool ControlPressed(XeniaPromptControl control, const xe::hid::X_INPUT_GAMEPAD& pad) {
  constexpr uint8_t kTriggerThreshold = 32;
  switch (control) {
    case XeniaPromptControlRT:
      return pad.right_trigger > kTriggerThreshold;
    case XeniaPromptControlL3:
      return (pad.buttons & xe::hid::X_INPUT_GAMEPAD_LEFT_THUMB) != 0;
    case XeniaPromptControlR3:
      return (pad.buttons & xe::hid::X_INPUT_GAMEPAD_RIGHT_THUMB) != 0;
    case XeniaPromptControlLT:
    default:
      return pad.left_trigger > kTriggerThreshold;
  }
}

// A controller button as drawn in the legend and on the keys: the face
// buttons as coloured circles, the rest as dark pills.
UIView* MakeGlyph(NSString* name, const PromptPalette& palette, CGFloat size) {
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

NSArray<NSString*>* LetterRows() {
  return @[ @"1234567890", @"qwertyuiop", @"asdfghjkl-", @"zxcvbnm_@." ];
}

NSArray<NSString*>* SymbolRows() {
  return @[
    @"!#$%^&*()+", @"~`=[]{}|\\/", @";:'\"<>?,.-",
    @"àáäçèéêíñö"
  ];
}

enum PromptKeyAction : int {
  kKeyChar = 0,
  kKeyLeft,
  kKeyRight,
  kKeyShift,
  kKeyCaps,
  kKeySymbols,
  kKeyDone,
  kKeyBackspace,
  kKeySpace,
  kKeySystem,
};

struct PromptKey {
  PromptKeyAction action = kKeyChar;
  int char_row = -1;
  int char_col = -1;
  CGRect frame = CGRectZero;
  bool vertical = false;  // Badge above the label (the side columns).
};

enum PromptMode { kModeNone = 0, kModeList, kModeKeyboard };

// Tags of the parts inside a row or a key. A row's or key's own tag is its
// index, and viewWithTag: checks the view itself first, so these stay far
// above any index: with small numbers, key 6 found itself as its label and
// the keyboard crashed (setText: sent to a UIControl).
constexpr NSInteger kTagTitle = 10001;
constexpr NSInteger kTagSubtitle = 10002;
constexpr NSInteger kTagTrack = 10003;
constexpr NSInteger kTagFill = 10004;
constexpr NSInteger kTagHint = 10005;
constexpr NSInteger kTagKeyLabel = 10006;
constexpr NSInteger kTagKeyBadge = 10007;
constexpr NSInteger kTagLegendSelect = 20000;
constexpr NSInteger kTagLegendSecondary = 20001;
constexpr NSInteger kTagLegendCancel = 20002;
constexpr NSInteger kTagLegendDone = 20003;

}  // namespace

XeniaPromptControl XeniaPromptControlFromString(const std::string& value,
                                                XeniaPromptControl fallback) {
  std::string upper = value;
  std::transform(upper.begin(), upper.end(), upper.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  if (upper == "LT") return XeniaPromptControlLT;
  if (upper == "RT") return XeniaPromptControlRT;
  if (upper == "L3") return XeniaPromptControlL3;
  if (upper == "R3") return XeniaPromptControlR3;
  return fallback;
}

// ---------------------------------------------------------------------------
// Model objects.
// ---------------------------------------------------------------------------
@implementation XeniaPromptRow
+ (instancetype)rowWithTitle:(NSString*)title subtitle:(NSString*)subtitle {
  XeniaPromptRow* row = [[[XeniaPromptRow alloc] init] autorelease];
  row.title = title;
  row.subtitle = subtitle;
  row.usage = -1;
  return row;
}
- (void)dealloc {
  [_title release];
  [_subtitle release];
  [_initials release];
  [_actionLabel release];
  [super dealloc];
}
@end

@implementation XeniaPromptListSpec
- (instancetype)init {
  if ((self = [super init])) {
    _playerSlot = -1;
    _selectLabel = [@"Select" copy];
    _cancelLabel = [@"Cancel" copy];
  }
  return self;
}
- (void)dealloc {
  [_title release];
  [_subtitle release];
  [_body release];
  [_rows release];
  [_selectLabel release];
  [_secondaryLabel release];
  [_cancelLabel release];
  [super dealloc];
}
@end

@implementation XeniaPromptKeyboardSpec
- (void)dealloc {
  [_title release];
  [_message release];
  [_text release];
  [super dealloc];
}
@end

// ---------------------------------------------------------------------------
// The four-player ring: a circle cut into quadrants numbered 1 to 4 (top
// left, top right, bottom left, bottom right), the player asked for lit.
// ---------------------------------------------------------------------------
@interface XeniaPlayerRingView : UIView
@property(nonatomic, assign) NSInteger litSlot;
@property(nonatomic, assign) uint32_t litRGB;
@property(nonatomic, assign) uint32_t litTextRGB;
@property(nonatomic, assign) uint32_t offRGB;
@property(nonatomic, assign) uint32_t offTextRGB;
@property(nonatomic, assign) uint32_t gapRGB;
@end

@implementation XeniaPlayerRingView
- (void)drawRect:(CGRect)rect {
  const CGFloat size = std::min(self.bounds.size.width, self.bounds.size.height);
  const CGPoint center = CGPointMake(self.bounds.size.width / 2, self.bounds.size.height / 2);
  const CGFloat radius = size / 2 - 1;
  // Start and end angles of each quadrant (UIKit angles run clockwise from
  // three o'clock): 1 top left, 2 top right, 3 bottom left, 4 bottom right.
  const CGFloat starts[4] = {static_cast<CGFloat>(M_PI), static_cast<CGFloat>(-M_PI_2),
                             static_cast<CGFloat>(M_PI_2), 0};
  const CGPoint text_centers[4] = {
      CGPointMake(center.x - radius * 0.42, center.y - radius * 0.42),
      CGPointMake(center.x + radius * 0.42, center.y - radius * 0.42),
      CGPointMake(center.x - radius * 0.42, center.y + radius * 0.42),
      CGPointMake(center.x + radius * 0.42, center.y + radius * 0.42),
  };
  UIFont* font = RoundedFont(size * 0.22, UIFontWeightBold);
  for (int i = 0; i < 4; ++i) {
    UIBezierPath* slice = [UIBezierPath bezierPath];
    [slice moveToPoint:center];
    [slice addArcWithCenter:center
                     radius:radius
                 startAngle:starts[i]
                   endAngle:starts[i] + static_cast<CGFloat>(M_PI_2)
                  clockwise:YES];
    [slice closePath];
    const bool lit = i == self.litSlot;
    [Color(lit ? self.litRGB : self.offRGB) setFill];
    [slice fill];
    slice.lineWidth = 3;
    [Color(self.gapRGB) setStroke];
    [slice stroke];

    NSString* number = [NSString stringWithFormat:@"%d", i + 1];
    NSDictionary* attributes = @{
      NSFontAttributeName : font,
      NSForegroundColorAttributeName : Color(lit ? self.litTextRGB : self.offTextRGB)
    };
    CGSize text_size = [number sizeWithAttributes:attributes];
    [number drawAtPoint:CGPointMake(text_centers[i].x - text_size.width / 2,
                                    text_centers[i].y - text_size.height / 2)
         withAttributes:attributes];
  }
}
@end

// ---------------------------------------------------------------------------
// Storage device drawings, isometric, from a 64 x 48 design grid: a hard
// drive with its cover off (platter, spindle and arm), and a USB stick.
// ---------------------------------------------------------------------------
@interface XeniaDeviceArtView : UIView
@property(nonatomic, assign) XeniaPromptArt art;
@end

@implementation XeniaDeviceArtView
static void XeFillPolygon(CGContextRef ctx, const CGFloat* points, int count, uint32_t rgb) {
  CGContextBeginPath(ctx);
  CGContextMoveToPoint(ctx, points[0], points[1]);
  for (int i = 1; i < count; ++i) {
    CGContextAddLineToPoint(ctx, points[i * 2], points[i * 2 + 1]);
  }
  CGContextClosePath(ctx);
  CGContextSetFillColorWithColor(ctx, Color(rgb).CGColor);
  CGContextFillPath(ctx);
}

static void XeFillEllipse(CGContextRef ctx, CGFloat cx, CGFloat cy, CGFloat rx, CGFloat ry,
                          uint32_t rgb) {
  CGContextSetFillColorWithColor(ctx, Color(rgb).CGColor);
  CGContextFillEllipseInRect(ctx, CGRectMake(cx - rx, cy - ry, rx * 2, ry * 2));
}

static void XeStrokeEllipse(CGContextRef ctx, CGFloat cx, CGFloat cy, CGFloat rx, CGFloat ry,
                            uint32_t rgb, CGFloat width) {
  CGContextSetStrokeColorWithColor(ctx, Color(rgb).CGColor);
  CGContextSetLineWidth(ctx, width);
  CGContextStrokeEllipseInRect(ctx, CGRectMake(cx - rx, cy - ry, rx * 2, ry * 2));
}

static void XeLine(CGContextRef ctx, CGFloat x1, CGFloat y1, CGFloat x2, CGFloat y2, uint32_t rgb,
                   CGFloat width) {
  CGContextSetStrokeColorWithColor(ctx, Color(rgb).CGColor);
  CGContextSetLineWidth(ctx, width);
  CGContextSetLineCap(ctx, kCGLineCapRound);
  CGContextBeginPath(ctx);
  CGContextMoveToPoint(ctx, x1, y1);
  CGContextAddLineToPoint(ctx, x2, y2);
  CGContextStrokePath(ctx);
}

- (void)drawRect:(CGRect)rect {
  CGContextRef ctx = UIGraphicsGetCurrentContext();
  if (!ctx) {
    return;
  }
  const CGFloat scale =
      std::min(self.bounds.size.width / 64.0, self.bounds.size.height / 48.0);
  CGContextSaveGState(ctx);
  CGContextTranslateCTM(ctx, (self.bounds.size.width - 64 * scale) / 2,
                        (self.bounds.size.height - 48 * scale) / 2);
  CGContextScaleCTM(ctx, scale, scale);
  if (self.art == XeniaPromptArtHardDrive) {
    const CGFloat left[] = {4, 20, 32, 34, 32, 41, 4, 27};
    const CGFloat right[] = {32, 34, 60, 20, 60, 27, 32, 41};
    const CGFloat top[] = {32, 6, 60, 20, 32, 34, 4, 20};
    const CGFloat well[] = {32, 8.5, 56, 20, 32, 31.5, 8, 20};
    XeFillPolygon(ctx, left, 4, 0x3B4452);
    XeFillPolygon(ctx, right, 4, 0x2A313C);
    XeFillPolygon(ctx, top, 4, 0x5D6878);
    XeFillPolygon(ctx, well, 4, 0x4C5665);
    XeFillEllipse(ctx, 29, 19.5, 15, 7.6, 0xE3E8EE);
    XeStrokeEllipse(ctx, 29, 19.5, 11.5, 5.8, 0xB9C2CD, 0.6);
    XeStrokeEllipse(ctx, 29, 19.5, 7.5, 3.8, 0xB9C2CD, 0.6);
    XeFillEllipse(ctx, 29, 19.5, 2.6, 1.4, 0x8A95A4);
    XeLine(ctx, 49, 23, 35, 17.5, 0x2A313C, 2.4);
    XeLine(ctx, 49, 23, 35, 17.5, 0xAEB8C5, 1.0);
    XeFillEllipse(ctx, 49, 23, 3, 1.7, 0x2A313C);
    XeFillEllipse(ctx, 49, 22.5, 1.6, 0.9, 0xAEB8C5);
    XeFillEllipse(ctx, 35, 17.5, 0.9, 0.9, 0xF5C542);
  } else if (self.art == XeniaPromptArtUSB) {
    const CGFloat side_a[] = {8, 26, 22, 33, 22, 38, 8, 31};
    const CGFloat side_b[] = {22, 33, 46, 21, 46, 26, 22, 38};
    const CGFloat top[] = {8, 26, 32, 14, 46, 21, 22, 33};
    const CGFloat shine[] = {12, 26, 30, 17, 34, 19, 16, 28};
    const CGFloat plug_top[] = {32, 14, 41, 9.5, 55, 16.5, 46, 21};
    const CGFloat plug_side[] = {46, 21, 55, 16.5, 55, 20, 46, 24.5};
    const CGFloat hole_a[] = {40, 12.6, 43, 11.1, 45.5, 12.4, 42.5, 13.9};
    const CGFloat hole_b[] = {45, 15.1, 48, 13.6, 50.5, 14.9, 47.5, 16.4};
    XeFillPolygon(ctx, side_a, 4, 0x2E5BB8);
    XeFillPolygon(ctx, side_b, 4, 0x244A97);
    XeFillPolygon(ctx, top, 4, 0x4A7FE0);
    XeFillPolygon(ctx, shine, 4, 0x6E99EA);
    XeFillPolygon(ctx, plug_top, 4, 0xD5DBE3);
    XeFillPolygon(ctx, plug_side, 4, 0x9AA4B2);
    XeFillPolygon(ctx, hole_a, 4, 0x5D6878);
    XeFillPolygon(ctx, hole_b, 4, 0x5D6878);
    XeFillEllipse(ctx, 17, 27, 2.2, 1.1, 0x1E3E80);
  }
  CGContextRestoreGState(ctx);
}
@end

// ---------------------------------------------------------------------------
// The prompt view.
// ---------------------------------------------------------------------------
@interface XeniaConsolePromptView () <UITextFieldDelegate>
@end

@implementation XeniaConsolePromptView {
  UIView* backdrop_;
  UIView* panel_;
  UIView* content_;
  UIView* footer_legend_;
  UIView* footer_busy_;
  PromptMode mode_;
  BOOL active_;
  BOOL dismissing_;
  BOOL busy_;
  CFTimeInterval input_locked_until_;
  CGSize built_for_size_;
  // Bumped by every show, so a dismissal's end that a newer show overtook
  // leaves the new prompt alone.
  NSUInteger generation_;

  // List.
  XeniaPromptListSpec* list_spec_;
  NSMutableArray<UIControl*>* row_views_;
  UIScrollView* rows_scroll_;
  NSInteger focus_;
  void (^on_select_)(NSInteger);
  void (^on_secondary_)(void);
  void (^on_cancel_)(void);

  // Keyboard.
  XeniaPromptKeyboardSpec* keyboard_spec_;
  NSMutableString* text_;
  NSUInteger cursor_;
  BOOL caps_;
  BOOL shift_once_;
  BOOL shift_held_;
  BOOL symbols_;
  std::vector<PromptKey> keys_;
  std::vector<std::vector<int>> nav_grid_;
  int nav_row_;
  int nav_col_;
  NSMutableArray<UIControl*>* key_views_;
  UIView* field_;
  UILabel* field_label_;
  UIView* caret_;
  UILabel* count_label_;
  UITextField* system_field_;
  void (^on_done_)(NSString*);
  void (^on_keyboard_cancel_)(void);

  // Raw controller edges (Menu, and the remappable Shift/Caps/Symbols).
  uint16_t prev_buttons_;
  BOOL prev_caps_pressed_;
  BOOL prev_symbols_pressed_;
}

@synthesize active = active_;

- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.hidden = YES;
    self.backgroundColor = [UIColor clearColor];
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    _shiftControl = XeniaPromptControlLT;
    _capsControl = XeniaPromptControlL3;
    _symbolsControl = XeniaPromptControlRT;

    backdrop_ = [[UIView alloc] initWithFrame:self.bounds];
    backdrop_.backgroundColor = [UIColor colorWithWhite:0 alpha:0.6];
    backdrop_.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self addSubview:backdrop_];

    panel_ = [[UIView alloc] initWithFrame:CGRectZero];
    panel_.layer.cornerRadius = 16;
    panel_.layer.borderWidth = 1;
    panel_.clipsToBounds = YES;
    [self addSubview:panel_];

    row_views_ = [[NSMutableArray alloc] init];
    key_views_ = [[NSMutableArray alloc] init];
    text_ = [[NSMutableString alloc] init];
  }
  return self;
}

- (void)dealloc {
  [system_field_ release];
  [backdrop_ release];
  [panel_ release];
  [content_ release];
  [list_spec_ release];
  [keyboard_spec_ release];
  [row_views_ release];
  [key_views_ release];
  [text_ release];
  [on_select_ release];
  [on_secondary_ release];
  [on_cancel_ release];
  [on_done_ release];
  [on_keyboard_cancel_ release];
  [_soundHandler release];
  [super dealloc];
}

- (BOOL)canBecomeFirstResponder {
  return active_;
}

- (void)playSound:(XeniaPromptSound)sound {
  void (^handler)(XeniaPromptSound) = [[_soundHandler retain] autorelease];
  if (handler) {
    handler(sound);
  }
}

- (PromptPalette)palette {
  return PaletteFor(self.theme);
}

- (BOOL)inputLocked {
  return !active_ || dismissing_ || busy_ || CACurrentMediaTime() < input_locked_until_;
}

- (CGSize)availableSize {
  CGRect bounds = self.bounds;
  UIEdgeInsets insets = self.safeAreaInsets;
  return CGSizeMake(std::max<CGFloat>(bounds.size.width - insets.left - insets.right - 24, 280),
                    std::max<CGFloat>(bounds.size.height - insets.top - insets.bottom - 16, 240));
}

- (CGPoint)panelCenter {
  CGRect bounds = self.bounds;
  UIEdgeInsets insets = self.safeAreaInsets;
  return CGPointMake(insets.left + (bounds.size.width - insets.left - insets.right) / 2,
                     insets.top + (bounds.size.height - insets.top - insets.bottom) / 2);
}

- (void)layoutSubviews {
  [super layoutSubviews];
  backdrop_.frame = self.bounds;
  if (!active_ || mode_ == kModeNone) {
    return;
  }
  if (!CGSizeEqualToSize(built_for_size_, self.bounds.size) && !dismissing_) {
    // Rotation or a resize: lay the same prompt out again for the new size.
    [self rebuildAnimated:NO];
  } else {
    panel_.center = [self panelCenter];
  }
}

// ---------------------------------------------------------------------------
// Showing and dismissing.
// ---------------------------------------------------------------------------
- (void)applyPanelColors {
  PromptPalette p = [self palette];
  panel_.backgroundColor = Color(p.panel);
  panel_.layer.borderColor = Color(p.border).CGColor;
}

- (void)installContent:(UIView*)content size:(CGSize)size animated:(BOOL)animated {
  [self applyPanelColors];
  built_for_size_ = self.bounds.size;
  ++generation_;
  UIView* old = content_;
  content_ = [content retain];
  content.frame = CGRectMake(0, 0, size.width, size.height);
  [panel_ addSubview:content];

  const BOOL opening = !active_ || panel_.alpha < 0.01;
  if (!active_) {
    active_ = YES;
    self.hidden = NO;
    [self.superview bringSubviewToFront:self];
  }
  if (!animated) {
    [old removeFromSuperview];
    [old release];
    panel_.transform = CGAffineTransformIdentity;
    panel_.bounds = CGRectMake(0, 0, size.width, size.height);
    panel_.center = [self panelCenter];
    panel_.alpha = 1;
    backdrop_.alpha = 1;
    content.alpha = 1;
    return;
  }

  content.alpha = 0;
  input_locked_until_ = CACurrentMediaTime() + 0.3;
  if (opening) {
    [self playSound:XeniaPromptSoundOpen];
    // Open: the panel grows from 84% while it fades in, then its contents
    // fade in once it has nearly settled.
    [old removeFromSuperview];
    panel_.transform = CGAffineTransformIdentity;
    panel_.bounds = CGRectMake(0, 0, size.width, size.height);
    panel_.center = [self panelCenter];
    panel_.alpha = 0;
    backdrop_.alpha = 0;
    panel_.transform = CGAffineTransformMakeScale(0.84, 0.84);
    [UIView animateWithDuration:0.26
                          delay:0
         usingSpringWithDamping:0.9
          initialSpringVelocity:0
                        options:UIViewAnimationOptionBeginFromCurrentState
                     animations:^{
                       panel_.alpha = 1;
                       backdrop_.alpha = 1;
                       panel_.transform = CGAffineTransformIdentity;
                     }
                     completion:nil];
    [UIView animateWithDuration:0.22
                          delay:0.12
                        options:UIViewAnimationOptionCurveEaseOut
                     animations:^{
                       content.alpha = 1;
                     }
                     completion:nil];
  } else {
    // Next screen: the panel resizes in place and the contents cross-fade.
    [UIView animateWithDuration:0.12
        animations:^{
          old.alpha = 0;
        }
        completion:^(__unused BOOL finished) {
          [old removeFromSuperview];
        }];
    [UIView animateWithDuration:0.3
                          delay:0
         usingSpringWithDamping:0.88
          initialSpringVelocity:0
                        options:UIViewAnimationOptionBeginFromCurrentState
                     animations:^{
                       panel_.bounds = CGRectMake(0, 0, size.width, size.height);
                       panel_.center = [self panelCenter];
                     }
                     completion:nil];
    [UIView animateWithDuration:0.2
                          delay:0.16
                        options:UIViewAnimationOptionCurveEaseOut
                     animations:^{
                       content.alpha = 1;
                     }
                     completion:nil];
  }
  [old release];
}

- (void)rebuildAnimated:(BOOL)animated {
  CGSize size = CGSizeZero;
  UIView* content = nil;
  if (mode_ == kModeList) {
    content = [self buildListContentSize:&size];
  } else if (mode_ == kModeKeyboard) {
    content = [self buildKeyboardContentSize:&size];
  }
  if (content) {
    [self installContent:content size:size animated:animated];
  }
}

- (void)clearHandlers {
  [on_select_ release];
  on_select_ = nil;
  [on_secondary_ release];
  on_secondary_ = nil;
  [on_cancel_ release];
  on_cancel_ = nil;
  [on_done_ release];
  on_done_ = nil;
  [on_keyboard_cancel_ release];
  on_keyboard_cancel_ = nil;
}

- (void)endSystemTyping {
  if (system_field_.isFirstResponder) {
    [system_field_ resignFirstResponder];
  }
}

- (void)showList:(XeniaPromptListSpec*)spec
        onSelect:(void (^)(NSInteger))on_select
     onSecondary:(void (^)(void))on_secondary
        onCancel:(void (^)(void))on_cancel {
  [self endSystemTyping];
  [self clearHandlers];
  on_select_ = [on_select copy];
  on_secondary_ = [on_secondary copy];
  on_cancel_ = [on_cancel copy];
  [spec retain];
  [list_spec_ release];
  list_spec_ = spec;
  mode_ = kModeList;
  busy_ = NO;
  dismissing_ = NO;
  focus_ = std::max<NSInteger>(0, std::min<NSInteger>(spec.focus, NSInteger(spec.rows.count) - 1));
  if (focus_ < NSInteger(spec.rows.count) && spec.rows[focus_].disabled) {
    focus_ = [self nextEnabledRowFrom:focus_ step:1];
  }
  [self rebuildAnimated:YES];
  [self becomeFirstResponder];
}

- (void)showKeyboard:(XeniaPromptKeyboardSpec*)spec
              onDone:(void (^)(NSString*))on_done
            onCancel:(void (^)(void))on_cancel {
  [self endSystemTyping];
  [self clearHandlers];
  on_done_ = [on_done copy];
  on_keyboard_cancel_ = [on_cancel copy];
  [spec retain];
  [keyboard_spec_ release];
  keyboard_spec_ = spec;
  mode_ = kModeKeyboard;
  busy_ = NO;
  dismissing_ = NO;
  [text_ setString:spec.text ?: @""];
  if (spec.maxLength && text_.length > spec.maxLength) {
    [text_ deleteCharactersInRange:NSMakeRange(spec.maxLength, text_.length - spec.maxLength)];
  }
  cursor_ = text_.length;
  caps_ = NO;
  shift_once_ = NO;
  shift_held_ = NO;
  symbols_ = NO;
  nav_row_ = 0;
  nav_col_ = 0;
  [self rebuildAnimated:YES];
  [self becomeFirstResponder];
}

- (void)showBusy:(NSString*)message {
  if (!active_) {
    return;
  }
  busy_ = YES;
  [self endSystemTyping];
  if (!footer_legend_ || !footer_busy_) {
    return;
  }
  for (UIView* view in footer_busy_.subviews) {
    if ([view isKindOfClass:[UILabel class]]) {
      ((UILabel*)view).text = message ?: @"";
    }
  }
  footer_busy_.hidden = NO;
  footer_busy_.alpha = 0;
  [UIView animateWithDuration:0.15
                   animations:^{
                     footer_legend_.alpha = 0;
                     footer_busy_.alpha = 1;
                     rows_scroll_.alpha = 0.6;
                   }];
}

- (void)dismissWithCompletion:(void (^)(void))completion {
  void (^done)(void) = [[completion copy] autorelease];
  if (!active_ || dismissing_) {
    if (done) {
      done();
    }
    return;
  }
  dismissing_ = YES;
  [self playSound:XeniaPromptSoundClose];
  [self endSystemTyping];
  [self resignFirstResponder];
  [self clearHandlers];
  const NSUInteger generation = generation_;
  [UIView animateWithDuration:0.18
      delay:0
      options:UIViewAnimationOptionCurveEaseIn
      animations:^{
        panel_.alpha = 0;
        backdrop_.alpha = 0;
        panel_.transform = CGAffineTransformMakeScale(0.92, 0.92);
      }
      completion:^(__unused BOOL finished) {
        if (generation != generation_) {
          // A new prompt opened during the shrink and owns the panel now.
          if (done) {
            done();
          }
          return;
        }
        [content_ removeFromSuperview];
        [content_ release];
        content_ = nil;
        footer_legend_ = nil;
        footer_busy_ = nil;
        rows_scroll_ = nil;
        field_ = nil;
        field_label_ = nil;
        caret_ = nil;
        count_label_ = nil;
        [row_views_ removeAllObjects];
        [key_views_ removeAllObjects];
        keys_.clear();
        nav_grid_.clear();
        [list_spec_ release];
        list_spec_ = nil;
        [keyboard_spec_ release];
        keyboard_spec_ = nil;
        panel_.transform = CGAffineTransformIdentity;
        mode_ = kModeNone;
        busy_ = NO;
        active_ = NO;
        dismissing_ = NO;
        self.hidden = YES;
        if (done) {
          done();
        }
      }];
}

// ---------------------------------------------------------------------------
// Shared pieces: header and footer.
// ---------------------------------------------------------------------------
- (UIControl*)legendItem:(NSString*)glyph label:(NSString*)text tag:(NSInteger)tag {
  PromptPalette p = [self palette];
  UIControl* item = [[[UIControl alloc] init] autorelease];
  item.tag = tag;
  UIView* badge = MakeGlyph(glyph, p, 22);
  UILabel* label = MakeLabel(text, [UIFont systemFontOfSize:13 weight:UIFontWeightMedium],
                             p.foot_text);
  CGFloat label_width = TextWidth(text, label.font);
  badge.frame = CGRectMake(0, (36 - badge.bounds.size.height) / 2, badge.bounds.size.width,
                           badge.bounds.size.height);
  label.frame = CGRectMake(CGRectGetMaxX(badge.frame) + 7, 0, label_width, 36);
  badge.userInteractionEnabled = NO;
  label.userInteractionEnabled = NO;
  [item addSubview:badge];
  [item addSubview:label];
  item.frame = CGRectMake(0, 0, CGRectGetMaxX(label.frame), 36);
  item.accessibilityLabel = text;
  item.isAccessibilityElement = YES;
  item.accessibilityTraits = UIAccessibilityTraitButton;
  [item addTarget:self action:@selector(legendTapped:) forControlEvents:UIControlEventTouchUpInside];
  return item;
}

// A footer with the given legend items, plus a hidden spinner line for
// showBusy:. Returns the footer; its height is 44.
- (UIView*)footerWithItems:(NSArray<UIControl*>*)items width:(CGFloat)width {
  PromptPalette p = [self palette];
  UIView* footer = [[[UIView alloc] initWithFrame:CGRectMake(0, 0, width, 44)] autorelease];
  footer.backgroundColor = Color(p.footer);
  UIView* line = [[[UIView alloc] initWithFrame:CGRectMake(0, 0, width, 1)] autorelease];
  line.backgroundColor = Color(p.border);
  [footer addSubview:line];

  UIView* legend = [[[UIView alloc] initWithFrame:footer.bounds] autorelease];
  CGFloat x = 20;
  for (UIControl* item in items) {
    CGRect frame = item.frame;
    frame.origin = CGPointMake(x, 4);
    item.frame = frame;
    [legend addSubview:item];
    x += frame.size.width + 18;
  }
  [footer addSubview:legend];

  UIView* busy = [[[UIView alloc] initWithFrame:footer.bounds] autorelease];
  busy.hidden = YES;
  UIActivityIndicatorView* spinner = [[[UIActivityIndicatorView alloc]
      initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium] autorelease];
  spinner.color = Color(p.foot_text);
  spinner.center = CGPointMake(32, 22);
  [spinner startAnimating];
  [busy addSubview:spinner];
  UILabel* busy_label =
      MakeLabel(@"", [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold], p.foot_text);
  busy_label.frame = CGRectMake(52, 0, width - 64, 44);
  [busy addSubview:busy_label];
  [footer addSubview:busy];

  footer_legend_ = legend;
  footer_busy_ = busy;
  return footer;
}

// ---------------------------------------------------------------------------
// List prompts: sign-in, storage device, message box.
// ---------------------------------------------------------------------------
- (NSInteger)nextEnabledRowFrom:(NSInteger)index step:(NSInteger)step {
  NSArray<XeniaPromptRow*>* rows = list_spec_.rows;
  NSInteger count = NSInteger(rows.count);
  for (NSInteger i = index; i >= 0 && i < count; i += step) {
    if (!rows[i].disabled) {
      return i;
    }
  }
  return focus_;
}

- (CGFloat)rowHeightFor:(XeniaPromptRow*)row {
  if (list_spec_.style == XeniaPromptListStyleButtons) {
    return 46;
  }
  if (row.art == XeniaPromptArtHardDrive || row.art == XeniaPromptArtUSB) {
    return 70;
  }
  return 52;
}

- (UIControl*)rowViewFor:(XeniaPromptRow*)row index:(NSInteger)index width:(CGFloat)width {
  PromptPalette p = [self palette];
  const CGFloat height = [self rowHeightFor:row];
  UIControl* view = [[[UIControl alloc] initWithFrame:CGRectMake(0, 0, width, height)] autorelease];
  view.tag = index;
  view.layer.cornerRadius = 10;
  view.layer.borderWidth = 2;
  view.isAccessibilityElement = YES;
  view.accessibilityTraits = UIAccessibilityTraitButton;
  view.accessibilityLabel =
      row.subtitle.length ? [NSString stringWithFormat:@"%@, %@", row.title, row.subtitle]
                          : row.title;
  if (row.disabled) {
    view.alpha = 0.5;
    view.enabled = NO;
  }
  [view addTarget:self action:@selector(rowTouchDown:) forControlEvents:UIControlEventTouchDown];
  [view addTarget:self action:@selector(rowTapped:) forControlEvents:UIControlEventTouchUpInside];

  CGFloat text_x = 14;
  if (list_spec_.style == XeniaPromptListStyleRows && row.art != XeniaPromptArtNone) {
    UIView* art = nil;
    if (row.art == XeniaPromptArtHardDrive || row.art == XeniaPromptArtUSB) {
      XeniaDeviceArtView* device = [[[XeniaDeviceArtView alloc]
          initWithFrame:CGRectMake(8, (height - 56) / 2, 76, 56)] autorelease];
      device.art = row.art;
      device.backgroundColor = [UIColor clearColor];
      device.opaque = NO;
      art = device;
    } else {
      const BOOL create = row.art == XeniaPromptArtCreate;
      UILabel* tile = MakeLabel(create ? @"+" : row.initials,
                                RoundedFont(create ? 22 : 15, UIFontWeightBold),
                                create ? p.tile_text : 0xFFFFFF);
      tile.frame = CGRectMake(10, (height - 34) / 2, 34, 34);
      tile.textAlignment = NSTextAlignmentCenter;
      tile.layer.cornerRadius = 8;
      tile.clipsToBounds = YES;
      tile.backgroundColor = Color(create ? p.tile : row.tileRGB);
      if (create) {
        CAShapeLayer* dash = [CAShapeLayer layer];
        dash.frame = tile.bounds;
        dash.path = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(tile.bounds, 0.5, 0.5)
                                               cornerRadius:8]
                        .CGPath;
        dash.fillColor = [UIColor clearColor].CGColor;
        dash.strokeColor = Color(p.muted).CGColor;
        dash.lineDashPattern = @[ @3, @3 ];
        [tile.layer addSublayer:dash];
      }
      art = tile;
    }
    art.userInteractionEnabled = NO;
    [view addSubview:art];
    text_x = CGRectGetMaxX(art.frame) + 12;
  }

  // The focused row's "A <action>" hint, at its end.
  CGFloat hint_width = 0;
  if (row.actionLabel.length) {
    UIView* hint = [[[UIView alloc] init] autorelease];
    hint.tag = kTagHint;
    hint.userInteractionEnabled = NO;
    UILabel* glyph = MakeLabel(@"A", [UIFont systemFontOfSize:11 weight:UIFontWeightBold], kAccent);
    glyph.textAlignment = NSTextAlignmentCenter;
    glyph.backgroundColor = Color(kAccentText);
    glyph.frame = CGRectMake(0, 0, 22, 22);
    glyph.layer.cornerRadius = 11;
    glyph.clipsToBounds = YES;
    UILabel* label = MakeLabel(row.actionLabel,
                               [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold],
                               kAccentText);
    CGFloat label_width = TextWidth(row.actionLabel, label.font);
    label.frame = CGRectMake(28, 0, label_width, 22);
    [hint addSubview:glyph];
    [hint addSubview:label];
    hint_width = 28 + label_width;
    hint.frame = CGRectMake(width - 14 - hint_width, (height - 22) / 2, hint_width, 22);
    [view addSubview:hint];
  }

  const CGFloat text_width = width - text_x - 14 - (hint_width ? hint_width + 10 : 0);
  if (list_spec_.style == XeniaPromptListStyleButtons) {
    UILabel* title = MakeLabel(row.title, [UIFont systemFontOfSize:16 weight:UIFontWeightSemibold],
                               p.text);
    title.tag = kTagTitle;
    title.frame = CGRectMake(text_x, 0, text_width, height);
    [view addSubview:title];
    return view;
  }

  const BOOL has_usage = row.usage >= 0;
  const CGFloat title_height = 21;
  const CGFloat subtitle_height = row.subtitle.length ? 16 : 0;
  const CGFloat usage_height = has_usage ? 12 : 0;
  CGFloat y = (height - title_height - subtitle_height - usage_height) / 2;
  UILabel* title = MakeLabel(row.title, RoundedFont(16, UIFontWeightSemibold), p.text);
  title.tag = kTagTitle;
  title.frame = CGRectMake(text_x, y, text_width, title_height);
  title.lineBreakMode = NSLineBreakByTruncatingTail;
  [view addSubview:title];
  y += title_height;
  if (has_usage) {
    UIView* track = [[[UIView alloc] initWithFrame:CGRectMake(text_x, y + 4, 120, 6)] autorelease];
    track.tag = kTagTrack;
    track.layer.cornerRadius = 3;
    track.clipsToBounds = YES;
    UIView* fill = [[[UIView alloc]
        initWithFrame:CGRectMake(0, 0, 120 * std::min<CGFloat>(row.usage, 1.0), 6)] autorelease];
    fill.tag = kTagFill;
    [track addSubview:fill];
    [view addSubview:track];
    y += usage_height;
  }
  if (row.subtitle.length) {
    UILabel* subtitle = MakeLabel(row.subtitle, [UIFont systemFontOfSize:12], p.muted);
    subtitle.tag = kTagSubtitle;
    subtitle.frame = CGRectMake(text_x, y, text_width, subtitle_height);
    subtitle.lineBreakMode = NSLineBreakByTruncatingTail;
    [view addSubview:subtitle];
  }
  return view;
}

- (UIView*)buildListContentSize:(CGSize*)out_size {
  PromptPalette p = [self palette];
  XeniaPromptListSpec* spec = list_spec_;
  const CGSize available = [self availableSize];
  const BOOL buttons = spec.style == XeniaPromptListStyleButtons;
  const CGFloat width = std::min<CGFloat>(buttons ? 480 : 520, available.width);
  UIView* content = [[[UIView alloc] init] autorelease];

  // Header: optional icon, title and subtitle; the player ring at the right.
  const BOOL ring = spec.playerSlot >= 0 && spec.playerSlot < 4;
  CGFloat title_x = 22;
  const CGFloat ring_size = 56;
  const CGFloat header_height = ring ? 76 : (spec.subtitle.length ? 64 : 50);
  if (spec.icon != XeniaPromptIconNone) {
    uint32_t fill = 0x2F6FD6;
    NSString* glyph = @"i";
    if (spec.icon == XeniaPromptIconWarning) {
      fill = 0xB7791F;
      glyph = @"!";
    } else if (spec.icon == XeniaPromptIconError) {
      fill = 0xC53B3F;
      glyph = @"×";
    }
    UILabel* icon = MakeLabel(glyph, [UIFont systemFontOfSize:15 weight:UIFontWeightBold], 0xFFFFFF);
    icon.textAlignment = NSTextAlignmentCenter;
    icon.backgroundColor = Color(fill);
    icon.frame = CGRectMake(22, 0, 24, 24);
    icon.layer.cornerRadius = 12;
    icon.clipsToBounds = YES;
    icon.center = CGPointMake(34, spec.subtitle.length ? 26 : header_height / 2);
    [content addSubview:icon];
    title_x = 56;
  }
  const CGFloat title_width = width - title_x - 18 - (ring ? ring_size + 12 : 0);
  UILabel* title = MakeLabel(spec.title, RoundedFont(22, UIFontWeightBold), p.text);
  title.lineBreakMode = NSLineBreakByTruncatingTail;
  if (spec.subtitle.length) {
    const CGFloat block = 27 + 18;
    const CGFloat top = (header_height - block) / 2;
    title.frame = CGRectMake(title_x, top, title_width, 27);
    UILabel* subtitle = MakeLabel(spec.subtitle, [UIFont systemFontOfSize:13], p.muted);
    subtitle.frame = CGRectMake(title_x, top + 27, title_width, 18);
    subtitle.lineBreakMode = NSLineBreakByTruncatingTail;
    [content addSubview:subtitle];
  } else {
    title.frame = CGRectMake(title_x, 0, title_width, header_height);
  }
  [content addSubview:title];
  if (ring) {
    XeniaPlayerRingView* ring_view = [[[XeniaPlayerRingView alloc]
        initWithFrame:CGRectMake(width - 18 - ring_size, (header_height - ring_size) / 2, ring_size,
                                 ring_size)] autorelease];
    ring_view.opaque = NO;
    ring_view.backgroundColor = [UIColor clearColor];
    ring_view.litSlot = spec.playerSlot;
    ring_view.litRGB = kAccent;
    ring_view.litTextRGB = kAccentText;
    ring_view.offRGB = p.slot;
    ring_view.offTextRGB = p.slot_text;
    ring_view.gapRGB = p.panel;
    ring_view.isAccessibilityElement = YES;
    ring_view.accessibilityLabel =
        [NSString stringWithFormat:@"Player %ld", static_cast<long>(spec.playerSlot + 1)];
    [content addSubview:ring_view];
  }
  CGFloat y = header_height;
  UIView* header_line = [[[UIView alloc] initWithFrame:CGRectMake(0, y, width, 1)] autorelease];
  header_line.backgroundColor = Color(p.border);
  [content addSubview:header_line];
  y += 1;

  // Body text (message boxes).
  UIScrollView* body_scroll = nil;
  CGFloat body_height = 0;
  UIFont* body_font = [UIFont systemFontOfSize:15];
  if (spec.body.length) {
    body_height = TextHeight(spec.body, body_font, width - 44);
    UILabel* body = MakeLabel(spec.body, body_font, p.text);
    body.numberOfLines = 0;
    body.frame = CGRectMake(22, 0, width - 44, body_height);
    body_scroll = [[[UIScrollView alloc] init] autorelease];
    body_scroll.contentSize = CGSizeMake(width, body_height + 28);
    body.frame = CGRectMake(22, 14, width - 44, body_height);
    [body_scroll addSubview:body];
    body_height += 28;
  }

  // Rows.
  CGFloat rows_height = 0;
  NSArray<XeniaPromptRow*>* rows = spec.rows;
  for (XeniaPromptRow* row in rows) {
    rows_height += [self rowHeightFor:row] + 6;
  }
  rows_height = rows.count ? rows_height - 6 + 20 : 0;

  // Fit: the body and the rows share what the screen has left.
  const CGFloat chrome = y + 44;
  const CGFloat room = std::max<CGFloat>(available.height - chrome, 120);
  CGFloat body_shown = body_height;
  CGFloat rows_shown = rows_height;
  if (body_shown + rows_shown > room) {
    rows_shown = std::min(rows_height, std::max(room * 0.6, room - body_height));
    body_shown = std::max<CGFloat>(room - rows_shown, 0);
  }
  if (body_scroll) {
    body_scroll.frame = CGRectMake(0, y, width, body_shown);
    [content addSubview:body_scroll];
    y += body_shown;
  }

  UIScrollView* scroll = [[[UIScrollView alloc] initWithFrame:CGRectMake(0, y, width, rows_shown)]
      autorelease];
  scroll.showsVerticalScrollIndicator = rows_shown < rows_height;
  scroll.contentSize = CGSizeMake(width, rows_height);
  [row_views_ removeAllObjects];
  CGFloat row_y = 10;
  for (NSUInteger i = 0; i < rows.count; ++i) {
    UIControl* row_view = [self rowViewFor:rows[i] index:NSInteger(i) width:width - (buttons ? 32 : 20)];
    CGRect frame = row_view.frame;
    frame.origin = CGPointMake(buttons ? 16 : 10, row_y);
    row_view.frame = frame;
    [scroll addSubview:row_view];
    [row_views_ addObject:row_view];
    row_y += frame.size.height + 6;
  }
  [content addSubview:scroll];
  rows_scroll_ = scroll;
  y += rows_shown;

  // Footer.
  NSMutableArray<UIControl*>* items = [NSMutableArray array];
  [items addObject:[self legendItem:@"A" label:spec.selectLabel ?: @"Select" tag:kTagLegendSelect]];
  if (spec.secondaryLabel.length) {
    [items addObject:[self legendItem:@"X" label:spec.secondaryLabel tag:kTagLegendSecondary]];
  }
  [items addObject:[self legendItem:@"B" label:spec.cancelLabel ?: @"Cancel" tag:kTagLegendCancel]];
  UIView* footer = [self footerWithItems:items width:width];
  footer.frame = CGRectMake(0, y, width, 44);
  [content addSubview:footer];
  y += 44;

  [self applyListFocus];
  *out_size = CGSizeMake(width, y);
  return content;
}

- (void)applyListFocus {
  PromptPalette p = [self palette];
  for (UIControl* view in row_views_) {
    const BOOL focused = view.tag == focus_;
    view.backgroundColor = Color(focused ? kAccent : p.row);
    view.layer.borderColor = Color(focused ? kAccent : p.row).CGColor;
    view.accessibilityTraits =
        UIAccessibilityTraitButton | (focused ? UIAccessibilityTraitSelected : 0);
    UILabel* title = (UILabel*)[view viewWithTag:kTagTitle];
    title.textColor = Color(focused ? kAccentText : p.text);
    UILabel* subtitle = (UILabel*)[view viewWithTag:kTagSubtitle];
    subtitle.textColor = Color(focused ? kAccentMuted : p.muted);
    UIView* track = [view viewWithTag:kTagTrack];
    track.backgroundColor = focused ? Color(kAccentText, 0.25) : Color(p.track);
    UIView* fill = [view viewWithTag:kTagFill];
    fill.backgroundColor = Color(focused ? kAccentText : p.muted);
    UIView* hint = [view viewWithTag:kTagHint];
    hint.hidden = !focused;
    if (focused) {
      [rows_scroll_ scrollRectToVisible:CGRectInset(view.frame, 0, -10) animated:YES];
    }
  }
}

- (void)moveListFocus:(NSInteger)step {
  NSInteger next = [self nextEnabledRowFrom:focus_ + step step:step];
  if (next != focus_ && next >= 0 && next < NSInteger(list_spec_.rows.count)) {
    focus_ = next;
    [self applyListFocus];
    [self playSound:XeniaPromptSoundNavigate];
  }
}

- (void)selectFocusedRow {
  if (focus_ < 0 || focus_ >= NSInteger(list_spec_.rows.count) ||
      list_spec_.rows[focus_].disabled) {
    return;
  }
  void (^handler)(NSInteger) = [[on_select_ retain] autorelease];
  [self playSound:XeniaPromptSoundInput];
  if (handler) {
    handler(focus_);
  }
}

- (void)runCancel {
  void (^handler)(void) = nil;
  if (mode_ == kModeKeyboard) {
    handler = [[on_keyboard_cancel_ retain] autorelease];
  } else {
    handler = [[on_cancel_ retain] autorelease];
  }
  [self playSound:XeniaPromptSoundInput];
  if (handler) {
    handler();
  }
}

- (void)cancelPrompt {
  if (active_ && !dismissing_ && !busy_) {
    [self runCancel];
  }
}

- (void)runSecondary {
  void (^handler)(void) = [[on_secondary_ retain] autorelease];
  [self playSound:XeniaPromptSoundInput];
  if (handler) {
    handler();
  }
}

- (void)rowTouchDown:(UIControl*)sender {
  if ([self inputLocked]) {
    return;
  }
  focus_ = sender.tag;
  [self applyListFocus];
}

- (void)rowTapped:(UIControl*)sender {
  if ([self inputLocked]) {
    return;
  }
  focus_ = sender.tag;
  [self applyListFocus];
  [self selectFocusedRow];
}

- (void)legendTapped:(UIControl*)sender {
  if ([self inputLocked]) {
    return;
  }
  switch (sender.tag) {
    case kTagLegendSelect:
      [self selectFocusedRow];
      break;
    case kTagLegendSecondary:
      [self runSecondary];
      break;
    case kTagLegendCancel:
      [self runCancel];
      break;
    case kTagLegendDone:
      [self finishTyping];
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// Keyboard.
// ---------------------------------------------------------------------------
- (BOOL)upperCase {
  return !symbols_ && (caps_ != (shift_once_ || shift_held_));
}

- (NSString*)labelForKey:(const PromptKey&)key {
  switch (key.action) {
    case kKeyChar: {
      NSArray<NSString*>* rows = symbols_ ? SymbolRows() : LetterRows();
      NSString* row = rows[key.char_row];
      NSString* ch = [row substringWithRange:NSMakeRange(key.char_col, 1)];
      return [self upperCase] ? [ch uppercaseString] : ch;
    }
    case kKeyLeft:
      return @"Left";
    case kKeyRight:
      return @"Right";
    case kKeyShift:
      return @"Shift";
    case kKeyCaps:
      return @"Caps";
    case kKeySymbols:
      return symbols_ ? @"Letters" : @"Symbols";
    case kKeyDone:
      return @"Done";
    case kKeyBackspace:
      return @"Backspace";
    case kKeySpace:
      return @"Space";
    case kKeySystem:
      return @"iPhone Keyboard";
  }
  return @"";
}

- (NSString*)badgeForKey:(const PromptKey&)key {
  switch (key.action) {
    case kKeyLeft:
      return @"LB";
    case kKeyRight:
      return @"RB";
    case kKeyShift:
      return ControlName(self.shiftControl);
    case kKeyCaps:
      return ControlName(self.capsControl);
    case kKeySymbols:
      return ControlName(self.symbolsControl);
    case kKeyDone:
      return @"Menu";
    case kKeyBackspace:
      return @"X";
    case kKeySpace:
      return @"Y";
    default:
      return nil;
  }
}

- (BOOL)keyIsOn:(const PromptKey&)key {
  switch (key.action) {
    case kKeyShift:
      return shift_once_ || shift_held_;
    case kKeyCaps:
      return caps_;
    case kKeySymbols:
      return symbols_;
    default:
      return NO;
  }
}

// Lays out the keys for the panel width: the full layout puts the cursor,
// Shift and Caps keys in a left column and Right, Symbols and Done in a right
// column; a narrow screen moves them under the letters.
- (void)layoutKeysInRect:(CGRect)area compact:(BOOL)compact rowHeight:(CGFloat)row_height {
  keys_.clear();
  nav_grid_.clear();
  const CGFloat gap = 6;
  auto add = [&](PromptKeyAction action, CGRect frame, bool vertical) {
    PromptKey key;
    key.action = action;
    key.frame = frame;
    key.vertical = vertical;
    keys_.push_back(key);
    return int(keys_.size() - 1);
  };
  if (!compact) {
    const CGFloat side = 104;
    const CGFloat grid_x = area.origin.x + side + gap;
    const CGFloat grid_width = area.size.width - 2 * (side + gap);
    const CGFloat col_width = (grid_width - 9 * gap) / 10;
    auto cell = [&](int row, int col, int span) {
      return CGRectMake(grid_x + col * (col_width + gap), area.origin.y + row * (row_height + gap),
                        col_width * span + gap * (span - 1), row_height);
    };
    nav_grid_.assign(5, std::vector<int>(12, -1));
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 10; ++c) {
        int index = add(kKeyChar, cell(r, c, 1), false);
        keys_[index].char_row = r;
        keys_[index].char_col = c;
        nav_grid_[r][c + 1] = index;
      }
    }
    int backspace = add(kKeyBackspace, cell(4, 0, 4), false);
    int space = add(kKeySpace, cell(4, 4, 3), false);
    int system = add(kKeySystem, cell(4, 7, 3), false);
    for (int c = 1; c <= 4; ++c) nav_grid_[4][c] = backspace;
    for (int c = 5; c <= 7; ++c) nav_grid_[4][c] = space;
    for (int c = 8; c <= 10; ++c) nav_grid_[4][c] = system;
    // Side columns: three equal keys over the five rows.
    const CGFloat total = 5 * row_height + 4 * gap;
    const CGFloat side_height = (total - 2 * gap) / 3;
    auto side_frame = [&](bool right, int i) {
      return CGRectMake(right ? area.origin.x + area.size.width - side : area.origin.x,
                        area.origin.y + i * (side_height + gap), side, side_height);
    };
    int left = add(kKeyLeft, side_frame(false, 0), true);
    int shift = add(kKeyShift, side_frame(false, 1), true);
    int caps = add(kKeyCaps, side_frame(false, 2), true);
    int right = add(kKeyRight, side_frame(true, 0), true);
    int symbols = add(kKeySymbols, side_frame(true, 1), true);
    int done = add(kKeyDone, side_frame(true, 2), true);
    const int left_rows[5] = {left, left, shift, caps, caps};
    const int right_rows[5] = {right, right, symbols, done, done};
    for (int r = 0; r < 5; ++r) {
      nav_grid_[r][0] = left_rows[r];
      nav_grid_[r][11] = right_rows[r];
    }
    nav_row_ = 0;
    nav_col_ = 1;
  } else {
    const CGFloat col_width = (area.size.width - 9 * gap) / 10;
    auto cell = [&](int row, int col, int span) {
      return CGRectMake(area.origin.x + col * (col_width + gap),
                        area.origin.y + row * (row_height + gap),
                        col_width * span + gap * (span - 1), row_height);
    };
    nav_grid_.assign(7, std::vector<int>(10, -1));
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 10; ++c) {
        int index = add(kKeyChar, cell(r, c, 1), false);
        keys_[index].char_row = r;
        keys_[index].char_col = c;
        nav_grid_[r][c] = index;
      }
    }
    struct Span {
      PromptKeyAction action;
      int row;
      int col;
      int span;
    };
    const Span spans[] = {
        {kKeyBackspace, 4, 0, 3}, {kKeySpace, 4, 3, 4}, {kKeyDone, 4, 7, 3},
        {kKeyLeft, 5, 0, 2},      {kKeyRight, 5, 2, 2}, {kKeyShift, 5, 4, 2},
        {kKeyCaps, 5, 6, 2},      {kKeySymbols, 5, 8, 2}, {kKeySystem, 6, 0, 10},
    };
    for (const Span& s : spans) {
      int index = add(s.action, cell(s.row, s.col, s.span), false);
      for (int c = s.col; c < s.col + s.span; ++c) {
        nav_grid_[s.row][c] = index;
      }
    }
    nav_row_ = 0;
    nav_col_ = 0;
  }
}

- (UIView*)buildKeyboardContentSize:(CGSize*)out_size {
  PromptPalette p = [self palette];
  XeniaPromptKeyboardSpec* spec = keyboard_spec_;
  const CGSize available = [self availableSize];
  const CGFloat width = std::min<CGFloat>(860, available.width);
  const BOOL compact = width < 640;
  const int key_rows = compact ? 7 : 5;
  UIView* content = [[[UIView alloc] init] autorelease];

  // Header: title, then the game's description, then the text field.
  CGFloat y = 12;
  UILabel* title = MakeLabel(spec.title.length ? spec.title : @"Enter Text",
                             RoundedFont(21, UIFontWeightBold), p.text);
  title.frame = CGRectMake(18, y, width - 36, 26);
  title.lineBreakMode = NSLineBreakByTruncatingTail;
  [content addSubview:title];
  y += 28;
  if (spec.message.length) {
    UIFont* font = [UIFont systemFontOfSize:12];
    CGFloat height = std::min<CGFloat>(TextHeight(spec.message, font, width - 36), 32);
    UILabel* message = MakeLabel(spec.message, font, p.muted);
    message.numberOfLines = 2;
    message.frame = CGRectMake(18, y, width - 36, height);
    [content addSubview:message];
    y += height + 6;
  }
  UIView* field = [[[UIView alloc] initWithFrame:CGRectMake(18, y, width - 36, 40)] autorelease];
  field.backgroundColor = Color(p.field);
  field.layer.cornerRadius = 8;
  field.layer.borderWidth = 2;
  field.layer.borderColor = Color(p.field_border).CGColor;
  field.clipsToBounds = YES;
  field.isAccessibilityElement = YES;
  field.accessibilityTraits = UIAccessibilityTraitStaticText;
  UILabel* field_label = MakeLabel(@"", [UIFont systemFontOfSize:18], p.text);
  [field addSubview:field_label];
  UIView* caret = [[[UIView alloc] initWithFrame:CGRectMake(0, 9, 2, 22)] autorelease];
  caret.backgroundColor = Color(kAccent);
  CABasicAnimation* blink = [CABasicAnimation animationWithKeyPath:@"opacity"];
  blink.fromValue = @1;
  blink.toValue = @0;
  blink.duration = 0.5;
  blink.autoreverses = YES;
  blink.repeatCount = HUGE_VALF;
  blink.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn];
  [caret.layer addAnimation:blink forKey:@"blink"];
  [field addSubview:caret];
  UILabel* count = MakeLabel(@"", [UIFont systemFontOfSize:12], p.muted);
  count.textAlignment = NSTextAlignmentRight;
  [field addSubview:count];
  [content addSubview:field];
  field_ = field;
  field_label_ = field_label;
  caret_ = caret;
  count_label_ = count;
  y += 40 + 10;

  // Keys: as tall as the screen allows, between 28 and 38 points a row.
  const CGFloat footer_height = 44;
  const CGFloat gap = 6;
  CGFloat row_height = (available.height - y - 10 - footer_height - gap * (key_rows - 1)) / key_rows;
  row_height = std::max<CGFloat>(28, std::min<CGFloat>(38, std::floor(row_height)));
  const CGFloat keys_height = row_height * key_rows + gap * (key_rows - 1);
  [self layoutKeysInRect:CGRectMake(18, y, width - 36, keys_height)
                 compact:compact
               rowHeight:row_height];
  [key_views_ removeAllObjects];
  for (size_t i = 0; i < keys_.size(); ++i) {
    const PromptKey& key = keys_[i];
    UIControl* view = [[[UIControl alloc] initWithFrame:key.frame] autorelease];
    view.tag = NSInteger(i);
    view.layer.cornerRadius = 7;
    view.layer.borderWidth = 2;
    view.isAccessibilityElement = YES;
    view.accessibilityTraits = UIAccessibilityTraitKeyboardKey;
    [view addTarget:self action:@selector(keyTapped:) forControlEvents:UIControlEventTouchUpInside];
    UILabel* label = MakeLabel(@"",
                               key.action == kKeyChar
                                   ? [UIFont systemFontOfSize:17 weight:UIFontWeightSemibold]
                                   : [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold],
                               p.key_text);
    label.tag = kTagKeyLabel;
    label.textAlignment = NSTextAlignmentCenter;
    label.userInteractionEnabled = NO;
    label.adjustsFontSizeToFitWidth = YES;
    label.minimumScaleFactor = 0.7;
    [view addSubview:label];
    NSString* badge_name = [self badgeForKey:key];
    if (badge_name) {
      UIView* badge = MakeGlyph(badge_name, p, 18);
      badge.tag = kTagKeyBadge;
      badge.userInteractionEnabled = NO;
      [view addSubview:badge];
    }
    [content addSubview:view];
    [key_views_ addObject:view];
  }
  y += keys_height + 10;

  NSArray<UIControl*>* items = @[
    [self legendItem:@"A" label:@"Select" tag:kTagLegendSelect],
    [self legendItem:@"B" label:@"Cancel" tag:kTagLegendCancel],
  ];
  UIView* footer = [self footerWithItems:items width:width];
  footer.frame = CGRectMake(0, y, width, footer_height);
  [content addSubview:footer];
  y += footer_height;

  [self refreshKeys];
  [self refreshField];
  *out_size = CGSizeMake(width, y);
  return content;
}

- (int)focusedKey {
  if (nav_grid_.empty()) {
    return -1;
  }
  return nav_grid_[nav_row_][nav_col_];
}

- (void)refreshKeys {
  PromptPalette p = [self palette];
  const int focused = [self focusedKey];
  for (UIControl* view in key_views_) {
    const PromptKey& key = keys_[size_t(view.tag)];
    const BOOL is_focused = view.tag == focused;
    const BOOL lit = is_focused || [self keyIsOn:key];
    view.backgroundColor = Color(lit ? kAccent : p.key);
    view.layer.borderColor = Color(lit ? kAccent : p.border).CGColor;
    view.transform =
        is_focused ? CGAffineTransformMakeScale(1.05, 1.05) : CGAffineTransformIdentity;
    view.layer.shadowColor = Color(p.text).CGColor;
    view.layer.shadowOpacity = is_focused ? 0.9 : 0;
    view.layer.shadowRadius = 0;
    view.layer.shadowOffset = CGSizeZero;
    view.layer.shadowPath =
        is_focused ? [UIBezierPath bezierPathWithRoundedRect:CGRectInset(view.bounds, -2, -2)
                                                cornerRadius:9]
                         .CGPath
                   : nil;
    if (is_focused) {
      [view.superview bringSubviewToFront:view];
    }

    UILabel* label = (UILabel*)[view viewWithTag:kTagKeyLabel];
    label.text = [self labelForKey:key];
    label.textColor = Color(lit ? kAccentText : p.key_text);
    view.accessibilityLabel = label.text;
    UIView* badge = [view viewWithTag:kTagKeyBadge];
    const CGSize bounds = view.bounds.size;
    const CGFloat label_width = TextWidth(label.text, label.font);
    if (!badge) {
      label.frame = CGRectMake(2, 0, bounds.width - 4, bounds.height);
    } else if (key.vertical) {
      const CGFloat block = badge.bounds.size.height + 3 + 18;
      CGFloat top = (bounds.height - block) / 2;
      badge.center = CGPointMake(bounds.width / 2, top + badge.bounds.size.height / 2);
      label.frame = CGRectMake(2, top + badge.bounds.size.height + 3, bounds.width - 4, 18);
    } else {
      const CGFloat block = badge.bounds.size.width + 6 + label_width;
      CGFloat left = std::max<CGFloat>((bounds.width - block) / 2, 4);
      badge.center = CGPointMake(left + badge.bounds.size.width / 2, bounds.height / 2);
      label.frame =
          CGRectMake(left + badge.bounds.size.width + 6, 0,
                     std::min(label_width, bounds.width - left - badge.bounds.size.width - 8),
                     bounds.height);
    }
  }
}

- (void)refreshField {
  if (!field_) {
    return;
  }
  UIFont* font = field_label_.font;
  const CGSize size = field_.bounds.size;
  const NSUInteger max = keyboard_spec_.maxLength;
  count_label_.text = max ? [NSString stringWithFormat:@"%lu / %lu",
                                                       static_cast<unsigned long>(text_.length),
                                                       static_cast<unsigned long>(max)]
                          : @"";
  const CGFloat count_width = max ? TextWidth(count_label_.text, count_label_.font) + 4 : 0;
  count_label_.frame = CGRectMake(size.width - 12 - count_width, 0, count_width, size.height);
  const CGFloat visible = size.width - 24 - (count_width ? count_width + 10 : 0);
  const CGFloat full = TextWidth(text_, font);
  const CGFloat prefix = TextWidth([text_ substringToIndex:cursor_], font);
  // Scroll the text so the cursor stays in view.
  const CGFloat offset = std::max<CGFloat>(0, prefix - visible + 4);
  field_label_.text = text_;
  field_label_.frame = CGRectMake(12 - offset, 0, std::max<CGFloat>(full, 1) + 4, size.height);
  caret_.frame = CGRectMake(12 - offset + prefix, (size.height - 22) / 2, 2, 22);
  field_.accessibilityLabel = text_.length ? text_ : @"Empty";
}

- (void)insertText:(NSString*)text {
  if (text.length == 0) {
    return;
  }
  const NSUInteger max = keyboard_spec_.maxLength;
  if (max && text_.length + text.length > max) {
    if (text_.length >= max) {
      return;
    }
    // Cut at a whole character, never inside a surrogate pair.
    NSUInteger room = max - text_.length;
    room = [text rangeOfComposedCharacterSequenceAtIndex:room].location;
    if (room == 0) {
      return;
    }
    text = [text substringToIndex:room];
  }
  [text_ insertString:text atIndex:cursor_];
  cursor_ += text.length;
  [self playSound:XeniaPromptSoundKeyboard];
  if (shift_once_) {
    shift_once_ = NO;
    [self refreshKeys];
  }
  [self refreshField];
}

- (void)backspace {
  if (cursor_ == 0) {
    return;
  }
  NSRange range = [text_ rangeOfComposedCharacterSequenceAtIndex:cursor_ - 1];
  [text_ deleteCharactersInRange:range];
  cursor_ = range.location;
  [self playSound:XeniaPromptSoundKeyboard];
  [self refreshField];
}

- (void)moveCursor:(NSInteger)step {
  const NSUInteger before = cursor_;
  if (step < 0 && cursor_ > 0) {
    cursor_ = [text_ rangeOfComposedCharacterSequenceAtIndex:cursor_ - 1].location;
  } else if (step > 0 && cursor_ < text_.length) {
    NSRange range = [text_ rangeOfComposedCharacterSequenceAtIndex:cursor_];
    cursor_ = NSMaxRange(range);
  }
  if (cursor_ != before) {
    [self playSound:XeniaPromptSoundNavigate];
  }
  [self refreshField];
}

- (void)finishTyping {
  [self endSystemTyping];
  void (^handler)(NSString*) = [[on_done_ retain] autorelease];
  NSString* text = [[text_ copy] autorelease];
  [self playSound:XeniaPromptSoundInput];
  if (handler) {
    handler(text);
  }
}

- (void)activateKey:(int)index {
  if (index < 0 || size_t(index) >= keys_.size()) {
    return;
  }
  const PromptKey key = keys_[size_t(index)];
  switch (key.action) {
    case kKeyChar:
      [self insertText:[self labelForKey:key]];
      break;
    case kKeyLeft:
      [self moveCursor:-1];
      break;
    case kKeyRight:
      [self moveCursor:1];
      break;
    case kKeyShift:
      // A tap shifts the next letter; holding the Shift button shifts while
      // held.
      shift_once_ = !shift_once_;
      [self refreshKeys];
      [self playSound:XeniaPromptSoundInput];
      break;
    case kKeyCaps:
      caps_ = !caps_;
      [self refreshKeys];
      [self playSound:XeniaPromptSoundInput];
      break;
    case kKeySymbols:
      symbols_ = !symbols_;
      [self refreshKeys];
      [self playSound:XeniaPromptSoundInput];
      break;
    case kKeyDone:
      [self finishTyping];
      break;
    case kKeyBackspace:
      [self backspace];
      break;
    case kKeySpace:
      [self insertText:@" "];
      break;
    case kKeySystem:
      [self playSound:XeniaPromptSoundInput];
      [self beginSystemTyping];
      break;
  }
}

- (void)focusKey:(int)index {
  for (size_t r = 0; r < nav_grid_.size(); ++r) {
    for (size_t c = 0; c < nav_grid_[r].size(); ++c) {
      if (nav_grid_[r][c] == index) {
        nav_row_ = int(r);
        nav_col_ = int(c);
        return;
      }
    }
  }
}

- (void)keyTapped:(UIControl*)sender {
  if ([self inputLocked]) {
    return;
  }
  [self focusKey:int(sender.tag)];
  [self refreshKeys];
  [self activateKey:int(sender.tag)];
}

- (void)moveKeyFocusRows:(int)dr cols:(int)dc {
  if (nav_grid_.empty()) {
    return;
  }
  const int rows = int(nav_grid_.size());
  const int cols = int(nav_grid_[0].size());
  const int current = [self focusedKey];
  if (dc != 0) {
    // Across, wrapping, past the cells of a wide key.
    int c = nav_col_;
    for (int i = 0; i < cols; ++i) {
      c = (c + dc + cols) % cols;
      if (nav_grid_[nav_row_][c] != current) {
        break;
      }
    }
    nav_col_ = c;
  }
  if (dr != 0) {
    // Up or down, stopping at the edges, past the cells of a tall key.
    int r = nav_row_;
    while (true) {
      int next = r + dr;
      if (next < 0 || next >= rows) {
        break;
      }
      r = next;
      if (nav_grid_[r][nav_col_] != current) {
        break;
      }
    }
    if (nav_grid_[r][nav_col_] != current) {
      nav_row_ = r;
    }
  }
  if ([self focusedKey] != current) {
    [self playSound:XeniaPromptSoundNavigate];
  }
  [self refreshKeys];
}

// The iPhone keyboard types into the same field through a hidden text field.
- (void)beginSystemTyping {
  if (!system_field_) {
    system_field_ = [[UITextField alloc] initWithFrame:CGRectMake(0, 0, 1, 1)];
    system_field_.alpha = 0.02;
    system_field_.autocorrectionType = UITextAutocorrectionTypeNo;
    system_field_.autocapitalizationType = UITextAutocapitalizationTypeNone;
    system_field_.spellCheckingType = UITextSpellCheckingTypeNo;
    system_field_.returnKeyType = UIReturnKeyDone;
    system_field_.delegate = self;
    [system_field_ addTarget:self
                      action:@selector(systemFieldChanged:)
            forControlEvents:UIControlEventEditingChanged];
  }
  if (system_field_.superview != self) {
    [self addSubview:system_field_];
  }
  system_field_.text = text_;
  [system_field_ becomeFirstResponder];
}

- (void)systemFieldChanged:(UITextField*)field {
  NSString* text = field.text ?: @"";
  const NSUInteger max = keyboard_spec_.maxLength;
  if (max && text.length > max) {
    text = [text substringToIndex:[text rangeOfComposedCharacterSequenceAtIndex:max].location];
    field.text = text;
  }
  [text_ setString:text];
  cursor_ = text_.length;
  [self refreshField];
}

- (BOOL)textFieldShouldReturn:(UITextField*)field {
  [self finishTyping];
  return NO;
}

// ---------------------------------------------------------------------------
// Input.
// ---------------------------------------------------------------------------
- (void)handleControllerState:(const xe::hid::X_INPUT_STATE&)state
                      actions:(const xe::ui::apple::ControllerActionSet&)actions {
  const xe::hid::X_INPUT_GAMEPAD& pad = state.gamepad;
  const uint16_t pressed = pad.buttons & ~prev_buttons_;
  prev_buttons_ = pad.buttons;
  const BOOL caps_pressed = ControlPressed(self.capsControl, pad) ? YES : NO;
  const BOOL symbols_pressed = ControlPressed(self.symbolsControl, pad) ? YES : NO;
  const BOOL caps_edge = caps_pressed && !prev_caps_pressed_;
  const BOOL symbols_edge = symbols_pressed && !prev_symbols_pressed_;
  prev_caps_pressed_ = caps_pressed;
  prev_symbols_pressed_ = symbols_pressed;

  if (mode_ == kModeKeyboard) {
    // Shift follows its button while held, even while input is locked, so a
    // release is never missed.
    const BOOL held = ControlPressed(self.shiftControl, pad) ? YES : NO;
    if (held != shift_held_) {
      shift_held_ = held;
      [self refreshKeys];
    }
  }
  if ([self inputLocked] || system_field_.isFirstResponder) {
    return;
  }

  if (mode_ == kModeList) {
    if (actions.navigate_up) {
      [self moveListFocus:-1];
    } else if (actions.navigate_down) {
      [self moveListFocus:1];
    }
    if (actions.accept) {
      [self selectFocusedRow];
    } else if (actions.back) {
      [self runCancel];
    } else if (actions.context && list_spec_.secondaryLabel.length) {
      [self runSecondary];
    }
    return;
  }

  if (mode_ != kModeKeyboard) {
    return;
  }
  if (actions.navigate_up) {
    [self moveKeyFocusRows:-1 cols:0];
  } else if (actions.navigate_down) {
    [self moveKeyFocusRows:1 cols:0];
  }
  if (actions.navigate_left) {
    [self moveKeyFocusRows:0 cols:-1];
  } else if (actions.navigate_right) {
    [self moveKeyFocusRows:0 cols:1];
  }
  if (caps_edge) {
    caps_ = !caps_;
    [self refreshKeys];
    [self playSound:XeniaPromptSoundInput];
  }
  if (symbols_edge) {
    symbols_ = !symbols_;
    [self refreshKeys];
    [self playSound:XeniaPromptSoundInput];
  }
  if (actions.section_prev) {
    [self moveCursor:-1];
  }
  if (actions.section_next) {
    [self moveCursor:1];
  }
  if (actions.context) {
    [self backspace];
  }
  if (actions.quick_action) {
    [self insertText:@" "];
  }
  if (actions.accept) {
    [self activateKey:[self focusedKey]];
  } else if (actions.back) {
    [self runCancel];
  } else if (pressed & xe::hid::X_INPUT_GAMEPAD_START) {
    [self finishTyping];
  }
}

// A hardware keyboard: type, arrows, Return and Escape.
- (void)pressesBegan:(NSSet<UIPress*>*)presses withEvent:(UIPressesEvent*)event {
  BOOL handled = NO;
  if (@available(iOS 13.4, *)) {
    if (![self inputLocked]) {
      for (UIPress* press in presses) {
        UIKey* key = press.key;
        if (!key) {
          continue;
        }
        const UIKeyboardHIDUsage code = key.keyCode;
        if (code == UIKeyboardHIDUsageKeyboardEscape) {
          [self runCancel];
          handled = YES;
        } else if (code == UIKeyboardHIDUsageKeyboardReturnOrEnter ||
                   code == UIKeyboardHIDUsageKeypadEnter) {
          if (mode_ == kModeKeyboard) {
            [self finishTyping];
          } else {
            [self selectFocusedRow];
          }
          handled = YES;
        } else if (mode_ == kModeList && code == UIKeyboardHIDUsageKeyboardUpArrow) {
          [self moveListFocus:-1];
          handled = YES;
        } else if (mode_ == kModeList && code == UIKeyboardHIDUsageKeyboardDownArrow) {
          [self moveListFocus:1];
          handled = YES;
        } else if (mode_ == kModeKeyboard) {
          if (code == UIKeyboardHIDUsageKeyboardDeleteOrBackspace) {
            [self backspace];
            handled = YES;
          } else if (code == UIKeyboardHIDUsageKeyboardLeftArrow) {
            [self moveCursor:-1];
            handled = YES;
          } else if (code == UIKeyboardHIDUsageKeyboardRightArrow) {
            [self moveCursor:1];
            handled = YES;
          } else if (key.characters.length &&
                     !(key.modifierFlags & (UIKeyModifierCommand | UIKeyModifierControl))) {
            NSString* characters = key.characters;
            unichar first = [characters characterAtIndex:0];
            if (first >= 0x20 && first != 0x7F) {
              [self insertText:characters];
              handled = YES;
            }
          }
        }
      }
    }
  }
  if (!handled) {
    [super pressesBegan:presses withEvent:event];
  }
}

@end
