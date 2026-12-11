/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_WINDOWED_APP_CONTEXT_IOS_H_
#define XENIA_UI_WINDOWED_APP_CONTEXT_IOS_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "xenia/ui/windowed_app_context.h"

#ifdef __OBJC__
@class UIView;
@class UIViewController;
#else
typedef struct objc_object UIView;
typedef struct objc_object UIViewController;
#endif

namespace xe {
namespace hid {
struct X_INPUT_STATE;
}
namespace ui {

enum class IOSGameSystem : uint8_t {
  kXbox360 = 0,
};

struct IOSProfileSummary {
  uint64_t xuid = 0;
  std::string gamertag;
  bool signed_in = false;
  uint8_t signed_in_slot = 0xFF;
  // Signed in to the offline Live (see UserProfile::signin_state).
  bool live_enabled = false;
  // Filled by IOSProfileService::GetProfile only.
  uint32_t gamerscore = 0;
  uint32_t games_played = 0;
  std::vector<uint8_t> picture;  // The gamer picture (PNG), may be empty.
};

// A game in a profile's dashboard GPD.
struct IOSPlayedGame {
  uint32_t title_id = 0;
  std::string name;
  uint32_t achievements_total = 0;
  uint32_t achievements_unlocked = 0;
  uint32_t gamerscore_total = 0;
  uint32_t gamerscore_earned = 0;
  uint64_t last_played = 0;  // FILETIME, 0 when unknown.
  std::vector<uint8_t> icon;  // The game's tile (PNG) from its GPD.
};

struct IOSAchievement {
  uint32_t id = 0;
  std::string name;
  // The unlocked description once unlocked, else the locked one.
  std::string description;
  uint32_t gamerscore = 0;
  bool unlocked = false;
  // Locked and not shown until unlocked: the screens hide its text.
  bool secret = false;
  uint64_t unlock_time = 0;  // FILETIME.
  std::vector<uint8_t> icon;  // PNG from the game's GPD.
};

// A game's patch file and its patches, for the Patches screen.
struct IOSPatchFile {
  std::string filename;
  std::string name;  // The filename without the title ID and extension.
  struct Patch {
    std::string name;
    std::string description;
    std::string author;
    bool enabled = false;
  };
  std::vector<Patch> patches;
};

class IOSPatchService {
 public:
  virtual ~IOSPatchService() = default;
  // The game's patch files: the bundled database's merged with this device's
  // copies (where its switches are kept), then this device's own.
  virtual std::vector<IOSPatchFile> ListPatches(uint32_t title_id) = 0;
  // Saves the switch in this device's copy of the file. Applies on the next
  // launch of the game.
  virtual bool SetPatchEnabled(uint32_t title_id, const std::string& filename, size_t index,
                               bool enabled) = 0;
  // Replaces the downloaded database with the .patch.toml files of a
  // game-patches archive (a zip of the repository). Returns the file count, 0
  // on failure.
  virtual size_t InstallPatchDatabase(const std::vector<uint8_t>& zip, std::string* message) = 0;
  // "Built in", or when the database was last downloaded.
  virtual std::string DatabaseDescription() = 0;
};

// A saved game in the content folder.
struct IOSSaveGame {
  uint32_t title_id = 0;
  std::string game_name;  // From the profile's games, else empty.
  std::string file_name;  // The package's name, as the game knows it.
  std::string display_name;
  uint64_t size = 0;
  int64_t modified = 0;  // Unix time.
  std::vector<uint8_t> thumbnail;  // PNG, may be empty.
};

// A saved game found in a package to import.
struct IOSSavePackage {
  std::string path;
  uint32_t title_id = 0;
  std::string file_name;
  std::string display_name;
  uint64_t profile_id = 0;  // The profile the console saved it for.
};

enum class IOSConsoleKeyResult { kInstalled, kNeedsCpuKey, kFailed };

// What the app's profile screens do to profiles, carried out on the kernel's
// ProfileManager. Called on the UI thread.
class IOSProfileService {
 public:
  virtual ~IOSProfileService() = default;
  // With its gamerscore, games played and gamer picture.
  virtual bool GetProfile(uint64_t xuid, IOSProfileSummary* out) = 0;
  // Into the lowest free slot; a signed-in profile stays where it is.
  virtual bool SignIn(uint64_t xuid) = 0;
  virtual bool SignOut(uint64_t xuid) = 0;
  // The account's Live flag: signed in to the offline Live, never a server.
  virtual bool SetLiveEnabled(uint64_t xuid, bool enabled) = 0;
  virtual bool Rename(uint64_t xuid, const std::string& gamertag) = 0;
  // 64x64 and 32x32 PNGs.
  virtual bool SetGamerPicture(uint64_t xuid, const std::vector<uint8_t>& picture,
                               const std::vector<uint8_t>& picture_small) = 0;
  virtual bool Delete(uint64_t xuid) = 0;
  // Most recently played first.
  virtual std::vector<IOSPlayedGame> ListGames(uint64_t xuid) = 0;
  virtual std::vector<IOSAchievement> ListAchievements(uint64_t xuid, uint32_t title_id) = 0;
  // The achievement manager (a debugging tool): unlocks or locks an
  // achievement, changing the gamerscore.
  virtual bool SetAchievementUnlocked(uint64_t xuid, uint32_t title_id, uint32_t achievement_id,
                                      bool unlocked) = 0;
  // Removes a game and its achievements and gamerscore from the profile.
  virtual bool RemoveGame(uint64_t xuid, uint32_t title_id) = 0;
  // A .xeniosprofile of everything the profile has.
  virtual bool Export(uint64_t xuid, const std::string& path, std::string* message) = 0;
  // A .xeniosprofile, or a profile package copied from an Xbox 360.
  virtual bool Import(const std::string& path, std::string* message) = 0;

  // ---- Xbox 360 transfer (xbox360_transfer.h).
  // A zip of a USB drive's Content folder with the profile as a console
  // package (and its saved games when |include_saves|), signed with the
  // console key when |sign| and one is installed.
  virtual bool ExportForXbox360(uint64_t xuid, bool include_saves, bool sign,
                                const std::string& zip_path, std::string* message) = 0;
  // The gamer picture the profile came with from a console, kept when XeniOS
  // changed it.
  virtual bool HasOriginalGamerPicture(uint64_t xuid) = 0;
  virtual bool RestoreOriginalGamerPicture(uint64_t xuid) = 0;
  // Grouped by game, newest first in each.
  virtual std::vector<IOSSaveGame> ListSaves(uint64_t xuid) = 0;
  // The saved games in a package, a folder or a zip (a USB drive's Content
  // folder, say). |message| says what else was found.
  virtual std::vector<IOSSavePackage> InspectSavePackages(const std::string& path,
                                                          std::string* message) = 0;
  // Into |xuid|'s content; a save already there is replaced when
  // |replace_existing|, else skipped.
  virtual bool ImportSavePackages(const std::vector<IOSSavePackage>& packages, uint64_t xuid,
                                  bool replace_existing, std::string* message) = 0;
  // Each save as a console package for |sign_as|, in a zip of a USB drive's
  // Content folder.
  virtual bool ExportSaves(uint64_t xuid, const std::vector<IOSSaveGame>& saves, uint64_t sign_as,
                           bool sign, const std::string& zip_path, std::string* message) = 0;
  virtual bool CopySave(uint64_t from_xuid, const IOSSaveGame& save, uint64_t to_xuid, bool move,
                        std::string* message) = 0;
  virtual bool DeleteSave(uint64_t xuid, const IOSSaveGame& save) = 0;
  // The installed console key ("Retail console 0123456789"), empty for none.
  virtual std::string ConsoleKeyDescription() = 0;
  // A KV.bin from the user's console; an encrypted one needs the CPU key.
  virtual IOSConsoleKeyResult InstallConsoleKey(const std::string& path,
                                                const std::string& cpu_key,
                                                std::string* message) = 0;
  virtual bool RemoveConsoleKey() = 0;

  // ---- Avatars (avatar/avatar_compose.h).
  // The profile's avatar manifest (dashboard setting 0x63E80044,
  // XPROFILE_GAMERCARD_AVATAR_INFO_1); empty when it has no avatar.
  virtual std::vector<uint8_t> GetAvatarManifest(uint64_t xuid) = 0;
};

// A storage device offered by a game's device selector.
struct IOSStorageDevice {
  std::string name;
  // xam DeviceType: 1 hard drive, 2 memory unit, 16 USB storage.
  uint32_t device_type = 0;
  uint64_t total_bytes = 0;
  uint64_t free_bytes = 0;
};

class IOSWindowedAppContext final : public WindowedAppContext {
 public:
  IOSWindowedAppContext();
  ~IOSWindowedAppContext();

  void NotifyUILoopOfPendingFunctions() override;
  void PlatformQuitFromUIThread() override;

  // The Metal-backed rendering view, set by the app delegate after UIKit
  // hierarchy creation.
  UIView* metal_view() const { return metal_view_; }
  void set_metal_view(UIView* view) { metal_view_ = view; }

  UIViewController* view_controller() const { return view_controller_; }
  void set_view_controller(UIViewController* vc) { view_controller_ = vc; }

  // Callback invoked when the user selects a game file to launch.
  using GameLaunchCallback = std::function<void(const std::string&)>;
  void set_game_launch_callback(GameLaunchCallback callback) {
    game_launch_callback_ = std::move(callback);
  }
  void LaunchGame(const std::string& path) {
    if (game_launch_callback_) {
      game_launch_callback_(path);
    }
  }

  using ProfilesListCallback = std::function<std::vector<IOSProfileSummary>()>;
  using ProfileCreateCallback = std::function<uint64_t(const std::string&)>;
  using ProfileSignInCallback = std::function<bool(uint64_t)>;
  using GameTerminateCallback = std::function<bool()>;
  using TitleUpdateInstallCallback = std::function<bool(const std::string&, std::string*, bool*)>;
  using GameExitedCallback = std::function<void()>;
  using ProfileServicesReadyCallback = std::function<void()>;
  using SignInUIPromptCallback = std::function<bool(uint32_t, uint32_t)>;
  using ControllerStateCallback = std::function<bool(uint32_t, hid::X_INPUT_STATE*)>;
  // Title, text, buttons, default button, icon (XMBox_*ICON), selected out.
  // Returning false shows the iOS alert instead.
  using MessageBoxPromptCallback =
      std::function<bool(const std::string&, const std::string&, const std::vector<std::string>&,
                         uint32_t, uint32_t, uint32_t*)>;
  // Title, description, default text, maximum length in UTF-16 units (0: no
  // limit), text out, cancelled out.
  using KeyboardPromptCallback =
      std::function<bool(const std::string&, const std::string&, const std::string&, uint32_t,
                         std::string*, bool*)>;
  // Devices, bytes the game needs, index of the picked device out (or
  // kPromptCancelled). Returning false means not shown.
  using DeviceSelectorPromptCallback =
      std::function<bool(const std::vector<IOSStorageDevice>&, uint64_t, uint32_t*)>;

  // The selected button or device when the player backs out with B.
  static constexpr uint32_t kPromptCancelled = 0xFFFFFFFFu;

  void set_profiles_list_callback(ProfilesListCallback callback) {
    profiles_list_callback_ = std::move(callback);
  }
  std::vector<IOSProfileSummary> ListProfiles() const {
    if (!profiles_list_callback_) {
      return {};
    }
    return profiles_list_callback_();
  }

  void set_profile_create_callback(ProfileCreateCallback callback) {
    profile_create_callback_ = std::move(callback);
  }
  uint64_t CreateProfile(const std::string& gamertag) const {
    if (!profile_create_callback_) {
      return 0;
    }
    return profile_create_callback_(gamertag);
  }

  void set_profile_sign_in_callback(ProfileSignInCallback callback) {
    profile_sign_in_callback_ = std::move(callback);
  }
  bool SignInProfile(uint64_t xuid) const {
    if (!profile_sign_in_callback_) {
      return false;
    }
    return profile_sign_in_callback_(xuid);
  }

  IOSPatchService* patch_service() const { return patch_service_; }
  void set_patch_service(IOSPatchService* service) { patch_service_ = service; }
  IOSProfileService* profile_service() const { return profile_service_; }
  void set_profile_service(IOSProfileService* service) { profile_service_ = service; }

  void set_profile_services_ready_callback(ProfileServicesReadyCallback callback) {
    profile_services_ready_callback_ = std::move(callback);
  }
  void NotifyProfileServicesReady() const {
    if (profile_services_ready_callback_) {
      profile_services_ready_callback_();
    }
  }

  void set_game_terminate_callback(GameTerminateCallback callback) {
    game_terminate_callback_ = std::move(callback);
  }
  bool TerminateCurrentGame() const {
    if (!game_terminate_callback_) {
      return false;
    }
    return game_terminate_callback_();
  }

  void set_title_update_install_callback(TitleUpdateInstallCallback callback) {
    title_update_install_callback_ = std::move(callback);
  }
  bool InstallTitleUpdate(const std::string& path, std::string* status_out,
                          bool* not_title_update_out) const {
    if (not_title_update_out) {
      *not_title_update_out = false;
    }
    if (!title_update_install_callback_) {
      if (status_out) {
        *status_out = "Title update installation is unavailable.";
      }
      return false;
    }
    return title_update_install_callback_(path, status_out, not_title_update_out);
  }

  void set_game_exited_callback(GameExitedCallback callback) {
    game_exited_callback_ = std::move(callback);
  }
  void NotifyGameExited() {
    if (game_exited_callback_) {
      game_exited_callback_();
    }
  }

  void set_signin_ui_prompt_callback(SignInUIPromptCallback callback) {
    signin_ui_prompt_callback_ = std::move(callback);
  }
  bool PromptSignInUI(uint32_t user_index, uint32_t users_needed) const {
    if (!signin_ui_prompt_callback_) {
      return false;
    }
    return signin_ui_prompt_callback_(user_index, users_needed);
  }

  void set_controller_state_callback(ControllerStateCallback callback) {
    controller_state_callback_ = std::move(callback);
  }
  bool GetControllerState(uint32_t user_index, hid::X_INPUT_STATE* out_state) const {
    if (!controller_state_callback_) {
      return false;
    }
    return controller_state_callback_(user_index, out_state);
  }

  void set_message_box_prompt_callback(MessageBoxPromptCallback callback) {
    message_box_prompt_callback_ = std::move(callback);
  }
  // `selected_button_out` is kPromptCancelled when the player backs out.
  bool PromptMessageBoxUI(const std::string& title, const std::string& text,
                          const std::vector<std::string>& buttons, uint32_t default_button,
                          uint32_t* selected_button_out, uint32_t icon = 0) const;

  void set_device_selector_prompt_callback(DeviceSelectorPromptCallback callback) {
    device_selector_prompt_callback_ = std::move(callback);
  }
  bool PromptDeviceSelectorUI(const std::vector<IOSStorageDevice>& devices,
                              uint64_t requested_bytes, uint32_t* selected_out) const {
    if (!device_selector_prompt_callback_) {
      return false;
    }
    return device_selector_prompt_callback_(devices, requested_bytes, selected_out);
  }

  void set_keyboard_prompt_callback(KeyboardPromptCallback callback) {
    keyboard_prompt_callback_ = std::move(callback);
  }
  bool PromptKeyboardUI(const std::string& title, const std::string& description,
                        const std::string& default_text, uint32_t max_length,
                        std::string* text_out, bool* cancelled_out) const {
    if (!keyboard_prompt_callback_) {
      return false;
    }
    return keyboard_prompt_callback_(title, description, default_text, max_length, text_out,
                                     cancelled_out);
  }

  // The app's own UI over a running game (the in-game menu, sheets): the game
  // gets no input and the system UI notification while it shows, as with
  // XAM's dialogs.
  using SystemUICallback = std::function<void(bool)>;
  void set_system_ui_callback(SystemUICallback callback) {
    system_ui_callback_ = std::move(callback);
  }
  void SetSystemUIActive(bool active) const {
    if (system_ui_callback_) {
      system_ui_callback_(active);
    }
  }

  // An achievement unlocked: its name, gamerscore and icon (PNG, may be
  // empty), for the app's pop-up. Called from a guest thread.
  using AchievementCallback =
      std::function<void(const std::string&, uint32_t, std::vector<uint8_t>)>;
  void set_achievement_callback(AchievementCallback callback) {
    achievement_callback_ = std::move(callback);
  }
  void ShowAchievement(const std::string& name, uint32_t gamerscore,
                       std::vector<uint8_t> icon) const {
    if (achievement_callback_) {
      achievement_callback_(name, gamerscore, std::move(icon));
    }
  }

  // Callback invoked when the view layout changes (rotation, resize, etc.).
  using LayoutChangedCallback = std::function<void()>;
  void set_layout_changed_callback(LayoutChangedCallback callback) {
    layout_changed_callback_ = std::move(callback);
  }
  void NotifyLayoutChanged() {
    if (layout_changed_callback_) {
      layout_changed_callback_();
    }
  }

 private:
  UIView* metal_view_ = nullptr;
  UIViewController* view_controller_ = nullptr;
  GameLaunchCallback game_launch_callback_;
  ProfilesListCallback profiles_list_callback_;
  ProfileCreateCallback profile_create_callback_;
  ProfileSignInCallback profile_sign_in_callback_;
  IOSProfileService* profile_service_ = nullptr;
  IOSPatchService* patch_service_ = nullptr;
  GameTerminateCallback game_terminate_callback_;
  TitleUpdateInstallCallback title_update_install_callback_;
  GameExitedCallback game_exited_callback_;
  SignInUIPromptCallback signin_ui_prompt_callback_;
  ControllerStateCallback controller_state_callback_;
  ProfileServicesReadyCallback profile_services_ready_callback_;
  MessageBoxPromptCallback message_box_prompt_callback_;
  KeyboardPromptCallback keyboard_prompt_callback_;
  DeviceSelectorPromptCallback device_selector_prompt_callback_;
  LayoutChangedCallback layout_changed_callback_;
  SystemUICallback system_ui_callback_;
  AchievementCallback achievement_callback_;
};

}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_WINDOWED_APP_CONTEXT_IOS_H_
