/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_CONSOLE_LIBRARY_IOS_H_
#define XENIA_UI_CONSOLE_LIBRARY_IOS_H_

// The Console theme's library (Settings > Interface > App Theme), over the
// native launcher: Cards, a carousel whose focused game is larger and that
// stops at its ends, or Shelf, a large game beside a grid. Driven by a
// controller or by touch.

#import <UIKit/UIKit.h>

#include "xenia/hid/input.h"
#include "xenia/ui/apple_ui_navigation.h"
#import "xenia/ui/console_prompts_ios.h"

@interface XeniaConsoleLibraryGame : NSObject
@property(nonatomic, copy) NSString* title;
// Under the title ("610 / 1000 G", "Playable").
@property(nonatomic, copy) NSString* subtitle;
// On the Shelf's large game ("Compatibility: Playable").
@property(nonatomic, copy) NSString* status;
// The cover, else a coloured tile with the initials.
@property(nonatomic, retain) UIImage* image;
@property(nonatomic, copy) NSString* initials;
@property(nonatomic, assign) uint32_t tileRGB;
// 0..1 of the gamerscore earned; below 0 hides the bar.
@property(nonatomic, assign) CGFloat progress;
@end

typedef NS_ENUM(NSInteger, XeniaConsoleLibraryLayout) {
  XeniaConsoleLibraryLayoutCards = 0,
  XeniaConsoleLibraryLayoutShelf = 1,
};

@interface XeniaConsoleLibraryView : UIView
@property(nonatomic, assign) XeniaPromptTheme theme;
@property(nonatomic, assign) XeniaConsoleLibraryLayout layout;
@property(nonatomic, readonly) NSInteger focus;
@property(nonatomic, readonly) NSUInteger gameCount;
// At the footer's end (the JIT and loading status).
@property(nonatomic, copy) NSString* statusText;
// Shown when there are no games.
@property(nonatomic, copy) NSString* emptyText;
@property(nonatomic, copy) void (^soundHandler)(XeniaPromptSound sound);
// A, or a tap on the focused game.
@property(nonatomic, copy) void (^onPlay)(NSInteger index);
// Start, or a long press on a game.
@property(nonatomic, copy) void (^onOptions)(NSInteger index);
@property(nonatomic, copy) void (^onFocus)(NSInteger index);
// Y, or the profile chip.
@property(nonatomic, copy) void (^onProfiles)(void);
// X, or the + button.
@property(nonatomic, copy) void (^onImport)(void);
// Back (View), or the gear.
@property(nonatomic, copy) void (^onSettings)(void);
@property(nonatomic, copy) void (^onGuide)(void);
// LB/RB or the Cards/Shelf switch.
@property(nonatomic, copy) void (^onLayout)(XeniaConsoleLibraryLayout layout);

- (void)setGames:(NSArray<XeniaConsoleLibraryGame*>*)games focus:(NSInteger)focus;
- (void)setProfileName:(NSString*)name
            gamerscore:(NSString*)gamerscore
                 image:(UIImage*)image
              initials:(NSString*)initials
               tileRGB:(uint32_t)tile_rgb;
- (void)handleControllerState:(const xe::hid::X_INPUT_STATE&)state
                      actions:(const xe::ui::apple::ControllerActionSet&)actions;
@end

#endif  // XENIA_UI_CONSOLE_LIBRARY_IOS_H_
