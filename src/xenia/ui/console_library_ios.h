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
// The part of the art the Shelf shows when upright and when wide, in 0..1 of
// the art (Game Options > Frame Shelf Art); CGRectNull: the centre, filled.
@property(nonatomic, assign) CGRect artCropVertical;
@property(nonatomic, assign) CGRect artCropWide;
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
// A video background, asked before backgroundProvider: the file, its crop
// (0..1 of the frame; CGRectNull fills), the part that loops (seconds; an end
// of 0 is the video's end), and whether it's scaled to fit. Muted. nil: none.
@property(nonatomic, copy) NSURL* (^backgroundVideoProvider)(XeniaConsoleLibraryLayout layout,
                                                             BOOL vertical, CGRect* crop,
                                                             double* start, double* end, BOOL* fit);
// A video background plays forward then backward instead of starting over
// (set before reloadBackground).
@property(nonatomic, assign) BOOL backgroundBoomerang;
// Holds a video background still (while a game runs over the library).
@property(nonatomic, assign) BOOL backgroundPaused;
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
// The same, the old background fading into the new over |seconds|.
- (void)reloadBackgroundWithCrossfade:(NSTimeInterval)seconds;
// The games fade in and pop up into place one after another, as the
// dashboard's My Games does on arrival; waits for the games if there are none
// yet.
- (void)playEntrance;
// Where the focused game's art (the Shelf's) or cover (Cards) is, in |view|.
- (CGRect)focusedArtFrameInView:(UIView*)view;
// Width over height of the Shelf's art when upright or wide, on this screen.
- (CGFloat)shelfArtAspectVertical:(BOOL)vertical;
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

// Over everything while a game starts or stops (Settings > UI & Theme > Game
// Launch). Xbox 360 style: the screen fades to black, the game starts under
// it, and the black lifts. Game art: the library fades away while the game's
// art grows out of its place and settles (upright: across the width, its top
// and bottom fading in, the bottom first; wide: filling the screen, dimmed),
// drifting slowly larger under the title and "Loading…"; the game starts
// under it and the art stays for the game art delay.
@interface XeniaGameLaunchCurtain : UIView
+ (instancetype)curtainInView:(UIView*)host;
- (void)fadeToBlackOver:(NSTimeInterval)duration completion:(void (^)(void))completion;
- (void)fadeToBlackWithCompletion:(void (^)(void))completion;
// |start| is where the art was, in the curtain's coordinates (empty: it
// fades in where it rests); |base_rgb| the library's colour.
- (void)revealArt:(UIImage*)art
            title:(NSString*)title
             from:(CGRect)start
          baseRGB:(uint32_t)base_rgb
       completion:(void (^)(void))completion;
// Fades out after |delay| seconds and removes itself.
- (void)liftAfter:(NSTimeInterval)delay;
@end

#endif  // XENIA_UI_CONSOLE_LIBRARY_IOS_H_
