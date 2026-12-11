/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_AVATAR_SYSTEM_UPDATE_PAGE_IOS_H_
#define XENIA_UI_AVATAR_SYSTEM_UPDATE_PAGE_IOS_H_

// Settings > Interface > UI & Theme > Xbox 360 System Update: imports the
// user's own $SystemUpdate (Xbox Support's USB download, as a folder or a
// zip) for the avatars, and removes it.

#import <UIKit/UIKit.h>

@interface XeniaSystemUpdateViewController : UITableViewController
// After an import or removal.
@property(nonatomic, copy) void (^onChange)(void);
@end

#endif  // XENIA_UI_AVATAR_SYSTEM_UPDATE_PAGE_IOS_H_
