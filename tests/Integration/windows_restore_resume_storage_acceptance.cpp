// Read-only native acceptance for the explicitly created isolated test VM.
// No disk writer, offline mutation, layout preparation or restore engine is invoked.
#include "ytec/windowsapp/online_restore_resume_storage.h"
#include "ytec/windowsapp/online_image_restore_resume.h"
#include "ytec/diskmodel/disk_inventory.h"

#include <Windows.h>
#include <array>
#include <iostream>

int main(const int argc, const char* const* argv) {
  std::size_t expected_protected_domains = 1U;
  if (argc == 2 && std::string_view(argv[1]) == "--expect-two-protected-domains") {
    expected_protected_domains = 2U;
  } else if (argc != 1) {
    std::cerr << "Unsupported acceptance mode\n";
    return 2;
  }
  std::array<wchar_t, MAX_COMPUTERNAME_LENGTH + 1U> computer{};
  DWORD count = static_cast<DWORD>(computer.size());
  if (!GetComputerNameW(computer.data(), &count) ||
      std::wstring_view(computer.data(), count) != L"YTDCLONE-W10") {
    std::cerr << "This acceptance runs only in the authorized synthetic test VM\n";
    return 2;
  }
  const auto report_error = [](const ytec::clonecore::Error& error) {
    std::wcout << L"{\"result\":\"FAIL\",\"operation\":\"" << error.operation
               << L"\",\"native_code\":" << error.native_code << L"}\n";
    return 1;
  };
  auto host = ytec::windowsapp::observe_online_restore_resume_windows_host_storage_v1();
  if (!host) { return report_error(host.error()); }
  auto platform = ytec::windowsapp::make_online_restore_resume_windows_storage_platform_v1();
  if (!platform) { return report_error(platform.error()); }
  auto inventory = ytec::diskmodel::make_windows_disk_inventory_provider();
  if (!inventory) { return 1; }
  auto disks = inventory->enumerate();
  if (!disks) { return report_error(disks.error()); }
  if (!disks.value().issues.empty()) { return 1; }
  std::size_t protected_system_disks = 0U;
  std::size_t protected_physical_disks = 0U;
  for (const auto& disk : disks.value().disks) {
    auto identity = ytec::diskmodel::make_stable_disk_identity(disk, disk.is_system_disk);
    if (!identity) { return report_error(identity.error()); }
    auto protected_target = platform.value().is_protected_windows_storage(identity.value(), {});
    if (!protected_target) { return report_error(protected_target.error()); }
    if (disk.is_system_disk && !protected_target.value()) { return 1; }
    if (protected_target.value()) {
      ++protected_physical_disks;
      if (disk.is_system_disk) { ++protected_system_disks; }
    }
  }
  if (protected_system_disks == 0U || !host.value().administrator ||
      host.value().protected_storage.size() != expected_protected_domains ||
      protected_physical_disks != expected_protected_domains ||
      !host.value().complete_protected_volume_query ||
      !host.value().all_protected_identities_from_open_handles) { return 1; }
  auto inspected = ytec::windowsapp::execute_online_image_restore_resume_with_windows_apis_v1({}, {});
  if (!inspected) { return report_error(inspected.error()); }
  if (inspected.value().kind != ytec::restoreresume::DirectImageRestoreResumeOutcomeKind::no_slot) {
    return 1;
  }
  std::cout << "{\"result\":\"PASS\",\"administrator\":true,\"normal_windows\":true,"
               "\"complete_protected_volume_query\":true,\"identities_from_open_handles\":true,"
               "\"system_target_rejected\":true,\"fixed_slot_native_inspect\":true,\"protected_domains\":"
            << host.value().protected_storage.size()
            << ",\"protected_physical_targets_rejected\":" << protected_physical_disks
            << ",\"destructive_io\":false}\n";
  return 0;
}
