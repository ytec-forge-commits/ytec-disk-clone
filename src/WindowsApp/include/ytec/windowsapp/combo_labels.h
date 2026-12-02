#pragma once

#include <Windows.h>

#include <span>
#include <string_view>

namespace ytec::windowsapp {

// Relabel an existing, unsorted drop-down list without changing its order,
// item data, selection or enabled state. A mismatch is refused before mutation.
// On allocation failure, already translated labels may remain, but choices
// retain their original meaning. Only controls owned by the calling UI thread
// are accepted.
[[nodiscard]] bool relabel_combo_choices(
    HWND combo, std::span<const std::wstring_view> labels);

}  // namespace ytec::windowsapp
