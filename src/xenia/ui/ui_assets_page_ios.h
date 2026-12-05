/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_UI_ASSETS_PAGE_IOS_H_
#define XENIA_UI_UI_ASSETS_PAGE_IOS_H_

// Settings pages for the ui folders (see ui_assets_ios.h): one folder's
// files, ticked to choose them, with import, preview (a sound plays, a
// background opens the framing editor) and delete; and the imported packs.

#import <UIKit/UIKit.h>

@interface XeniaUIAssetFolderViewController : UITableViewController
// |folder|: an xe::ui::ios::UIAssetFolder.
- (instancetype)initWithFolder:(int)folder;
// After any change (a choice, an import, framing, a delete).
@property(nonatomic, copy) void (^onChange)(void);
@end

@interface XeniaUIPacksViewController : UITableViewController
@property(nonatomic, copy) void (^onChange)(void);
@end

#endif  // XENIA_UI_UI_ASSETS_PAGE_IOS_H_
