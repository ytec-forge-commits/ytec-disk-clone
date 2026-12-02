#pragma once
#include "ytec/windowsapp/media_driver_review.h"
#include "ytec/windowsapp/localization.h"
#include <Windows.h>
#include <optional>
namespace ytec::windowsapp {
// Modal, read-only review. Cancellation returns an empty optional. Discovery
// runs off the UI thread; the native servicing owner rechecks all selections.
[[nodiscard]] clonecore::Result<std::optional<RescueMediaDriverSelection>>
show_rescue_media_driver_picker(HWND owner, UiLanguage language, HFONT font);
}
