/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_BOOT_VIDEO_IOS_H_
#define XENIA_UI_BOOT_VIDEO_IOS_H_

// The boot animation: a video filling the screen (cropped to its shape) over
// the app as it starts, coming up out of black and going back to black,
// skipped by a tap or a controller's A, B or Start.

#import <UIKit/UIKit.h>

#ifdef __cplusplus
extern "C" {
#endif

// Plays |url| over |host|, filling it, fading in from black; at its end or
// when skipped it fades to black, calls |done| (main queue, for what comes
// up next) and the black then fades away. |muted| silences it. Does nothing
// but call |done| when the video can't be read.
void XeniaPlayBootVideo(UIView* host, NSURL* url, BOOL muted, void (^done)(void));

// The bundled boot video for a theme (ui_boot/boot_<light|dark>.*), else the
// other theme's; nil if none.
NSURL* XeniaBundledBootVideo(BOOL light);

#ifdef __cplusplus
}
#endif

#endif  // XENIA_UI_BOOT_VIDEO_IOS_H_
