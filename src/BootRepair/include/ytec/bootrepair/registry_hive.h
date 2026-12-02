#pragma once

#include "ytec/clonecore/result.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ytec::bootrepair {

struct WindowsCurrentVersionValues final {
  std::uint32_t major{};
  std::wstring build;
  std::wstring installation_type;
};

// Reads only these three values from an untrusted standalone SOFTWARE hive:
// CurrentMajorVersionNumber, CurrentBuildNumber, and InstallationType. The
// file is opened GENERIC_READ without write/delete sharing. All hive bins,
// cells, indices, lengths, and value types reached by the fixed path are
// bounds checked. Transaction logs are never replayed and no bytes are saved.
[[nodiscard]] clonecore::Result<WindowsCurrentVersionValues>
read_windows_current_version_from_hive(const std::wstring& hive_path);

struct BcdHiveElement final {
  std::uint32_t registry_type{};
  std::vector<std::byte> bytes;
};

struct BcdHiveObject final {
  std::wstring guid;
  std::uint32_t type{};
};

// Reads Objects/{explicit GUID}/Description/Type from one read-only snapshot.
// At most 256 objects and a 16 MiB file are accepted. Every object must have
// a nonzero GUID and a four-byte REG_DWORD Type; malformed siblings fail the
// complete observation. GUIDs are returned in lowercase. Types are raw values,
// not proof of a Windows installation or of a target-device binding.
[[nodiscard]] clonecore::Result<std::vector<BcdHiveObject>>
read_bcd_objects_from_hive(const std::wstring& hive_path);

// Bounded, read-only lookup of Objects/{GUID}/Elements/{8 hex digits}/Element.
// Does not load the hive into the registry, replay logs, or change descriptors.
// BCD files are limited to 16 MiB and element payloads to 512 bytes.
// Only local drive-absolute file paths are accepted; NUL, traversal, UNC,
// device paths and alternate data streams are rejected before any file I/O.
// Callers must interpret the returned registry type and exact element format.
[[nodiscard]] clonecore::Result<BcdHiveElement> read_bcd_element_from_hive(
    const std::wstring& hive_path,
    std::wstring_view object_guid,
    std::wstring_view element_id);

}  // namespace ytec::bootrepair
