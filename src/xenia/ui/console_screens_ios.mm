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

#import "xenia/ui/console_screens_ios.h"
#import "xenia/ui/console_style_ios.h"

#include <algorithm>
#include <cmath>

namespace {

// Tags of the parts inside a row. A row's own tag is its index, so these stay
// far above any index (see the prompts' tags).
constexpr NSInteger kRowTitle = 30001;
constexpr NSInteger kRowSubtitle = 30002;
constexpr NSInteger kRowDetail = 30003;
constexpr NSInteger kRowTrack = 30004;
constexpr NSInteger kRowFill = 30005;
constexpr NSInteger kLegendSelect = 31000;
constexpr NSInteger kLegendX = 31001;
constexpr NSInteger kLegendY = 31002;
constexpr NSInteger kLegendStart = 31003;
constexpr NSInteger kLegendBack = 31004;
constexpr NSInteger kTabBase = 32000;

enum ScreenTransition {
  kTransitionNone = 0,
  kTransitionPush,
  kTransitionPop,
  // LB/RB: the page beside, as the Guide's blades turn.
  kTransitionTabNext,
  kTransitionTabPrev,
};

// Art for a row or a card: the image, else a tile with the initials.
UIView* MakeArt(UIImage* image, NSString* initials, uint32_t tile_rgb, CGFloat size,
                CGFloat radius) {
  if (image) {
    UIImageView* view = [[[UIImageView alloc] initWithImage:image] autorelease];
    view.frame = CGRectMake(0, 0, size, size);
    view.contentMode = UIViewContentModeScaleAspectFill;
    view.layer.cornerRadius = radius;
    view.clipsToBounds = YES;
    return view;
  }
  if (!initials.length) {
    return nil;
  }
  UILabel* tile = MakeLabel(initials, RoundedFont(size * 0.38, UIFontWeightBold), 0xFFFFFF);
  tile.frame = CGRectMake(0, 0, size, size);
  tile.textAlignment = NSTextAlignmentCenter;
  tile.backgroundColor = Color(tile_rgb ? tile_rgb : 0x3A4554);
  tile.layer.cornerRadius = radius;
  tile.clipsToBounds = YES;
  return tile;
}

}  // namespace

// ---------------------------------------------------------------------------
// Model objects.
// ---------------------------------------------------------------------------
@implementation XeniaConsoleRow {
  BOOL header_;
}

+ (instancetype)rowWithTitle:(NSString*)title subtitle:(NSString*)subtitle {
  XeniaConsoleRow* row = [[[XeniaConsoleRow alloc] init] autorelease];
  row.title = title;
  row.subtitle = subtitle;
  return row;
}

+ (instancetype)headerWithTitle:(NSString*)title {
  XeniaConsoleRow* row = [XeniaConsoleRow rowWithTitle:title subtitle:nil];
  row->header_ = YES;
  return row;
}

- (instancetype)init {
  if ((self = [super init])) {
    _progress = -1;
    _ringSlot = -1;
  }
  return self;
}

- (BOOL)isHeader {
  return header_;
}

- (void)dealloc {
  [_title release];
  [_subtitle release];
  [_detail release];
  [_image release];
  [_initials release];
  [super dealloc];
}
@end

@implementation XeniaConsoleCard
- (instancetype)init {
  if ((self = [super init])) {
    _ringSlot = -1;
  }
  return self;
}

- (void)dealloc {
  [_image release];
  [_initials release];
  [_title release];
  [_subtitle release];
  [_badge release];
  [_body release];
  [super dealloc];
}
@end

@implementation XeniaConsolePage
- (void)dealloc {
  [_title release];
  [_subtitle release];
  [_tabs release];
  [_rows release];
  [_emptyText release];
  [_card release];
  [_selectLabel release];
  [_xLabel release];
  [_yLabel release];
  [_startLabel release];
  [_backLabel release];
  [_onSelect release];
  [_onX release];
  [_onY release];
  [_onStart release];
  [_onFocus release];
  [_onTab release];
  [_onBack release];
  [_reload release];
  [super dealloc];
}
@end

// ---------------------------------------------------------------------------
// The screen.
// ---------------------------------------------------------------------------
@implementation XeniaConsoleScreenView {
  UIView* backdrop_;
  UIView* panel_;
  UIView* content_;
  NSMutableArray<XeniaConsolePage*>* pages_;
  NSMutableArray<UIControl*>* row_views_;
  UIScrollView* rows_scroll_;
  UIView* card_pane_;
  UIView* legend_;
  UILabel* message_label_;
  // The message sits right of the legend when there's room, so the buttons
  // stay usable.
  BOOL message_beside_legend_;
  UIView* busy_view_;
  BOOL active_;
  BOOL dismissing_;
  BOOL busy_;
  CFTimeInterval input_locked_until_;
  CGSize built_for_size_;
  NSUInteger generation_;
  NSUInteger message_generation_;
  uint16_t prev_buttons_;
  // The height of the shown page's title, above its body.
  CGFloat header_height_;
  // Set while a tab change runs onTab, so the page it puts in place turns in
  // from that side.
  NSInteger pending_tab_step_;
}

@synthesize active = active_;

- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.hidden = YES;
    self.backgroundColor = [UIColor clearColor];
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;

    backdrop_ = [[UIView alloc] initWithFrame:self.bounds];
    backdrop_.backgroundColor = [UIColor colorWithWhite:0 alpha:0.6];
    backdrop_.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self addSubview:backdrop_];

    panel_ = [[UIView alloc] initWithFrame:CGRectZero];
    panel_.layer.cornerRadius = 16;
    panel_.layer.borderWidth = 1;
    panel_.clipsToBounds = YES;
    [self addSubview:panel_];

    pages_ = [[NSMutableArray alloc] init];
    row_views_ = [[NSMutableArray alloc] init];
  }
  return self;
}

- (void)dealloc {
  [backdrop_ release];
  [panel_ release];
  [content_ release];
  [pages_ release];
  [row_views_ release];
  [_soundHandler release];
  [_closeHandler release];
  [super dealloc];
}

- (XeniaConsolePage*)topPage {
  return pages_.lastObject;
}

- (NSUInteger)pageCount {
  return pages_.count;
}

- (PromptPalette)palette {
  return PaletteFor(self.theme);
}

- (void)playSound:(XeniaPromptSound)sound {
  void (^handler)(XeniaPromptSound) = [[_soundHandler retain] autorelease];
  if (handler) {
    handler(sound);
  }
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
  if (!active_ || dismissing_) {
    return;
  }
  if (!CGSizeEqualToSize(built_for_size_, self.bounds.size)) {
    [self buildWithTransition:kTransitionNone];
  } else {
    panel_.center = [self panelCenter];
  }
}

// ---------------------------------------------------------------------------
// Pages.
// ---------------------------------------------------------------------------
- (void)pushPage:(XeniaConsolePage*)page {
  if (!page) {
    return;
  }
  [pages_ addObject:page];
  [self buildWithTransition:active_ ? kTransitionPush : kTransitionNone];
}

- (void)replaceTopPage:(XeniaConsolePage*)page {
  if (!page) {
    return;
  }
  if (pages_.count) {
    [pages_ replaceObjectAtIndex:pages_.count - 1 withObject:page];
  } else {
    [pages_ addObject:page];
  }
  const NSInteger tab_step = pending_tab_step_;
  pending_tab_step_ = 0;
  [self buildWithTransition:!active_ || tab_step == 0
                                ? kTransitionNone
                                : (tab_step > 0 ? kTransitionTabNext : kTransitionTabPrev)];
}

// Puts the shown page's reload in its place, keeping the focus.
- (void)swapInReloadedTop {
  XeniaConsolePage* top = pages_.lastObject;
  XeniaConsolePage* (^reload)(void) = [[top.reload retain] autorelease];
  if (!reload) {
    return;
  }
  XeniaConsolePage* fresh = reload();
  if (!fresh) {
    return;
  }
  if (top.focus >= 0 && top.focus < NSInteger(fresh.rows.count)) {
    fresh.focus = top.focus;
  }
  if (!fresh.reload) {
    fresh.reload = reload;
  }
  [pages_ replaceObjectAtIndex:pages_.count - 1 withObject:fresh];
}

- (void)reloadTopPage {
  if (!active_ || !pages_.count) {
    return;
  }
  [self swapInReloadedTop];
  [self buildWithTransition:kTransitionNone];
}

- (void)popPage {
  if (pages_.count <= 1) {
    [self dismissWithCompletion:nil];
    return;
  }
  [pages_ removeLastObject];
  [self swapInReloadedTop];
  [self buildWithTransition:kTransitionPop];
}

- (void)popToFirstPage {
  if (pages_.count <= 1) {
    return;
  }
  [pages_ removeObjectsInRange:NSMakeRange(1, pages_.count - 1)];
  [self swapInReloadedTop];
  [self buildWithTransition:kTransitionPop];
}

- (CGSize)panelSizeFor:(XeniaConsolePage*)page {
  const CGSize available = [self availableSize];
  const CGFloat width = std::min<CGFloat>(page.card ? 780 : 560, available.width);
  const CGFloat height = std::min<CGFloat>(560, available.height);
  return CGSizeMake(width, height);
}

- (void)buildWithTransition:(ScreenTransition)transition {
  XeniaConsolePage* page = self.topPage;
  if (!page) {
    return;
  }
  busy_ = NO;
  const CGSize size = [self panelSizeFor:page];
  UIView* content = [self buildContentFor:page size:size];
  PromptPalette p = [self palette];
  panel_.backgroundColor = Color(p.panel);
  panel_.layer.borderColor = Color(p.border).CGColor;
  built_for_size_ = self.bounds.size;
  ++generation_;

  UIView* old = content_;
  content_ = [content retain];
  content.frame = CGRectMake(0, 0, size.width, size.height);
  [panel_ addSubview:content];

  if (!active_) {
    // Open, as the 360's Guide does: the screen dims, an empty panel grows
    // out of the middle, then its title and legend appear and the page
    // slides in from the left.
    active_ = YES;
    self.hidden = NO;
    [self.superview bringSubviewToFront:self];
    [old removeFromSuperview];
    [old release];
    [self playSound:XeniaPromptSoundOpen];
    input_locked_until_ = CACurrentMediaTime() + 0.4;
    panel_.transform = CGAffineTransformIdentity;
    panel_.bounds = CGRectMake(0, 0, size.width, size.height);
    panel_.center = [self panelCenter];
    panel_.alpha = 0.4;
    backdrop_.alpha = 0;
    panel_.transform = CGAffineTransformMakeScale(0.55, 0.55);
    [self stageContent:content chromeDelay:0.3 bodyDelay:0.38 bodyShift:-28];
    [UIView animateWithDuration:0.16
                          delay:0
                        options:UIViewAnimationOptionCurveEaseOut
                     animations:^{
                       backdrop_.alpha = 1;
                     }
                     completion:nil];
    [UIView animateWithDuration:0.28
                          delay:0.04
                        options:UIViewAnimationOptionCurveEaseOut |
                                UIViewAnimationOptionBeginFromCurrentState
                     animations:^{
                       panel_.alpha = 1;
                       panel_.transform = CGAffineTransformIdentity;
                     }
                     completion:nil];
    [self notifyFocus];
    return;
  }

  if (transition == kTransitionNone) {
    [old removeFromSuperview];
    [old release];
    panel_.bounds = CGRectMake(0, 0, size.width, size.height);
    panel_.center = [self panelCenter];
    return;
  }

  if (transition == kTransitionTabNext || transition == kTransitionTabPrev) {
    // A tab: the title and legend stay; the old page slides away and the
    // next one slides in from the side it's on.
    input_locked_until_ = CACurrentMediaTime() + 0.18;
    const CGFloat shift = transition == kTransitionTabNext ? 44 : -44;
    [content.superview insertSubview:content belowSubview:old];
    for (UIView* view in content.subviews) {
      if ([self isChrome:view in:content]) {
        continue;
      }
      view.alpha = 0;
      view.transform = CGAffineTransformMakeTranslation(shift, 0);
      [UIView animateWithDuration:0.24
                            delay:0.06
                          options:UIViewAnimationOptionCurveEaseOut |
                                  UIViewAnimationOptionAllowUserInteraction
                       animations:^{
                         view.alpha = 1;
                         view.transform = CGAffineTransformIdentity;
                       }
                       completion:nil];
    }
    for (UIView* view in old.subviews) {
      if ([self isChrome:view in:old]) {
        view.hidden = YES;
        continue;
      }
      [UIView animateWithDuration:0.12
                            delay:0
                          options:UIViewAnimationOptionCurveEaseIn
                       animations:^{
                         view.alpha = 0;
                         view.transform = CGAffineTransformMakeTranslation(-shift, 0);
                       }
                       completion:nil];
    }
    [UIView animateWithDuration:0.24
        delay:0
        options:UIViewAnimationOptionCurveEaseInOut | UIViewAnimationOptionBeginFromCurrentState
        animations:^{
          panel_.bounds = CGRectMake(0, 0, size.width, size.height);
          panel_.center = [self panelCenter];
        }
        completion:^(__unused BOOL finished) {
          [old removeFromSuperview];
        }];
    [old release];
    [self notifyFocus];
    return;
  }

  // Next or previous page: the old page clears, the panel takes its new
  // size while empty, and the new page appears in it as on opening.
  input_locked_until_ = CACurrentMediaTime() + 0.3;
  [UIView animateWithDuration:0.1
      delay:0
      options:UIViewAnimationOptionCurveEaseIn
      animations:^{
        old.alpha = 0;
      }
      completion:^(__unused BOOL finished) {
        [old removeFromSuperview];
      }];
  [UIView animateWithDuration:0.26
                        delay:0.04
                      options:UIViewAnimationOptionCurveEaseInOut |
                              UIViewAnimationOptionBeginFromCurrentState
                   animations:^{
                     panel_.bounds = CGRectMake(0, 0, size.width, size.height);
                     panel_.center = [self panelCenter];
                   }
                   completion:nil];
  [self stageContent:content
         chromeDelay:0.18
           bodyDelay:0.24
           bodyShift:transition == kTransitionPush ? -22 : 22];
  [old release];
  [self notifyFocus];
}

// The page's title and its footer, as against its body (tabs, list, card).
- (BOOL)isChrome:(UIView*)view in:(UIView*)content {
  return CGRectGetMaxY(view.frame) <= header_height_ + 0.5 ||
         CGRectGetMinY(view.frame) >= content.bounds.size.height - 44.5;
}

// Shows a page in two steps: the title and legend fade in, then the body
// slides in by |shift| and fades in.
- (void)stageContent:(UIView*)content
         chromeDelay:(NSTimeInterval)chrome_delay
           bodyDelay:(NSTimeInterval)body_delay
           bodyShift:(CGFloat)shift {
  content.alpha = 1;
  for (UIView* view in content.subviews) {
    const BOOL chrome = [self isChrome:view in:content];
    view.alpha = 0;
    if (!chrome) {
      view.transform = CGAffineTransformMakeTranslation(shift, 0);
    }
    [UIView animateWithDuration:chrome ? 0.18 : 0.26
                          delay:chrome ? chrome_delay : body_delay
                        options:UIViewAnimationOptionCurveEaseOut |
                                UIViewAnimationOptionAllowUserInteraction
                     animations:^{
                       view.alpha = 1;
                       view.transform = CGAffineTransformIdentity;
                     }
                     completion:nil];
  }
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
  const NSUInteger generation = generation_;
  // The page clears first, then the empty panel shrinks back into the
  // middle as the screen brightens.
  [UIView animateWithDuration:0.1
                        delay:0
                      options:UIViewAnimationOptionCurveEaseIn
                   animations:^{
                     content_.alpha = 0;
                   }
                   completion:nil];
  [UIView animateWithDuration:0.2
      delay:0.08
      options:UIViewAnimationOptionCurveEaseIn
      animations:^{
        panel_.alpha = 0;
        backdrop_.alpha = 0;
        panel_.transform = CGAffineTransformMakeScale(0.6, 0.6);
      }
      completion:^(__unused BOOL finished) {
        dismissing_ = NO;
        if (generation != generation_) {
          // A page was pushed during the shrink and owns the panel now.
          if (done) {
            done();
          }
          return;
        }
        [content_ removeFromSuperview];
        [content_ release];
        content_ = nil;
        rows_scroll_ = nil;
        card_pane_ = nil;
        legend_ = nil;
        message_label_ = nil;
        busy_view_ = nil;
        [row_views_ removeAllObjects];
        [pages_ removeAllObjects];
        panel_.transform = CGAffineTransformIdentity;
        active_ = NO;
        busy_ = NO;
        self.hidden = YES;
        void (^closed)(void) = [[_closeHandler retain] autorelease];
        if (closed) {
          closed();
        }
        if (done) {
          done();
        }
      }];
}

// ---------------------------------------------------------------------------
// Building a page.
// ---------------------------------------------------------------------------
- (CGFloat)heightOfRow:(XeniaConsoleRow*)row {
  if (row.isHeader) {
    return 30;
  }
  return row.progress >= 0 ? 64 : 58;
}

- (UIControl*)viewForRow:(XeniaConsoleRow*)row index:(NSInteger)index width:(CGFloat)width {
  PromptPalette p = [self palette];
  const CGFloat height = [self heightOfRow:row];
  UIControl* view =
      [[[UIControl alloc] initWithFrame:CGRectMake(0, 0, width, height)] autorelease];
  view.tag = index;
  if (row.isHeader) {
    UILabel* label = MakeLabel(row.title.uppercaseString,
                               [UIFont systemFontOfSize:11 weight:UIFontWeightBold], p.muted);
    label.frame = CGRectMake(12, 8, width - 24, height - 8);
    [view addSubview:label];
    view.userInteractionEnabled = NO;
    return view;
  }
  view.layer.cornerRadius = 10;
  view.isAccessibilityElement = YES;
  view.accessibilityTraits = UIAccessibilityTraitButton;
  NSMutableArray<NSString*>* spoken = [NSMutableArray arrayWithObject:row.title ?: @""];
  if (row.subtitle.length) {
    [spoken addObject:row.subtitle];
  }
  if (row.detail.length) {
    [spoken addObject:row.detail];
  }
  view.accessibilityLabel = [spoken componentsJoinedByString:@", "];
  [view addTarget:self action:@selector(rowTouchDown:) forControlEvents:UIControlEventTouchDown];
  [view addTarget:self action:@selector(rowTapped:) forControlEvents:UIControlEventTouchUpInside];
  UILongPressGestureRecognizer* hold = [[[UILongPressGestureRecognizer alloc]
      initWithTarget:self
              action:@selector(rowHeld:)] autorelease];
  [view addGestureRecognizer:hold];

  CGFloat text_x = 14;
  UIView* art = MakeArt(row.image, row.initials, row.tileRGB, 42, 8);
  if (art) {
    art.frame = CGRectMake(9, (height - 42) / 2, 42, 42);
    art.userInteractionEnabled = NO;
    art.alpha = row.dimmed ? 0.4 : 1;
    [view addSubview:art];
    text_x = CGRectGetMaxX(art.frame) + 12;
  }

  CGFloat right = width - 14;
  if (row.detail.length) {
    UIFont* font = [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold];
    const CGFloat detail_width = std::min<CGFloat>(TextWidth(row.detail, font), width * 0.4);
    UILabel* detail = MakeLabel(row.detail, font, row.detailAccent ? kAccent : p.muted);
    detail.tag = kRowDetail;
    detail.textAlignment = NSTextAlignmentRight;
    detail.frame = CGRectMake(right - detail_width, 0, detail_width, height);
    [view addSubview:detail];
    right -= detail_width + 10;
  }
  if (row.ringSlot >= 0 && row.ringSlot < 4) {
    XeniaPlayerRingView* ring = [[[XeniaPlayerRingView alloc]
        initWithFrame:CGRectMake(right - 26, (height - 26) / 2, 26, 26)] autorelease];
    ring.opaque = NO;
    ring.backgroundColor = [UIColor clearColor];
    ring.userInteractionEnabled = NO;
    ring.litSlot = row.ringSlot;
    ring.litRGB = kAccent;
    ring.litTextRGB = kAccentText;
    ring.offRGB = p.slot;
    ring.offTextRGB = p.slot_text;
    ring.gapRGB = p.row;
    [view addSubview:ring];
    right -= 26 + 10;
  }

  const CGFloat text_width = std::max<CGFloat>(right - text_x, 40);
  const BOOL has_progress = row.progress >= 0;
  const CGFloat title_height = 21;
  const CGFloat subtitle_height = row.subtitle.length ? 16 : 0;
  const CGFloat progress_height = has_progress ? 12 : 0;
  CGFloat y = (height - title_height - subtitle_height - progress_height) / 2;
  UILabel* title = MakeLabel(row.title, RoundedFont(16, UIFontWeightSemibold),
                             row.dimmed ? p.muted : p.text);
  title.tag = kRowTitle;
  title.frame = CGRectMake(text_x, y, text_width, title_height);
  title.lineBreakMode = NSLineBreakByTruncatingTail;
  [view addSubview:title];
  y += title_height;
  if (row.subtitle.length) {
    UILabel* subtitle = MakeLabel(row.subtitle, [UIFont systemFontOfSize:12], p.muted);
    subtitle.tag = kRowSubtitle;
    subtitle.frame = CGRectMake(text_x, y, text_width, subtitle_height);
    subtitle.lineBreakMode = NSLineBreakByTruncatingTail;
    [view addSubview:subtitle];
    y += subtitle_height;
  }
  if (has_progress) {
    const CGFloat track_width = std::min<CGFloat>(150, text_width);
    UIView* track =
        [[[UIView alloc] initWithFrame:CGRectMake(text_x, y + 4, track_width, 5)] autorelease];
    track.tag = kRowTrack;
    track.layer.cornerRadius = 2.5;
    track.clipsToBounds = YES;
    track.userInteractionEnabled = NO;
    UIView* fill = [[[UIView alloc]
        initWithFrame:CGRectMake(0, 0, track_width * std::min<CGFloat>(row.progress, 1.0), 5)]
        autorelease];
    fill.tag = kRowFill;
    [track addSubview:fill];
    [view addSubview:track];
  }
  return view;
}

- (UIView*)cardViewFor:(XeniaConsoleCard*)card size:(CGSize)size {
  PromptPalette p = [self palette];
  UIView* pane = [[[UIView alloc] initWithFrame:CGRectMake(0, 0, size.width, size.height)]
      autorelease];
  pane.backgroundColor = Color(p.row);
  if (!card) {
    return pane;
  }
  const CGFloat inner = size.width - 40;
  CGFloat y = 22;
  UIView* art = MakeArt(card.image, card.initials, card.tileRGB, 96, 14);
  if (art) {
    art.frame = CGRectMake(20, y, 96, 96);
    [pane addSubview:art];
    if (card.ringSlot >= 0 && card.ringSlot < 4) {
      XeniaPlayerRingView* ring = [[[XeniaPlayerRingView alloc]
          initWithFrame:CGRectMake(CGRectGetMaxX(art.frame) + 14, y + 4, 40, 40)] autorelease];
      ring.opaque = NO;
      ring.backgroundColor = [UIColor clearColor];
      ring.litSlot = card.ringSlot;
      ring.litRGB = kAccent;
      ring.litTextRGB = kAccentText;
      ring.offRGB = p.slot;
      ring.offTextRGB = p.slot_text;
      ring.gapRGB = p.row;
      [pane addSubview:ring];
    }
    y = CGRectGetMaxY(art.frame) + 14;
  }
  if (card.title.length) {
    UIFont* font = RoundedFont(20, UIFontWeightBold);
    UILabel* title = MakeLabel(card.title, font, p.text);
    title.numberOfLines = 2;
    const CGFloat h = std::min<CGFloat>(TextHeight(card.title, font, inner), 52);
    title.frame = CGRectMake(20, y, inner, h);
    [pane addSubview:title];
    y += h + 2;
  }
  if (card.subtitle.length) {
    UILabel* subtitle = MakeLabel(card.subtitle, [UIFont systemFontOfSize:13], p.muted);
    subtitle.frame = CGRectMake(20, y, inner, 18);
    subtitle.lineBreakMode = NSLineBreakByTruncatingTail;
    [pane addSubview:subtitle];
    y += 22;
  }
  if (card.badge.length) {
    UIFont* font = [UIFont systemFontOfSize:11 weight:UIFontWeightBold];
    UILabel* badge = MakeLabel(card.badge, font, kAccentText);
    badge.textAlignment = NSTextAlignmentCenter;
    badge.backgroundColor = Color(kAccent);
    badge.layer.cornerRadius = 9;
    badge.clipsToBounds = YES;
    badge.frame = CGRectMake(20, y + 2, TextWidth(card.badge, font) + 16, 18);
    [pane addSubview:badge];
    y += 28;
  }
  if (card.body.length) {
    UIFont* font = [UIFont systemFontOfSize:14];
    UILabel* body = MakeLabel(card.body, font, p.text);
    body.numberOfLines = 0;
    const CGFloat room = std::max<CGFloat>(size.height - y - 14, 0);
    body.frame = CGRectMake(20, y + 6, inner, std::min(room, TextHeight(card.body, font, inner)));
    [pane addSubview:body];
  }
  return pane;
}

- (UIControl*)legendItem:(NSString*)glyph label:(NSString*)text tag:(NSInteger)tag {
  PromptPalette p = [self palette];
  UIControl* item = [[[UIControl alloc] init] autorelease];
  item.tag = tag;
  UIView* badge = MakeGlyph(glyph, p, 22);
  UILabel* label =
      MakeLabel(text, [UIFont systemFontOfSize:13 weight:UIFontWeightMedium], p.foot_text);
  const CGFloat label_width = TextWidth(text, label.font);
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

- (UIView*)buildContentFor:(XeniaConsolePage*)page size:(CGSize)size {
  PromptPalette p = [self palette];
  const CGFloat width = size.width;
  UIView* content = [[[UIView alloc] init] autorelease];
  [row_views_ removeAllObjects];

  // Header.
  const CGFloat header_height = page.subtitle.length ? 64 : 52;
  header_height_ = header_height;
  UILabel* title = MakeLabel(page.title, RoundedFont(22, UIFontWeightBold), p.text);
  title.lineBreakMode = NSLineBreakByTruncatingTail;
  if (page.subtitle.length) {
    title.frame = CGRectMake(22, 10, width - 44, 27);
    UILabel* subtitle = MakeLabel(page.subtitle, [UIFont systemFontOfSize:13], p.muted);
    subtitle.frame = CGRectMake(22, 37, width - 44, 18);
    subtitle.lineBreakMode = NSLineBreakByTruncatingTail;
    [content addSubview:subtitle];
  } else {
    title.frame = CGRectMake(22, 0, width - 44, header_height);
  }
  [content addSubview:title];
  CGFloat y = header_height;

  // Tabs, between the LB and RB glyphs.
  if (page.tabs.count) {
    UIView* strip = [[[UIView alloc] initWithFrame:CGRectMake(0, y, width, 42)] autorelease];
    UIView* lb = MakeGlyph(@"LB", p, 22);
    lb.frame = CGRectMake(16, (42 - lb.bounds.size.height) / 2, lb.bounds.size.width,
                          lb.bounds.size.height);
    UIView* rb = MakeGlyph(@"RB", p, 22);
    rb.frame = CGRectMake(width - 16 - rb.bounds.size.width, (42 - rb.bounds.size.height) / 2,
                          rb.bounds.size.width, rb.bounds.size.height);
    [strip addSubview:lb];
    [strip addSubview:rb];
    const CGFloat left = CGRectGetMaxX(lb.frame) + 10;
    const CGFloat room = CGRectGetMinX(rb.frame) - 10 - left;
    const CGFloat tab_width = room / page.tabs.count;
    UIFont* font = [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold];
    for (NSUInteger i = 0; i < page.tabs.count; ++i) {
      const BOOL selected = NSInteger(i) == page.tab;
      UIControl* tab = [[[UIControl alloc]
          initWithFrame:CGRectMake(left + tab_width * i + 2, 6, tab_width - 4, 30)] autorelease];
      tab.tag = kTabBase + NSInteger(i);
      tab.layer.cornerRadius = 15;
      tab.backgroundColor = selected ? Color(kAccent) : [UIColor clearColor];
      tab.isAccessibilityElement = YES;
      tab.accessibilityLabel = page.tabs[i];
      tab.accessibilityTraits =
          UIAccessibilityTraitButton | (selected ? UIAccessibilityTraitSelected : 0);
      UILabel* label = MakeLabel(page.tabs[i], font, selected ? kAccentText : p.muted);
      label.textAlignment = NSTextAlignmentCenter;
      label.lineBreakMode = NSLineBreakByTruncatingTail;
      label.frame = CGRectInset(tab.bounds, 6, 0);
      label.userInteractionEnabled = NO;
      [tab addSubview:label];
      [tab addTarget:self action:@selector(tabTapped:) forControlEvents:UIControlEventTouchUpInside];
      [strip addSubview:tab];
    }
    [content addSubview:strip];
    y += 42;
  }
  UIView* header_line = [[[UIView alloc] initWithFrame:CGRectMake(0, y, width, 1)] autorelease];
  header_line.backgroundColor = Color(p.border);
  [content addSubview:header_line];
  y += 1;

  // The list, and the card at its right.
  const CGFloat body_height = std::max<CGFloat>(size.height - y - 44, 60);
  const CGFloat list_width = page.card ? std::floor(width * 0.56) : width;
  NSArray<XeniaConsoleRow*>* rows = page.rows;
  NSInteger focus = page.focus;
  if (focus < 0 || focus >= NSInteger(rows.count) || rows[focus].isHeader) {
    focus = [self nextFocusableIn:page from:0 step:1];
  }
  page.focus = focus;
  UIScrollView* scroll = [[[UIScrollView alloc]
      initWithFrame:CGRectMake(0, y, list_width, body_height)] autorelease];
  CGFloat row_y = 10;
  for (NSUInteger i = 0; i < rows.count; ++i) {
    UIControl* row_view = [self viewForRow:rows[i] index:NSInteger(i) width:list_width - 20];
    CGRect frame = row_view.frame;
    frame.origin = CGPointMake(10, row_y);
    row_view.frame = frame;
    [scroll addSubview:row_view];
    [row_views_ addObject:row_view];
    row_y += frame.size.height + 6;
  }
  scroll.contentSize = CGSizeMake(list_width, row_y + 4);
  scroll.showsVerticalScrollIndicator = row_y > body_height;
  [content addSubview:scroll];
  rows_scroll_ = scroll;
  if (!rows.count && page.emptyText.length) {
    UILabel* empty = MakeLabel(page.emptyText, [UIFont systemFontOfSize:15], p.muted);
    empty.numberOfLines = 0;
    empty.textAlignment = NSTextAlignmentCenter;
    empty.frame = CGRectMake(24, y, list_width - 48, body_height);
    [content addSubview:empty];
  }
  card_pane_ = nil;
  if (page.card) {
    UIView* line = [[[UIView alloc] initWithFrame:CGRectMake(list_width, y, 1, body_height)]
        autorelease];
    line.backgroundColor = Color(p.border);
    [content addSubview:line];
    UIView* card =
        [self cardViewFor:page.card size:CGSizeMake(width - list_width - 1, body_height)];
    card.frame = CGRectMake(list_width + 1, y, width - list_width - 1, body_height);
    [content addSubview:card];
    card_pane_ = card;
  }
  y += body_height;

  // Footer: the legend, a message line and a busy line.
  UIView* footer = [[[UIView alloc] initWithFrame:CGRectMake(0, y, width, 44)] autorelease];
  footer.backgroundColor = Color(p.footer);
  UIView* footer_line = [[[UIView alloc] initWithFrame:CGRectMake(0, 0, width, 1)] autorelease];
  footer_line.backgroundColor = Color(p.border);
  [footer addSubview:footer_line];
  UIView* legend = [[[UIView alloc] initWithFrame:footer.bounds] autorelease];
  NSMutableArray<UIControl*>* items = [NSMutableArray array];
  if (page.onSelect && rows.count) {
    [items addObject:[self legendItem:@"A" label:page.selectLabel ?: @"Select" tag:kLegendSelect]];
  }
  if (page.onX && page.xLabel.length) {
    [items addObject:[self legendItem:@"X" label:page.xLabel tag:kLegendX]];
  }
  if (page.onY && page.yLabel.length) {
    [items addObject:[self legendItem:@"Y" label:page.yLabel tag:kLegendY]];
  }
  if (page.onStart && page.startLabel.length) {
    [items addObject:[self legendItem:@"START" label:page.startLabel tag:kLegendStart]];
  }
  [items addObject:[self legendItem:@"B"
                              label:page.backLabel ?: (pages_.count > 1 ? @"Back" : @"Close")
                                tag:kLegendBack]];
  CGFloat x = 20;
  for (UIControl* item in items) {
    CGRect frame = item.frame;
    if (x + frame.size.width > width - 12) {
      break;
    }
    frame.origin = CGPointMake(x, 4);
    item.frame = frame;
    [legend addSubview:item];
    x += frame.size.width + 18;
  }
  [footer addSubview:legend];
  legend_ = legend;

  UILabel* message =
      MakeLabel(@"", [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold], p.foot_text);
  // Right of the legend's buttons, right-aligned; over them only when the
  // footer is too narrow.
  const CGFloat message_x = std::max<CGFloat>(x, 20);
  message_beside_legend_ = width - 20 - message_x >= 160;
  if (message_beside_legend_) {
    message.frame = CGRectMake(message_x, 0, width - 20 - message_x, 44);
    message.textAlignment = NSTextAlignmentRight;
    message.adjustsFontSizeToFitWidth = YES;
    message.minimumScaleFactor = 0.75;
  } else {
    message.frame = CGRectMake(20, 0, width - 40, 44);
  }
  message.hidden = YES;
  [footer addSubview:message];
  message_label_ = message;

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
  busy_label.tag = 1;
  busy_label.frame = CGRectMake(52, 0, width - 64, 44);
  [busy addSubview:busy_label];
  [footer addSubview:busy];
  busy_view_ = busy;
  [content addSubview:footer];

  [self applyFocusScroll:NO];
  return content;
}

- (void)setCard:(XeniaConsoleCard*)card {
  XeniaConsolePage* page = self.topPage;
  if (!page || !page.card || !card_pane_) {
    page.card = card;
    return;
  }
  page.card = card;
  UIView* replacement = [self cardViewFor:card size:card_pane_.bounds.size];
  replacement.frame = card_pane_.frame;
  [card_pane_.superview insertSubview:replacement aboveSubview:card_pane_];
  [card_pane_ removeFromSuperview];
  card_pane_ = replacement;
}

// ---------------------------------------------------------------------------
// Focus and actions.
// ---------------------------------------------------------------------------
- (NSInteger)nextFocusableIn:(XeniaConsolePage*)page from:(NSInteger)index step:(NSInteger)step {
  NSArray<XeniaConsoleRow*>* rows = page.rows;
  for (NSInteger i = index; i >= 0 && i < NSInteger(rows.count); i += step) {
    if (!rows[i].isHeader) {
      return i;
    }
  }
  return -1;
}

- (void)applyFocusScroll:(BOOL)animated {
  PromptPalette p = [self palette];
  XeniaConsolePage* page = self.topPage;
  NSArray<XeniaConsoleRow*>* rows = page.rows;
  for (UIControl* view in row_views_) {
    const NSInteger index = view.tag;
    if (index < 0 || index >= NSInteger(rows.count) || rows[index].isHeader) {
      continue;
    }
    XeniaConsoleRow* row = rows[index];
    const BOOL focused = index == page.focus;
    view.backgroundColor = Color(focused ? kAccent : p.row);
    view.accessibilityTraits =
        UIAccessibilityTraitButton | (focused ? UIAccessibilityTraitSelected : 0);
    UILabel* title = (UILabel*)[view viewWithTag:kRowTitle];
    title.textColor = Color(focused ? kAccentText : (row.dimmed ? p.muted : p.text));
    UILabel* subtitle = (UILabel*)[view viewWithTag:kRowSubtitle];
    subtitle.textColor = Color(focused ? kAccentMuted : p.muted);
    UILabel* detail = (UILabel*)[view viewWithTag:kRowDetail];
    detail.textColor =
        Color(focused ? kAccentText : (row.detailAccent ? kAccent : p.muted));
    UIView* track = [view viewWithTag:kRowTrack];
    track.backgroundColor = focused ? Color(kAccentText, 0.25) : Color(p.track);
    UIView* fill = [view viewWithTag:kRowFill];
    fill.backgroundColor = Color(focused ? kAccentText : kAccent);
    if (focused) {
      [rows_scroll_ scrollRectToVisible:CGRectInset(view.frame, 0, -10) animated:animated];
    }
  }
}

- (void)notifyFocus {
  XeniaConsolePage* page = self.topPage;
  void (^handler)(NSInteger) = [[page.onFocus retain] autorelease];
  if (handler && page.focus >= 0) {
    handler(page.focus);
  }
}

- (void)moveFocus:(NSInteger)step {
  XeniaConsolePage* page = self.topPage;
  const NSInteger next = [self nextFocusableIn:page from:page.focus + step step:step];
  if (next < 0 || next == page.focus) {
    return;
  }
  page.focus = next;
  [self applyFocusScroll:YES];
  [self playSound:XeniaPromptSoundNavigate];
  [self notifyFocus];
}

- (void)switchTab:(NSInteger)step {
  XeniaConsolePage* page = self.topPage;
  const NSInteger count = NSInteger(page.tabs.count);
  if (count < 2 || !page.onTab) {
    return;
  }
  const NSInteger next = (page.tab + step + count) % count;
  [self playSound:XeniaPromptSoundNavigate];
  void (^handler)(NSInteger) = [[page.onTab retain] autorelease];
  pending_tab_step_ = step;
  handler(next);
  pending_tab_step_ = 0;
}

- (void)runRowAction:(void (^)(NSInteger))action {
  XeniaConsolePage* page = self.topPage;
  if (!action || page.focus < 0 || page.focus >= NSInteger(page.rows.count)) {
    return;
  }
  void (^handler)(NSInteger) = [[action retain] autorelease];
  [self playSound:XeniaPromptSoundInput];
  handler(page.focus);
}

- (void)runBack {
  XeniaConsolePage* page = self.topPage;
  void (^handler)(void) = [[page.onBack retain] autorelease];
  [self playSound:XeniaPromptSoundInput];
  if (handler) {
    handler();
  } else {
    [self popPage];
  }
}

- (void)rowTouchDown:(UIControl*)sender {
  if ([self inputLocked]) {
    return;
  }
  XeniaConsolePage* page = self.topPage;
  if (page.focus != sender.tag) {
    page.focus = sender.tag;
    [self applyFocusScroll:NO];
    [self notifyFocus];
  }
}

- (void)rowTapped:(UIControl*)sender {
  if ([self inputLocked]) {
    return;
  }
  self.topPage.focus = sender.tag;
  [self applyFocusScroll:NO];
  [self runRowAction:self.topPage.onSelect];
}

- (void)rowHeld:(UILongPressGestureRecognizer*)recognizer {
  if (recognizer.state != UIGestureRecognizerStateBegan || [self inputLocked]) {
    return;
  }
  XeniaConsolePage* page = self.topPage;
  page.focus = recognizer.view.tag;
  [self applyFocusScroll:NO];
  [self notifyFocus];
  [self runRowAction:page.onStart];
}

- (void)tabTapped:(UIControl*)sender {
  if ([self inputLocked]) {
    return;
  }
  XeniaConsolePage* page = self.topPage;
  const NSInteger index = sender.tag - kTabBase;
  if (index != page.tab && page.onTab) {
    [self playSound:XeniaPromptSoundNavigate];
    void (^handler)(NSInteger) = [[page.onTab retain] autorelease];
    pending_tab_step_ = index > page.tab ? 1 : -1;
    handler(index);
    pending_tab_step_ = 0;
  }
}

- (void)legendTapped:(UIControl*)sender {
  if ([self inputLocked]) {
    return;
  }
  XeniaConsolePage* page = self.topPage;
  switch (sender.tag) {
    case kLegendSelect:
      [self runRowAction:page.onSelect];
      break;
    case kLegendX:
      [self runRowAction:page.onX];
      break;
    case kLegendY:
      [self runRowAction:page.onY];
      break;
    case kLegendStart:
      [self runRowAction:page.onStart];
      break;
    case kLegendBack:
      [self runBack];
      break;
    default:
      break;
  }
}

- (void)showMessage:(NSString*)message {
  if (!message_label_) {
    return;
  }
  message_label_.text = message;
  message_label_.hidden = NO;
  legend_.hidden = !message_beside_legend_ || busy_;
  const NSUInteger generation = ++message_generation_;
  UILabel* label = message_label_;
  UIView* legend = legend_;
  const NSUInteger page_generation = generation_;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(2.8 * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   if (generation != message_generation_ || page_generation != generation_) {
                     return;
                   }
                   label.hidden = YES;
                   legend.hidden = busy_;
                 });
}

- (void)showBusy:(NSString*)message {
  busy_ = YES;
  UILabel* label = (UILabel*)[busy_view_ viewWithTag:1];
  label.text = message;
  busy_view_.hidden = NO;
  legend_.hidden = YES;
  message_label_.hidden = YES;
}

- (void)hideBusy {
  busy_ = NO;
  busy_view_.hidden = YES;
  legend_.hidden = NO;
}

- (void)handleControllerState:(const xe::hid::X_INPUT_STATE&)state
                      actions:(const xe::ui::apple::ControllerActionSet&)actions {
  const uint16_t pressed = state.gamepad.buttons & ~prev_buttons_;
  prev_buttons_ = state.gamepad.buttons;
  if ([self inputLocked]) {
    return;
  }
  XeniaConsolePage* page = self.topPage;
  if (actions.guide) {
    [self dismissWithCompletion:nil];
    return;
  }
  if (actions.navigate_up) {
    [self moveFocus:-1];
  } else if (actions.navigate_down) {
    [self moveFocus:1];
  }
  if (actions.section_prev || (page.tabs.count && actions.navigate_left)) {
    [self switchTab:-1];
    return;
  }
  if (actions.section_next || (page.tabs.count && actions.navigate_right)) {
    [self switchTab:1];
    return;
  }
  if (actions.accept) {
    [self runRowAction:page.onSelect];
  } else if (actions.back) {
    [self runBack];
  } else if (actions.context) {
    [self runRowAction:page.onX];
  } else if (actions.quick_action) {
    [self runRowAction:page.onY];
  } else if (pressed & xe::hid::X_INPUT_GAMEPAD_START) {
    [self runRowAction:page.onStart];
  }
}

@end

// ---------------------------------------------------------------------------
// The achievement pop-up.
// ---------------------------------------------------------------------------
namespace {

// The trophy drawn in the circle until the achievement's icon flips in.
UIImage* TrophyImage(CGFloat size) {
  UIGraphicsImageRenderer* renderer =
      [[[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(size, size)] autorelease];
  return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
    const CGFloat s = size / 24;
    UIBezierPath* path = [UIBezierPath bezierPath];
    // Cup.
    [path moveToPoint:CGPointMake(8 * s, 4 * s)];
    [path addLineToPoint:CGPointMake(16 * s, 4 * s)];
    [path addLineToPoint:CGPointMake(16 * s, 9 * s)];
    [path addArcWithCenter:CGPointMake(12 * s, 9 * s)
                    radius:4 * s
                startAngle:0
                  endAngle:static_cast<CGFloat>(M_PI)
                 clockwise:YES];
    [path closePath];
    // Handles.
    [path moveToPoint:CGPointMake(8 * s, 6 * s)];
    [path addLineToPoint:CGPointMake(5 * s, 6 * s)];
    [path addQuadCurveToPoint:CGPointMake(8 * s, 10 * s) controlPoint:CGPointMake(5 * s, 10 * s)];
    [path moveToPoint:CGPointMake(16 * s, 6 * s)];
    [path addLineToPoint:CGPointMake(19 * s, 6 * s)];
    [path addQuadCurveToPoint:CGPointMake(16 * s, 10 * s)
                 controlPoint:CGPointMake(19 * s, 10 * s)];
    // Stem and base.
    [path moveToPoint:CGPointMake(12 * s, 13 * s)];
    [path addLineToPoint:CGPointMake(12 * s, 17 * s)];
    [path moveToPoint:CGPointMake(8 * s, 20 * s)];
    [path addLineToPoint:CGPointMake(16 * s, 20 * s)];
    path.lineWidth = 2 * s;
    path.lineCapStyle = kCGLineCapRound;
    path.lineJoinStyle = kCGLineJoinRound;
    [Color(kAccentText) setStroke];
    [path stroke];
  }];
}

}  // namespace

@implementation XeniaAchievementToastView

+ (void)showInView:(UIView*)host
              name:(NSString*)name
        gamerscore:(uint32_t)gamerscore
              icon:(UIImage*)icon
             theme:(XeniaPromptTheme)theme
          atBottom:(BOOL)at_bottom
        completion:(void (^)(void))completion {
  void (^done)(void) = [[completion copy] autorelease];
  if (!host) {
    if (done) {
      done();
    }
    return;
  }
  PromptPalette p = PaletteFor(theme);
  const CGFloat height = 64;
  const CGFloat circle = 52;

  NSString* heading = @"Achievement unlocked";
  NSString* line = [NSString stringWithFormat:@"%u G · %@", gamerscore, name ?: @""];
  UIFont* heading_font = [UIFont systemFontOfSize:12 weight:UIFontWeightSemibold];
  UIFont* line_font = RoundedFont(16, UIFontWeightBold);
  const CGFloat text_width =
      std::max(TextWidth(heading, heading_font), TextWidth(line, line_font));
  const CGFloat max_width = std::min<CGFloat>(440, host.bounds.size.width - 32);
  const CGFloat full_width =
      std::min(max_width, std::max<CGFloat>(260, 5 + circle + 14 + text_width + 22));

  XeniaAchievementToastView* toast = [[[XeniaAchievementToastView alloc]
      initWithFrame:CGRectMake(0, 0, height, height)] autorelease];
  toast.userInteractionEnabled = NO;
  toast.backgroundColor = Color(theme == XeniaPromptThemeLight ? 0xFFFFFF : 0x1B2029);
  toast.layer.cornerRadius = height / 2;
  toast.layer.borderWidth = 1;
  toast.layer.borderColor = Color(p.border).CGColor;
  toast.layer.shadowColor = [UIColor blackColor].CGColor;
  toast.layer.shadowOpacity = 0.45;
  toast.layer.shadowRadius = 18;
  toast.layer.shadowOffset = CGSizeMake(0, 10);
  toast.isAccessibilityElement = YES;
  toast.accessibilityLabel = [NSString stringWithFormat:@"%@: %@", heading, line];

  // The clipped inside, so the shadow stays outside.
  UIView* inside = [[[UIView alloc] initWithFrame:toast.bounds] autorelease];
  inside.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  inside.layer.cornerRadius = height / 2;
  inside.clipsToBounds = YES;
  [toast addSubview:inside];

  UIView* shine = [[[UIView alloc] initWithFrame:CGRectMake(-90, 0, 80, height)] autorelease];
  CAGradientLayer* shine_gradient = [CAGradientLayer layer];
  shine_gradient.frame = shine.bounds;
  shine_gradient.startPoint = CGPointMake(0, 0.5);
  shine_gradient.endPoint = CGPointMake(1, 0.5);
  shine_gradient.colors = @[
    (id)[UIColor colorWithWhite:1 alpha:0].CGColor, (id)[UIColor colorWithWhite:1 alpha:0.16].CGColor,
    (id)[UIColor colorWithWhite:1 alpha:0].CGColor
  ];
  [shine.layer addSublayer:shine_gradient];
  [inside addSubview:shine];

  UIView* disc = [[[UIView alloc]
      initWithFrame:CGRectMake(6, (height - circle) / 2, circle, circle)] autorelease];
  disc.backgroundColor = Color(kAccent);
  disc.layer.cornerRadius = circle / 2;
  [inside addSubview:disc];
  UIImageView* trophy = [[[UIImageView alloc] initWithImage:TrophyImage(28)] autorelease];
  trophy.frame = CGRectMake((circle - 28) / 2, (circle - 28) / 2, 28, 28);
  [disc addSubview:trophy];
  UIImageView* icon_view = [[[UIImageView alloc] initWithImage:icon] autorelease];
  icon_view.frame = CGRectMake(4, 4, circle - 8, circle - 8);
  icon_view.layer.cornerRadius = (circle - 8) / 2;
  icon_view.clipsToBounds = YES;
  icon_view.contentMode = UIViewContentModeScaleAspectFill;
  icon_view.hidden = YES;
  [disc addSubview:icon_view];

  // The ring that pulses out of the circle as it widens.
  CAShapeLayer* ring = [CAShapeLayer layer];
  ring.frame = disc.frame;
  ring.path = [UIBezierPath bezierPathWithOvalInRect:CGRectMake(0, 0, circle, circle)].CGPath;
  ring.fillColor = [UIColor clearColor].CGColor;
  ring.strokeColor = Color(kAccent).CGColor;
  ring.lineWidth = 3;
  ring.opacity = 0;
  [toast.layer addSublayer:ring];

  UIView* text = [[[UIView alloc]
      initWithFrame:CGRectMake(6 + circle + 14, 0, full_width - (6 + circle + 14) - 18, height)]
      autorelease];
  text.alpha = 0;
  UILabel* heading_label = MakeLabel(heading, heading_font, p.muted);
  heading_label.frame = CGRectMake(0, 12, text.bounds.size.width, 16);
  UILabel* line_label = MakeLabel(line, line_font, p.text);
  line_label.lineBreakMode = NSLineBreakByTruncatingTail;
  line_label.frame = CGRectMake(0, 30, text.bounds.size.width, 22);
  [text addSubview:heading_label];
  [text addSubview:line_label];
  [inside addSubview:text];

  [host addSubview:toast];
  const UIEdgeInsets insets = host.safeAreaInsets;
  const CGFloat center_x = insets.left + (host.bounds.size.width - insets.left - insets.right) / 2;
  const CGFloat center_y = at_bottom ? host.bounds.size.height - insets.bottom - 24 - height / 2
                                     : insets.top + 14 + height / 2;
  toast.center = CGPointMake(center_x, center_y);
  toast.autoresizingMask = UIViewAutoresizingFlexibleLeftMargin |
                           UIViewAutoresizingFlexibleRightMargin |
                           (at_bottom ? UIViewAutoresizingFlexibleTopMargin
                                      : UIViewAutoresizingFlexibleBottomMargin);

  // 0.0 s: the circle pops in.
  toast.transform = CGAffineTransformMakeScale(0.2, 0.2);
  toast.alpha = 0;
  [UIView animateWithDuration:0.36
                        delay:0
       usingSpringWithDamping:0.55
        initialSpringVelocity:0.8
                      options:0
                   animations:^{
                     toast.transform = CGAffineTransformIdentity;
                     toast.alpha = 1;
                   }
                   completion:nil];

  // 0.4 s: it widens into the pill and the ring pulses.
  [UIView animateWithDuration:0.42
                        delay:0.4
       usingSpringWithDamping:0.82
        initialSpringVelocity:0
                      options:0
                   animations:^{
                     toast.bounds = CGRectMake(0, 0, full_width, height);
                   }
                   completion:nil];
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(0.4 * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   CABasicAnimation* grow = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
                   grow.fromValue = @1.0;
                   grow.toValue = @1.7;
                   CABasicAnimation* fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
                   fade.fromValue = @0.9;
                   fade.toValue = @0.0;
                   CAAnimationGroup* pulse = [CAAnimationGroup animation];
                   pulse.animations = @[ grow, fade ];
                   pulse.duration = 0.6;
                   pulse.timingFunction =
                       [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
                   [ring addAnimation:pulse forKey:@"pulse"];
                 });

  // 0.8 s: the text slides in, the shine sweeps and the trophy flips to the
  // achievement's icon.
  text.transform = CGAffineTransformMakeTranslation(16, 0);
  [UIView animateWithDuration:0.3
                        delay:0.8
                      options:UIViewAnimationOptionCurveEaseOut
                   animations:^{
                     text.alpha = 1;
                     text.transform = CGAffineTransformIdentity;
                   }
                   completion:nil];
  [UIView animateWithDuration:0.9
                        delay:0.85
                      options:UIViewAnimationOptionCurveEaseInOut
                   animations:^{
                     shine.frame = CGRectMake(full_width + 10, 0, 80, height);
                   }
                   completion:nil];
  if (icon) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(0.8 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
                     [UIView transitionWithView:disc
                                       duration:0.4
                                        options:UIViewAnimationOptionTransitionFlipFromLeft
                                     animations:^{
                                       trophy.hidden = YES;
                                       icon_view.hidden = NO;
                                     }
                                     completion:nil];
                   });
  }

  // 4.6 s: it folds back into the circle and goes.
  dispatch_after(
      dispatch_time(DISPATCH_TIME_NOW, int64_t(4.6 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        [UIView animateWithDuration:0.2
                         animations:^{
                           text.alpha = 0;
                         }];
        [UIView animateWithDuration:0.4
            delay:0.1
            usingSpringWithDamping:1
            initialSpringVelocity:0
            options:0
            animations:^{
              toast.bounds = CGRectMake(0, 0, height, height);
            }
            completion:^(__unused BOOL finished) {
              [UIView animateWithDuration:0.3
                  animations:^{
                    toast.transform = CGAffineTransformMakeScale(0.2, 0.2);
                    toast.alpha = 0;
                  }
                  completion:^(__unused BOOL gone) {
                    [toast removeFromSuperview];
                    if (done) {
                      done();
                    }
                  }];
            }];
      });
}

@end
