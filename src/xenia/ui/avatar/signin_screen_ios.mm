/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Compiled under MRC (manual reference counting), like the rest of the iOS
// app.

#import "xenia/ui/avatar/signin_screen_ios.h"

#import <QuartzCore/QuartzCore.h>

#include <algorithm>

#import "xenia/ui/avatar/avatar_view_ios.h"

@implementation XeniaSignInProfile
- (void)dealloc {
  [_gamertag release];
  [_picture release];
  [_initials release];
  [_avatarManifest release];
  [super dealloc];
}
@end

namespace {

UIColor* Rgb(uint32_t rgb, CGFloat alpha = 1) {
  return [UIColor colorWithRed:((rgb >> 16) & 255) / 255.0
                         green:((rgb >> 8) & 255) / 255.0
                          blue:(rgb & 255) / 255.0
                         alpha:alpha];
}

const uint32_t kAccent = 0x5DC21E;  // Xbox green.

}  // namespace

// One line of the list: the gamer picture (or a tile) and the gamertag.
@interface XeniaSignInRowView : UIView
@property(nonatomic, readonly) UIImageView* picture;
@property(nonatomic, readonly) UILabel* tile;
@property(nonatomic, readonly) UILabel* name;
@property(nonatomic, readonly) UILabel* detail;
@end

@implementation XeniaSignInRowView
- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.layer.cornerRadius = 10;
    _picture = [[UIImageView alloc] init];
    _picture.layer.cornerRadius = 6;
    _picture.clipsToBounds = YES;
    _picture.contentMode = UIViewContentModeScaleAspectFill;
    [self addSubview:_picture];
    _tile = [[UILabel alloc] init];
    _tile.textAlignment = NSTextAlignmentCenter;
    _tile.font = [UIFont systemFontOfSize:20 weight:UIFontWeightBold];
    _tile.textColor = [UIColor whiteColor];
    _tile.layer.cornerRadius = 6;
    _tile.clipsToBounds = YES;
    [self addSubview:_tile];
    _name = [[UILabel alloc] init];
    _name.font = [UIFont systemFontOfSize:22 weight:UIFontWeightSemibold];
    _name.adjustsFontSizeToFitWidth = YES;
    _name.minimumScaleFactor = 0.7;
    [self addSubview:_name];
    _detail = [[UILabel alloc] init];
    _detail.font = [UIFont systemFontOfSize:14 weight:UIFontWeightMedium];
    [self addSubview:_detail];
  }
  return self;
}
- (void)dealloc {
  [_picture release];
  [_tile release];
  [_name release];
  [_detail release];
  [super dealloc];
}
- (void)layoutSubviews {
  [super layoutSubviews];
  CGFloat h = self.bounds.size.height;
  CGFloat side = h - 16;
  _picture.frame = CGRectMake(8, 8, side, side);
  _tile.frame = _picture.frame;
  CGFloat x = 8 + side + 14;
  CGFloat w = self.bounds.size.width - x - 12;
  if (_detail.text.length) {
    _name.frame = CGRectMake(x, h * 0.5 - 24, w, 28);
    _detail.frame = CGRectMake(x, h * 0.5 + 4, w, 18);
  } else {
    _name.frame = CGRectMake(x, 0, w, h);
    _detail.frame = CGRectZero;
  }
}
@end

@implementation XeniaSignInScreenView {
  CAGradientLayer* background_;
  XeniaAvatarView* avatar_view_;
  UIImageView* big_picture_;
  UILabel* big_tile_;
  UILabel* title_;
  UILabel* hint_;
  UILabel* legend_;
  UILabel* message_;
  UIView* list_;
  NSMutableArray<XeniaSignInRowView*>* rows_;
  NSArray<XeniaSignInProfile*>* profiles_;
  NSInteger focus_;
  BOOL active_;
  BOOL busy_;
  BOOL armed_;
}

- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    self.hidden = YES;
    background_ = [[CAGradientLayer layer] retain];
    [self.layer addSublayer:background_];
    avatar_view_ = [[XeniaAvatarView alloc] initWithFrame:CGRectZero];
    [self addSubview:avatar_view_];
    big_picture_ = [[UIImageView alloc] init];
    big_picture_.layer.cornerRadius = 18;
    big_picture_.clipsToBounds = YES;
    big_picture_.contentMode = UIViewContentModeScaleAspectFill;
    [self addSubview:big_picture_];
    big_tile_ = [[UILabel alloc] init];
    big_tile_.textAlignment = NSTextAlignmentCenter;
    big_tile_.font = [UIFont systemFontOfSize:64 weight:UIFontWeightBold];
    big_tile_.textColor = [UIColor whiteColor];
    big_tile_.layer.cornerRadius = 18;
    big_tile_.clipsToBounds = YES;
    [self addSubview:big_tile_];
    title_ = [[UILabel alloc] init];
    title_.text = @"Sign In";
    title_.font = [UIFont systemFontOfSize:34 weight:UIFontWeightLight];
    [self addSubview:title_];
    list_ = [[UIView alloc] init];
    [self addSubview:list_];
    hint_ = [[UILabel alloc] init];
    hint_.font = [UIFont systemFontOfSize:13];
    hint_.numberOfLines = 0;
    [self addSubview:hint_];
    legend_ = [[UILabel alloc] init];
    legend_.font = [UIFont systemFontOfSize:17 weight:UIFontWeightMedium];
    [self addSubview:legend_];
    message_ = [[UILabel alloc] init];
    message_.font = [UIFont systemFontOfSize:15 weight:UIFontWeightMedium];
    message_.textAlignment = NSTextAlignmentCenter;
    message_.numberOfLines = 0;
    [self addSubview:message_];
    rows_ = [[NSMutableArray alloc] init];
    UITapGestureRecognizer* tap =
        [[[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(tapped:)] autorelease];
    [self addGestureRecognizer:tap];
  }
  return self;
}

- (void)dealloc {
  [background_ release];
  [avatar_view_ release];
  [big_picture_ release];
  [big_tile_ release];
  [title_ release];
  [hint_ release];
  [legend_ release];
  [message_ release];
  [list_ release];
  [rows_ release];
  [profiles_ release];
  [_soundHandler release];
  [_signIn release];
  [_closeHandler release];
  [super dealloc];
}

- (BOOL)active {
  return active_;
}

- (void)play:(XeniaPromptSound)sound {
  if (_soundHandler) {
    _soundHandler(sound);
  }
}

- (void)applyTheme {
  const BOOL light = _theme == XeniaPromptThemeLight;
  background_.colors = light ? @[ (id)Rgb(0xF4F6F2).CGColor, (id)Rgb(0xD5DCCF).CGColor ]
                             : @[ (id)Rgb(0x1E2A1A).CGColor, (id)Rgb(0x070907).CGColor ];
  UIColor* text = light ? Rgb(0x1A1A1A) : [UIColor whiteColor];
  UIColor* dim = light ? Rgb(0x5A5A5A) : Rgb(0xB8C2B4);
  title_.textColor = text;
  legend_.textColor = text;
  hint_.textColor = dim;
  message_.textColor = text;
  for (XeniaSignInRowView* row in rows_) {
    row.name.textColor = text;
    row.detail.textColor = Rgb(kAccent);
  }
  [self updateFocus];
}

- (void)layoutSubviews {
  [super layoutSubviews];
  const CGRect b = self.bounds;
  background_.frame = b;
  const UIEdgeInsets safe = self.safeAreaInsets;
  const BOOL wide = b.size.width > b.size.height;
  CGRect avatar_area, list_area;
  if (wide) {
    CGFloat split = b.size.width * 0.5;
    avatar_area = CGRectMake(safe.left, safe.top + 20, split - safe.left,
                             b.size.height - safe.top - safe.bottom - 70);
    list_area = CGRectMake(split, safe.top + 30, b.size.width - split - safe.right - 30,
                           b.size.height - safe.top - safe.bottom - 100);
  } else {
    CGFloat split = b.size.height * 0.48;
    avatar_area = CGRectMake(0, safe.top + 60, b.size.width, split - safe.top - 60);
    list_area = CGRectMake(safe.left + 24, split + 10, b.size.width - safe.left - safe.right - 48,
                           b.size.height - split - safe.bottom - 70);
  }
  avatar_view_.frame = avatar_area;
  CGFloat side = std::min<CGFloat>(180, std::min(avatar_area.size.width, avatar_area.size.height) * 0.6);
  CGRect pic = CGRectMake(CGRectGetMidX(avatar_area) - side / 2, CGRectGetMidY(avatar_area) - side / 2,
                          side, side);
  big_picture_.frame = pic;
  big_tile_.frame = pic;
  title_.frame = CGRectMake(list_area.origin.x, list_area.origin.y, list_area.size.width, 44);
  const CGFloat row_h = 72, gap = 8;
  CGFloat list_top = list_area.origin.y + 60;
  CGFloat list_h = list_area.size.height - 60 - 50;
  list_.frame = CGRectMake(list_area.origin.x, list_top, list_area.size.width, std::max<CGFloat>(0, list_h));
  // Scroll the focus into view: rows above it may sit above the list.
  NSInteger fit = std::max<NSInteger>(1, NSInteger((list_h + gap) / (row_h + gap)));
  NSInteger first = std::max<NSInteger>(0, std::min<NSInteger>(focus_ - fit + 1, NSInteger(rows_.count) - fit));
  for (NSUInteger i = 0; i < rows_.count; ++i) {
    NSInteger slot = NSInteger(i) - first;
    rows_[i].frame = CGRectMake(0, slot * (row_h + gap), list_area.size.width, row_h);
    rows_[i].hidden = slot < 0 || slot >= fit;
  }
  hint_.frame = CGRectMake(list_area.origin.x, list_top + std::max<CGFloat>(0, list_h) + 4,
                           list_area.size.width, 40);
  legend_.frame = CGRectMake(safe.left + 30, b.size.height - safe.bottom - 48,
                             b.size.width - safe.left - safe.right - 60, 32);
  message_.frame = CGRectMake(b.size.width * 0.15, b.size.height - safe.bottom - 96,
                              b.size.width * 0.7, 40);
}

- (void)showWithProfiles:(NSArray<XeniaSignInProfile*>*)profiles {
  active_ = YES;
  busy_ = NO;
  armed_ = NO;
  self.hidden = NO;
  self.alpha = 0;
  [self.superview bringSubviewToFront:self];
  avatar_view_.paused = NO;
  [self setProfiles:profiles];
  [self play:XeniaPromptSoundOpen];
  [UIView animateWithDuration:0.35
                   animations:^{
                     self.alpha = 1;
                   }];
}

- (void)setProfiles:(NSArray<XeniaSignInProfile*>*)profiles {
  [profiles_ release];
  profiles_ = [profiles copy];
  for (XeniaSignInRowView* row in rows_) {
    [row removeFromSuperview];
  }
  [rows_ removeAllObjects];
  // The profiles, then "continue without signing in".
  NSInteger initial = 0;
  for (NSUInteger i = 0; i <= profiles_.count; ++i) {
    XeniaSignInRowView* row = [[[XeniaSignInRowView alloc] initWithFrame:CGRectZero] autorelease];
    if (i < profiles_.count) {
      XeniaSignInProfile* p = profiles_[i];
      row.name.text = p.gamertag;
      row.detail.text = p.signedIn ? @"Signed in" : nil;
      row.picture.image = p.picture;
      row.picture.hidden = p.picture == nil;
      row.tile.hidden = p.picture != nil;
      row.tile.text = p.initials;
      row.tile.backgroundColor = Rgb(p.tileRGB);
      if (p.signedIn && !initial) {
        initial = NSInteger(i);
      }
    } else {
      row.name.text = profiles ? @"Continue without signing in" : @"Loading profiles…";
      row.picture.hidden = YES;
      row.tile.hidden = YES;
    }
    [list_ addSubview:row];
    [rows_ addObject:row];
  }
  focus_ = initial;
  hint_.text = [XeniaAvatarView systemUpdateInstalled]
                   ? nil
                   : @"Avatars appear once you import an Xbox 360 system update: Settings > "
                     @"Interface > UI & Theme > Xbox 360 System Update.";
  legend_.text = @"Ⓐ Sign In    Ⓑ Skip";
  [self applyTheme];
  [self setNeedsLayout];
}

- (void)updateFocus {
  const BOOL light = _theme == XeniaPromptThemeLight;
  for (NSUInteger i = 0; i < rows_.count; ++i) {
    BOOL focused = NSInteger(i) == focus_;
    rows_[i].backgroundColor = focused ? Rgb(kAccent, light ? 0.35 : 0.45)
                                       : (light ? Rgb(0xFFFFFF, 0.5) : Rgb(0xFFFFFF, 0.06));
    rows_[i].layer.borderWidth = focused ? 2 : 0;
    rows_[i].layer.borderColor = Rgb(kAccent).CGColor;
  }
  [self setNeedsLayout];
  XeniaSignInProfile* p =
      focus_ >= 0 && focus_ < NSInteger(profiles_.count) ? profiles_[focus_] : nil;
  big_picture_.image = p.picture;
  big_tile_.text = p.initials;
  big_tile_.backgroundColor = Rgb(p.tileRGB);
  big_picture_.hidden = YES;
  big_tile_.hidden = YES;
  if (!p) {
    [avatar_view_ showManifest:nil completion:nil];
    return;
  }
  const NSInteger focus = focus_;
  [avatar_view_ showManifest:p.avatarManifest
                  completion:^(BOOL shown) {
                    if (focus != focus_ || !active_) {
                      return;
                    }
                    big_picture_.hidden = shown || p.picture == nil;
                    big_tile_.hidden = shown || p.picture != nil;
                  }];
}

- (void)moveFocusBy:(NSInteger)delta {
  NSInteger n = NSInteger(rows_.count);
  if (!n) {
    return;
  }
  NSInteger next = std::max<NSInteger>(0, std::min(n - 1, focus_ + delta));
  if (next != focus_) {
    focus_ = next;
    [self play:XeniaPromptSoundNavigate];
    [self updateFocus];
  }
}

- (void)showMessage:(NSString*)text {
  message_.text = text;
  message_.alpha = 1;
  [UIView animateWithDuration:0.4
                        delay:3
                      options:0
                   animations:^{
                     message_.alpha = 0;
                   }
                   completion:nil];
}

- (void)select {
  if (busy_ || !profiles_) {
    return;
  }
  if (focus_ >= NSInteger(profiles_.count)) {
    [self closeWith:0];
    return;
  }
  XeniaSignInProfile* p = profiles_[focus_];
  if (!p.signedIn && _signIn && !_signIn(p.xuid)) {
    [self showMessage:@"Couldn't sign in. All four players may be signed in."];
    return;
  }
  [self play:XeniaPromptSoundInput];
  p.signedIn = YES;
  rows_[focus_].detail.text = @"Signed in";
  [rows_[focus_] setNeedsLayout];
  busy_ = YES;
  const uint64_t xuid = p.xuid;
  [self retain];
  [avatar_view_ waveWithCompletion:^{
    // A moment for a picture-only sign-in to register.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t((avatar_view_.hasAvatar ? 0.1 : 0.6) *
                                                            NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
                     [self closeWith:xuid];
                     [self release];
                   });
  }];
}

- (void)closeWith:(uint64_t)xuid {
  if (!active_) {
    return;
  }
  busy_ = YES;
  [self play:XeniaPromptSoundClose];
  [UIView animateWithDuration:0.35
      animations:^{
        self.alpha = 0;
      }
      completion:^(BOOL) {
        self.hidden = YES;
        active_ = NO;
        busy_ = NO;
        avatar_view_.paused = YES;
        [avatar_view_ showManifest:nil completion:nil];
        if (_closeHandler) {
          _closeHandler(xuid);
        }
      }];
}

- (void)tapped:(UITapGestureRecognizer*)tap {
  if (!active_ || busy_) {
    return;
  }
  CGPoint at = [tap locationInView:list_];
  for (NSUInteger i = 0; i < rows_.count; ++i) {
    if (!rows_[i].hidden && CGRectContainsPoint(rows_[i].frame, at)) {
      if (NSInteger(i) != focus_) {
        focus_ = NSInteger(i);
        [self play:XeniaPromptSoundNavigate];
        [self updateFocus];
      } else {
        [self select];
      }
      return;
    }
  }
}

- (void)handleControllerState:(const xe::hid::X_INPUT_STATE&)state
                      actions:(const xe::ui::apple::ControllerActionSet&)actions {
  if (!active_ || busy_) {
    return;
  }
  // A held from the boot animation's skip doesn't sign in.
  if (!armed_) {
    if (!state.gamepad.buttons) {
      armed_ = YES;
    }
    return;
  }
  if (actions.navigate_up) {
    [self moveFocusBy:-1];
  } else if (actions.navigate_down) {
    [self moveFocusBy:1];
  } else if (actions.accept) {
    [self select];
  } else if (actions.back) {
    [self closeWith:0];
  }
}

@end
