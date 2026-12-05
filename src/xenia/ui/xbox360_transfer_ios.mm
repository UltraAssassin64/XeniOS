/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#import "xenia/ui/xbox360_transfer_ios.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

NSString* ToNS(const std::string& text) {
  return [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

NSString* SizeText(uint64_t size) {
  return [NSByteCountFormatter stringFromByteCount:int64_t(size)
                                        countStyle:NSByteCountFormatterCountStyleFile];
}

NSString* DateText(int64_t unix_time) {
  if (unix_time <= 0) {
    return @"";
  }
  return [NSDateFormatter
      localizedStringFromDate:[NSDate dateWithTimeIntervalSince1970:double(unix_time)]
                    dateStyle:NSDateFormatterMediumStyle
                    timeStyle:NSDateFormatterShortStyle];
}

NSString* GameName(const xe::ui::IOSSaveGame& save) {
  return save.game_name.empty() ? [NSString stringWithFormat:@"Game %08X", save.title_id]
                                : ToNS(save.game_name);
}

UIImage* ImageFromBytes(const std::vector<uint8_t>& bytes) {
  if (bytes.empty()) {
    return nil;
  }
  return [UIImage imageWithData:[NSData dataWithBytes:bytes.data() length:bytes.size()]];
}

// A file name for the share sheet.
NSString* SafeName(NSString* name) {
  NSString* safe = [[name componentsSeparatedByCharactersInSet:
                              [[NSCharacterSet alphanumericCharacterSet] invertedSet]]
      componentsJoinedByString:@" "];
  safe = [safe stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
  while ([safe containsString:@"  "]) {
    safe = [safe stringByReplacingOccurrencesOfString:@"  " withString:@" "];
  }
  return safe.length ? safe : @"Export";
}

NSString* const kHowToCopy =
    @"The zip is laid out like a drive's Content folder. Put the packages on your Xbox 360 "
    @"with a tool such as Horizon or Velocity (on a USB drive set up for the console), or "
    @"with a modified console's file manager.";

}  // namespace

@class XeniaSavesTableViewController;

@interface XeniaXbox360Transfer ()
- (xe::ui::IOSProfileService*)service;
- (void)openSaveActionsForXUID:(uint64_t)xuid
                          save:(const xe::ui::IOSSaveGame&)save
                    sourceView:(UIView*)source_view
                       changed:(void (^)(void))changed;
- (void)importSavesForXUID:(uint64_t)xuid changed:(void (^)(void))changed;
- (void)exportSaves:(const std::vector<xe::ui::IOSSaveGame>&)saves
            fromXUID:(uint64_t)xuid
                name:(NSString*)name;
@end

// ---------------------------------------------------------------------------
// The Native theme's Saved Games table.
// ---------------------------------------------------------------------------

@interface XeniaSavesTableViewController : UITableViewController
- (instancetype)initWithTransfer:(XeniaXbox360Transfer*)transfer xuid:(uint64_t)xuid;
@end

@implementation XeniaSavesTableViewController {
  XeniaXbox360Transfer* transfer_;
  uint64_t xuid_;
  // One section per game.
  std::vector<std::vector<xe::ui::IOSSaveGame>> games_;
}

- (instancetype)initWithTransfer:(XeniaXbox360Transfer*)transfer xuid:(uint64_t)xuid {
  self = [super initWithStyle:UITableViewStyleInsetGrouped];
  if (self) {
    transfer_ = [transfer retain];
    xuid_ = xuid;
    self.title = @"Saved Games";
  }
  return self;
}

- (void)dealloc {
  [transfer_ release];
  [super dealloc];
}

- (void)viewDidLoad {
  [super viewDidLoad];
  self.navigationItem.rightBarButtonItems = @[
    [[[UIBarButtonItem alloc] initWithTitle:@"Import"
                                      style:UIBarButtonItemStylePlain
                                     target:self
                                     action:@selector(importTapped:)] autorelease],
    [[[UIBarButtonItem alloc] initWithTitle:@"Export All"
                                      style:UIBarButtonItemStylePlain
                                     target:self
                                     action:@selector(exportAllTapped:)] autorelease],
  ];
  if (self.navigationController.viewControllers.firstObject == self) {
    self.navigationItem.leftBarButtonItem = [[[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                             target:self
                             action:@selector(doneTapped:)] autorelease];
  }
  [self reload];
}

- (void)doneTapped:(id)__unused sender {
  [self dismissViewControllerAnimated:YES completion:nil];
}

- (void)reload {
  games_.clear();
  if (xe::ui::IOSProfileService* service = [transfer_ service]) {
    for (auto& save : service->ListSaves(xuid_)) {
      if (games_.empty() || games_.back().front().title_id != save.title_id) {
        games_.emplace_back();
      }
      games_.back().push_back(std::move(save));
    }
  }
  [self.tableView reloadData];
}

- (void)importTapped:(id)__unused sender {
  XeniaSavesTableViewController* table = self;
  [transfer_ importSavesForXUID:xuid_
                        changed:^{
                          [table reload];
                        }];
}

- (void)exportAllTapped:(id)__unused sender {
  std::vector<xe::ui::IOSSaveGame> all;
  for (const auto& game : games_) {
    all.insert(all.end(), game.begin(), game.end());
  }
  if (all.empty()) {
    return;
  }
  [transfer_ exportSaves:all fromXUID:xuid_ name:@"Saved Games"];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)__unused tableView {
  return std::max<NSInteger>(1, NSInteger(games_.size()));
}

- (NSInteger)tableView:(UITableView*)__unused tableView numberOfRowsInSection:(NSInteger)section {
  return games_.empty() ? 0 : NSInteger(games_[size_t(section)].size());
}

- (NSString*)tableView:(UITableView*)__unused tableView titleForHeaderInSection:(NSInteger)section {
  return games_.empty() ? nil : GameName(games_[size_t(section)].front());
}

- (NSString*)tableView:(UITableView*)__unused tableView titleForFooterInSection:(NSInteger)section {
  if (games_.empty()) {
    return @"No saved games yet. Tap Import to bring saves in from an Xbox 360: a save "
           @"package, a folder or a zip of a drive's Content folder.";
  }
  return section == NSInteger(games_.size()) - 1
             ? @"Tap a save to export it for an Xbox 360, copy or move it to another profile, "
               @"or delete it."
             : nil;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
  UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"XeniaSaveCell"];
  if (!cell) {
    cell = [[[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                   reuseIdentifier:@"XeniaSaveCell"] autorelease];
  }
  const auto& save = games_[size_t(indexPath.section)][size_t(indexPath.row)];
  cell.textLabel.text = ToNS(save.display_name);
  cell.detailTextLabel.text =
      [NSString stringWithFormat:@"%@ · %@", SizeText(save.size), DateText(save.modified)];
  cell.detailTextLabel.textColor = [UIColor secondaryLabelColor];
  cell.imageView.image = ImageFromBytes(save.thumbnail);
  cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
  return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
  [tableView deselectRowAtIndexPath:indexPath animated:YES];
  const auto save = games_[size_t(indexPath.section)][size_t(indexPath.row)];
  XeniaSavesTableViewController* table = self;
  [transfer_ openSaveActionsForXUID:xuid_
                               save:save
                         sourceView:[tableView cellForRowAtIndexPath:indexPath]
                            changed:^{
                              [table reload];
                            }];
}

@end

// ---------------------------------------------------------------------------
// The flows.
// ---------------------------------------------------------------------------

@implementation XeniaXbox360Transfer {
  xe::ui::IOSWindowedAppContext* app_context_;
  UIViewController* presenter_;  // Not retained: it owns this.
  void (^on_document_)(NSURL* url);
}

- (instancetype)initWithAppContext:(xe::ui::IOSWindowedAppContext*)app_context
                         presenter:(UIViewController*)presenter {
  self = [super init];
  if (self) {
    app_context_ = app_context;
    presenter_ = presenter;
  }
  return self;
}

- (void)dealloc {
  [_messageBox release];
  [_keyboard release];
  [_onProfilesChanged release];
  [on_document_ release];
  [super dealloc];
}

- (xe::ui::IOSProfileService*)service {
  return app_context_ ? app_context_->profile_service() : nullptr;
}

- (BOOL)console {
  return self.consoleScreen != nil && self.consoleScreen.active;
}

- (UIViewController*)topController {
  UIViewController* top = presenter_.view.window.rootViewController ?: presenter_;
  while (top.presentedViewController && !top.presentedViewController.isBeingDismissed) {
    top = top.presentedViewController;
  }
  return top;
}

// ---- Prompts, in either theme.

// |buttons|: a button titled "Cancel" cancels (in alerts).
- (void)askTitle:(NSString*)title
            text:(NSString*)text
         buttons:(NSArray<NSString*>*)buttons
   defaultButton:(uint32_t)default_button
      completion:(void (^)(uint32_t selected))completion {
  void (^done)(uint32_t) = [[completion copy] autorelease];
  if ([self console] && self.messageBox) {
    self.messageBox(title, text, buttons, default_button, 0, done);
    return;
  }
  UIAlertController* alert =
      [UIAlertController alertControllerWithTitle:title
                                          message:text
                                   preferredStyle:UIAlertControllerStyleAlert];
  for (NSUInteger i = 0; i < buttons.count; ++i) {
    const BOOL cancel = [buttons[i] isEqualToString:@"Cancel"];
    [alert addAction:[UIAlertAction actionWithTitle:buttons[i]
                                              style:cancel ? UIAlertActionStyleCancel
                                                           : UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* __unused action) {
                                              done(uint32_t(i));
                                            }]];
  }
  [[self topController] presentViewController:alert animated:YES completion:nil];
}

// A result that needs reading: a message box.
- (void)report:(NSString*)title text:(NSString*)text {
  [self askTitle:title text:text buttons:@[ @"OK" ] defaultButton:0 completion:^(uint32_t __unused selected) {
  }];
}

// A short line: the legend in the Console theme, else an alert.
- (void)notify:(NSString*)text {
  if ([self console]) {
    [self.consoleScreen showMessage:text];
    return;
  }
  [self report:@"Xbox 360" text:text];
}

- (void)typeTitle:(NSString*)title
      description:(NSString*)description
        maxLength:(NSUInteger)max_length
       completion:(void (^)(NSString* text))completion {
  void (^done)(NSString*) = [[completion copy] autorelease];
  if ([self console] && self.keyboard) {
    self.keyboard(title, description, @"", max_length, ^(BOOL cancelled, NSString* text) {
      if (!cancelled) {
        done(text ?: @"");
      }
    });
    return;
  }
  UIAlertController* alert =
      [UIAlertController alertControllerWithTitle:title
                                          message:description
                                   preferredStyle:UIAlertControllerStyleAlert];
  [alert addTextFieldWithConfigurationHandler:^(UITextField* field) {
    field.autocapitalizationType = UITextAutocapitalizationTypeAllCharacters;
    field.autocorrectionType = UITextAutocorrectionTypeNo;
  }];
  [alert addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  // Not retained by the action (no cycle).
  __block UIAlertController* held = alert;
  [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction* __unused action) {
                                            done(held.textFields.firstObject.text ?: @"");
                                          }]];
  [[self topController] presentViewController:alert animated:YES completion:nil];
}

- (void)busy:(NSString*)text {
  if ([self console]) {
    [self.consoleScreen showBusy:text];
  }
}

- (void)hideBusy {
  if ([self console]) {
    [self.consoleScreen hideBusy];
  }
}

// Runs |work| a turn of the run loop later, so the spinner shows first.
- (void)afterBusy:(NSString*)text run:(void (^)(void))work {
  [self busy:text];
  void (^held)(void) = [[work copy] autorelease];
  dispatch_async(dispatch_get_main_queue(), ^{
    held();
    [self hideBusy];
  });
}

- (void)pickDocument:(void (^)(NSURL* url))completion {
  [on_document_ release];
  on_document_ = [completion copy];
  UIDocumentPickerViewController* picker =
      [[[UIDocumentPickerViewController alloc]
          initForOpeningContentTypes:@[ UTTypeData, UTTypeFolder ]
                              asCopy:YES] autorelease];
  picker.delegate = self;
  picker.allowsMultipleSelection = NO;
  [[self topController] presentViewController:picker animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController*)__unused controller
    didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
  void (^done)(NSURL*) = [on_document_ autorelease];
  on_document_ = nil;
  if (done && urls.firstObject) {
    done(urls.firstObject);
  }
}

- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)__unused controller {
  [on_document_ release];
  on_document_ = nil;
}

- (void)share:(NSString*)path then:(void (^)(void))then {
  UIActivityViewController* share = [[[UIActivityViewController alloc]
      initWithActivityItems:@[ [NSURL fileURLWithPath:path] ]
      applicationActivities:nil] autorelease];
  void (^held)(void) = [[then copy] autorelease];
  share.completionWithItemsHandler =
      ^(UIActivityType __unused type, BOOL __unused completed, NSArray* __unused items,
        NSError* __unused error) {
        if (held) {
          held();
        }
      };
  UIViewController* top = [self topController];
  UIPopoverPresentationController* popover = share.popoverPresentationController;
  if (popover) {
    popover.sourceView = top.view;
    popover.sourceRect = CGRectMake(CGRectGetMidX(top.view.bounds),
                                    CGRectGetMidY(top.view.bounds), 1, 1);
    popover.permittedArrowDirections = 0;
  }
  [top presentViewController:share animated:YES completion:nil];
}

// ---- Choosing a profile.

- (std::vector<xe::ui::IOSProfileSummary>)profiles {
  std::vector<xe::ui::IOSProfileSummary> profiles;
  if (!app_context_) {
    return profiles;
  }
  xe::ui::IOSProfileService* service = [self service];
  for (const auto& profile : app_context_->ListProfiles()) {
    xe::ui::IOSProfileSummary full;
    profiles.push_back(service && service->GetProfile(profile.xuid, &full) ? full : profile);
  }
  return profiles;
}

- (void)chooseProfileTitle:(NSString*)title
                  subtitle:(NSString*)subtitle
                     focus:(uint64_t)focus_xuid
                   exclude:(uint64_t)exclude_xuid
                completion:(void (^)(uint64_t xuid, NSString* gamertag))completion {
  void (^done)(uint64_t, NSString*) = [[completion copy] autorelease];
  std::vector<xe::ui::IOSProfileSummary> profiles;
  for (auto& profile : [self profiles]) {
    if (profile.xuid != exclude_xuid) {
      profiles.push_back(std::move(profile));
    }
  }
  if (profiles.empty()) {
    [self notify:@"There's no other profile. Create one first."];
    return;
  }
  if ([self console]) {
    NSMutableArray<XeniaConsoleRow*>* rows = [NSMutableArray array];
    NSInteger focus = 0;
    for (const auto& profile : profiles) {
      if (profile.xuid == focus_xuid) {
        focus = NSInteger(rows.count);
      }
      XeniaConsoleRow* row = [XeniaConsoleRow
          rowWithTitle:ToNS(profile.gamertag)
              subtitle:[NSString stringWithFormat:@"%016llX", (unsigned long long)profile.xuid]];
      row.image = ImageFromBytes(profile.picture);
      row.initials = profile.gamertag.empty() ? @"?" : [ToNS(profile.gamertag) substringToIndex:1];
      row.tileRGB = 0x3A3F47;
      if (profile.xuid == focus_xuid) {
        row.detail = @"Its own";
      }
      [rows addObject:row];
    }
    XeniaConsolePage* page = [[[XeniaConsolePage alloc] init] autorelease];
    page.title = title;
    page.subtitle = subtitle;
    page.rows = rows;
    page.focus = focus;
    page.selectLabel = @"Choose";
    page.backLabel = @"Cancel";
    XeniaConsoleScreenView* screen = self.consoleScreen;
    page.onSelect = ^(NSInteger index) {
      if (index < 0 || index >= NSInteger(profiles.size())) {
        return;
      }
      const auto& chosen = profiles[size_t(index)];
      [screen popPage];
      done(chosen.xuid, ToNS(chosen.gamertag));
    };
    [screen pushPage:page];
    return;
  }
  UIAlertController* sheet =
      [UIAlertController alertControllerWithTitle:title
                                          message:subtitle
                                   preferredStyle:UIAlertControllerStyleActionSheet];
  for (const auto& profile : profiles) {
    const uint64_t xuid = profile.xuid;
    NSString* gamertag = ToNS(profile.gamertag);
    NSString* label = profile.xuid == focus_xuid
                          ? [NSString stringWithFormat:@"%@ (its own)", gamertag]
                          : gamertag;
    [sheet addAction:[UIAlertAction actionWithTitle:label
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* __unused action) {
                                              done(xuid, gamertag);
                                            }]];
  }
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  UIViewController* top = [self topController];
  if (sheet.popoverPresentationController) {
    sheet.popoverPresentationController.sourceView = top.view;
    sheet.popoverPresentationController.sourceRect =
        CGRectMake(CGRectGetMidX(top.view.bounds), CGRectGetMidY(top.view.bounds), 1, 1);
    sheet.popoverPresentationController.permittedArrowDirections = 0;
  }
  [top presentViewController:sheet animated:YES completion:nil];
}

// ---- The console key.

// |done| gets YES to sign, NO for an unsigned package; not called on
// cancel.
- (void)chooseSigning:(void (^)(BOOL sign))completion {
  void (^done)(BOOL) = [[completion copy] autorelease];
  xe::ui::IOSProfileService* service = [self service];
  if (!service) {
    return;
  }
  if (!service->ConsoleKeyDescription().empty()) {
    done(YES);
    return;
  }
  [self askTitle:@"No Console Key"
              text:@"An unmodified Xbox 360 only takes packages signed with a console's key. "
                   @"Add your console's keyvault (KV.bin) to sign them, or export them unsigned "
                   @"for a modified console or an emulator."
           buttons:@[ @"Add Console Key", @"Export Unsigned", @"Cancel" ]
     defaultButton:0
        completion:^(uint32_t selected) {
          if (selected == 0) {
            [self addConsoleKey:^(BOOL installed) {
              if (installed) {
                done(YES);
              }
            }];
          } else if (selected == 1) {
            done(NO);
          }
        }];
}

- (void)installKeyAt:(NSString*)path
              cpuKey:(NSString*)cpu_key
          completion:(void (^)(BOOL installed))completion {
  void (^done)(BOOL) = [[completion copy] autorelease];
  xe::ui::IOSProfileService* service = [self service];
  std::string message;
  const auto result = service ? service->InstallConsoleKey(std::string(path.UTF8String),
                                                           std::string(cpu_key.UTF8String),
                                                           &message)
                              : xe::ui::IOSConsoleKeyResult::kFailed;
  if (result == xe::ui::IOSConsoleKeyResult::kNeedsCpuKey) {
    NSString* held_path = [[path copy] autorelease];
    [self typeTitle:@"CPU Key"
        description:[ToNS(message) stringByAppendingString:@" It's 32 hexadecimal digits."]
          maxLength:40
         completion:^(NSString* text) {
           [self installKeyAt:held_path cpuKey:text completion:done];
         }];
    return;
  }
  [[NSFileManager defaultManager] removeItemAtPath:path error:nil];
  [self report:result == xe::ui::IOSConsoleKeyResult::kInstalled ? @"Console Key Added"
                                                                  : @"Console Key"
          text:ToNS(message)];
  done(result == xe::ui::IOSConsoleKeyResult::kInstalled);
}

- (void)addConsoleKey:(void (^)(BOOL installed))completion {
  void (^done)(BOOL) = [[completion copy] autorelease];
  [self pickDocument:^(NSURL* url) {
    [self installKeyAt:url.path cpuKey:@"" completion:done];
  }];
}

- (void)removeConsoleKey:(void (^)(void))completion {
  void (^done)(void) = [[completion copy] autorelease];
  [self askTitle:@"Remove Console Key?"
              text:@"Exports will be unsigned until you add a key again."
           buttons:@[ @"Remove", @"Cancel" ]
     defaultButton:1
        completion:^(uint32_t selected) {
          if (selected != 0) {
            return;
          }
          xe::ui::IOSProfileService* service = [self service];
          [self notify:service && service->RemoveConsoleKey() ? @"Console key removed."
                                                              : @"The key couldn't be removed."];
          if (done) {
            done();
          }
        }];
}

- (XeniaConsoleRow*)consoleKeyRow {
  xe::ui::IOSProfileService* service = [self service];
  const std::string key = service ? service->ConsoleKeyDescription() : std::string();
  XeniaConsoleRow* row = [XeniaConsoleRow
      rowWithTitle:@"Xbox 360 Console Key"
          subtitle:key.empty() ? @"Signs profiles and saves for an unmodified console"
                               : ToNS(key)];
  row.initials = @"K";
  row.tileRGB = 0x3A3F47;
  row.detail = key.empty() ? @"None" : @"Added";
  row.detailAccent = !key.empty();
  return row;
}

- (XeniaConsolePage*)consoleKeyPage {
  xe::ui::IOSProfileService* service = [self service];
  const std::string key = service ? service->ConsoleKeyDescription() : std::string();
  NSMutableArray<XeniaConsoleRow*>* rows = [NSMutableArray array];
  [rows addObject:[XeniaConsoleRow
                      rowWithTitle:key.empty() ? @"Add Console Key" : @"Replace Console Key"
                          subtitle:@"Your console's KV.bin: decrypted, or with its CPU key"]];
  if (!key.empty()) {
    [rows addObject:[XeniaConsoleRow rowWithTitle:@"Remove Console Key"
                                         subtitle:@"Exports go unsigned"]];
  }
  XeniaConsolePage* page = [[[XeniaConsolePage alloc] init] autorelease];
  page.title = @"Xbox 360 Console Key";
  page.subtitle = key.empty() ? @"None added" : ToNS(key);
  page.rows = rows;
  page.selectLabel = @"Select";
  page.backLabel = @"Back";
  page.emptyText = nil;
  XeniaConsoleCard* card = [[[XeniaConsoleCard alloc] init] autorelease];
  card.initials = @"K";
  card.tileRGB = 0x3A3F47;
  card.title = key.empty() ? @"No key" : ToNS(key);
  card.body =
      @"A console signs each profile and save with its own key, and an unmodified Xbox 360 "
      @"only takes packages signed that way. The key comes from your console's keyvault "
      @"(KV.bin), read with a tool such as J-Runner. It stays on this device, outside your "
      @"files and backups.";
  page.card = card;
  XeniaConsoleScreenView* screen = self.consoleScreen;
  page.onSelect = ^(NSInteger index) {
    if (index == 0) {
      [self addConsoleKey:^(BOOL __unused installed) {
        [screen reloadTopPage];
      }];
    } else {
      [self removeConsoleKey:^{
        [screen reloadTopPage];
      }];
    }
  };
  page.reload = ^XeniaConsolePage* {
    return [self consoleKeyPage];
  };
  return page;
}

- (void)openNativeConsoleKey {
  xe::ui::IOSProfileService* service = [self service];
  const std::string key = service ? service->ConsoleKeyDescription() : std::string();
  UIAlertController* sheet = [UIAlertController
      alertControllerWithTitle:@"Xbox 360 Console Key"
                       message:key.empty()
                                   ? @"None added. An unmodified Xbox 360 only takes profiles "
                                     @"and saves signed with a console's key: add your "
                                     @"console's KV.bin (decrypted, or with its CPU key). It "
                                     @"stays on this device, outside your files and backups."
                                   : [NSString stringWithFormat:@"Exports are signed with %@.",
                                                                ToNS(key)]
                preferredStyle:UIAlertControllerStyleAlert];
  [sheet addAction:[UIAlertAction actionWithTitle:key.empty() ? @"Add Console Key"
                                                              : @"Replace Console Key"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction* __unused action) {
                                            [self addConsoleKey:^(BOOL __unused installed) {
                                            }];
                                          }]];
  if (!key.empty()) {
    [sheet addAction:[UIAlertAction actionWithTitle:@"Remove Console Key"
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* __unused action) {
                                              [self removeConsoleKey:nil];
                                            }]];
  }
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  [[self topController] presentViewController:sheet animated:YES completion:nil];
}

// ---- Profiles.

- (void)exportProfileForXbox360:(uint64_t)xuid {
  xe::ui::IOSProfileService* service = [self service];
  xe::ui::IOSProfileSummary profile;
  if (!service || !service->GetProfile(xuid, &profile)) {
    return;
  }
  NSString* gamertag = ToNS(profile.gamertag);
  const size_t save_count = service->ListSaves(xuid).size();
  NSArray* buttons = save_count ? @[ @"Profile and Saved Games", @"Profile Only", @"Cancel" ]
                                : @[ @"Export", @"Cancel" ];
  NSString* saves_text =
      save_count ? [NSString stringWithFormat:@" It can take its %zu saved game%@ along, signed "
                                              @"to it.",
                                              save_count, save_count == 1 ? @"" : @"s"]
                 : @"";
  NSString* text = [NSString
      stringWithFormat:@"%@ as a console keeps it, with the gamer picture it came with (never "
                       @"one set here).%@ %@",
                       gamertag, saves_text, kHowToCopy];
  [self askTitle:@"Export for Xbox 360"
              text:text
           buttons:buttons
     defaultButton:0
        completion:^(uint32_t selected) {
          if (selected + 1 >= buttons.count) {
            return;
          }
          const bool include_saves = save_count && selected == 0;
          [self chooseSigning:^(BOOL sign) {
            NSString* path = [NSTemporaryDirectory()
                stringByAppendingPathComponent:
                    [NSString stringWithFormat:@"%@ - Xbox 360 Profile.zip", SafeName(gamertag)]];
            [[NSFileManager defaultManager] removeItemAtPath:path error:nil];
            [self afterBusy:@"Packaging for Xbox 360…"
                        run:^{
                          std::string message;
                          xe::ui::IOSProfileService* s = [self service];
                          const bool ok = s && s->ExportForXbox360(xuid, include_saves, sign,
                                                                   std::string(path.UTF8String),
                                                                   &message);
                          if (!ok) {
                            [self report:@"Export for Xbox 360" text:ToNS(message)];
                            return;
                          }
                          NSString* result = ToNS(message);
                          [self share:path
                                 then:^{
                                   [self notify:result];
                                 }];
                        }];
          }];
        }];
}

- (void)restoreOriginalGamerPicture:(uint64_t)xuid {
  [self askTitle:@"Restore Original Gamer Picture?"
              text:@"The picture the profile came with from the Xbox 360 replaces the one set "
                   @"here (an animated one too)."
           buttons:@[ @"Restore", @"Cancel" ]
     defaultButton:0
        completion:^(uint32_t selected) {
          if (selected != 0) {
            return;
          }
          xe::ui::IOSProfileService* service = [self service];
          const bool ok = service && service->RestoreOriginalGamerPicture(xuid);
          if (self.onProfilesChanged) {
            self.onProfilesChanged();
          }
          if ([self console]) {
            [self.consoleScreen reloadTopPage];
          }
          [self notify:ok ? @"Original gamer picture restored."
                          : @"The original picture couldn't be restored."];
        }];
}

// ---- Saved games.

- (void)exportSaves:(const std::vector<xe::ui::IOSSaveGame>&)saves
           fromXUID:(uint64_t)xuid
               name:(NSString*)name {
  std::vector<xe::ui::IOSSaveGame> held = saves;
  NSString* held_name = [[name copy] autorelease];
  [self chooseProfileTitle:@"Sign to Which Profile?"
                  subtitle:@"The console lets that profile use the save"
                     focus:xuid
                   exclude:0
                completion:^(uint64_t sign_as, NSString* gamertag) {
                  [self chooseSigning:^(BOOL sign) {
                    NSString* path = [NSTemporaryDirectory()
                        stringByAppendingPathComponent:
                            [NSString stringWithFormat:@"%@ - %@ - Xbox 360.zip",
                                                       SafeName(held_name), SafeName(gamertag)]];
                    [[NSFileManager defaultManager] removeItemAtPath:path error:nil];
                    [self afterBusy:@"Packaging for Xbox 360…"
                                run:^{
                                  std::string message;
                                  xe::ui::IOSProfileService* s = [self service];
                                  const bool ok =
                                      s && s->ExportSaves(xuid, held, sign_as, sign,
                                                          std::string(path.UTF8String), &message);
                                  if (!ok) {
                                    [self report:@"Export for Xbox 360" text:ToNS(message)];
                                    return;
                                  }
                                  NSString* result = ToNS(message);
                                  [self share:path
                                         then:^{
                                           [self notify:result];
                                         }];
                                }];
                  }];
                }];
}

- (void)importSavesForXUID:(uint64_t)xuid changed:(void (^)(void))changed {
  void (^on_changed)(void) = [[changed copy] autorelease];
  [self pickDocument:^(NSURL* url) {
    NSURL* picked = [[url retain] autorelease];
    [self afterBusy:@"Reading saves…"
                run:^{
                  xe::ui::IOSProfileService* service = [self service];
                  if (!service) {
                    return;
                  }
                  std::string message;
                  const std::vector<xe::ui::IOSSavePackage> packages =
                      service->InspectSavePackages(std::string(picked.path.UTF8String), &message);
                  [[NSFileManager defaultManager] removeItemAtURL:picked error:nil];
                  if (packages.empty()) {
                    [self report:@"Import Saves" text:ToNS(message)];
                    return;
                  }
                  NSString* found_note = ToNS(message);
                  // The profile the console saved them for, when it's here.
                  uint64_t focus = xuid;
                  for (const auto& profile : [self profiles]) {
                    if (profile.xuid == packages.front().profile_id) {
                      focus = profile.xuid;
                    }
                  }
                  NSString* subtitle = [NSString
                      stringWithFormat:@"%zu saved game%@ found. They're signed to the profile "
                                       @"you choose.",
                                       packages.size(), packages.size() == 1 ? @"" : @"s"];
                  [self chooseProfileTitle:@"Import to Which Profile?"
                                  subtitle:subtitle
                                     focus:focus
                                   exclude:0
                                completion:^(uint64_t target, NSString* __unused gamertag) {
                                  [self importPackages:packages
                                                  into:target
                                                  note:found_note
                                               changed:on_changed];
                                }];
                }];
  }];
}

- (void)importPackages:(const std::vector<xe::ui::IOSSavePackage>&)packages
                  into:(uint64_t)target
                  note:(NSString*)note
               changed:(void (^)(void))changed {
  xe::ui::IOSProfileService* service = [self service];
  if (!service) {
    return;
  }
  std::vector<xe::ui::IOSSavePackage> held = packages;
  void (^on_changed)(void) = [[changed copy] autorelease];
  NSString* held_note = [[note copy] autorelease];
  size_t conflicts = 0;
  for (const auto& existing : service->ListSaves(target)) {
    for (const auto& package : packages) {
      conflicts += existing.title_id == package.title_id &&
                   existing.file_name == package.file_name;
    }
  }
  void (^run)(BOOL) = ^(BOOL replace) {
    [self afterBusy:@"Importing saves…"
                run:^{
                  std::string message;
                  xe::ui::IOSProfileService* s = [self service];
                  if (s) {
                    s->ImportSavePackages(held, target, replace, &message);
                  }
                  if (on_changed) {
                    on_changed();
                  }
                  NSString* text = ToNS(message);
                  if (held_note.length) {
                    text = [text stringByAppendingFormat:@" %@", held_note];
                  }
                  [self report:@"Import Saves" text:text];
                }];
  };
  if (!conflicts) {
    run(NO);
    return;
  }
  void (^held_run)(BOOL) = [[run copy] autorelease];
  [self askTitle:@"Replace Saves?"
              text:[NSString stringWithFormat:@"%zu of these save%@ already on that profile. "
                                              @"Replace %@ with the imported one%@?",
                                              conflicts, conflicts == 1 ? @" is" : @"s are",
                                              conflicts == 1 ? @"it" : @"them",
                                              conflicts == 1 ? @"" : @"s"]
           buttons:@[ @"Replace", @"Keep Mine", @"Cancel" ]
     defaultButton:1
        completion:^(uint32_t selected) {
          if (selected < 2) {
            held_run(selected == 0);
          }
        }];
}

- (void)copySave:(const xe::ui::IOSSaveGame&)save
            from:(uint64_t)xuid
            move:(BOOL)move
         changed:(void (^)(void))changed {
  xe::ui::IOSSaveGame held = save;
  void (^on_changed)(void) = [[changed copy] autorelease];
  [self chooseProfileTitle:move ? @"Move to Which Profile?" : @"Copy to Which Profile?"
                  subtitle:ToNS(save.display_name)
                     focus:0
                   exclude:xuid
                completion:^(uint64_t target, NSString* __unused gamertag) {
                  void (^run)(void) = ^{
                    std::string message;
                    xe::ui::IOSProfileService* s = [self service];
                    const bool ok = s && s->CopySave(xuid, held, target, move, &message);
                    if (ok && on_changed) {
                      on_changed();
                    }
                    [self notify:ToNS(message)];
                  };
                  void (^held_run)(void) = [[run copy] autorelease];
                  xe::ui::IOSProfileService* service = [self service];
                  bool exists = false;
                  if (service) {
                    for (const auto& existing : service->ListSaves(target)) {
                      exists |= existing.title_id == held.title_id &&
                                existing.file_name == held.file_name;
                    }
                  }
                  if (!exists) {
                    held_run();
                    return;
                  }
                  [self askTitle:@"Replace Save?"
                              text:@"That profile already has this save. Replace it?"
                           buttons:@[ @"Replace", @"Cancel" ]
                     defaultButton:1
                        completion:^(uint32_t selected) {
                          if (selected == 0) {
                            held_run();
                          }
                        }];
                }];
}

- (void)deleteSave:(const xe::ui::IOSSaveGame&)save
              from:(uint64_t)xuid
           changed:(void (^)(void))changed {
  xe::ui::IOSSaveGame held = save;
  void (^on_changed)(void) = [[changed copy] autorelease];
  [self askTitle:@"Delete Save?"
              text:[NSString stringWithFormat:@"%@ (%@) will be deleted.",
                                              ToNS(save.display_name), GameName(save)]
           buttons:@[ @"Delete", @"Cancel" ]
     defaultButton:1
        completion:^(uint32_t selected) {
          if (selected != 0) {
            return;
          }
          xe::ui::IOSProfileService* s = [self service];
          const bool ok = s && s->DeleteSave(xuid, held);
          if (ok && on_changed) {
            on_changed();
          }
          [self notify:ok ? @"Save deleted." : @"The save couldn't be deleted."];
        }];
}

- (void)openSaveActionsForXUID:(uint64_t)xuid
                          save:(const xe::ui::IOSSaveGame&)save
                    sourceView:(UIView*)source_view
                       changed:(void (^)(void))changed {
  xe::ui::IOSSaveGame held = save;
  void (^on_changed)(void) = [[changed copy] autorelease];
  UIAlertController* sheet = [UIAlertController
      alertControllerWithTitle:ToNS(save.display_name)
                       message:[NSString stringWithFormat:@"%@ · %@ · %@", GameName(save),
                                                          SizeText(save.size),
                                                          DateText(save.modified)]
                preferredStyle:UIAlertControllerStyleActionSheet];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Export for Xbox 360"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction* __unused action) {
                                            [self exportSaves:std::vector<xe::ui::IOSSaveGame>(1, held)
                                                     fromXUID:xuid
                                                         name:ToNS(held.display_name)];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Copy to Another Profile"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction* __unused action) {
                                            [self copySave:held
                                                      from:xuid
                                                      move:NO
                                                   changed:on_changed];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Move to Another Profile"
                                            style:UIAlertActionStyleDefault
                                          handler:^(UIAlertAction* __unused action) {
                                            [self copySave:held
                                                      from:xuid
                                                      move:YES
                                                   changed:on_changed];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Delete"
                                            style:UIAlertActionStyleDestructive
                                          handler:^(UIAlertAction* __unused action) {
                                            [self deleteSave:held from:xuid changed:on_changed];
                                          }]];
  [sheet addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                            style:UIAlertActionStyleCancel
                                          handler:nil]];
  if (sheet.popoverPresentationController) {
    sheet.popoverPresentationController.sourceView = source_view;
    sheet.popoverPresentationController.sourceRect = source_view.bounds;
  }
  [[self topController] presentViewController:sheet animated:YES completion:nil];
}

- (UIViewController*)nativeSavesControllerForXUID:(uint64_t)xuid {
  return [[[XeniaSavesTableViewController alloc] initWithTransfer:self xuid:xuid] autorelease];
}

// ---- The Console theme's pages.

- (XeniaConsolePage*)consoleSaveActionsPageForXUID:(uint64_t)xuid
                                              save:(const xe::ui::IOSSaveGame&)save {
  xe::ui::IOSSaveGame held = save;
  XeniaConsoleScreenView* screen = self.consoleScreen;
  // After a move or a delete the save is gone: back to the list.
  void (^gone)(void) = ^{
    [screen popPage];
  };
  NSArray<XeniaConsoleRow*>* rows = @[
    [XeniaConsoleRow rowWithTitle:@"Export for Xbox 360"
                         subtitle:@"A console package, signed to the profile you choose"],
    [XeniaConsoleRow rowWithTitle:@"Copy to Another Profile" subtitle:@"Keeps this one"],
    [XeniaConsoleRow rowWithTitle:@"Move to Another Profile" subtitle:@"Takes it off this one"],
    [XeniaConsoleRow rowWithTitle:@"Delete Save" subtitle:@"From this profile"],
  ];
  XeniaConsolePage* page = [[[XeniaConsolePage alloc] init] autorelease];
  page.title = ToNS(save.display_name);
  page.subtitle = GameName(save);
  page.rows = rows;
  page.selectLabel = @"Select";
  page.backLabel = @"Back";
  XeniaConsoleCard* card = [[[XeniaConsoleCard alloc] init] autorelease];
  card.image = ImageFromBytes(save.thumbnail);
  card.initials = @"▤";
  card.tileRGB = 0x3A3F47;
  card.title = ToNS(save.display_name);
  card.subtitle = GameName(save);
  card.body = [NSString stringWithFormat:@"%@\n%@\nFile: %@\nTitle ID: %08X",
                                         SizeText(save.size), DateText(save.modified),
                                         ToNS(save.file_name), save.title_id];
  page.card = card;
  page.onSelect = ^(NSInteger index) {
    switch (index) {
      case 0:
        [self exportSaves:std::vector<xe::ui::IOSSaveGame>(1, held) fromXUID:xuid name:ToNS(held.display_name)];
        break;
      case 1:
        [self copySave:held from:xuid move:NO changed:nil];
        break;
      case 2:
        [self copySave:held from:xuid move:YES changed:gone];
        break;
      case 3:
        [self deleteSave:held from:xuid changed:gone];
        break;
    }
  };
  return page;
}

- (XeniaConsolePage*)consoleSavesPageForXUID:(uint64_t)xuid {
  xe::ui::IOSProfileService* service = [self service];
  xe::ui::IOSProfileSummary profile;
  if (service) {
    service->GetProfile(xuid, &profile);
  }
  const std::vector<xe::ui::IOSSaveGame> saves =
      service ? service->ListSaves(xuid) : std::vector<xe::ui::IOSSaveGame>();
  NSMutableArray<XeniaConsoleRow*>* rows = [NSMutableArray array];
  // Row index -> save index; -1 for Import, -2 for a header.
  std::vector<int> row_save;
  XeniaConsoleRow* import = [XeniaConsoleRow
      rowWithTitle:@"Import Saves"
          subtitle:@"From an Xbox 360: a save package, a folder or a zip of a Content folder"];
  import.initials = @"↓";
  import.tileRGB = 0x3A3F47;
  [rows addObject:import];
  row_save.push_back(-1);
  uint32_t last_title = 0;
  for (size_t i = 0; i < saves.size(); ++i) {
    const auto& save = saves[i];
    if (i == 0 || save.title_id != last_title) {
      [rows addObject:[XeniaConsoleRow headerWithTitle:GameName(save)]];
      row_save.push_back(-2);
      last_title = save.title_id;
    }
    XeniaConsoleRow* row = [XeniaConsoleRow
        rowWithTitle:ToNS(save.display_name)
            subtitle:[NSString stringWithFormat:@"%@ · %@", SizeText(save.size),
                                                DateText(save.modified)]];
    row.image = ImageFromBytes(save.thumbnail);
    row.initials = @"▤";
    row.tileRGB = 0x3A3F47;
    [rows addObject:row];
    row_save.push_back(int(i));
  }

  XeniaConsolePage* page = [[[XeniaConsolePage alloc] init] autorelease];
  page.title = @"Saved Games";
  page.subtitle = saves.empty()
                      ? [NSString stringWithFormat:@"%@ has no saved games yet",
                                                   ToNS(profile.gamertag)]
                      : [NSString stringWithFormat:@"%@ · %zu saved game%@",
                                                   ToNS(profile.gamertag), saves.size(),
                                                   saves.size() == 1 ? @"" : @"s"];
  page.rows = rows;
  page.focus = saves.empty() ? 0 : 2;
  page.selectLabel = @"Select";
  page.xLabel = saves.empty() ? nil : @"Export All";
  page.backLabel = @"Back";
  XeniaConsoleScreenView* screen = self.consoleScreen;
  void (^reload)(void) = ^{
    [screen reloadTopPage];
  };
  page.onSelect = ^(NSInteger index) {
    if (index < 0 || index >= NSInteger(row_save.size())) {
      return;
    }
    const int save_index = row_save[size_t(index)];
    if (save_index == -1) {
      [self importSavesForXUID:xuid changed:reload];
    } else if (save_index >= 0) {
      [screen pushPage:[self consoleSaveActionsPageForXUID:xuid save:saves[size_t(save_index)]]];
    }
  };
  if (!saves.empty()) {
    page.onX = ^(NSInteger __unused index) {
      [self exportSaves:saves fromXUID:xuid name:@"Saved Games"];
    };
  }
  page.reload = ^XeniaConsolePage* {
    return [self consoleSavesPageForXUID:xuid];
  };
  return page;
}

@end
