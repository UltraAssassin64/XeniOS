/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_AVATAR_AVATAR_VIEW_IOS_H_
#define XENIA_UI_AVATAR_AVATAR_VIEW_IOS_H_

// A profile's Xbox 360 avatar, drawn with SceneKit from the user's imported
// system update (Settings > Interface > Xbox 360 System Update), idling and
// waving like the console's sign-in screen.

#import <UIKit/UIKit.h>

@interface XeniaAvatarView : UIView

// Where the imported update's avatar files are (Application Support, so the
// Files app doesn't show them).
+ (NSString*)systemUpdateDirectory;
// An update has been imported.
+ (BOOL)systemUpdateInstalled;
// "Dashboard 2.0.17559.0: 1,103 items, 52 animations", or nil.
+ (NSString*)systemUpdateDescription;
// Drops the loaded asset pack, after an import or removal.
+ (void)reloadLibrary;

// Builds the avatar in the background; |completion| gets NO when there is
// none (no update imported, no avatar on the profile, or it couldn't be
// read). An empty manifest clears the view.
- (void)showManifest:(NSData*)manifest completion:(void (^)(BOOL shown))completion;
// Waves once, then idles again; |done| runs as the wave ends (at once when
// no avatar is shown).
- (void)waveWithCompletion:(void (^)(void))done;
@property(nonatomic, readonly) BOOL hasAvatar;
// Pauses drawing (while hidden).
@property(nonatomic, assign) BOOL paused;

@end

#endif  // XENIA_UI_AVATAR_AVATAR_VIEW_IOS_H_
