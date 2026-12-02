#pragma once

#include "esp_bcd_tree.h"

#include <Windows.h>

namespace ytec::vssrequester::detail {

struct EspWinReRegistration final {
  GUID disk;
  GUID windows_partition;
  GUID recovery_partition;
  std::wstring_view recovery_loader;
  std::wstring_view recovery_directory;
};

// Checks Enabled WinRE registration in the sealed tree parsed from the held
// ESP, using identities from the independently checked GPT and VSS inputs.
[[nodiscard]] bool verify_esp_winre_registration(const EspBcdTree& tree,
    const EspWinReRegistration& expected, EspBcdCheckpoint checkpoint, void* context) noexcept;

}
