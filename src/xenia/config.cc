/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "config.h"

#include <algorithm>
#include <sstream>
#include <string_view>
#include <system_error>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/assert.h"
#include "xenia/base/cvar.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/string.h"
#include "xenia/base/string_buffer.h"
#include "xenia/base/system.h"
#include "xenia/emulator.h"
#include "xenia/ui/config_helpers.h"
#include "xenia/vfs/iso_metadata.h"
#include "xenia/vfs/stfs_metadata.h"
#include "xenia/vfs/xex_metadata.h"
#include "xenia/vfs/zar_metadata.h"

toml::parse_result ParseFile(const std::filesystem::path& filename) {
  return toml::parse_file(xe::path_to_utf8(filename));
}

CmdVar(config, "", "Specifies the target config to load.");

DEFINE_uint32(
    defaults_date, 0,
    "Do not modify - internal version of the default values in the config, for "
    "seamless updates if default value of any option is changed.",
    "Config");

namespace config {
std::string config_name = "xenia-edge.config.toml";
std::filesystem::path config_folder;
std::filesystem::path config_path;
std::string game_config_suffix = ".config.toml";
std::function<void()> config_saved_callback;

std::filesystem::path GetGameConfigPath(const std::string& title_id) {
  return config_folder / "config" / (title_id + game_config_suffix);
}

namespace {
// Settings a game needs on that the global defaults leave off, written into
// the game's own config the first time it is launched or its settings are
// opened. Each is written once (recorded under [XeniOS_Defaults]), so
// turning it off for the game afterwards sticks, and a value the game's
// config already has is left alone.
struct BuiltinGameDefault {
  uint32_t title_id;
  const char* category;
  const char* name;
  bool value;
  // Written instead of value when set.
  const char* string_value = nullptr;
};
constexpr BuiltinGameDefault kBuiltinGameDefaults[] = {
    // Real occlusion queries. occlusion_query_enable was the switch before
    // upstream's modes; occlusion_query now picks strict, which wins over it.
    {0x55530879, "GPU", "occlusion_query_enable", true},  // AC Revelations
    {0x5343080B, "GPU", "occlusion_query_enable", true},  // Arkham Asylum
    {0x57520802, "GPU", "occlusion_query_enable", true},  // Arkham City
    {0x55530879, "GPU", "occlusion_query", false, "strict"},
    {0x5343080B, "GPU", "occlusion_query", false, "strict"},
    {0x57520802, "GPU", "occlusion_query", false, "strict"},
    // GTA IV: its audio mixing thread runs out of CPU time once the iPhone
    // throttles (silent gaps); fewer register stores in its code help. Seeded
    // into the game's settings so the toggle there shows it and can turn it
    // off (a built-in title setting would be invisible to the game settings).
    {0x545407F2, "CPU", "context_drop_stores_across_memory_access", true},
};
constexpr const char* kBuiltinGameDefaultsTable = "XeniOS_Defaults";

void SeedBuiltinGameDefaults(uint32_t title_id) {
  bool has_defaults = false;
  for (const BuiltinGameDefault& entry : kBuiltinGameDefaults) {
    has_defaults |= entry.title_id == title_id;
  }
  if (config_folder.empty()) {
    return;
  }
  const auto game_config_path =
      GetGameConfigPath(fmt::format("{:08X}", title_id));
  const bool config_exists = std::filesystem::exists(game_config_path);
  if (!has_defaults && !config_exists) {
    return;
  }
  toml::table config_table;
  if (config_exists) {
    try {
      config_table = toml::parse_file(xe::path_to_utf8(game_config_path));
    } catch (const std::exception& e) {
      // Leave a config that doesn't parse as it is.
      XELOGE("Failed to parse game config {}: {}",
             xe::path_to_utf8(game_config_path), e.what());
      return;
    }
  }
  bool changed = false;
  for (const BuiltinGameDefault& entry : kBuiltinGameDefaults) {
    if (entry.title_id != title_id) {
      continue;
    }
    toml::table* seeded = config_table[kBuiltinGameDefaultsTable].as_table();
    if (seeded && seeded->contains(entry.name)) {
      continue;
    }
    toml::table* category = config_table[entry.category].as_table();
    if (!category) {
      config_table.insert_or_assign(entry.category, toml::table{});
      category = config_table[entry.category].as_table();
    }
    // A game whose real occlusion queries were turned off before the modes
    // keeps them off.
    const bool queries_turned_off =
        std::string_view(entry.name) == "occlusion_query" &&
        (*category)["occlusion_query_enable"].value_or(true) == false;
    if (!category->contains(entry.name) && !queries_turned_off) {
      if (entry.string_value) {
        category->insert_or_assign(entry.name,
                                   std::string(entry.string_value));
        XELOGI("Game {:08X}: {} defaults to {} for this game", title_id,
               entry.name, entry.string_value);
      } else {
        category->insert_or_assign(entry.name, entry.value);
        XELOGI("Game {:08X}: {} defaults to {} for this game", title_id,
               entry.name, entry.value);
      }
    }
    if (!seeded) {
      config_table.insert_or_assign(kBuiltinGameDefaultsTable, toml::table{});
      seeded = config_table[kBuiltinGameDefaultsTable].as_table();
    }
    seeded->insert_or_assign(entry.name, true);
    changed = true;
  }
  // A game whose Real Occlusion Queries switch (occlusion_query_enable) was
  // turned on before upstream's modes keeps what it did: fast.
  if (toml::table* gpu = config_table["GPU"].as_table()) {
    if ((*gpu)["occlusion_query_enable"].value_or(false) &&
        !gpu->contains("occlusion_query")) {
      gpu->insert_or_assign("occlusion_query", std::string("fast"));
      XELOGI("Game {:08X}: real occlusion queries were on: occlusion_query "
             "is fast",
             title_id);
      changed = true;
    }
  }
  if (changed) {
    try {
      config::SaveGameConfig(title_id, config_table);
    } catch (const std::exception&) {
      // SaveGameConfig logged it.
    }
  }
}
}  // namespace

std::filesystem::path GetBundledDataPath(const std::string& subdirectory) {
  return xe::filesystem::GetExecutablePath().parent_path() / subdirectory;
}

bool sortCvar(cvar::IConfigVar* a, cvar::IConfigVar* b) {
  if (a->category() < b->category()) {
    return true;
  }
  if (a->category() > b->category()) {
    return false;
  }
  if (a->name() < b->name()) {
    return true;
  }
  return false;
}

toml::parse_result ParseConfig(const std::filesystem::path& config_path) {
  try {
    return ParseFile(config_path);
  } catch (toml::parse_error& e) {
    xe::FatalError(fmt::format("Failed to parse config file '{}':\n\n{}",
                               config_path, e.what()));
    return toml::parse_result();
  }
}

void PrintConfigToLog(const std::filesystem::path& file_path) {
  std::ifstream file(file_path);
  if (!file.is_open()) {
    return;
  }

  std::string config_dump = "----------- CONFIG DUMP -----------\n";
  std::string config_line = "";
  while (std::getline(file, config_line)) {
    if (config_line.empty()) {
      continue;
    }

    // Find place where comment begins and cut that part.
    const size_t comment_mark_position = config_line.find_first_of("#");
    if (comment_mark_position != std::string::npos) {
      config_line.erase(comment_mark_position, config_line.length());
    }

    // Check if remaining part of line is empty.
    if (std::all_of(config_line.cbegin(), config_line.cend(), isspace)) {
      continue;
    }
    // Check if line is a category mark. If it is add new line on start for
    // improved visibility.
    const bool category_mark = config_line.at(0) == '[';
    config_dump += (category_mark ? "\n" : "") + config_line + "\n";
  }
  config_dump += "----------- END OF CONFIG DUMP ----";
  XELOGI("{}", config_dump);

  file.close();
}

void MigrateLegacyCvars(const toml::table& config) {
  if (!cvar::ConfigVars) {
    return;
  }

  for (const auto& [category_name, category_table] : config) {
    if (!category_table.is_table()) {
      continue;
    }

    for (const auto& [key, value] : *category_table.as_table()) {
      std::string var_name = std::string(key);
      std::string var_value = value.value_or("");

      if (var_value.length() >= 2 && var_value.front() == '"' &&
          var_value.back() == '"') {
        var_value = var_value.substr(1, var_value.length() - 2);
      }

      // Legacy: the removed "mute" bool now just means volume = 0.
      if (var_name == "mute") {
        if (value.value<bool>().value_or(var_value == "true")) {
          auto volume_var = cvar::ConfigVars->find("volume");
          if (volume_var != cvar::ConfigVars->end()) {
            toml::value<int64_t> zero(0);
            static_cast<cvar::IConfigVar*>(volume_var->second)
                ->LoadConfigValue(&zero);
          }
        }
        continue;
      }

      // String values for integer cvars presented as UI dropdowns
      // (user_language, user_country, video_standard,
      // internal_display_resolution) -> integer ids.
      if (const auto* options = xe::ui::FindIntCvarEnumOptions(var_name)) {
        for (const auto& option : *options) {
          if (option.name == var_value) {
            auto config_var = (*cvar::ConfigVars).find(var_name);
            if (config_var != (*cvar::ConfigVars).end()) {
              toml::value<int64_t> int_value(option.value);
              static_cast<cvar::IConfigVar*>(config_var->second)
                  ->LoadConfigValue(&int_value);
              // Loading the name as the integer failed before this mapped
              // it, so it is not an invalid value (as for the aliases in
              // xenia-edge).
              if (cvar::config_type_mismatch_warnings) {
                std::erase(*cvar::config_type_mismatch_warnings, var_name);
              }
            }
            break;
          }
        }
      }

      for (const auto& alias : xe::ui::GetCvarAliases()) {
        // Support wildcard "*" to match any value and copy it as-is
        bool name_matches = (var_name == alias.old_name);
        bool value_matches =
            (alias.old_value == "*") || (var_value == alias.old_value);

        if (name_matches && value_matches) {
          auto new_cvar = (*cvar::ConfigVars).find(alias.new_name);
          if (new_cvar != (*cvar::ConfigVars).end()) {
            auto config_var = static_cast<cvar::IConfigVar*>(new_cvar->second);
            // If new_value is "*", copy the original value as-is
            std::string final_value =
                (alias.new_value == "*") ? var_value : alias.new_value;
            toml::value new_value(final_value);
            config_var->LoadConfigValue(&new_value);
          }
          break;
        }
      }
    }
  }
}

void ReadConfig(const std::filesystem::path& file_path,
                bool update_if_no_version_stored) {
  if (!cvar::ConfigVars) {
    return;
  }

  const auto config = ParseConfig(file_path);

  PrintConfigToLog(file_path);

  // Loading an actual global config file that exists - if there's no
  // defaults_date in it, it's very old (before updating was added at all, thus
  // all defaults need to be updated).
  auto defaults_date_cvar =
      dynamic_cast<cvar::ConfigVar<uint32_t>*>(cv::cv_defaults_date);
  assert_not_null(defaults_date_cvar);
  defaults_date_cvar->SetConfigValue(0);
  for (auto& it : *cvar::ConfigVars) {
    auto config_var = static_cast<cvar::IConfigVar*>(it.second);
    toml::path config_key =
        toml::path(config_var->category() + "." + config_var->name());

    const auto config_key_node = config.at_path(config_key);
    if (config_key_node) {
      config_var->LoadConfigValue(config_key_node.node());
    }
  }

  // Log command line overrides (after config values are loaded)
  bool has_overrides = false;
  for (const auto& it : *cvar::ConfigVars) {
    auto config_var = static_cast<cvar::IConfigVar*>(it.second);
    if (config_var->commandline_value() != config_var->config_value()) {
      if (!has_overrides) {
        XELOGI("Command line overrides:");
        has_overrides = true;
      }
      XELOGI("  {} = {}", config_var->name(), config_var->commandline_value());
    }
  }

  MigrateLegacyCvars(config);
  uint32_t config_defaults_date = defaults_date_cvar->GetTypedConfigValue();
  if (update_if_no_version_stored || config_defaults_date) {
    cvar::IConfigVarUpdate::ApplyUpdates(config_defaults_date);
  }

  // Check for type mismatch warnings
  if (cvar::config_type_mismatch_warnings &&
      !cvar::config_type_mismatch_warnings->empty()) {
    std::string warning_message =
        "The following config values had invalid types and have been reset to "
        "defaults:\n\n";
    for (const auto& name : *cvar::config_type_mismatch_warnings) {
      warning_message += "  - " + name + "\n";
    }
    warning_message +=
        "\nPlease check your config file. The config will be saved with the "
        "correct types.";

    xe::ShowSimpleMessageBox(xe::SimpleMessageBoxType::Warning,
                             warning_message);

    // Clear warnings
    cvar::config_type_mismatch_warnings->clear();
  }

  XELOGI("Loaded config: {}", file_path);
}

namespace {
// Settings some titles need, applied as game config values before the title's
// own config file, which overrides any of them.
struct BuiltInTitleSetting {
  uint32_t title_id;
  const char* name;
  const char* value;  // A TOML value.
};
constexpr BuiltInTitleSetting kBuiltInTitleSettings[] = {
    // Batman: Arkham Asylum's music stalled with multi_wait_event_driven
    // (bisected on builds 9816/9817) until multi_wait_single_waiters_first.
    // Its music thread also stays at its own priority (the GTA IV audio
    // priority boost was never tested with Asylum's music).
    {0x5343080B, "game_audio_thread_high_priority", "false"},
};

void ApplyBuiltInTitleSettings(uint32_t title_id) {
  for (const BuiltInTitleSetting& setting : kBuiltInTitleSettings) {
    if (setting.title_id != title_id) {
      continue;
    }
    auto it = cvar::ConfigVars->find(setting.name);
    if (it == cvar::ConfigVars->end()) {
      continue;
    }
    try {
      const toml::table value_table =
          toml::parse(fmt::format("value = {}", setting.value));
      const toml::node* value_node = value_table.get("value");
      if (!value_node) {
        continue;
      }
      static_cast<cvar::IConfigVar*>(it->second)
          ->LoadGameConfigValue(value_node);
      XELOGI("  {} = {} (built-in for this title)", setting.name,
             setting.value);
    } catch (const std::exception& e) {
      XELOGE("Built-in setting {} for {:08X}: {}", setting.name, title_id,
             e.what());
    }
  }
}
}  // namespace

uint32_t LoadGameConfigForFile(const std::filesystem::path& game_path) {
  if (game_path.empty() || !std::filesystem::exists(game_path)) {
    return 0;
  }

  std::string ext = game_path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return std::tolower(c); });

  uint32_t title_id = 0;

  if (ext == ".iso") {
    if (auto metadata = xe::vfs::ExtractIsoMetadata(game_path)) {
      title_id = metadata->title_id;
    }
  } else if (ext == ".zar") {
    if (auto metadata = xe::vfs::ExtractZarMetadata(game_path)) {
      title_id = metadata->title_id;
    }
  } else if (ext == ".xex") {
    if (auto metadata = xe::vfs::ExtractXexMetadata(game_path)) {
      title_id = metadata->title_id;
    }
  } else {
    // Unknown extension - try all formats.
    if (auto metadata = xe::vfs::ExtractStfsMetadata(game_path)) {
      title_id = metadata->title_id;
    } else if (auto metadata = xe::vfs::ExtractXexMetadata(game_path)) {
      title_id = metadata->title_id;
    } else if (auto metadata = xe::vfs::ExtractZarMetadata(game_path)) {
      title_id = metadata->title_id;
    } else if (auto metadata = xe::vfs::ExtractIsoMetadata(game_path)) {
      title_id = metadata->title_id;
    }
  }

  if (title_id == 0) {
    XELOGI("Could not extract title_id from: {}", game_path.string());
    return 0;
  }

  XELOGI("Extracted title_id {:08X} from: {}", title_id, game_path.string());
  SeedBuiltinGameDefaults(title_id);

  // Load the game config directly into cvars.
  auto title_id_str = fmt::format("{:08X}", title_id);
  const auto game_config_path = GetGameConfigPath(title_id_str);

  if (!cvar::ConfigVars) {
    return title_id;
  }

  // Drop the previous title's overrides so cvars revert to base config + the
  // new title's overrides only.
  for (auto& it : *cvar::ConfigVars) {
    static_cast<cvar::IConfigVar*>(it.second)->ClearGameConfigValue();
  }
  ApplyBuiltInTitleSettings(title_id);

  if (!std::filesystem::exists(game_config_path)) {
    return title_id;
  }

  try {
    const auto config = ParseConfig(game_config_path);
    XELOGI("Loading game config: {}", xe::path_to_utf8(game_config_path));

    size_t override_count = 0;
    for (auto& it : *cvar::ConfigVars) {
      auto config_var = static_cast<cvar::IConfigVar*>(it.second);
      toml::path config_key =
          toml::path(config_var->category() + "." + config_var->name());

      const auto config_key_node = config.at_path(config_key);
      if (config_key_node) {
        config_var->LoadGameConfigValue(config_key_node.node());
        override_count++;

        std::stringstream ss;
        ss << config_key_node;
        XELOGI("  {} = {}", config_var->name(), ss.str());
      }
    }

    XELOGI("Applied {} game config override(s)", override_count);
  } catch (const std::exception& e) {
    XELOGE("Failed to parse game config {}: {}",
           xe::path_to_utf8(game_config_path), e.what());
  }

  return title_id;
}

void SaveGameConfig(uint32_t title_id, const toml::table& config_table) {
  const auto game_config_path =
      GetGameConfigPath(fmt::format("{:08X}", title_id));

  try {
    xe::filesystem::CreateParentFolder(game_config_path);
    std::ofstream file(game_config_path);
    if (!file.is_open()) {
      throw std::runtime_error("Failed to open file for writing");
    }

    file << "# Game-specific config overrides\n";
    file << "# Title ID: " << fmt::format("{:08X}", title_id) << "\n\n";
    file << config_table << "\n";
    file.close();

    XELOGI("Saved game config for title {:08X}", title_id);
  } catch (const std::exception& e) {
    XELOGE("Failed to save game config {}: {}",
           xe::path_to_utf8(game_config_path), e.what());
    throw;
  }
}

bool DeleteGameConfig(uint32_t title_id) {
  const auto game_config_path =
      GetGameConfigPath(fmt::format("{:08X}", title_id));

  std::error_code ec;
  if (!std::filesystem::exists(game_config_path, ec)) {
    if (ec) {
      XELOGE("Failed to check game config {}: {}",
             xe::path_to_utf8(game_config_path), ec.message());
      return false;
    }
    return true;
  }

  const bool removed = std::filesystem::remove(game_config_path, ec);
  if (ec) {
    XELOGE("Failed to delete game config {}: {}",
           xe::path_to_utf8(game_config_path), ec.message());
    return false;
  }

  if (removed) {
    XELOGI("Deleted game config for title {:08X}", title_id);
  }
  return true;
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, const std::string& value) {
  if (!emulator || !emulator->is_title_open()) {
    return;
  }

  uint32_t title_id = emulator->title_id();
  toml::table config_table = LoadGameConfig(title_id);

  if (!config_table.contains(section)) {
    config_table.insert(section, toml::table{});
  }

  auto* section_table = config_table[section].as_table();
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, bool value) {
  if (!emulator || !emulator->is_title_open()) {
    return;
  }

  uint32_t title_id = emulator->title_id();
  toml::table config_table = LoadGameConfig(title_id);

  if (!config_table.contains(section)) {
    config_table.insert(section, toml::table{});
  }

  auto* section_table = config_table[section].as_table();
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, int32_t value) {
  if (!emulator || !emulator->is_title_open()) {
    return;
  }

  uint32_t title_id = emulator->title_id();
  toml::table config_table = LoadGameConfig(title_id);

  if (!config_table.contains(section)) {
    config_table.insert(section, toml::table{});
  }

  auto* section_table = config_table[section].as_table();
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, uint32_t value) {
  if (!emulator || !emulator->is_title_open()) {
    return;
  }

  uint32_t title_id = emulator->title_id();
  toml::table config_table = LoadGameConfig(title_id);

  if (!config_table.contains(section)) {
    config_table.insert(section, toml::table{});
  }

  auto* section_table = config_table[section].as_table();
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

void SaveGameConfigSetting(xe::Emulator* emulator, const char* section,
                           const char* cvar_name, double value) {
  if (!emulator || !emulator->is_title_open()) {
    return;
  }

  uint32_t title_id = emulator->title_id();
  toml::table config_table = LoadGameConfig(title_id);

  if (!config_table.contains(section)) {
    config_table.insert(section, toml::table{});
  }

  auto* section_table = config_table[section].as_table();
  if (section_table) {
    section_table->insert_or_assign(cvar_name, value);
  }

  SaveGameConfig(title_id, config_table);
}

toml::table LoadGameConfig(uint32_t title_id) {
  SeedBuiltinGameDefaults(title_id);
  const auto game_config_path =
      GetGameConfigPath(fmt::format("{:08X}", title_id));

  toml::table config_table;
  if (std::filesystem::exists(game_config_path)) {
    try {
      config_table = toml::parse_file(game_config_path.string());
    } catch (const std::exception& e) {
      XELOGE("Failed to parse game config {}: {}",
             xe::path_to_utf8(game_config_path), e.what());
    }
  }
  return config_table;
}

void ReloadConfig() {
  if (config_path.empty()) {
    return;
  }

  if (std::filesystem::exists(config_path)) {
    ReadConfig(config_path, false);
    XELOGI("Reloaded config from: {}", xe::path_to_utf8(config_path));
  }
}

void SaveConfig() {
  if (config_path.empty()) {
    return;
  }

  // All cvar defaults have been updated on loading - store the current date.
  auto defaults_date_cvar =
      dynamic_cast<cvar::ConfigVar<uint32_t>*>(cv::cv_defaults_date);
  assert_not_null(defaults_date_cvar);
  defaults_date_cvar->SetConfigValue(
      cvar::IConfigVarUpdate::GetLastUpdateDate());

  std::vector<cvar::IConfigVar*> vars;
  if (cvar::ConfigVars) {
    for (const auto& s : *cvar::ConfigVars) {
      vars.push_back(s.second);
    }
  }
  std::sort(vars.begin(), vars.end(), [](auto a, auto b) {
    if (a->category() < b->category()) {
      return true;
    }
    if (a->category() > b->category()) {
      return false;
    }
    if (a->name() < b->name()) {
      return true;
    }
    return false;
  });

  // we use our own write logic because cpptoml doesn't
  // allow us to specify comments :(
  std::string last_category;
  bool last_multiline_description = false;
  xe::StringBuffer sb;
  for (auto config_var : vars) {
    if (config_var->is_transient()) {
      continue;
    }

    if (last_category != config_var->category()) {
      if (!last_category.empty()) {
        sb.Append('\n', 2);
      }
      last_category = config_var->category();
      last_multiline_description = false;
      sb.AppendFormat("[{}]\n", last_category);
    } else if (last_multiline_description) {
      last_multiline_description = false;
      sb.Append('\n');
    }

    auto value = config_var->config_value();
    size_t line_count;
    if (xe::utf8::find_any_of(value, "\n") == std::string_view::npos) {
      auto line = fmt::format("{} = {}", config_var->name(),
                              config_var->config_value());
      sb.Append(line);
      line_count = xe::utf8::count(line);
    } else {
      auto lines = xe::utf8::split(value, "\n");
      auto first = lines.cbegin();
      sb.AppendFormat("{} = {}\n", config_var->name(), *first);
      auto last = std::prev(lines.cend());
      for (auto it = std::next(first); it != last; ++it) {
        sb.Append(*it);
        sb.Append('\n');
      }
      sb.Append(*last);
      line_count = xe::utf8::count(*last);
    }

    constexpr size_t value_alignment = 50;
    const auto& description = config_var->description();
    if (!description.empty()) {
      if (line_count < value_alignment) {
        sb.Append(' ', value_alignment - line_count);
      }
      if (xe::utf8::find_any_of(description, "\n") == std::string_view::npos) {
        sb.AppendFormat("\t# {}\n", config_var->description());
      } else {
        auto lines = xe::utf8::split(description, "\n");
        auto first = lines.cbegin();
        sb.Append("\t# ");
        sb.Append(*first);
        sb.Append('\n');
        for (auto it = std::next(first); it != lines.cend(); ++it) {
          sb.Append(' ', value_alignment);
          sb.Append("\t# ");
          sb.Append(*it);
          sb.Append('\n');
        }
        last_multiline_description = true;
      }
    }
  }

  // save the config file
  xe::filesystem::CreateParentFolder(config_path);

  auto handle = xe::filesystem::OpenFile(config_path, "wb");
  if (!handle) {
    XELOGE("Failed to open '{}' for writing.", config_path);
  } else {
    fwrite(sb.buffer(), 1, sb.length(), handle);
    fclose(handle);
  }

  // Notify that config was saved
  if (config_saved_callback) {
    config_saved_callback();
  }
}

void SetConfigSavedCallback(std::function<void()> callback) {
  config_saved_callback = callback;
}

void SetupConfig(const std::filesystem::path& config_folder) {
  config::config_folder = config_folder;
  // check if the user specified a specific config to load
  if (!cvars::config.empty()) {
    config_path = xe::to_path(cvars::config);
    if (std::filesystem::exists(config_path)) {
      // An external config file may contain only explicit overrides - in this
      // case, it will likely not contain the defaults version; don't update
      // from the version 0 in this case. Or, it may be a full config - in this
      // case, if it's recent enough (created at least in 2021), it will contain
      // the version number - updates the defaults in it.
      ReadConfig(config_path, false);
      return;
    }
  }
  // if the user specified a --config argument, but the file doesn't exist,
  // let's also load the default config
  if (!config_folder.empty()) {
    config_path = config_folder / config_name;
    if (std::filesystem::exists(config_path)) {
      ReadConfig(config_path, true);
    }
    // Re-save the loaded config to present the most up-to-date list of
    // parameters to the user, if new options were added, descriptions were
    // updated, or default values were changed.
    SaveConfig();
  }
}

}  // namespace config