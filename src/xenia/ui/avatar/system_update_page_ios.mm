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

#import "xenia/ui/avatar/system_update_page_ios.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#import "xenia/ui/avatar/avatar_view_ios.h"
#include "xenia/ui/avatar/system_update.h"
#include "xenia/ui/ui_sounds_ios.h"

namespace avatar = xe::ui::avatar;
namespace fs = std::filesystem;

namespace {

NSString* const kSupportURL =
    @"https://support.xbox.com/en-US/help/xbox-360/console/system-updates-info";

std::string Lower(std::string s) {
  for (char& c : s) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

bool Wanted(const std::string& name) {
  const std::string lower = Lower(name);
  for (const std::string& n : avatar::SystemUpdateFileNames()) {
    if (lower == Lower(n)) {
      return true;
    }
  }
  return false;
}

std::string BaseName(const std::string& path) {
  size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

// The $SystemUpdate folder in or at |root|: the folder holding
// FFFE07DF00000002, up to three levels down.
bool FindUpdateFolder(const fs::path& root, int depth, fs::path* out) {
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(root, ec)) {
    if (!entry.is_directory(ec) &&
        Lower(entry.path().filename().string()) == Lower("FFFE07DF00000002")) {
      *out = root;
      return true;
    }
  }
  if (depth <= 0) {
    return false;
  }
  // "$SystemUpdate" first.
  std::vector<fs::path> dirs;
  for (const auto& entry : fs::directory_iterator(root, ec)) {
    if (entry.is_directory(ec)) {
      dirs.push_back(entry.path());
    }
  }
  std::stable_partition(dirs.begin(), dirs.end(), [](const fs::path& p) {
    return Lower(p.filename().string()) == "$systemupdate";
  });
  for (const fs::path& dir : dirs) {
    if (FindUpdateFolder(dir, depth - 1, out)) {
      return true;
    }
  }
  return false;
}

bool ReadAll(const fs::path& path, std::vector<uint8_t>* out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    return false;
  }
  f.seekg(0, std::ios::end);
  std::streamoff size = f.tellg();
  if (size < 0) {
    return false;
  }
  f.seekg(0);
  out->resize(size_t(size));
  f.read(reinterpret_cast<char*>(out->data()), size);
  return bool(f);
}

// Imports from a folder or zip at |path|; an empty string on success, else
// what went wrong.
std::string Import(const std::string& path, avatar::SystemUpdateInfo* info) {
  std::error_code ec;
  const fs::path source(path);
  avatar::SystemUpdateReader reader;
  std::map<std::string, std::vector<uint8_t>> zipped;
  fs::path folder;
  if (fs::is_directory(source, ec)) {
    if (!FindUpdateFolder(source, 3, &folder)) {
      return "There's no $SystemUpdate folder in it. Pick the $SystemUpdate folder from the "
             "Xbox 360 system update download, or the zip it came in.";
    }
    reader = [folder](const std::string& name, std::vector<uint8_t>* out) {
      std::error_code e;
      for (const auto& entry : fs::directory_iterator(folder, e)) {
        if (Lower(entry.path().filename().string()) == Lower(name)) {
          return ReadAll(entry.path(), out);
        }
      }
      return false;
    };
  } else {
    std::vector<uint8_t> zip;
    if (!ReadAll(source, &zip)) {
      return "The file could not be read.";
    }
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
    if (!xe::ui::ios::ReadZipFiles(
            zip, [](const std::string& name) { return Wanted(BaseName(name)); }, &files)) {
      return "It isn't a zip XeniOS can read.";
    }
    zip.clear();
    zip.shrink_to_fit();
    for (auto& f : files) {
      zipped[Lower(BaseName(f.first))] = std::move(f.second);
    }
    reader = [&zipped](const std::string& name, std::vector<uint8_t>* out) {
      auto it = zipped.find(Lower(name));
      if (it == zipped.end()) {
        return false;
      }
      *out = std::move(it->second);
      zipped.erase(it);
      return true;
    };
  }
  const fs::path target([XeniaAvatarView systemUpdateDirectory].UTF8String);
  const fs::path staging = target.string() + ".new";
  std::string error;
  if (!avatar::ImportSystemUpdate(reader, staging.string(), info, &error)) {
    fs::remove_all(staging, ec);
    return error;
  }
  fs::remove_all(target, ec);
  fs::rename(staging, target, ec);
  if (ec) {
    fs::remove_all(staging, ec);
    return "The imported files could not be moved into place.";
  }
  return std::string();
}

void ShowAlert(UIViewController* vc, NSString* title, NSString* message) {
  UIAlertController* alert = [UIAlertController alertControllerWithTitle:title
                                                                  message:message
                                                           preferredStyle:UIAlertControllerStyleAlert];
  [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
  [vc presentViewController:alert animated:YES completion:nil];
}

}  // namespace

@interface XeniaSystemUpdateViewController () <UIDocumentPickerDelegate>
@end

@implementation XeniaSystemUpdateViewController {
  BOOL busy_;
}

- (instancetype)init {
  if ((self = [super initWithStyle:UITableViewStyleInsetGrouped])) {
    self.title = @"Xbox 360 System Update";
  }
  return self;
}

- (void)dealloc {
  [_onChange release];
  [super dealloc];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
  return 2;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
  if (section == 0) {
    return 1;
  }
  return [XeniaAvatarView systemUpdateInstalled] ? 3 : 2;
}

- (NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
  if (section == 0) {
    return @"The avatars on the sign-in screen are read from your own copy of the Xbox 360 "
           @"system update. XeniOS includes none of it, and keeps only the avatar files.";
  }
  return @"On a computer: open the Xbox Support page, follow \"Copy to a USB flash drive\" and "
         @"download the update. Copy the zip, or the $SystemUpdate folder inside it, to this "
         @"device (Files), then import it here.";
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)path {
  UITableViewCell* cell = [[[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                                  reuseIdentifier:nil] autorelease];
  cell.detailTextLabel.numberOfLines = 0;
  if (path.section == 0) {
    NSString* description = [XeniaAvatarView systemUpdateDescription];
    cell.textLabel.text = description ? @"Imported" : @"Not imported";
    cell.detailTextLabel.text = description ?: @"Avatars show once an update is imported.";
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    if (busy_) {
      UIActivityIndicatorView* spinner = [[[UIActivityIndicatorView alloc]
          initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium] autorelease];
      [spinner startAnimating];
      cell.accessoryView = spinner;
      cell.textLabel.text = @"Importing…";
    }
    return cell;
  }
  switch (path.row) {
    case 0:
      cell.textLabel.text = @"Import $SystemUpdate Folder or Zip…";
      cell.textLabel.textColor = self.view.tintColor;
      break;
    case 1:
      cell.textLabel.text = @"Get the Update from Xbox Support";
      cell.detailTextLabel.text = @"support.xbox.com: Copy to a USB flash drive";
      cell.textLabel.textColor = self.view.tintColor;
      break;
    default:
      cell.textLabel.text = @"Remove Imported Update";
      cell.textLabel.textColor = [UIColor systemRedColor];
      break;
  }
  if (busy_) {
    cell.textLabel.enabled = NO;
    cell.userInteractionEnabled = NO;
  }
  return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)path {
  [tableView deselectRowAtIndexPath:path animated:YES];
  if (path.section != 1 || busy_) {
    return;
  }
  if (path.row == 0) {
    UIDocumentPickerViewController* picker = [[[UIDocumentPickerViewController alloc]
        initForOpeningContentTypes:@[ UTTypeZIP, UTTypeFolder ]
                            asCopy:NO] autorelease];
    picker.delegate = self;
    picker.shouldShowFileExtensions = YES;
    [self presentViewController:picker animated:YES completion:nil];
  } else if (path.row == 1) {
    [[UIApplication sharedApplication] openURL:[NSURL URLWithString:kSupportURL]
                                       options:@{}
                             completionHandler:nil];
  } else {
    UIAlertController* confirm = [UIAlertController
        alertControllerWithTitle:@"Remove the Imported Update?"
                         message:@"Avatars won't show until you import one again."
                  preferredStyle:UIAlertControllerStyleAlert];
    [confirm addAction:[UIAlertAction actionWithTitle:@"Cancel"
                                                style:UIAlertActionStyleCancel
                                              handler:nil]];
    [confirm addAction:[UIAlertAction actionWithTitle:@"Remove"
                                                style:UIAlertActionStyleDestructive
                                              handler:^(UIAlertAction*) {
                                                std::error_code ec;
                                                fs::remove_all(
                                                    [XeniaAvatarView systemUpdateDirectory]
                                                        .UTF8String,
                                                    ec);
                                                [XeniaAvatarView reloadLibrary];
                                                [self.tableView reloadData];
                                                if (_onChange) {
                                                  _onChange();
                                                }
                                              }]];
    [self presentViewController:confirm animated:YES completion:nil];
  }
}

- (void)documentPicker:(UIDocumentPickerViewController* __unused)controller
    didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
  NSURL* url = urls.firstObject;
  if (!url) {
    return;
  }
  const BOOL scoped = [url startAccessingSecurityScopedResource];
  busy_ = YES;
  [self.tableView reloadData];
  [self retain];
  [url retain];
  const std::string path = url.path.UTF8String;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    avatar::SystemUpdateInfo info;
    const std::string error = Import(path, &info);
    dispatch_async(dispatch_get_main_queue(), ^{
      if (scoped) {
        [url stopAccessingSecurityScopedResource];
      }
      busy_ = NO;
      [XeniaAvatarView reloadLibrary];
      [self.tableView reloadData];
      if (error.empty()) {
        ShowAlert(self, @"Update Imported",
                  [NSString stringWithFormat:@"Dashboard %s: %zu avatar records and %zu "
                                             @"animations. Avatars show on the sign-in screen.",
                                             avatar::FormatXexVersion(info.dash_version).c_str(),
                                             info.toc_records, info.clips]);
        if (_onChange) {
          _onChange();
        }
      } else {
        ShowAlert(self, @"Couldn't Import the Update", @(error.c_str()));
      }
      [url release];
      [self release];
    });
  });
}

@end
