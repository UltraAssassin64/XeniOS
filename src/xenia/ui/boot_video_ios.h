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

// The boot animation: a video played full screen over the app as it starts,
// skipped by a tap or a controller's A, B or Start.

#import <UIKit/UIKit.h>

#ifdef __cplusplus
extern "C" {
#endif

// Plays |url| over |host| (filling it, on black) and fades out at its end or
// when skipped, then calls |done| (main queue). |muted| silences it. Does
// nothing but call |done| when the video can't be read.
void XeniaPlayBootVideo(UIView* host, NSURL* url, BOOL muted, void (^done)(void));

// The bundled boot video for a theme (ui_boot/boot_<light|dark>.*), else the
// other theme's; nil if none.
NSURL* XeniaBundledBootVideo(BOOL light);

#ifdef __cplusplus
}
#endif

#endif  // XENIA_UI_BOOT_VIDEO_IOS_H_
