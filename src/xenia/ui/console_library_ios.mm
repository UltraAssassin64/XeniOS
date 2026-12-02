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

#import "xenia/ui/console_library_ios.h"
#import "xenia/ui/console_style_ios.h"

#include <algorithm>
#include <cmath>

namespace {

// Tags inside a game's view. A game view's own tag is its index.
constexpr NSInteger kCover = 40001;
constexpr NSInteger kTitle = 40002;
constexpr NSInteger kMeta = 40003;
constexpr NSInteger kLayoutButtonBase = 41000;

constexpr CGFloat kPad = 22;
constexpr CGFloat kGap = 16;
constexpr CGFloat kLabelArea = 46;
constexpr NSInteger kShelfColumns = 4;

// A cover: the image, else a tile with the initials.
UIView* MakeCover(XeniaConsoleLibraryGame* game) {
  if (game.image) {
    UIImageView* view = [[[UIImageView alloc] initWithImage:game.image] autorelease];
    view.contentMode = UIViewContentModeScaleAspectFill;
    view.clipsToBounds = YES;
    return view;
  }
  UILabel* tile =
      MakeLabel(game.initials.length ? game.initials : @"?",
                RoundedFont(22, UIFontWeightBold), 0xFFFFFF);
  tile.textAlignment = NSTextAlignmentCenter;
  tile.backgroundColor = Color(game.tileRGB ? game.tileRGB : 0x3A4554);
  tile.clipsToBounds = YES;
  return tile;
}

}  // namespace

@implementation XeniaConsoleLibraryGame
- (instancetype)init {
  if ((self = [super init])) {
    _progress = -1;
  }
  return self;
}

- (void)dealloc {
  [_title release];
  [_subtitle release];
  [_status release];
  [_image release];
  [_initials release];
  [super dealloc];
}
@end

@implementation XeniaConsoleLibraryView {
  NSArray<XeniaConsoleLibraryGame*>* games_;
  NSInteger focus_;
  UIView* header_;
  UIView* body_;
  UIView* footer_;
  UILabel* status_label_;
  // Cards: one view per game, laid out by layoutCards:.
  NSMutableArray<UIControl*>* card_views_;
  // Shelf: the large game and the grid.
  UIView* hero_;
  UIScrollView* grid_;
  NSMutableArray<UIControl*>* grid_views_;
  NSString* profile_name_;
  NSString* profile_score_;
  UIImage* profile_image_;
  NSString* profile_initials_;
  uint32_t profile_rgb_;
  NSInteger pan_start_focus_;
  uint16_t prev_buttons_;
  CGSize built_for_size_;
}

@synthesize focus = focus_;

- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    card_views_ = [[NSMutableArray alloc] init];
    grid_views_ = [[NSMutableArray alloc] init];
    games_ = [[NSArray alloc] init];
    _emptyText = [@"No games yet. Press X or + to add one." copy];
  }
  return self;
}

- (void)dealloc {
  [games_ release];
  [header_ release];
  [body_ release];
  [footer_ release];
  [card_views_ release];
  [grid_views_ release];
  [profile_name_ release];
  [profile_score_ release];
  [profile_image_ release];
  [profile_initials_ release];
  [_statusText release];
  [_emptyText release];
  [_soundHandler release];
  [_onPlay release];
  [_onOptions release];
  [_onFocus release];
  [_onProfiles release];
  [_onImport release];
  [_onSettings release];
  [_onGuide release];
  [_onLayout release];
  [super dealloc];
}

- (NSUInteger)gameCount {
  return games_.count;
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

- (void)run:(void (^)(void))action {
  void (^handler)(void) = [[action retain] autorelease];
  if (handler) {
    [self playSound:XeniaPromptSoundInput];
    handler();
  }
}

- (void)runIndex:(void (^)(NSInteger))action {
  void (^handler)(NSInteger) = [[action retain] autorelease];
  if (handler && focus_ >= 0 && focus_ < NSInteger(games_.count)) {
    [self playSound:XeniaPromptSoundInput];
    handler(focus_);
  }
}

// ---------------------------------------------------------------------------
// Data.
// ---------------------------------------------------------------------------
- (void)setGames:(NSArray<XeniaConsoleLibraryGame*>*)games focus:(NSInteger)focus {
  [games_ release];
  games_ = [games copy] ?: [[NSArray alloc] init];
  focus_ = games_.count ? std::clamp<NSInteger>(focus, 0, NSInteger(games_.count) - 1) : -1;
  [self rebuild];
}

- (void)setTheme:(XeniaPromptTheme)theme {
  if (theme == _theme) {
    return;
  }
  _theme = theme;
  [self rebuild];
}

- (void)setLayout:(XeniaConsoleLibraryLayout)layout {
  if (layout == _layout) {
    return;
  }
  _layout = layout;
  [self rebuild];
}

- (void)setStatusText:(NSString*)status_text {
  if (status_text == _statusText || [status_text isEqualToString:_statusText]) {
    return;
  }
  [_statusText release];
  _statusText = [status_text copy];
  status_label_.text = _statusText;
}

- (void)setProfileName:(NSString*)name
            gamerscore:(NSString*)gamerscore
                 image:(UIImage*)image
              initials:(NSString*)initials
               tileRGB:(uint32_t)tile_rgb {
  [profile_name_ release];
  profile_name_ = [name copy];
  [profile_score_ release];
  profile_score_ = [gamerscore copy];
  [profile_image_ release];
  profile_image_ = [image retain];
  [profile_initials_ release];
  profile_initials_ = [initials copy];
  profile_rgb_ = tile_rgb;
  [self rebuildHeader];
}

- (void)setFocusIndex:(NSInteger)focus animated:(BOOL)animated {
  if (!games_.count) {
    return;
  }
  focus = std::clamp<NSInteger>(focus, 0, NSInteger(games_.count) - 1);
  if (focus == focus_) {
    return;
  }
  focus_ = focus;
  [self playSound:XeniaPromptSoundNavigate];
  if (self.layout == XeniaConsoleLibraryLayoutCards) {
    [self layoutCards:animated];
  } else {
    [self updateShelf:animated];
  }
  void (^handler)(NSInteger) = [[_onFocus retain] autorelease];
  if (handler) {
    handler(focus_);
  }
}

// ---------------------------------------------------------------------------
// Building.
// ---------------------------------------------------------------------------
- (void)layoutSubviews {
  [super layoutSubviews];
  if (!CGSizeEqualToSize(built_for_size_, self.bounds.size)) {
    [self rebuild];
  }
}

- (CGRect)safeBounds {
  UIEdgeInsets insets = self.safeAreaInsets;
  return UIEdgeInsetsInsetRect(self.bounds, UIEdgeInsetsMake(insets.top, insets.left,
                                                             insets.bottom, insets.right));
}

- (void)safeAreaInsetsDidChange {
  [super safeAreaInsetsDidChange];
  [self rebuild];
}

- (void)rebuild {
  built_for_size_ = self.bounds.size;
  PromptPalette p = [self palette];
  self.backgroundColor = Color(self.theme == XeniaPromptThemeLight ? 0xE9ECF0 : 0x10151D);
  [self rebuildHeader];
  [self rebuildFooter];

  [body_ removeFromSuperview];
  [body_ release];
  [card_views_ removeAllObjects];
  [grid_views_ removeAllObjects];
  hero_ = nil;
  grid_ = nil;
  const CGRect safe = [self safeBounds];
  const CGFloat top = CGRectGetMaxY(header_.frame);
  const CGFloat bottom = CGRectGetMinY(footer_.frame);
  body_ = [[UIView alloc]
      initWithFrame:CGRectMake(0, top, self.bounds.size.width, std::max<CGFloat>(bottom - top, 0))];
  body_.clipsToBounds = YES;
  [self insertSubview:body_ atIndex:0];

  if (!games_.count) {
    UILabel* empty = MakeLabel(self.emptyText, [UIFont systemFontOfSize:15], p.muted);
    empty.textAlignment = NSTextAlignmentCenter;
    empty.numberOfLines = 0;
    empty.frame = CGRectMake(CGRectGetMinX(safe) + kPad, 0, safe.size.width - kPad * 2,
                             body_.bounds.size.height);
    [body_ addSubview:empty];
    return;
  }
  if (self.layout == XeniaConsoleLibraryLayoutCards) {
    [self buildCards];
  } else {
    [self buildShelf];
  }
}

- (UIButton*)headerButton:(NSString*)symbol action:(SEL)action label:(NSString*)label {
  PromptPalette p = [self palette];
  UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
  [button setImage:[UIImage systemImageNamed:symbol] forState:UIControlStateNormal];
  button.tintColor = Color(p.text);
  button.backgroundColor = Color(p.row);
  button.layer.cornerRadius = 10;
  button.layer.borderWidth = 1;
  button.layer.borderColor = Color(p.border).CGColor;
  button.accessibilityLabel = label;
  [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
  return button;
}

- (void)rebuildHeader {
  PromptPalette p = [self palette];
  const CGRect safe = [self safeBounds];
  [header_ removeFromSuperview];
  [header_ release];
  header_ = [[UIView alloc]
      initWithFrame:CGRectMake(0, 0, self.bounds.size.width, CGRectGetMinY(safe) + 56)];
  [self addSubview:header_];
  const CGFloat y = CGRectGetMinY(safe) + 10;
  CGFloat right = CGRectGetMaxX(safe) - kPad;

  // Profile chip.
  UIControl* chip = [[[UIControl alloc] init] autorelease];
  chip.backgroundColor = Color(p.row);
  chip.layer.borderWidth = 1;
  chip.layer.borderColor = Color(p.border).CGColor;
  chip.accessibilityLabel = profile_name_.length ? profile_name_ : @"Profiles";
  chip.isAccessibilityElement = YES;
  chip.accessibilityTraits = UIAccessibilityTraitButton;
  [chip addTarget:self action:@selector(profileTapped) forControlEvents:UIControlEventTouchUpInside];
  UIView* art = nil;
  if (profile_image_) {
    UIImageView* image = [[[UIImageView alloc] initWithImage:profile_image_] autorelease];
    image.contentMode = UIViewContentModeScaleAspectFill;
    art = image;
  } else {
    UILabel* tile = MakeLabel(profile_initials_.length ? profile_initials_ : @"?",
                              RoundedFont(12, UIFontWeightBold), 0xFFFFFF);
    tile.textAlignment = NSTextAlignmentCenter;
    tile.backgroundColor = Color(profile_rgb_ ? profile_rgb_ : 0x3A4554);
    art = tile;
  }
  art.frame = CGRectMake(4, 4, 28, 28);
  art.layer.cornerRadius = 14;
  art.clipsToBounds = YES;
  art.userInteractionEnabled = NO;
  [chip addSubview:art];
  UIFont* name_font = [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold];
  NSString* name = profile_name_.length ? profile_name_ : @"Sign In";
  UILabel* name_label = MakeLabel(name, name_font, p.text);
  const CGFloat name_width = std::min<CGFloat>(TextWidth(name, name_font), 150);
  name_label.frame = CGRectMake(40, 0, name_width, 36);
  [chip addSubview:name_label];
  CGFloat chip_width = 40 + name_width + 10;
  if (profile_score_.length) {
    UIFont* score_font = [UIFont systemFontOfSize:12];
    UILabel* score = MakeLabel(profile_score_, score_font, p.muted);
    score.frame = CGRectMake(chip_width - 2, 0, TextWidth(profile_score_, score_font), 36);
    [chip addSubview:score];
    chip_width += score.frame.size.width + 8;
  }
  chip.frame = CGRectMake(right - chip_width, y, chip_width, 36);
  chip.layer.cornerRadius = 18;
  [header_ addSubview:chip];
  right = CGRectGetMinX(chip.frame) - 10;

  UIButton* settings = [self headerButton:@"gearshape" action:@selector(settingsTapped) label:@"Settings"];
  settings.frame = CGRectMake(right - 36, y, 36, 36);
  [header_ addSubview:settings];
  right -= 46;
  UIButton* add = [self headerButton:@"plus" action:@selector(importTapped) label:@"Add Game"];
  add.frame = CGRectMake(right - 36, y, 36, 36);
  [header_ addSubview:add];
  right -= 46;

  // Cards / Shelf.
  UIView* toggle = [[[UIView alloc] init] autorelease];
  toggle.backgroundColor = Color(p.row);
  toggle.layer.cornerRadius = 8;
  toggle.layer.borderWidth = 1;
  toggle.layer.borderColor = Color(p.border).CGColor;
  NSArray<NSString*>* names = @[ @"Cards", @"Shelf" ];
  CGFloat x = 2;
  for (NSUInteger i = 0; i < names.count; ++i) {
    const BOOL on = NSInteger(i) == self.layout;
    UIButton* button = [UIButton buttonWithType:UIButtonTypeCustom];
    [button setTitle:names[i] forState:UIControlStateNormal];
    button.titleLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightSemibold];
    [button setTitleColor:Color(on ? kAccentText : p.text) forState:UIControlStateNormal];
    button.backgroundColor = on ? Color(kAccent) : [UIColor clearColor];
    button.layer.cornerRadius = 6;
    button.tag = kLayoutButtonBase + NSInteger(i);
    button.accessibilityTraits = UIAccessibilityTraitButton | (on ? UIAccessibilityTraitSelected : 0);
    button.frame = CGRectMake(x, 2, 58, 28);
    [button addTarget:self
                  action:@selector(layoutTapped:)
        forControlEvents:UIControlEventTouchUpInside];
    [toggle addSubview:button];
    x += 58;
  }
  toggle.frame = CGRectMake(right - (x + 2), y + 2, x + 2, 32);
  [header_ addSubview:toggle];
  right = CGRectGetMinX(toggle.frame) - 12;

  UILabel* title = MakeLabel(@"Library", RoundedFont(26, UIFontWeightBold), p.text);
  title.accessibilityTraits = UIAccessibilityTraitHeader;
  title.frame = CGRectMake(CGRectGetMinX(safe) + kPad, y - 2,
                           std::max<CGFloat>(right - CGRectGetMinX(safe) - kPad, 0), 40);
  [header_ addSubview:title];
}

- (void)rebuildFooter {
  PromptPalette p = [self palette];
  const CGRect safe = [self safeBounds];
  [footer_ removeFromSuperview];
  [footer_ release];
  const CGFloat height = 40 + (self.bounds.size.height - CGRectGetMaxY(safe));
  footer_ = [[UIView alloc] initWithFrame:CGRectMake(0, self.bounds.size.height - height,
                                                     self.bounds.size.width, height)];
  footer_.backgroundColor = Color(p.footer);
  UIView* line = [[[UIView alloc] initWithFrame:CGRectMake(0, 0, footer_.bounds.size.width, 1)]
      autorelease];
  line.backgroundColor = Color(p.border);
  [footer_ addSubview:line];
  [self addSubview:footer_];

  CGFloat x = CGRectGetMinX(safe) + kPad;
  NSArray<NSArray<NSString*>*>* legend = @[
    @[ @"A", @"Play" ], @[ @"START", @"Game Options" ], @[ @"X", @"Add Game" ],
    @[ @"Y", @"Profiles" ], @[ @"LB RB", @"Layout" ]
  ];
  UIFont* font = [UIFont systemFontOfSize:13];
  for (NSArray<NSString*>* item in legend) {
    UIView* glyph = MakeGlyph(item[0], p, 22);
    glyph.center = CGPointMake(x + glyph.bounds.size.width / 2, 20);
    [footer_ addSubview:glyph];
    x += glyph.bounds.size.width + 6;
    UILabel* label = MakeLabel(item[1], font, p.foot_text);
    label.frame = CGRectMake(x, 0, TextWidth(item[1], font), 40);
    [footer_ addSubview:label];
    x += label.frame.size.width + 16;
  }
  status_label_ = MakeLabel(self.statusText, [UIFont systemFontOfSize:12], p.muted);
  status_label_.textAlignment = NSTextAlignmentRight;
  status_label_.lineBreakMode = NSLineBreakByTruncatingTail;
  const CGFloat right = CGRectGetMaxX(safe) - kPad;
  status_label_.frame = CGRectMake(x, 0, std::max<CGFloat>(right - x, 0), 40);
  [footer_ addSubview:status_label_];
}

// A game's view: the cover over its title and meta.
- (UIControl*)gameViewAt:(NSInteger)index {
  XeniaConsoleLibraryGame* game = games_[index];
  UIControl* view = [[[UIControl alloc] init] autorelease];
  view.tag = index;
  view.layer.cornerRadius = 12;
  view.layer.borderWidth = 2;
  view.clipsToBounds = YES;
  view.isAccessibilityElement = YES;
  view.accessibilityLabel = game.title;
  view.accessibilityValue = game.subtitle;
  UIView* cover = MakeCover(game);
  cover.tag = kCover;
  cover.userInteractionEnabled = NO;
  [view addSubview:cover];
  UILabel* title = MakeLabel(game.title, [UIFont systemFontOfSize:12 weight:UIFontWeightSemibold],
                             0);
  title.tag = kTitle;
  title.numberOfLines = 2;
  [view addSubview:title];
  UILabel* meta = MakeLabel(game.subtitle, [UIFont systemFontOfSize:11], 0);
  meta.tag = kMeta;
  meta.lineBreakMode = NSLineBreakByTruncatingTail;
  [view addSubview:meta];
  [view addTarget:self action:@selector(gameTapped:) forControlEvents:UIControlEventTouchUpInside];
  UILongPressGestureRecognizer* hold = [[[UILongPressGestureRecognizer alloc]
      initWithTarget:self
              action:@selector(gameHeld:)] autorelease];
  [view addGestureRecognizer:hold];
  return view;
}

- (void)styleGameView:(UIControl*)view focused:(BOOL)focused {
  PromptPalette p = [self palette];
  view.backgroundColor = Color(focused ? kAccent : p.row);
  view.layer.borderColor = Color(focused ? kAccent : p.border).CGColor;
  view.accessibilityTraits =
      UIAccessibilityTraitButton | (focused ? UIAccessibilityTraitSelected : 0);
  ((UILabel*)[view viewWithTag:kTitle]).textColor = Color(focused ? kAccentText : p.text);
  ((UILabel*)[view viewWithTag:kMeta]).textColor = Color(focused ? kAccentMuted : p.muted);
}

- (void)layoutGameView:(UIControl*)view width:(CGFloat)width {
  const CGFloat cover_height = std::round(width * 4 / 3);
  [view viewWithTag:kCover].frame = CGRectMake(0, 0, width, cover_height);
  [view viewWithTag:kTitle].frame = CGRectMake(8, cover_height + 4, width - 16, 30);
  [view viewWithTag:kMeta].frame = CGRectMake(8, cover_height + 30, width - 16, 14);
}

// ---------------------------------------------------------------------------
// Cards: a carousel.
// ---------------------------------------------------------------------------
- (void)buildCards {
  for (NSInteger i = 0; i < NSInteger(games_.count); ++i) {
    UIControl* view = [self gameViewAt:i];
    [body_ addSubview:view];
    [card_views_ addObject:view];
  }
  UIPanGestureRecognizer* pan =
      [[[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(cardsPanned:)]
          autorelease];
  [body_ addGestureRecognizer:pan];
  [self layoutCards:NO];
}

- (void)layoutCards:(BOOL)animated {
  const CGRect safe = [self safeBounds];
  const CGFloat height = body_.bounds.size.height;
  // The focused card fills most of the height; the others are three
  // quarters of it.
  const CGFloat big =
      std::clamp<CGFloat>(std::floor((height - 36 - kLabelArea) * 3 / 4), 80, 170);
  const CGFloat small = std::floor(big * 0.75);
  const NSInteger n = NSInteger(card_views_.count);
  const CGFloat left = CGRectGetMinX(safe) + kPad;
  const CGFloat visible = safe.size.width - kPad * 2;
  const CGFloat row_width = (n - 1) * small + big + (n - 1) * kGap;
  const CGFloat focus_center = focus_ * (small + kGap) + big / 2;
  // Toward the middle, stopping at the ends; a short row starts at the left.
  CGFloat offset = visible / 2 - focus_center;
  offset = std::min<CGFloat>(offset, 0);
  offset = std::max<CGFloat>(offset, std::min<CGFloat>(visible - row_width, 0));
  void (^apply)(void) = ^{
    CGFloat x = left + offset;
    for (NSInteger i = 0; i < n; ++i) {
      UIControl* view = card_views_[i];
      const BOOL focused = i == focus_;
      const CGFloat width = focused ? big : small;
      const CGFloat card_height = std::round(width * 4 / 3) + kLabelArea;
      view.frame = CGRectMake(x, std::round((height - 16 - card_height) / 2), width, card_height);
      [self layoutGameView:view width:width];
      [self styleGameView:view focused:focused];
      view.alpha = focused ? 1.0 : 0.82;
      x += width + kGap;
    }
  };
  if (animated) {
    [UIView animateWithDuration:0.3
                          delay:0
         usingSpringWithDamping:0.86
          initialSpringVelocity:0
                        options:UIViewAnimationOptionBeginFromCurrentState |
                                UIViewAnimationOptionAllowUserInteraction
                     animations:apply
                     completion:nil];
  } else {
    apply();
  }
}

- (void)cardsPanned:(UIPanGestureRecognizer*)pan {
  if (pan.state == UIGestureRecognizerStateBegan) {
    pan_start_focus_ = focus_;
    return;
  }
  if (pan.state != UIGestureRecognizerStateChanged && pan.state != UIGestureRecognizerStateEnded) {
    return;
  }
  const CGFloat big = card_views_.count ? card_views_[0].bounds.size.width : 100;
  const CGFloat step = std::max<CGFloat>(big * 0.75 + kGap, 40);
  const NSInteger delta = NSInteger(std::lround(-[pan translationInView:body_].x / step));
  [self setFocusIndex:pan_start_focus_ + delta animated:YES];
}

// ---------------------------------------------------------------------------
// Shelf: the focused game large, beside a grid of all of them.
// ---------------------------------------------------------------------------
- (void)buildShelf {
  const CGRect safe = [self safeBounds];
  const CGFloat height = body_.bounds.size.height;
  const CGFloat left = CGRectGetMinX(safe) + kPad;
  const CGFloat hero_width = std::min<CGFloat>(300, safe.size.width * 0.38);
  hero_ = [[[UIView alloc] initWithFrame:CGRectMake(left, 6, hero_width, height - 18)]
      autorelease];
  [body_ addSubview:hero_];

  const CGFloat grid_x = left + hero_width + kPad;
  const CGFloat grid_width = CGRectGetMaxX(safe) - kPad - grid_x;
  grid_ = [[[UIScrollView alloc] initWithFrame:CGRectMake(grid_x, 6, grid_width, height - 12)]
      autorelease];
  grid_.showsVerticalScrollIndicator = NO;
  grid_.alwaysBounceVertical = YES;
  [body_ addSubview:grid_];
  const CGFloat gap = 12;
  const CGFloat cell = std::floor((grid_width - gap * (kShelfColumns - 1)) / kShelfColumns);
  const CGFloat cell_height = std::round(cell * 4 / 3);
  for (NSInteger i = 0; i < NSInteger(games_.count); ++i) {
    UIControl* view = [[[UIControl alloc] init] autorelease];
    view.tag = i;
    view.layer.cornerRadius = 10;
    view.layer.borderWidth = 3;
    view.clipsToBounds = YES;
    view.isAccessibilityElement = YES;
    view.accessibilityLabel = games_[i].title;
    UIView* cover = MakeCover(games_[i]);
    cover.frame = CGRectMake(0, 0, cell, cell_height);
    cover.userInteractionEnabled = NO;
    [view addSubview:cover];
    view.frame = CGRectMake((i % kShelfColumns) * (cell + gap), (i / kShelfColumns) * (cell_height + gap),
                            cell, cell_height);
    [view addTarget:self action:@selector(gameTapped:) forControlEvents:UIControlEventTouchUpInside];
    UILongPressGestureRecognizer* hold = [[[UILongPressGestureRecognizer alloc]
        initWithTarget:self
                action:@selector(gameHeld:)] autorelease];
    [view addGestureRecognizer:hold];
    [grid_ addSubview:view];
    [grid_views_ addObject:view];
  }
  const NSInteger rows = (NSInteger(games_.count) + kShelfColumns - 1) / kShelfColumns;
  grid_.contentSize = CGSizeMake(grid_width, rows * (cell_height + gap));
  [self updateShelf:NO];
}

- (void)updateShelf:(BOOL)animated {
  PromptPalette p = [self palette];
  for (UIControl* view in grid_views_) {
    const BOOL focused = view.tag == focus_;
    view.layer.borderColor = (focused ? Color(kAccent) : [UIColor clearColor]).CGColor;
    view.accessibilityTraits =
        UIAccessibilityTraitButton | (focused ? UIAccessibilityTraitSelected : 0);
  }
  if (focus_ >= 0 && focus_ < NSInteger(grid_views_.count)) {
    CGRect frame = CGRectInset(grid_views_[focus_].frame, 0, -8);
    [grid_ scrollRectToVisible:frame animated:animated];
  }

  for (UIView* view in [[hero_.subviews copy] autorelease]) {
    [view removeFromSuperview];
  }
  if (focus_ < 0) {
    return;
  }
  XeniaConsoleLibraryGame* game = games_[focus_];
  const CGFloat width = hero_.bounds.size.width;
  const CGFloat cover_width = std::min<CGFloat>(130, width * 0.45);
  const CGFloat cover_height = std::round(cover_width * 4 / 3);
  UIView* cover = MakeCover(game);
  cover.frame = CGRectMake(0, 0, cover_width, cover_height);
  cover.layer.cornerRadius = 12;
  [hero_ addSubview:cover];
  const CGFloat text_x = cover_width + 14;
  const CGFloat text_width = width - text_x;
  UIFont* title_font = RoundedFont(19, UIFontWeightBold);
  UILabel* title = MakeLabel(game.title, title_font, p.text);
  title.numberOfLines = 3;
  const CGFloat title_height = std::min<CGFloat>(TextHeight(game.title, title_font, text_width), 72);
  title.frame = CGRectMake(text_x, 0, text_width, title_height);
  [hero_ addSubview:title];
  CGFloat y = title_height + 6;
  for (NSString* line in @[ game.subtitle ?: @"", game.status ?: @"" ]) {
    if (!line.length) {
      continue;
    }
    UILabel* label = MakeLabel(line, [UIFont systemFontOfSize:12], p.muted);
    label.numberOfLines = 2;
    label.frame = CGRectMake(text_x, y, text_width, 32);
    [label sizeToFit];
    label.frame = CGRectMake(text_x, y, text_width, label.frame.size.height);
    [hero_ addSubview:label];
    y += label.frame.size.height + 4;
  }
  if (game.progress >= 0) {
    UIView* track = [[[UIView alloc] initWithFrame:CGRectMake(text_x, y + 4, text_width, 4)]
        autorelease];
    track.backgroundColor = Color(p.track);
    track.layer.cornerRadius = 2;
    track.clipsToBounds = YES;
    UIView* fill = [[[UIView alloc]
        initWithFrame:CGRectMake(0, 0, text_width * std::min<CGFloat>(game.progress, 1), 4)]
        autorelease];
    fill.backgroundColor = Color(kAccent);
    [track addSubview:fill];
    [hero_ addSubview:track];
  }

  // Play and Game Options under the cover.
  const CGFloat buttons_y = std::max<CGFloat>(cover_height + 14, 0);
  if (buttons_y + 84 <= hero_.bounds.size.height) {
    UIButton* play = [UIButton buttonWithType:UIButtonTypeCustom];
    [play setTitle:@"Play" forState:UIControlStateNormal];
    play.titleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightBold];
    [play setTitleColor:Color(kAccentText) forState:UIControlStateNormal];
    play.backgroundColor = Color(kAccent);
    play.layer.cornerRadius = 10;
    play.frame = CGRectMake(0, buttons_y, width, 40);
    [play addTarget:self action:@selector(playTapped) forControlEvents:UIControlEventTouchUpInside];
    [hero_ addSubview:play];
    UIButton* options = [UIButton buttonWithType:UIButtonTypeCustom];
    [options setTitle:@"Game Options" forState:UIControlStateNormal];
    options.titleLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold];
    [options setTitleColor:Color(p.text) forState:UIControlStateNormal];
    options.backgroundColor = Color(p.row);
    options.layer.cornerRadius = 10;
    options.layer.borderWidth = 1;
    options.layer.borderColor = Color(p.border).CGColor;
    options.frame = CGRectMake(0, buttons_y + 46, width, 36);
    [options addTarget:self
                  action:@selector(optionsTapped)
        forControlEvents:UIControlEventTouchUpInside];
    [hero_ addSubview:options];
  }
}

// ---------------------------------------------------------------------------
// Touch.
// ---------------------------------------------------------------------------
- (void)gameTapped:(UIControl*)sender {
  if (sender.tag == focus_) {
    [self runIndex:_onPlay];
  } else {
    [self setFocusIndex:sender.tag animated:YES];
  }
}

- (void)gameHeld:(UILongPressGestureRecognizer*)recognizer {
  if (recognizer.state != UIGestureRecognizerStateBegan) {
    return;
  }
  [self setFocusIndex:recognizer.view.tag animated:YES];
  [self runIndex:_onOptions];
}

- (void)playTapped {
  [self runIndex:_onPlay];
}

- (void)optionsTapped {
  [self runIndex:_onOptions];
}

- (void)profileTapped {
  [self run:_onProfiles];
}

- (void)importTapped {
  [self run:_onImport];
}

- (void)settingsTapped {
  [self run:_onSettings];
}

- (void)switchLayoutTo:(XeniaConsoleLibraryLayout)layout {
  if (layout == self.layout) {
    return;
  }
  [self playSound:XeniaPromptSoundNavigate];
  self.layout = layout;
  void (^handler)(XeniaConsoleLibraryLayout) = [[_onLayout retain] autorelease];
  if (handler) {
    handler(layout);
  }
}

- (void)layoutTapped:(UIButton*)sender {
  [self switchLayoutTo:XeniaConsoleLibraryLayout(sender.tag - kLayoutButtonBase)];
}

// ---------------------------------------------------------------------------
// Controller.
// ---------------------------------------------------------------------------
- (void)handleControllerState:(const xe::hid::X_INPUT_STATE&)state
                      actions:(const xe::ui::apple::ControllerActionSet&)actions {
  const uint16_t pressed = state.gamepad.buttons & ~prev_buttons_;
  prev_buttons_ = state.gamepad.buttons;
  const BOOL shelf = self.layout == XeniaConsoleLibraryLayoutShelf;
  if (actions.navigate_left) {
    [self setFocusIndex:focus_ - 1 animated:YES];
  } else if (actions.navigate_right) {
    [self setFocusIndex:focus_ + 1 animated:YES];
  } else if (shelf && actions.navigate_up) {
    [self setFocusIndex:focus_ - kShelfColumns animated:YES];
  } else if (shelf && actions.navigate_down) {
    [self setFocusIndex:focus_ + kShelfColumns animated:YES];
  }
  if (actions.section_prev) {
    [self switchLayoutTo:XeniaConsoleLibraryLayoutCards];
  } else if (actions.section_next) {
    [self switchLayoutTo:XeniaConsoleLibraryLayoutShelf];
  }
  if (actions.accept) {
    [self runIndex:_onPlay];
  } else if (actions.context) {
    [self run:_onImport];
  } else if (actions.quick_action) {
    [self run:_onProfiles];
  } else if (actions.guide) {
    [self run:_onGuide];
  } else if (pressed & xe::hid::X_INPUT_GAMEPAD_START) {
    [self runIndex:_onOptions];
  } else if (pressed & xe::hid::X_INPUT_GAMEPAD_BACK) {
    [self run:_onSettings];
  }
}

@end
