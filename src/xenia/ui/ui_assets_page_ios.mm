/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Compiled under MRC (manual reference counting), like the rest of the iOS
// app.

#import "xenia/ui/ui_assets_page_ios.h"

#import <AVFoundation/AVFoundation.h>
#import <PhotosUI/PhotosUI.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <algorithm>
#include <string>
#include <vector>

#include "xenia/ui/boot_video_ios.h"
#include "xenia/ui/media_editor_ios.h"
#include "xenia/ui/ui_assets_ios.h"
#include "xenia/ui/ui_sounds_ios.h"

namespace {

using xe::ui::ios::UIAsset;
using xe::ui::ios::UIAssetFolder;

NSString* ToNS(const std::string& text) {
  return [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

void ShowAlert(UIViewController* host, NSString* title, NSString* message) {
  UIAlertController* alert =
      [UIAlertController alertControllerWithTitle:title
                                          message:message
                                   preferredStyle:UIAlertControllerStyleAlert];
  [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                            style:UIAlertActionStyleDefault
                                          handler:nil]];
  [host presentViewController:alert animated:YES completion:nil];
}

// A copy of a picked Photos item in the temporary folder: a GIF as it is, a
// video as it is, else the still as a JPEG. Called on the main queue; nil if
// it can't be read.
void LoadPickedFile(NSItemProvider* provider, void (^done)(NSString* path)) {
  void (^held)(NSString*) = [[done copy] autorelease];
  void (^finish)(NSString*) = ^(NSString* path) {
    [path retain];
    dispatch_async(dispatch_get_main_queue(), ^{
      held(path);
      [path release];
    });
  };
  NSString* (^temporary)(NSString*) = ^NSString*(NSString* extension) {
    return [NSTemporaryDirectory()
        stringByAppendingPathComponent:[NSString stringWithFormat:@"picked-%@.%@",
                                                                  [NSUUID UUID].UUIDString,
                                                                  extension]];
  };
  if (!provider) {
    finish(nil);
    return;
  }
  if ([provider hasItemConformingToTypeIdentifier:UTTypeGIF.identifier]) {
    [provider loadDataRepresentationForTypeIdentifier:UTTypeGIF.identifier
                                    completionHandler:^(NSData* data, NSError* __unused error) {
                                      NSString* path = temporary(@"gif");
                                      finish(data && [data writeToFile:path atomically:YES]
                                                 ? path
                                                 : nil);
                                    }];
    return;
  }
  if ([provider hasItemConformingToTypeIdentifier:UTTypeMovie.identifier]) {
    [provider loadFileRepresentationForTypeIdentifier:UTTypeMovie.identifier
                                    completionHandler:^(NSURL* url, NSError* __unused error) {
                                      // The file is gone once this returns.
                                      NSString* path = nil;
                                      if (url) {
                                        path = temporary(url.pathExtension.length
                                                             ? url.pathExtension.lowercaseString
                                                             : @"mov");
                                        if (![[NSFileManager defaultManager]
                                                copyItemAtPath:url.path
                                                        toPath:path
                                                         error:nil]) {
                                          path = nil;
                                        }
                                      }
                                      finish(path);
                                    }];
    return;
  }
  if ([provider canLoadObjectOfClass:[UIImage class]]) {
    [provider loadObjectOfClass:[UIImage class]
              completionHandler:^(id<NSItemProviderReading> object, NSError* __unused error) {
                UIImage* image =
                    [(NSObject*)object isKindOfClass:[UIImage class]] ? (UIImage*)object : nil;
                NSData* data = image ? UIImageJPEGRepresentation(image, 0.95) : nil;
                NSString* path = temporary(@"jpg");
                finish(data && [data writeToFile:path atomically:YES] ? path : nil);
              }];
    return;
  }
  finish(nil);
}

// The file name a picked copy should keep: Photos gives it a made-up one.
NSString* KeptName(NSString* path, NSString* suggested) {
  if (!suggested.length) {
    return path.lastPathComponent;
  }
  NSString* clean = [[suggested componentsSeparatedByCharactersInSet:
                                    [NSCharacterSet characterSetWithCharactersInString:@"/:"]]
      componentsJoinedByString:@"-"];
  return [clean stringByAppendingPathExtension:path.pathExtension];
}

}  // namespace

// ---------------------------------------------------------------------------
// One folder.
// ---------------------------------------------------------------------------
@interface XeniaUIAssetFolderViewController () <UIDocumentPickerDelegate,
                                                PHPickerViewControllerDelegate>
@end

@implementation XeniaUIAssetFolderViewController {
  UIAssetFolder folder_;
  std::vector<UIAsset> assets_;
  AVAudioPlayer* preview_player_;
}

- (instancetype)initWithFolder:(int)folder {
  if ((self = [super initWithStyle:UITableViewStyleInsetGrouped])) {
    folder_ = UIAssetFolder(std::clamp(folder, 0, int(UIAssetFolder::kCount) - 1));
    const BOOL background = xe::ui::ios::IsBackgroundFolder(folder_);
    self.title = [NSString
        stringWithFormat:@"%@ %@", ToNS(xe::ui::ios::UIAssetFolderTitle(folder_)),
                         background ? @"Backgrounds"
                         : xe::ui::ios::IsBootFolder(folder_) ? @"Boot Animations"
                         : folder_ == UIAssetFolder::kAchievementSounds ? @"Sounds"
                                                                       : @"Sound"];
  }
  return self;
}

- (void)dealloc {
  [preview_player_ stop];
  [preview_player_ release];
  [_onChange release];
  [super dealloc];
}

- (BOOL)isBoot {
  return xe::ui::ios::IsBootFolder(folder_);
}

- (BOOL)isBackground {
  return xe::ui::ios::IsBackgroundFolder(folder_);
}

- (void)viewWillAppear:(BOOL)animated {
  [super viewWillAppear:animated];
  [self reload];
}

- (void)reload {
  xe::ui::ios::ReloadUIAssets();
  assets_ = xe::ui::ios::ListUIAssets(folder_);
  [self.tableView reloadData];
}

- (void)changed {
  [self reload];
  void (^handler)(void) = [[_onChange retain] autorelease];
  if (handler) {
    handler();
  }
}

- (NSInteger)numberOfSectionsInTableView:(UITableView* __unused)tableView {
  return 2;
}

- (NSInteger)tableView:(UITableView* __unused)tableView numberOfRowsInSection:(NSInteger)section {
  if (section == 0) {
    return ([self isBackground] || [self isBoot]) ? 2 : 1;
  }
  return NSInteger(assets_.size());
}

- (NSString*)tableView:(UITableView* __unused)tableView
    titleForHeaderInSection:(NSInteger)section {
  return section == 1 ? @"In the Folder" : nil;
}

- (NSString*)tableView:(UITableView* __unused)tableView
    titleForFooterInSection:(NSInteger)section {
  if (section != 1) {
    return nil;
  }
  NSString* where = [NSString
      stringWithFormat:@"Kept in Files > XeniOS > ui > %@.",
                       [ToNS(xe::ui::ios::UIAssetFolderPathName(folder_))
                           stringByReplacingOccurrencesOfString:@"/"
                                                     withString:@" > "]];
  if ([self isBoot]) {
    return [where stringByAppendingString:
                      @" Tap to tick a video; with several, one plays at random. ⓘ plays it. "
                      @"Swipe to delete. None ticked: no boot animation."];
  }
  if ([self isBackground]) {
    return [where stringByAppendingString:
                      @" Tap to tick a background; several make a slideshow, in the order "
                      @"ticked. ⓘ frames it. Swipe to delete. Images, GIFs and videos."];
  }
  return [where stringByAppendingString:
                    @" Tap to tick a sound; several take turns (Sound Order, in UI & Theme). "
                    @"ⓘ plays it. Swipe to delete. None ticked: silent."];
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
  UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"asset"];
  if (!cell) {
    cell = [[[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                   reuseIdentifier:@"asset"] autorelease];
    cell.detailTextLabel.textColor = [UIColor secondaryLabelColor];
    cell.detailTextLabel.numberOfLines = 2;
  }
  cell.textLabel.textColor = [UIColor labelColor];
  cell.detailTextLabel.text = nil;
  cell.accessoryType = UITableViewCellAccessoryNone;
  if (indexPath.section == 0) {
    cell.textLabel.text = indexPath.row == 0 ? @"Import from Files…" : @"Import from Photos…";
    cell.textLabel.textColor = self.view.tintColor;
    return cell;
  }
  const UIAsset& asset = assets_[size_t(indexPath.row)];
  cell.textLabel.text =
      !asset.builtin ? ToNS(asset.name)
      : [self isBoot] ? @"Built-in boot animation"
                      : @"Built-in Xbox-style art";
  NSString* detail = asset.builtin && [self isBackground] ? @"By AutisticDirtVeggie" : nil;
  if ([self isBackground]) {
    const xe::ui::ios::UIAssetFraming framing =
        xe::ui::ios::GetUIAssetFraming(folder_, asset.name);
    NSString* how = framing.fit ? @"Whole image"
                    : (!framing.vertical.empty() || !framing.wide.empty()) ? @"Framed"
                                                                           : @"Fills the screen";
    if (xe::ui::ios::IsUIVideoFile(asset.path)) {
      how = framing.end > framing.start
                ? [how stringByAppendingFormat:@" · video, %.1f–%.1f s", framing.start,
                                               framing.end]
                : [how stringByAppendingString:@" · video"];
    }
    detail = detail ? [NSString stringWithFormat:@"%@ · %@", detail, how] : how;
  }
  cell.detailTextLabel.text = detail;
  cell.accessoryType = asset.selected ? UITableViewCellAccessoryCheckmark
                                      : UITableViewCellAccessoryDetailButton;
  if (asset.selected) {
    // The checkmark and the info button can't both be accessories.
    UIButton* info = [UIButton buttonWithType:UIButtonTypeDetailDisclosure];
    info.tag = indexPath.row;
    [info addTarget:self
                  action:@selector(infoTapped:)
        forControlEvents:UIControlEventTouchUpInside];
    UIImageView* check = [[[UIImageView alloc]
        initWithImage:[UIImage systemImageNamed:@"checkmark"]] autorelease];
    UIStackView* stack =
        [[[UIStackView alloc] initWithArrangedSubviews:@[ check, info ]] autorelease];
    stack.spacing = 12;
    stack.alignment = UIStackViewAlignmentCenter;
    stack.frame = CGRectMake(0, 0, 60, 32);
    cell.accessoryView = stack;
  } else {
    cell.accessoryView = nil;
  }
  return cell;
}

- (void)infoTapped:(UIButton*)sender {
  [self previewAssetAtIndex:sender.tag];
}

- (void)tableView:(UITableView* __unused)tableView
    accessoryButtonTappedForRowWithIndexPath:(NSIndexPath*)indexPath {
  if (indexPath.section == 1) {
    [self previewAssetAtIndex:indexPath.row];
  }
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
  [tableView deselectRowAtIndexPath:indexPath animated:YES];
  if (indexPath.section == 0) {
    if (indexPath.row == 0) {
      [self importFromFiles];
    } else {
      [self importFromPhotos];
    }
    return;
  }
  // Ticking keeps the order things were ticked in.
  const UIAsset& asset = assets_[size_t(indexPath.row)];
  std::vector<std::string> chosen;
  for (const UIAsset& selected : xe::ui::ios::SelectedUIAssets(folder_)) {
    chosen.push_back(selected.name);
  }
  auto it = std::find(chosen.begin(), chosen.end(), asset.name);
  if (it != chosen.end()) {
    chosen.erase(it);
  } else {
    chosen.push_back(asset.name);
  }
  xe::ui::ios::SetSelectedUIAssets(folder_, chosen);
  [self changed];
}

- (BOOL)tableView:(UITableView* __unused)tableView canEditRowAtIndexPath:(NSIndexPath*)indexPath {
  return indexPath.section == 1 && !assets_[size_t(indexPath.row)].builtin;
}

- (void)tableView:(UITableView* __unused)tableView
    commitEditingStyle:(UITableViewCellEditingStyle)style
     forRowAtIndexPath:(NSIndexPath*)indexPath {
  if (style != UITableViewCellEditingStyleDelete || indexPath.section != 1) {
    return;
  }
  xe::ui::ios::DeleteUIAsset(folder_, assets_[size_t(indexPath.row)].name);
  [self changed];
}

// ---- Preview: a sound plays; a background opens the framing editor.

- (void)previewAssetAtIndex:(NSInteger)index {
  if (index < 0 || size_t(index) >= assets_.size()) {
    return;
  }
  const UIAsset asset = assets_[size_t(index)];
  if ([self isBackground]) {
    [self frameAsset:asset];
    return;
  }
  if ([self isBoot]) {
    UIView* host = self.navigationController.view ?: self.view;
    XeniaPlayBootVideo(host, [NSURL fileURLWithPath:ToNS(asset.path.string())], NO, nil);
    return;
  }
  [preview_player_ stop];
  [preview_player_ release];
  preview_player_ = [[AVAudioPlayer alloc]
      initWithContentsOfURL:[NSURL fileURLWithPath:ToNS(asset.path.string())]
                      error:nil];
  if (![preview_player_ play]) {
    ShowAlert(self, ToNS(asset.name), @"This file can't be played.");
  }
}

- (void)frameAsset:(const UIAsset&)asset {
  if (self.presentedViewController) {
    return;
  }
  NSString* path = ToNS(asset.path.string());
  const BOOL video = xe::ui::ios::IsUIVideoFile(asset.path);
  UIImage* image = nil;
  if (!video) {
    image = [path.pathExtension.lowercaseString isEqualToString:@"gif"]
                ? XeniaImageFromData([NSData dataWithContentsOfFile:path])
                : [UIImage imageWithContentsOfFile:path];
    if (!image) {
      ShowAlert(self, ToNS(asset.name), @"This image can't be read.");
      return;
    }
  }
  const xe::ui::ios::UIAssetFraming framing = xe::ui::ios::GetUIAssetFraming(folder_, asset.name);
  // The screen's shape, upright and wide.
  const CGSize screen = self.view.window ? self.view.window.bounds.size : self.view.bounds.size;
  const CGFloat long_side = std::max(screen.width, screen.height);
  const CGFloat short_side = std::max<CGFloat>(std::min(screen.width, screen.height), 1);
  XeniaCropTarget* upright =
      [XeniaCropTarget targetWithTitle:@"Upright"
                                aspect:short_side / long_side
                                  rect:XeniaCropFromString(ToNS(framing.vertical))];
  XeniaCropTarget* wide = [XeniaCropTarget targetWithTitle:@"Wide"
                                                    aspect:long_side / short_side
                                                      rect:XeniaCropFromString(ToNS(framing.wide))];
  NSArray<XeniaCropTarget*>* targets;
  switch (folder_) {
    case UIAssetFolder::kBgCardsVertical:
    case UIAssetFolder::kBgShelfVertical:
      targets = @[ upright ];
      break;
    case UIAssetFolder::kBgCardsHorizontal:
    case UIAssetFolder::kBgShelfHorizontal:
      targets = @[ wide ];
      break;
    default:
      targets = @[ upright, wide ];
      break;
  }
  XeniaMediaEditorViewController* editor = [[[XeniaMediaEditorViewController alloc]
      initWithImage:image
           videoURL:video ? [NSURL fileURLWithPath:path] : nil
            targets:targets
              title:asset.builtin ? @"Built-in Art" : ToNS(asset.name)] autorelease];
  editor.offersFit = YES;
  editor.maxDuration = 30;
  if (video) {
    editor.trimStart = framing.start;
    editor.trimEnd = framing.end;
  }
  editor.message = video ? @"Frame it: drag and pinch. The trimmed part loops, muted."
                         : @"Frame it: drag and pinch. Whole Image shows all of it.";
  const UIAssetFolder folder = folder_;
  const std::string name = asset.name;
  editor.completion = ^(BOOL fit, NSArray<XeniaCropTarget*>* framed, double start, double end) {
    xe::ui::ios::UIAssetFraming result;
    result.fit = fit;
    if (!fit) {
      for (XeniaCropTarget* target in framed) {
        if (!CGRectIsNull(target.rect)) {
          (target.aspect < 1 ? result.vertical : result.wide) =
              [XeniaStringFromCrop(target.rect) UTF8String];
        }
      }
    }
    if (video && end > start) {
      result.start = start;
      result.end = end;
    }
    xe::ui::ios::SetUIAssetFraming(folder, name, result);
    [self changed];
  };
  [self presentViewController:editor animated:YES completion:nil];
}

// ---- Import.

- (void)importFromFiles {
  NSArray<UTType*>* types = [self isBackground] ? @[ UTTypeImage, UTTypeMovie ]
                            : [self isBoot]       ? @[ UTTypeMovie ]
                                                  : @[ UTTypeAudio ];
  UIDocumentPickerViewController* picker =
      [[[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types
                                                                   asCopy:YES] autorelease];
  picker.delegate = self;
  picker.allowsMultipleSelection = YES;
  picker.shouldShowFileExtensions = YES;
  [self presentViewController:picker animated:YES completion:nil];
}

- (void)importFromPhotos {
  PHPickerConfiguration* configuration = [[[PHPickerConfiguration alloc] init] autorelease];
  configuration.filter = [PHPickerFilter
      anyFilterMatchingSubfilters:[self isBoot] ? @[ [PHPickerFilter videosFilter] ]
                                                : @[ [PHPickerFilter imagesFilter],
                                                     [PHPickerFilter videosFilter] ]];
  // GIFs and videos as they are.
  configuration.preferredAssetRepresentationMode =
      PHPickerConfigurationAssetRepresentationModeCurrent;
  configuration.selectionLimit = 1;
  PHPickerViewController* picker =
      [[[PHPickerViewController alloc] initWithConfiguration:configuration] autorelease];
  picker.delegate = self;
  [self presentViewController:picker animated:YES completion:nil];
}

// Copies the file in and ticks it (alone when |only|, else after the
// others); a background is then framed when |frame|.
- (void)importPath:(NSString*)path
          keptName:(NSString*)kept_name
              only:(BOOL)only
             frame:(BOOL)frame {
  NSString* source = path;
  NSString* renamed = nil;
  if (kept_name.length && ![kept_name isEqualToString:path.lastPathComponent]) {
    renamed = [[path stringByDeletingLastPathComponent] stringByAppendingPathComponent:kept_name];
    [[NSFileManager defaultManager] removeItemAtPath:renamed error:nil];
    if ([[NSFileManager defaultManager] moveItemAtPath:path toPath:renamed error:nil]) {
      source = renamed;
    }
  }
  std::string name, error;
  const bool ok = xe::ui::ios::ImportUIAsset(folder_, std::filesystem::path([source UTF8String]),
                                             only, &name, &error);
  if ([source rangeOfString:@"/tmp/"].location != NSNotFound) {
    [[NSFileManager defaultManager] removeItemAtPath:source error:nil];
  }
  [self changed];
  if (!ok) {
    ShowAlert(self, source.lastPathComponent, ToNS(error));
    return;
  }
  if (!frame) {
    return;
  }
  // Once the picker has gone away.
  NSString* held_name = ToNS(name);
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(0.5 * NSEC_PER_SEC)),
                 dispatch_get_main_queue(), ^{
                   const std::string wanted([held_name UTF8String]);
                   for (size_t i = 0; i < assets_.size(); ++i) {
                     if (assets_[i].name == wanted) {
                       [self previewAssetAtIndex:NSInteger(i)];
                       break;
                     }
                   }
                 });
}

- (void)documentPicker:(UIDocumentPickerViewController* __unused)controller
    didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
  // The picker's copies (asCopy). The first is ticked alone, the others
  // after it; a background is framed when it's the only one.
  const BOOL frame = [self isBackground] && urls.count == 1;
  BOOL first = YES;
  for (NSURL* url in urls) {
    [self importPath:url.path keptName:nil only:first frame:frame];
    first = NO;
  }
}

- (void)picker:(PHPickerViewController*)picker didFinishPicking:(NSArray<PHPickerResult*>*)results {
  [picker dismissViewControllerAnimated:YES completion:nil];
  NSItemProvider* provider = results.firstObject.itemProvider;
  if (!provider) {
    return;
  }
  NSString* suggested = [[provider.suggestedName copy] autorelease];
  LoadPickedFile(provider, ^(NSString* path) {
    if (!path) {
      ShowAlert(self, @"Photos", @"The photo or video could not be read.");
      return;
    }
    [self importPath:path keptName:KeptName(path, suggested) only:YES frame:YES];
  });
}

@end

// ---------------------------------------------------------------------------
// Packs.
// ---------------------------------------------------------------------------
@interface XeniaUIPacksViewController () <UIDocumentPickerDelegate>
@end

@implementation XeniaUIPacksViewController {
  std::vector<std::string> packs_;
}

- (instancetype)init {
  if ((self = [super initWithStyle:UITableViewStyleInsetGrouped])) {
    self.title = @"Packs";
  }
  return self;
}

- (void)dealloc {
  [_onChange release];
  [super dealloc];
}

- (void)viewWillAppear:(BOOL)animated {
  [super viewWillAppear:animated];
  [self reload];
}

- (void)reload {
  packs_ = xe::ui::ios::ListUIPacks();
  [self.tableView reloadData];
}

- (void)changed {
  [self reload];
  void (^handler)(void) = [[_onChange retain] autorelease];
  if (handler) {
    handler();
  }
}

- (NSInteger)numberOfSectionsInTableView:(UITableView* __unused)tableView {
  return 2;
}

- (NSInteger)tableView:(UITableView* __unused)tableView numberOfRowsInSection:(NSInteger)section {
  return section == 0 ? 2 : NSInteger(packs_.size());
}

- (NSString*)tableView:(UITableView* __unused)tableView
    titleForHeaderInSection:(NSInteger)section {
  return section == 1 ? @"Imported Packs" : nil;
}

- (NSString*)tableView:(UITableView* __unused)tableView
    titleForFooterInSection:(NSInteger)section {
  if (section == 0) {
    return @"A pack is a .zip (or a folder) laid out like Files > XeniOS > ui: any of the "
           @"bg_ folders, sounds/…_sound folders and boot_ folders, and a .toml of its choices. Importing "
           @"adds its files to the folders without changing what's chosen.";
  }
  return packs_.empty() ? @"No packs imported yet."
                        : @"Tap a pack to use its choices for the folders it covers. "
                          @"Swipe to forget a pack (its files stay in the folders).";
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
  UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"pack"];
  if (!cell) {
    cell = [[[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                   reuseIdentifier:@"pack"] autorelease];
    cell.detailTextLabel.textColor = [UIColor secondaryLabelColor];
  }
  if (indexPath.section == 0) {
    cell.textLabel.text = indexPath.row == 0 ? @"Import Pack…" : @"Export Pack…";
    cell.textLabel.textColor = self.view.tintColor;
    cell.detailTextLabel.text =
        indexPath.row == 0 ? nil : @"The chosen backgrounds and sounds, as a .zip to share";
    return cell;
  }
  const std::string& name = packs_[size_t(indexPath.row)];
  cell.textLabel.text = ToNS(name);
  cell.textLabel.textColor = [UIColor labelColor];
  cell.detailTextLabel.text = ToNS(xe::ui::ios::DescribeUIPack(name));
  return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
  [tableView deselectRowAtIndexPath:indexPath animated:YES];
  if (indexPath.section == 0) {
    if (indexPath.row == 0) {
      UIDocumentPickerViewController* picker = [[[UIDocumentPickerViewController alloc]
          initForOpeningContentTypes:@[ UTTypeZIP, UTTypeFolder ]
                              asCopy:NO] autorelease];
      picker.delegate = self;
      picker.allowsMultipleSelection = NO;
      [self presentViewController:picker animated:YES completion:nil];
    } else {
      [self askExportName];
    }
    return;
  }
  const std::string name = packs_[size_t(indexPath.row)];
  UIAlertController* confirm = [UIAlertController
      alertControllerWithTitle:[NSString stringWithFormat:@"Use %@?", ToNS(name)]
                       message:@"Its choices replace the current ones for the folders it "
                               @"covers. Nothing is deleted."
                preferredStyle:UIAlertControllerStyleAlert];
  [confirm addAction:[UIAlertAction actionWithTitle:@"Use Pack"
                                              style:UIAlertActionStyleDefault
                                            handler:^(__unused UIAlertAction* action) {
                                              std::string error;
                                              if (!xe::ui::ios::ApplyUIPack(name, &error)) {
                                                ShowAlert(self, ToNS(name), ToNS(error));
                                              }
                                              [self changed];
                                            }]];
  [confirm addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
  [self presentViewController:confirm animated:YES completion:nil];
}

- (BOOL)tableView:(UITableView* __unused)tableView canEditRowAtIndexPath:(NSIndexPath*)indexPath {
  return indexPath.section == 1;
}

- (void)tableView:(UITableView* __unused)tableView
    commitEditingStyle:(UITableViewCellEditingStyle)style
     forRowAtIndexPath:(NSIndexPath*)indexPath {
  if (style == UITableViewCellEditingStyleDelete && indexPath.section == 1) {
    xe::ui::ios::DeleteUIPack(packs_[size_t(indexPath.row)]);
    [self changed];
  }
}

- (void)documentPicker:(UIDocumentPickerViewController* __unused)controller
    didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
  NSURL* url = urls.firstObject;
  if (!url) {
    return;
  }
  const BOOL access = [url startAccessingSecurityScopedResource];
  std::string name, error;
  const int count =
      xe::ui::ios::ImportUIPack(std::filesystem::path([url.path UTF8String]), &name, &error);
  if (access) {
    [url stopAccessingSecurityScopedResource];
  }
  [self changed];
  if (count <= 0) {
    ShowAlert(self, @"Pack Not Imported", ToNS(error));
    return;
  }
  ShowAlert(self, ToNS(name),
            [NSString stringWithFormat:@"Imported (%@). Tap it in Imported Packs to use it.",
                                       ToNS(xe::ui::ios::DescribeUIPack(name))]);
}

// ---- Export.

- (void)askExportName {
  UIAlertController* ask =
      [UIAlertController alertControllerWithTitle:@"Export Pack"
                                          message:@"Name the pack."
                                   preferredStyle:UIAlertControllerStyleAlert];
  [ask addTextFieldWithConfigurationHandler:^(UITextField* field) {
    field.placeholder = @"My Pack";
    field.autocapitalizationType = UITextAutocapitalizationTypeWords;
  }];
  __block UIAlertController* weak_ask = ask;
  void (^choose)(int) = ^(int parts) {
    NSString* text = weak_ask.textFields.firstObject.text;
    [self exportPackNamed:text.length ? text : @"My Pack" parts:parts];
  };
  [ask addAction:[UIAlertAction actionWithTitle:@"Everything"
                                          style:UIAlertActionStyleDefault
                                        handler:^(__unused UIAlertAction* action) {
                                          choose(0);
                                        }]];
  [ask addAction:[UIAlertAction actionWithTitle:@"Backgrounds Only"
                                          style:UIAlertActionStyleDefault
                                        handler:^(__unused UIAlertAction* action) {
                                          choose(1);
                                        }]];
  [ask addAction:[UIAlertAction actionWithTitle:@"Sounds Only"
                                          style:UIAlertActionStyleDefault
                                        handler:^(__unused UIAlertAction* action) {
                                          choose(2);
                                        }]];
  [ask addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                          style:UIAlertActionStyleCancel
                                        handler:nil]];
  [self presentViewController:ask animated:YES completion:nil];
}

// |parts|: 0 everything, 1 backgrounds, 2 sounds.
- (void)exportPackNamed:(NSString*)name parts:(int)parts {
  std::vector<UIAssetFolder> folders;
  for (int i = 0; i < int(UIAssetFolder::kCount); ++i) {
    const bool background = xe::ui::ios::IsBackgroundFolder(UIAssetFolder(i));
    const bool boot = xe::ui::ios::IsBootFolder(UIAssetFolder(i));
    if (parts == 0 || (!boot && (parts == 1) == background)) {
      folders.push_back(UIAssetFolder(i));
    }
  }
  NSString* clean = [[name componentsSeparatedByCharactersInSet:
                               [NSCharacterSet characterSetWithCharactersInString:@"/:\\"]]
      componentsJoinedByString:@"-"];
  NSString* folder = [NSTemporaryDirectory()
      stringByAppendingPathComponent:[NSUUID UUID].UUIDString];
  [[NSFileManager defaultManager] createDirectoryAtPath:folder
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
  NSString* zip = [folder stringByAppendingPathComponent:[clean stringByAppendingPathExtension:@"zip"]];
  std::string error;
  if (!xe::ui::ios::ExportUIPack([clean UTF8String], folders,
                                 std::filesystem::path([zip UTF8String]), &error)) {
    ShowAlert(self, @"Pack Not Exported", ToNS(error));
    return;
  }
  UIActivityViewController* share =
      [[[UIActivityViewController alloc] initWithActivityItems:@[ [NSURL fileURLWithPath:zip] ]
                                         applicationActivities:nil] autorelease];
  share.popoverPresentationController.sourceView = self.view;
  share.popoverPresentationController.sourceRect =
      CGRectMake(CGRectGetMidX(self.view.bounds), 80, 1, 1);
  [self presentViewController:share animated:YES completion:nil];
}

@end
