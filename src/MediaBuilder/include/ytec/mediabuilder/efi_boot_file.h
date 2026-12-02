#pragma once
#include <cstddef>
#include <span>
namespace ytec::mediabuilder {
// Structural check only. Trust and mounted-WIM provenance are separately
// verified on held native files before any boot file is consumed.
[[nodiscard]] bool is_amd64_efi_application(std::span<const std::byte>) noexcept;
}
