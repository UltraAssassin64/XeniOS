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
// native launcher: Cards, a carousel of game cases whose focused game is
// larger and that stops at its ends, or Shelf, the focused game's art (above
// the grid when the screen is upright, beside it when it's wide) over a grid
// of covers. Driven by a controller or by touch. It moves like the Xbox 360's
// Metro dashboard: the games slide in on arrival, the row glides to the
// focus, and a pressed game dips before it starts.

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
// The cover (box art), else a coloured tile with the initials.
@property(nonatomic, retain) UIImage* image;
// The wide art the Shelf shows for the focused game; the cover stands in
// when there's none.
@property(nonatomic, retain) UIImage* art;
// The compatibility badge ("Playable"), drawn as on the native library: the
// colour's text on a tint of it.
@property(nonatomic, copy) NSString* compatText;
@property(nonatomic, retain) UIColor* compatColor;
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
// Taller than wide: the Shelf puts the art above the grid.
@property(nonatomic, readonly) BOOL vertical;
// The background for a layout and orientation, and whether it's scaled to
// fit (else cropped to fill); nil draws the theme's gradient. Asked on each
// rebuild and by reloadBackground.
@property(nonatomic, copy) UIImage* (^backgroundProvider)(XeniaConsoleLibraryLayout layout,
                                                          BOOL vertical, BOOL* fit);
// 0..1 of black over the background, so the games stay readable.
@property(nonatomic, assign) CGFloat backgroundDim;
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
// A cover or art that arrived later (a download), in place.
- (void)setCover:(UIImage*)cover art:(UIImage*)art forGameAtIndex:(NSInteger)index;
- (void)reloadBackground;
// The games slide in from the right and settle, as the dashboard's My Games
// does on arrival.
- (void)playEntrance;
// The focused game dips and comes back; then |completion|.
- (void)pressFocusedGameWithCompletion:(void (^)(void))completion;
- (void)setProfileName:(NSString*)name
            gamerscore:(NSString*)gamerscore
                 image:(UIImage*)image
              initials:(NSString*)initials
               tileRGB:(uint32_t)tile_rgb;
- (void)handleControllerState:(const xe::hid::X_INPUT_STATE&)state
                      actions:(const xe::ui::apple::ControllerActionSet&)actions;
@end

// Over everything while a game starts (Settings > UI > Game Launch).
// Xbox 360 style: the screen fades to black, the game starts under it, and
// the black lifts. Game art: the library fades away from the bottom (from the
// left when wide) to the game's art across the screen, the game starts under
// it, and the art stays for the game art delay before fading into the game.
@interface XeniaGameLaunchCurtain : UIView
+ (instancetype)curtainInView:(UIView*)host;
- (void)fadeToBlackWithCompletion:(void (^)(void))completion;
- (void)revealArt:(UIImage*)art
            title:(NSString*)title
         vertical:(BOOL)vertical
       completion:(void (^)(void))completion;
// Fades out after |delay| seconds and removes itself.
- (void)liftAfter:(NSTimeInterval)delay;
@end

#endif  // XENIA_UI_CONSOLE_LIBRARY_IOS_H_
