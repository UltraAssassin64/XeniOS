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
#import "xenia/ui/media_editor_ios.h"
#import "xenia/ui/console_style_ios.h"

#import <AVFoundation/AVFoundation.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>

namespace {

// Tags inside a game's view. A game view's own tag is its index.
constexpr NSInteger kCover = 40001;
constexpr NSInteger kTitle = 40002;
constexpr NSInteger kMeta = 40003;
constexpr NSInteger kPill = 40004;
constexpr NSInteger kLayoutButtonBase = 41000;

constexpr CGFloat kPad = 22;
constexpr CGFloat kGap = 16;
// A case: the cover inset in it, the title and meta under it.
constexpr CGFloat kCaseInset = 5;
constexpr CGFloat kLabelArea = 50;
// Box art is about 1:1.4.
constexpr CGFloat kCoverAspect = 1.4;

// Moves: the dashboard's glide, quick then settling.
constexpr NSTimeInterval kMoveDuration = 0.32;

// The cover's contents: the image, else a tile with the initials.
void FillCover(UIView* container, XeniaConsoleLibraryGame* game) {
  for (UIView* view in [[container.subviews copy] autorelease]) {
    [view removeFromSuperview];
  }
  UIView* content = nil;
  if (game.image) {
    UIImageView* image = [[[UIImageView alloc] initWithImage:game.image] autorelease];
    image.contentMode = UIViewContentModeScaleAspectFill;
    content = image;
  } else {
    UILabel* tile = MakeLabel(game.initials.length ? game.initials : @"?",
                              RoundedFont(22, UIFontWeightBold), 0xFFFFFF);
    tile.textAlignment = NSTextAlignmentCenter;
    tile.backgroundColor = Color(game.tileRGB ? game.tileRGB : 0x3A4554);
    tile.adjustsFontSizeToFitWidth = YES;
    tile.minimumScaleFactor = 0.5;
    content = tile;
  }
  content.frame = container.bounds;
  content.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  content.userInteractionEnabled = NO;
  [container addSubview:content];
}

UIView* MakeCover(XeniaConsoleLibraryGame* game, CGFloat radius) {
  UIView* container = [[[UIView alloc] initWithFrame:CGRectMake(0, 0, 10, 14)] autorelease];
  container.clipsToBounds = YES;
  container.layer.cornerRadius = radius;
  container.userInteractionEnabled = NO;
  container.tag = kCover;
  FillCover(container, game);
  return container;
}

// The compatibility badge as the native library draws it: the status colour's
// text on a tint of it, in a rounded pill.
UILabel* MakePill(XeniaConsoleLibraryGame* game) {
  if (!game.compatText.length) {
    return nil;
  }
  UIColor* color = game.compatColor ?: Color(0x8A94A3);
  UIFont* font = [UIFont systemFontOfSize:10 weight:UIFontWeightMedium];
  UILabel* pill = [[[UILabel alloc] init] autorelease];
  pill.text = game.compatText;
  pill.font = font;
  pill.textColor = color;
  pill.backgroundColor = [color colorWithAlphaComponent:0.12];
  pill.textAlignment = NSTextAlignmentCenter;
  pill.layer.cornerRadius = 6;
  pill.clipsToBounds = YES;
  pill.tag = kPill;
  pill.bounds = CGRectMake(0, 0, TextWidth(game.compatText, font) + 12, 17);
  return pill;
}

// Wraps by word, and shrinks a word too long for the line rather than
// breaking it.
void WrapByWord(UILabel* label, NSInteger lines) {
  label.numberOfLines = lines;
  label.lineBreakMode = NSLineBreakByWordWrapping;
  label.adjustsFontSizeToFitWidth = YES;
  label.minimumScaleFactor = 0.75;
}

// A label's height for its text at |width|, at most |lines| lines.
CGFloat WrappedHeight(NSString* text, UIFont* font, CGFloat width, NSInteger lines) {
  return std::min<CGFloat>(TextHeight(text, font, width), std::ceil(font.lineHeight * lines));
}

uint32_t CaseRGB(XeniaPromptTheme theme) {
  return theme == XeniaPromptThemeLight ? 0xFFFFFF : 0x2A313C;
}

}  // namespace

@implementation XeniaConsoleLibraryGame
- (instancetype)init {
  if ((self = [super init])) {
    _progress = -1;
    _artCropVertical = CGRectNull;
    _artCropWide = CGRectNull;
  }
  return self;
}

- (void)dealloc {
  [_title release];
  [_subtitle release];
  [_status release];
  [_image release];
  [_art release];
  [_compatText release];
  [_compatColor release];
  [_initials release];
  [super dealloc];
}
@end

@implementation XeniaConsoleLibraryView {
  NSArray<XeniaConsoleLibraryGame*>* games_;
  NSInteger focus_;
  // Behind everything: the theme's gradient, the custom background over it,
  // and the dim over that.
  UIView* backdrop_;
  CAGradientLayer* backdrop_gradient_;
  UIImageView* background_view_;
  // A video background: a muted loop in its own clipped view.
  UIView* video_view_;
  AVPlayerLayer* video_layer_;
  AVQueuePlayer* video_player_;
  AVPlayerLooper* video_looper_;
  NSURL* video_url_;
  CGRect video_crop_;
  double video_start_;
  double video_end_;
  BOOL video_fit_;
  // Boomerang: no looper; the item stops at either end and turns round.
  BOOL video_boomerang_;
  float video_direction_;
  UIView* dim_view_;
  UIView* header_;
  UIView* body_;
  UIView* footer_;
  UILabel* status_label_;
  UILabel* counter_label_;
  // Cards: one case per game, laid out by layoutCards:.
  NSMutableArray<UIControl*>* card_views_;
  // Shelf: the focused game's art and the grid.
  UIView* hero_;
  // Wide Shelf: where the grid's covers start, in hero_'s coordinates; the
  // art and the text's wash have faded out by there.
  CGFloat hero_grid_start_;
  UIScrollView* grid_;
  NSMutableArray<UIControl*>* grid_views_;
  NSInteger columns_;
  NSString* profile_name_;
  NSString* profile_score_;
  UIImage* profile_image_;
  NSString* profile_initials_;
  uint32_t profile_rgb_;
  NSInteger pan_start_focus_;
  uint16_t prev_buttons_;
  CGSize built_for_size_;
  BOOL pressing_;
  // playEntrance before the games arrived: it plays once they do. A rebuild
  // just after it started plays it again for the new views.
  BOOL entrance_pending_;
  CFTimeInterval entrance_started_;
}

@synthesize focus = focus_;

- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    card_views_ = [[NSMutableArray alloc] init];
    grid_views_ = [[NSMutableArray alloc] init];
    games_ = [[NSArray alloc] init];
    _emptyText = [@"No games yet. Press X or + to add one." copy];
    _backgroundDim = 0.35;
    columns_ = 4;

    backdrop_ = [[UIView alloc] initWithFrame:self.bounds];
    backdrop_.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    backdrop_gradient_ = [[CAGradientLayer alloc] init];
    [backdrop_.layer addSublayer:backdrop_gradient_];
    background_view_ = [[UIImageView alloc] initWithFrame:self.bounds];
    background_view_.autoresizingMask =
        UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    background_view_.clipsToBounds = YES;
    [backdrop_ addSubview:background_view_];
    video_view_ = [[UIView alloc] initWithFrame:self.bounds];
    video_view_.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    video_view_.clipsToBounds = YES;
    video_view_.userInteractionEnabled = NO;
    video_view_.hidden = YES;
    [backdrop_ addSubview:video_view_];
    video_crop_ = CGRectNull;
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(applicationActivityChanged:)
                                                 name:UIApplicationWillEnterForegroundNotification
                                               object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(applicationActivityChanged:)
                                                 name:UIApplicationDidEnterBackgroundNotification
                                               object:nil];
    dim_view_ = [[UIView alloc] initWithFrame:self.bounds];
    dim_view_.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    dim_view_.backgroundColor = [UIColor blackColor];
    [backdrop_ addSubview:dim_view_];
    [self addSubview:backdrop_];
  }
  return self;
}

- (void)dealloc {
  [games_ release];
  [backdrop_ release];
  [backdrop_gradient_ release];
  [background_view_ release];
  [[NSNotificationCenter defaultCenter] removeObserver:self];
  [self stopBackgroundVideo];
  [video_view_ release];
  [dim_view_ release];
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
  [_backgroundProvider release];
  [_backgroundVideoProvider release];
  [super dealloc];
}

- (NSUInteger)gameCount {
  return games_.count;
}

- (BOOL)vertical {
  return self.bounds.size.height > self.bounds.size.width;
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
  if (games_.count &&
      (entrance_pending_ || CACurrentMediaTime() - entrance_started_ < 0.45)) {
    [self playEntrance];
  }
}

- (void)setCover:(UIImage*)cover art:(UIImage*)art forGameAtIndex:(NSInteger)index {
  if (index < 0 || index >= NSInteger(games_.count)) {
    return;
  }
  XeniaConsoleLibraryGame* game = games_[index];
  BOOL cover_changed = NO;
  if (cover && cover != game.image) {
    game.image = cover;
    cover_changed = YES;
  }
  BOOL art_changed = NO;
  if (art && art != game.art) {
    game.art = art;
    art_changed = YES;
  }
  if (cover_changed) {
    for (NSArray<UIControl*>* views in @[ card_views_, grid_views_ ]) {
      if (index < NSInteger(views.count)) {
        UIView* container = [views[index] viewWithTag:kCover];
        if (container) {
          FillCover(container, game);
        }
      }
    }
  }
  if ((cover_changed || art_changed) && index == focus_ && hero_) {
    [self updateShelf:NO];
  }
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

- (void)setBackgroundDim:(CGFloat)dim {
  _backgroundDim = std::clamp<CGFloat>(dim, 0, 1);
  [self reloadBackground];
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

- (void)updateCounter {
  counter_label_.text =
      games_.count && focus_ >= 0
          ? [NSString stringWithFormat:@"%ld of %lu", long(focus_ + 1), (unsigned long)games_.count]
          : @"";
}

- (void)setFocusIndex:(NSInteger)focus animated:(BOOL)animated {
  if (!games_.count || pressing_) {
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
  [self updateCounter];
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

// The theme's gradient (the dashboard's silver, or a deep slate), with the
// custom background over it.
- (void)reloadBackground {
  backdrop_.frame = self.bounds;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  backdrop_gradient_.frame = backdrop_.bounds;
  if (self.theme == XeniaPromptThemeLight) {
    backdrop_gradient_.colors =
        @[ (id)Color(0xF5F6F8).CGColor, (id)Color(0xDDE0E5).CGColor, (id)Color(0xBFC4CB).CGColor ];
  } else {
    backdrop_gradient_.colors =
        @[ (id)Color(0x1D2430).CGColor, (id)Color(0x121821).CGColor, (id)Color(0x0A0D12).CGColor ];
  }
  backdrop_gradient_.locations = @[ @0, @0.55, @1 ];
  [CATransaction commit];

  BOOL fit = NO;
  UIImage* image = nil;
  NSURL* (^video_provider)(XeniaConsoleLibraryLayout, BOOL, CGRect*, double*, double*, BOOL*) =
      [[_backgroundVideoProvider retain] autorelease];
  NSURL* video = nil;
  CGRect crop = CGRectNull;
  double start = 0, end = 0;
  if (video_provider) {
    video = video_provider(self.layout, self.vertical, &crop, &start, &end, &fit);
  }
  if (video) {
    [self showBackgroundVideo:video crop:crop start:start end:end fit:fit];
    background_view_.image = nil;
    background_view_.hidden = YES;
    dim_view_.alpha = self.backgroundDim;
    return;
  }
  [self stopBackgroundVideo];
  UIImage* (^provider)(XeniaConsoleLibraryLayout, BOOL, BOOL*) =
      [[_backgroundProvider retain] autorelease];
  if (provider) {
    image = provider(self.layout, self.vertical, &fit);
  }
  background_view_.image = image;
  background_view_.contentMode =
      fit ? UIViewContentModeScaleAspectFit : UIViewContentModeScaleAspectFill;
  background_view_.hidden = image == nil;
  dim_view_.alpha = image ? self.backgroundDim : 0;
}

// Plays |url| (muted, looping the part from |start| to |end|) behind the
// games; the same file and part keeps playing and only the frame changes.
- (void)showBackgroundVideo:(NSURL*)url
                       crop:(CGRect)crop
                      start:(double)start
                        end:(double)end
                        fit:(BOOL)fit {
  const BOOL boomerang = self.backgroundBoomerang;
  const BOOL same = video_player_ && [video_url_ isEqual:url] && video_start_ == start &&
                    video_end_ == end && video_boomerang_ == boomerang;
  if (!same && boomerang) {
    [self stopBackgroundVideo];
    AVPlayerItem* item = [AVPlayerItem playerItemWithURL:url];
    if (end > start + 0.1) {
      item.forwardPlaybackEndTime = CMTimeMakeWithSeconds(end, 600);
    }
    item.reversePlaybackEndTime = CMTimeMakeWithSeconds(start, 600);
    video_player_ = [[AVQueuePlayer alloc] initWithItems:@[ item ]];
    video_player_.muted = YES;
    video_player_.preventsDisplaySleepDuringVideoPlayback = NO;
    video_player_.actionAtItemEnd = AVPlayerActionAtItemEndPause;
    if (start > 0) {
      [video_player_ seekToTime:CMTimeMakeWithSeconds(start, 600)
                toleranceBefore:kCMTimeZero
                 toleranceAfter:kCMTimeZero];
    }
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(backgroundVideoReachedEnd:)
                                                 name:AVPlayerItemDidPlayToEndTimeNotification
                                               object:item];
    video_layer_ = [[AVPlayerLayer playerLayerWithPlayer:video_player_] retain];
    [video_view_.layer addSublayer:video_layer_];
    video_url_ = [url copy];
    video_start_ = start;
    video_end_ = end;
    video_boomerang_ = YES;
    video_direction_ = 1;
  } else if (!same) {
    [self stopBackgroundVideo];
    AVPlayerItem* item = [AVPlayerItem playerItemWithURL:url];
    video_player_ = [[AVQueuePlayer alloc] init];
    video_player_.muted = YES;
    video_player_.preventsDisplaySleepDuringVideoPlayback = NO;
    CMTimeRange range = kCMTimeRangeInvalid;
    if (end > start + 0.1) {
      range = CMTimeRangeFromTimeToTime(CMTimeMakeWithSeconds(start, 600),
                                        CMTimeMakeWithSeconds(end, 600));
    } else if (start > 0) {
      const double duration = XeniaVideoDuration(url);
      if (duration > start + 0.1) {
        range = CMTimeRangeFromTimeToTime(CMTimeMakeWithSeconds(start, 600),
                                          CMTimeMakeWithSeconds(duration, 600));
      }
    }
    if (CMTIMERANGE_IS_VALID(range)) {
      video_looper_ = [[AVPlayerLooper alloc] initWithPlayer:video_player_
                                                templateItem:item
                                                   timeRange:range];
    } else {
      video_looper_ = [[AVPlayerLooper alloc] initWithPlayer:video_player_ templateItem:item];
    }
    video_layer_ = [[AVPlayerLayer playerLayerWithPlayer:video_player_] retain];
    [video_view_.layer addSublayer:video_layer_];
    video_url_ = [url copy];
    video_start_ = start;
    video_end_ = end;
    video_boomerang_ = NO;
    video_direction_ = 1;
  }
  video_crop_ = crop;
  video_fit_ = fit;
  video_view_.hidden = NO;
  [self layoutBackgroundVideo];
  [self updateBackgroundPlayback];
}

// Plays while the library is on screen and the app is active.
- (void)updateBackgroundPlayback {
  if (!video_player_) {
    return;
  }
  if (self.window && !self.hidden && !_backgroundPaused &&
      [UIApplication sharedApplication].applicationState != UIApplicationStateBackground) {
    if (video_boomerang_) {
      video_player_.rate = video_direction_;
    } else {
      [video_player_ play];
    }
  } else {
    [video_player_ pause];
  }
}

// Boomerang: the item stopped at its end (forward) or its start (backward);
// it turns round. A video that can't play backward starts over instead.
- (void)backgroundVideoReachedEnd:(NSNotification*)notification {
  AVPlayerItem* item = notification.object;
  if (!video_boomerang_ || item != video_player_.currentItem) {
    return;
  }
  if (video_direction_ > 0 && item.canPlayReverse) {
    video_direction_ = -1;
  } else {
    video_direction_ = 1;
    if (!item.canPlayReverse) {
      [video_player_ seekToTime:CMTimeMakeWithSeconds(video_start_, 600)
                toleranceBefore:kCMTimeZero
                 toleranceAfter:kCMTimeZero];
    }
  }
  [self updateBackgroundPlayback];
}

- (void)reloadBackgroundWithCrossfade:(NSTimeInterval)seconds {
  if (seconds <= 0 || !self.window) {
    [self reloadBackground];
    return;
  }
  [UIView transitionWithView:backdrop_
                    duration:seconds
                     options:UIViewAnimationOptionTransitionCrossDissolve |
                             UIViewAnimationOptionAllowUserInteraction
                  animations:^{
                    [self reloadBackground];
                  }
                  completion:nil];
}

- (void)setBackgroundPaused:(BOOL)paused {
  _backgroundPaused = paused;
  [self updateBackgroundPlayback];
}

- (void)applicationActivityChanged:(NSNotification* __unused)notification {
  [self updateBackgroundPlayback];
}

// A crop fills the view with that part of the frame: the layer is the whole
// frame, scaled so the crop covers the view.
- (void)layoutBackgroundVideo {
  if (!video_layer_) {
    return;
  }
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  const CGRect bounds = video_view_.bounds;
  const CGRect crop = video_crop_;
  if (video_fit_) {
    video_layer_.videoGravity = AVLayerVideoGravityResizeAspect;
    video_layer_.frame = bounds;
  } else if (!CGRectIsNull(crop) && crop.size.width > 0.001 && crop.size.height > 0.001) {
    video_layer_.videoGravity = AVLayerVideoGravityResize;
    const CGFloat w = bounds.size.width / crop.size.width;
    const CGFloat h = bounds.size.height / crop.size.height;
    video_layer_.frame = CGRectMake(-crop.origin.x * w, -crop.origin.y * h, w, h);
  } else {
    video_layer_.videoGravity = AVLayerVideoGravityResizeAspectFill;
    video_layer_.frame = bounds;
  }
  [CATransaction commit];
}

- (void)stopBackgroundVideo {
  if (video_player_.currentItem) {
    [[NSNotificationCenter defaultCenter] removeObserver:self
                                                    name:AVPlayerItemDidPlayToEndTimeNotification
                                                  object:nil];
  }
  video_boomerang_ = NO;
  [video_player_ pause];
  [video_looper_ disableLooping];
  [video_layer_ removeFromSuperlayer];
  [video_layer_ release];
  video_layer_ = nil;
  [video_looper_ release];
  video_looper_ = nil;
  [video_player_ release];
  video_player_ = nil;
  [video_url_ release];
  video_url_ = nil;
  video_view_.hidden = YES;
}

- (void)didMoveToWindow {
  [super didMoveToWindow];
  [self updateBackgroundPlayback];
}

- (void)setHidden:(BOOL)hidden {
  [super setHidden:hidden];
  [self updateBackgroundPlayback];
}

- (void)rebuild {
  built_for_size_ = self.bounds.size;
  PromptPalette p = [self palette];
  self.backgroundColor = Color(self.theme == XeniaPromptThemeLight ? 0xDDE0E5 : 0x10151D);
  [self reloadBackground];
  [self rebuildHeader];
  [self rebuildFooter];

  [body_ removeFromSuperview];
  [body_ release];
  [card_views_ removeAllObjects];
  [grid_views_ removeAllObjects];
  [hero_ removeFromSuperview];
  hero_ = nil;
  grid_ = nil;
  const CGRect safe = [self safeBounds];
  const CGFloat top = CGRectGetMaxY(header_.frame);
  const CGFloat bottom = CGRectGetMinY(footer_.frame);
  body_ = [[UIView alloc]
      initWithFrame:CGRectMake(0, top, self.bounds.size.width, std::max<CGFloat>(bottom - top, 0))];
  body_.clipsToBounds = YES;
  [self insertSubview:body_ aboveSubview:backdrop_];

  if (!games_.count) {
    UILabel* empty = MakeLabel(self.emptyText, [UIFont systemFontOfSize:15], p.muted);
    empty.textAlignment = NSTextAlignmentCenter;
    WrapByWord(empty, 0);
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
  button.backgroundColor = Color(p.row, 0.92);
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
  const BOOL narrow = safe.size.width < 560;

  // Profile chip.
  UIControl* chip = [[[UIControl alloc] init] autorelease];
  chip.backgroundColor = Color(p.row, 0.92);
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
  CGFloat chip_width = 36;
  if (!narrow) {
    UIFont* name_font = [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold];
    NSString* name = profile_name_.length ? profile_name_ : @"Sign In";
    UILabel* name_label = MakeLabel(name, name_font, p.text);
    name_label.lineBreakMode = NSLineBreakByTruncatingTail;
    const CGFloat name_width = std::min<CGFloat>(TextWidth(name, name_font), 150);
    name_label.frame = CGRectMake(40, 0, name_width, 36);
    [chip addSubview:name_label];
    chip_width = 40 + name_width + 10;
    if (profile_score_.length) {
      UIFont* score_font = [UIFont systemFontOfSize:12];
      UILabel* score = MakeLabel(profile_score_, score_font, p.muted);
      score.frame = CGRectMake(chip_width - 2, 0, TextWidth(profile_score_, score_font), 36);
      [chip addSubview:score];
      chip_width += score.frame.size.width + 8;
    }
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
  toggle.backgroundColor = Color(p.row, 0.92);
  toggle.layer.cornerRadius = 8;
  toggle.layer.borderWidth = 1;
  toggle.layer.borderColor = Color(p.border).CGColor;
  NSArray<NSString*>* names = @[ @"Cards", @"Shelf" ];
  const CGFloat button_width = narrow ? 50 : 58;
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
    button.frame = CGRectMake(x, 2, button_width, 28);
    [button addTarget:self
                  action:@selector(layoutTapped:)
        forControlEvents:UIControlEventTouchUpInside];
    [toggle addSubview:button];
    x += button_width;
  }
  toggle.frame = CGRectMake(right - (x + 2), y + 2, x + 2, 32);
  [header_ addSubview:toggle];
  right = CGRectGetMinX(toggle.frame) - 12;

  // "Library", and the dashboard's "3 of 24" beside it.
  const CGFloat left = CGRectGetMinX(safe) + kPad;
  UIFont* title_font = RoundedFont(narrow ? 22 : 26, UIFontWeightBold);
  UILabel* title = MakeLabel(@"Library", title_font, p.text);
  title.accessibilityTraits = UIAccessibilityTraitHeader;
  const CGFloat title_width =
      std::min<CGFloat>(TextWidth(@"Library", title_font), std::max<CGFloat>(right - left, 0));
  title.frame = CGRectMake(left, y - 2, title_width, 40);
  [header_ addSubview:title];
  counter_label_ = MakeLabel(@"", [UIFont systemFontOfSize:13 weight:UIFontWeightMedium], p.muted);
  const CGFloat counter_x = CGRectGetMaxX(title.frame) + 10;
  counter_label_.frame =
      CGRectMake(counter_x, y + 12, std::max<CGFloat>(right - counter_x, 0), 20);
  [header_ addSubview:counter_label_];
  [self updateCounter];
}

- (void)rebuildFooter {
  PromptPalette p = [self palette];
  const CGRect safe = [self safeBounds];
  [footer_ removeFromSuperview];
  [footer_ release];
  const CGFloat height = 40 + (self.bounds.size.height - CGRectGetMaxY(safe));
  footer_ = [[UIView alloc] initWithFrame:CGRectMake(0, self.bounds.size.height - height,
                                                     self.bounds.size.width, height)];
  footer_.backgroundColor = Color(p.footer, 0.94);
  UIView* line = [[[UIView alloc] initWithFrame:CGRectMake(0, 0, footer_.bounds.size.width, 1)]
      autorelease];
  line.backgroundColor = Color(p.border);
  [footer_ addSubview:line];
  [self addSubview:footer_];

  CGFloat x = CGRectGetMinX(safe) + kPad;
  const CGFloat right = CGRectGetMaxX(safe) - kPad;
  NSArray<NSArray<NSString*>*>* legend = @[
    @[ @"A", @"Play" ], @[ @"START", @"Game Options" ], @[ @"X", @"Add Game" ],
    @[ @"Y", @"Profiles" ], @[ @"LB RB", @"Layout" ]
  ];
  UIFont* font = [UIFont systemFontOfSize:13];
  for (NSArray<NSString*>* item in legend) {
    UIView* glyph = MakeGlyph(item[0], p, 22);
    const CGFloat label_width = TextWidth(item[1], font);
    if (x + glyph.bounds.size.width + 6 + label_width > right) {
      break;
    }
    glyph.center = CGPointMake(x + glyph.bounds.size.width / 2, 20);
    [footer_ addSubview:glyph];
    x += glyph.bounds.size.width + 6;
    UILabel* label = MakeLabel(item[1], font, p.foot_text);
    label.frame = CGRectMake(x, 0, label_width, 40);
    [footer_ addSubview:label];
    x += label_width + 16;
  }
  status_label_ = MakeLabel(self.statusText, [UIFont systemFontOfSize:12], p.muted);
  status_label_.textAlignment = NSTextAlignmentRight;
  status_label_.lineBreakMode = NSLineBreakByTruncatingTail;
  status_label_.frame = CGRectMake(x, 0, std::max<CGFloat>(right - x, 0), 40);
  [footer_ addSubview:status_label_];
}

// ---------------------------------------------------------------------------
// Cards: a carousel of game cases.
// ---------------------------------------------------------------------------
// A case: the cover, with the title (and the compatibility badge at the end
// of its line) and the meta under it.
- (UIControl*)caseViewAt:(NSInteger)index {
  XeniaConsoleLibraryGame* game = games_[index];
  PromptPalette p = [self palette];
  UIControl* view = [[[UIControl alloc] init] autorelease];
  view.tag = index;
  view.backgroundColor = Color(CaseRGB(self.theme));
  view.layer.cornerRadius = 8;
  view.layer.borderColor = Color(kAccent).CGColor;
  view.layer.shadowColor = [UIColor blackColor].CGColor;
  view.layer.shadowOffset = CGSizeMake(0, 4);
  view.isAccessibilityElement = YES;
  view.accessibilityLabel = game.title;
  view.accessibilityValue = game.compatText.length
                                ? [NSString stringWithFormat:@"%@, %@", game.compatText,
                                                             game.subtitle ?: @""]
                                : game.subtitle;
  [view addSubview:MakeCover(game, 4)];
  UILabel* title = MakeLabel(game.title, [UIFont systemFontOfSize:12 weight:UIFontWeightSemibold],
                             p.text);
  title.tag = kTitle;
  WrapByWord(title, 2);
  [view addSubview:title];
  UILabel* pill = MakePill(game);
  if (pill) {
    [view addSubview:pill];
  }
  UILabel* meta = MakeLabel(game.subtitle, [UIFont systemFontOfSize:11], p.muted);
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

- (void)layoutCase:(UIControl*)view width:(CGFloat)width focused:(BOOL)focused {
  const CGFloat cover_width = width - kCaseInset * 2;
  const CGFloat cover_height = std::round(cover_width * kCoverAspect);
  [view viewWithTag:kCover].frame = CGRectMake(kCaseInset, kCaseInset, cover_width, cover_height);
  const CGFloat text_y = kCaseInset + cover_height + 6;
  CGFloat title_right = width - 8;
  UIView* pill = [view viewWithTag:kPill];
  if (pill) {
    // At the end of the title's first line; hidden if the case is too
    // narrow for both.
    const CGFloat pill_width = pill.bounds.size.width;
    pill.hidden = pill_width > width * 0.55;
    if (!pill.hidden) {
      pill.frame = CGRectMake(width - 7 - pill_width, text_y, pill_width, 17);
      title_right = CGRectGetMinX(pill.frame) - 5;
    }
  }
  UILabel* title = (UILabel*)[view viewWithTag:kTitle];
  title.frame = CGRectMake(8, text_y, std::max<CGFloat>(title_right - 8, 0), 30);
  [view viewWithTag:kMeta].frame = CGRectMake(8, text_y + 30, width - 16, 14);
  view.layer.borderWidth = focused ? 3 : 0;
  view.layer.shadowOpacity = focused ? 0.38 : 0.16;
  view.layer.shadowRadius = focused ? 12 : 4;
  view.accessibilityTraits =
      UIAccessibilityTraitButton | (focused ? UIAccessibilityTraitSelected : 0);
}

- (void)buildCards {
  for (NSInteger i = 0; i < NSInteger(games_.count); ++i) {
    UIControl* view = [self caseViewAt:i];
    [body_ addSubview:view];
    [card_views_ addObject:view];
  }
  UIPanGestureRecognizer* pan =
      [[[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(cardsPanned:)]
          autorelease];
  [body_ addGestureRecognizer:pan];
  [self layoutCards:NO];
}

- (CGFloat)bigCardWidth {
  const CGFloat height = body_.bounds.size.height;
  const CGRect safe = [self safeBounds];
  const CGFloat by_height = (height - 30 - kLabelArea - kCaseInset) / kCoverAspect + kCaseInset * 2;
  return std::floor(std::clamp<CGFloat>(std::min(by_height, safe.size.width * 0.46), 90, 230));
}

- (void)layoutCards:(BOOL)animated {
  const CGRect safe = [self safeBounds];
  const CGFloat height = body_.bounds.size.height;
  // The focused case is the largest; the others are four fifths of it.
  const CGFloat big = [self bigCardWidth];
  const CGFloat small = std::floor(big * 0.8);
  const NSInteger n = NSInteger(card_views_.count);
  const CGFloat left = CGRectGetMinX(safe) + kPad;
  const CGFloat visible = safe.size.width - kPad * 2;
  const CGFloat row_width = (n - 1) * small + big + (n - 1) * kGap;
  const CGFloat focus_center = focus_ * (small + kGap) + big / 2;
  // Toward the middle, stopping at the ends; a short row starts at the left.
  CGFloat offset = visible / 2 - focus_center;
  offset = std::min<CGFloat>(offset, 0);
  offset = std::max<CGFloat>(offset, std::min<CGFloat>(visible - row_width, 0));
  const CGFloat big_height = std::round((big - kCaseInset * 2) * kCoverAspect) + kCaseInset + kLabelArea;
  // The cases share a top line, as on the dashboard; the focused one rises
  // a little above it.
  const CGFloat row_top = std::max<CGFloat>(std::round((height - 10 - big_height) / 2), 8);
  void (^apply)(void) = ^{
    CGFloat x = left + offset;
    for (NSInteger i = 0; i < n; ++i) {
      UIControl* view = card_views_[i];
      const BOOL focused = i == focus_;
      const CGFloat width = focused ? big : small;
      const CGFloat card_height =
          std::round((width - kCaseInset * 2) * kCoverAspect) + kCaseInset + kLabelArea;
      const CGFloat y = focused ? row_top : row_top + std::round((big_height - card_height) / 2);
      view.frame = CGRectMake(x, y, width, card_height);
      [self layoutCase:view width:width focused:focused];
      view.alpha = focused ? 1.0 : 0.86;
      x += width + kGap;
    }
  };
  if (animated) {
    [UIView animateWithDuration:kMoveDuration
                          delay:0
                        options:UIViewAnimationOptionBeginFromCurrentState |
                                UIViewAnimationOptionAllowUserInteraction |
                                UIViewAnimationOptionCurveEaseOut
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
  const CGFloat step = std::max<CGFloat>([self bigCardWidth] * 0.8 + kGap, 40);
  const NSInteger delta = NSInteger(std::lround(-[pan translationInView:body_].x / step));
  [self setFocusIndex:pan_start_focus_ + delta animated:YES];
}

// ---------------------------------------------------------------------------
// Shelf: the focused game's art, with its title, details and Play over the
// art's foot, above the grid (upright) or beside it (wide).
// ---------------------------------------------------------------------------
- (void)buildShelf {
  const CGRect safe = [self safeBounds];
  const CGRect body = body_.frame;
  const CGFloat left = CGRectGetMinX(safe) + kPad;
  const CGFloat width = safe.size.width - kPad * 2;
  const BOOL vertical = self.vertical;
  // The art runs to the screen's edges, behind the header, and fades into
  // the library; the grid starts where it has faded and its covers fade out
  // under it as they scroll up.
  CGRect hero_frame;
  CGRect grid_frame;
  if (vertical) {
    const CGFloat art_bottom =
        CGRectGetMinY(body) + std::round(std::clamp<CGFloat>(body.size.height * 0.5, 230, 520));
    hero_frame = CGRectMake(0, 0, self.bounds.size.width, art_bottom);
    const CGFloat grid_top = art_bottom - CGRectGetMinY(body) - 26;
    grid_frame = CGRectMake(left, grid_top, width, std::max<CGFloat>(body.size.height - grid_top, 0));
    columns_ = width >= 600 ? 4 : 3;
  } else {
    const CGFloat text_width = std::round(std::min<CGFloat>(380, width * 0.4));
    const CGFloat art_right = left + text_width + kPad * 2;
    hero_frame = CGRectMake(0, 0, art_right, CGRectGetMaxY(body));
    const CGFloat grid_x = left + text_width + kPad;
    grid_frame = CGRectMake(grid_x, 0, CGRectGetMaxX(safe) - kPad - grid_x, body.size.height);
    // The covers (and a focused one grown into the grid's margin) start
    // here; the hero's art and wash fade out before it, so nothing dims the
    // first column.
    hero_grid_start_ = grid_x - 12;
    columns_ = grid_frame.size.width >= 560 ? 5 : 4;
  }
  hero_ = [[[UIView alloc] initWithFrame:hero_frame] autorelease];
  hero_.clipsToBounds = YES;
  [self insertSubview:hero_ aboveSubview:body_];

  // The grid clips with soft edges, wide enough for a focused cover to grow.
  const CGFloat margin = 10;
  UIView* container = [[[UIView alloc]
      initWithFrame:CGRectInset(grid_frame, -margin, 0)] autorelease];
  container.clipsToBounds = YES;
  CAGradientLayer* edges = [CAGradientLayer layer];
  edges.frame = container.bounds;
  const CGFloat h = std::max<CGFloat>(container.bounds.size.height, 1);
  const CGFloat top_fade = (vertical ? 40 : 16) / h;
  const CGFloat bottom_fade = 16 / h;
  edges.colors = @[ (id)[UIColor clearColor].CGColor, (id)[UIColor blackColor].CGColor,
                    (id)[UIColor blackColor].CGColor, (id)[UIColor clearColor].CGColor ];
  edges.locations = @[ @0, @(top_fade), @(1 - bottom_fade), @1 ];
  container.layer.mask = edges;
  [body_ addSubview:container];

  grid_ = [[[UIScrollView alloc] initWithFrame:CGRectInset(container.bounds, margin, 0)]
      autorelease];
  grid_.showsVerticalScrollIndicator = NO;
  grid_.alwaysBounceVertical = YES;
  grid_.clipsToBounds = NO;
  [container addSubview:grid_];
  const CGFloat gap = 12;
  const CGFloat cell =
      std::floor((grid_frame.size.width - gap * (columns_ - 1)) / columns_);
  const CGFloat cell_height = std::round(cell * kCoverAspect);
  const CGFloat top_inset = vertical ? 34 : 16;
  for (NSInteger i = 0; i < NSInteger(games_.count); ++i) {
    UIControl* view = [[[UIControl alloc] init] autorelease];
    view.tag = i;
    view.layer.cornerRadius = 8;
    view.layer.borderWidth = 3;
    view.layer.shadowColor = [UIColor blackColor].CGColor;
    view.layer.shadowOffset = CGSizeMake(0, 3);
    view.isAccessibilityElement = YES;
    view.accessibilityLabel = games_[i].title;
    view.frame = CGRectMake((i % columns_) * (cell + gap),
                            top_inset + (i / columns_) * (cell_height + gap), cell, cell_height);
    UIView* cover = MakeCover(games_[i], 8);
    cover.frame = view.bounds;
    cover.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [view addSubview:cover];
    [view addTarget:self action:@selector(gameTapped:) forControlEvents:UIControlEventTouchUpInside];
    UILongPressGestureRecognizer* hold = [[[UILongPressGestureRecognizer alloc]
        initWithTarget:self
                action:@selector(gameHeld:)] autorelease];
    [view addGestureRecognizer:hold];
    [grid_ addSubview:view];
    [grid_views_ addObject:view];
  }
  const NSInteger rows = (NSInteger(games_.count) + columns_ - 1) / columns_;
  grid_.contentSize =
      CGSizeMake(grid_frame.size.width, top_inset + rows * (cell_height + gap) + 10);
  [self updateShelf:NO];
}

- (UIButton*)shelfButton:(NSString*)title primary:(BOOL)primary action:(SEL)action {
  PromptPalette p = [self palette];
  UIButton* button = [UIButton buttonWithType:UIButtonTypeCustom];
  [button setTitle:title forState:UIControlStateNormal];
  button.titleLabel.font = [UIFont systemFontOfSize:primary ? 16 : 13
                                             weight:primary ? UIFontWeightBold
                                                            : UIFontWeightSemibold];
  button.titleLabel.adjustsFontSizeToFitWidth = YES;
  button.titleLabel.minimumScaleFactor = 0.8;
  [button setTitleColor:Color(primary ? kAccentText : p.text) forState:UIControlStateNormal];
  button.backgroundColor = primary ? Color(kAccent) : Color(p.row, 0.85);
  button.layer.cornerRadius = 10;
  if (!primary) {
    button.layer.borderWidth = 1;
    button.layer.borderColor = Color(p.border).CGColor;
  }
  [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
  return button;
}

// The grid's covers: the focused one larger and in front, the others a
// little dimmed, as the cases are in Cards.
- (void)styleGrid:(BOOL)animated {
  UIControl* focused_view = nil;
  for (UIControl* view in grid_views_) {
    if (view.tag == focus_) {
      focused_view = view;
    }
  }
  if (focused_view) {
    [grid_ bringSubviewToFront:focused_view];
  }
  void (^apply)(void) = ^{
    for (UIControl* view in grid_views_) {
      const BOOL focused = view == focused_view;
      view.transform = focused ? CGAffineTransformMakeScale(1.1, 1.1) : CGAffineTransformIdentity;
      view.alpha = focused ? 1.0 : 0.82;
      view.layer.borderColor = (focused ? Color(kAccent) : [UIColor clearColor]).CGColor;
      view.layer.shadowOpacity = focused ? 0.45 : 0.12;
      view.layer.shadowRadius = focused ? 12 : 3;
      view.accessibilityTraits =
          UIAccessibilityTraitButton | (focused ? UIAccessibilityTraitSelected : 0);
    }
  };
  if (animated) {
    [UIView animateWithDuration:kMoveDuration
                          delay:0
                        options:UIViewAnimationOptionBeginFromCurrentState |
                                UIViewAnimationOptionAllowUserInteraction |
                                UIViewAnimationOptionCurveEaseOut
                     animations:apply
                     completion:nil];
  } else {
    apply();
  }
  if (focused_view) {
    CGRect frame = CGRectInset(focused_view.frame, 0, -16);
    [grid_ scrollRectToVisible:frame animated:animated];
  }
}

- (void)updateShelf:(BOOL)animated {
  PromptPalette p = [self palette];
  [self styleGrid:animated];

  NSArray<UIView*>* old_views = [[hero_.subviews copy] autorelease];
  if (focus_ < 0 || !hero_) {
    for (UIView* view in old_views) {
      [view removeFromSuperview];
    }
    return;
  }
  XeniaConsoleLibraryGame* game = games_[focus_];
  const BOOL vertical = self.vertical;
  const CGSize size = hero_.bounds.size;
  const CGRect safe = [self convertRect:[self safeBounds] toView:hero_];

  // The art, fading into the library: towards the foot when upright, towards
  // the grid when wide, and a little under the header.
  UIView* art_layer = [[[UIView alloc] initWithFrame:hero_.bounds] autorelease];
  art_layer.userInteractionEnabled = NO;
  UIImage* art_image =
      game.art ? XeniaCropImage(game.art, vertical ? game.artCropVertical : game.artCropWide)
               : game.image;
  if (art_image) {
    UIImageView* art = [[[UIImageView alloc] initWithImage:art_image] autorelease];
    art.contentMode = UIViewContentModeScaleAspectFill;
    art.clipsToBounds = YES;
    art.frame = art_layer.bounds;
    [art_layer addSubview:art];
  } else {
    UIView* tile = [[[UIView alloc] initWithFrame:art_layer.bounds] autorelease];
    tile.backgroundColor = Color(game.tileRGB ? game.tileRGB : p.row);
    [art_layer addSubview:tile];
  }
  CAGradientLayer* fade = [CAGradientLayer layer];
  fade.frame = art_layer.bounds;
  if (vertical) {
    fade.colors = @[ (id)Color(0, 0.45).CGColor, (id)Color(0, 1).CGColor, (id)Color(0, 1).CGColor,
                     (id)Color(0, 0).CGColor ];
    fade.locations = @[ @0, @0.22, @0.5, @1 ];
  } else {
    fade.startPoint = CGPointMake(0, 0.5);
    fade.endPoint = CGPointMake(1, 0.5);
    fade.colors = @[ (id)Color(0, 1).CGColor, (id)Color(0, 0.85).CGColor,
                     (id)Color(0, 0).CGColor, (id)Color(0, 0).CGColor ];
    const CGFloat end = std::clamp<CGFloat>(hero_grid_start_ / std::max<CGFloat>(size.width, 1),
                                            0.3, 1);
    fade.locations = @[ @0, @(end * 0.6), @(end), @1 ];
  }
  art_layer.layer.mask = fade;
  [hero_ addSubview:art_layer];

  // A wash of the library's colour behind the text, so it reads over any art.
  UIView* text_layer = [[[UIView alloc] initWithFrame:hero_.bounds] autorelease];
  const uint32_t base = self.theme == XeniaPromptThemeLight ? 0xE9ECF0 : 0x10151D;
  CAGradientLayer* wash = [CAGradientLayer layer];
  wash.frame = text_layer.bounds;
  wash.colors = @[ (id)Color(base, 0).CGColor, (id)Color(base, 0.55).CGColor,
                   (id)Color(base, 0.85).CGColor ];
  wash.locations = vertical ? @[ @0.45, @0.75, @1 ] : @[ @0.4, @0.72, @1 ];
  // In a view of its own, so the sideways fade below leaves the text alone.
  UIView* wash_view = [[[UIView alloc] initWithFrame:text_layer.bounds] autorelease];
  wash_view.userInteractionEnabled = NO;
  [wash_view.layer addSublayer:wash];
  [text_layer addSubview:wash_view];
  if (!vertical) {
    // Wide: the wash fades out sideways too, gone where the covers start,
    // instead of ending in a hard edge over the first column.
    CAGradientLayer* side = [CAGradientLayer layer];
    side.frame = wash_view.bounds;
    side.startPoint = CGPointMake(0, 0.5);
    side.endPoint = CGPointMake(1, 0.5);
    const CGFloat end = std::clamp<CGFloat>(hero_grid_start_ / std::max<CGFloat>(size.width, 1),
                                            0.3, 1);
    side.colors = @[ (id)Color(0, 1).CGColor, (id)Color(0, 1).CGColor, (id)Color(0, 0).CGColor,
                     (id)Color(0, 0).CGColor ];
    side.locations = @[ @0, @(std::max<CGFloat>(end - 0.18, 0)), @(end), @1 ];
    wash_view.layer.mask = side;
  }

  const CGFloat inner_x = std::max<CGFloat>(CGRectGetMinX(safe), 0) + kPad;
  const CGFloat inner =
      vertical ? std::min<CGFloat>(size.width, CGRectGetMaxX(safe)) - kPad - inner_x
               : size.width - kPad * 2 - inner_x;
  CGFloat y = size.height - (vertical ? 34 : 14);
  if (!vertical) {
    // Clear of the footer.
    y = std::min<CGFloat>(y, CGRectGetMaxY(safe) - 54);
  }
  const CGFloat button_height = 42;
  y -= button_height;
  const CGFloat play_width = std::round((inner - 10) * 0.55);
  UIButton* play = [self shelfButton:@"Play" primary:YES action:@selector(playTapped)];
  play.frame = CGRectMake(inner_x, y, play_width, button_height);
  [text_layer addSubview:play];
  UIButton* options = [self shelfButton:@"Game Options" primary:NO action:@selector(optionsTapped)];
  options.frame =
      CGRectMake(inner_x + play_width + 10, y, inner - play_width - 10, button_height);
  [text_layer addSubview:options];
  y -= 14;
  if (game.progress >= 0) {
    y -= 4;
    UIView* track = [[[UIView alloc] initWithFrame:CGRectMake(inner_x, y, inner, 4)] autorelease];
    track.backgroundColor = Color(p.track);
    track.layer.cornerRadius = 2;
    track.clipsToBounds = YES;
    UIView* fill = [[[UIView alloc]
        initWithFrame:CGRectMake(0, 0, inner * std::clamp<CGFloat>(game.progress, 0, 1), 4)]
        autorelease];
    fill.backgroundColor = Color(kAccent);
    [track addSubview:fill];
    [text_layer addSubview:track];
    y -= 8;
  }
  UIFont* detail_font = [UIFont systemFontOfSize:13];
  if (game.subtitle.length) {
    const CGFloat h = WrappedHeight(game.subtitle, detail_font, inner, 2);
    y -= h;
    UILabel* label = MakeLabel(game.subtitle, detail_font, p.muted);
    WrapByWord(label, 2);
    label.frame = CGRectMake(inner_x, y, inner, h);
    [text_layer addSubview:label];
    y -= 6;
  }
  // The title, with the compatibility badge at the end of its last line's
  // row, as on the cases.
  UILabel* pill = MakePill(game);
  CGFloat title_width = inner;
  if (pill) {
    title_width = std::max<CGFloat>(inner - pill.bounds.size.width - 10, inner * 0.5);
  }
  UIFont* title_font = RoundedFont(vertical || size.width >= 320 ? 26 : 21, UIFontWeightBold);
  const CGFloat title_height = WrappedHeight(game.title, title_font, title_width, 3);
  y -= title_height;
  UILabel* title = MakeLabel(game.title, title_font, p.text);
  WrapByWord(title, 3);
  title.frame = CGRectMake(inner_x, std::max<CGFloat>(y, 8), title_width, title_height);
  [text_layer addSubview:title];
  if (pill) {
    const CGFloat line = std::ceil(title_font.lineHeight);
    pill.frame = CGRectMake(inner_x + inner - pill.bounds.size.width,
                            CGRectGetMaxY(title.frame) - line + (line - 17) / 2,
                            pill.bounds.size.width, 17);
    [text_layer addSubview:pill];
  }
  [hero_ addSubview:text_layer];

  if (!animated) {
    for (UIView* view in old_views) {
      [view removeFromSuperview];
    }
    return;
  }
  // The new art fades in rising from the foot (upright) or from the left
  // (wide), over the old, and the text follows it.
  const CGAffineTransform from = vertical ? CGAffineTransformMakeTranslation(0, 28)
                                          : CGAffineTransformMakeTranslation(-28, 0);
  art_layer.alpha = 0;
  art_layer.transform = CGAffineTransformConcat(from, CGAffineTransformMakeScale(1.03, 1.03));
  text_layer.alpha = 0;
  text_layer.transform = CGAffineTransformMakeTranslation(0, 10);
  [UIView animateWithDuration:0.42
      delay:0
      options:UIViewAnimationOptionCurveEaseOut | UIViewAnimationOptionAllowUserInteraction
      animations:^{
        art_layer.alpha = 1;
        art_layer.transform = CGAffineTransformIdentity;
        for (UIView* view in old_views) {
          view.alpha = 0;
        }
      }
      completion:^(__unused BOOL finished) {
        for (UIView* view in old_views) {
          [view removeFromSuperview];
        }
      }];
  [UIView animateWithDuration:0.28
                        delay:0.1
                      options:UIViewAnimationOptionCurveEaseOut |
                              UIViewAnimationOptionAllowUserInteraction
                   animations:^{
                     text_layer.alpha = 1;
                     text_layer.transform = CGAffineTransformIdentity;
                   }
                   completion:nil];
}

- (CGFloat)shelfArtAspectVertical:(BOOL)vertical {
  // The art's own frame when the Shelf is up in that orientation, else as
  // buildShelf would lay it out on the screen turned.
  if (hero_ && self.layout == XeniaConsoleLibraryLayoutShelf && vertical == self.vertical &&
      hero_.bounds.size.height > 0) {
    return hero_.bounds.size.width / hero_.bounds.size.height;
  }
  CGSize size = self.bounds.size;
  if ((size.height > size.width) != vertical) {
    size = CGSizeMake(size.height, size.width);
  }
  const CGFloat header = 90;
  const CGFloat footer = 56;
  if (vertical) {
    const CGFloat body = std::max<CGFloat>(size.height - header - footer, 1);
    const CGFloat height = header + std::round(std::clamp<CGFloat>(body * 0.5, 230, 520));
    return size.width / std::max<CGFloat>(height, 1);
  }
  const CGFloat inner = size.width - 2 * 48 - kPad * 2;
  const CGFloat text_width = std::round(std::min<CGFloat>(380, inner * 0.4));
  const CGFloat width = 48 + kPad + text_width + kPad * 2;
  return width / std::max<CGFloat>(size.height - footer, 1);
}

- (CGRect)focusedArtFrameInView:(UIView*)view {
  if (hero_) {
    return [hero_ convertRect:hero_.bounds toView:view];
  }
  if (focus_ >= 0 && focus_ < NSInteger(card_views_.count)) {
    UIView* cover = [card_views_[focus_] viewWithTag:kCover];
    return [cover convertRect:cover.bounds toView:view];
  }
  return CGRectZero;
}

// ---------------------------------------------------------------------------
// Motion.
// ---------------------------------------------------------------------------
- (void)playEntrance {
  if (!body_ || !games_.count) {
    // Once the games are in (at start-up they arrive a moment later).
    entrance_pending_ = YES;
    return;
  }
  entrance_pending_ = NO;
  entrance_started_ = CACurrentMediaTime();
  // The header and footer fade up, the art fades in, and the games pop up
  // into place one after another, as My Games fills on the dashboard.
  for (UIView* view in @[ header_, footer_ ]) {
    view.alpha = 0;
  }
  [UIView animateWithDuration:0.3
                   animations:^{
                     header_.alpha = 1;
                     footer_.alpha = 1;
                   }];
  if (hero_) {
    hero_.alpha = 0;
    hero_.transform = CGAffineTransformMakeScale(1.04, 1.04);
    [UIView animateWithDuration:0.55
                          delay:0.05
                        options:UIViewAnimationOptionCurveEaseOut |
                                UIViewAnimationOptionAllowUserInteraction
                     animations:^{
                       hero_.alpha = 1;
                       hero_.transform = CGAffineTransformIdentity;
                     }
                     completion:nil];
  }
  NSArray<UIControl*>* views = card_views_.count ? card_views_ : grid_views_;
  const CGRect visible = [body_ convertRect:body_.bounds toView:nil];
  NSInteger order = 0;
  for (UIControl* view in views) {
    const CGRect frame = [view.superview convertRect:view.frame toView:nil];
    if (!CGRectIntersectsRect(frame, CGRectInset(visible, -40, -40))) {
      continue;
    }
    const CGFloat target_alpha = view.alpha;
    const CGAffineTransform target = view.transform;
    view.alpha = 0;
    view.transform = CGAffineTransformConcat(
        target, CGAffineTransformConcat(CGAffineTransformMakeScale(0.86, 0.86),
                                        CGAffineTransformMakeTranslation(0, 22)));
    [UIView animateWithDuration:0.55
                          delay:0.12 + std::min<NSInteger>(order, 14) * 0.04
         usingSpringWithDamping:0.72
          initialSpringVelocity:0
                        options:UIViewAnimationOptionAllowUserInteraction
                     animations:^{
                       view.alpha = target_alpha;
                       view.transform = target;
                     }
                     completion:nil];
    ++order;
  }
}

- (void)pressFocusedGameWithCompletion:(void (^)(void))completion {
  void (^done)(void) = [[completion copy] autorelease];
  UIView* view = nil;
  if (focus_ >= 0 && focus_ < NSInteger(card_views_.count)) {
    view = card_views_[focus_];
  } else if (focus_ >= 0 && focus_ < NSInteger(grid_views_.count)) {
    view = grid_views_[focus_];
  }
  if (!view || pressing_) {
    if (done && !pressing_) {
      done();
    }
    return;
  }
  pressing_ = YES;
  const CGAffineTransform base = view.transform;
  [UIView animateWithDuration:0.09
      delay:0
      options:UIViewAnimationOptionCurveEaseIn
      animations:^{
        view.transform = CGAffineTransformConcat(base, CGAffineTransformMakeScale(0.93, 0.93));
      }
      completion:^(__unused BOOL finished) {
        [UIView animateWithDuration:0.16
            delay:0
            usingSpringWithDamping:0.6
            initialSpringVelocity:0
            options:0
            animations:^{
              view.transform = base;
            }
            completion:^(__unused BOOL finished_back) {
              pressing_ = NO;
              if (done) {
                done();
              }
            }];
      }];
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
  [self playEntrance];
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
  if (pressing_) {
    return;
  }
  const BOOL shelf = self.layout == XeniaConsoleLibraryLayoutShelf;
  if (actions.navigate_left) {
    [self setFocusIndex:focus_ - 1 animated:YES];
  } else if (actions.navigate_right) {
    [self setFocusIndex:focus_ + 1 animated:YES];
  } else if (shelf && actions.navigate_up) {
    [self setFocusIndex:focus_ - columns_ animated:YES];
  } else if (shelf && actions.navigate_down) {
    [self setFocusIndex:focus_ + columns_ animated:YES];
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

// ---------------------------------------------------------------------------
// The launch curtain.
// ---------------------------------------------------------------------------
@implementation XeniaGameLaunchCurtain {
  UIView* wash_;
  UIImageView* art_view_;
  CAGradientLayer* art_mask_;
  UIView* dim_view_;
  UIView* loading_;
  CGSize settled_size_;
  BOOL settled_;
}

+ (instancetype)curtainInView:(UIView*)host {
  XeniaGameLaunchCurtain* curtain =
      [[[XeniaGameLaunchCurtain alloc] initWithFrame:host.bounds] autorelease];
  curtain.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  curtain.backgroundColor = [UIColor clearColor];
  // Holds the touches while the game starts.
  curtain.userInteractionEnabled = YES;
  [host addSubview:curtain];
  return curtain;
}

- (void)dealloc {
  [wash_ release];
  [art_view_ release];
  [art_mask_ release];
  [dim_view_ release];
  [loading_ release];
  [super dealloc];
}

- (void)fadeToBlackOver:(NSTimeInterval)duration completion:(void (^)(void))completion {
  void (^done)(void) = [[completion copy] autorelease];
  self.backgroundColor = [UIColor blackColor];
  self.alpha = 0;
  [UIView animateWithDuration:duration
      delay:0.03
      options:UIViewAnimationOptionCurveEaseIn
      animations:^{
        self.alpha = 1;
      }
      completion:^(__unused BOOL finished) {
        if (done) {
          done();
        }
      }];
}

- (void)fadeToBlackWithCompletion:(void (^)(void))completion {
  // The dashboard's launch: everything dims to black over most of a second.
  [self fadeToBlackOver:0.75 completion:completion];
}

// Where the art rests: upright, the full width at its own shape in the
// middle, its top and bottom fading into the page; wide, the whole screen,
// dimmed.
- (CGRect)restingArtFrame {
  const CGSize size = self.bounds.size;
  const CGSize image = art_view_.image.size;
  if (size.height > size.width && image.width > 0 && image.height > 0) {
    const CGFloat h = std::min<CGFloat>(std::round(size.width * image.height / image.width),
                                        size.height);
    return CGRectMake(0, std::round((size.height - h) / 2), size.width, h);
  }
  return self.bounds;
}

- (BOOL)upright {
  return self.bounds.size.height > self.bounds.size.width;
}

- (void)layoutLoading {
  const CGSize size = self.bounds.size;
  loading_.frame = CGRectMake(24, std::round(size.height / 2 - 70), size.width - 48, 150);
}

// The art at rest for the screen's shape, drifting slowly larger while the
// game loads.
- (void)settleArt {
  settled_ = YES;
  settled_size_ = self.bounds.size;
  [art_view_.layer removeAllAnimations];
  art_view_.transform = CGAffineTransformIdentity;
  art_view_.frame = [self restingArtFrame];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  art_mask_.frame = art_view_.bounds;
  art_mask_.locations =
      [self upright] ? @[ @0, @0.16, @0.74, @1 ] : @[ @0, @0, @1, @1 ];
  [CATransaction commit];
  dim_view_.alpha = [self upright] ? 0.2 : 0.45;
  [self layoutLoading];
  [UIView animateWithDuration:8
                        delay:0
                      options:UIViewAnimationOptionCurveLinear
                   animations:^{
                     art_view_.transform = CGAffineTransformMakeScale(1.06, 1.06);
                   }
                   completion:nil];
}

- (void)layoutSubviews {
  [super layoutSubviews];
  // Turned (a game asks for landscape): the art takes the new shape.
  if (settled_ && !CGSizeEqualToSize(settled_size_, self.bounds.size)) {
    [self settleArt];
  }
}

- (void)revealArt:(UIImage*)art
            title:(NSString*)title
             from:(CGRect)start
          baseRGB:(uint32_t)base_rgb
       completion:(void (^)(void))completion {
  void (^done)(void) = [[completion copy] autorelease];
  self.alpha = 1;
  // The library fades away under a wash of its own colour...
  wash_ = [[UIView alloc] initWithFrame:self.bounds];
  wash_.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  wash_.backgroundColor = Color(base_rgb);
  wash_.alpha = 0;
  [self addSubview:wash_];

  // ...while the art grows out of where it was, and its top and bottom close
  // in, the bottom first.
  art_view_ = [[UIImageView alloc] initWithImage:art];
  art_view_.contentMode = UIViewContentModeScaleAspectFill;
  art_view_.clipsToBounds = YES;
  art_view_.frame = [self restingArtFrame];
  art_mask_ = [[CAGradientLayer alloc] init];
  art_mask_.frame = art_view_.bounds;
  art_mask_.colors = @[ (id)[UIColor clearColor].CGColor, (id)[UIColor blackColor].CGColor,
                        (id)[UIColor blackColor].CGColor, (id)[UIColor clearColor].CGColor ];
  art_mask_.locations = @[ @0, @0, @1, @1 ];
  art_view_.layer.mask = art_mask_;
  dim_view_ = [[UIView alloc] initWithFrame:art_view_.bounds];
  dim_view_.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  dim_view_.backgroundColor = [UIColor blackColor];
  dim_view_.alpha = 0;
  [art_view_ addSubview:dim_view_];
  [self addSubview:art_view_];
  if (!art) {
    art_view_.hidden = YES;
  }

  // The title, a spinner and "Loading…" in the middle.
  loading_ = [[UIView alloc] init];
  loading_.alpha = 0;
  [self layoutLoading];
  const CGFloat loading_width = loading_.bounds.size.width;
  const uint32_t text_rgb = art || base_rgb < 0x808080 ? 0xFFFFFF : 0x14181F;
  UILabel* name = MakeLabel(title, RoundedFont(24, UIFontWeightBold), text_rgb);
  name.textAlignment = NSTextAlignmentCenter;
  WrapByWord(name, 2);
  name.frame = CGRectMake(0, 0, loading_width, 60);
  name.autoresizingMask = UIViewAutoresizingFlexibleWidth;
  name.layer.shadowColor = [UIColor blackColor].CGColor;
  name.layer.shadowOpacity = art ? 0.6 : 0;
  name.layer.shadowRadius = 6;
  name.layer.shadowOffset = CGSizeZero;
  [loading_ addSubview:name];
  UIActivityIndicatorView* spinner = [[[UIActivityIndicatorView alloc]
      initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleLarge] autorelease];
  spinner.color = Color(text_rgb);
  spinner.frame = CGRectMake(0, 66, loading_width, 40);
  spinner.autoresizingMask = UIViewAutoresizingFlexibleWidth;
  [spinner startAnimating];
  [loading_ addSubview:spinner];
  UILabel* status = MakeLabel(@"Loading…", [UIFont systemFontOfSize:17], text_rgb);
  status.textAlignment = NSTextAlignmentCenter;
  status.frame = CGRectMake(0, 112, loading_width, 28);
  status.autoresizingMask = UIViewAutoresizingFlexibleWidth;
  [loading_ addSubview:status];
  [self addSubview:loading_];

  const CGRect rest = art_view_.frame;
  if (!CGRectIsEmpty(start) && rest.size.width > 0) {
    // From the art's place in the library, at the same width.
    const CGFloat scale = std::clamp<CGFloat>(start.size.width / rest.size.width, 0.3, 1.5);
    const CGPoint offset = CGPointMake(CGRectGetMidX(start) - CGRectGetMidX(rest),
                                       CGRectGetMidY(start) - CGRectGetMidY(rest));
    art_view_.transform = CGAffineTransformConcat(CGAffineTransformMakeScale(scale, scale),
                                                  CGAffineTransformMakeTranslation(offset.x, offset.y));
  } else {
    art_view_.alpha = 0;
    art_view_.transform = CGAffineTransformMakeScale(0.94, 0.94);
  }
  const BOOL upright = [self upright];
  [UIView animateWithDuration:0.5
                        delay:0
                      options:UIViewAnimationOptionCurveEaseInOut
                   animations:^{
                     wash_.alpha = 1;
                   }
                   completion:nil];
  [UIView animateWithDuration:0.65
      delay:0.05
      usingSpringWithDamping:0.92
      initialSpringVelocity:0
      options:0
      animations:^{
        art_view_.alpha = 1;
        art_view_.transform = CGAffineTransformIdentity;
        dim_view_.alpha = upright ? 0.2 : 0.45;
      }
      completion:^(__unused BOOL finished) {
        [self settleArt];
        [UIView animateWithDuration:0.3
                         animations:^{
                           loading_.alpha = 1;
                         }];
        if (done) {
          done();
        }
      }];
  // The fades at the top and bottom grow in, the bottom one from further.
  CABasicAnimation* close = [CABasicAnimation animationWithKeyPath:@"locations"];
  close.fromValue = @[ @0, @0, @1, @1 ];
  close.toValue = upright ? @[ @0, @0.16, @0.74, @1 ] : @[ @0, @0, @1, @1 ];
  close.duration = 0.7;
  close.beginTime = CACurrentMediaTime() + 0.1;
  close.fillMode = kCAFillModeBackwards;
  close.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
  art_mask_.locations = close.toValue;
  [art_mask_ addAnimation:close forKey:@"close"];
}

- (void)liftAfter:(NSTimeInterval)delay {
  [self.superview bringSubviewToFront:self];
  [UIView animateWithDuration:0.5
      delay:std::max<NSTimeInterval>(delay, 0)
      options:UIViewAnimationOptionCurveEaseInOut | UIViewAnimationOptionBeginFromCurrentState
      animations:^{
        self.alpha = 0;
      }
      completion:^(__unused BOOL finished) {
        [self removeFromSuperview];
      }];
}

@end
