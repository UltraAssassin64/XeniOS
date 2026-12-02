/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_CONSOLE_SCREENS_IOS_H_
#define XENIA_UI_CONSOLE_SCREENS_IOS_H_

// The Console theme's screens (Settings > Interface > App Theme): profiles,
// achievements, patches and the XeniOS Guide, drawn in the Xbox-style prompts'
// look and driven by a controller or by touch. A screen is a stack of pages;
// B goes back a page and closes the screen from the first.

#import <UIKit/UIKit.h>

#include "xenia/hid/input.h"
#include "xenia/ui/apple_ui_navigation.h"
#import "xenia/ui/console_prompts_ios.h"

// One line of a page's list.
@interface XeniaConsoleRow : NSObject
+ (instancetype)rowWithTitle:(NSString*)title subtitle:(NSString*)subtitle;
// A label between rows; never focused.
+ (instancetype)headerWithTitle:(NSString*)title;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* subtitle;
// At the row's end ("Signed in", "On", "25 G").
@property(nonatomic, copy) NSString* detail;
@property(nonatomic, assign) BOOL detailAccent;
// The row's art: the image, else a coloured tile with the initials, else
// nothing.
@property(nonatomic, retain) UIImage* image;
@property(nonatomic, copy) NSString* initials;
@property(nonatomic, assign) uint32_t tileRGB;
// 0..1 fills a bar under the subtitle; below 0 hides it.
@property(nonatomic, assign) CGFloat progress;
// The four-player ring with that player lit, before the detail; below 0
// hides it.
@property(nonatomic, assign) NSInteger ringSlot;
// Greyed (a locked achievement): still focusable.
@property(nonatomic, assign) BOOL dimmed;
@property(nonatomic, readonly) BOOL isHeader;
@end

// The panel at the right of a wide page: a gamercard, a game, a patch.
@interface XeniaConsoleCard : NSObject
@property(nonatomic, retain) UIImage* image;
@property(nonatomic, copy) NSString* initials;
@property(nonatomic, assign) uint32_t tileRGB;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* subtitle;
// A pill under the title ("Xbox Live").
@property(nonatomic, copy) NSString* badge;
@property(nonatomic, copy) NSString* body;
@property(nonatomic, assign) NSInteger ringSlot;
@end

@interface XeniaConsolePage : NSObject
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* subtitle;
// LB and RB (or left and right) switch tabs: onTab gets the new index and
// usually replaces the page.
@property(nonatomic, copy) NSArray<NSString*>* tabs;
@property(nonatomic, assign) NSInteger tab;
@property(nonatomic, retain) NSArray<XeniaConsoleRow*>* rows;
@property(nonatomic, assign) NSInteger focus;
// Shown in place of the list when it's empty.
@property(nonatomic, copy) NSString* emptyText;
// Makes the page wide, with the card at its right.
@property(nonatomic, retain) XeniaConsoleCard* card;
// The legend: each action shows when it has a handler.
@property(nonatomic, copy) NSString* selectLabel;
@property(nonatomic, copy) NSString* xLabel;
@property(nonatomic, copy) NSString* yLabel;
@property(nonatomic, copy) NSString* startLabel;
@property(nonatomic, copy) NSString* backLabel;
@property(nonatomic, copy) void (^onSelect)(NSInteger index);
@property(nonatomic, copy) void (^onX)(NSInteger index);
@property(nonatomic, copy) void (^onY)(NSInteger index);
// Start, or a long press on a row.
@property(nonatomic, copy) void (^onStart)(NSInteger index);
@property(nonatomic, copy) void (^onFocus)(NSInteger index);
@property(nonatomic, copy) void (^onTab)(NSInteger tab);
// B: nil goes back a page.
@property(nonatomic, copy) void (^onBack)(void);
// Builds the page again from what it shows (a profile renamed on the page
// above it): run when the pages above it close, and by reloadTopPage. The
// focus carries over.
@property(nonatomic, copy) XeniaConsolePage* (^reload)(void);
@end

@interface XeniaConsoleScreenView : UIView
@property(nonatomic, assign) XeniaPromptTheme theme;
@property(nonatomic, copy) void (^soundHandler)(XeniaPromptSound sound);
// Once the screen has closed.
@property(nonatomic, copy) void (^closeHandler)(void);
@property(nonatomic, readonly) BOOL active;
@property(nonatomic, readonly) XeniaConsolePage* topPage;
@property(nonatomic, readonly) NSUInteger pageCount;

// Opens the screen with the page, or slides the page in over the one shown.
- (void)pushPage:(XeniaConsolePage*)page;
// Puts the page in place of the one shown, without a transition (a refresh
// or a tab change).
- (void)replaceTopPage:(XeniaConsolePage*)page;
// The shown page's reload, in place.
- (void)reloadTopPage;
// Back a page; closes the screen from the first.
- (void)popPage;
- (void)popToFirstPage;
// The card of the page shown, in place.
- (void)setCard:(XeniaConsoleCard*)card;
// A line in place of the legend for a few seconds.
- (void)showMessage:(NSString*)message;
// A spinner and a line in place of the legend; input is ignored until
// hideBusy or a new page.
- (void)showBusy:(NSString*)message;
- (void)hideBusy;
- (void)dismissWithCompletion:(void (^)(void))completion;

- (void)handleControllerState:(const xe::hid::X_INPUT_STATE&)state
                      actions:(const xe::ui::apple::ControllerActionSet&)actions;
@end

// The achievement pop-up: a circle pops in and widens into a pill with the
// achievement, then folds away. One at a time; |completion| runs once it's
// gone.
@interface XeniaAchievementToastView : UIView
+ (void)showInView:(UIView*)host
              name:(NSString*)name
        gamerscore:(uint32_t)gamerscore
              icon:(UIImage*)icon
             theme:(XeniaPromptTheme)theme
          atBottom:(BOOL)at_bottom
        completion:(void (^)(void))completion;
@end

#endif  // XENIA_UI_CONSOLE_SCREENS_IOS_H_
