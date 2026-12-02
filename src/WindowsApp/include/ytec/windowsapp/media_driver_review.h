#pragma once
#include "ytec/windowsapp/media_creation.h"
#include "ytec/mediabuilder/driver_selection.h"
#include <span>
namespace ytec::windowsapp {
// Read-only GUI review to typed request. This does not authorize servicing;
// the native owner must rediscover these content-bound tokens and verify/hold
// the actual sources before injecting anything.
[[nodiscard]] clonecore::Result<RescueMediaDriverSelection>
make_reviewed_rescue_media_driver_selection_v1(
    std::span<const mediabuilder::DriverDiscoveryReport> reports,
    std::span<const std::string> selected_ids,
    bool explicitly_no_drivers,
    const std::wstring& manufacturer_root);
}
