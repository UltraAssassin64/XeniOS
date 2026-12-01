/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_CONSOLE_PROMPTS_IOS_H_
#define XENIA_UI_CONSOLE_PROMPTS_IOS_H_

// Console-style prompts drawn by the app over a running game, in place of the
// iOS alerts, when Settings > Interface > Xbox-Style Prompts is on: profile
// sign-in, text entry, storage device and message boxes. Driven by a
// controller or by touch.

#import <UIKit/UIKit.h>
#import <objc/runtime.h>

#include <string>

#include "xenia/hid/input.h"
#include "xenia/ui/apple_ui_navigation.h"

typedef NS_ENUM(NSInteger, XeniaPromptTheme) {
  XeniaPromptThemeDark = 0,
  XeniaPromptThemeLight = 1,
};

typedef NS_ENUM(NSInteger, XeniaPromptIcon) {
  XeniaPromptIconNone = 0,
  XeniaPromptIconInfo,
  XeniaPromptIconWarning,
  XeniaPromptIconError,
};

typedef NS_ENUM(NSInteger, XeniaPromptArt) {
  XeniaPromptArtNone = 0,
  // A coloured tile with the row's initials (a profile).
  XeniaPromptArtInitials,
  // A dashed tile with a plus (create a profile).
  XeniaPromptArtCreate,
  XeniaPromptArtHardDrive,
  // Kept for when USB storage exists; nothing shows it yet.
  XeniaPromptArtUSB,
};

typedef NS_ENUM(NSInteger, XeniaPromptListStyle) {
  // Tall rows with art, a title and a subtitle (profiles, devices).
  XeniaPromptListStyleRows = 0,
  // Plain stacked buttons (a message box's choices).
  XeniaPromptListStyleButtons,
};

// What a prompt plays a sound for (Settings > UI Sounds).
typedef NS_ENUM(NSInteger, XeniaPromptSound) {
  XeniaPromptSoundOpen = 0,
  XeniaPromptSoundNavigate,
  XeniaPromptSoundInput,
  XeniaPromptSoundClose,
  XeniaPromptSoundKeyboard,
};

// The controller button given to Shift, Caps or Symbols on the keyboard.
typedef NS_ENUM(NSInteger, XeniaPromptControl) {
  XeniaPromptControlLT = 0,
  XeniaPromptControlRT,
  XeniaPromptControlL3,
  XeniaPromptControlR3,
};

// "LT", "RT", "L3" or "R3" (any case); anything else gives `fallback`.
XeniaPromptControl XeniaPromptControlFromString(const std::string& value,
                                                XeniaPromptControl fallback);

@interface XeniaPromptRow : NSObject
+ (instancetype)rowWithTitle:(NSString*)title subtitle:(NSString*)subtitle;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* subtitle;
@property(nonatomic, copy) NSString* initials;
// Shown at the row's end while it has focus, after an A glyph.
@property(nonatomic, copy) NSString* actionLabel;
@property(nonatomic, assign) uint32_t tileRGB;
@property(nonatomic, assign) XeniaPromptArt art;
// 0..1 fills a usage bar under the subtitle; below 0 hides it.
@property(nonatomic, assign) CGFloat usage;
@property(nonatomic, assign) BOOL disabled;
@end

@interface XeniaPromptListSpec : NSObject
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* subtitle;
@property(nonatomic, copy) NSString* body;
@property(nonatomic, assign) XeniaPromptIcon icon;
// 0..3 draws the four-player ring with that player lit; below 0 hides it.
@property(nonatomic, assign) NSInteger playerSlot;
@property(nonatomic, retain) NSArray<XeniaPromptRow*>* rows;
@property(nonatomic, assign) XeniaPromptListStyle style;
@property(nonatomic, assign) NSInteger focus;
@property(nonatomic, copy) NSString* selectLabel;
// The X action in the legend; nil leaves it out.
@property(nonatomic, copy) NSString* secondaryLabel;
@property(nonatomic, copy) NSString* cancelLabel;
@end

@interface XeniaPromptKeyboardSpec : NSObject
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* message;
@property(nonatomic, copy) NSString* text;
// In UTF-16 units, as the game's buffer counts them; 0 means no limit.
@property(nonatomic, assign) NSUInteger maxLength;
@end

@interface XeniaConsolePromptView : UIView
@property(nonatomic, assign) XeniaPromptTheme theme;
@property(nonatomic, assign) XeniaPromptControl shiftControl;
@property(nonatomic, assign) XeniaPromptControl capsControl;
@property(nonatomic, assign) XeniaPromptControl symbolsControl;
// Called for each sound the prompt would make; nil plays nothing.
@property(nonatomic, copy) void (^soundHandler)(XeniaPromptSound sound);
// From the first show until the dismissal's animation ends.
@property(nonatomic, readonly) BOOL active;

// Opens the panel, or, while one is open, resizes it in place into this one.
- (void)showList:(XeniaPromptListSpec*)spec
        onSelect:(void (^)(NSInteger index))on_select
     onSecondary:(void (^)(void))on_secondary
        onCancel:(void (^)(void))on_cancel;
- (void)showKeyboard:(XeniaPromptKeyboardSpec*)spec
              onDone:(void (^)(NSString* text))on_done
            onCancel:(void (^)(void))on_cancel;
// A spinner and a line in place of the legend; input is ignored until the
// next show or the dismissal.
- (void)showBusy:(NSString*)message;
- (void)dismissWithCompletion:(void (^)(void))completion;
// Runs the current prompt's B action, as if B was pressed.
- (void)cancelPrompt;

// Called every controller poll while active: `state` for held buttons (Shift
// on a trigger), `actions` for presses with key repeat.
- (void)handleControllerState:(const xe::hid::X_INPUT_STATE&)state
                      actions:(const xe::ui::apple::ControllerActionSet&)actions;
@end

// What B does on a game's iOS alert: a UIAlertAction's handler can't be run
// from code, so the alert carries its cancel path, and B runs it after
// dismissing the alert. Without it, B closed the alert and the game's thread
// waited forever for an answer.
typedef void (^XeniaAlertCancelBlock)(void);

static inline const void* XeniaAlertCancelKey() {
  // A selector is unique by name across files, unlike a static's address.
  return (const void*)sel_registerName("xeniaAlertCancelHandler");
}

static inline void XeniaSetAlertCancelHandler(UIViewController* alert,
                                              XeniaAlertCancelBlock handler) {
  objc_setAssociatedObject(alert, XeniaAlertCancelKey(), handler,
                           OBJC_ASSOCIATION_COPY_NONATOMIC);
}

static inline XeniaAlertCancelBlock XeniaAlertCancelHandler(UIViewController* alert) {
  return (XeniaAlertCancelBlock)objc_getAssociatedObject(alert, XeniaAlertCancelKey());
}

#endif  // XENIA_UI_CONSOLE_PROMPTS_IOS_H_
