/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_MEDIA_EDITOR_IOS_H_
#define XENIA_UI_MEDIA_EDITOR_IOS_H_

// Framing pictures before they're used: a game's Shelf art, a gamer picture, a
// library background. The editor shows the picture (a still, an animated GIF
// or a video's frame) under a frame of the shape it will be shown in; it is
// dragged and pinched into place, once per shape (an upright and a wide
// screen, say). Videos get a trimmer. Crops are kept as rectangles in 0..1 of
// the picture, so the original file is kept as it is.

#import <UIKit/UIKit.h>

// One shape to frame the picture for.
@interface XeniaCropTarget : NSObject
@property(nonatomic, copy) NSString* title;
// Width over height.
@property(nonatomic, assign) CGFloat aspect;
// In 0..1 of the picture; CGRectNull: the largest centred crop.
@property(nonatomic, assign) CGRect rect;
+ (instancetype)targetWithTitle:(NSString*)title aspect:(CGFloat)aspect rect:(CGRect)rect;
@end

@interface XeniaMediaEditorViewController : UIViewController
// |image| is the still (or an animated image, which plays while it's framed);
// |video_url| a video, whose frame at the trim's start is shown.
- (instancetype)initWithImage:(UIImage*)image
                     videoURL:(NSURL*)video_url
                      targets:(NSArray<XeniaCropTarget*>*)targets
                        title:(NSString*)title;
// Video only: the part kept, in seconds, at most maxDuration long.
@property(nonatomic, assign) double trimStart;
@property(nonatomic, assign) double trimEnd;
@property(nonatomic, assign) double maxDuration;
// Offers Whole Image: the picture is shown uncropped, scaled to fit.
@property(nonatomic, assign) BOOL offersFit;
// Under the title.
@property(nonatomic, copy) NSString* message;
// The targets carry their rects. Not called when cancelled.
@property(nonatomic, copy) void (^completion)
    (BOOL fit, NSArray<XeniaCropTarget*>* targets, double trim_start, double trim_end);
@end

#ifdef __cplusplus
extern "C" {
#endif

// The largest crop of |aspect| centred in a picture of |size|, in 0..1.
CGRect XeniaDefaultCrop(CGSize size, CGFloat aspect);
// The part of the picture in |rect| (0..1); an animated image's every frame.
// CGRectNull or an empty rect returns the image.
UIImage* XeniaCropImage(UIImage* image, CGRect rect);
// A GIF as an animated image (a single-frame one as a still); nil if it isn't
// an image.
UIImage* XeniaImageFromData(NSData* data);
// Whether the data is a GIF with more than one frame.
BOOL XeniaDataIsAnimatedGIF(NSData* data);
// A video's frame at |seconds|, upright.
UIImage* XeniaVideoFrame(NSURL* url, double seconds);
double XeniaVideoDuration(NSURL* url);
// An animated GIF of |size| pixels from an animated GIF's data or a video's
// part from |start| to |end| seconds, cropped to |rect|; at most |fps| frames
// a second and 15 seconds. Slow: call off the main thread. nil on failure.
NSData* XeniaMakeAnimatedGIF(NSData* gif, NSURL* video, CGRect rect, double start, double end,
                             CGSize size, double fps);
// "{{x, y}, {w, h}}" and back; CGRectNull for nil or junk.
NSString* XeniaStringFromCrop(CGRect rect);
CGRect XeniaCropFromString(NSString* string);

#ifdef __cplusplus
}
#endif

#endif  // XENIA_UI_MEDIA_EDITOR_IOS_H_
