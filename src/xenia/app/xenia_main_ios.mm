/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <cctype>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "build/version.h"
#include "xenia/base/cvar.h"
#include "xenia/base/developer_mode.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/memory.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/base/string_util.h"
#include "xenia/base/threading.h"
#include "xenia/config.h"
#include "xenia/cpu/processor.h"
#include "xenia/emulator.h"
#include "xenia/patcher/patch_db.h"
#include "xenia/patcher/patch_file_editor.h"
#include "xenia/ui/ui_sounds_ios.h"
#include "xenia/ui/shader_cache_paths_ios.h"
#include "xenia/ui/window.h"
#include "xenia/ui/window_ios.h"
#include "xenia/ui/windowed_app.h"
#include "xenia/ui/windowed_app_context_ios.h"

// Graphics system.
#include "xenia/gpu/metal/metal_graphics_system.h"

// Audio systems.
#include "xenia/apu/sdl/sdl_audio_system.h"

// Input drivers.
#include "xenia/hid/input_system.h"
#include "xenia/hid/nop/nop_hid.h"
#include "xenia/hid/sdl/sdl_hid.h"
#include "xenia/hid/touch_input_driver_ios.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/util/xfiletime.h"
#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/profile_package.h"
#include "xenia/kernel/xam/user_profile.h"
#include "xenia/kernel/xam/xbox360_transfer.h"
#include "xenia/kernel/xam/xam.h"
#include "xenia/kernel/xam/xdbf/xdbf_io.h"
#include "xenia/kernel/xam/xam_module.h"
#include "xenia/kernel/xam/xam_state.h"

// CVars normally defined in xenia_main.cc (excluded on iOS).
DEFINE_path(
    storage_root, "",
    "Root path for persistent internal data storage (config, etc.), or empty "
    "to use the path preferred for the OS.",
    "Storage");
DEFINE_path(
    content_root, "",
    "Root path for guest content storage (saves, etc.), or empty to use the "
    "content folder under the storage root.",
    "Storage");
DEFINE_path(
    cache_root, "",
    "Root path for cache files. If empty, the cache folder under the storage "
    "root will be used.",
    "Storage");
DEFINE_bool(mount_scratch, false, "Enable scratch mount", "Storage");
DEFINE_bool(mount_cache, true, "Enable cache mount", "Storage");

// Read by Emulator::SetupSubsystems to record the active backends. On desktop
// these live in xenia_main.cc (excluded on iOS); iOS only has these backends.
DEFINE_string(apu, "sdl", "Audio system. Use: [sdl, nop]", "APU");
DEFINE_string(gpu, "metal", "Graphics system. Use: [metal]", "GPU");

// CVar normally defined in windowed_app_main_qt.cc (excluded on iOS).
DEFINE_transient_path(target, "", "Specifies the target file to run.",
                      "General");
DECLARE_bool(metal_hud);
// windowed_app_main_ios.mm: works out Developer Mode from its setting and the
// build, and stores it for xe::IsDeveloperMode().
void XeniaRefreshDeveloperMode();
void XeniaPrepareUIAssets();
DECLARE_string(metal_hud_alignment);
DECLARE_string(metal_hud_elements);
DECLARE_string(launch_module);
DECLARE_uint32(launch_flags);
DECLARE_string(launch_data);

namespace xe {
namespace app {

class EmulatorAppIOS final : public xe::ui::WindowedApp {
 public:
  static std::unique_ptr<xe::ui::WindowedApp> Create(
      xe::ui::WindowedAppContext& app_context) {
    return std::unique_ptr<xe::ui::WindowedApp>(
        new EmulatorAppIOS(app_context));
  }

  bool OnInitialize() override;
  void OnDestroy() override;

 private:
  static constexpr size_t kZOrderHidInput = 128;

  explicit EmulatorAppIOS(xe::ui::WindowedAppContext& app_context)
      : xe::ui::WindowedApp(app_context, "xenia") {}

  std::filesystem::path GetIOSStorageRoot() const;
  bool RequestGameStop(const char* reason);
  void StartEmulatorThread(std::filesystem::path game_path, bool require_cpu_backend);
  void StartQueuedLaunchIfIdle();
  void EmulatorThread(const std::filesystem::path& game_path, bool require_cpu_backend);
  bool EnsureProfileServicesReady();

  static std::unique_ptr<apu::AudioSystem> CreateAudioSystem(
      cpu::Processor* processor);
  static std::unique_ptr<gpu::GraphicsSystem> CreateGraphicsSystem();
  static std::vector<std::unique_ptr<hid::InputDriver>> CreateInputDrivers(
      ui::Window* window);

  std::unique_ptr<Emulator> emulator_;
  std::unique_ptr<ui::Window> window_;
  std::thread emulator_thread_;
  std::atomic<bool> emulator_thread_running_{false};
  std::atomic<bool> game_stop_requested_{false};
  std::atomic<bool> shutting_down_{false};
  std::mutex launch_mutex_;
  std::optional<std::filesystem::path> queued_launch_path_;
  bool title_update_install_in_progress_ = false;
  std::atomic<bool> emulator_initialized_{false};
  std::atomic<bool> emulator_cpu_initialized_{false};

  // The app's profile screens' access to ProfileManager.
  class ProfileService final : public ui::IOSProfileService {
   public:
    explicit ProfileService(EmulatorAppIOS* app) : app_(app) {}
    bool GetProfile(uint64_t xuid, ui::IOSProfileSummary* out) override;
    bool SignIn(uint64_t xuid) override;
    bool SignOut(uint64_t xuid) override;
    bool SetLiveEnabled(uint64_t xuid, bool enabled) override;
    bool Rename(uint64_t xuid, const std::string& gamertag) override;
    bool SetGamerPicture(uint64_t xuid, const std::vector<uint8_t>& picture,
                         const std::vector<uint8_t>& picture_small) override;
    bool Delete(uint64_t xuid) override;
    std::vector<ui::IOSPlayedGame> ListGames(uint64_t xuid) override;
    std::vector<ui::IOSAchievement> ListAchievements(uint64_t xuid,
                                                     uint32_t title_id) override;
    bool SetAchievementUnlocked(uint64_t xuid, uint32_t title_id, uint32_t achievement_id,
                                bool unlocked) override;
    bool RemoveGame(uint64_t xuid, uint32_t title_id) override;
    bool Export(uint64_t xuid, const std::string& path, std::string* message) override;
    bool Import(const std::string& path, std::string* message) override;
    // An Xbox 360 profile package, unpacked to where the profile is opened.
    bool ImportStfsProfile(const std::filesystem::path& path, std::string* message);
    // Every profile package and unpacked profile in a folder; the count.
    size_t ImportProfileFolder(const std::filesystem::path& folder, std::string* message);

    bool ExportForXbox360(uint64_t xuid, bool include_saves, bool sign,
                          const std::string& zip_path, std::string* message) override;
    bool HasOriginalGamerPicture(uint64_t xuid) override;
    bool RestoreOriginalGamerPicture(uint64_t xuid) override;
    std::vector<ui::IOSSaveGame> ListSaves(uint64_t xuid) override;
    std::vector<ui::IOSSavePackage> InspectSavePackages(const std::string& path,
                                                        std::string* message) override;
    bool ImportSavePackages(const std::vector<ui::IOSSavePackage>& packages, uint64_t xuid,
                            bool replace_existing, std::string* message) override;
    bool ExportSaves(uint64_t xuid, const std::vector<ui::IOSSaveGame>& saves, uint64_t sign_as,
                     bool sign, const std::string& zip_path, std::string* message) override;
    bool CopySave(uint64_t from_xuid, const ui::IOSSaveGame& save, uint64_t to_xuid, bool move,
                  std::string* message) override;
    bool DeleteSave(uint64_t xuid, const ui::IOSSaveGame& save) override;
    std::string ConsoleKeyDescription() override;
    ui::IOSConsoleKeyResult InstallConsoleKey(const std::string& path, const std::string& cpu_key,
                                              std::string* message) override;
    bool RemoveConsoleKey() override;
    std::vector<uint8_t> GetAvatarManifest(uint64_t xuid) override;

   private:
    kernel::xam::ProfileManager* manager() const;
    std::filesystem::path ProfileFolder(uint64_t xuid) const;
    // The game names and icons in a profile's dashboard GPD.
    std::map<uint32_t, std::pair<std::u16string, std::vector<uint8_t>>> TitleInfo(uint64_t xuid);
    // The console key, when one is installed.
    bool LoadKey(kernel::xam::stfs::ConsoleKey* key) const;
    // Where InspectSavePackages unzipped the last import.
    std::filesystem::path save_import_folder_;
    // Runs |use| on the profile: the signed-in one, or one loaded from disk
    // for the call. False when it can't be loaded.
    bool WithProfile(uint64_t xuid,
                     const std::function<void(kernel::xam::UserProfile&)>& use);

    EmulatorAppIOS* app_;
  };
  ProfileService profile_service_{this};

  // The game patch database and each game's switches.
  class PatchService final : public ui::IOSPatchService {
   public:
    std::vector<ui::IOSPatchFile> ListPatches(uint32_t title_id) override;
    bool SetPatchEnabled(uint32_t title_id, const std::string& filename, size_t index,
                         bool enabled) override;
    size_t InstallPatchDatabase(const std::vector<uint8_t>& zip, std::string* message) override;
    std::string DatabaseDescription() override;

    // Where this device's patch files are (the emulator's), and where the
    // downloaded database goes.
    std::filesystem::path local_dir;
    std::filesystem::path database_dir;
    // The game-patches copy built into the app.
    std::filesystem::path builtin_dir;
    void UseDirectories() const {
      patcher::SetBundledPatchDirectories({builtin_dir, database_dir});
    }
  };
  PatchService patch_service_;
};

std::vector<ui::IOSPatchFile> EmulatorAppIOS::PatchService::ListPatches(uint32_t title_id) {
  std::vector<ui::IOSPatchFile> files;
  for (const auto& source : patcher::EnumeratePatchesForTitle(local_dir, title_id)) {
    ui::IOSPatchFile file;
    file.filename = source.filename;
    file.name = patcher::PatchDisplayName(source);
    for (const auto& info : source.entry.patch_info) {
      ui::IOSPatchFile::Patch patch;
      patch.name = info.patch_name;
      patch.description = info.patch_desc;
      patch.author = info.patch_author;
      patch.enabled = info.is_enabled;
      file.patches.push_back(std::move(patch));
    }
    files.push_back(std::move(file));
  }
  return files;
}

bool EmulatorAppIOS::PatchService::SetPatchEnabled(uint32_t title_id, const std::string& filename,
                                                   size_t index, bool enabled) {
  for (const auto& source : patcher::EnumeratePatchesForTitle(local_dir, title_id)) {
    if (source.filename != filename) {
      continue;
    }
    // The merged file goes to this device's copy, which keeps its switches
    // when the database changes.
    std::error_code ec;
    std::filesystem::create_directories(local_dir, ec);
    patcher::PatchFileEditor editor(source.toml_content, local_dir / xe::to_path(filename));
    return index < editor.patches().size() && editor.SetEnabled(index, enabled);
  }
  return false;
}

size_t EmulatorAppIOS::PatchService::InstallPatchDatabase(const std::vector<uint8_t>& zip,
                                                          std::string* message) {
  // game-patches-main/patches/<title> - <name>.patch.toml
  std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
  const bool read = ui::ios::ReadZipFiles(
      zip,
      [](const std::string& name) {
        const size_t slash = name.rfind('/');
        const std::string folder = slash == std::string::npos ? "" : name.substr(0, slash);
        return name.ends_with(".patch.toml") &&
               (folder == "patches" || folder.ends_with("/patches"));
      },
      &files);
  if (!read || files.empty()) {
    *message = "The download wasn't a patch database.";
    return 0;
  }
  const std::filesystem::path staging = database_dir.string() + ".new";
  std::error_code ec;
  std::filesystem::remove_all(staging, ec);
  std::filesystem::create_directories(staging, ec);
  for (const auto& [name, data] : files) {
    const std::string leaf = name.substr(name.rfind('/') + 1);
    if (leaf.empty() || leaf.find("..") != std::string::npos ||
        !xe::filesystem::WriteAllBytes(staging / xe::to_path(leaf), data)) {
      std::filesystem::remove_all(staging, ec);
      *message = "The patch database couldn't be saved.";
      return 0;
    }
  }
  std::filesystem::remove_all(database_dir, ec);
  std::filesystem::rename(staging, database_dir, ec);
  if (ec) {
    std::filesystem::remove_all(staging, ec);
    *message = "The patch database couldn't be saved.";
    return 0;
  }
  UseDirectories();
  *message = fmt::format("{} patch files. They apply the next time a game starts.", files.size());
  return files.size();
}

std::string EmulatorAppIOS::PatchService::DatabaseDescription() {
  std::error_code ec;
  if (!std::filesystem::is_directory(database_dir, ec)) {
    return "Built into the app";
  }
  @autoreleasepool {
    NSDictionary* attributes = [[NSFileManager defaultManager]
        attributesOfItemAtPath:[NSString stringWithUTF8String:xe::path_to_utf8(database_dir).c_str()]
                         error:nil];
    NSDate* date = attributes.fileModificationDate;
    if (!date) {
      return "Downloaded";
    }
    NSString* when = [NSDateFormatter localizedStringFromDate:date
                                                    dateStyle:NSDateFormatterMediumStyle
                                                    timeStyle:NSDateFormatterShortStyle];
    return std::string("Downloaded ") + when.UTF8String;
  }
}

kernel::xam::ProfileManager* EmulatorAppIOS::ProfileService::manager() const {
  if (!app_->EnsureProfileServicesReady()) {
    return nullptr;
  }
  return app_->emulator_->kernel_state()->xam_state()->profile_manager();
}

bool EmulatorAppIOS::ProfileService::WithProfile(
    uint64_t xuid, const std::function<void(kernel::xam::UserProfile&)>& use) {
  auto* profiles = manager();
  if (!profiles) {
    return false;
  }
  if (auto* profile = profiles->GetProfile(xuid)) {
    use(*profile);
    return true;
  }
  const auto* account = profiles->GetAccount(xuid);
  if (!account || !profiles->MountProfile(xuid)) {
    return false;
  }
  {
    kernel::xam::UserProfile profile(xuid, account);
    use(profile);
  }
  profiles->DismountProfile(xuid);
  return true;
}

std::vector<uint8_t> EmulatorAppIOS::ProfileService::GetAvatarManifest(uint64_t xuid) {
  std::vector<uint8_t> manifest;
  WithProfile(xuid, [&manifest](kernel::xam::UserProfile& profile) {
    // XPROFILE_GAMERCARD_AVATAR_INFO_1.
    auto& gpd = const_cast<kernel::xam::GpdInfoProfile&>(profile.dashboard_gpd());
    const auto data = gpd.GetSettingData(0x63E80044);
    manifest.assign(data.begin(), data.end());
  });
  return manifest;
}

bool EmulatorAppIOS::ProfileService::GetProfile(uint64_t xuid,
                                                ui::IOSProfileSummary* out) {
  auto* profiles = manager();
  const auto* account = profiles ? profiles->GetAccount(xuid) : nullptr;
  if (!account) {
    return false;
  }
  *out = {};
  out->xuid = xuid;
  out->gamertag = account->GetGamertagString();
  out->live_enabled = account->IsLiveEnabled();
  out->signed_in_slot = profiles->GetUserIndexAssignedToProfile(xuid);
  out->signed_in = out->signed_in_slot < XUserMaxUserCount;
  return WithProfile(xuid, [out](kernel::xam::UserProfile& profile) {
    for (const auto* title : profile.dashboard_gpd().GetTitlesInfo()) {
      if (title->title_id == kernel::kDashboardID) {
        continue;
      }
      out->gamerscore += title->gamerscore_earned;
      ++out->games_played;
    }
    const auto picture = profile.GetProfileIcon(kernel::xam::XTileType::kGamerTile);
    out->picture.assign(picture.begin(), picture.end());
  });
}

bool EmulatorAppIOS::ProfileService::SignIn(uint64_t xuid) {
  auto* profiles = manager();
  if (!profiles || !profiles->GetAccount(xuid)) {
    return false;
  }
  if (profiles->GetUserIndexAssignedToProfile(xuid) < XUserMaxUserCount) {
    return true;
  }
  profiles->Login(xuid, XUserIndexAny, true);
  return profiles->GetProfile(xuid) != nullptr;
}

bool EmulatorAppIOS::ProfileService::SignOut(uint64_t xuid) {
  auto* profiles = manager();
  if (!profiles) {
    return false;
  }
  const uint8_t slot = profiles->GetUserIndexAssignedToProfile(xuid);
  if (slot < XUserMaxUserCount) {
    profiles->Logout(slot, true);
  }
  return true;
}

bool EmulatorAppIOS::ProfileService::SetLiveEnabled(uint64_t xuid, bool enabled) {
  auto* profiles = manager();
  const auto* account = profiles ? profiles->GetAccount(xuid) : nullptr;
  if (!account) {
    return false;
  }
  kernel::xam::X_XAMACCOUNTINFO updated = *account;
  updated.ToggleLiveFlag(enabled);
  return profiles->UpdateAccount(xuid, &updated);
}

bool EmulatorAppIOS::ProfileService::Rename(uint64_t xuid, const std::string& gamertag) {
  auto* profiles = manager();
  const auto* account = profiles ? profiles->GetAccount(xuid) : nullptr;
  if (!account || !kernel::xam::ProfileManager::IsGamertagValid(gamertag)) {
    return false;
  }
  kernel::xam::X_XAMACCOUNTINFO updated = *account;
  std::memset(updated.gamertag, 0, sizeof(updated.gamertag));
  string_util::copy_and_swap_truncating(updated.gamertag, xe::to_utf16(gamertag),
                                        xe::countof(updated.gamertag));
  return profiles->UpdateAccount(xuid, &updated);
}

bool EmulatorAppIOS::ProfileService::SetGamerPicture(
    uint64_t xuid, const std::vector<uint8_t>& picture,
    const std::vector<uint8_t>& picture_small) {
  if (picture.empty() || picture_small.empty() || !manager()) {
    return false;
  }
  // The console's picture is kept for exports to an Xbox 360.
  kernel::xam::xbox360::BeforeGamerPictureChange(ProfileFolder(xuid));
  return WithProfile(xuid, [&](kernel::xam::UserProfile& profile) {
    profile.SetGamerPicture(picture, picture_small);
  });
}

bool EmulatorAppIOS::ProfileService::SetAchievementUnlocked(uint64_t xuid, uint32_t title_id,
                                                            uint32_t achievement_id,
                                                            bool unlocked) {
  bool changed = false;
  WithProfile(xuid, [&](kernel::xam::UserProfile& profile) {
    changed = profile.SetAchievementUnlocked(title_id, achievement_id, unlocked);
  });
  return changed;
}

bool EmulatorAppIOS::ProfileService::RemoveGame(uint64_t xuid, uint32_t title_id) {
  bool removed = false;
  WithProfile(xuid, [&](kernel::xam::UserProfile& profile) {
    removed = profile.RemoveTitle(title_id);
  });
  return removed;
}

bool EmulatorAppIOS::ProfileService::Delete(uint64_t xuid) {
  auto* profiles = manager();
  return profiles && profiles->GetAccount(xuid) && profiles->DeleteProfile(xuid);
}

std::vector<ui::IOSPlayedGame> EmulatorAppIOS::ProfileService::ListGames(uint64_t xuid) {
  std::vector<ui::IOSPlayedGame> games;
  WithProfile(xuid, [&games](kernel::xam::UserProfile& profile) {
    for (const auto* title : profile.dashboard_gpd().GetTitlesInfo()) {
      if (title->title_id == kernel::kDashboardID) {
        continue;
      }
      ui::IOSPlayedGame game;
      game.title_id = title->title_id;
      game.name = xe::to_utf8_lossy(profile.dashboard_gpd().GetTitleName(game.title_id));
      game.achievements_total = title->achievements_count;
      game.achievements_unlocked = title->achievements_unlocked;
      game.gamerscore_total = title->gamerscore_total;
      game.gamerscore_earned = title->gamerscore_earned;
      game.last_played = (uint64_t(uint32_t(title->last_played.high_part)) << 32) |
                         uint32_t(title->last_played.low_part);
      game.icon = profile.GetTitleIcon(game.title_id);
      games.push_back(std::move(game));
    }
  });
  std::stable_sort(games.begin(), games.end(),
                   [](const ui::IOSPlayedGame& a, const ui::IOSPlayedGame& b) {
                     return a.last_played > b.last_played;
                   });
  return games;
}

std::vector<ui::IOSAchievement> EmulatorAppIOS::ProfileService::ListAchievements(
    uint64_t xuid, uint32_t title_id) {
  std::vector<ui::IOSAchievement> achievements;
  WithProfile(xuid, [&](kernel::xam::UserProfile& profile) {
    auto* gpd = profile.GetTitleGpd(title_id);
    if (!gpd) {
      return;
    }
    for (const uint32_t id : gpd->GetAchievementsIds()) {
      const auto* entry = gpd->GetAchievementEntry(id);
      if (!entry) {
        continue;
      }
      ui::IOSAchievement achievement;
      achievement.id = id;
      achievement.name = xe::to_utf8_lossy(gpd->GetAchievementTitle(id));
      achievement.unlocked = entry->is_achievement_unlocked();
      achievement.description = xe::to_utf8_lossy(
          achievement.unlocked ? gpd->GetAchievementDescription(id)
                               : gpd->GetAchievementUnachievedDescription(id));
      achievement.gamerscore = entry->gamerscore;
      achievement.secret =
          !achievement.unlocked &&
          !(entry->flags & static_cast<uint32_t>(kernel::xam::AchievementFlags::kShowUnachieved));
      achievement.unlock_time = entry->unlock_time;
      const auto icon = gpd->GetImage(entry->image_id);
      achievement.icon.assign(icon.begin(), icon.end());
      achievements.push_back(std::move(achievement));
    }
  });
  return achievements;
}

bool EmulatorAppIOS::ProfileService::Export(uint64_t xuid, const std::string& path,
                                            std::string* message) {
  if (!manager()) {
    *message = "Profiles are still loading. Try again in a moment.";
    return false;
  }
  kernel::xam::ProfileExportOptions options;
  options.app = fmt::format("XeniOS {}@{}", XE_BUILD_BRANCH, XE_BUILD_COMMIT_SHORT);
  options.platform =
      [[UIDevice currentDevice] userInterfaceIdiom] == UIUserInterfaceIdiomPad ? "ipad" : "iphone";
  const auto error = kernel::xam::ExportProfilePackage(
      app_->emulator_->content_root(), xuid, options, xe::to_path(path));
  if (error != kernel::xam::ProfilePackageError::kNone) {
    *message = fmt::format("The profile couldn't be exported ({}).",
                           kernel::xam::ProfilePackageErrorName(error));
    return false;
  }
  return true;
}

// The profile's XUID from an Xbox 360 profile package (STFS), 0 when the
// file isn't one.
static uint64_t ReadStfsProfileXuid(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  uint8_t header[0x380] = {};
  if (!file.read(reinterpret_cast<char*>(header), sizeof(header))) {
    return 0;
  }
  const bool stfs = !std::memcmp(header, "CON ", 4) || !std::memcmp(header, "LIVE", 4) ||
                    !std::memcmp(header, "PIRS", 4);
  const uint32_t content_type = xe::load_and_swap<uint32_t>(header + 0x344);
  if (!stfs || content_type != static_cast<uint32_t>(XContentType::kProfile)) {
    return 0;
  }
  return xe::load_and_swap<uint64_t>(header + 0x371);
}

// Unpacks a profile package with the content installer.
static bool InstallProfilePackage(Emulator* emulator, Emulator::ContentInstallEntry& entry) {
  return XSUCCEEDED(emulator->ProcessContentPackageHeader(entry.path_, entry)) &&
         entry.installation_state_ != Emulator::InstallState::failed &&
         entry.content_type_ == XContentType::kProfile &&
         XSUCCEEDED(emulator->InstallContentPackage(entry.path_, entry)) &&
         entry.installation_state_ == Emulator::InstallState::installed;
}

bool EmulatorAppIOS::ProfileService::Import(const std::string& path, std::string* message) {
  auto* profiles = manager();
  if (!profiles) {
    *message = "Profiles are still loading. Try again in a moment.";
    return false;
  }
  Emulator* emulator = app_->emulator_.get();
  const std::filesystem::path package_path = xe::to_path(path);

  kernel::xam::ProfilePackageManifest manifest;
  if (kernel::xam::InspectProfilePackage(package_path, &manifest) ==
      kernel::xam::ProfilePackageError::kNone) {
    kernel::xam::ProfileImportOptions options;
    options.target_xuid = kernel::xam::FindProfileForPackage(emulator->content_root(), manifest);
    // A profile can't change under a game it's signed in to.
    options.profile_in_use = [this, profiles](uint64_t xuid) {
      return profiles->GetUserIndexAssignedToProfile(xuid) < XUserMaxUserCount &&
             app_->emulator_thread_running_.load(std::memory_order_acquire) &&
             app_->emulator_->is_title_open();
    };
    kernel::xam::ProfileImportResult result;
    const auto error = kernel::xam::ImportProfilePackage(emulator->content_root(), package_path,
                                                         options, {}, &result);
    if (error != kernel::xam::ProfilePackageError::kNone) {
      *message = error == kernel::xam::ProfilePackageError::kProfileInUse
                     ? "That profile is signed in to the game that's running. Quit "
                       "the game first."
                     : fmt::format("The profile couldn't be imported ({}).",
                                   kernel::xam::ProfilePackageErrorName(error));
      return false;
    }
    profiles->ReloadProfiles();
    *message = fmt::format("Imported {}.", manifest.gamertag);
    return true;
  }

  std::error_code ec;
  // A folder or a zip copied from an Xbox 360 (or from another emulator):
  // every profile package in it, and profile folders already unpacked.
  const bool is_zip = [&]() {
    std::ifstream file(package_path, std::ios::binary);
    char magic[4] = {};
    return file.read(magic, 4) && magic[0] == 'P' && magic[1] == 'K' && magic[2] == 3 &&
           magic[3] == 4;
  }();
  if (std::filesystem::is_directory(package_path, ec) || is_zip) {
    std::filesystem::path folder = package_path;
    std::filesystem::path unzipped;
    if (is_zip) {
      const std::vector<uint8_t> zip = xe::filesystem::ReadAllBytes(package_path);
      std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
      if (zip.empty() ||
          !ui::ios::ReadZipFiles(
              zip, [](const std::string& name) { return !name.ends_with("/"); }, &files) ||
          files.empty()) {
        *message = "That zip couldn't be read.";
        return false;
      }
      unzipped = std::filesystem::temp_directory_path(ec) /
                 fmt::format("profile-import-{:016X}", uint64_t(std::time(nullptr)));
      std::filesystem::remove_all(unzipped, ec);
      for (const auto& [name, data] : files) {
        if (name.find("..") != std::string::npos || name.starts_with("/") ||
            name.starts_with("__MACOSX")) {
          continue;
        }
        const std::filesystem::path out = unzipped / xe::to_path(name);
        std::filesystem::create_directories(out.parent_path(), ec);
        xe::filesystem::WriteAllBytes(out, data);
      }
      folder = unzipped;
    }
    const size_t count = ImportProfileFolder(folder, message);
    if (!unzipped.empty()) {
      std::filesystem::remove_all(unzipped, ec);
    }
    return count != 0;
  }

  // A profile copied from an Xbox 360: an STFS package holding the profile.
  return ImportStfsProfile(package_path, message);
}

bool EmulatorAppIOS::ProfileService::ImportStfsProfile(const std::filesystem::path& path,
                                                       std::string* message) {
  Emulator* emulator = app_->emulator_.get();
  const uint64_t xuid = ReadStfsProfileXuid(path);
  if (!xuid) {
    *message = "That file isn't a profile.";
    return false;
  }
  // Unpacked into content/<XUID>/FFFE07D1/00010000/<XUID>, the folder the
  // profile is opened from, so the package's file name must be its XUID.
  std::error_code ec;
  std::filesystem::path package_path = path;
  std::filesystem::path renamed;
  const std::string xuid_name = fmt::format("{:016X}", xuid);
  if (xe::path_to_utf8(path.filename()) != xuid_name) {
    renamed = std::filesystem::temp_directory_path(ec) /
              fmt::format("profile-package-{:016X}", uint64_t(std::time(nullptr))) / xuid_name;
    std::filesystem::create_directories(renamed.parent_path(), ec);
    std::filesystem::copy_file(path, renamed, std::filesystem::copy_options::overwrite_existing,
                               ec);
    if (ec) {
      *message = "The profile couldn't be imported.";
      return false;
    }
    package_path = renamed;
  }
  Emulator::ContentInstallEntry entry{package_path};
  const bool ok = InstallProfilePackage(emulator, entry);
  if (!renamed.empty()) {
    std::filesystem::remove_all(renamed.parent_path(), ec);
  }
  if (!ok) {
    *message = entry.installation_error_message_.empty() ? "The profile couldn't be imported."
                                                         : entry.installation_error_message_;
    return false;
  }
  // Kept so the profile can go back to a console as it came: its header,
  // gamer picture and Account.
  if (manager()) {
    kernel::xam::xbox360::KeepOriginalProfileFiles(
        ProfileFolder(xuid), kernel::xam::xbox360::ReadPackageHeader(path));
  }
  *message = "Imported the Xbox 360 profile.";
  return true;
}

size_t EmulatorAppIOS::ProfileService::ImportProfileFolder(const std::filesystem::path& folder,
                                                           std::string* message) {
  Emulator* emulator = app_->emulator_.get();
  std::error_code ec;
  size_t imported = 0;
  size_t failed = 0;
  std::vector<std::filesystem::path> packages;
  std::vector<std::pair<uint64_t, std::filesystem::path>> unpacked;
  for (auto it = std::filesystem::recursive_directory_iterator(
           folder, std::filesystem::directory_options::skip_permission_denied, ec);
       !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    if (it.depth() > 6) {
      it.disable_recursion_pending();
      continue;
    }
    const std::filesystem::path& path = it->path();
    const std::string name = xe::path_to_utf8(path.filename());
    if (it->is_regular_file(ec)) {
      if (ReadStfsProfileXuid(path)) {
        packages.push_back(path);
      } else if (name == "Account" && std::filesystem::exists(path.parent_path().parent_path()) &&
                 path.parent_path().filename().string().size() == 16) {
        // An unpacked profile: <XUID>/Account beside its GPDs.
        const std::string xuid_name = path.parent_path().filename().string();
        if (std::all_of(xuid_name.begin(), xuid_name.end(),
                        [](unsigned char c) { return std::isxdigit(c); })) {
          unpacked.emplace_back(xe::string_util::from_string<uint64_t>(xuid_name, true),
                                path.parent_path());
        }
      }
    }
  }
  for (const auto& package : packages) {
    std::string package_message;
    if (ImportStfsProfile(package, &package_message)) {
      ++imported;
    } else {
      ++failed;
    }
  }
  for (const auto& [xuid, source] : unpacked) {
    const std::filesystem::path target =
        emulator->content_root() / fmt::format("{:016X}", xuid) / "FFFE07D1" / "00010000" /
        fmt::format("{:016X}", xuid);
    if (std::filesystem::equivalent(source, target, ec)) {
      continue;
    }
    std::filesystem::create_directories(target, ec);
    std::filesystem::copy(source, target,
                          std::filesystem::copy_options::recursive |
                              std::filesystem::copy_options::overwrite_existing,
                          ec);
    if (ec) {
      ++failed;
    } else {
      ++imported;
      // Its picture and Account as they came, unless XeniOS already keeps
      // them in the folder.
      if (!kernel::xam::xbox360::HasOriginalGamerPicture(target) &&
          !kernel::xam::xbox360::IsGamerPictureCustom(target)) {
        kernel::xam::xbox360::KeepOriginalProfileFiles(target, {});
      }
    }
  }
  if (imported) {
    if (auto* profiles = manager()) {
      profiles->ReloadProfiles();
    }
  }
  if (!imported) {
    *message = failed ? "The profiles in that folder couldn't be imported."
                      : "No profile was found in that folder.";
  } else {
    *message = fmt::format("Imported {} profile{}{}.", imported, imported == 1 ? "" : "s",
                           failed ? fmt::format(" ({} couldn't be)", failed) : "");
  }
  return imported;
}

// ---- Xbox 360 transfer: console packages of profiles and saved games.

namespace xbox360 = kernel::xam::xbox360;

std::filesystem::path EmulatorAppIOS::ProfileService::ProfileFolder(uint64_t xuid) const {
  const std::string name = fmt::format("{:016X}", xuid);
  return app_->emulator_->content_root() / name / "FFFE07D1" / "00010000" / name;
}

// Outside Documents, so Files never shows it: KV.bin, decrypted.
static std::filesystem::path ConsoleKeyPath() {
  NSURL* support = [[NSFileManager defaultManager] URLsForDirectory:NSApplicationSupportDirectory
                                                          inDomains:NSUserDomainMask]
                       .firstObject;
  return std::filesystem::path(support.path.UTF8String) / "XeniOS" / "console_key" / "KV.bin";
}

bool EmulatorAppIOS::ProfileService::LoadKey(kernel::xam::stfs::ConsoleKey* key) const {
  return xbox360::LoadConsoleKey(ConsoleKeyPath(), key);
}

std::map<uint32_t, std::pair<std::u16string, std::vector<uint8_t>>>
EmulatorAppIOS::ProfileService::TitleInfo(uint64_t xuid) {
  std::map<uint32_t, std::pair<std::u16string, std::vector<uint8_t>>> titles;
  WithProfile(xuid, [&titles](kernel::xam::UserProfile& profile) {
    for (const auto* title : profile.dashboard_gpd().GetTitlesInfo()) {
      if (title->title_id == kernel::kDashboardID) {
        continue;
      }
      titles[title->title_id] = {profile.dashboard_gpd().GetTitleName(title->title_id),
                                 profile.GetTitleIcon(title->title_id)};
    }
  });
  return titles;
}

static std::string SignatureNote(const kernel::xam::stfs::ConsoleKey* key) {
  return key ? fmt::format("Signed with {}.", xbox360::DescribeConsoleKey(*key))
             : std::string("Not signed: for a modified console or an emulator.");
}

bool EmulatorAppIOS::ProfileService::ExportForXbox360(uint64_t xuid, bool include_saves,
                                                      bool sign, const std::string& zip_path,
                                                      std::string* message) {
  auto* profiles = manager();
  const auto* account = profiles ? profiles->GetAccount(xuid) : nullptr;
  if (!account) {
    *message = "Profiles are still loading. Try again in a moment.";
    return false;
  }
  kernel::xam::stfs::ConsoleKey key;
  if (sign && !LoadKey(&key)) {
    *message = "No console key is installed.";
    return false;
  }
  const kernel::xam::stfs::ConsoleKey* key_used = sign ? &key : nullptr;
  std::vector<uint8_t> package;
  std::string note, error;
  if (!xbox360::BuildProfilePackage(ProfileFolder(xuid), xuid, key_used, &package, &note,
                                    &error)) {
    *message = "The profile couldn't be packaged. " + error;
    return false;
  }
  const std::string xuid_name = fmt::format("{:016X}", xuid);
  xbox360::ZipWriter zip(xe::to_path(zip_path));
  if (!zip.ok() ||
      !zip.Add(xbox360::ContentPath(xuid, kernel::kDashboardID, xbox360::kProfileContentType,
                                    xuid_name),
               package)) {
    *message = "The export couldn't be written.";
    return false;
  }
  size_t saves_added = 0, saves_failed = 0;
  if (include_saves) {
    const auto titles = TitleInfo(xuid);
    for (const auto& save : xbox360::ListSaveGames(app_->emulator_->content_root(), xuid)) {
      const auto it = titles.find(save.title_id);
      std::vector<uint8_t> save_package;
      if (xbox360::BuildSavePackage(app_->emulator_->content_root(), xuid, save, xuid,
                                    it != titles.end() ? it->second.first : std::u16string(),
                                    it != titles.end() ? it->second.second
                                                       : std::vector<uint8_t>(),
                                    key_used, &save_package, &error) &&
          zip.Add(xbox360::ContentPath(xuid, save.title_id, xbox360::kSavedGameContentType,
                                       save.file_name),
                  save_package)) {
        ++saves_added;
      } else {
        ++saves_failed;
      }
    }
  }
  if (!zip.Finish()) {
    *message = "The export couldn't be written.";
    return false;
  }
  *message = fmt::format("Exported {}", account->GetGamertagString());
  if (include_saves) {
    *message += fmt::format(" and {} saved game{}", saves_added, saves_added == 1 ? "" : "s");
    if (saves_failed) {
      *message += fmt::format(" ({} couldn't be)", saves_failed);
    }
  }
  *message += ". " + SignatureNote(key_used);
  if (!note.empty()) {
    *message += " " + note;
  }
  return true;
}

bool EmulatorAppIOS::ProfileService::HasOriginalGamerPicture(uint64_t xuid) {
  return manager() && xbox360::HasOriginalGamerPicture(ProfileFolder(xuid)) &&
         xbox360::IsGamerPictureCustom(ProfileFolder(xuid));
}

bool EmulatorAppIOS::ProfileService::RestoreOriginalGamerPicture(uint64_t xuid) {
  if (!manager()) {
    return false;
  }
  const std::filesystem::path folder = ProfileFolder(xuid);
  std::vector<uint8_t> picture, picture_small;
  if (!xbox360::ReadOriginalGamerPicture(folder, &picture, &picture_small)) {
    return false;
  }
  const bool ok = WithProfile(xuid, [&](kernel::xam::UserProfile& profile) {
    profile.SetGamerPicture(picture, picture_small);
  });
  if (ok) {
    xbox360::AfterGamerPictureRestored(folder);
  }
  return ok;
}

static ui::IOSSaveGame ToIOSSave(const xbox360::SaveGame& save) {
  ui::IOSSaveGame out;
  out.title_id = save.title_id;
  out.file_name = save.file_name;
  out.display_name = xe::to_utf8(save.display_name);
  out.size = save.size;
  out.modified = save.modified;
  out.thumbnail = save.thumbnail;
  return out;
}

// The save on disk that |save| names, with its display name as stored.
static bool FindSave(const std::filesystem::path& content_root, uint64_t xuid,
                     const ui::IOSSaveGame& save, xbox360::SaveGame* out) {
  for (auto& found : xbox360::ListSaveGames(content_root, xuid)) {
    if (found.title_id == save.title_id && found.file_name == save.file_name) {
      *out = std::move(found);
      return true;
    }
  }
  return false;
}

std::vector<ui::IOSSaveGame> EmulatorAppIOS::ProfileService::ListSaves(uint64_t xuid) {
  std::vector<ui::IOSSaveGame> saves;
  if (!manager()) {
    return saves;
  }
  const auto titles = TitleInfo(xuid);
  for (const auto& save : xbox360::ListSaveGames(app_->emulator_->content_root(), xuid)) {
    ui::IOSSaveGame out = ToIOSSave(save);
    const auto it = titles.find(save.title_id);
    if (it != titles.end() && !it->second.first.empty()) {
      out.game_name = xe::to_utf8(it->second.first);
    } else {
      out.game_name = xe::to_utf8(save.title_name);
    }
    saves.push_back(std::move(out));
  }
  return saves;
}

std::vector<ui::IOSSavePackage> EmulatorAppIOS::ProfileService::InspectSavePackages(
    const std::string& path, std::string* message) {
  std::vector<ui::IOSSavePackage> packages;
  std::error_code ec;
  if (!save_import_folder_.empty()) {
    std::filesystem::remove_all(save_import_folder_, ec);
    save_import_folder_.clear();
  }
  std::filesystem::path root = xe::to_path(path);
  const bool is_zip = [&]() {
    std::ifstream file(root, std::ios::binary);
    char magic[4] = {};
    return file.read(magic, 4) && magic[0] == 'P' && magic[1] == 'K' && magic[2] == 3 &&
           magic[3] == 4;
  }();
  // A copy of every file, so the picked one can go once this returns.
  save_import_folder_ = std::filesystem::temp_directory_path(ec) /
                        fmt::format("save-import-{:016X}", uint64_t(std::time(nullptr)));
  std::filesystem::remove_all(save_import_folder_, ec);
  std::filesystem::create_directories(save_import_folder_, ec);
  if (is_zip) {
    const std::vector<uint8_t> zip = xe::filesystem::ReadAllBytes(root);
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
    if (zip.empty() ||
        !ui::ios::ReadZipFiles(
            zip, [](const std::string& name) { return !name.ends_with("/"); }, &files)) {
      *message = "That zip couldn't be read.";
      return packages;
    }
    for (const auto& [name, data] : files) {
      if (name.find("..") != std::string::npos || name.starts_with("/") ||
          name.starts_with("__MACOSX")) {
        continue;
      }
      const std::filesystem::path out = save_import_folder_ / xe::to_path(name);
      std::filesystem::create_directories(out.parent_path(), ec);
      xe::filesystem::WriteAllBytes(out, data);
    }
  } else if (std::filesystem::is_directory(root, ec)) {
    std::filesystem::copy(root, save_import_folder_ / root.filename(),
                          std::filesystem::copy_options::recursive, ec);
  } else {
    std::filesystem::copy_file(root, save_import_folder_ / root.filename(), ec);
  }

  size_t profiles = 0, other = 0;
  for (auto it = std::filesystem::recursive_directory_iterator(
           save_import_folder_, std::filesystem::directory_options::skip_permission_denied, ec);
       !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    if (!it->is_regular_file(ec)) {
      continue;
    }
    const std::vector<uint8_t> header = xbox360::ReadPackageHeader(it->path());
    if (header.empty()) {
      continue;
    }
    const uint32_t type = xbox360::PackageContentType(header);
    if (type == xbox360::kSavedGameContentType) {
      ui::IOSSavePackage package;
      package.path = xe::path_to_utf8(it->path());
      package.title_id = xbox360::PackageTitleId(header);
      package.file_name = xe::path_to_utf8(it->path().filename());
      package.display_name = xe::to_utf8(xbox360::PackageDisplayName(header));
      if (package.display_name.empty()) {
        package.display_name = package.file_name;
      }
      package.profile_id = xbox360::PackageProfileId(header);
      packages.push_back(std::move(package));
    } else if (type == xbox360::kProfileContentType) {
      ++profiles;
    } else {
      ++other;
    }
  }
  if (packages.empty()) {
    *message = profiles ? "There are no saved games there, only a profile. Import it from "
                          "Profiles > Import Profile."
                        : "No Xbox 360 saved games were found there.";
  } else if (profiles || other) {
    *message = fmt::format("Left out: {}{}{}.", profiles ? fmt::format("{} profile{}", profiles,
                                                                      profiles == 1 ? "" : "s")
                                                         : "",
                           profiles && other ? " and " : "",
                           other ? fmt::format("{} other package{}", other, other == 1 ? "" : "s")
                                 : "");
  }
  return packages;
}

bool EmulatorAppIOS::ProfileService::ImportSavePackages(
    const std::vector<ui::IOSSavePackage>& packages, uint64_t xuid, bool replace_existing,
    std::string* message) {
  auto* profiles = manager();
  if (!profiles || !profiles->GetAccount(xuid)) {
    *message = "That profile wasn't found.";
    return false;
  }
  Emulator* emulator = app_->emulator_.get();
  const std::filesystem::path& content_root = emulator->content_root();
  const bool game_running = app_->emulator_thread_running_.load(std::memory_order_acquire) &&
                            emulator->is_title_open();
  const uint32_t running_title = game_running ? emulator->kernel_state()->title_id() : 0;
  size_t imported = 0, skipped = 0, failed = 0, busy = 0;
  std::error_code ec;
  for (const auto& package : packages) {
    if (game_running && package.title_id == running_title) {
      ++busy;
      continue;
    }
    const std::filesystem::path folder =
        xbox360::SaveGameFolder(content_root, xuid, package.title_id, package.file_name);
    if (std::filesystem::exists(folder, ec)) {
      if (!replace_existing) {
        ++skipped;
        continue;
      }
      xbox360::SaveGame existing;
      existing.title_id = package.title_id;
      existing.file_name = package.file_name;
      xbox360::DeleteSaveGame(content_root, xuid, existing);
    }
    const std::filesystem::path path = xe::to_path(package.path);
    Emulator::ContentInstallEntry entry{path};
    if (XFAILED(emulator->ProcessContentPackageHeader(path, entry)) ||
        entry.installation_state_ == Emulator::InstallState::failed) {
      ++failed;
      continue;
    }
    // Into the chosen profile, whichever profile the console saved it for.
    entry.data_installation_path_ =
        fmt::format("{:016X}/{:08X}/{:08X}/{}", xuid, package.title_id,
                    xbox360::kSavedGameContentType, package.file_name);
    entry.header_installation_path_ =
        fmt::format("{:016X}/{:08X}/Headers/{:08X}/{}", xuid, package.title_id,
                    xbox360::kSavedGameContentType, package.file_name);
    if (XFAILED(emulator->InstallContentPackage(path, entry)) ||
        entry.installation_state_ != Emulator::InstallState::installed) {
      ++failed;
      continue;
    }
    xbox360::KeepOriginalSaveHeader(content_root, xuid, package.title_id, package.file_name,
                                    xbox360::ReadPackageHeader(path));
    ++imported;
  }
  if (!save_import_folder_.empty()) {
    std::filesystem::remove_all(save_import_folder_, ec);
    save_import_folder_.clear();
  }
  *message = fmt::format("Imported {} saved game{}", imported, imported == 1 ? "" : "s");
  if (skipped) {
    *message += fmt::format(", kept {} already there", skipped);
  }
  if (busy) {
    *message += fmt::format(", left {} for the game that's running (quit it first)", busy);
  }
  if (failed) {
    *message += fmt::format(", {} couldn't be read", failed);
  }
  *message += ".";
  return imported != 0;
}

bool EmulatorAppIOS::ProfileService::ExportSaves(uint64_t xuid,
                                                 const std::vector<ui::IOSSaveGame>& saves,
                                                 uint64_t sign_as, bool sign,
                                                 const std::string& zip_path,
                                                 std::string* message) {
  auto* profiles = manager();
  if (!profiles || !profiles->GetAccount(sign_as)) {
    *message = "That profile wasn't found.";
    return false;
  }
  kernel::xam::stfs::ConsoleKey key;
  if (sign && !LoadKey(&key)) {
    *message = "No console key is installed.";
    return false;
  }
  const kernel::xam::stfs::ConsoleKey* key_used = sign ? &key : nullptr;
  const std::filesystem::path& content_root = app_->emulator_->content_root();
  const auto titles = TitleInfo(xuid);
  xbox360::ZipWriter zip(xe::to_path(zip_path));
  size_t added = 0, failed = 0;
  std::string error;
  for (const auto& wanted : saves) {
    xbox360::SaveGame save;
    std::vector<uint8_t> package;
    const auto it = titles.find(wanted.title_id);
    if (FindSave(content_root, xuid, wanted, &save) &&
        xbox360::BuildSavePackage(
            content_root, xuid, save, sign_as,
            it != titles.end() ? it->second.first : xe::to_utf16(wanted.game_name),
            it != titles.end() ? it->second.second : std::vector<uint8_t>(), key_used, &package,
            &error) &&
        zip.Add(xbox360::ContentPath(sign_as, save.title_id, xbox360::kSavedGameContentType,
                                     save.file_name),
                package)) {
      ++added;
    } else {
      ++failed;
    }
  }
  if (!zip.Finish() || !added) {
    *message = error.empty() ? "The saves couldn't be exported." : error;
    return false;
  }
  *message = fmt::format("Exported {} saved game{} for {}", added, added == 1 ? "" : "s",
                         profiles->GetAccount(sign_as)->GetGamertagString());
  if (failed) {
    *message += fmt::format(" ({} couldn't be)", failed);
  }
  *message += ". " + SignatureNote(key_used);
  return true;
}

bool EmulatorAppIOS::ProfileService::CopySave(uint64_t from_xuid, const ui::IOSSaveGame& save,
                                              uint64_t to_xuid, bool move,
                                              std::string* message) {
  auto* profiles = manager();
  if (!profiles || !profiles->GetAccount(to_xuid)) {
    *message = "That profile wasn't found.";
    return false;
  }
  xbox360::SaveGame found;
  if (!FindSave(app_->emulator_->content_root(), from_xuid, save, &found)) {
    *message = "The save wasn't found.";
    return false;
  }
  if (!xbox360::CopySaveGame(app_->emulator_->content_root(), from_xuid, found, to_xuid, move,
                             message)) {
    return false;
  }
  *message = fmt::format("{} to {}.", move ? "Moved" : "Copied",
                         profiles->GetAccount(to_xuid)->GetGamertagString());
  return true;
}

bool EmulatorAppIOS::ProfileService::DeleteSave(uint64_t xuid, const ui::IOSSaveGame& save) {
  if (!manager()) {
    return false;
  }
  xbox360::SaveGame found;
  return FindSave(app_->emulator_->content_root(), xuid, save, &found) &&
         xbox360::DeleteSaveGame(app_->emulator_->content_root(), xuid, found);
}

std::string EmulatorAppIOS::ProfileService::ConsoleKeyDescription() {
  kernel::xam::stfs::ConsoleKey key;
  return LoadKey(&key) ? xbox360::DescribeConsoleKey(key) : std::string();
}

ui::IOSConsoleKeyResult EmulatorAppIOS::ProfileService::InstallConsoleKey(
    const std::string& path, const std::string& cpu_key, std::string* message) {
  const std::vector<uint8_t> keyvault = xe::filesystem::ReadAllBytes(xe::to_path(path));
  kernel::xam::stfs::ConsoleKey key;
  std::vector<uint8_t> decrypted;
  switch (xbox360::ReadConsoleKey(keyvault, cpu_key, &key, &decrypted)) {
    case xbox360::ConsoleKeyResult::kOk:
      break;
    case xbox360::ConsoleKeyResult::kNeedsCpuKey:
      *message = cpu_key.empty()
                     ? "That keyvault is encrypted. Type the console's CPU key to read it."
                     : "That CPU key doesn't open this keyvault. Check its 32 digits.";
      return ui::IOSConsoleKeyResult::kNeedsCpuKey;
    case xbox360::ConsoleKeyResult::kFailed:
      *message = cpu_key.empty() ? "That file isn't a console keyvault (KV.bin)."
                                 : "That CPU key doesn't open this keyvault.";
      return ui::IOSConsoleKeyResult::kFailed;
  }
  const std::filesystem::path target = ConsoleKeyPath();
  std::error_code ec;
  std::filesystem::create_directories(target.parent_path(), ec);
  if (!xe::filesystem::WriteAllBytes(target, decrypted)) {
    *message = "The key couldn't be saved.";
    return ui::IOSConsoleKeyResult::kFailed;
  }
  // Kept out of device backups.
  NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:target.c_str()]];
  [url setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
  *message = "Exports are now signed with " + xbox360::DescribeConsoleKey(key) + ".";
  return ui::IOSConsoleKeyResult::kInstalled;
}

bool EmulatorAppIOS::ProfileService::RemoveConsoleKey() {
  std::error_code ec;
  std::filesystem::remove(ConsoleKeyPath(), ec);
  return !ec;
}

bool EmulatorAppIOS::EnsureProfileServicesReady() {
  if (emulator_ && emulator_->kernel_state() && emulator_->kernel_state()->xam_state()) {
    return true;
  }

  if (!shutting_down_.load(std::memory_order_acquire) &&
      !emulator_thread_running_.load(std::memory_order_acquire) &&
      !emulator_initialized_.load(std::memory_order_acquire)) {
    StartEmulatorThread({}, false);
  }

  // Do not block here; callers may execute on UI-sensitive paths.
  return emulator_ && emulator_->kernel_state() &&
         emulator_->kernel_state()->xam_state();
}

std::filesystem::path EmulatorAppIOS::GetIOSStorageRoot() const {
#if XE_PLATFORM_IOS
  // On iOS, use the app's Documents directory as the storage root.
  // This is accessible via Files.app and iTunes file sharing.
  @autoreleasepool {
    NSArray* paths = NSSearchPathForDirectoriesInDomains(
        NSDocumentDirectory, NSUserDomainMask, YES);
    if (paths.count > 0) {
      NSString* documents_path = paths[0];
      return std::filesystem::path([documents_path UTF8String]);
    }
    return std::filesystem::path([NSHomeDirectory() UTF8String]) / "Documents";
  }
#else
  return xe::filesystem::GetUserFolder() / "Xenia";
#endif
}

bool EmulatorAppIOS::OnInitialize() {
  // Set up storage paths.
  std::filesystem::path storage_root = cvars::storage_root;
  if (storage_root.empty()) {
    storage_root = GetIOSStorageRoot();
  }
  storage_root = std::filesystem::absolute(storage_root);

  // Create storage directories if they don't exist.
  std::filesystem::create_directories(storage_root);
  XELOGI("iOS: Storage root: {}", storage_root);

  config::SetupConfig(storage_root);
  XeniaRefreshDeveloperMode();
  XeniaPrepareUIAssets();

  // Metal performance HUD options (Settings > Display), for Metal to read when
  // it starts, which is later than this. main() turned the HUD on before the
  // config was read. Unsupported MTL_HUD_* values are ignored by Metal.
  // Developer Mode off hides the HUD whatever its own setting says.
  if (cvars::metal_hud && xe::IsDeveloperMode()) {
    if (!cvars::metal_hud_elements.empty()) {
      setenv("MTL_HUD_ELEMENTS", cvars::metal_hud_elements.c_str(), 1);
    }
    if (!cvars::metal_hud_alignment.empty()) {
      setenv("MTL_HUD_ALIGNMENT", cvars::metal_hud_alignment.c_str(), 1);
    }
  } else {
    unsetenv("MTL_HUD_ENABLED");
  }

  std::filesystem::path content_root = cvars::content_root;
  if (content_root.empty()) {
    content_root = storage_root / "content";
  } else if (!content_root.is_absolute()) {
    content_root = storage_root / content_root;
  }
  content_root = std::filesystem::absolute(content_root);
  std::filesystem::create_directories(content_root);
  XELOGI("iOS: Content root: {}", content_root);

  std::filesystem::path cache_root = cvars::cache_root;
  if (cache_root.empty()) {
#if XE_PLATFORM_IOS
    @autoreleasepool {
      NSArray* cache_paths = NSSearchPathForDirectoriesInDomains(
          NSCachesDirectory, NSUserDomainMask, YES);
      if (cache_paths.count > 0) {
        cache_root = std::filesystem::path(
            [cache_paths[0] UTF8String]) / "xenia";
      } else {
        cache_root = storage_root / "cache_host";
      }
    }
#else
    cache_root = storage_root / "cache_host";
#endif
  } else if (!cache_root.is_absolute()) {
    cache_root = storage_root / cache_root;
  }
  cache_root = std::filesystem::absolute(cache_root);
  std::filesystem::create_directories(cache_root);
  XELOGI("iOS: Cache root: {}", cache_root);

  // Shaders go outside the app's container where the build may write there
  // (TrollStore, no-sandbox), so they survive deleting and reinstalling the
  // app. A cache_root set by the user is used as it is.
  const std::filesystem::path shader_cache_root =
      xe::ui::ios::ResolveShaderCacheRoot(cache_root, cvars::cache_root.empty());
  XELOGI("iOS: Shader cache root: {}{}", shader_cache_root,
         xe::ui::ios::IsShaderCachePersistent() ? " (kept when the app is deleted)" : "");
  if (!xe::ui::ios::IsShaderCachePersistent()) {
    const std::string& failure = xe::ui::ios::PersistentShaderCacheFailure();
    XELOGW("iOS: Shader cache stays in the app's container, not kept across "
           "reinstalls ({})",
           failure.empty() ? std::string("cache_root is set in the config")
                           : failure);
  }

  // Create the emulator instance.
  emulator_ =
      std::make_unique<Emulator>("", storage_root, content_root, cache_root);
  patch_service_.local_dir = storage_root / "patches";
  patch_service_.database_dir = storage_root / "game-patches";
  @autoreleasepool {
    NSString* resources = [NSBundle mainBundle].resourcePath;
    if (resources) {
      patch_service_.builtin_dir = std::filesystem::path(resources.UTF8String) / "patches";
    }
  }
  patch_service_.UseDirectories();
  emulator_->set_shader_cache_root(shader_cache_root);

  // iOS title-to-title relaunch flow:
  // 1. XamLoaderLaunchTitle invokes this callback with relaunch parameters.
  // 2. We queue the resolved target and preserve launch metadata in cvars.
  // 3. XamLoaderLaunchTitle then terminates the current title.
  // 4. Emulator thread exit triggers StartQueuedLaunchIfIdle().
  emulator_->set_on_launch_new_title(
      [this](const std::string& host_path, const std::string& launch_module,
             uint32_t launch_flags, const std::string& launch_data_hex) {
        if (shutting_down_.load(std::memory_order_acquire)) {
          XELOGW("iOS: Ignoring title relaunch request while shutting down");
          return;
        }

        std::filesystem::path relaunch_target;
        if (!host_path.empty()) {
          relaunch_target = std::filesystem::path(host_path);
        }
        if (!launch_module.empty()) {
          std::filesystem::path launch_module_path(launch_module);
          const std::string relaunch_extension =
              relaunch_target.extension().string();
          const bool relaunch_target_is_xex =
              xe_strcasecmp(relaunch_extension.c_str(), ".xex") == 0;
          std::error_code relaunch_target_error;
          const bool relaunch_target_is_directory =
              std::filesystem::is_directory(relaunch_target,
                                            relaunch_target_error);
          if (relaunch_target.empty()) {
            relaunch_target = launch_module_path;
          } else if (relaunch_target_is_xex) {
            relaunch_target = relaunch_target.parent_path() / launch_module_path;
          } else if (relaunch_target_is_directory) {
            relaunch_target = relaunch_target / launch_module_path;
          }
          // Otherwise the target is a container (a GoD or STFS package, .iso
          // or .zar) with the module inside it: launch the container, and its
          // launch finds the module from cvars::launch_module, set below (as
          // XeniOS HEAD). Call of Duty: Black Ops relaunches its own
          // default.xex from its package; appending the module made a path
          // inside the package file, which failed with C00000BB.
        }
        relaunch_target = relaunch_target.lexically_normal();
        if (relaunch_target.empty()) {
          XELOGW("iOS: Ignoring title relaunch request with empty target "
                 "(host_path='{}', launch_module='{}')",
                 host_path, launch_module);
          return;
        }

        {
          std::lock_guard<std::mutex> lock(launch_mutex_);
          queued_launch_path_ = relaunch_target;
        }

        cvars::launch_module = launch_module;
        cvars::launch_flags = launch_flags;
        cvars::launch_data = launch_data_hex;

        XELOGI("iOS: Queued title relaunch target='{}' module='{}' flags={} "
               "data_len={}",
               relaunch_target.string(), launch_module, launch_flags,
               launch_data_hex.size());
      });

  emulator_->on_launch.AddListener(
      [](uint32_t title_id, const std::string_view title_name) {
        if (title_id == 0 || title_name.empty()) {
          return;
        }
        @autoreleasepool {
          NSString* caches = NSSearchPathForDirectoriesInDomains(
              NSCachesDirectory, NSUserDomainMask, YES)
                                 .firstObject;
          if (!caches) {
            return;
          }
          NSString* path =
              [caches stringByAppendingPathComponent:@"title-names.plist"];
          NSMutableDictionary* dict =
              [NSMutableDictionary dictionaryWithContentsOfFile:path];
          if (!dict) {
            dict = [NSMutableDictionary dictionary];
          }
          NSString* key = [NSString stringWithFormat:@"%08x", title_id];
          NSString* value = [[NSString alloc] initWithBytes:title_name.data()
                                                     length:title_name.size()
                                                   encoding:NSUTF8StringEncoding];
          if (value && key) {
            [dict setObject:value forKey:key];
            [dict writeToFile:path atomically:YES];
          }
          [value release];
        }
      });

  // Create the display window from the Metal view in the app context.
  window_ = ui::Window::Create(app_context(), "Xenia", 1280, 720, true);
  if (!window_ || !window_->Open()) {
    XELOGE("iOS: Failed to create or open display window");
    return false;
  }

  XELOGI("iOS: Display window created ({}x{})",
         window_->GetActualPhysicalWidth(),
         window_->GetActualPhysicalHeight());

  // Register callbacks with the app context.
  auto& ios_context =
      static_cast<ui::IOSWindowedAppContext&>(app_context());

  // Forward layout changes (rotation, resize) to the window.
  ios_context.set_layout_changed_callback([this]() {
    if (window_) {
      static_cast<ui::iOSWindow*>(window_.get())->HandleSizeChange();
    }
  });

  ios_context.set_game_launch_callback(
      [this](const std::string& path) {
        if (shutting_down_.load(std::memory_order_acquire)) {
          XELOGW("iOS: Ignoring game launch request while shutting down");
          return;
        }

        if (path.empty()) {
          XELOGI("iOS: Profile services init requested");
        } else {
          XELOGI("iOS: Game launch requested: {}", path);
        }
        auto game_path = std::filesystem::path(path);
        if (!game_path.empty()) {
          // User-driven launches should not reuse prior relaunch metadata.
          cvars::launch_module = "";
          cvars::launch_flags = 0;
          cvars::launch_data = "";
        }

        bool should_queue_launch = false;
        {
          std::lock_guard<std::mutex> lock(launch_mutex_);
          if (title_update_install_in_progress_) {
            XELOGW("iOS: Ignoring game launch while title update installation "
                   "is in progress");
            return;
          }
          if (emulator_thread_running_.load(std::memory_order_acquire)) {
            queued_launch_path_ = game_path;
            should_queue_launch = true;
          }
        }
        if (should_queue_launch) {
          XELOGI("iOS: Emulator thread is running; queued launch '{}'", game_path.string());
          RequestGameStop("Queued launch");
          return;
        }

        const bool require_cpu_backend = !game_path.empty();
        StartEmulatorThread(std::move(game_path), require_cpu_backend);
      });

  ios_context.set_game_terminate_callback([this]() {
    return RequestGameStop("TerminateCurrentGame");
  });

  ios_context.set_title_update_install_callback(
      [this](const std::string& package_path, std::string* status_out,
             bool* not_title_update_out) {
        auto set_status = [&](const std::string& status) {
          if (status_out) {
            *status_out = status;
          }
        };
        auto set_not_title_update = [&](bool not_title_update) {
          if (not_title_update_out) {
            *not_title_update_out = not_title_update;
          }
        };
        set_not_title_update(false);

        if (package_path.empty()) {
          set_status("No title update package selected.");
          return false;
        }
        if (shutting_down_.load(std::memory_order_acquire)) {
          set_status("App is shutting down.");
          return false;
        }

        {
          std::lock_guard<std::mutex> lock(launch_mutex_);
          if (!emulator_) {
            set_status("Emulator is not initialized.");
            return false;
          }
          if (title_update_install_in_progress_) {
            set_status("Another title update installation is already running.");
            return false;
          }
          if (emulator_thread_running_.load(std::memory_order_acquire)) {
            set_status("Stop the current game before installing a title update.");
            return false;
          }
          title_update_install_in_progress_ = true;
        }

        struct TitleUpdateInstallScope {
          EmulatorAppIOS* app = nullptr;
          ~TitleUpdateInstallScope() {
            if (!app) {
              return;
            }
            std::lock_guard<std::mutex> lock(app->launch_mutex_);
            app->title_update_install_in_progress_ = false;
          }
        } install_scope{this};

        if (!EnsureProfileServicesReady()) {
          set_status(
              "Profile services are still initializing. Please try again.");
          return false;
        }

        Emulator::ContentInstallEntry entry{std::filesystem::path(package_path)};
        X_STATUS parse_status = X_STATUS_UNSUCCESSFUL;
        X_STATUS install_status = X_STATUS_UNSUCCESSFUL;
        {
          std::lock_guard<std::mutex> lock(launch_mutex_);
          if (shutting_down_.load(std::memory_order_acquire)) {
            set_status("App is shutting down.");
            return false;
          }
          if (!emulator_) {
            set_status("Emulator is unavailable.");
            return false;
          }
          parse_status =
              emulator_->ProcessContentPackageHeader(entry.path_, entry);
        }
        if (XFAILED(parse_status) ||
            entry.installation_state_ == Emulator::InstallState::failed) {
          set_not_title_update(true);
          set_status("Selected file is not a title update package.");
          return false;
        }

        if (entry.content_type_ != XContentType::kInstaller) {
          set_not_title_update(true);
          set_status("Selected file is not a title update package.");
          return false;
        }

        {
          std::lock_guard<std::mutex> lock(launch_mutex_);
          if (shutting_down_.load(std::memory_order_acquire)) {
            set_status("App is shutting down.");
            return false;
          }
          if (!emulator_) {
            set_status("Emulator is unavailable.");
            return false;
          }
          install_status = emulator_->InstallContentPackage(entry.path_, entry);
        }
        if (XFAILED(install_status) ||
            entry.installation_state_ != Emulator::InstallState::installed) {
          std::string reason = entry.installation_error_message_.empty()
                                   ? "Title update installation failed."
                                   : entry.installation_error_message_;
          set_status(reason);
          return false;
        }

        const std::string installed_name =
            entry.name_.empty()
                ? std::filesystem::path(package_path).filename().string()
                : entry.name_;
        set_status("Installed title update: " + installed_name);
        return true;
      });

  ios_context.set_controller_state_callback(
      [this](uint32_t user_index, hid::X_INPUT_STATE* out_state) {
        std::lock_guard<std::mutex> lock(launch_mutex_);
        if (!out_state || !emulator_ || !emulator_->input_system()) {
          return false;
        }
        return emulator_->input_system()->GetStateForUI(user_index, 1,
                                                        out_state) ==
               X_ERROR_SUCCESS;
      });

  // One count in XAM's dialog counter while the app's UI covers the game, on
  // the kernel state it was taken on.
  ios_context.set_system_ui_callback(
      [this, counted = static_cast<kernel::KernelState*>(nullptr)](bool active) mutable {
        std::lock_guard<std::mutex> lock(launch_mutex_);
        kernel::KernelState* kernel_state = emulator_ ? emulator_->kernel_state() : nullptr;
        if (counted && counted != kernel_state) {
          counted = nullptr;
        }
        if (!kernel_state || !kernel_state->xam_state() || active == (counted != nullptr)) {
          return;
        }
        if (active) {
          ++kernel_state->xam_state()->xam_dialogs_shown_;
          counted = kernel_state;
        } else {
          --kernel_state->xam_state()->xam_dialogs_shown_;
          counted = nullptr;
        }
        kernel_state->BroadcastNotification(kXNotificationSystemUI, active ? 1 : 0);
      });

  ios_context.set_profile_service(&profile_service_);
  ios_context.set_patch_service(&patch_service_);

  ios_context.set_profiles_list_callback([this]() {
    std::vector<ui::IOSProfileSummary> profiles;
    if (!emulator_ || !emulator_->kernel_state() || !emulator_->kernel_state()->xam_state()) {
      return profiles;
    }
    auto* profile_manager = emulator_->kernel_state()->xam_state()->profile_manager();
    if (!profile_manager) {
      return profiles;
    }
    const auto* accounts = profile_manager->GetAccounts();
    profiles.reserve(accounts->size());
    for (const auto& [xuid, account] : *accounts) {
      ui::IOSProfileSummary summary;
      summary.xuid = xuid;
      summary.gamertag = account.GetGamertagString();
      uint8_t slot = profile_manager->GetUserIndexAssignedToProfile(xuid);
      summary.signed_in = slot < XUserMaxUserCount;
      summary.signed_in_slot = slot;
      summary.live_enabled = account.IsLiveEnabled();
      profiles.push_back(std::move(summary));
    }
    std::sort(profiles.begin(), profiles.end(),
              [](const ui::IOSProfileSummary& a, const ui::IOSProfileSummary& b) {
                return a.gamertag < b.gamertag;
              });
    return profiles;
  });

  ios_context.set_profile_create_callback([this](const std::string& gamertag) -> uint64_t {
    if (!emulator_ || !EnsureProfileServicesReady()) {
      return uint64_t(0);
    }
    auto* profile_manager = emulator_->kernel_state()->xam_state()->profile_manager();
    if (!profile_manager) {
      return uint64_t(0);
    }
    if (!xe::kernel::xam::ProfileManager::IsGamertagValid(gamertag)) {
      return uint64_t(0);
    }

    std::set<uint64_t> before_ids;
    for (const auto& [xuid, account] : *profile_manager->GetAccounts()) {
      before_ids.insert(xuid);
    }

    if (!profile_manager->CreateProfile(gamertag, false)) {
      return uint64_t(0);
    }

    for (const auto& [xuid, account] : *profile_manager->GetAccounts()) {
      if (!before_ids.contains(xuid)) {
        return xuid;
      }
    }
    return uint64_t(0);
  });

  ios_context.set_profile_sign_in_callback([this](uint64_t xuid) {
    if (!emulator_ || !emulator_->kernel_state() || !emulator_->kernel_state()->xam_state()) {
      return false;
    }
    auto* profile_manager = emulator_->kernel_state()->xam_state()->profile_manager();
    if (!profile_manager || !profile_manager->GetAccount(xuid)) {
      return false;
    }

    for (uint8_t slot = 0; slot < XUserMaxUserCount; ++slot) {
      if (profile_manager->GetProfile(slot)) {
        profile_manager->Logout(slot, false);
      }
    }
    profile_manager->Login(xuid, 0, true);
    return profile_manager->GetProfile(xuid) != nullptr;
  });

  XELOGI("iOS: Build {}@{} #{} on {}", XE_BUILD_BRANCH, XE_BUILD_COMMIT_SHORT,
         XE_BUILD_NUMBER, XE_BUILD_DATE);
  {
    // What the CI workflow stamped into Info.plist: the app version and build,
    // and the run, pull request, branch and commit it was built from.
    NSDictionary* info = [[NSBundle mainBundle] infoDictionary];
    auto info_string = [info](NSString* key) -> std::string {
      id value = info[key];
      if ([value isKindOfClass:[NSString class]]) {
        return std::string([(NSString*)value UTF8String]);
      }
      if ([value respondsToSelector:@selector(stringValue)]) {
        return std::string([[value stringValue] UTF8String]);
      }
      return std::string();
    };
    XELOGI(
        "iOS: XeniOS {} build {}; CI run {} (id {}, attempt {}); pull request {} "
        "\"{}\"; branch {}; commit {}; built {}",
        info_string(@"CFBundleShortVersionString"), info_string(@"CFBundleVersion"),
        info_string(@"XeniOSCIRunNumber"), info_string(@"XeniOSCIRunId"),
        info_string(@"XeniOSCIRunAttempt"), info_string(@"XeniOSCIPullRequest"),
        info_string(@"XeniOSCIPullRequestTitle"), info_string(@"XeniOSCIBranch"),
        info_string(@"XeniOSCICommit"), info_string(@"XeniOSCIBuildDate"));
  }
  XELOGI("iOS: EmulatorAppIOS initialized successfully");
  return true;
}

bool EmulatorAppIOS::RequestGameStop(const char* reason) {
  if (!emulator_ || !emulator_thread_running_.load(std::memory_order_acquire)) {
    game_stop_requested_.store(false, std::memory_order_release);
    return false;
  }
  if (game_stop_requested_.exchange(true, std::memory_order_acq_rel)) {
    XELOGI("iOS: {} already in progress", reason ? reason : "Game stop");
    return true;
  }

  XELOGI("iOS: {} requested", reason ? reason : "Game stop");
  // What every guest thread was doing when the game was stopped, to find
  // the thread a hang or loop was waiting on.
  XELOGW("iOS: guest threads at {}:", reason ? reason : "game stop");
  xe::kernel::shim::LogKernelCallThreads();
  // And the file operations that led up to it: a loader waiting for data
  // shows the last read it issued and how that read completed.
  xe::kernel::shim::LogGuestFileOps();
  const X_STATUS terminate_status = emulator_->TerminateTitle();
  if (XFAILED(terminate_status)) {
    game_stop_requested_.store(false, std::memory_order_release);
    XELOGW("iOS: TerminateTitle failed with status {:08X}", terminate_status);
    return false;
  }
  return true;
}

void EmulatorAppIOS::StartEmulatorThread(std::filesystem::path game_path,
                                         bool require_cpu_backend) {
  if (emulator_thread_.joinable()) {
    emulator_thread_.join();
  }

  game_stop_requested_.store(false, std::memory_order_release);
  emulator_thread_ = std::thread([this, game_path = std::move(game_path), require_cpu_backend]() {
    emulator_thread_running_.store(true, std::memory_order_release);
    EmulatorThread(game_path, require_cpu_backend);
    emulator_thread_running_.store(false, std::memory_order_release);
    game_stop_requested_.store(false, std::memory_order_release);
    app_context().CallInUIThread([this]() { StartQueuedLaunchIfIdle(); });
  });
}

void EmulatorAppIOS::StartQueuedLaunchIfIdle() {
  if (shutting_down_.load(std::memory_order_acquire) ||
      emulator_thread_running_.load(std::memory_order_acquire)) {
    return;
  }

  std::optional<std::filesystem::path> queued_path;
  {
    std::lock_guard<std::mutex> lock(launch_mutex_);
    if (title_update_install_in_progress_) {
      return;
    }
    if (!queued_launch_path_.has_value()) {
      return;
    }
    queued_path = std::move(queued_launch_path_);
    queued_launch_path_.reset();
  }

  if (!queued_path.has_value() || queued_path->empty()) {
    return;
  }

  XELOGI("iOS: Starting queued game launch: {}", queued_path->string());
  StartEmulatorThread(std::move(*queued_path), true);
}

void EmulatorAppIOS::OnDestroy() {
  XELOGI("iOS: EmulatorAppIOS::OnDestroy invoked");
  shutting_down_.store(true, std::memory_order_release);
  static_cast<ui::IOSWindowedAppContext&>(app_context()).set_profile_service(nullptr);
  static_cast<ui::IOSWindowedAppContext&>(app_context()).set_patch_service(nullptr);
  {
    std::lock_guard<std::mutex> lock(launch_mutex_);
    queued_launch_path_.reset();
  }
  if (emulator_thread_.joinable()) {
    if (emulator_thread_running_.load(std::memory_order_acquire)) {
      RequestGameStop("OnDestroy");
    }
    emulator_thread_.join();
    emulator_thread_running_.store(false, std::memory_order_release);
  }
  // The emulator thread queues UI functions that use this app when it ends
  // (the game exit notification). Run them now, while the app still exists:
  // left queued, the context's destructor ran them after the app was gone,
  // crashing a force quit (SIGSEGV at 0x191 in build 9583).
  app_context().ExecutePendingFunctionsFromUIThread();
  {
    std::lock_guard<std::mutex> lock(launch_mutex_);
    emulator_.reset();
  }
  window_.reset();
}

void EmulatorAppIOS::EmulatorThread(const std::filesystem::path& game_path,
                                    bool require_cpu_backend) {
  xe::threading::set_name("Emulator Thread");
  const bool launched_with_game = !game_path.empty();

  struct ScopeExit {
    std::function<void()> fn;
    ~ScopeExit() {
      if (fn) {
        fn();
      }
    }
  } notify_exit{[this, launched_with_game]() {
    // Not while the app is being destroyed (OnDestroy): nothing is left to
    // return to the library.
    if (!launched_with_game || shutting_down_.load(std::memory_order_acquire)) {
      return;
    }
    app_context().CallInUIThread([this]() {
      auto& ios_context = static_cast<ui::IOSWindowedAppContext&>(app_context());
      ios_context.NotifyGameExited();
    });
  }};

  const bool need_profile_mode_transition =
      !emulator_initialized_.load(std::memory_order_acquire) ||
      (require_cpu_backend && !emulator_cpu_initialized_.load(std::memory_order_acquire));

  if (need_profile_mode_transition) {
    if (emulator_initialized_.load(std::memory_order_acquire) &&
        !emulator_cpu_initialized_.load(std::memory_order_acquire) && require_cpu_backend) {
      XELOGI("iOS: Reinitializing emulator for game mode (fresh kernel per title)");
      // Detach the presenter on the UI thread before tearing down the graphics
      // system, otherwise the window may present using a freed presenter.
      if (!app_context().CallInUIThreadSynchronous([this]() {
            if (window_) {
              window_->SetPresenter(nullptr);
            }
          })) {
        XELOGW("iOS: Failed to detach presenter prior to shutdown");
      }
      emulator_->Shutdown();
    }

    X_STATUS setup_result =
        emulator_->Setup(window_.get(),
                         nullptr,  // No ImGui drawer on iOS for now.
                         require_cpu_backend, require_cpu_backend ? CreateAudioSystem : nullptr,
                         require_cpu_backend ? CreateGraphicsSystem : nullptr,
                         require_cpu_backend ? CreateInputDrivers : nullptr);

    if (XFAILED(setup_result)) {
      XELOGE("iOS: Emulator::Setup failed with status {:08X}", setup_result);
      emulator_initialized_.store(false, std::memory_order_release);
      emulator_cpu_initialized_.store(false, std::memory_order_release);
      if (launched_with_game) {
        app_context().CallInUIThread([this]() {
          auto& ios_context =
              static_cast<ui::IOSWindowedAppContext&>(app_context());
          ios_context.NotifyGameExited();
        });
      }
      return;
    }

    emulator_->MountStandardDrives();

    // Emulator::Setup only stores the audio/graphics factories; the systems
    // themselves are created by SetupSubsystems. Without this the first Vd*
    // kernel call dereferences a null graphics system.
    if (require_cpu_backend) {
      setup_result = emulator_->SetupSubsystems();
      if (XFAILED(setup_result)) {
        XELOGE("iOS: Emulator::SetupSubsystems failed with status {:08X}", setup_result);
        emulator_initialized_.store(false, std::memory_order_release);
        emulator_cpu_initialized_.store(false, std::memory_order_release);
        if (launched_with_game) {
          app_context().CallInUIThread([this]() {
            auto& ios_context =
                static_cast<ui::IOSWindowedAppContext&>(app_context());
            ios_context.NotifyGameExited();
          });
        }
        return;
      }
    }

    if (auto* fs = emulator_->file_system()) {
      std::string cache_target;
      if (fs->FindSymbolicLink("cache:", cache_target)) {
        XELOGI("iOS: cache: mounted to {}", cache_target);
      } else {
        XELOGW("iOS: cache: mount missing after MountStandardDrives");
      }
    }

    auto* graphics_system = emulator_->graphics_system();
    auto* presenter = graphics_system ? graphics_system->presenter() : nullptr;
    if (presenter && !app_context().CallInUIThreadSynchronous([this, presenter]() {
          if (window_) {
            window_->SetPresenter(presenter);
          }
        })) {
      XELOGE("iOS: Failed to attach presenter to display window");
      emulator_initialized_.store(false, std::memory_order_release);
      emulator_cpu_initialized_.store(false, std::memory_order_release);
      return;
    }

    emulator_initialized_.store(true, std::memory_order_release);
    emulator_cpu_initialized_.store(require_cpu_backend, std::memory_order_release);
    XELOGI("iOS: Emulator setup complete");

    if (!launched_with_game) {
      app_context().CallInUIThread([this]() {
        auto& ios_context = static_cast<ui::IOSWindowedAppContext&>(app_context());
        ios_context.NotifyProfileServicesReady();
      });
    }
  }

  // Load game-specific config if available.
  if (!game_path.empty()) {
    XELOGI("iOS: Loading game config for: {}", game_path.string());
    config::LoadGameConfigForFile(game_path);
  }

  if (!game_path.empty()) {
    auto abs_path = std::filesystem::absolute(game_path);
    // The emulator is kept across launches in a session. A stop request of
    // the previous title (quitting it, or its XamLoaderLaunchTitle) stayed
    // set and made every later launch return X_STATUS_PROCESS_IS_TERMINATING
    // (C000010A) until the app restarted. That title has exited by now (its
    // emulator thread was joined); a stop of this launch sets it again.
    if (emulator_->processor()) {
      emulator_->processor()->ClearTitleStopRequestIOS();
    }
    XELOGI("iOS: Launching game: {}", abs_path);

    auto xam = emulator_->kernel_state()->GetKernelModule<kernel::xam::XamModule>("xam.xex");
    if (xam) {
      auto& loader_data = xam->loader_data();
      loader_data.host_path = xe::path_to_utf8(abs_path);
      loader_data.launch_data_present = false;
      loader_data.launch_flags = 0;
      loader_data.launch_data.clear();
      if (cvars::launch_flags != 0 || !cvars::launch_data.empty()) {
        loader_data.launch_data_present = true;
        loader_data.launch_flags = cvars::launch_flags;
        const std::string& hex = cvars::launch_data;
        for (size_t i = 0; i + 1 < hex.length(); i += 2) {
          std::string byte_str = hex.substr(i, 2);
          uint8_t byte =
              static_cast<uint8_t>(std::stoul(byte_str, nullptr, 16));
          loader_data.launch_data.push_back(byte);
        }
      }
    }

    X_STATUS launch_result = emulator_->LaunchPath(abs_path);
    // The kernel, file system and objects now hold this title (its package
    // mounted on \Device\Cdrom0, its threads and handles). The next launch,
    // from the library or the title's own XamLoaderLaunchTitle, must start
    // from a fresh emulator as on the console: reusing this one mounted the
    // new package behind the old one, so launching Dishonored after AC
    // Revelations ran AC Revelations again over its leftover state and hung.
    // Marking the CPU side uninitialized sends it through the Shutdown and
    // Setup the first game launch uses.
    emulator_cpu_initialized_.store(false, std::memory_order_release);
    cvars::launch_module = "";
    cvars::launch_flags = 0;
    cvars::launch_data = "";
    if (XFAILED(launch_result)) {
      XELOGE("iOS: Failed to launch game: {:08X}", launch_result);
      return;
    }

    XELOGI("iOS: Game launched successfully");
    emulator_->WaitUntilExit();
    XELOGI("iOS: Game execution finished (exit wait completed)");
  }
}

std::unique_ptr<apu::AudioSystem> EmulatorAppIOS::CreateAudioSystem(
    cpu::Processor* processor) {
  // SDL2 uses CoreAudio on iOS for audio output.
  return std::make_unique<apu::sdl::SDLAudioSystem>(processor);
}

std::unique_ptr<gpu::GraphicsSystem> EmulatorAppIOS::CreateGraphicsSystem() {
  return std::make_unique<gpu::metal::MetalGraphicsSystem>();
}

std::vector<std::unique_ptr<hid::InputDriver>>
EmulatorAppIOS::CreateInputDrivers(ui::Window* window) {
  std::vector<std::unique_ptr<hid::InputDriver>> drivers;
  // SDL2 uses the GameController framework on iOS for MFi/Bluetooth gamepads.
  auto sdl_driver = xe::hid::sdl::Create(window, kZOrderHidInput);
  if (sdl_driver && XSUCCEEDED(sdl_driver->Setup())) {
    drivers.emplace_back(std::move(sdl_driver));
  } else {
    XELOGW("iOS: SDL input driver setup failed, falling back to nop input");
    drivers.emplace_back(xe::hid::nop::Create(window, kZOrderHidInput));
  }
  // The on-screen controller is a fallback device: InputSystem gives it player
  // one only while no physical controller is connected.
  drivers.emplace_back(xe::hid::touch::Create(window, kZOrderHidInput));
  return drivers;
}

}  // namespace app
}  // namespace xe i am making a change to push another commit to hopefully get one of them to run

XE_DEFINE_WINDOWED_APP(xenia, xe::app::EmulatorAppIOS::Create);
