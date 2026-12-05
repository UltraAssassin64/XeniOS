/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#import "xenia/ui/media_editor_ios.h"

#import <AVFoundation/AVFoundation.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>

#include <algorithm>
#include <cmath>
#include <cstring>

// AVAssetImageGenerator's synchronous calls and AVAsset's duration are
// deprecated on newer systems but are what iOS 16 has; the editor calls them
// off the main thread or on short clips.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

// ---------------------------------------------------------------------------
// Picture helpers.
// ---------------------------------------------------------------------------

CGRect XeniaDefaultCrop(CGSize size, CGFloat aspect) {
  if (size.width <= 0 || size.height <= 0 || aspect <= 0) {
    return CGRectMake(0, 0, 1, 1);
  }
  const CGFloat image_aspect = size.width / size.height;
  if (image_aspect > aspect) {
    const CGFloat w = aspect / image_aspect;
    return CGRectMake((1 - w) * 0.5, 0, w, 1);
  }
  const CGFloat h = image_aspect / aspect;
  return CGRectMake(0, (1 - h) * 0.5, 1, h);
}

NSString* XeniaStringFromCrop(CGRect rect) {
  return CGRectIsNull(rect) ? nil : NSStringFromCGRect(rect);
}

CGRect XeniaCropFromString(NSString* string) {
  if (![string isKindOfClass:[NSString class]] || !string.length) {
    return CGRectNull;
  }
  const CGRect rect = CGRectFromString(string);
  if (rect.size.width <= 0 || rect.size.height <= 0 || rect.size.width > 1.001 ||
      rect.size.height > 1.001) {
    return CGRectNull;
  }
  return rect;
}

// The image drawn upright (its pixels in display order).
static UIImage* XeniaUprightImage(UIImage* image) {
  if (!image || (image.imageOrientation == UIImageOrientationUp && image.CGImage)) {
    return image;
  }
  UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat preferredFormat];
  format.scale = image.scale;
  UIGraphicsImageRenderer* renderer =
      [[[UIGraphicsImageRenderer alloc] initWithSize:image.size format:format] autorelease];
  return [renderer imageWithActions:^(__unused UIGraphicsImageRendererContext* context) {
    [image drawInRect:CGRectMake(0, 0, image.size.width, image.size.height)];
  }];
}

UIImage* XeniaCropImage(UIImage* image, CGRect rect) {
  if (!image || CGRectIsNull(rect) || rect.size.width <= 0 || rect.size.height <= 0) {
    return image;
  }
  if (image.images.count > 1) {
    NSMutableArray<UIImage*>* frames = [NSMutableArray arrayWithCapacity:image.images.count];
    for (UIImage* frame in image.images) {
      @autoreleasepool {
        UIImage* cropped = XeniaCropImage(frame, rect);
        if (cropped) {
          [frames addObject:cropped];
        }
      }
    }
    return [UIImage animatedImageWithImages:frames duration:image.duration];
  }
  UIImage* upright = XeniaUprightImage(image);
  CGImageRef cg = upright.CGImage;
  if (!cg) {
    return image;
  }
  const CGFloat width = CGImageGetWidth(cg);
  const CGFloat height = CGImageGetHeight(cg);
  CGRect pixels = CGRectIntegral(CGRectMake(rect.origin.x * width, rect.origin.y * height,
                                            rect.size.width * width, rect.size.height * height));
  pixels = CGRectIntersection(pixels, CGRectMake(0, 0, width, height));
  if (CGRectIsEmpty(pixels)) {
    return image;
  }
  CGImageRef cropped = CGImageCreateWithImageInRect(cg, pixels);
  if (!cropped) {
    return image;
  }
  UIImage* result = [UIImage imageWithCGImage:cropped
                                        scale:upright.scale
                                  orientation:UIImageOrientationUp];
  CGImageRelease(cropped);
  return result;
}

static double XeniaGIFFrameDelay(CGImageSourceRef source, size_t index) {
  double delay = 0.1;
  NSDictionary* properties = (NSDictionary*)CGImageSourceCopyPropertiesAtIndex(source, index, NULL);
  NSDictionary* gif = properties[(NSString*)kCGImagePropertyGIFDictionary];
  NSNumber* value = gif[(NSString*)kCGImagePropertyGIFUnclampedDelayTime];
  if (![value isKindOfClass:[NSNumber class]] || value.doubleValue <= 0) {
    value = gif[(NSString*)kCGImagePropertyGIFDelayTime];
  }
  if ([value isKindOfClass:[NSNumber class]] && value.doubleValue >= 0.02) {
    delay = value.doubleValue;
  }
  [properties release];
  return delay;
}

BOOL XeniaDataIsAnimatedGIF(NSData* data) {
  if (data.length < 6 || memcmp(data.bytes, "GIF8", 4) != 0) {
    return NO;
  }
  CGImageSourceRef source = CGImageSourceCreateWithData((CFDataRef)data, NULL);
  if (!source) {
    return NO;
  }
  const BOOL animated = CGImageSourceGetCount(source) > 1;
  CFRelease(source);
  return animated;
}

UIImage* XeniaImageFromData(NSData* data) {
  if (!data.length) {
    return nil;
  }
  if (!XeniaDataIsAnimatedGIF(data)) {
    return [UIImage imageWithData:data];
  }
  CGImageSourceRef source = CGImageSourceCreateWithData((CFDataRef)data, NULL);
  if (!source) {
    return nil;
  }
  const size_t count = CGImageSourceGetCount(source);
  // At most 300 frames are kept; longer GIFs skip frames evenly.
  const size_t step = count > 300 ? (count + 299) / 300 : 1;
  NSMutableArray<UIImage*>* frames = [NSMutableArray array];
  double total = 0;
  for (size_t i = 0; i < count; i += step) {
    @autoreleasepool {
      CGImageRef cg = CGImageSourceCreateImageAtIndex(source, i, NULL);
      if (!cg) {
        continue;
      }
      double delay = 0;
      for (size_t j = i; j < std::min(count, i + step); ++j) {
        delay += XeniaGIFFrameDelay(source, j);
      }
      total += delay;
      [frames addObject:[UIImage imageWithCGImage:cg]];
      CGImageRelease(cg);
    }
  }
  CFRelease(source);
  if (!frames.count) {
    return nil;
  }
  if (frames.count == 1) {
    return frames[0];
  }
  return [UIImage animatedImageWithImages:frames duration:total > 0 ? total : frames.count * 0.1];
}

static AVAssetImageGenerator* XeniaFrameGenerator(NSURL* url, double tolerance,
                                                  CGSize maximum_size) {
  AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
  AVAssetImageGenerator* generator = [AVAssetImageGenerator assetImageGeneratorWithAsset:asset];
  generator.appliesPreferredTrackTransform = YES;
  generator.requestedTimeToleranceBefore = CMTimeMakeWithSeconds(tolerance, 600);
  generator.requestedTimeToleranceAfter = CMTimeMakeWithSeconds(tolerance, 600);
  generator.maximumSize = maximum_size;
  return generator;
}

UIImage* XeniaVideoFrame(NSURL* url, double seconds) {
  if (!url) {
    return nil;
  }
  AVAssetImageGenerator* generator = XeniaFrameGenerator(url, 0.05, CGSizeMake(1600, 1600));
  CGImageRef cg = [generator copyCGImageAtTime:CMTimeMakeWithSeconds(std::max(seconds, 0.0), 600)
                                    actualTime:NULL
                                         error:NULL];
  if (!cg) {
    return nil;
  }
  UIImage* image = [UIImage imageWithCGImage:cg];
  CGImageRelease(cg);
  return image;
}

double XeniaVideoDuration(NSURL* url) {
  if (!url) {
    return 0;
  }
  const double seconds = CMTimeGetSeconds([AVURLAsset URLAssetWithURL:url options:nil].duration);
  return std::isfinite(seconds) && seconds > 0 ? seconds : 0;
}

// The frame cropped and scaled to fill |size| pixels.
static CGImageRef XeniaGIFFrame(UIImage* frame, CGRect rect, CGSize size) {
  UIImage* cropped = XeniaCropImage(frame, rect);
  UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat preferredFormat];
  format.scale = 1;
  format.opaque = NO;
  UIGraphicsImageRenderer* renderer =
      [[[UIGraphicsImageRenderer alloc] initWithSize:size format:format] autorelease];
  UIImage* scaled = [renderer imageWithActions:^(__unused UIGraphicsImageRendererContext* c) {
    const CGSize source = cropped.size;
    const CGFloat scale = std::max(size.width / std::max<CGFloat>(source.width, 1),
                                   size.height / std::max<CGFloat>(source.height, 1));
    const CGSize drawn = CGSizeMake(source.width * scale, source.height * scale);
    [cropped drawInRect:CGRectMake((size.width - drawn.width) * 0.5,
                                   (size.height - drawn.height) * 0.5, drawn.width,
                                   drawn.height)];
  }];
  return CGImageRetain(scaled.CGImage);
}

NSData* XeniaMakeAnimatedGIF(NSData* gif, NSURL* video, CGRect rect, double start, double end,
                             CGSize size, double fps) {
  if (size.width < 1 || size.height < 1) {
    return nil;
  }
  fps = std::clamp(fps, 1.0, 30.0);
  const double kMaxSeconds = 15;
  NSMutableArray<UIImage*>* frames = [NSMutableArray array];
  NSMutableArray<NSNumber*>* delays = [NSMutableArray array];
  if (gif) {
    UIImage* animated = XeniaImageFromData(gif);
    NSArray<UIImage*>* images = animated.images.count ? animated.images
                                                      : (animated ? @[ animated ] : @[]);
    const double delay = animated.images.count ? animated.duration / animated.images.count : 1;
    // Frames faster than |fps| are thinned out.
    const size_t step = std::max<size_t>(1, size_t(std::ceil(1.0 / (fps * std::max(delay, 0.01)))));
    double total = 0;
    for (size_t i = 0; i < images.count && total < kMaxSeconds; i += step) {
      [frames addObject:images[i]];
      [delays addObject:@(delay * step)];
      total += delay * step;
    }
  } else if (video) {
    const double duration = XeniaVideoDuration(video);
    start = std::clamp(start, 0.0, std::max(duration - 0.1, 0.0));
    end = end > start ? std::min(end, duration) : duration;
    end = std::min(end, start + kMaxSeconds);
    AVAssetImageGenerator* generator =
        XeniaFrameGenerator(video, 0.5 / fps,
                            CGSizeMake(std::max<CGFloat>(size.width * 3, 480),
                                       std::max<CGFloat>(size.height * 3, 480)));
    for (double t = start; t < end; t += 1.0 / fps) {
      @autoreleasepool {
        CGImageRef cg = [generator copyCGImageAtTime:CMTimeMakeWithSeconds(t, 600)
                                          actualTime:NULL
                                               error:NULL];
        if (!cg) {
          continue;
        }
        [frames addObject:[UIImage imageWithCGImage:cg]];
        [delays addObject:@(1.0 / fps)];
        CGImageRelease(cg);
      }
    }
  }
  if (!frames.count) {
    return nil;
  }
  NSMutableData* data = [NSMutableData data];
  CGImageDestinationRef destination = CGImageDestinationCreateWithData(
      (CFMutableDataRef)data, CFSTR("com.compuserve.gif"), frames.count, NULL);
  if (!destination) {
    return nil;
  }
  CGImageDestinationSetProperties(
      destination,
      (CFDictionaryRef) @{
        (NSString*)kCGImagePropertyGIFDictionary : @{(NSString*)kCGImagePropertyGIFLoopCount : @0}
      });
  for (NSUInteger i = 0; i < frames.count; ++i) {
    @autoreleasepool {
      CGImageRef frame = XeniaGIFFrame(frames[i], rect, size);
      if (!frame) {
        continue;
      }
      NSDictionary* properties = @{
        (NSString*)kCGImagePropertyGIFDictionary : @{
          (NSString*)kCGImagePropertyGIFDelayTime : delays[i],
          (NSString*)kCGImagePropertyGIFUnclampedDelayTime : delays[i],
        }
      };
      CGImageDestinationAddImage(destination, frame, (CFDictionaryRef)properties);
      CGImageRelease(frame);
    }
  }
  const bool ok = CGImageDestinationFinalize(destination);
  CFRelease(destination);
  return ok ? data : nil;
}

// ---------------------------------------------------------------------------
// XeniaCropTarget
// ---------------------------------------------------------------------------

@implementation XeniaCropTarget

+ (instancetype)targetWithTitle:(NSString*)title aspect:(CGFloat)aspect rect:(CGRect)rect {
  XeniaCropTarget* target = [[[self alloc] init] autorelease];
  target.title = title;
  target.aspect = std::max<CGFloat>(aspect, 0.05);
  target.rect = rect;
  return target;
}

- (void)dealloc {
  [_title release];
  [super dealloc];
}

@end

// ---------------------------------------------------------------------------
// XeniaMediaEditorViewController
// ---------------------------------------------------------------------------

@interface XeniaMediaEditorViewController () <UIScrollViewDelegate>
@end

@implementation XeniaMediaEditorViewController {
  UIImage* image_;
  NSURL* video_url_;
  NSString* title_;
  NSMutableArray<XeniaCropTarget*>* targets_;
  NSInteger current_;
  BOOL applied_;
  double duration_;
  NSUInteger frame_generation_;

  UIScrollView* scroll_;
  UIImageView* image_view_;
  UIView* overlay_;
  CAShapeLayer* shade_;
  CAShapeLayer* border_;
  UIButton* cancel_button_;
  UIButton* done_button_;
  UILabel* title_label_;
  UILabel* message_label_;
  UISegmentedControl* segments_;
  UIButton* reset_button_;
  UIButton* fit_button_;
  UILabel* trim_label_;
  UISlider* start_slider_;
  UISlider* length_slider_;
  UILabel* start_caption_;
  UILabel* length_caption_;
}

- (instancetype)initWithImage:(UIImage*)image
                     videoURL:(NSURL*)video_url
                      targets:(NSArray<XeniaCropTarget*>*)targets
                        title:(NSString*)title {
  self = [super initWithNibName:nil bundle:nil];
  if (self) {
    image_ = [image retain];
    video_url_ = [video_url retain];
    title_ = [title copy];
    targets_ = [[NSMutableArray alloc] init];
    for (XeniaCropTarget* target in targets) {
      [targets_ addObject:[XeniaCropTarget targetWithTitle:target.title
                                                    aspect:target.aspect
                                                      rect:target.rect]];
    }
    if (!targets_.count) {
      [targets_ addObject:[XeniaCropTarget targetWithTitle:@"" aspect:1 rect:CGRectNull]];
    }
    _maxDuration = 15;
    self.modalPresentationStyle = UIModalPresentationFullScreen;
  }
  return self;
}

- (void)dealloc {
  [image_ release];
  [video_url_ release];
  [title_ release];
  [targets_ release];
  [_message release];
  [_completion release];
  [scroll_ release];
  [image_view_ release];
  [overlay_ release];
  [cancel_button_ release];
  [done_button_ release];
  [title_label_ release];
  [message_label_ release];
  [segments_ release];
  [reset_button_ release];
  [fit_button_ release];
  [trim_label_ release];
  [start_slider_ release];
  [length_slider_ release];
  [start_caption_ release];
  [length_caption_ release];
  [super dealloc];
}

- (BOOL)prefersStatusBarHidden {
  return YES;
}

static UIButton* XeniaEditorButton(NSString* title, BOOL bold, id target, SEL action) {
  UIButton* button = [[UIButton buttonWithType:UIButtonTypeSystem] retain];
  [button setTitle:title forState:UIControlStateNormal];
  button.titleLabel.font = bold ? [UIFont boldSystemFontOfSize:17] : [UIFont systemFontOfSize:17];
  [button setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
  [button addTarget:target action:action forControlEvents:UIControlEventTouchUpInside];
  return button;
}

static UILabel* XeniaEditorLabel(CGFloat size, BOOL bold) {
  UILabel* label = [[UILabel alloc] init];
  label.textColor = [UIColor whiteColor];
  label.font = bold ? [UIFont boldSystemFontOfSize:size] : [UIFont systemFontOfSize:size];
  label.textAlignment = NSTextAlignmentCenter;
  label.numberOfLines = 2;
  label.adjustsFontSizeToFitWidth = YES;
  label.minimumScaleFactor = 0.7;
  return label;
}

- (void)viewDidLoad {
  [super viewDidLoad];
  self.view.backgroundColor = [UIColor blackColor];
  if (video_url_) {
    duration_ = XeniaVideoDuration(video_url_);
    if (self.trimEnd <= self.trimStart) {
      self.trimEnd = std::min(duration_, self.trimStart + std::max(self.maxDuration, 0.5));
    }
    if (!image_) {
      image_ = [XeniaVideoFrame(video_url_, self.trimStart) retain];
    }
  }

  scroll_ = [[UIScrollView alloc] init];
  scroll_.delegate = self;
  scroll_.clipsToBounds = NO;
  scroll_.showsVerticalScrollIndicator = NO;
  scroll_.showsHorizontalScrollIndicator = NO;
  scroll_.decelerationRate = UIScrollViewDecelerationRateFast;
  scroll_.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
  image_view_ = [[UIImageView alloc] initWithImage:image_];
  [scroll_ addSubview:image_view_];
  [self.view addSubview:scroll_];

  // Dims all but the frame; touches pass through to the scroll view.
  overlay_ = [[UIView alloc] init];
  overlay_.userInteractionEnabled = NO;
  shade_ = [CAShapeLayer layer];
  shade_.fillRule = kCAFillRuleEvenOdd;
  shade_.fillColor = [UIColor colorWithWhite:0 alpha:0.62].CGColor;
  [overlay_.layer addSublayer:shade_];
  border_ = [CAShapeLayer layer];
  border_.fillColor = [UIColor clearColor].CGColor;
  border_.strokeColor = [UIColor colorWithWhite:1 alpha:0.9].CGColor;
  border_.lineWidth = 1.5;
  [overlay_.layer addSublayer:border_];
  [self.view addSubview:overlay_];

  cancel_button_ = XeniaEditorButton(@"Cancel", NO, self, @selector(cancelTapped:));
  done_button_ = XeniaEditorButton(@"Done", YES, self, @selector(doneTapped:));
  title_label_ = XeniaEditorLabel(17, YES);
  title_label_.text = title_;
  message_label_ = XeniaEditorLabel(13, NO);
  message_label_.textColor = [UIColor colorWithWhite:1 alpha:0.7];
  message_label_.text =
      self.message ?: @"Drag and pinch the picture to frame it.";
  for (UIView* view in @[ cancel_button_, done_button_, title_label_, message_label_ ]) {
    [self.view addSubview:view];
  }
  if (targets_.count > 1) {
    NSMutableArray<NSString*>* titles = [NSMutableArray array];
    for (XeniaCropTarget* target in targets_) {
      [titles addObject:target.title ?: @""];
    }
    segments_ = [[UISegmentedControl alloc] initWithItems:titles];
    segments_.selectedSegmentIndex = 0;
    [segments_ addTarget:self
                  action:@selector(segmentChanged:)
        forControlEvents:UIControlEventValueChanged];
    [self.view addSubview:segments_];
  }
  reset_button_ = XeniaEditorButton(@"Reset", NO, self, @selector(resetTapped:));
  [self.view addSubview:reset_button_];
  if (self.offersFit) {
    fit_button_ = XeniaEditorButton(@"Whole Image", NO, self, @selector(fitTapped:));
    [self.view addSubview:fit_button_];
  }
  if (video_url_ && duration_ > 0) {
    trim_label_ = XeniaEditorLabel(13, NO);
    start_slider_ = [[UISlider alloc] init];
    start_slider_.minimumValue = 0;
    start_slider_.maximumValue = float(std::max(duration_ - 0.5, 0.0));
    start_slider_.value = float(self.trimStart);
    length_slider_ = [[UISlider alloc] init];
    length_slider_.minimumValue = float(std::min(0.5, duration_));
    length_slider_.maximumValue = float(std::min(self.maxDuration, duration_));
    length_slider_.value = float(self.trimEnd - self.trimStart);
    for (UISlider* slider in @[ start_slider_, length_slider_ ]) {
      slider.minimumTrackTintColor = [UIColor systemGreenColor];
      [slider addTarget:self
                    action:@selector(trimChanged:)
          forControlEvents:UIControlEventValueChanged];
      [self.view addSubview:slider];
    }
    start_caption_ = XeniaEditorLabel(13, NO);
    start_caption_.text = @"Start";
    start_caption_.textAlignment = NSTextAlignmentLeft;
    length_caption_ = XeniaEditorLabel(13, NO);
    length_caption_.text = @"Length";
    length_caption_.textAlignment = NSTextAlignmentLeft;
    [self.view addSubview:start_caption_];
    [self.view addSubview:length_caption_];
    [self.view addSubview:trim_label_];
    [self updateTrimLabel];
  }
}

- (CGSize)imageSize {
  const CGSize size = image_.size;
  return CGSizeMake(std::max<CGFloat>(size.width, 1), std::max<CGFloat>(size.height, 1));
}

- (void)viewDidLayoutSubviews {
  [super viewDidLayoutSubviews];
  const CGRect bounds = self.view.bounds;
  const UIEdgeInsets safe = self.view.safeAreaInsets;
  const CGFloat left = safe.left + 12;
  const CGFloat right = bounds.size.width - safe.right - 12;
  CGFloat y = safe.top + 6;
  cancel_button_.frame = CGRectMake(left, y, 84, 40);
  done_button_.frame = CGRectMake(right - 84, y, 84, 40);
  title_label_.frame = CGRectMake(left + 90, y, right - left - 180, 40);
  y += 40;
  message_label_.frame = CGRectMake(left, y, right - left, 34);
  y += 36;
  if (segments_) {
    segments_.frame = CGRectMake(left + 20, y, right - left - 40, 32);
    y += 40;
  }
  CGFloat bottom = bounds.size.height - safe.bottom - 8;
  reset_button_.frame = CGRectMake(left, bottom - 40, 100, 40);
  fit_button_.frame = CGRectMake(right - 140, bottom - 40, 140, 40);
  bottom -= 44;
  if (start_slider_) {
    length_slider_.frame = CGRectMake(left + 64, bottom - 34, right - left - 64, 34);
    length_caption_.frame = CGRectMake(left, bottom - 34, 60, 34);
    bottom -= 36;
    start_slider_.frame = CGRectMake(left + 64, bottom - 34, right - left - 64, 34);
    start_caption_.frame = CGRectMake(left, bottom - 34, 60, 34);
    bottom -= 36;
    trim_label_.frame = CGRectMake(left, bottom - 22, right - left, 22);
    bottom -= 26;
  }
  overlay_.frame = bounds;
  // The frame: the target's shape, as large as fits between the bars.
  const CGRect area = CGRectMake(left + 8, y + 8, right - left - 16, bottom - y - 16);
  const CGFloat aspect = targets_[current_].aspect;
  CGSize frame_size = CGSizeMake(area.size.width, area.size.width / aspect);
  if (frame_size.height > area.size.height) {
    frame_size = CGSizeMake(area.size.height * aspect, area.size.height);
  }
  frame_size.width = std::max<CGFloat>(frame_size.width, 1);
  frame_size.height = std::max<CGFloat>(frame_size.height, 1);
  const CGRect frame = CGRectMake(CGRectGetMidX(area) - frame_size.width * 0.5,
                                  CGRectGetMidY(area) - frame_size.height * 0.5,
                                  frame_size.width, frame_size.height);
  const BOOL frame_changed = !CGRectEqualToRect(frame, scroll_.frame);
  if (frame_changed && applied_) {
    [self saveTarget];
  }
  if (frame_changed || !applied_) {
    scroll_.frame = frame;
    [self applyTarget];
  }
  UIBezierPath* shade = [UIBezierPath bezierPathWithRect:bounds];
  [shade appendPath:[UIBezierPath bezierPathWithRect:frame]];
  shade_.path = shade.CGPath;
  border_.path = [UIBezierPath bezierPathWithRect:CGRectInset(frame, -0.75, -0.75)].CGPath;
}

// Shows the current target's crop.
- (void)applyTarget {
  applied_ = YES;
  XeniaCropTarget* target = targets_[current_];
  const CGSize image_size = [self imageSize];
  const CGSize frame = scroll_.bounds.size;
  scroll_.minimumZoomScale = 0.0001;
  scroll_.maximumZoomScale = 1000;
  scroll_.zoomScale = 1;
  image_view_.frame = CGRectMake(0, 0, image_size.width, image_size.height);
  scroll_.contentSize = image_size;
  const CGFloat min_zoom =
      std::max(frame.width / image_size.width, frame.height / image_size.height);
  scroll_.minimumZoomScale = min_zoom;
  scroll_.maximumZoomScale = min_zoom * 8;
  CGRect rect = target.rect;
  if (CGRectIsNull(rect) || rect.size.width <= 0) {
    rect = XeniaDefaultCrop(image_size, target.aspect);
  }
  const CGFloat zoom = std::clamp<CGFloat>(frame.width / (rect.size.width * image_size.width),
                                           min_zoom, min_zoom * 8);
  scroll_.zoomScale = zoom;
  const CGSize content = scroll_.contentSize;
  scroll_.contentOffset = CGPointMake(
      std::clamp<CGFloat>(rect.origin.x * image_size.width * zoom, 0,
                          std::max<CGFloat>(content.width - frame.width, 0)),
      std::clamp<CGFloat>(rect.origin.y * image_size.height * zoom, 0,
                          std::max<CGFloat>(content.height - frame.height, 0)));
}

// Keeps what the frame shows as the current target's crop.
- (void)saveTarget {
  const CGSize image_size = [self imageSize];
  const CGFloat zoom = std::max<CGFloat>(scroll_.zoomScale, 0.0001);
  const CGSize frame = scroll_.bounds.size;
  const CGPoint offset = scroll_.contentOffset;
  CGRect rect = CGRectMake(offset.x / (image_size.width * zoom),
                           offset.y / (image_size.height * zoom),
                           frame.width / (image_size.width * zoom),
                           frame.height / (image_size.height * zoom));
  rect.size.width = std::min<CGFloat>(rect.size.width, 1);
  rect.size.height = std::min<CGFloat>(rect.size.height, 1);
  rect.origin.x = std::clamp<CGFloat>(rect.origin.x, 0, 1 - rect.size.width);
  rect.origin.y = std::clamp<CGFloat>(rect.origin.y, 0, 1 - rect.size.height);
  targets_[current_].rect = rect;
}

- (UIView*)viewForZoomingInScrollView:(UIScrollView*)scrollView {
  return image_view_;
}

- (void)segmentChanged:(UISegmentedControl*)sender {
  [self saveTarget];
  current_ = std::clamp<NSInteger>(sender.selectedSegmentIndex, 0, targets_.count - 1);
  applied_ = NO;
  [self.view setNeedsLayout];
  [self.view layoutIfNeeded];
}

- (void)resetTapped:(UIButton*)sender {
  targets_[current_].rect = CGRectNull;
  [self applyTarget];
}

- (void)updateTrimLabel {
  trim_label_.text = [NSString stringWithFormat:@"From %.1f s to %.1f s (%.1f s of %.1f s)",
                                                self.trimStart, self.trimEnd,
                                                self.trimEnd - self.trimStart, duration_];
}

- (void)trimChanged:(UISlider*)sender {
  self.trimStart = std::clamp<double>(start_slider_.value, 0, std::max(duration_ - 0.5, 0.0));
  self.trimEnd = std::min<double>(self.trimStart + length_slider_.value, duration_);
  [self updateTrimLabel];
  if (sender != start_slider_) {
    return;
  }
  // The frame at the new start, the latest asked for winning.
  const NSUInteger generation = ++frame_generation_;
  NSURL* url = [[video_url_ retain] autorelease];
  const double seconds = self.trimStart;
  __block XeniaMediaEditorViewController* weak_self = self;
  [self retain];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    UIImage* frame = [XeniaVideoFrame(url, seconds) retain];
    dispatch_async(dispatch_get_main_queue(), ^{
      if (frame && generation == weak_self->frame_generation_) {
        image_view_.image = frame;
      }
      [frame release];
      [weak_self release];
    });
  });
}

- (void)fitTapped:(UIButton*)sender {
  [self finishWithFit:YES];
}

- (void)doneTapped:(UIButton*)sender {
  [self saveTarget];
  [self finishWithFit:NO];
}

- (void)finishWithFit:(BOOL)fit {
  void (^completion)(BOOL, NSArray<XeniaCropTarget*>*, double, double) =
      [[self.completion retain] autorelease];
  NSArray<XeniaCropTarget*>* targets = [[targets_ copy] autorelease];
  const double start = self.trimStart;
  const double end = self.trimEnd;
  [self.presentingViewController dismissViewControllerAnimated:YES
                                                    completion:^{
                                                      if (completion) {
                                                        completion(fit, targets, start, end);
                                                      }
                                                    }];
}

- (void)cancelTapped:(UIButton*)sender {
  [self.presentingViewController dismissViewControllerAnimated:YES completion:nil];
}

@end

#pragma clang diagnostic pop
