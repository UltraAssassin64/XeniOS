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

#import "xenia/ui/boot_video_ios.h"

#import <AVFoundation/AVFoundation.h>
#import <GameController/GameController.h>
#import <QuartzCore/QuartzCore.h>

@interface XeniaBootVideoView : UIView
- (instancetype)initWithFrame:(CGRect)frame url:(NSURL*)url muted:(BOOL)muted;
@property(nonatomic, copy) void (^done)(void);
- (void)start;
@end

@implementation XeniaBootVideoView {
  AVPlayer* player_;
  AVPlayerLayer* layer_;
  CADisplayLink* link_;
  BOOL finishing_;
  // Buttons held when it started don't skip it until let go.
  BOOL armed_;
}

- (instancetype)initWithFrame:(CGRect)frame url:(NSURL*)url muted:(BOOL)muted {
  if ((self = [super initWithFrame:frame])) {
    self.backgroundColor = [UIColor blackColor];
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    player_ = [[AVPlayer alloc] initWithURL:url];
    player_.muted = muted;
    player_.actionAtItemEnd = AVPlayerActionAtItemEndPause;
    layer_ = [[AVPlayerLayer playerLayerWithPlayer:player_] retain];
    // The whole screen, whatever its shape: the video's edges are cropped.
    layer_.videoGravity = AVLayerVideoGravityResizeAspectFill;
    layer_.frame = self.bounds;
    layer_.opacity = 0;
    [self.layer addSublayer:layer_];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(reachedEnd:)
                                                 name:AVPlayerItemDidPlayToEndTimeNotification
                                               object:player_.currentItem];
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(reachedEnd:)
                                                 name:AVPlayerItemFailedToPlayToEndTimeNotification
                                               object:player_.currentItem];
    UITapGestureRecognizer* tap =
        [[[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(skip)] autorelease];
    [self addGestureRecognizer:tap];
  }
  return self;
}

- (void)dealloc {
  [[NSNotificationCenter defaultCenter] removeObserver:self];
  [link_ invalidate];
  [player_ pause];
  [layer_ release];
  [player_ release];
  [_done release];
  [super dealloc];
}

- (void)layoutSubviews {
  [super layoutSubviews];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  layer_.frame = self.bounds;
  [CATransaction commit];
}

- (void)start {
  [player_ play];
  // Up out of black.
  CABasicAnimation* fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
  fade.fromValue = @0;
  fade.toValue = @1;
  fade.duration = 0.6;
  layer_.opacity = 1;
  [layer_ addAnimation:fade forKey:@"fade"];
  // A controller's A, B or Start skips it; the link holds a reference to
  // the view, dropped in finish.
  link_ = [CADisplayLink displayLinkWithTarget:self selector:@selector(pollControllers:)];
  [link_ addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
  // If the item never starts (an unreadable file), don't hold the app.
  [self performSelector:@selector(checkStarted) withObject:nil afterDelay:3.0];
}

- (void)checkStarted {
  if (player_.currentItem.status == AVPlayerItemStatusFailed ||
      (player_.currentItem.status != AVPlayerItemStatusReadyToPlay &&
       CMTimeGetSeconds(player_.currentTime) <= 0)) {
    [self finish];
  }
}

- (void)pollControllers:(CADisplayLink* __unused)link {
  BOOL pressed = NO;
  for (GCController* controller in [GCController controllers]) {
    GCExtendedGamepad* pad = controller.extendedGamepad;
    if (pad && (pad.buttonA.pressed || pad.buttonB.pressed || pad.buttonMenu.pressed)) {
      pressed = YES;
    }
  }
  if (!pressed) {
    armed_ = YES;
  } else if (armed_) {
    [self skip];
  }
}

- (void)reachedEnd:(NSNotification* __unused)notification {
  [self finish];
}

- (void)skip {
  [self finish];
}

- (void)finish {
  if (finishing_) {
    return;
  }
  finishing_ = YES;
  [NSObject cancelPreviousPerformRequestsWithTarget:self];
  [link_ invalidate];
  link_ = nil;
  // Down to black; what's next starts under the black, which then fades.
  [CATransaction begin];
  [CATransaction setCompletionBlock:^{
    [player_ pause];
    void (^done)(void) = [[_done retain] autorelease];
    if (done) {
      done();
    }
    [UIView animateWithDuration:0.6
        delay:0.05
        options:UIViewAnimationOptionCurveEaseOut
        animations:^{
          self.alpha = 0;
        }
        completion:^(__unused BOOL finished) {
          [self removeFromSuperview];
        }];
  }];
  CABasicAnimation* fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
  fade.fromValue = @([layer_.presentationLayer opacity]);
  fade.toValue = @0;
  fade.duration = 0.45;
  layer_.opacity = 0;
  [layer_ addAnimation:fade forKey:@"fade"];
  [CATransaction commit];
}

@end

void XeniaPlayBootVideo(UIView* host, NSURL* url, BOOL muted, void (^done)(void)) {
  if (!host || !url || ![[NSFileManager defaultManager] fileExistsAtPath:url.path]) {
    if (done) {
      done();
    }
    return;
  }
  XeniaBootVideoView* view = [[[XeniaBootVideoView alloc] initWithFrame:host.bounds
                                                                    url:url
                                                                  muted:muted] autorelease];
  view.done = done;
  [host addSubview:view];
  [view start];
}

NSURL* XeniaBundledBootVideo(BOOL light) {
  NSArray<NSString*>* names = light ? @[ @"boot_light", @"boot_dark" ]
                                    : @[ @"boot_dark", @"boot_light" ];
  for (NSString* name in names) {
    for (NSString* extension in @[ @"mp4", @"mov", @"m4v" ]) {
      NSString* path = [[NSBundle mainBundle] pathForResource:name
                                                       ofType:extension
                                                  inDirectory:@"ui_boot"];
      if (path) {
        return [NSURL fileURLWithPath:path];
      }
    }
  }
  return nil;
}
