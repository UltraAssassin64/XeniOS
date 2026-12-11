/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_AVATAR_SIGNIN_SCREEN_IOS_H_
#define XENIA_UI_AVATAR_SIGNIN_SCREEN_IOS_H_

// The Console theme's sign-in screen after the boot animation, like the
// Xbox 360's: the profiles with the focused one's avatar (from an imported
// system update; the gamer picture without one). A signs in and the avatar
// waves; B continues without signing in. Setting: ios_signin_screen.

#import <UIKit/UIKit.h>

#include <cstdint>

#include "xenia/hid/input.h"
#include "xenia/ui/apple_ui_navigation.h"
#import "xenia/ui/console_prompts_ios.h"

@interface XeniaSignInProfile : NSObject
@property(nonatomic, assign) uint64_t xuid;
@property(nonatomic, copy) NSString* gamertag;
@property(nonatomic, retain) UIImage* picture;
@property(nonatomic, copy) NSString* initials;
@property(nonatomic, assign) uint32_t tileRGB;
@property(nonatomic, assign) BOOL signedIn;
// The avatar manifest; empty for none.
@property(nonatomic, retain) NSData* avatarManifest;
@end

@interface XeniaSignInScreenView : UIView
@property(nonatomic, assign) XeniaPromptTheme theme;
@property(nonatomic, copy) void (^soundHandler)(XeniaPromptSound sound);
// Signs the profile in; NO keeps the screen up (with a message).
@property(nonatomic, copy) BOOL (^signIn)(uint64_t xuid);
// Once the screen is gone: the profile signed in, or 0 for none.
@property(nonatomic, copy) void (^closeHandler)(uint64_t xuid);
@property(nonatomic, readonly) BOOL active;

// Shows the screen; with nil profiles it says they are loading until
// setProfiles: comes.
- (void)showWithProfiles:(NSArray<XeniaSignInProfile*>*)profiles;
- (void)setProfiles:(NSArray<XeniaSignInProfile*>*)profiles;
- (void)handleControllerState:(const xe::hid::X_INPUT_STATE&)state
                      actions:(const xe::ui::apple::ControllerActionSet&)actions;
@end

#endif  // XENIA_UI_AVATAR_SIGNIN_SCREEN_IOS_H_
