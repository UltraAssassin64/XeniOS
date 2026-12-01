/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_SHADER_CACHE_PATHS_IOS_H_
#define XENIA_UI_SHADER_CACHE_PATHS_IOS_H_

// Where the iOS app keeps its shader cache (the "shaders" folder that
// MetalCommandProcessor::InitializeShaderStorage fills), shared by the app
// start-up (xenia_main_ios.mm) and the launcher UI (windowed_app_main_ios.mm).
//
// The TrollStore build has com.apple.private.security.no-sandbox, so the cache
// goes to /var/mobile/Library/XeniOS/Cache, outside the app's data container:
// deleting the app and installing another build keeps it. Builds that can't
// write there (sandboxed sideloads) keep it in Library/Caches/xenia as before.

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#include <vector>

namespace xe {
namespace ui {
namespace ios {

// Now that the cache outlives the app, entries written by an older build are
// reused by newer ones. Their keys already cover the translated SPIR-V, the
// SPIRV-Cross options (kMslSourceCacheSchemaVersion) and spirv2air's kVersion;
// bump this when something else changes what a cached file means (for
// example a SPIRV-Cross update), and every cached shader is dropped once.
inline constexpr uint32_t kShaderCacheFormatVersion = 1;

inline std::filesystem::path PersistentShaderCacheRoot() {
  return std::filesystem::path("/var/mobile/Library/XeniOS/Cache");
}

// The root in use and the app container's cache folder, recorded at start-up
// by ResolveShaderCacheRoot. Main thread only.
inline std::filesystem::path& ActiveShaderCacheRootStorage() {
  static std::filesystem::path root;
  return root;
}

inline std::filesystem::path& ContainerCacheRootStorage() {
  static std::filesystem::path root;
  return root;
}

inline const std::filesystem::path& ActiveShaderCacheRoot() {
  return ActiveShaderCacheRootStorage();
}

inline bool IsShaderCachePersistent() {
  return ActiveShaderCacheRoot() == PersistentShaderCacheRoot();
}

// Why the persistent root was not used (empty when it was, or when it was
// not tried), for the start-up log.
inline std::string& PersistentShaderCacheFailureStorage() {
  static std::string reason;
  return reason;
}

inline const std::string& PersistentShaderCacheFailure() {
  return PersistentShaderCacheFailureStorage();
}

inline bool IsWritableDirectory(const std::filesystem::path& dir,
                                std::string* failure = nullptr) {
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) {
    if (failure) {
      *failure = "creating " + dir.string() + ": " + ec.message();
    }
    return false;
  }
  if (!std::filesystem::is_directory(dir, ec)) {
    if (failure) {
      *failure = dir.string() + " is not a folder";
    }
    return false;
  }
  const std::filesystem::path probe = dir / ".xenios_write_test";
  bool ok = false;
  int open_errno = 0;
  {
    errno = 0;
    std::ofstream file(probe, std::ios::binary | std::ios::trunc);
    open_errno = errno;
    if (file) {
      file << "ok";
      file.flush();
      ok = file.good();
    }
  }
  if (!ok && failure) {
    *failure = "writing in " + dir.string() + ": " +
               (open_errno ? std::strerror(open_errno) : "write failed");
  }
  std::filesystem::remove(probe, ec);
  return ok;
}

// Total size of the regular files under path, 0 if it doesn't exist.
inline uint64_t DirectorySizeBytes(const std::filesystem::path& path) {
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    return 0;
  }
  uint64_t total = 0;
  std::filesystem::recursive_directory_iterator it(
      path, std::filesystem::directory_options::skip_permission_denied, ec);
  const std::filesystem::recursive_directory_iterator end;
  while (!ec && it != end) {
    std::error_code entry_ec;
    if (it->is_regular_file(entry_ec)) {
      const uintmax_t size = it->file_size(entry_ec);
      if (!entry_ec) {
        total += size;
      }
    }
    it.increment(ec);
  }
  return total;
}

inline std::filesystem::path ShaderCacheFormatMarkerPath(
    const std::filesystem::path& root) {
  return root / "shaders" / "format_version";
}

// Drops root/shaders if it was written with another kShaderCacheFormatVersion,
// and records the current one.
inline void CheckShaderCacheFormat(const std::filesystem::path& root) {
  std::error_code ec;
  const std::filesystem::path marker = ShaderCacheFormatMarkerPath(root);
  const std::string expected = std::to_string(kShaderCacheFormatVersion);
  if (std::filesystem::exists(marker, ec)) {
    std::string found;
    {
      std::ifstream file(marker);
      std::getline(file, found);
    }
    if (found == expected) {
      return;
    }
    std::filesystem::remove_all(root / "shaders", ec);
  }
  std::filesystem::create_directories(root / "shaders", ec);
  std::ofstream file(marker, std::ios::trunc);
  file << expected << "\n";
}

// Picks the shader cache root. container_cache_root is the cache folder in
// the app's container (Library/Caches/xenia); allow_persistent is false when
// the user set cache_root themselves. A cache left in the container by an
// earlier build is moved to the persistent root, or deleted if that root
// already has one. Records both roots for the functions below.
inline std::filesystem::path ResolveShaderCacheRoot(
    const std::filesystem::path& container_cache_root, bool allow_persistent) {
  std::filesystem::path root = container_cache_root;
  const std::filesystem::path persistent = PersistentShaderCacheRoot();
  PersistentShaderCacheFailureStorage().clear();
  if (allow_persistent &&
      IsWritableDirectory(persistent, &PersistentShaderCacheFailureStorage())) {
    root = persistent;
    std::error_code ec;
    const std::filesystem::path legacy = container_cache_root / "shaders";
    if (std::filesystem::exists(legacy, ec)) {
      const std::filesystem::path target = persistent / "shaders";
      bool moved = false;
      if (!std::filesystem::exists(target, ec)) {
        std::filesystem::rename(legacy, target, ec);
        moved = !ec;
      }
      if (!moved) {
        std::filesystem::remove_all(legacy, ec);
      }
    }
  }
  CheckShaderCacheFormat(root);
  ActiveShaderCacheRootStorage() = root;
  ContainerCacheRootStorage() = container_cache_root;
  return root;
}

// Every shader cache root this app may have written to: the active one, and
// the container's one if different (left by a build without the persistent
// root).
inline void ForEachShaderCacheRoot(
    const std::function<void(const std::filesystem::path&)>& fn) {
  const std::filesystem::path& active = ActiveShaderCacheRoot();
  const std::filesystem::path& container_cache_root =
      ContainerCacheRootStorage();
  if (!active.empty()) {
    fn(active);
  }
  if (!container_cache_root.empty() && container_cache_root != active) {
    fn(container_cache_root);
  }
}

// The folders holding one title's cached shaders: one per GPU name under
// shaders/metal/local.
inline std::vector<std::filesystem::path> TitleShaderCacheDirectories(
    uint32_t title_id) {
  char title_id_name[9] = {};
  std::snprintf(title_id_name, sizeof(title_id_name), "%08X", title_id);
  std::vector<std::filesystem::path> dirs;
  ForEachShaderCacheRoot([&](const std::filesystem::path& root) {
    std::error_code ec;
    const std::filesystem::path local = root / "shaders" / "metal" / "local";
    if (!std::filesystem::is_directory(local, ec)) {
      return;
    }
    for (std::filesystem::directory_iterator it(local, ec), end;
         !ec && it != end; it.increment(ec)) {
      std::error_code entry_ec;
      if (!it->is_directory(entry_ec)) {
        continue;
      }
      const std::filesystem::path dir = it->path() / title_id_name;
      if (std::filesystem::is_directory(dir, entry_ec)) {
        dirs.push_back(dir);
      }
    }
  });
  return dirs;
}

inline uint64_t TitleShaderCacheSizeBytes(uint32_t title_id) {
  uint64_t total = 0;
  for (const std::filesystem::path& dir :
       TitleShaderCacheDirectories(title_id)) {
    total += DirectorySizeBytes(dir);
  }
  return total;
}

// Deletes one title's cached shaders. Returns false if any folder remains.
inline bool DeleteTitleShaderCache(uint32_t title_id) {
  bool ok = true;
  for (const std::filesystem::path& dir :
       TitleShaderCacheDirectories(title_id)) {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    if (ec || std::filesystem::exists(dir, ec)) {
      ok = false;
    }
  }
  return ok;
}

inline uint64_t AllShaderCachesSizeBytes() {
  uint64_t total = 0;
  ForEachShaderCacheRoot([&](const std::filesystem::path& root) {
    total += DirectorySizeBytes(root / "shaders");
  });
  return total;
}

// Deletes every title's cached shaders. Returns false if anything remains.
inline bool DeleteAllShaderCaches() {
  bool ok = true;
  ForEachShaderCacheRoot([&](const std::filesystem::path& root) {
    std::error_code ec;
    const std::filesystem::path shaders = root / "shaders";
    std::filesystem::remove_all(shaders, ec);
    if (ec || std::filesystem::exists(shaders, ec)) {
      ok = false;
    }
  });
  if (!ActiveShaderCacheRoot().empty()) {
    CheckShaderCacheFormat(ActiveShaderCacheRoot());
  }
  return ok;
}

}  // namespace ios
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_SHADER_CACHE_PATHS_IOS_H_
