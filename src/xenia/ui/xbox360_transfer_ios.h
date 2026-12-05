/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_XBOX360_TRANSFER_IOS_H_
#define XENIA_UI_XBOX360_TRANSFER_IOS_H_

// The screens for moving profiles and saved games to and from an Xbox 360:
// Export for Xbox 360, the Saved Games manager and the console key. In the
// Console theme they are pages of the drawn screen with the Xbox-style
// prompts; in the Native theme a table and alerts.

#import <UIKit/UIKit.h>

#include <cstdint>

#import "xenia/ui/console_screens_ios.h"
#include "xenia/ui/windowed_app_context_ios.h"

@interface XeniaXbox360Transfer : NSObject <UIDocumentPickerDelegate>

- (instancetype)initWithAppContext:(xe::ui::IOSWindowedAppContext*)app_context
                         presenter:(UIViewController*)presenter;

// The Console theme: set these and the flows use the drawn screen and its
// prompts. Left nil, they use alerts.
@property(nonatomic, assign) XeniaConsoleScreenView* consoleScreen;
@property(nonatomic, copy) void (^messageBox)
    (NSString* title, NSString* text, NSArray<NSString*>* buttons, uint32_t default_button,
     uint32_t icon, void (^completion)(uint32_t selected));
@property(nonatomic, copy) void (^keyboard)
    (NSString* title, NSString* description, NSString* default_text, NSUInteger max_length,
     void (^completion)(BOOL cancelled, NSString* text));
// After a profile changed (its gamer picture).
@property(nonatomic, copy) void (^onProfilesChanged)(void);

// ---- Console theme.
- (XeniaConsolePage*)consoleSavesPageForXUID:(uint64_t)xuid;
- (XeniaConsolePage*)consoleKeyPage;
// The console key's row on the Profiles page.
- (XeniaConsoleRow*)consoleKeyRow;

// ---- Native theme.
- (UIViewController*)nativeSavesControllerForXUID:(uint64_t)xuid;
- (void)openNativeConsoleKey;

// ---- Both.
// Profile only, or with its saved games; signed if there's a key.
- (void)exportProfileForXbox360:(uint64_t)xuid;
- (void)restoreOriginalGamerPicture:(uint64_t)xuid;

@end

#endif  // XENIA_UI_XBOX360_TRANSFER_IOS_H_
