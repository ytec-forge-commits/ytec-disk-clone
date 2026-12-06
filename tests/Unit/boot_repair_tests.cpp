#include "ytec/bootrepair/bcdboot.h"
#include "ytec/bootrepair/offline_windows.h"
#include "ytec/bootrepair/registry_hive.h"
#include "ytec/bootrepair/winre_xml.h"
#include "ytec/bootrepair/winre_bcd.h"
#include "ytec/bootrepair/bcd_store_set.h"
#include "ytec/bootrepair/clone_source_ntfs_bcd_snapshot.h"
#include "ytec/bootrepair/standalone_repair.h"
#include "ytec/bootrepair/system_volume_mount.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

struct TestFailure final {
  std::string message;
};

void check(const bool condition, const std::string& message) {
  if (!condition) {
    throw TestFailure{message};
  }
}

class TemporaryVersionHive final {
 public:
  TemporaryVersionHive(
      const DWORD major,
      const std::wstring& build,
      const std::wstring& installation_type) {
    std::array<wchar_t, MAX_PATH> temporary_directory{};
    const DWORD directory_length = GetTempPathW(
        static_cast<DWORD>(temporary_directory.size()),
        temporary_directory.data());
    if (directory_length == 0 ||
        directory_length >= temporary_directory.size()) {
      throw TestFailure{"Could not resolve the temporary directory"};
    }

    std::array<wchar_t, MAX_PATH> temporary_file{};
    if (GetTempFileNameW(
            temporary_directory.data(),
            L"YTH",
            0,
            temporary_file.data()) == 0) {
      throw TestFailure{"Could not reserve a temporary hive name"};
    }
    path_ = temporary_file.data();
    if (!DeleteFileW(path_.c_str())) {
      throw TestFailure{"Could not prepare an absent application hive path"};
    }

    HKEY hive{};
    LSTATUS status = RegLoadAppKeyW(
        path_.c_str(), &hive, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0);
    if (status != ERROR_SUCCESS) {
      cleanup();
      throw TestFailure{"Could not create a synthetic application hive"};
    }

    HKEY version_key{};
    status = RegCreateKeyExW(
        hive,
        L"Microsoft\\Windows NT\\CurrentVersion",
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE,
        nullptr,
        &version_key,
        nullptr);
    if (status == ERROR_SUCCESS) {
      status = RegSetValueExW(
          version_key,
          L"CurrentMajorVersionNumber",
          0,
          REG_DWORD,
          reinterpret_cast<const BYTE*>(&major),
          sizeof(major));
    }
    if (status == ERROR_SUCCESS) {
      status = set_text_value(
          version_key, L"CurrentBuildNumber", build);
    }
    if (status == ERROR_SUCCESS) {
      status = set_text_value(
          version_key, L"InstallationType", installation_type);
    }
    if (status == ERROR_SUCCESS) {
      status = RegFlushKey(hive);
    }
    if (version_key != nullptr) {
      RegCloseKey(version_key);
    }
    RegCloseKey(hive);
    if (status != ERROR_SUCCESS) {
      cleanup();
      throw TestFailure{"Could not populate the synthetic application hive"};
    }
  }

  ~TemporaryVersionHive() { cleanup(); }

  TemporaryVersionHive(const TemporaryVersionHive&) = delete;
  TemporaryVersionHive& operator=(const TemporaryVersionHive&) = delete;

  [[nodiscard]] const std::wstring& path() const noexcept { return path_; }

 private:
  static LSTATUS set_text_value(
      const HKEY key,
      const wchar_t* const name,
      const std::wstring& value) {
    const auto bytes = static_cast<DWORD>(
        (value.size() + 1U) * sizeof(wchar_t));
    return RegSetValueExW(
        key,
        name,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()),
        bytes);
  }

  void cleanup() noexcept {
    if (path_.empty()) {
      return;
    }
    (void)DeleteFileW(path_.c_str());
    (void)DeleteFileW((path_ + L".LOG1").c_str());
    (void)DeleteFileW((path_ + L".LOG2").c_str());
  }

  std::wstring path_;
};

class TemporaryBcdHive final {
 public:
  explicit TemporaryBcdHive(const bool include_boot_manager) {
    std::array<wchar_t, MAX_PATH> temporary_directory{};
    const DWORD directory_length = GetTempPathW(
        static_cast<DWORD>(temporary_directory.size()),
        temporary_directory.data());
    if (directory_length == 0U ||
        directory_length >= temporary_directory.size()) {
      throw TestFailure{"Could not resolve the BCD temp directory"};
    }
    std::array<wchar_t, MAX_PATH> temporary_file{};
    if (GetTempFileNameW(
            temporary_directory.data(), L"YTB", 0U,
            temporary_file.data()) == 0U) {
      throw TestFailure{"Could not reserve a BCD hive path"};
    }
    path_ = temporary_file.data();
    if (!DeleteFileW(path_.c_str())) {
      throw TestFailure{"Could not prepare an absent BCD hive path"};
    }

    HKEY hive = nullptr;
    LSTATUS status = RegLoadAppKeyW(
        path_.c_str(),
        &hive,
        KEY_ALL_ACCESS,
        REG_PROCESS_APPKEY,
        0U);
    if (status != ERROR_SUCCESS || hive == nullptr) {
      cleanup();
      throw TestFailure{"Could not create a synthetic BCD hive"};
    }
    HKEY objects = nullptr;
    status = RegCreateKeyExW(
        hive,
        L"Objects",
        0U,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_ALL_ACCESS,
        nullptr,
        &objects,
        nullptr);
    HKEY boot_manager = nullptr;
    if (status == ERROR_SUCCESS && include_boot_manager) {
      status = RegCreateKeyExW(
          objects,
          L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}",
          0U,
          nullptr,
          REG_OPTION_NON_VOLATILE,
          KEY_READ,
          nullptr,
          &boot_manager,
          nullptr);
    }
    if (status == ERROR_SUCCESS) {
      status = RegFlushKey(hive);
    }
    if (boot_manager != nullptr) {
      (void)RegCloseKey(boot_manager);
    }
    if (objects != nullptr) {
      (void)RegCloseKey(objects);
    }
    (void)RegCloseKey(hive);
    if (status != ERROR_SUCCESS) {
      cleanup();
      throw TestFailure{"Could not populate a synthetic BCD hive"};
    }
  }

  ~TemporaryBcdHive() { cleanup(); }

  TemporaryBcdHive(const TemporaryBcdHive&) = delete;
  TemporaryBcdHive& operator=(const TemporaryBcdHive&) = delete;

  [[nodiscard]] const std::wstring& path() const noexcept { return path_; }

  void write_element(
      const std::wstring& object,
      const std::wstring& element,
      const DWORD type,
      const std::vector<BYTE>& bytes) {
    HKEY hive = nullptr;
    LSTATUS status = RegLoadAppKeyW(
        path_.c_str(), &hive, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0U);
    check(status == ERROR_SUCCESS && hive != nullptr,
          "Synthetic BCD must reopen for test setup");
    HKEY key = nullptr;
    const std::wstring key_path =
        L"Objects\\" + object + L"\\Elements\\" + element;
    status = RegCreateKeyExW(
        hive, key_path.c_str(), 0U, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE, nullptr, &key, nullptr);
    if (status == ERROR_SUCCESS) {
      status = RegSetValueExW(
          key, L"Element", 0U, type, bytes.data(),
          static_cast<DWORD>(bytes.size()));
    }
    if (status == ERROR_SUCCESS) {
      status = RegFlushKey(hive);
    }
    if (key != nullptr) {
      (void)RegCloseKey(key);
    }
    (void)RegCloseKey(hive);
    check(status == ERROR_SUCCESS, "Synthetic BCD element setup must finish");
  }

  void write_object_type(
      const std::wstring& object, const DWORD type,
      const std::vector<BYTE>& bytes) {
    HKEY hive = nullptr;
    LSTATUS status = RegLoadAppKeyW(
        path_.c_str(), &hive, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0U);
    check(status == ERROR_SUCCESS && hive != nullptr,
          "Synthetic BCD must reopen for object setup");
    HKEY key = nullptr;
    const auto key_path = L"Objects\\" + object + L"\\Description";
    status = RegCreateKeyExW(
        hive, key_path.c_str(), 0U, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE, nullptr, &key, nullptr);
    if (status == ERROR_SUCCESS) {
      status = RegSetValueExW(key, L"Type", 0U, type, bytes.data(),
                             static_cast<DWORD>(bytes.size()));
    }
    if (status == ERROR_SUCCESS) {
      status = RegFlushKey(hive);
    }
    if (key != nullptr) {
      (void)RegCloseKey(key);
    }
    (void)RegCloseKey(hive);
    check(status == ERROR_SUCCESS, "Synthetic BCD object setup must finish");
  }

 private:
  void cleanup() noexcept {
    if (path_.empty()) {
      return;
    }
    (void)DeleteFileW(path_.c_str());
    (void)DeleteFileW((path_ + L".LOG1").c_str());
    (void)DeleteFileW((path_ + L".LOG2").c_str());
  }

  std::wstring path_;
};

ytec::clonecore::Error mock_error(const std::wstring& operation) {
  return ytec::clonecore::Error{
      .code = ytec::clonecore::ErrorCode::verification_failed,
      .native_code = ERROR_INVALID_DATA,
      .operation = operation,
      .message = L"モック検証失敗",
  };
}

class MockTrustVerifier final
    : public ytec::bootrepair::IExecutableTrustVerifier {
 public:
  ytec::clonecore::Status verify_microsoft_signed(
      const std::wstring& executable_path) override {
    ++call_count;
    received_path = executable_path;
    if (should_fail) {
      return ytec::clonecore::Status::failure(mock_error(L"モック署名検証"));
    }
    return ytec::clonecore::success_status();
  }

  std::wstring received_path;
  int call_count{};
  bool should_fail{};
};

class MockProcessRunner final : public ytec::bootrepair::IProcessRunner {
 public:
  ytec::clonecore::Result<ytec::bootrepair::ProcessResult> run(
      const std::wstring& executable_path,
      const std::vector<std::wstring>& arguments,
      const std::wstring& working_directory) override {
    ++call_count;
    received_path = executable_path;
    received_arguments = arguments;
    received_argument_sets.push_back(arguments);
    received_working_directory = working_directory;
    if (on_run_with_index) {
      on_run_with_index(call_count);
    } else if (on_run) {
      on_run();
    }
    return ytec::clonecore::Result<ytec::bootrepair::ProcessResult>::success(
        ytec::bootrepair::ProcessResult{
            .exit_code = exit_code,
            .standard_output = "mock stdout",
            .standard_error = "mock stderr",
        });
  }

  std::wstring received_path;
  std::wstring received_working_directory;
  std::vector<std::wstring> received_arguments;
  std::vector<std::vector<std::wstring>> received_argument_sets;
  std::uint32_t exit_code{};
  int call_count{};
  std::function<void()> on_run;
  std::function<void(int)> on_run_with_index;
};

class MockBcdStoreFileSystem final
    : public ytec::bootrepair::IBcdStoreFileSystem {
 public:
  ytec::clonecore::Result<bool> is_regular_non_reparse_file(
      const std::wstring& path) override {
    const auto identity = observe_regular_file_identity(path);
    if (!identity) {
      return ytec::clonecore::Result<bool>::failure(identity.error());
    }
    return ytec::clonecore::Result<bool>::success(
        identity.value().has_value());
  }

  ytec::clonecore::Result<
      std::optional<ytec::bootrepair::BcdStoreFileIdentity>>
  observe_regular_file_identity(const std::wstring& path) override {
    ++query_count;
    if (query_fails) {
      return ytec::clonecore::Result<
          std::optional<ytec::bootrepair::BcdStoreFileIdentity>>::failure(
          mock_error(L"モックBCD属性確認"));
    }
    if (!files.contains(path)) {
      return ytec::clonecore::Result<
          std::optional<ytec::bootrepair::BcdStoreFileIdentity>>::success(
          std::nullopt);
    }
    return ytec::clonecore::Result<
        std::optional<ytec::bootrepair::BcdStoreFileIdentity>>::success(
        identity_for(path));
  }

  ytec::clonecore::Status move_file_no_replace(
      const std::wstring& source,
      const std::wstring& destination,
      const ytec::bootrepair::BcdStoreFileIdentity&
          expected_source) override {
    moves.emplace_back(source, destination);
    if (move_fails || !files.contains(source) ||
        files.contains(destination)) {
      return ytec::clonecore::Status::failure(
          mock_error(L"モックBCD移動"));
    }
    const auto source_identity = identity_for(source);
    if (!ytec::bootrepair::equivalent_bcd_store_file_identity(
            expected_source, source_identity)) {
      return ytec::clonecore::Status::failure(
          mock_error(L"モックBCD移動元identity"));
    }
    files.erase(source);
    files.insert(destination);
    identities.erase(source);
    identities.insert_or_assign(destination, source_identity);
    return ytec::clonecore::success_status();
  }

  ytec::clonecore::Status verify_bcd_store_read_only(
      const std::wstring& path) override {
    ++verification_count;
    if (verification_fails || !files.contains(path)) {
      return ytec::clonecore::Status::failure(
          mock_error(L"モックBCD hive検証"));
    }
    return ytec::clonecore::success_status();
  }

  ytec::clonecore::Status remove_file_if_identity_matches(
      const std::wstring& path,
      const ytec::bootrepair::BcdStoreFileIdentity& expected) override {
    removals.push_back(path);
    auto found = identities.find(path);
    if (replace_before_owned_remove && found != identities.end()) {
      ++found->second.change_time;
      replace_before_owned_remove = false;
    }
    if (remove_fails || !files.contains(path) ||
        found == identities.end() ||
        !ytec::bootrepair::equivalent_bcd_store_file_identity(
            expected, found->second)) {
      return ytec::clonecore::Status::failure(
          mock_error(L"モックBCD所有identity削除"));
    }
    files.erase(path);
    identities.erase(found);
    return ytec::clonecore::success_status();
  }

 private:
  ytec::bootrepair::BcdStoreFileIdentity identity_for(
      const std::wstring& path) {
    const auto found = identities.find(path);
    if (found != identities.end()) {
      return found->second;
    }
    ytec::bootrepair::BcdStoreFileIdentity identity{
        .volume_serial_number = 77U,
        .length = 4'096U,
        .last_write_time = next_identity,
        .change_time = next_identity,
    };
    identity.file_id[0] = static_cast<std::byte>(next_identity & 0xFFU);
    identity.file_id[1] =
        static_cast<std::byte>((next_identity >> 8U) & 0xFFU);
    ++next_identity;
    identities.insert_or_assign(path, identity);
    return identity;
  }

 public:

  void change_metadata_under(const std::wstring& directory_prefix) {
    for (const auto& path : files) {
      if (path.starts_with(directory_prefix)) {
        auto identity = identity_for(path);
        ++identity.change_time;
        identities.insert_or_assign(path, identity);
      }
    }
  }

  std::set<std::wstring> files;
  std::vector<std::pair<std::wstring, std::wstring>> moves;
  std::vector<std::wstring> removals;
  int query_count{};
  int verification_count{};
  bool query_fails{};
  bool verification_fails{};
  bool move_fails{};
  bool remove_fails{};
  bool replace_before_owned_remove{};

 private:
  std::map<std::wstring, ytec::bootrepair::BcdStoreFileIdentity> identities;
  std::uint64_t next_identity{1U};
};

ytec::bootrepair::BcdBootRequest valid_request() {
  return ytec::bootrepair::BcdBootRequest{
      .target_windows_directory = L"W:\\Windows",
      .target_system_partition_root = L"S:\\",
  };
}

ytec::diskmodel::InventoryReport boot_repair_inventory(
    const ytec::diskmodel::PartitionStyle style) {
  ytec::diskmodel::InventoryReport report;
  ytec::diskmodel::DiskInfo disk;
  disk.disk_number = 7;
  disk.device_path = L"\\\\.\\PhysicalDrive7";
  disk.device_instance_id = L"MOCK\\DISK\\7";
  disk.model = L"MOCK SYSTEM DISK";
  disk.size_bytes = 128ULL * 1024U * 1024U * 1024U;
  disk.logical_sector_size = 512;
  disk.physical_sector_size = 4096;
  disk.serial_suffix = "REPAIR07";
  disk.partition_style = style;
  disk.offline = false;
  disk.read_only = false;
  disk.removable = false;
  if (style == ytec::diskmodel::PartitionStyle::gpt) {
    disk.partitions.push_back(ytec::diskmodel::PartitionInfo{
        .number = 1,
        .offset_bytes = 1'048'576,
        .size_bytes = 272'629'760,
        .style = style,
        .type = L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",
    });
    disk.partitions.push_back(ytec::diskmodel::PartitionInfo{
        .number = 3,
        .offset_bytes = 290'455'552,
        .size_bytes = 100ULL * 1024U * 1024U * 1024U,
        .style = style,
        .type = L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",
    });
  } else {
    disk.partitions.push_back(ytec::diskmodel::PartitionInfo{
        .number = 1,
        .offset_bytes = 1'048'576,
        .size_bytes = 524'288'000,
        .style = style,
        .type = L"0x07",
        .bootable = true,
    });
    disk.partitions.push_back(ytec::diskmodel::PartitionInfo{
        .number = 2,
        .offset_bytes = 525'336'576,
        .size_bytes = 100ULL * 1024U * 1024U * 1024U,
        .style = style,
        .type = L"0x07",
    });
  }
  report.disks.push_back(std::move(disk));
  return report;
}

void test_uefi_standalone_target_is_bound_to_esp_and_windows() {
  const auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto selection = ytec::bootrepair::evaluate_boot_repair_target(
      ytec::bootrepair::BootRepairTargetRequest{
          .disk_number = 7,
          .windows_root = L"W:\\",
          .system_root = L"S:\\",
          .firmware = ytec::bootrepair::BcdBootFirmware::uefi,
      },
      inventory,
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 290'455'552,
          .extent_length = 100ULL * 1024U * 1024U * 1024U,
          .file_system = L"NTFS",
      },
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 1'048'576,
          .extent_length = 272'629'760,
          .file_system = L"FAT32",
      });
  check(selection.has_value(), "Valid offline GPT/UEFI target should pass");
  check(selection.value().windows_partition.number == 3,
        "Windows volume must bind to the basic-data partition");
  check(selection.value().system_partition.number == 1,
        "System volume must bind to the EFI system partition");
}

void test_uefi_standalone_target_rejects_cross_disk_esp() {
  const auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto selection = ytec::bootrepair::evaluate_boot_repair_target(
      ytec::bootrepair::BootRepairTargetRequest{
          .disk_number = 7,
          .windows_root = L"W:\\",
          .system_root = L"S:\\",
          .firmware = ytec::bootrepair::BcdBootFirmware::uefi,
      },
      inventory,
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 290'455'552,
          .extent_length = 100ULL * 1024U * 1024U * 1024U,
          .file_system = L"NTFS",
      },
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 8,
          .starting_offset = 1'048'576,
          .extent_length = 272'629'760,
          .file_system = L"FAT32",
      });
  check(!selection.has_value(),
        "An ESP on a different disk must fail closed");
  check(selection.error().code ==
            ytec::clonecore::ErrorCode::identity_mismatch,
        "Cross-disk system volume must be an identity failure");
}

void test_uefi_standalone_target_accepts_read_only_unassigned_esp_plan() {
  const auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto selection = ytec::bootrepair::evaluate_boot_repair_target(
      ytec::bootrepair::BootRepairTargetRequest{
          .disk_number = 7,
          .windows_root = L"W:\\",
          .system_root = L"",
          .firmware = ytec::bootrepair::BcdBootFirmware::uefi,
          .auto_mount_system_partition = true,
      },
      inventory,
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 290'455'552,
          .extent_length = 100ULL * 1024U * 1024U * 1024U,
          .file_system = L"NTFS",
      },
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 1'048'576,
          .extent_length = 272'629'760,
          .file_system = L"FAT32",
      });
  check(selection.has_value(),
        "Read-only preflight should accept an exact unassigned ESP plan");

  const auto conflicting = ytec::bootrepair::evaluate_boot_repair_target(
      ytec::bootrepair::BootRepairTargetRequest{
          .disk_number = 7,
          .windows_root = L"W:\\",
          .system_root = L"S:\\",
          .firmware = ytec::bootrepair::BcdBootFirmware::uefi,
          .auto_mount_system_partition = true,
      },
      inventory,
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 290'455'552,
          .extent_length = 100ULL * 1024U * 1024U * 1024U,
          .file_system = L"NTFS",
      },
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 1'048'576,
          .extent_length = 272'629'760,
          .file_system = L"FAT32",
      });
  check(!conflicting.has_value(),
        "Auto-mount and a caller-selected system root must not be combined");
}

void test_bios_standalone_target_requires_one_active_partition() {
  auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::mbr);
  inventory.disks[0].partitions[1].bootable = true;
  const auto selection = ytec::bootrepair::evaluate_boot_repair_target(
      ytec::bootrepair::BootRepairTargetRequest{
          .disk_number = 7,
          .windows_root = L"W:\\",
          .system_root = L"S:\\",
          .firmware = ytec::bootrepair::BcdBootFirmware::bios,
      },
      inventory,
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 525'336'576,
          .extent_length = 100ULL * 1024U * 1024U * 1024U,
          .file_system = L"NTFS",
      },
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 1'048'576,
          .extent_length = 524'288'000,
          .file_system = L"NTFS",
      });
  check(!selection.has_value(),
        "Ambiguous BIOS Active partitions must fail closed");
}

void test_standalone_confirmation_is_target_specific() {
  const auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto selection = ytec::bootrepair::evaluate_boot_repair_target(
      ytec::bootrepair::BootRepairTargetRequest{
          .disk_number = 7,
          .windows_root = L"W:\\",
          .system_root = L"S:\\",
          .firmware = ytec::bootrepair::BcdBootFirmware::uefi,
      },
      inventory,
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 290'455'552,
          .extent_length = 100ULL * 1024U * 1024U * 1024U,
          .file_system = L"NTFS",
      },
      ytec::bootrepair::BootRepairVolumeLocation{
          .disk_number = 7,
          .starting_offset = 1'048'576,
          .extent_length = 272'629'760,
          .file_system = L"FAT32",
      });
  check(selection.has_value(), "Fixture selection should pass");
  const std::wstring token =
      ytec::bootrepair::make_boot_repair_confirmation_token(
          selection.value().identity,
          ytec::bootrepair::BcdBootFirmware::uefi);
  check(token.find(L"REPAIR BOOT UEFI") == 0,
        "Confirmation must state the non-erasure operation and firmware");
  const auto valid = ytec::bootrepair::validate_boot_repair_selection(
      selection.value(),
      selection.value(),
      ytec::bootrepair::BcdBootFirmware::uefi,
      ytec::clonecore::TargetConfirmation{
          .first_step_acknowledged = true,
          .typed_token = token,
      });
  check(valid.has_value(), "Exact two-step confirmation should pass");
  auto changed_disk = selection.value();
  changed_disk.disk.partitions.front().name += L" changed";
  const auto changed_layout =
      ytec::bootrepair::validate_boot_repair_selection(
          selection.value(),
          changed_disk,
          ytec::bootrepair::BcdBootFirmware::uefi,
          ytec::clonecore::TargetConfirmation{
              .first_step_acknowledged = true,
              .typed_token = token,
          });
  check(!changed_layout.has_value(),
        "Any full-disk layout field change must invalidate execution");
  const auto invalid = ytec::bootrepair::validate_boot_repair_selection(
      selection.value(),
      selection.value(),
      ytec::bootrepair::BcdBootFirmware::uefi,
      ytec::clonecore::TargetConfirmation{
          .first_step_acknowledged = true,
          .typed_token = L"REPAIR BOOT WRONG",
      });
  check(!invalid.has_value(), "Wrong confirmation must fail");
}

void test_uefi_efi_ownership_is_rechecked_and_nvram_stays_disabled() {
  const ytec::bootrepair::EfiBootOwnershipEvidence safe{
      .state = ytec::bootrepair::EfiBootOwnershipState::
          microsoft_only_or_empty,
      .efi_directory_present = true,
      .microsoft_namespace_present = true,
      .microsoft_signed_efi_loader_count = 4U,
  };
  ytec::bootrepair::BootRepairTargetRequest request{
      .disk_number = 7U,
      .windows_root = L"W:\\",
      .system_root = L"S:\\",
      .firmware = ytec::bootrepair::BcdBootFirmware::uefi,
      .store_policy = ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh,
      .system_volume_identity_root =
          L"\\\\?\\Volume{11111111-2222-3333-4444-555555555555}\\",
      .require_efi_ownership_recheck = true,
      .expected_efi_ownership = safe,
  };
  check(ytec::bootrepair::validate_boot_repair_efi_ownership(request, safe)
            .has_value(),
        "Matching Microsoft-only EFI evidence should pass");

  auto changed = safe;
  ++changed.microsoft_signed_efi_loader_count;
  auto status = ytec::bootrepair::validate_boot_repair_efi_ownership(
      request, changed);
  check(!status.has_value() &&
            status.error().code ==
                ytec::clonecore::ErrorCode::identity_mismatch,
        "Any EFI observation change must invalidate execution");

  auto third_party = safe;
  third_party.state = ytec::bootrepair::EfiBootOwnershipState::
      non_microsoft_or_untrusted_present;
  third_party.non_microsoft_or_untrusted_entry_count = 1U;
  third_party.top_level_non_microsoft_namespace_count = 1U;
  request.expected_efi_ownership = third_party;
  status = ytec::bootrepair::validate_boot_repair_efi_ownership(
      request, third_party);
  check(!status.has_value() &&
            status.error().code ==
                ytec::clonecore::ErrorCode::confirmation_required,
        "Third-party EFI content must be preserved by refusing execution");

  request.third_party_efi_policy =
      ytec::bootrepair::BootRepairThirdPartyEfiPolicy::preserve;
  status = ytec::bootrepair::validate_boot_repair_efi_ownership(
      request, third_party);
  check(!status.has_value() &&
            status.error().code ==
                ytec::clonecore::ErrorCode::confirmation_required,
        "A standalone request must not reuse the reviewed-batch preserve policy");

  request.reviewed_multi_windows_batch = true;
  status = ytec::bootrepair::validate_boot_repair_efi_ownership(
      request, third_party);
  check(status.has_value(),
        "An exact reviewed-batch preserve policy should retain third-party EFI");

  request.third_party_efi_policy =
      ytec::bootrepair::BootRepairThirdPartyEfiPolicy::delete_non_microsoft;
  status = ytec::bootrepair::validate_boot_repair_efi_ownership(
      request, third_party);
  check(!status.has_value() &&
            status.error().code ==
                ytec::clonecore::ErrorCode::unsupported_layout,
        "The unimplemented third-party EFI delete transaction must stay disabled");

  request.expected_efi_ownership = safe;
  request.third_party_efi_policy =
      ytec::bootrepair::BootRepairThirdPartyEfiPolicy::not_applicable;
  request.reviewed_multi_windows_batch = false;
  request.update_current_pc_nvram = true;
  status = ytec::bootrepair::validate_boot_repair_efi_ownership(
      request, safe);
  check(!status.has_value() &&
            status.error().code ==
                ytec::clonecore::ErrorCode::unsupported_layout,
        "The direct existing-ESP path must not modify current-PC NVRAM");
}

void test_bcdboot_arguments_are_fixed_and_separate() {
  const auto arguments =
      ytec::bootrepair::build_bcdboot_arguments(valid_request());
  check(arguments.has_value(), "Valid target paths should be accepted");
  check(arguments.value().size() == 6, "BCDBoot must receive six fixed arguments");
  check(arguments.value()[0] == L"W:\\Windows", "Windows path is argv[1]");
  check(arguments.value()[1] == L"/s", "The /s switch must be fixed");
  check(arguments.value()[2] == L"S:\\", "ESP root is a separate argument");
  check(arguments.value()[4] == L"UEFI", "The Phase 1 request should use UEFI");
}

void test_bios_arguments_allow_active_windows_partition() {
  auto request = valid_request();
  request.target_system_partition_root = L"W:\\";
  request.firmware = ytec::bootrepair::BcdBootFirmware::bios;
  const auto arguments = ytec::bootrepair::build_bcdboot_arguments(request);
  check(arguments.has_value(), "BIOS BCDBoot should allow the active Windows volume");
  check(arguments.value()[2] == L"W:\\", "The active system root must remain separate argv");
  check(arguments.value()[4] == L"BIOS", "Only the fixed BIOS firmware value is allowed");
}

void test_fresh_store_policy_adds_fixed_c_switch() {
  auto request = valid_request();
  request.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  const auto arguments =
      ytec::bootrepair::build_bcdboot_arguments(request);
  check(arguments.has_value(), "Fresh BCD policy should be accepted");
  check(arguments.value().size() == 7,
        "Fresh BCD policy adds exactly one fixed argument");
  check(arguments.value().back() == L"/c",
        "Fresh BCD policy must use the documented /c switch");
}

void test_invalid_store_policy_is_rejected() {
  auto request = valid_request();
  request.store_policy =
      static_cast<ytec::bootrepair::BcdBootStorePolicy>(0xff);
  const auto arguments =
      ytec::bootrepair::build_bcdboot_arguments(request);
  check(!arguments.has_value(), "Unknown BCD policy must fail closed");
}

void test_bcd_store_path_is_fixed_by_firmware() {
  auto request = valid_request();
  const auto uefi = ytec::bootrepair::bcd_store_path(request);
  check(uefi.has_value(), "UEFI BCD path should be resolved");
  check(
      uefi.value() == L"S:\\EFI\\Microsoft\\Boot\\BCD",
      "UEFI BCD path must remain below the explicit ESP root");

  request.target_system_partition_root = L"W:\\";
  request.firmware = ytec::bootrepair::BcdBootFirmware::bios;
  const auto bios = ytec::bootrepair::bcd_store_path(request);
  check(bios.has_value(), "BIOS BCD path should be resolved");
  check(
      bios.value() == L"W:\\Boot\\BCD",
      "BIOS BCD path must remain below the explicit active system root");
}

void test_windows_bcd_hive_verifier_rejects_missing_objects_and_hardlinks() {
  TemporaryBcdHive valid(true);
  const auto accepted =
      ytec::bootrepair::verify_bcd_store_file_with_windows_apis(
          valid.path());
  check(accepted.has_value(), "A bounded synthetic BCD hive should verify");

  TemporaryBcdHive missing_boot_manager(false);
  const auto rejected =
      ytec::bootrepair::verify_bcd_store_file_with_windows_apis(
          missing_boot_manager.path());
  check(!rejected.has_value(), "A BCD without Boot Manager must be rejected");

  const std::wstring hardlink = valid.path() + L".hardlink";
  (void)DeleteFileW(hardlink.c_str());
  check(
      CreateHardLinkW(hardlink.c_str(), valid.path().c_str(), nullptr) != 0,
      "The synthetic hard-link fixture should be created");
  const auto linked =
      ytec::bootrepair::verify_bcd_store_file_with_windows_apis(hardlink);
  check(!linked.has_value(), "A hard-linked BCD path must fail closed");
  check(DeleteFileW(hardlink.c_str()) != 0,
        "The exact synthetic hard-link fixture should be removed");
}

void test_fresh_store_transaction_replaces_prior_store() {
  auto request = valid_request();
  request.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  const std::wstring backup = L"S:\\BCD.ytec-rebuild-backup";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  file_system.files.insert(store);
  runner.on_run = [&file_system, &store]() {
    file_system.files.insert(store);
  };

  const auto result =
      ytec::bootrepair::execute_bcdboot_with_store_transaction(
          request,
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(result.has_value(), "Fresh BCD transaction should succeed");
  check(verifier.call_count == 2,
        "BCDBoot must be trusted before mutation and again before launch");
  check(runner.call_count == 1, "BCDBoot must execute exactly once");
  check(file_system.files.contains(store),
        "The newly created BCD store must remain");
  check(!file_system.files.contains(backup),
        "The prior BCD backup must be removed after verification");
  check(result.value().prior_store_replaced,
        "The report must record replacement of an existing store");
  check(result.value().fresh_store_verified,
        "The report must record fresh-store verification");
  check(file_system.verification_count == 1,
        "A regular file alone is insufficient; the BCD hive must be opened");
}

void test_backup_survives_serviced_directory_metadata_changes() {
  for (const bool bios : {false, true}) {
    for (const bool multiple : {false, true}) {
      auto request = valid_request();
      request.store_policy = ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
      request.firmware = bios ? ytec::bootrepair::BcdBootFirmware::bios
                              : ytec::bootrepair::BcdBootFirmware::uefi;
      const std::wstring directory = bios ? L"S:\\Boot\\" : L"S:\\EFI\\Microsoft\\Boot\\";
      const std::wstring store = directory + L"BCD";
      MockTrustVerifier verifier;
      MockProcessRunner runner;
      MockBcdStoreFileSystem files;
      files.files.insert(store);
      // The real BCDBoot VM observation changed only the prior backup's
      // ChangeTime. Model that external servicing side effect, while keeping
      // the real transaction's strict identity and cleanup decisions.
      runner.on_run = [&]() {
        files.change_metadata_under(directory);
        files.files.insert(store);
      };
      if (multiple) {
        const auto result = ytec::bootrepair::execute_multi_windows_bcdboot_with_store_transaction(
            {request}, L"X:\\Windows\\System32", verifier, runner, files);
        check(result && result.value().prior_store_replaced && result.value().fresh_store_verified,
              "batch backup outside serviced directory must survive unrelated BCDBoot metadata changes");
      } else {
        const auto result = ytec::bootrepair::execute_bcdboot_with_store_transaction(
            request, L"X:\\Windows\\System32", verifier, runner, files);
        check(result && result.value().prior_store_replaced && result.value().fresh_store_verified,
              "single backup outside serviced directory must survive unrelated BCDBoot metadata changes");
      }
      check(files.files.size() == 1U && files.files.contains(store),
            "strict cleanup must remove only the unchanged prior backup and retain the verified fresh store");
    }
  }
}

void test_fresh_store_invalid_hive_restores_prior_store() {
  auto request = valid_request();
  request.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  const std::wstring backup = L"S:\\BCD.ytec-rebuild-backup";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  file_system.files.insert(store);
  file_system.verification_fails = true;
  runner.on_run = [&file_system, &store]() {
    file_system.files.insert(store);
  };

  const auto result =
      ytec::bootrepair::execute_bcdboot_with_store_transaction(
          request,
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(!result.has_value(), "An invalid BCD hive must fail verification");
  check(
      file_system.verification_count == 1 &&
          file_system.files.contains(store) &&
          !file_system.files.contains(backup) &&
          file_system.moves.size() == 2U &&
          file_system.removals.size() == 1U,
      "Invalid-hive verification must roll the original BCD back");
}

void test_fresh_store_failure_restores_prior_store() {
  auto request = valid_request();
  request.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  const std::wstring backup = L"S:\\BCD.ytec-rebuild-backup";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  file_system.files.insert(store);
  runner.exit_code = 7;
  runner.on_run = [&file_system, &store]() {
    file_system.files.insert(store);
  };

  const auto result =
      ytec::bootrepair::execute_bcdboot_with_store_transaction(
          request,
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(!result.has_value(), "A failed BCDBoot transaction must fail");
  check(file_system.files.contains(store),
        "The prior BCD must be restored after process failure");
  check(!file_system.files.contains(backup),
        "Rollback must not leave a renamed prior BCD");
  check(file_system.moves.size() == 2U,
        "Rollback must move the prior BCD out and back exactly once");
  check(file_system.removals.size() == 1U,
        "Rollback must remove a partial replacement before restoration");
}

void test_fresh_store_missing_output_restores_prior_store() {
  auto request = valid_request();
  request.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  const std::wstring backup = L"S:\\BCD.ytec-rebuild-backup";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  file_system.files.insert(store);

  const auto result =
      ytec::bootrepair::execute_bcdboot_with_store_transaction(
          request,
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(!result.has_value(),
        "BCDBoot success without a fresh store must not be accepted");
  check(file_system.files.contains(store),
        "The prior BCD must be restored when fresh output is missing");
  check(!file_system.files.contains(backup),
        "Missing output rollback must restore the original path");
}

void test_fresh_store_stale_backup_stops_before_process() {
  auto request = valid_request();
  request.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  file_system.files.insert(store);
  file_system.files.insert(store + L".ytec-rebuild-backup");

  const auto result =
      ytec::bootrepair::execute_bcdboot_with_store_transaction(
          request,
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(!result.has_value(), "A stale BCD backup must fail closed");
  check(runner.call_count == 0,
        "A stale backup must stop before BCDBoot execution");
  check(file_system.moves.empty(),
        "A stale backup must stop before changing either BCD file");
}

void test_multi_windows_bcd_transaction_is_one_ordered_commit() {
  auto first = valid_request();
  first.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  auto second = first;
  second.target_windows_directory = L"D:\\Windows";
  second.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::preserve_existing;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  const std::wstring backup = L"S:\\BCD.ytec-rebuild-backup";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  file_system.files.insert(store);
  runner.on_run = [&file_system, &store]() {
    file_system.files.insert(store);
  };

  const auto result = ytec::bootrepair::
      execute_multi_windows_bcdboot_with_store_transaction(
          {first, second},
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(result.has_value(), "Two reviewed Windows should commit together");
  check(
      result.value().windows_registrations.size() == 2U &&
          result.value().prior_store_replaced &&
          result.value().fresh_store_verified,
      "The combined report must retain every registration and one commit");
  check(
      verifier.call_count == 3 && runner.call_count == 2,
      "Trust must be checked before mutation and before both launches");
  check(file_system.verification_count == 2,
        "The BCD hive must be verified after every Windows registration");
  check(
      runner.received_argument_sets.size() == 2U &&
          runner.received_argument_sets[0].back() == L"/c" &&
          std::find(
              runner.received_argument_sets[1].begin(),
              runner.received_argument_sets[1].end(),
              L"/c") == runner.received_argument_sets[1].end() &&
          runner.received_argument_sets[0].front() == L"W:\\Windows" &&
          runner.received_argument_sets[1].front() == L"D:\\Windows" &&
          runner.received_argument_sets[0][1] == L"/s" &&
          runner.received_argument_sets[1][1] == L"/s" &&
          std::find(
              runner.received_argument_sets[0].begin(),
              runner.received_argument_sets[0].end(),
              L"/p") == runner.received_argument_sets[0].end() &&
          std::find(
              runner.received_argument_sets[1].begin(),
              runner.received_argument_sets[1].end(),
              L"/p") == runner.received_argument_sets[1].end(),
      "Priority order must remain and every call must target /s without NVRAM mutation");
  check(
      file_system.files.contains(store) &&
          !file_system.files.contains(backup) &&
          file_system.moves.size() == 1U &&
          file_system.removals.size() == 1U,
      "Successful multi-registration must remove only the prior backup");
}

void test_multi_windows_failure_rolls_back_the_whole_store() {
  auto first = valid_request();
  first.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  auto second = first;
  second.target_windows_directory = L"D:\\Windows";
  second.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::preserve_existing;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  const std::wstring backup = L"S:\\BCD.ytec-rebuild-backup";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  file_system.files.insert(store);
  runner.on_run_with_index = [&](const int call_count) {
    file_system.files.insert(store);
    if (call_count == 2) {
      runner.exit_code = 9U;
    }
  };

  const auto result = ytec::bootrepair::
      execute_multi_windows_bcdboot_with_store_transaction(
          {first, second},
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(!result.has_value(), "A later Windows failure must fail the batch");
  check(
      file_system.files.contains(store) &&
          !file_system.files.contains(backup) &&
          file_system.moves.size() == 2U &&
          file_system.removals.size() == 1U,
      "A later failure must remove the partial store and restore the original");
}

void test_multi_windows_missing_original_creates_verified_store() {
  auto request = valid_request();
  request.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  runner.on_run = [&file_system, &store]() {
    file_system.files.insert(store);
  };
  const auto result = ytec::bootrepair::
      execute_multi_windows_bcdboot_with_store_transaction(
          {request},
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(result.has_value(), "A missing BCD should be created and verified");
  check(
      file_system.files.contains(store) &&
          file_system.moves.empty() &&
          file_system.removals.empty() && runner.call_count == 1 &&
          file_system.verification_count == 1,
      "A new BCD must be kept only after identity and hive verification");
}

void test_multi_windows_missing_original_failure_removes_owned_partial() {
  auto request = valid_request();
  request.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  runner.exit_code = 9U;
  runner.on_run = [&file_system, &store]() {
    file_system.files.insert(store);
  };

  const auto result = ytec::bootrepair::
      execute_multi_windows_bcdboot_with_store_transaction(
          {request},
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(!result.has_value(), "A failed new BCD build must fail");
  check(
      !file_system.files.contains(store) && file_system.moves.empty() &&
          file_system.removals.size() == 1U && runner.call_count == 1,
      "Rollback must delete only the opened-handle identity it observed");
}

void test_multi_windows_identity_swap_blocks_partial_cleanup() {
  auto request = valid_request();
  request.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  const std::wstring store = L"S:\\EFI\\Microsoft\\Boot\\BCD";
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;
  runner.exit_code = 9U;
  runner.on_run = [&file_system, &store]() {
    file_system.files.insert(store);
    file_system.replace_before_owned_remove = true;
  };

  const auto result = ytec::bootrepair::
      execute_multi_windows_bcdboot_with_store_transaction(
          {request},
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);

  check(!result.has_value(), "A swapped partial must fail cleanup");
  check(
      file_system.files.contains(store) &&
          result.error().code ==
              ytec::clonecore::ErrorCode::verification_failed,
      "Identity mismatch must retain the replacement instead of deleting it");
}

void test_multi_windows_invalid_plan_stops_before_mutation() {
  auto first = valid_request();
  first.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::rebuild_fresh;
  auto second = first;
  second.target_windows_directory = L"W:\\Windows";
  second.store_policy =
      ytec::bootrepair::BcdBootStorePolicy::preserve_existing;
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  MockBcdStoreFileSystem file_system;

  const auto duplicate = ytec::bootrepair::
      execute_multi_windows_bcdboot_with_store_transaction(
          {first, second},
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);
  check(
      !duplicate.has_value() && verifier.call_count == 0 &&
          runner.call_count == 0 && file_system.moves.empty(),
      "Duplicate Windows choices must stop before trust, process, or BCD I/O");

  second.target_windows_directory = L"D:\\Windows";
  second.target_system_partition_root = L"T:\\";
  const auto other_system = ytec::bootrepair::
      execute_multi_windows_bcdboot_with_store_transaction(
          {first, second},
          L"X:\\Windows\\System32",
          verifier,
          runner,
          file_system);
  check(
      !other_system.has_value() && verifier.call_count == 0 &&
          runner.call_count == 0 && file_system.moves.empty(),
      "A mixed system partition batch must stop before mutation");
}

void test_windows_argument_escaping() {
  check(
      ytec::bootrepair::quote_windows_argument(L"simple") == L"simple" &&
          ytec::bootrepair::quote_windows_argument(L"/FS:NTFS") ==
              L"/FS:NTFS",
      "Arguments without shell separators should remain unquoted");
  check(
      ytec::bootrepair::quote_windows_argument(L"C:\\path with space\\") ==
          L"\"C:\\path with space\\\\\"",
      "A trailing backslash must be doubled before the closing quote");
  check(
      ytec::bootrepair::quote_windows_argument(L"a\"b") == L"\"a\\\"b\"",
      "Embedded quotes must be escaped according to CreateProcess rules");
}

void test_execute_uses_system32_and_signature_gate() {
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  const auto result = ytec::bootrepair::execute_bcdboot(
      valid_request(), L"X:\\Windows\\System32", verifier, runner);
  check(result.has_value(), "Successful mocked BCDBoot should report success");
  check(verifier.call_count == 1, "Signature verification must run once");
  check(runner.call_count == 1, "Process must run only after verification");
  check(
      verifier.received_path == L"X:\\Windows\\System32\\bcdboot.exe",
      "PATH lookup must not be used");
  check(
      runner.received_path == verifier.received_path,
      "The verified executable must be the executed executable");
  check(result.value().microsoft_signature_verified, "Report records the trust gate");
}

void test_invalid_path_stops_before_signature() {
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  auto request = valid_request();
  request.target_windows_directory = L"W:\\Windows\\..\\Source\\Windows";
  const auto result = ytec::bootrepair::execute_bcdboot(
      request, L"X:\\Windows\\System32", verifier, runner);
  check(!result.has_value(), "Parent traversal must be rejected");
  check(verifier.call_count == 0, "Invalid arguments stop before trust checks");
  check(runner.call_count == 0, "Invalid arguments must never start a process");
}

void test_signature_failure_stops_process() {
  MockTrustVerifier verifier;
  verifier.should_fail = true;
  MockProcessRunner runner;
  const auto result = ytec::bootrepair::execute_bcdboot(
      valid_request(), L"X:\\Windows\\System32", verifier, runner);
  check(!result.has_value(), "Untrusted BCDBoot must fail");
  check(runner.call_count == 0, "Untrusted executable must never run");
}

void test_nonzero_exit_is_not_success() {
  MockTrustVerifier verifier;
  MockProcessRunner runner;
  runner.exit_code = 7;
  const auto result = ytec::bootrepair::execute_bcdboot(
      valid_request(), L"X:\\Windows\\System32", verifier, runner);
  check(!result.has_value(), "Nonzero BCDBoot exit must fail");
  check(
      result.error().code == ytec::clonecore::ErrorCode::verification_failed,
      "A failed boot repair cannot be reported as a successful clone");
}

void test_default_streamed_runner_delivers_captured_output() {
  MockProcessRunner runner;
  std::string streamed;
  const auto result = runner.run_streamed(
      L"X:\\Windows\\System32\\mock.exe",
      {L"--fixed"},
      L"X:\\Windows\\System32",
      [&streamed](const std::string_view chunk) {
        streamed.append(chunk);
      });
  check(result.has_value(), "Default streamed runner should preserve success");
  check(runner.call_count == 1, "Default streaming must execute only once");
  check(
      streamed == "mock stdout",
      "Default streaming must deliver the captured stdout");
}

void test_offline_windows_version_gate() {
  check(
      ytec::bootrepair::is_supported_offline_windows_version(
          ytec::bootrepair::OfflineWindowsVersion{
              .major = 10,
              .build = 19045,
              .installation_type = L"Client"}),
      "Windows 10 client should be supported");
  check(
      ytec::bootrepair::is_supported_offline_windows_version(
          ytec::bootrepair::OfflineWindowsVersion{
              .major = 10,
              .build = 26100,
              .installation_type = L"Client"}),
      "Windows 11 client should be supported");
  check(
      !ytec::bootrepair::is_supported_offline_windows_version(
          ytec::bootrepair::OfflineWindowsVersion{
              .major = 6,
              .build = 7601,
              .installation_type = L"Client"}),
      "Windows 7 x64 must not pass the Windows 10/11 gate");
  check(
      !ytec::bootrepair::is_supported_offline_windows_version(
          ytec::bootrepair::OfflineWindowsVersion{
              .major = 10,
              .build = 20348,
              .installation_type = L"Server"}),
      "Windows Server must not pass a client-only gate");
}

void test_offline_windows_volume_root_is_strictly_bounded() {
  const auto drive =
      ytec::bootrepair::normalize_offline_windows_volume_root(L"c:/");
  check(drive.has_value(), "Drive roots should be accepted");
  check(drive.value() == L"C:\\", "Drive roots should be normalized");

  constexpr std::wstring_view kVolumeRoot =
      L"\\\\?\\Volume{11111111-2222-3333-4444-555555555555}\\";
  const auto volume =
      ytec::bootrepair::normalize_offline_windows_volume_root(kVolumeRoot);
  check(volume.has_value(), "Exact Volume GUID roots should be accepted");
  check(volume.value() == kVolumeRoot, "Volume GUID roots should be stable");

  const std::array<std::wstring_view, 5> rejected{
      L"C:\\Windows",
      L"\\\\server\\share\\",
      L"\\\\?\\Volume{11111111-2222-3333-4444-555555555555}\\Windows\\",
      L"\\\\?\\Volume{11111111-2222-3333-4444-55555555555Z}\\",
      L"\\\\.\\PhysicalDrive1",
  };
  for (const auto candidate : rejected) {
    const auto result =
        ytec::bootrepair::normalize_offline_windows_volume_root(candidate);
    check(!result.has_value(), "Child, UNC, malformed, and device paths must fail");
    check(
        result.error().code == ytec::clonecore::ErrorCode::invalid_argument,
        "Rejected roots should report invalid_argument");
  }
}

void test_offline_registry_reader_reads_synthetic_hive() {
  TemporaryVersionHive hive(10, L"19045", L"Client");
  const auto raw_values =
      ytec::bootrepair::read_windows_current_version_from_hive(hive.path());
  check(raw_values.has_value(), "Bounded REGF reader should load the hive");
  check(raw_values.value().major == 10, "Raw major version should match");
  check(raw_values.value().build == L"19045", "Raw build should match");
  check(
      raw_values.value().installation_type == L"Client",
      "Raw installation type should match");

  const auto version =
      ytec::bootrepair::read_offline_windows_version_hive(hive.path());
  check(version.has_value(), "Synthetic offline SOFTWARE hive should load");
  check(version.value().major == 10, "Offline major version should match");
  check(version.value().build == 19045, "Offline build should match");
  check(
      version.value().installation_type == L"Client",
      "Offline installation type should match");
}

ytec::bootrepair::WinReXmlBinding sample_winre_xml_binding() {
  return {
      .recovery_bcd_guid = L"{11111111-2222-3333-4444-555555555555}",
      .location_path = L"\\Recovery\\WindowsRE",
      .mbr_signature = 3310945359U,
      .partition_offset = 39180042240ULL,
      .location_guid = L"{00000000-0000-0000-0000-000000000000}",
  };
}

std::string sample_winre_xml() {
  return "<WindowsRE version=\"2.0\"><WinreBCD "
      "id=\"{11111111-2222-3333-4444-555555555555}\"/>"
      "<WinreLocation path=\"\\Recovery\\WindowsRE\" id=\"3310945359\" "
      "offset=\"39180042240\" guid=\"{00000000-0000-0000-0000-000000000000}\"/>"
      "</WindowsRE>";
}

void test_winre_xml_inspection_reads_literal_mbr_and_gpt_fields() {
  using namespace ytec::bootrepair;
  const auto mbr=sample_winre_xml();const auto unchanged=mbr;
  const auto observed=inspect_winre_xml_binding(std::as_bytes(std::span(mbr)));
  check(observed&&observed.value().recovery_bcd_guid==L"{11111111-2222-3333-4444-555555555555}"&&
      observed.value().location_path==L"\\Recovery\\WindowsRE"&&observed.value().mbr_signature==3310945359U&&
      observed.value().partition_offset==39180042240ULL&&observed.value().location_guid==L"{00000000-0000-0000-0000-000000000000}"&&mbr==unchanged,
      "Inspection must return all five literal MBR fields from unchanged memory");
  const std::string gpt="<WindowsRE version='2.0'><OEM value='preserve'/><WinreLocation path='\\Windows\\System32\\Recovery' "
      "id='0' offset='1236950581248' guid='{00112233-4455-6677-8899-aabbccddeeff}'/><WinreBCD id='{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}'/></WindowsRE>";
  const auto second=inspect_winre_xml_binding(std::as_bytes(std::span(gpt)));
  check(second&&second.value().recovery_bcd_guid==L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}"&&second.value().mbr_signature==0U&&
      second.value().partition_offset==1236950581248ULL&&second.value().location_guid==L"{00112233-4455-6677-8899-aabbccddeeff}"&&
      second.value().location_path==L"\\Windows\\System32\\Recovery","Inspection must preserve literal GPT disk GUID,64bit offset and fallback path independently of child order");
}

void test_winre_xml_inspection_refuses_ambiguous_or_unsafe_input() {
  using namespace ytec::bootrepair;
  for(unsigned n=0U;n<12U;++n){
    auto xml=sample_winre_xml();
    const auto replace=[&](std::string_view old,std::string_view next){const auto at=xml.find(old);check(at!=std::string::npos,"Known XML refusal fixture anchor");xml.replace(at,old.size(),next);};
    if(n==0U)replace("3310945359","4294967296");
    if(n==1U)replace("39180042240","18446744073709551616");
    if(n==2U)replace("39180042240","39180042241");
    if(n==3U)replace("3310945359","0");
    if(n==4U)replace("{11111111-2222-3333-4444-555555555555}","{00000000-0000-0000-0000-000000000000}");
    if(n==5U)replace("</WindowsRE>","<WinreBCD id='{11111111-2222-3333-4444-555555555555}'/></WindowsRE>");
    if(n==6U)replace("<WinreLocation ","<WinreLocation xmlns='foreign' ");
    if(n==7U)replace("\\Recovery\\WindowsRE","\\Recovery\\..\\other");
    if(n==8U)replace("version=\"2.0\"","version=\"3.0\"");
    if(n==9U)xml="<!DOCTYPE WindowsRE [<!ENTITY x SYSTEM 'file:///C:/unopened'>]>"+xml;
    if(n==10U)xml.resize(64U*1024U+1U,' ');
    if(n==11U)replace("<WinreBCD ","<Wrapper><WinreBCD "),replace("</WindowsRE>","</Wrapper></WindowsRE>");
    check(!inspect_winre_xml_binding(std::as_bytes(std::span(xml))),"Inspection must reject overflow,unaligned/zero/invalid fields,duplicate/nested/namespaced registration,DTD and oversize XML");
  }
}

void test_winre_xml_snapshot_stream_parity_and_budget() {
  using namespace ytec::bootrepair;
  const auto parse = [](const std::string& xml, std::pmr::memory_resource& scratch,
                       WinReXmlSnapshotFields& result, WinReXmlCheckpoint checkpoint = nullptr,
                       void* context = nullptr) {
    const auto owned = std::make_shared<const std::string>(xml);
    const auto first = std::as_bytes(std::span(*owned)).data();
    return inspect_winre_xml_snapshot({owned, first}, xml.size(),
        *std::pmr::new_delete_resource(), scratch, result, checkpoint, context);
  };
  const auto compare = [&](const std::string& xml, bool accepted) {
    auto& memory = *std::pmr::new_delete_resource();
    WinReXmlSnapshotFields result{};
    result.partition_offset = 17;
    const auto previous = inspect_winre_xml_binding(std::as_bytes(std::span(xml)));
    check(previous.has_value() == accepted, "Legacy inspector must match fixture expectation");
    check(parse(xml, memory, result) == accepted, "Bounded XML must match legacy acceptance");
    if (accepted) {
      const auto& expected = previous.value();
      check(expected.recovery_bcd_guid == result.recovery_bcd_guid.data() &&
          expected.location_path == result.location_path.data() &&
          expected.location_guid == result.location_guid.data() &&
          expected.partition_offset == result.partition_offset &&
          expected.mbr_signature == result.mbr_signature, "Literal values must agree");
    } else {
      check(result.partition_offset == 17 && result.recovery_bcd_guid[0] == L'\0',
          "Rejected XML must not leave partially populated fields");
    }
  };
  const auto clean = sample_winre_xml();
  compare(clean, true);
  auto gpt = clean;
  gpt.replace(gpt.find("3310945359"), 10, "0");
  gpt.replace(gpt.find("00000000-0000-0000-0000-000000000000"), 36,
      "78901234-2222-3333-4444-555555555555");
  compare(gpt, true);
  std::string utf16{"\xff\xfe", 2};
  for (const auto byte : clean) { utf16.push_back(byte); utf16.push_back('\0'); }
  compare(utf16, true);
  compare(clean.substr(0, clean.size() - 1), false);
  compare("<!DOCTYPE WindowsRE [<!ENTITY item SYSTEM 'file:///unreadable'>]>" + clean, false);
  auto markup = clean;
  markup.insert(markup.find("</WindowsRE>"), "<WinreLocation/>");
  compare(markup, false);
  markup = clean;
  markup.insert(markup.find("</WindowsRE>"), "<OEM xmlns='urn:example' value='retain'/>");
  compare(markup, true);
  markup = clean;
  markup.insert(markup.find("</WindowsRE>"), std::string(65536, ' '));
  compare(markup, false);
  markup = clean;
  markup.insert(markup.find("</WindowsRE>"), "<OEM value='" + std::string(50000, '"') + "'/>");
  compare(markup, false);
  WinReXmlSnapshotFields budgeted{};
  budgeted.partition_offset = 19;
  try {
    check(!parse(clean, *std::pmr::null_memory_resource(), budgeted),
        "XML must not bypass the scratch allocator");
  } catch (const std::bad_alloc&) {
    // The acquisition frame owns allocation failure reporting and cleanup.
  }
  check(budgeted.partition_offset == 19, "Budget failure must preserve the output");
  auto remaining = 4;
  const auto checkpoint = [](void* state) noexcept { return --*static_cast<int*>(state) > 0; };
  check(!parse(clean, *std::pmr::new_delete_resource(), budgeted, checkpoint, &remaining) &&
      remaining == 0 && budgeted.partition_offset == 19,
      "Cancellation during the XML walk must preserve the output");
}

void test_winre_xml_derives_gpt_disk_guid_and_mbr_signature_from_bcd() {
  using namespace ytec::bootrepair;
  WinReBcdBinding binding;
  binding.recovery_loader_guid=L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  BcdGptPartitionReference gpt;
  const unsigned char disk[]{0x33,0x22,0x11,0x00,0x55,0x44,0x77,0x66,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
  for(std::size_t i=0;i<16U;++i)gpt.disk_guid[i]=static_cast<std::byte>(disk[i]);
  gpt.partition_guid.fill(std::byte{0x19});binding.recovery_partition=gpt;
  constexpr std::uint64_t offset=0x12000000000ULL;
  auto target=build_winre_xml_target_binding(binding,offset);
  check(target&&target.value().partition_offset==offset&&target.value().mbr_signature==0U&&
      _wcsicmp(target.value().location_guid.c_str(),L"{00112233-4455-6677-8899-aabbccddeeff}")==0&&
      target.value().recovery_bcd_guid==binding.recovery_loader_guid&&target.value().location_path==L"\\Recovery\\WindowsRE",
      "GPT XML must use the full disk GUID and reviewed 64-bit offset, not the BCD partition GUID");
  const auto source=sample_winre_xml();
  auto rewritten=rewrite_winre_xml_for_target(std::as_bytes(std::span(source)),sample_winre_xml_binding(),target.value());
  check(static_cast<bool>(rewritten),"Derived GPT fields must adapt the actual XML parser contract");
  const WinReXmlBinding literal{L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}",L"\\Recovery\\WindowsRE",0U,offset,L"{00112233-4455-6677-8899-aabbccddeeff}"};
  check(static_cast<bool>(rewrite_winre_xml_for_target(rewritten.value(),literal,sample_winre_xml_binding())),"Independent literal XML binding must match all generated fields");
  binding.recovery_partition=BcdMbrPartitionReference{0xfedcba98U,offset};
  binding.recovery_directory=L"\\Windows\\System32\\Recovery";
  target=build_winre_xml_target_binding(binding,offset);
  check(target&&target.value().mbr_signature==0xfedcba98U&&target.value().partition_offset==offset&&
      target.value().location_guid==L"{00000000-0000-0000-0000-000000000000}"&&target.value().location_path==L"\\Windows\\System32\\Recovery",
      "MBR XML must retain full unsigned signature and offset with literal zero GUID and reviewed fallback path");
}

void test_winre_xml_target_derivation_refuses_incomplete_or_inconsistent_layout() {
  using namespace ytec::bootrepair;
  for(unsigned scenario=0U;scenario<9U;++scenario){
    WinReBcdBinding b; b.recovery_loader_guid=L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
    b.recovery_partition=BcdMbrPartitionReference{0xfedcba98U,0x12000000000ULL};
    auto offset=0x12000000000ULL;
    if(scenario==0U)++offset;
    if(scenario==1U)offset=0U;
    if(scenario==2U)std::get<BcdMbrPartitionReference>(b.recovery_partition).signature=0U;
    if(scenario==3U)b.recovery_loader_guid=L"{00000000-0000-0000-0000-000000000000}";
    if(scenario==4U)b.recovery_loader_guid=L"malformed";
    if(scenario==5U)b.recovery_directory=L"\\Recovery\\..\\foreign";
    if(scenario>=6U){BcdGptPartitionReference g;g.disk_guid.fill(std::byte{0x11});g.partition_guid.fill(std::byte{0x22});
      if(scenario==6U)g.disk_guid={};if(scenario==7U)g.partition_guid={};if(scenario==8U)++offset;
      b.recovery_partition=g;}
    check(!build_winre_xml_target_binding(b,offset),"Incomplete GUIDs, invalid path/loader and inconsistent or unaligned offset must not create XML target fields");
  }
}

void test_winre_xml_rebinds_reviewed_mbr_without_losing_oem_settings() {
  constexpr std::string_view xml =
      "<?xml version='1.0' encoding='utf-8'?>"
      "<WindowsRE version=\"2.0\"><WinreBCD "
      "id=\"{11111111-2222-3333-4444-555555555555}\"/>"
      "<WinreLocation path=\"\\Recovery\\WindowsRE\" id=\"3310945359\" "
      "offset=\"39180042240\" guid=\"{00000000-0000-0000-0000-000000000000}\"/>"
      "<InstallState state=\"1\"/><ScheduledOperation state=\"5\"/>"
      "<OemTool vendor=\"A &amp; B\"><Setting key=\"日本語\">保持</Setting>"
      "</OemTool></WindowsRE>";
  const ytec::bootrepair::WinReXmlBinding before{
      .recovery_bcd_guid = L"{11111111-2222-3333-4444-555555555555}",
      .location_path = L"\\Recovery\\WindowsRE",
      .mbr_signature = 3310945359U,
      .partition_offset = 39180042240ULL,
      .location_guid = L"{00000000-0000-0000-0000-000000000000}",
  };
  auto target = before;
  target.recovery_bcd_guid = L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  target.mbr_signature = 4118548138U;
  const auto result = ytec::bootrepair::rewrite_winre_xml_for_target(
      std::as_bytes(std::span(xml.data(), xml.size())), before, target);
  check(result.has_value(), "Reviewed WinRE XML must be rebound in memory");
  const std::string output(reinterpret_cast<const char*>(result.value().data()),
                           result.value().size());
  check(output.find("{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}") != std::string::npos &&
            output.find("id=\"4118548138\"") != std::string::npos &&
            output.find("3310945359") == std::string::npos &&
            output.find("{11111111-2222-3333-4444-555555555555}") == std::string::npos,
        "The output must contain the target binding without source identifiers");
  check(output.find("vendor=\"A &amp; B\"") != std::string::npos &&
            output.find("日本語") != std::string::npos &&
            output.find("保持") != std::string::npos &&
            output.find("<ScheduledOperation state=\"5\"") != std::string::npos,
        "OEM values, non-ASCII content and scheduled state must survive adaptation");
  const auto reread = ytec::bootrepair::rewrite_winre_xml_for_target(
      result.value(), target, before);
  check(reread.has_value(), "Published bytes must parse with the exact new binding");
}

void test_winre_xml_refuses_changed_registration_and_bad_bindings() {
  const auto xml = sample_winre_xml();
  const auto input = std::as_bytes(std::span(xml.data(), xml.size()));
  const auto before = sample_winre_xml_binding();
  std::vector<ytec::bootrepair::WinReXmlBinding> changed(5U, before);
  changed[0].recovery_bcd_guid = L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  changed[1].location_path = L"\\Windows\\System32\\Recovery";
  changed[2].mbr_signature = 9U;
  changed[3].partition_offset = 1048576U;
  changed[4].mbr_signature = 0U;
  changed[4].location_guid = L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  for (const auto& mismatch : changed) {
    check(!ytec::bootrepair::rewrite_winre_xml_for_target(input, mismatch, before),
          "No output may be produced when a reviewed source field changed");
  }
  auto invalid = before;
  for (const auto guid : {L"", L"{current}",
                          L"{00000000-0000-0000-0000-000000000000}",
                          L"{11111111-2222-3333-4444-55555555555Z}"}) {
    invalid.recovery_bcd_guid = guid;
    check(!ytec::bootrepair::rewrite_winre_xml_for_target(input, before, invalid),
          "Target recovery identity must be an explicit nonzero GUID");
  }
  invalid = before;
  invalid.location_guid = L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  check(!ytec::bootrepair::rewrite_winre_xml_for_target(input, before, invalid),
        "MBR signature and nonzero location GUID may not be mixed");
  invalid = before;
  invalid.partition_offset = 513U;
  check(!ytec::bootrepair::rewrite_winre_xml_for_target(input, before, invalid),
        "An unaligned target partition offset must fail before XML generation");
  invalid = before;
  invalid.location_path = L"\\Recovery\\..\\WindowsRE";
  check(!ytec::bootrepair::rewrite_winre_xml_for_target(input, before, invalid),
        "WinRE paths must be a recognized target-relative recovery directory");
}

void test_winre_xml_refuses_ambiguous_and_external_documents() {
  const auto before = sample_winre_xml_binding();
  const auto clean = sample_winre_xml();
  const auto replaced = [&](const std::string& old, const std::string& value) {
    auto text = clean;
    const auto position = text.find(old);
    check(position != std::string::npos, "Malformed XML setup must select the intended field");
    text.replace(position, old.size(), value);
    return text;
  };
  const std::vector<std::string> bad{
      "<!DOCTYPE WindowsRE [<!ENTITY x SYSTEM 'file:///C:/synthetic-secret'>]>" + clean,
      "<!DOCTYPE WindowsRE SYSTEM 'https://example.invalid/never-fetch.dtd'>" + clean,
      replaced("<WindowsRE version=\"2.0\">", "<WindowsRE version=\"2.0\" xmlns=\"urn:spoof\">"),
      replaced("<WinreBCD ", "<WinreBCD xmlns=\"urn:spoof\" "),
      replaced("<WinreBCD ", "<WinreBCD id=\"duplicate\" "),
      replaced("</WindowsRE>", "<WinreBCD id=\"{11111111-2222-3333-4444-555555555555}\"/></WindowsRE>"),
      replaced("</WindowsRE>", "<WinreLocation/></WindowsRE>"),
      replaced("<WinreBCD ", "<Other "),
      replaced("<WinreLocation ", "<Other "),
      replaced("39180042240", "18446744073709551616"),
      replaced("3310945359", "+3310945359"),
      replaced("\"/>", "\"><Unexpected/></WinreBCD>"),
      clean + clean,
      clean.substr(0U, clean.size() - 1U),
  };
  for (const auto& xml : bad) {
    check(!ytec::bootrepair::rewrite_winre_xml_for_target(
               std::as_bytes(std::span(xml.data(), xml.size())), before, before),
          "Ambiguous, foreign-namespace, incomplete, external or overflowing XML must fail");
  }
}

void test_winre_xml_supports_utf16_and_preserves_namespaced_oem_content() {
  auto xml = sample_winre_xml();
  const auto close = xml.find("</WindowsRE>");
  xml.insert(close, "<o:Config xmlns:o=\"urn:owned-oem\" o:name=\"vendor\">"
                    "<![CDATA[a < b & c]]><!--retain--></o:Config>");
  std::vector<std::byte> utf16{std::byte{0xFFU}, std::byte{0xFEU}};
  for (const unsigned char c : xml) {
    utf16.push_back(static_cast<std::byte>(c));
    utf16.push_back(std::byte{});
  }
  const auto before = sample_winre_xml_binding();
  auto target = before;
  target.recovery_bcd_guid = L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  target.mbr_signature = 0U;
  target.location_guid = L"{12345678-1234-5678-90ab-123456789abc}";
  target.partition_offset = 1048576U;
  const auto result = ytec::bootrepair::rewrite_winre_xml_for_target(utf16, before, target);
  check(result.has_value(), "UTF-16 XML and OEM namespaces must remain usable");
  const std::string output(reinterpret_cast<const char*>(result.value().data()), result.value().size());
  check(output.find("urn:owned-oem") != std::string::npos &&
            output.find("vendor") != std::string::npos &&
            output.find("a < b & c") != std::string::npos &&
            output.find("<!--retain-->") != std::string::npos,
        "Namespace-qualified OEM attributes, CDATA and comments must be retained");
  check(ytec::bootrepair::rewrite_winre_xml_for_target(result.value(), target, before).has_value(),
        "The rewritten GUID location and offset must match the reviewed target on reread");
}

void test_winre_xml_bounds_input_depth_attributes_and_nodes() {
  const auto before = sample_winre_xml_binding();
  auto xml = sample_winre_xml();
  xml.insert(xml.find("</WindowsRE>"), 65536U - xml.size(), ' ');
  check(xml.size() == 65536U, "The input boundary fixture must be exact");
  const auto boundary = ytec::bootrepair::rewrite_winre_xml_for_target(
      std::as_bytes(std::span(xml.data(), xml.size())), before, before);
  check(boundary.has_value() && boundary.value().size() <= 262144U,
        "An otherwise valid 64-KiB input must remain within the output budget");
  xml.push_back(' ');
  check(!ytec::bootrepair::rewrite_winre_xml_for_target(
             std::as_bytes(std::span(xml.data(), xml.size())), before, before),
        "A 64-KiB-plus-one input must be refused");
  auto deep = sample_winre_xml();
  std::string nested;
  for (unsigned i = 0; i < 40U; ++i) nested += "<OEM>";
  for (unsigned i = 0; i < 40U; ++i) nested += "</OEM>";
  deep.insert(deep.find("</WindowsRE>"), nested);
  auto many_nodes = sample_winre_xml();
  std::string nodes;
  for (unsigned i = 0; i < 4097U; ++i) nodes += "<X/>";
  many_nodes.insert(many_nodes.find("</WindowsRE>"), nodes);
  auto many_attributes = sample_winre_xml();
  std::string attrs;
  for (unsigned i = 0; i < 64U; ++i) attrs += " a" + std::to_string(i) + "=\"x\"";
  many_attributes.insert(many_attributes.find("version=\"2.0\"") + 13U, attrs);
  for (const auto& bad : {deep, many_nodes, many_attributes}) {
    check(!ytec::bootrepair::rewrite_winre_xml_for_target(
               std::as_bytes(std::span(bad.data(), bad.size())), before, before),
          "Deep or excessive node/attribute XML must not yield a registration");
  }
}

std::vector<char> bcd_graph_read_file(const std::wstring& path) {
  std::ifstream file(std::filesystem::path(path),std::ios::binary);
  check(file.good(),"Synthetic graph hive must be readable");
  return {std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
}
std::vector<BYTE> bcd_graph_native_bytes(const char* name) {
  std::ifstream file(std::filesystem::path(YTEC_BCD_DEVICE_CORPUS)/(std::string(name)+".hex"));
  check(file.good(),"Native graph seed must exist");
  std::vector<BYTE> bytes;std::string word;
  while(file>>word){check(word.size()%2U==0U,"Even native hex required");
    for(std::size_t i=0;i<word.size();i+=2U)bytes.push_back(static_cast<BYTE>(std::stoul(word.substr(i,2U),nullptr,16)));}
  return bytes;
}
std::vector<BYTE> bcd_graph_text(std::wstring_view value,bool multi=false) {
  std::vector<BYTE> bytes;
  for(auto c:value){bytes.push_back(static_cast<BYTE>(c&255U));bytes.push_back(static_cast<BYTE>(static_cast<unsigned>(c)>>8U));}
  bytes.insert(bytes.end(),multi?4U:2U,BYTE{});return bytes;
}
struct BcdGraphElement {std::wstring object,id;DWORD type;std::vector<BYTE> bytes;};
using BcdGraphElements=std::vector<BcdGraphElement>;
ytec::bootrepair::WinReBcdBinding bcd_graph_binding() {
  return {.windows_loader_guid=L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}",
    .recovery_loader_guid=L"{8c984e33-4795-44cd-80ed-48b4424a416b}",
    .ramdisk_options_guid=L"{86a0755e-0be1-499f-b611-6423d55dec31}",
    .windows_partition=ytec::bootrepair::BcdMbrPartitionReference{4118548138U,525336576U},
    .recovery_partition=ytec::bootrepair::BcdMbrPartitionReference{4118548138U,39180042240ULL}};
}
BcdGraphElements bcd_graph_elements(const ytec::bootrepair::WinReBcdBinding& binding) {
  auto ram=bcd_graph_native_bytes("ramdisk-mbr-native");
  std::vector<BYTE> recovery(16U);recovery.insert(recovery.end(),ram.begin()+68U,ram.begin()+140U);
  auto windows=recovery;
  // Independently observed native main-loader offset 525336576 = 0x1f500000.
  const std::array<BYTE,8> offset{0U,0U,0x50U,0x1fU,0U,0U,0U,0U};
  std::copy(offset.begin(),offset.end(),windows.begin()+32U);
  const auto& w=binding.windows_loader_guid;const auto& r=binding.recovery_loader_guid;const auto& o=binding.ramdisk_options_guid;
  return {{w,L"11000001",REG_BINARY,windows},{w,L"21000001",REG_BINARY,windows},
    {w,L"12000002",REG_SZ,bcd_graph_text(L"\\Windows\\system32\\winload.exe")},
    {w,L"22000002",REG_SZ,bcd_graph_text(L"\\Windows")},
    {w,L"14000008",REG_MULTI_SZ,bcd_graph_text(r,true)},{w,L"16000009",REG_BINARY,{1U}},
    {r,L"11000001",REG_BINARY,ram},{r,L"21000001",REG_BINARY,ram},
    {r,L"12000002",REG_SZ,bcd_graph_text(L"\\windows\\system32\\winload.exe")},
    {r,L"22000002",REG_SZ,bcd_graph_text(L"\\windows")},{r,L"26000022",REG_BINARY,{1U}},
    {o,L"31000003",REG_BINARY,recovery},{o,L"32000004",REG_SZ,bcd_graph_text(L"\\Recovery\\WindowsRE\\boot.sdi")}};
}
void write_bcd_graph(TemporaryBcdHive& hive,const BcdGraphElements& elements,
                     const ytec::bootrepair::WinReBcdBinding& b) {
  hive.write_object_type(b.windows_loader_guid,REG_DWORD,{3U,0U,0x20U,0x10U});
  hive.write_object_type(b.recovery_loader_guid,REG_DWORD,{3U,0U,0x20U,0x10U});
  hive.write_object_type(b.ramdisk_options_guid,REG_DWORD,{0U,0U,0U,0x30U});
  for(const auto& e:elements)hive.write_element(e.object,e.id,e.type,e.bytes);
}
void test_winre_bcd_binding_accepts_one_coherent_native_profile() {
  const auto expected=bcd_graph_binding();TemporaryBcdHive hive(false);
  write_bcd_graph(hive,bcd_graph_elements(expected),expected);
  const auto before=bcd_graph_read_file(hive.path());
  check(ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),expected).has_value(),
    "Coherent explicit main/recovery/options subgraph must pass");
  check(bcd_graph_read_file(hive.path())==before,"Binding inspection must not modify the synthetic hive");
  auto uppercase=expected;std::transform(uppercase.recovery_loader_guid.begin(),uppercase.recovery_loader_guid.end(),uppercase.recovery_loader_guid.begin(),towupper);
  check(ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),uppercase).has_value(),"GUID matching is case insensitive");
}
void test_winre_bcd_binding_refuses_each_wrong_partition_or_option_edge() {
  const auto expected=bcd_graph_binding();const auto clean=bcd_graph_elements(expected);TemporaryBcdHive hive(false);write_bcd_graph(hive,clean,expected);
  for(const auto index:{0U,1U,6U,7U,11U}){
    auto changed=clean[index];const auto signature=index==6U||index==7U?108U:56U;
    changed.bytes[signature]^=1U;hive.write_element(changed.object,changed.id,changed.type,changed.bytes);
    check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),expected),"Every main/WIM/SDI partition edge must be verified");
    const auto& original=clean[index];hive.write_element(original.object,original.id,original.type,original.bytes);
  }
  auto changed=clean[7];changed.bytes[0]^=1U;hive.write_element(changed.object,changed.id,changed.type,changed.bytes);
  check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),expected),"WIM device/osdevice must both name exact options object");
}
void test_winre_bcd_binding_refuses_wrong_scalar_types_values_and_paths() {
  const auto expected=bcd_graph_binding();const auto clean=bcd_graph_elements(expected);TemporaryBcdHive hive(false);write_bcd_graph(hive,clean,expected);
  for(const auto index:{2U,3U,4U,5U,8U,9U,10U,12U}){
    auto changed=clean[index];changed.type=REG_DWORD;hive.write_element(changed.object,changed.id,changed.type,changed.bytes);
    check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),expected),"Wrong scalar registry type must fail");
    changed=clean[index];changed.bytes[0]^=1U;hive.write_element(changed.object,changed.id,changed.type,changed.bytes);
    check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),expected),"Changed loader/systemroot/sequence/flag/SDI path must fail");
    const auto& e=clean[index];hive.write_element(e.object,e.id,e.type,e.bytes);
  }
  hive.write_element(expected.windows_loader_guid,L"26000022",REG_BINARY,{1U});
  check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),expected),"Main Windows loader may not be WinPE");
  hive.write_element(expected.windows_loader_guid,L"26000022",REG_BINARY,{0U});
  check(ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),expected).has_value(),"Explicit false main WinPE flag is valid");
}
void test_winre_bcd_binding_refuses_missing_or_additional_sequence_and_bad_roles() {
  const auto expected=bcd_graph_binding();auto elements=bcd_graph_elements(expected);elements.erase(elements.begin()+10U);
  TemporaryBcdHive missing(false);write_bcd_graph(missing,elements,expected);
  check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(missing.path(),expected),"Recovery WinPE flag must be explicit and present");
  TemporaryBcdHive hive(false);elements=bcd_graph_elements(expected);write_bcd_graph(hive,elements,expected);
  auto multiple=bcd_graph_text(expected.recovery_loader_guid,true);auto extra=bcd_graph_text(expected.windows_loader_guid,true);
  multiple.resize(multiple.size()-2U);multiple.insert(multiple.end(),extra.begin(),extra.end());
  hive.write_element(expected.windows_loader_guid,L"14000008",REG_MULTI_SZ,multiple);
  check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),expected),"An extra recovery edge must not be ignored");
  hive.write_element(elements[4].object,elements[4].id,elements[4].type,elements[4].bytes);
  for(const auto& role:{expected.windows_loader_guid,expected.recovery_loader_guid,expected.ramdisk_options_guid}){
    hive.write_object_type(role,REG_DWORD,{4U,0U,0x20U,0x10U});
    check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),expected),"Resume/foreign object cannot substitute for loader/options");
    const bool options=role==expected.ramdisk_options_guid;
    hive.write_object_type(role,REG_DWORD,options?std::vector<BYTE>{0U,0U,0U,0x30U}:std::vector<BYTE>{3U,0U,0x20U,0x10U});
  }
}
void test_winre_bcd_binding_validates_reviewed_shape_before_opening_a_file() {
  const auto good=bcd_graph_binding();std::vector<ytec::bootrepair::WinReBcdBinding> bad(8U,good);
  bad[0].windows_loader_guid=L"{current}";bad[1].ramdisk_options_guid=good.recovery_loader_guid;
  bad[2].windows_partition=ytec::bootrepair::BcdMbrPartitionReference{};
  bad[3].recovery_partition=ytec::bootrepair::BcdMbrPartitionReference{4118548138U,513U};
  bad[4].firmware=static_cast<ytec::bootrepair::BcdBootFirmware>(255U);bad[5].recovery_directory=L"\\Recovery\\..\\WindowsRE";
  bad[6].recovery_partition=ytec::bootrepair::BcdMbrPartitionReference{4118548139U,39180042240ULL};
  bad[7].windows_loader_guid=good.recovery_loader_guid;
  for(const auto& b:bad){auto result=ytec::bootrepair::validate_winre_bcd_bindings_from_hive(L"C:\\nonexistent-synthetic-graph.bcd",b);
    check(!result&&result.error().code==ytec::clonecore::ErrorCode::invalid_argument,"Invalid expectations must fail before file I/O");}
}
void test_winre_bcd_binding_accepts_gpt_uefi_and_rejects_either_guid_change() {
  using namespace ytec::bootrepair;
  auto binding=bcd_graph_binding();binding.firmware=BcdBootFirmware::uefi;
  binding.ramdisk_options_guid=L"{7b665500-1234-4567-89ab-000000000099}";
  const BcdGptPartitionReference gpt{
    {std::byte{0x88},std::byte{0xc0},std::byte{0xf4},std::byte{0x29},std::byte{0x07},std::byte{0xac},std::byte{0x9f},std::byte{0x49},std::byte{0xa2},std::byte{0x3d},std::byte{0x4d},std::byte{0x18},std::byte{0xeb},std::byte{0xeb},std::byte{0x79},std::byte{0xaa}},
    {std::byte{0x87},std::byte{0xc4},std::byte{0x99},std::byte{0xa2},std::byte{0x98},std::byte{0xc5},std::byte{0x8a},std::byte{0x4e},std::byte{0x92},std::byte{0x34},std::byte{0x1f},std::byte{0xe7},std::byte{0x3b},std::byte{0x07},std::byte{0x74},std::byte{0x73}}};
  binding.windows_partition=gpt;binding.recovery_partition=gpt;
  auto elements=bcd_graph_elements(binding);const auto plain=bcd_graph_native_bytes("actual-R-kind-2");const auto ram=bcd_graph_native_bytes("actual-R-kind-4");
  for(auto index:{0U,1U,11U})elements[index].bytes=plain;
  for(auto index:{6U,7U})elements[index].bytes=ram;
  for(auto index:{2U,8U})elements[index].bytes=bcd_graph_text(L"\\Windows\\System32\\winload.efi");
  TemporaryBcdHive hive(false);write_bcd_graph(hive,elements,binding);
  check(validate_winre_bcd_bindings_from_hive(hive.path(),binding).has_value(),"Explicit GPT/EFI reference subgraph must pass; this is not a UEFI boot test");
  const auto source_bytes=bcd_graph_read_file(hive.path());
  const WinReBcdSourceRequest source_request{binding.recovery_loader_guid,binding.windows_partition,
      binding.recovery_partition,BcdBootFirmware::uefi,L"\\Recovery\\WindowsRE"};
  check(inspect_enabled_source_winre_bcd(std::as_bytes(std::span(source_bytes)),source_request).has_value(),
      "Source selection must support full GPT disk/partition references and EFI loader paths");
  const std::string source_xml="<WindowsRE version='2.0'><WinreBCD id='{8c984e33-4795-44cd-80ed-48b4424a416b}'/>"
      "<WinreLocation path='\\Recovery\\WindowsRE' id='0' offset='1236950581248' "
      "guid='{29f4c088-ac07-499f-a23d-4d18ebeb79aa}'/><InstallState state='1'/></WindowsRE>";
  const WinReSourceRegistrationRequest source_registration{binding.windows_partition,binding.recovery_partition,
      1236950581248ULL,BcdBootFirmware::uefi,L"\\Recovery\\WindowsRE"};
  check(inspect_enabled_source_winre_registration(std::as_bytes(std::span(source_xml)),
      std::as_bytes(std::span(source_bytes)),source_registration).has_value(),
      "GPT source XML must use the literal disk GUID and independently reviewed 64bit extent offset");
  auto partition_as_disk=source_xml;
  partition_as_disk.replace(partition_as_disk.find("29f4c088-ac07-499f-a23d-4d18ebeb79aa"),36U,
      "a299c487-c598-4e8a-9234-1fe73b077473");
  check(!inspect_enabled_source_winre_registration(std::as_bytes(std::span(partition_as_disk)),
      std::as_bytes(std::span(source_bytes)),source_registration),"GPT partition GUID may not substitute for XML disk GUID");
  for(bool disk:{false,true}){
    auto bad=binding;auto& changed=std::get<BcdGptPartitionReference>(bad.recovery_partition);
    (disk?changed.disk_guid:changed.partition_guid)[15]^=std::byte{1};
    check(!validate_winre_bcd_bindings_from_hive(hive.path(),bad),"Either full GPT identity mismatch must fail");
  }
  binding.firmware=BcdBootFirmware::bios;
  check(!validate_winre_bcd_bindings_from_hive(hive.path(),binding),"An EFI loader must not pass the BIOS expected path");
}
void test_gpt_esp_vss_registration_coherence_refuses_cross_epoch_and_drift() {
  using namespace ytec;
  using namespace ytec::bootrepair;
  auto binding=bcd_graph_binding();binding.firmware=BcdBootFirmware::uefi;
  binding.ramdisk_options_guid=L"{7b665500-1234-4567-89ab-000000000099}";
  const BcdGptPartitionReference partition{
      {std::byte{0x88},std::byte{0xc0},std::byte{0xf4},std::byte{0x29},std::byte{0x07},std::byte{0xac},std::byte{0x9f},std::byte{0x49},std::byte{0xa2},std::byte{0x3d},std::byte{0x4d},std::byte{0x18},std::byte{0xeb},std::byte{0xeb},std::byte{0x79},std::byte{0xaa}},
      {std::byte{0x87},std::byte{0xc4},std::byte{0x99},std::byte{0xa2},std::byte{0x98},std::byte{0xc5},std::byte{0x8a},std::byte{0x4e},std::byte{0x92},std::byte{0x34},std::byte{0x1f},std::byte{0xe7},std::byte{0x3b},std::byte{0x07},std::byte{0x74},std::byte{0x73}}};
  binding.windows_partition=partition;binding.recovery_partition=partition;
  auto elements=bcd_graph_elements(binding);
  const auto plain=bcd_graph_native_bytes("actual-R-kind-2");
  const auto ram=bcd_graph_native_bytes("actual-R-kind-4");
  for(auto index:{0U,1U,11U})elements[index].bytes=plain;
  for(auto index:{6U,7U})elements[index].bytes=ram;
  for(auto index:{2U,8U})elements[index].bytes=bcd_graph_text(L"\\Windows\\System32\\winload.efi");
  TemporaryBcdHive hive(false);write_bcd_graph(hive,elements,binding);
  const auto bcd=bcd_graph_read_file(hive.path());
  const std::string xml="<WindowsRE version='2.0'><WinreBCD id='{8c984e33-4795-44cd-80ed-48b4424a416b}'/>"
      "<WinreLocation path='\\Recovery\\WindowsRE' id='0' offset='1236950581248' "
      "guid='{29f4c088-ac07-499f-a23d-4d18ebeb79aa}'/><InstallState state='1'/></WindowsRE>";
  diskmodel::DiskInfo disk{.disk_number=3,.device_instance_id=L"SYNTHETIC\\\\SOURCE",
      .model=L"Synthetic source",.size_bytes=2ULL*1024*1024*1024*1024,
      .logical_sector_size=512,.physical_sector_size=4096,.bus_type=L"SATA",
      .serial_suffix="11223344",.partition_style=diskmodel::PartitionStyle::gpt,
      .disk_identifier=L"{29f4c088-ac07-499f-a23d-4d18ebeb79aa}",
      .offline=false,.read_only=false,.removable=false,.is_system_disk=true,
      .partitions={{.number=1,.offset_bytes=1048576,.size_bytes=32ULL*1024*1024,
          .style=diskmodel::PartitionStyle::gpt,.type=L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",
          .identifier=L"{00000000-0000-0000-0000-000000000001}"},
          {.number=2,.offset_bytes=1236950581248ULL,.size_bytes=128ULL*1024*1024,
          .style=diskmodel::PartitionStyle::gpt,.type=L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",
          .identifier=L"{a299c487-c598-4e8a-9234-1fe73b077473}"}}};
  CloneSourceWinReSnapshotRequest request{.source={
      .source=diskmodel::make_stable_disk_identity(disk,true).value(),
      .enablement=WinReEnablement::enabled,.windows_partition_offset=1236950581248ULL,
      .registered_partition_offset=1236950581248ULL,
      .registered_path_kind=WinReRegisteredPathKind::recovery_windows_re},
      .reviewed_source=disk,.snapshot_set_id=L"{aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa}"};
  const CloneWinReSnapshotVolume volume{L"\\\\?\\Volume{00000000-0000-0000-0000-000000000002}\\",
      L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy8",
      L"{00000000-0000-0000-0000-000000000008}",L"{bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb}",
      1008,1236950581248ULL,128ULL*1024*1024};
  request.volumes={volume,volume};
  CloneSourceGptSnapshotEvidence evidence{};
  evidence.content.snapshot_set_id=request.snapshot_set_id;
  evidence.disk_id=partition.disk_guid;
  evidence.esp_partition_id[15]=std::byte{1};
  evidence.windows_partition_id=partition.partition_guid;
  evidence.recovery_partition_id=partition.partition_guid;
  evidence.recovery_loader_id=binding.recovery_loader_guid;
  evidence.recovery_directory=L"\\Recovery\\WindowsRE";
  const std::string xml_sha="7DDBCF39AC118CF5121B91016A623D36E72EF14D8ED85BF4B85B70540E480289";
  for(std::size_t i=0;i<32U;++i)
    evidence.content.files[0].sha256[i]=std::byte{static_cast<unsigned char>(
        std::stoul(xml_sha.substr(2U*i,2U),nullptr,16))};
  evidence.content.files[0].length=xml.size();
  evidence.content.files[1]={4096U,{std::byte{1}}};
  evidence.content.files[2]={1024U,{std::byte{2}}};
  std::array<WinReMetadataFile,3> held{};
  for(std::size_t i=0;i<3U;++i){held[i].identity.length=evidence.content.files[i].length;
    held[i].sha256=evidence.content.files[i].sha256;}
  const auto verify=[&](const CloneSourceGptSnapshotEvidence& candidate,
      std::span<const std::byte> xml_bytes,std::span<const std::byte> bcd_bytes) {
    return bind_clone_source_gpt_snapshot_evidence(request,candidate,held,xml_bytes,bcd_bytes);
  };
  const auto xml_bytes=std::as_bytes(std::span(xml));
  const auto bcd_bytes=std::as_bytes(std::span(bcd));
  const auto good=verify(evidence,xml_bytes,bcd_bytes);
  check(good && good.value().registration_binding.recovery_loader_guid==binding.recovery_loader_guid,
      "One GPT ESP and NTFS VSS generation with coherent BCD/XML must pass");
  struct HeldSnapshot final : ICloneSourceWinReSnapshot {
    HeldSnapshot(std::array<WinReMetadataFile,3> files,std::string bytes)
        :observed(std::move(files)),xml(std::move(bytes)){}
    std::array<WinReMetadataFile,3> observed;
    std::string xml;
    int calls{};
    int reject_at{};
    const std::array<WinReMetadataFile,3>& files() const noexcept override {return observed;}
    std::span<const std::byte> xml_snapshot() const noexcept override {
      return std::as_bytes(std::span(xml));
    }
    clonecore::Status revalidate() override {
      ++calls;
      if(calls==reject_at)return clonecore::Status::failure({
          .code=clonecore::ErrorCode::verification_failed,.native_code=ERROR_INVALID_DATA,
          .operation=L"Synthetic held snapshot",.message=L"Epoch lost"});
      return clonecore::success_status();
    }
  } owned{held,xml};
  int guard_calls{};
  const auto live_guard=[&]() -> clonecore::Status {
    ++guard_calls;
    return clonecore::success_status();
  };
  const auto owned_good=bind_owned_clone_source_gpt_snapshot_evidence(
      request,evidence,owned,bcd_bytes,live_guard);
  check(owned_good && owned.calls==2 && guard_calls==2,
      "Held NTFS files and VSS epoch must be checked on both sides of registration binding");
  owned.calls=0;owned.reject_at=2;guard_calls=0;
  check(!bind_owned_clone_source_gpt_snapshot_evidence(
      request,evidence,owned,bcd_bytes,live_guard) && owned.calls==2,
      "A holder that changes after BCD/XML parsing must refuse the result");
  owned.calls=0;owned.reject_at=0;guard_calls=0;
  const auto lost_after=[&]() -> clonecore::Status {
    ++guard_calls;
    if(guard_calls==2)return clonecore::Status::failure({
        .code=clonecore::ErrorCode::verification_failed,.native_code=ERROR_INVALID_DATA,
        .operation=L"Synthetic VSS epoch",.message=L"Epoch lost"});
    return clonecore::success_status();
  };
  check(!bind_owned_clone_source_gpt_snapshot_evidence(
      request,evidence,owned,bcd_bytes,lost_after) && owned.calls==2 && guard_calls==2,
      "An epoch lost after BCD/XML parsing must refuse the result");
  owned.calls=0;guard_calls=0;
  check(!bind_owned_clone_source_gpt_snapshot_evidence(
      request,evidence,owned,bcd_bytes,{}) && owned.calls==0,
      "A missing owner guard must refuse before touching the held files");
  const auto lost_before=[]() -> clonecore::Status {
    return clonecore::Status::failure({.code=clonecore::ErrorCode::verification_failed,
        .native_code=ERROR_INVALID_DATA,.operation=L"Synthetic VSS epoch",
        .message=L"Epoch lost"});
  };
  check(!bind_owned_clone_source_gpt_snapshot_evidence(
      request,evidence,owned,bcd_bytes,lost_before) && owned.calls==0,
      "A lost owner epoch must refuse before touching the held files");
  const auto throwing_guard=[]() -> clonecore::Status {
    throw std::runtime_error("Synthetic guard exception");
  };
  check(!bind_owned_clone_source_gpt_snapshot_evidence(
      request,evidence,owned,bcd_bytes,throwing_guard) && owned.calls==0,
      "A throwing owner guard must refuse before touching the held files");
  auto bad=evidence;bad.content.snapshot_set_id=L"{cccccccc-cccc-cccc-cccc-cccccccccccc}";
  check(!verify(bad,xml_bytes,bcd_bytes),"A different VSS set must fail");
  bad=evidence;bad.esp_partition_id[0]^=std::byte{1};
  check(!verify(bad,xml_bytes,bcd_bytes),"A different ESP GUID must fail");
  bad=evidence;bad.disk_id[0]^=std::byte{1};
  check(!verify(bad,xml_bytes,bcd_bytes),"A different disk GUID must fail");
  bad=evidence;bad.windows_partition_id[15]^=std::byte{1};
  check(!verify(bad,xml_bytes,bcd_bytes),"A different Windows GUID must fail");
  bad=evidence;bad.recovery_partition_id[15]^=std::byte{1};
  check(!verify(bad,xml_bytes,bcd_bytes),"A different recovery GUID must fail");
  bad=evidence;bad.content.files[1].sha256[0]^=std::byte{1};
  check(!verify(bad,xml_bytes,bcd_bytes),"A different held WIM digest must fail");
  bad=evidence;bad.content.files[2].length++;
  check(!verify(bad,xml_bytes,bcd_bytes),"A different held SDI length must fail");
  bad=evidence;bad.recovery_directory=L"\\Windows\\System32\\Recovery";
  check(!verify(bad,xml_bytes,bcd_bytes),"A different recovery directory must fail");
  bad=evidence;bad.recovery_loader_id=L"{11111111-2222-3333-4444-555555555555}";
  check(!verify(bad,xml_bytes,bcd_bytes),"A different ESP recovery loader must fail");
  auto changed_xml=xml;changed_xml[0]='X';
  check(!verify(evidence,std::as_bytes(std::span(changed_xml)),bcd_bytes),
      "XML bytes must match the held digest, not just their length");
  auto changed_bcd=bcd;changed_bcd[0]^=1U;
  check(!verify(evidence,xml_bytes,std::as_bytes(std::span(changed_bcd))),
      "A corrupt retained ESP BCD must fail");

  // The common deployed layout has a distinct GPT recovery partition.
  auto separate=request;
  constexpr std::uint64_t recovery_offset=1237219016704ULL;
  auto recovery_part=separate.reviewed_source.partitions[1];
  recovery_part.number=3;
  recovery_part.offset_bytes=recovery_offset;
  recovery_part.type=L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}";
  recovery_part.identifier=L"{a299c487-c598-4e8a-9234-1fe73b077474}";
  separate.reviewed_source.partitions.push_back(recovery_part);
  separate.source.registered_partition_offset=recovery_offset;
  separate.source.source=diskmodel::make_stable_disk_identity(separate.reviewed_source,true).value();
  separate.volumes[1]=volume;
  separate.volumes[1].original_volume_name=L"\\\\?\\Volume{00000000-0000-0000-0000-000000000003}\\";
  separate.volumes[1].snapshot_device_path=L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy9";
  separate.volumes[1].snapshot_id=L"{00000000-0000-0000-0000-000000000009}";
  separate.volumes[1].creation_timestamp=1009;
  separate.volumes[1].partition_offset=recovery_offset;
  auto separate_binding=binding;
  auto recovery_ref=partition;recovery_ref.partition_guid[15]=std::byte{0x74};
  separate_binding.recovery_partition=recovery_ref;
  auto separate_elements=bcd_graph_elements(separate_binding);
  auto recovery_sdi=plain;recovery_sdi[47]=0x74U;
  auto recovery_ram=ram;recovery_ram[99]=0x74U;
  for(auto index:{0U,1U})separate_elements[index].bytes=plain;
  separate_elements[11].bytes=recovery_sdi;
  for(auto index:{6U,7U})separate_elements[index].bytes=recovery_ram;
  for(auto index:{2U,8U})separate_elements[index].bytes=bcd_graph_text(L"\\Windows\\System32\\winload.efi");
  TemporaryBcdHive separate_hive(false);
  write_bcd_graph(separate_hive,separate_elements,separate_binding);
  const auto separate_bcd=bcd_graph_read_file(separate_hive.path());
  auto separate_xml=xml;
  separate_xml.replace(separate_xml.find("1236950581248"),13U,"1237219016704");
  auto separate_evidence=evidence;
  separate_evidence.recovery_partition_id=recovery_ref.partition_guid;
  const std::string separate_sha="886D478B21C7A1171484C84561A09AF57BE36AF2B62932D89C417101DCE46CEB";
  for(std::size_t i=0;i<32U;++i)
    separate_evidence.content.files[0].sha256[i]=std::byte{static_cast<unsigned char>(
        std::stoul(separate_sha.substr(2U*i,2U),nullptr,16))};
  auto separate_held=held;
  separate_held[0].sha256=separate_evidence.content.files[0].sha256;
  const auto distinct=bind_clone_source_gpt_snapshot_evidence(separate,
      separate_evidence,separate_held,std::as_bytes(std::span(separate_xml)),
      std::as_bytes(std::span(separate_bcd)));
  check(distinct && distinct.value().registration_binding.recovery_partition==
      BcdPartitionReference{recovery_ref},
      "Distinct GPT Windows and recovery partitions must retain exact BCD references");
  auto dual=separate;
  auto dual_evidence=separate_evidence;
  dual.recovery_xml=evidence.content.files[0];
  dual_evidence.content.recovery_xml=dual.recovery_xml;
  CloneSourceRecoveryXml recovery_copy{held[0],{xml_bytes.begin(),xml_bytes.end()}};
  const auto bind_dual=[&](const CloneSourceRecoveryXml* copy){
    return bind_clone_source_gpt_snapshot_evidence(dual,dual_evidence,separate_held,
        std::as_bytes(std::span(separate_xml)),std::as_bytes(std::span(separate_bcd)),copy);
  };
  check(bind_dual(&recovery_copy).has_value() && !bind_dual(nullptr),
      "Separate Recovery XML bytes and digest must be retained when the requester observed them");
  recovery_copy.bytes[0]^=std::byte{1};
  check(!bind_dual(&recovery_copy),"Reject substituted equal-length Recovery XML");
  recovery_copy.bytes[0]^=std::byte{1};
  dual_evidence.content.recovery_xml.reset();
  check(!bind_dual(&recovery_copy),"Reject a receipt that drops observed Recovery XML");
  separate_elements[11].bytes=plain;
  TemporaryBcdHive wrong_sdi_hive(false);
  write_bcd_graph(wrong_sdi_hive,separate_elements,separate_binding);
  const auto wrong_sdi_bcd=bcd_graph_read_file(wrong_sdi_hive.path());
  check(!bind_clone_source_gpt_snapshot_evidence(separate,separate_evidence,
      separate_held,std::as_bytes(std::span(separate_xml)),
      std::as_bytes(std::span(wrong_sdi_bcd))),
      "A recovery SDI BCD edge pointing at the Windows partition must fail");
}
void test_winre_bcd_binding_requires_every_edge_and_exact_scalar_termination() {
  const auto binding=bcd_graph_binding();const auto clean=bcd_graph_elements(binding);
  for(std::size_t missing=0;missing<clean.size();++missing){
    auto elements=clean;elements.erase(elements.begin()+missing);TemporaryBcdHive hive(false);write_bcd_graph(hive,elements,binding);
    check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),binding),"Every required subgraph edge must be present");
  }
  TemporaryBcdHive hive(false);write_bcd_graph(hive,clean,binding);
  for(auto index:{2U,3U,4U,5U,8U,9U,10U,12U}){
    auto e=clean[index];e.bytes.push_back(0U);e.bytes.push_back(0U);hive.write_element(e.object,e.id,e.type,e.bytes);
    check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),binding),"Extra zero bytes must not hide a noncanonical scalar or additional list entry");
    e=clean[index];hive.write_element(e.object,e.id,e.type,e.bytes);
  }
  hive.write_element(binding.windows_loader_guid,L"26000022",REG_BINARY,{0U,0U});
  check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),binding),"A present malformed optional flag cannot be treated as absent");
}
void test_winre_bcd_binding_present_optional_key_without_value_is_not_absent() {
  const auto binding=bcd_graph_binding();TemporaryBcdHive hive(false);write_bcd_graph(hive,bcd_graph_elements(binding),binding);
  check(ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),binding).has_value(),"Absent main WinPE flag is accepted only for a valid element index");
  hive.write_element(binding.windows_loader_guid,L"26000022",REG_BINARY,{0U});
  HKEY root=nullptr;check(RegLoadAppKeyW(hive.path().c_str(),&root,KEY_ALL_ACCESS,REG_PROCESS_APPKEY,0U)==ERROR_SUCCESS,"Open only owned synthetic hive");
  HKEY key=nullptr;DWORD disposition{};const auto path=L"Objects\\"+binding.windows_loader_guid+L"\\Elements\\26000022";
  // The SDK's RegOpenKeyExW SAL emits C6553 under /analyze. Use the same
  // RegCreateKeyExW fixture API as above, but require an already-existing key.
  auto status=RegCreateKeyExW(root,path.c_str(),0U,nullptr,REG_OPTION_NON_VOLATILE,KEY_SET_VALUE,nullptr,&key,&disposition);
  if(status==ERROR_SUCCESS&&disposition!=REG_OPENED_EXISTING_KEY)status=ERROR_INVALID_DATA;
  if(status==ERROR_SUCCESS)status=RegDeleteValueW(key,L"Element");
  if(status==ERROR_SUCCESS)status=RegFlushKey(root);
  if(key){(void)RegCloseKey(key);}
  (void)RegCloseKey(root);
  check(status==ERROR_SUCCESS,"Remove only synthetic optional flag value, preserving its key");
  check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),binding),"An existing optional key with missing value is corruption, not absence");
}
void test_winre_bcd_binding_fallback_directory_matches_both_wim_and_sdi() {
  auto binding=bcd_graph_binding();binding.recovery_directory=L"\\Windows\\System32\\Recovery";
  auto elements=bcd_graph_elements(binding);
  for(auto index:{6U,7U}){
    auto& ram=elements[index].bytes;ram.resize(140U);const auto path=bcd_graph_text(L"\\Windows\\System32\\Recovery\\Winre.wim");ram.insert(ram.end(),path.begin(),path.end());
    for(auto at:{24U,60U}){const auto length=ram.size()-(at==24U?16U:56U);for(unsigned i=0;i<4U;++i)ram[at+i]=static_cast<BYTE>((length>>(i*8U))&255U);}
  }
  elements[12].bytes=bcd_graph_text(L"\\Windows\\System32\\Recovery\\boot.sdi");
  TemporaryBcdHive hive(false);write_bcd_graph(hive,elements,binding);
  check(ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),binding).has_value(),"Known Windows recovery fallback directory must bind exact WIM and SDI paths");
  hive.write_element(elements[12].object,elements[12].id,REG_SZ,bcd_graph_text(L"\\Recovery\\WindowsRE\\boot.sdi"));
  check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),binding),"A stale SDI path from another recovery directory must fail");
}

void test_winre_bcd_memory_snapshot_retains_reviewed_bytes_after_path_changes() {
  const auto binding=bcd_graph_binding();auto elements=bcd_graph_elements(binding);
  TemporaryBcdHive hive(false);write_bcd_graph(hive,elements,binding);
  const auto bytes=bcd_graph_read_file(hive.path());const auto snapshot=std::as_bytes(std::span(bytes));
  elements[7].bytes[108U]^=1U;hive.write_element(elements[7].object,elements[7].id,elements[7].type,elements[7].bytes);
  check(!ytec::bootrepair::validate_winre_bcd_bindings_from_hive(hive.path(),binding),"Changed on-disk reference must fail");
  check(ytec::bootrepair::validate_winre_bcd_bindings(snapshot,binding).has_value(),"Caller-owned immutable snapshot must retain its validated bindings");
  auto wrong=binding;std::get<ytec::bootrepair::BcdMbrPartitionReference>(wrong.recovery_partition).offset^=1ULL<<40U;
  check(!ytec::bootrepair::validate_winre_bcd_bindings(snapshot,wrong),"Memory API must also verify the full expected offset");
}
void test_winre_bcd_memory_snapshot_refuses_bounds_dirty_and_corrupt_hives() {
  const auto binding=bcd_graph_binding();TemporaryBcdHive hive(false);write_bcd_graph(hive,bcd_graph_elements(binding),binding);
  const auto bytes=bcd_graph_read_file(hive.path());
  auto corrupt=bytes;corrupt[0]^=1;
  check(!ytec::bootrepair::validate_winre_bcd_bindings(std::as_bytes(std::span(corrupt)),binding),"Invalid hive magic must fail in memory");
  corrupt=bytes;corrupt[4]^=1;
  check(!ytec::bootrepair::validate_winre_bcd_bindings(std::as_bytes(std::span(corrupt)),binding),"Dirty primary/secondary sequence must fail in memory");
  for(const auto length:{0U,4095U,16U*1024U*1024U+1U}){
    const std::vector<std::byte> input(length);
    check(!ytec::bootrepair::validate_winre_bcd_bindings(input,binding),"Bounded pure verifier must reject undersize/oversize snapshots");
  }
}

void test_bcd_object_reader_preserves_explicit_ids_and_types() {
  TemporaryBcdHive hive(false);
  hive.write_object_type(L"{11111111-2222-3333-4444-555555555555}",
                         REG_DWORD, {3U, 0U, 0x20U, 0x10U});
  hive.write_object_type(L"{AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE}",
                         REG_DWORD, {4U, 0U, 0x20U, 0x10U});
  const auto result = ytec::bootrepair::read_bcd_objects_from_hive(hive.path());
  check(result.has_value(), "BCD objects must be observed without registry loading");
  check(result.value().size() == 2U &&
            result.value()[0].guid == L"{11111111-2222-3333-4444-555555555555}" &&
            result.value()[0].type == 0x10200003U &&
            result.value()[1].guid == L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}" &&
            result.value()[1].type == 0x10200004U,
        "Object observations must preserve distinct loader IDs and exact DWORD types");
}

void test_bcd_object_reader_rejects_incomplete_or_malformed_siblings() {
  constexpr auto good = L"{11111111-2222-3333-4444-555555555555}";
  {
    TemporaryBcdHive hive(true);  // A sibling exists without Description/Type.
    hive.write_object_type(good, REG_DWORD, {3U, 0U, 0x20U, 0x10U});
    check(!ytec::bootrepair::read_bcd_objects_from_hive(hive.path()),
          "A valid loader must not hide a sibling with missing Type metadata");
  }
  for (const auto bad : {L"{current}",
                         L"{00000000-0000-0000-0000-000000000000}",
                         L"{11111111-2222-3333-4444-55555555555Z}"}) {
    TemporaryBcdHive hive(false);
    hive.write_object_type(good, REG_DWORD, {3U, 0U, 0x20U, 0x10U});
    hive.write_object_type(bad, REG_DWORD, {4U, 0U, 0x20U, 0x10U});
    check(!ytec::bootrepair::read_bcd_objects_from_hive(hive.path()),
          "Malformed or symbolic GUID siblings must fail the complete observation");
  }
  for (const auto type : {REG_BINARY, REG_SZ, REG_DWORD}) {
    TemporaryBcdHive hive(false);
    const std::vector<BYTE> payload = type == REG_DWORD
        ? std::vector<BYTE>{3U, 0U, 0x20U}
        : std::vector<BYTE>{3U, 0U, 0x20U, 0x10U};
    hive.write_object_type(good, type, payload);
    check(!ytec::bootrepair::read_bcd_objects_from_hive(hive.path()),
          "Object Type must be REG_DWORD with exactly four bytes");
  }
}

void test_bcd_object_reader_bounds_paths_files_and_object_count() {
  TemporaryBcdHive hive(false);
  const auto empty = ytec::bootrepair::read_bcd_objects_from_hive(hive.path());
  check(empty.has_value() && empty.value().empty(),
        "An empty Objects key must remain distinct from a missing or corrupt key");
  for (unsigned index = 1U; index <= 257U; ++index) {
    std::array<wchar_t, 39> guid{};
    (void)swprintf_s(guid.data(), guid.size(),
                     L"{%08x-2222-3333-4444-555555555555}", index);
    hive.write_object_type(guid.data(), REG_DWORD, {3U, 0U, 0x20U, 0x10U});
    if (index == 256U) {
      const auto boundary = ytec::bootrepair::read_bcd_objects_from_hive(hive.path());
      check(boundary.has_value() && boundary.value().size() == 256U,
            "The bounded reader must accept the documented 256-object boundary");
    }
  }
  check(!ytec::bootrepair::read_bcd_objects_from_hive(hive.path()),
        "A 257th object must not be silently truncated or trusted");
  for (const auto path : {L"BCD", L"C:BCD", L"\\\\server\\share\\BCD",
                          L"\\\\.\\PhysicalDrive0", L"C:\\BCD:stream",
                          L"C:\\stage\\..\\BCD"}) {
    const auto rejected = ytec::bootrepair::read_bcd_objects_from_hive(path);
    check(!rejected &&
              rejected.error().code == ytec::clonecore::ErrorCode::invalid_argument,
          "Object enumeration must refuse nonlocal paths before file I/O");
  }
  const auto nul = ytec::bootrepair::read_bcd_objects_from_hive(
      hive.path() + std::wstring(L"\0ignored", 8U));
  check(!nul && nul.error().code == ytec::clonecore::ErrorCode::invalid_argument,
        "An embedded NUL must not alias the object enumeration input");
}

void test_bcd_element_reader_binds_exact_object_and_preserves_raw_type() {
  TemporaryBcdHive hive(true);
  constexpr auto first = L"{11111111-2222-3333-4444-555555555555}";
  constexpr auto second = L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  hive.write_element(first, L"11000001", REG_BINARY, {1U, 2U, 3U});
  hive.write_element(second, L"11000001", REG_BINARY, {9U, 8U});
  hive.write_element(first, L"12000002", REG_SZ, {0x41U, 0U, 0U, 0U});
  const auto element = ytec::bootrepair::read_bcd_element_from_hive(
      hive.path(), first, L"11000001");
  check(element.has_value(), "Bounded reader must find the exact BCD element");
  check(element.value().registry_type == REG_BINARY &&
            element.value().bytes == std::vector<std::byte>{
                std::byte{1U}, std::byte{2U}, std::byte{3U}},
        "BCD element data must not come from another object or be decoded loosely");
  const auto text = ytec::bootrepair::read_bcd_element_from_hive(
      hive.path(), first, L"12000002");
  check(text.has_value() && text.value().registry_type == REG_SZ &&
            text.value().bytes == std::vector<std::byte>{
                std::byte{0x41U}, std::byte{0U}, std::byte{0U}, std::byte{0U}},
        "Raw BCD strings must preserve their type and terminator bytes");
  const auto aliased = ytec::bootrepair::read_bcd_element_from_hive(
      hive.path() + std::wstring(L"\0ignored", 8U), first, L"11000001");
  check(!aliased.has_value() &&
            aliased.error().code == ytec::clonecore::ErrorCode::invalid_argument,
        "An embedded NUL must not silently select a different hive path");
  for (const auto path : {L"BCD", L"C:BCD", L"\\\\server\\share\\BCD",
                          L"\\\\.\\PhysicalDrive0", L"C:\\BCD:stream",
                          L"C:\\stage\\..\\BCD"}) {
    const auto rejected = ytec::bootrepair::read_bcd_element_from_hive(
        path, first, L"11000001");
    check(!rejected.has_value() &&
              rejected.error().code == ytec::clonecore::ErrorCode::invalid_argument,
          "Nonlocal or aliased BCD paths must fail before file access");
  }
  check(!ytec::bootrepair::read_bcd_element_from_hive(
             hive.path(), first, L"16000009").has_value(),
        "A missing element must not become an empty successful value");
  for (const auto invalid : {L"", L"{", L"{current}", L"..\\Objects",
                            L"{00000000-0000-0000-0000-000000000000}"}) {
    const auto rejected = ytec::bootrepair::read_bcd_element_from_hive(
        hive.path(), invalid, L"11000001");
    check(!rejected.has_value() &&
              rejected.error().code == ytec::clonecore::ErrorCode::invalid_argument,
          "Only explicit nonzero GUID object names may be queried");
  }
  check(!ytec::bootrepair::read_bcd_element_from_hive(
             hive.path(), first, L"11000001\\..").has_value(),
        "An element name must not traverse the hive");
  hive.write_element(first, L"11000002", REG_BINARY, std::vector<BYTE>(513U, 1U));
  check(!ytec::bootrepair::read_bcd_element_from_hive(
             hive.path(), first, L"11000002").has_value(),
        "Oversized BCD elements must fail before allocating unbounded data");
}

void test_bcd_element_reader_rejects_dirty_corrupt_and_oversized_files() {
  TemporaryBcdHive hive(true);
  constexpr auto object = L"{11111111-2222-3333-4444-555555555555}";
  hive.write_element(object, L"11000001", REG_BINARY, std::vector<BYTE>(512U, 0x5AU));
  const auto boundary = ytec::bootrepair::read_bcd_element_from_hive(
      hive.path(), object, L"11000001");
  check(boundary.has_value() && boundary.value().bytes.size() == 512U &&
            boundary.value().bytes.front() == std::byte{0x5AU} &&
            boundary.value().bytes.back() == std::byte{0x5AU},
        "The documented 512-byte BCD element boundary must remain readable");
  std::vector<char> clean;
  {
    std::ifstream input(std::filesystem::path(hive.path()), std::ios::binary);
    check(input.is_open(), "Owned synthetic hive must open for corruption setup");
    clean.assign(std::istreambuf_iterator<char>(input), {});
  }
  check(clean.size() >= 8192U, "Synthetic hive must contain a base block and bin");
  const auto overwrite = [&](const std::vector<char>& bytes) {
    std::ofstream output(std::filesystem::path(hive.path()),
                         std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    check(!output.fail(), "Only the owned synthetic hive may be overwritten");
  };
  const auto rejected = [&] {
    check(!ytec::bootrepair::read_bcd_element_from_hive(
               hive.path(), object, L"11000001").has_value(),
          "An inconsistent hive must never yield a trusted BCD element");
  };
  auto mutation = clean;
  mutation[4U] ^= 1;  // Different primary/secondary transaction sequence.
  overwrite(mutation);
  rejected();
  mutation = clean;
  mutation[508U] ^= 1;  // Invalid base checksum with otherwise intact payload.
  overwrite(mutation);
  rejected();
  mutation.assign(clean.begin(), clean.begin() + 4095U);
  overwrite(mutation);
  rejected();
  mutation = clean;
  auto found = mutation.end();
  for (std::size_t index = 4096U; index + 27U <= mutation.size(); ++index) {
    const std::array<char, 7U> name{'E', 'l', 'e', 'm', 'e', 'n', 't'};
    if (mutation[index] == 'v' && mutation[index + 1U] == 'k' &&
        mutation[index + 2U] == 7 && mutation[index + 3U] == 0 &&
        mutation[index + 4U] == 0 && mutation[index + 5U] == 2 &&
        mutation[index + 6U] == 0 && mutation[index + 7U] == 0 &&
        std::equal(name.begin(), name.end(), mutation.begin() + index + 20U)) {
      check(found == mutation.end(), "The fixture has exactly one 512-byte value");
      found = mutation.begin() + index;
    }
  }
  check(found != mutation.end(),
        "The sole synthetic value cell must exist");
  std::fill_n(found + 8, 4U, static_cast<char>(0xFF));
  overwrite(mutation);
  rejected();
  overwrite(clean);
  {
    std::ofstream output(std::filesystem::path(hive.path()),
                         std::ios::binary | std::ios::in | std::ios::out);
    output.seekp(16U * 1024U * 1024U);
    output.put('\0');
    output.close();
    check(!output.fail(), "Owned oversized fixture must be constructed");
  }
  rejected();
}

ytec::bootrepair::BootVolumeObservation unassigned_system_volume(
    const ytec::diskmodel::DiskInfo& disk,
    const std::size_t partition_index,
    const std::wstring& file_system) {
  const auto& partition = disk.partitions[partition_index];
  return ytec::bootrepair::BootVolumeObservation{
      .volume_name = L"\\\\?\\Volume{11111111-2222-3333-4444-555555555555}\\",
      .location =
          ytec::bootrepair::BootRepairVolumeLocation{
              .disk_number = disk.disk_number,
              .starting_offset = partition.offset_bytes,
              .extent_length = partition.size_bytes,
              .file_system = file_system,
          },
  };
}

ytec::clonecore::Error mount_test_error(const std::wstring& operation) {
  return ytec::clonecore::Error{
      .code = ytec::clonecore::ErrorCode::io_failed,
      .native_code = ERROR_WRITE_FAULT,
      .operation = operation,
      .message = L"注入した一時割当エラー",
  };
}

class MockSystemVolumeMountApi final
    : public ytec::bootrepair::ISystemVolumeMountApi {
 public:
  ytec::clonecore::Status attach(
      const std::wstring& temporary_root,
      const std::wstring& volume_name) override {
    ++attach_count;
    attached_root = temporary_root;
    attached_volume = volume_name;
    if (attach_fails) {
      return ytec::clonecore::Status::failure(
          mount_test_error(L"モック一時割当"));
    }
    return ytec::clonecore::success_status();
  }

  ytec::clonecore::Result<ytec::bootrepair::BootVolumeObservation> inspect(
      const std::wstring& temporary_root,
      const std::wstring& expected_volume_name,
      const ytec::bootrepair::BootRepairVolumeLocation&
          expected_location) override {
    ++inspect_count;
    inspected_root = temporary_root;
    inspected_volume = expected_volume_name;
    inspected_location = expected_location;
    if (inspect_fails) {
      return ytec::clonecore::Result<
          ytec::bootrepair::BootVolumeObservation>::failure(
          mount_test_error(L"モック割当後再識別"));
    }
    return ytec::clonecore::Result<
        ytec::bootrepair::BootVolumeObservation>::success(observation);
  }

  ytec::clonecore::Status detach(
      const std::wstring& temporary_root,
      const std::wstring& expected_volume_name) override {
    ++detach_count;
    detached_root = temporary_root;
    detached_volume = expected_volume_name;
    if (detach_fails) {
      return ytec::clonecore::Status::failure(
          mount_test_error(L"モック一時割当解除"));
    }
    return ytec::clonecore::success_status();
  }

  bool attach_fails{};
  bool inspect_fails{};
  bool detach_fails{};
  int attach_count{};
  int inspect_count{};
  int detach_count{};
  std::wstring attached_root;
  std::wstring attached_volume;
  std::wstring inspected_root;
  std::wstring inspected_volume;
  ytec::bootrepair::BootRepairVolumeLocation inspected_location;
  std::wstring detached_root;
  std::wstring detached_volume;
  ytec::bootrepair::BootVolumeObservation observation;
};

void test_unassigned_uefi_system_volume_plan_is_exact_and_read_only() {
  const auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto& disk = inventory.disks.front();
  const auto volume = unassigned_system_volume(disk, 0U, L"FAT32");

  const auto plan =
      ytec::bootrepair::plan_temporary_system_volume_mount(
          disk,
          ytec::bootrepair::BcdBootFirmware::uefi,
          {volume},
          L"WXY");

  check(plan.has_value(),
        "A unique unassigned FAT32 ESP should produce a mount plan");
  check(
      plan.value().partition_number == 1U &&
          plan.value().volume_name == volume.volume_name &&
          plan.value().temporary_root == L"V:\\",
      "The plan must bind the exact ESP/Volume GUID and skip used W/X/Y letters");
}

void test_unassigned_system_volume_plan_rejects_existing_mount_or_ambiguity() {
  auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto& disk = inventory.disks.front();
  auto mounted = unassigned_system_volume(disk, 0U, L"FAT32");
  mounted.mount_points = {L"S:\\"};
  const auto mounted_result =
      ytec::bootrepair::plan_temporary_system_volume_mount(
          disk,
          ytec::bootrepair::BcdBootFirmware::uefi,
          {mounted},
          L"WXS");
  check(!mounted_result.has_value(),
        "An already mounted ESP must use its existing root instead of an alias");

  const auto unassigned = unassigned_system_volume(disk, 0U, L"FAT32");
  auto duplicate = unassigned;
  duplicate.volume_name =
      L"\\\\?\\Volume{AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE}\\";
  const auto duplicate_result =
      ytec::bootrepair::plan_temporary_system_volume_mount(
          disk,
          ytec::bootrepair::BcdBootFirmware::uefi,
          {unassigned, duplicate},
          L"WX");
  check(!duplicate_result.has_value(),
        "Two Volume GUIDs for one ESP must fail closed");
}

void test_unassigned_system_volume_plan_skips_all_observed_drive_letters() {
  const auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto& disk = inventory.disks.front();
  const auto target = unassigned_system_volume(disk, 0U, L"FAT32");
  auto unrelated = unassigned_system_volume(disk, 1U, L"NTFS");
  unrelated.volume_name =
      L"\\\\?\\Volume{AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE}\\";
  unrelated.mount_points = {L"Y:\\"};

  const auto plan = ytec::bootrepair::plan_temporary_system_volume_mount(
      disk,
      ytec::bootrepair::BcdBootFirmware::uefi,
      {target, unrelated},
      L"WX");

  check(plan.has_value() && plan.value().temporary_root == L"V:\\",
        "Planner must skip drive letters mounted by unrelated volumes");
}

void test_unassigned_bios_system_volume_requires_one_active_ntfs_partition() {
  auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::mbr);
  auto& disk = inventory.disks.front();
  disk.partitions[1].bootable = true;
  const auto first = unassigned_system_volume(disk, 0U, L"NTFS");
  const auto second = unassigned_system_volume(disk, 1U, L"NTFS");

  const auto plan =
      ytec::bootrepair::plan_temporary_system_volume_mount(
          disk,
          ytec::bootrepair::BcdBootFirmware::bios,
          {first, second},
          L"WX");

  check(!plan.has_value(),
        "Multiple BIOS Active partitions must stop before temporary mounting");
}

void test_temporary_system_volume_mount_verifies_and_releases() {
  const auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto& disk = inventory.disks.front();
  const auto volume = unassigned_system_volume(disk, 0U, L"FAT32");
  const auto plan =
      ytec::bootrepair::plan_temporary_system_volume_mount(
          disk,
          ytec::bootrepair::BcdBootFirmware::uefi,
          {volume},
          L"WX");
  check(plan.has_value(), "Fixture mount plan should succeed");
  MockSystemVolumeMountApi api;
  api.observation = volume;

  auto mounted = ytec::bootrepair::TemporarySystemVolumeMount::acquire(
      plan.value(), api);
  check(mounted.has_value() && mounted.value().mounted(),
        "A matching post-mount observation should acquire the root");
  check(
      api.attach_count == 1 && api.inspect_count == 1 &&
          api.detach_count == 0 &&
          api.inspected_root == plan.value().temporary_root &&
          api.inspected_volume == plan.value().volume_name &&
          api.inspected_location.disk_number ==
              plan.value().expected_location.disk_number &&
          api.inspected_location.starting_offset ==
              plan.value().expected_location.starting_offset,
      "Acquire must attach once, then reidentify before use");
  const auto released = mounted.value().release();
  check(released.has_value() && !mounted.value().mounted(),
        "Explicit release should make cleanup success observable");
  check(
      api.detach_count == 1 &&
          api.detached_root == plan.value().temporary_root &&
          api.detached_volume == plan.value().volume_name,
      "Release must detach only the exact planned root and Volume GUID");
}

void test_temporary_system_volume_mount_mismatch_cleans_up_and_fails() {
  const auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto& disk = inventory.disks.front();
  const auto volume = unassigned_system_volume(disk, 0U, L"FAT32");
  const auto plan =
      ytec::bootrepair::plan_temporary_system_volume_mount(
          disk,
          ytec::bootrepair::BcdBootFirmware::uefi,
          {volume},
          L"WX");
  check(plan.has_value(), "Fixture mount plan should succeed");
  MockSystemVolumeMountApi api;
  api.observation = volume;
  api.observation.location.disk_number = 8U;

  const auto mounted =
      ytec::bootrepair::TemporarySystemVolumeMount::acquire(
          plan.value(), api);

  check(!mounted.has_value(),
        "A post-mount disk identity change must fail closed");
  check(api.detach_count == 1,
        "A mismatched post-mount observation must be cleaned up immediately");
}

void test_temporary_system_volume_release_failure_is_not_hidden() {
  const auto inventory =
      boot_repair_inventory(ytec::diskmodel::PartitionStyle::gpt);
  const auto& disk = inventory.disks.front();
  const auto volume = unassigned_system_volume(disk, 0U, L"FAT32");
  const auto plan =
      ytec::bootrepair::plan_temporary_system_volume_mount(
          disk,
          ytec::bootrepair::BcdBootFirmware::uefi,
          {volume},
          L"WX");
  check(plan.has_value(), "Fixture mount plan should succeed");
  MockSystemVolumeMountApi api;
  api.observation = volume;
  auto mounted = ytec::bootrepair::TemporarySystemVolumeMount::acquire(
      plan.value(), api);
  check(mounted.has_value(), "Fixture mount should acquire");
  api.detach_fails = true;

  const auto released = mounted.value().release();

  check(!released.has_value() && mounted.value().mounted(),
        "Cleanup failure must fail the operation and retain the mounted state for retry");
}

}  // namespace

ytec::bootrepair::WinReBcdStageRequest bcd_stage_request() {
  const auto b=bcd_graph_binding();
  return {.windows_partition=b.windows_partition,.recovery_partition=b.recovery_partition,
    .new_recovery_guid=L"{f14365ac-1234-4567-89ab-000000000001}",
    .new_options_guid=L"{f14365ac-1234-4567-89ab-000000000002}",
    .windows_native_volume=L"\\Device\\HarddiskVolume42",.recovery_native_volume=L"\\Device\\HarddiskVolume43"};
}
auto bcd_stage_plan_from_fixture(const TemporaryBcdHive& hive,const ytec::bootrepair::WinReBcdStageRequest& request) {
  const auto bytes=bcd_graph_read_file(hive.path());
  return ytec::bootrepair::build_winre_bcd_stage_plan(std::as_bytes(std::span(bytes)),request);
}
void write_bcd_stage_fixture(TemporaryBcdHive& hive,const BcdGraphElements& elements,const ytec::bootrepair::WinReBcdBinding& b) {
  write_bcd_graph(hive,elements,b);
  hive.write_object_type(L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}",REG_DWORD,{3U,0U,0x20U,0x20U});
}
void test_bcd_stage_plan_selects_windows_and_emits_fixed_new_recovery_commands() {
  const auto b=bcd_graph_binding();const auto request=bcd_stage_request();TemporaryBcdHive hive(false);
  write_bcd_stage_fixture(hive,bcd_graph_elements(b),b);const auto before=bcd_graph_read_file(hive.path());
  const auto plan=bcd_stage_plan_from_fixture(hive,request);check(plan.has_value(),"Owned-stage preparation must select the exact normal Windows loader");
  check(plan.value().binding.windows_loader_guid==L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}"&&
    plan.value().binding.recovery_loader_guid==L"{f14365ac-1234-4567-89ab-000000000001}"&&
    plan.value().binding.ramdisk_options_guid==L"{f14365ac-1234-4567-89ab-000000000002}","Selection and fresh recovery IDs must be exact");
  const auto& commands=plan.value().command_tails;
  check(commands.size()==16U&&!plan.value().resume_loader_guid,"No resume association must not invent a resume object");
  check(commands[0]==std::vector<std::wstring>{L"/create",L"{f14365ac-1234-4567-89ab-000000000002}",L"/d",L"Y-TEC WinRE ramdisk",L"/device"},"Fresh options must be created explicitly");
  check(commands[1]==std::vector<std::wstring>{L"/set",L"{f14365ac-1234-4567-89ab-000000000002}",L"ramdisksdidevice",L"partition=\\Device\\HarddiskVolume43"},"SDI device must use the independently bound native recovery volume");
  check(commands[4]==std::vector<std::wstring>{L"/set",L"{f14365ac-1234-4567-89ab-000000000001}",L"device",L"ramdisk=[\\Device\\HarddiskVolume43]\\Recovery\\WindowsRE\\Winre.wim,{f14365ac-1234-4567-89ab-000000000002}"},"WIM must bind exact native recovery volume, directory and fresh options ID");
  check(commands[13]==std::vector<std::wstring>{L"/set",L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}",L"winpe",L"no"},"Normal Windows must explicitly remain non-PE");
  check(commands[8]==std::vector<std::wstring>{L"/set",L"{f14365ac-1234-4567-89ab-000000000001}",L"inherit",L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}"},"The new inherit edge must use the explicit verified loader-settings ID");
  check(commands[14]==std::vector<std::wstring>{L"/set",L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}",L"recoverysequence",L"{f14365ac-1234-4567-89ab-000000000001}"},"Main recovery sequence must target only the new recovery object");
  check(bcd_graph_read_file(hive.path())==before,"Planning must never change the input hive");
}
void test_bcd_stage_plan_refuses_missing_wrong_or_ambiguous_windows() {
  const auto b=bcd_graph_binding();const auto elements=bcd_graph_elements(b);const auto request=bcd_stage_request();
  for(const auto index:{0U,1U,2U,3U}){
    TemporaryBcdHive hive(false);auto bad=elements;if(index<2U)bad[index].bytes[56U]^=1U;else bad[index].bytes[0]=L'x';
    write_bcd_stage_fixture(hive,bad,b);check(!bcd_stage_plan_from_fixture(hive,request),"Every normal-loader device/path edge must be exact");
  }
  TemporaryBcdHive pe(false);write_bcd_stage_fixture(pe,elements,b);pe.write_element(b.windows_loader_guid,L"26000022",REG_BINARY,{1U});
  check(!bcd_stage_plan_from_fixture(pe,request),"A PE loader is not the normal Windows selection");
  TemporaryBcdHive ambiguous(false);write_bcd_stage_fixture(ambiguous,elements,b);
  const std::wstring other=L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  ambiguous.write_object_type(other,REG_DWORD,{3U,0U,0x20U,0x10U});
  for(std::size_t i=0;i<4U;++i)ambiguous.write_element(other,elements[i].id,elements[i].type,elements[i].bytes);
  check(!bcd_stage_plan_from_fixture(ambiguous,request),"Two exact normal loaders require a reviewed choice, never first-match selection");
}
void test_bcd_stage_plan_does_not_take_the_first_recovery_loader() {
  auto b=bcd_graph_binding();b.recovery_loader_guid=L"{00000001-1111-2222-3333-444444444444}";
  TemporaryBcdHive hive(false);write_bcd_stage_fixture(hive,bcd_graph_elements(b),b);
  const auto plan=bcd_stage_plan_from_fixture(hive,bcd_stage_request());check(plan.has_value()&&plan.value().binding.windows_loader_guid==L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}","A same-type WinRE loader sorting first must not be selected as normal Windows");
}
const std::wstring bcd_stage_resume_id=L"{5b6722ee-cc5e-11f1-84e5-b39661c86d8b}";
BcdGraphElements bcd_stage_resume_elements() {
  const auto b=bcd_graph_binding();const auto original=bcd_graph_elements(b);
  return {{b.windows_loader_guid,L"23000003",REG_SZ,bcd_graph_text(bcd_stage_resume_id)},
    {bcd_stage_resume_id,L"11000001",REG_BINARY,original[0].bytes},{bcd_stage_resume_id,L"21000001",REG_BINARY,original[1].bytes},
    {bcd_stage_resume_id,L"12000002",REG_SZ,bcd_graph_text(L"\\Windows\\system32\\winresume.exe")},
    {bcd_stage_resume_id,L"22000002",REG_SZ,bcd_graph_text(L"\\hiberfil.sys")}};
}
void test_bcd_stage_plan_binds_associated_resume_and_refuses_foreign_resume() {
  const auto b=bcd_graph_binding();const auto request=bcd_stage_request();const auto resume=bcd_stage_resume_elements();
  TemporaryBcdHive hive(false);write_bcd_stage_fixture(hive,bcd_graph_elements(b),b);
  hive.write_object_type(bcd_stage_resume_id,REG_DWORD,{4U,0U,0x20U,0x10U});for(const auto& e:resume)hive.write_element(e.object,e.id,e.type,e.bytes);
  const auto plan=bcd_stage_plan_from_fixture(hive,request);check(plan.has_value()&&plan.value().resume_loader_guid==bcd_stage_resume_id&&plan.value().command_tails.size()==18U,"Resume association must add exactly the two fixed recovery updates");
  check(plan.value().command_tails[16]==std::vector<std::wstring>{L"/set",L"{5b6722ee-cc5e-11f1-84e5-b39661c86d8b}",L"recoverysequence",L"{f14365ac-1234-4567-89ab-000000000001}"},"Only the bound resume entry can receive the new recovery sequence");
  for(std::size_t i=0;i<resume.size();++i){auto bad=resume[i];if(i==1U||i==2U)bad.bytes[56U]^=1U;else bad.bytes[0]=L'x';hive.write_element(bad.object,bad.id,bad.type,bad.bytes);
    check(!bcd_stage_plan_from_fixture(hive,request),"Malformed association or any foreign resume binding must fail");const auto& good=resume[i];hive.write_element(good.object,good.id,good.type,good.bytes);}
  hive.write_object_type(bcd_stage_resume_id,REG_DWORD,{3U,0U,0x20U,0x10U});
  check(!bcd_stage_plan_from_fixture(hive,request),"A resume GUID cannot point to a normal loader");
}
void test_bcd_stage_plan_normalizes_fresh_resume_missing_filedevice() {
  const auto binding=bcd_graph_binding();TemporaryBcdHive hive(false);
  write_bcd_stage_fixture(hive,bcd_graph_elements(binding),binding);
  hive.write_object_type(bcd_stage_resume_id,REG_DWORD,{4U,0U,0x20U,0x10U});
  for(const auto& element:bcd_stage_resume_elements()) {
    if(element.object==bcd_stage_resume_id&&element.id==L"21000001")continue;
    hive.write_element(element.object,element.id,element.type,element.bytes);
  }
  const auto before=bcd_graph_read_file(hive.path());
  const auto plan=bcd_stage_plan_from_fixture(hive,bcd_stage_request());
  check(plan.has_value(),"A fresh BCDBoot resume entry with bound device/path/hiberfile may acquire an explicit reviewed filedevice in the owned stage");
  check(plan.value().resume_loader_guid==bcd_stage_resume_id&&plan.value().command_tails.size()==19U,
      "Only the exact associated resume entry may receive the additional explicit binding");
  check(plan.value().command_tails[16]==std::vector<std::wstring>{L"/set",L"{5b6722ee-cc5e-11f1-84e5-b39661c86d8b}",L"filedevice",L"partition=\\Device\\HarddiskVolume42"},
      "The missing filedevice must be assigned from the independently reviewed Windows volume, never inferred or left implicit");
  check(bcd_graph_read_file(hive.path())==before,"Normalization planning must preserve the original BCD bytes");
}
void test_bcd_stage_plan_refuses_existing_ids_and_unbound_device_syntax() {
  const auto b=bcd_graph_binding();TemporaryBcdHive hive(false);write_bcd_stage_fixture(hive,bcd_graph_elements(b),b);const auto good=bcd_stage_request();
  for(const auto id:{b.windows_loader_guid,b.recovery_loader_guid,b.ramdisk_options_guid}){auto bad=good;bad.new_recovery_guid=id;check(!bcd_stage_plan_from_fixture(hive,bad),"New recovery ID may not overwrite any existing object");bad=good;bad.new_options_guid=id;check(!bcd_stage_plan_from_fixture(hive,bad),"New options ID may not overwrite any existing object");}
  for(const auto* name:{L"R:",L"\\Device\\HarddiskVolume0",L"\\Device\\HarddiskVolume01",L"\\Device\\HarddiskVolume1\\x",L"\\Device\\HarddiskVolume1\" /import",L"boot"}){
    auto bad=good;bad.recovery_native_volume=name;check(!bcd_stage_plan_from_fixture(hive,bad),"Only a bounded canonical native volume name is allowed");}
  auto bad=good;bad.new_options_guid=bad.new_recovery_guid;check(!bcd_stage_plan_from_fixture(hive,bad),"Fresh IDs must be distinct");
  bad=good;std::get<ytec::bootrepair::BcdMbrPartitionReference>(bad.recovery_partition).signature^=1U;check(!bcd_stage_plan_from_fixture(hive,bad),"Windows and recovery must be on the same reviewed disk");
}

void test_bcd_stage_plan_requires_the_new_inherit_edge_destination() {
  const auto b=bcd_graph_binding();TemporaryBcdHive hive(false);write_bcd_graph(hive,bcd_graph_elements(b),b);
  check(!bcd_stage_plan_from_fixture(hive,bcd_stage_request()),"A new inherit edge must not reference an absent object");
  for(const auto type:{std::vector<BYTE>{3U,0U,0x20U,0x10U},std::vector<BYTE>{0U,0U,0U,0x30U}}){
    hive.write_object_type(L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}",REG_DWORD,type);
    check(!bcd_stage_plan_from_fixture(hive,bcd_stage_request()),"The inherit target must have the known loader-settings role");
  }
}
void test_bcd_stage_plan_supports_reviewed_gpt_efi_and_recovery_fallback() {
  using namespace ytec::bootrepair;
  const BcdGptPartitionReference gpt{
    {std::byte{0x88},std::byte{0xc0},std::byte{0xf4},std::byte{0x29},std::byte{0x07},std::byte{0xac},std::byte{0x9f},std::byte{0x49},std::byte{0xa2},std::byte{0x3d},std::byte{0x4d},std::byte{0x18},std::byte{0xeb},std::byte{0xeb},std::byte{0x79},std::byte{0xaa}},
    {std::byte{0x87},std::byte{0xc4},std::byte{0x99},std::byte{0xa2},std::byte{0x98},std::byte{0xc5},std::byte{0x8a},std::byte{0x4e},std::byte{0x92},std::byte{0x34},std::byte{0x1f},std::byte{0xe7},std::byte{0x3b},std::byte{0x07},std::byte{0x74},std::byte{0x73}}};
  const auto b=bcd_graph_binding();auto elements=bcd_graph_elements(b);const auto plain=bcd_graph_native_bytes("actual-R-kind-2");
  for(const auto i:{0U,1U})elements[i].bytes=plain;
  elements[2].bytes=bcd_graph_text(L"\\Windows\\System32\\winload.efi");
  TemporaryBcdHive hive(false);write_bcd_stage_fixture(hive,elements,b);
  auto request=bcd_stage_request();request.windows_partition=gpt;request.recovery_partition=gpt;request.recovery_native_volume=request.windows_native_volume;
  auto system=gpt;system.partition_guid[0]^=std::byte{1};
  request.system_partition=system;request.system_native_volume=L"\\Device\\HarddiskVolume44";
  request.firmware=BcdBootFirmware::uefi;request.recovery_directory=L"\\Windows\\System32\\Recovery";
  const std::wstring bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  auto system_device=plain;system_device[32U]^=1U;
  hive.write_object_type(bootmgr,REG_DWORD,{2U,0U,0x10U,0x10U});
  hive.write_element(bootmgr,L"11000001",REG_BINARY,system_device);
  hive.write_element(bootmgr,L"12000002",REG_SZ,
      bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"));
  hive.write_element(bootmgr,L"23000003",REG_SZ,bcd_graph_text(b.windows_loader_guid));
  hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,
      bcd_graph_text(b.windows_loader_guid,true));
  const auto plan=bcd_stage_plan_from_fixture(hive,request);check(plan.has_value(),"GPT/EFI expected partition and fallback must build a logical plan, not prove UEFI boot");
  check(plan.value().command_tails[plan.value().command_tails.size()-2U]==
      std::vector<std::wstring>{L"/displayorder",b.windows_loader_guid},
      "Owned UEFI stage must select only the reviewed Windows loader for the display order");
  check(plan.value().command_tails.back()==std::vector<std::wstring>{L"/default",b.windows_loader_guid},
      "Owned UEFI stage must explicitly select the reviewed Windows loader as Boot Manager default");
  check(plan.value().command_tails[plan.value().command_tails.size()-3U]==
      std::vector<std::wstring>{L"/set",L"{bootmgr}",L"device",L"partition=\\Device\\HarddiskVolume44"},
      "Owned UEFI stage must bind Boot Manager to the independently reviewed ESP");
  auto no_system=request;no_system.system_partition.reset();
  check(!bcd_stage_plan_from_fixture(hive,no_system),"UEFI planning requires an explicit target ESP");
  no_system=request;no_system.system_native_volume.clear();
  check(!bcd_stage_plan_from_fixture(hive,no_system),"UEFI planning requires the held ESP volume name");
  no_system=request;no_system.system_partition=request.windows_partition;
  check(!bcd_stage_plan_from_fixture(hive,no_system),"The ESP must not alias the Windows partition");
  auto foreign_system=request;
  std::get<BcdGptPartitionReference>(*foreign_system.system_partition).disk_guid[0]^=std::byte{1};
  check(!bcd_stage_plan_from_fixture(hive,foreign_system),"UEFI Boot Manager may not bind a foreign disk");
  auto foreign_device=system_device;foreign_device[32U]^=2U;
  hive.write_element(bootmgr,L"11000001",REG_BINARY,foreign_device);
  check(!bcd_stage_plan_from_fixture(hive,request),
      "WinRE editing must refuse a Boot Manager bound to a foreign ESP");
  hive.write_element(bootmgr,L"11000001",REG_BINARY,system_device);
  hive.write_element(bootmgr,L"23000003",REG_SZ,
      bcd_graph_text(L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}"));
  check(!bcd_stage_plan_from_fixture(hive,request),
      "WinRE editing must refuse a foreign default loader before any BCDEdit command");
  hive.write_element(bootmgr,L"23000003",REG_SZ,bcd_graph_text(b.windows_loader_guid));
  hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,
      bcd_graph_text(L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}",true));
  check(!bcd_stage_plan_from_fixture(hive,request),
      "WinRE editing must refuse a foreign display loader before any BCDEdit command");
  hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,
      bcd_graph_text(b.windows_loader_guid,true));
  hive.write_element(bootmgr,L"12000002",REG_SZ,bcd_graph_text(L"\\EFI\\Other\\boot.efi"));
  check(!bcd_stage_plan_from_fixture(hive,request),
      "WinRE editing must refuse a foreign Boot Manager path");
  check(plan.value().command_tails[6]==std::vector<std::wstring>{L"/set",L"{f14365ac-1234-4567-89ab-000000000001}",L"path",L"\\Windows\\System32\\winload.efi"},"EFI recovery must never use the BIOS executable path");
  check(plan.value().command_tails[2]==std::vector<std::wstring>{L"/set",L"{f14365ac-1234-4567-89ab-000000000002}",L"ramdisksdipath",L"\\Windows\\System32\\Recovery\\boot.sdi"},"Fallback SDI must remain in the same reviewed recovery directory");
  for(const bool disk:{false,true}){auto bad=request;auto& w=std::get<BcdGptPartitionReference>(bad.windows_partition);(disk?w.disk_guid:w.partition_guid)[15]^=std::byte{1};check(!bcd_stage_plan_from_fixture(hive,bad),"Neither full GPT identity may be substituted");}
}

ytec::bootrepair::UefiWindowsRebindRequest uefi_rebind_request() {
  using namespace ytec::bootrepair;
  const BcdGptPartitionReference source{
    {std::byte{0x88},std::byte{0xc0},std::byte{0xf4},std::byte{0x29},std::byte{0x07},std::byte{0xac},std::byte{0x9f},std::byte{0x49},std::byte{0xa2},std::byte{0x3d},std::byte{0x4d},std::byte{0x18},std::byte{0xeb},std::byte{0xeb},std::byte{0x79},std::byte{0xaa}},
    {std::byte{0x87},std::byte{0xc4},std::byte{0x99},std::byte{0xa2},std::byte{0x98},std::byte{0xc5},std::byte{0x8a},std::byte{0x4e},std::byte{0x92},std::byte{0x34},std::byte{0x1f},std::byte{0xe7},std::byte{0x3b},std::byte{0x07},std::byte{0x74},std::byte{0x73}}};
  auto target=source;
  auto esp=target;esp.partition_guid[0]^=std::byte{2};
  auto scratch=source;scratch.disk_guid[0]^=std::byte{2};scratch.partition_guid[0]^=std::byte{1};
  return {scratch,target,esp,L"\\Device\\HarddiskVolume42",L"\\Device\\HarddiskVolume43"};
}
const std::wstring rebind_loader=L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}";
const std::wstring rebind_resume=L"{5b6722ee-cc5e-11f1-84e5-b39661c86d8b}";
void write_uefi_rebind_fixture(TemporaryBcdHive& hive,bool resume=false) {
  const auto source=bcd_graph_native_bytes("actual-R-kind-2");
  hive.write_object_type(rebind_loader,REG_DWORD,{3U,0U,0x20U,0x10U});
  hive.write_element(rebind_loader,L"11000001",REG_BINARY,source);
  hive.write_element(rebind_loader,L"21000001",REG_BINARY,source);
  hive.write_element(rebind_loader,L"12000002",REG_SZ,bcd_graph_text(L"\\Windows\\System32\\winload.efi"));
  hive.write_element(rebind_loader,L"22000002",REG_SZ,bcd_graph_text(L"\\Windows"));
  hive.write_object_type(L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}",REG_DWORD,{2U,0U,0x10U,0x10U});
  auto scratch_device=source;scratch_device[32U]^=1U;scratch_device[56U]^=2U;
  hive.write_element(L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}",L"11000001",REG_BINARY,
      scratch_device);
  hive.write_element(L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}",L"12000002",REG_SZ,
      bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"));
  hive.write_element(L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}",L"23000003",REG_SZ,
      bcd_graph_text(rebind_loader));
  hive.write_element(L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}",L"24000001",REG_MULTI_SZ,
      bcd_graph_text(rebind_loader,true));
  if(resume){
    hive.write_element(rebind_loader,L"23000003",REG_SZ,bcd_graph_text(rebind_resume));
    hive.write_object_type(rebind_resume,REG_DWORD,{4U,0U,0x20U,0x10U});
    hive.write_element(rebind_resume,L"11000001",REG_BINARY,source);
    hive.write_element(rebind_resume,L"12000002",REG_SZ,bcd_graph_text(L"\\Windows\\System32\\winresume.efi"));
    hive.write_element(rebind_resume,L"22000002",REG_SZ,bcd_graph_text(L"\\hiberfil.sys"));
  }
}
void test_uefi_rebind_selects_target_loader_and_esp_roles() {
  using namespace ytec::bootrepair;
  TemporaryBcdHive hive(false);write_uefi_rebind_fixture(hive);
  const auto before=bcd_graph_read_file(hive.path());
  const auto request=uefi_rebind_request();
  const auto plan=build_uefi_windows_rebind_plan(std::as_bytes(std::span(before)),request);
  check(plan&&plan.value().windows_loader_guid==rebind_loader&&
      !plan.value().resume_loader_guid&&plan.value().command_tails.size()==5U,
      "One reviewed target loader must produce a bounded rebind plan");
  const auto& commands=plan.value().command_tails;
  check(commands[0]==std::vector<std::wstring>{L"/set",rebind_loader,L"device",L"partition=\\Device\\HarddiskVolume42"}&&
      commands[1]==std::vector<std::wstring>{L"/set",rebind_loader,L"osdevice",L"partition=\\Device\\HarddiskVolume42"}&&
      commands[2]==std::vector<std::wstring>{L"/set",L"{bootmgr}",L"device",L"partition=\\Device\\HarddiskVolume43"}&&
      commands[3]==std::vector<std::wstring>{L"/displayorder",rebind_loader}&&
      commands[4]==std::vector<std::wstring>{L"/default",rebind_loader},
      "Only reviewed Windows/ESP native targets and explicit loader may appear");
  check(bcd_graph_read_file(hive.path())==before,"Planning must not mutate the BCDBoot scratch hive");
  WinReBcdStagePlan stage;
  stage.binding.windows_loader_guid=rebind_loader;
  stage.binding.windows_partition=request.target_windows;
  stage.binding.recovery_partition=request.target_windows;
  stage.binding.firmware=BcdBootFirmware::uefi;
  stage.system_partition=request.target_esp;
  EspBcdXmlTargetBinding target;
  target.disk_size_bytes=16ULL*1024ULL*1024ULL*1024ULL;
  target.disk_guid=request.target_windows.disk_guid;
  target.partitions[0]={request.target_esp.partition_guid,1024ULL*1024ULL,260ULL*1024ULL*1024ULL};
  target.partitions[1]={request.target_windows.partition_guid,512ULL*1024ULL*1024ULL,8ULL*1024ULL*1024ULL*1024ULL};
  target.partitions[2]=target.partitions[1];
  check(target.partitions[0].partition_guid!=target.partitions[1].partition_guid &&
      target.partitions[0].offset_bytes+target.partitions[0].length_bytes<
          target.partitions[1].offset_bytes,
      "Fixture ESP and Windows must be separate GPT extents");
  const auto repeated=build_uefi_windows_rebind_plan(std::as_bytes(std::span(before)),request);
  check(repeated && repeated.value().command_tails==plan.value().command_tails,
      "Scratch planner must be repeatable for the retained bytes");
  check(plan.value().windows_loader_guid==stage.binding.windows_loader_guid &&
      plan.value().resume_loader_guid==stage.resume_loader_guid &&
      stage.system_partition==BcdPartitionReference{request.target_esp} &&
      stage.binding.windows_partition==BcdPartitionReference{request.target_windows} &&
      target.disk_guid==request.target_windows.disk_guid &&
      target.partitions[0].partition_guid==request.target_esp.partition_guid &&
      target.partitions[1].partition_guid==request.target_windows.partition_guid &&
      stage.binding.recovery_partition==BcdPartitionReference{request.target_windows} &&
      target.partitions[2].partition_guid==request.target_windows.partition_guid,
      "Fixture must align the three independent handoff inputs");
  const auto handoff=[&](const UefiWindowsRebindPlan& candidate,
                         const WinReBcdStagePlan& candidate_stage,
                         const EspBcdXmlTargetBinding& candidate_target){
    return validate_uefi_bcd_rebind_stage_handoff(
        std::as_bytes(std::span(before)),request,candidate,candidate_stage,candidate_target);};
  const auto valid_handoff=handoff(plan.value(),stage,target);
  check(valid_handoff.has_value(),
      "Reviewed scratch loader, rebind commands, WinRE plan and target GPT must agree");
  auto foreign_stage=stage;
  foreign_stage.binding.windows_loader_guid=L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  check(!handoff(plan.value(),foreign_stage,target),"WinRE may not select a different normal loader");
  foreign_stage=stage;
  foreign_stage.system_partition=request.target_windows;
  check(!handoff(plan.value(),foreign_stage,target),"WinRE may not alias the ESP to Windows");
  foreign_stage=stage;
  foreign_stage.resume_loader_guid=rebind_resume;
  check(!handoff(plan.value(),foreign_stage,target),"WinRE may not introduce an unreviewed resume loader");
  foreign_stage=stage;
  foreign_stage.binding.recovery_partition=request.scratch_esp;
  check(!handoff(plan.value(),foreign_stage,target),"WinRE recovery may not refer back to the scratch disk");
  foreign_stage=stage;
  auto zero_recovery=target;
  auto& missing=std::get<BcdGptPartitionReference>(foreign_stage.binding.recovery_partition);
  missing.partition_guid={};
  zero_recovery.partitions[2].partition_guid={};
  zero_recovery.partitions[2].offset_bytes=10ULL*1024ULL*1024ULL*1024ULL;
  zero_recovery.partitions[2].length_bytes=1024ULL*1024ULL*1024ULL;
  check(!handoff(plan.value(),foreign_stage,zero_recovery),
      "A missing recovery partition GUID may not pass a matching empty target role");
  auto altered_plan=plan.value();
  altered_plan.command_tails[0].back()=L"partition=\\Device\\HarddiskVolume99";
  check(!handoff(altered_plan,stage,target),"Edited BCDEdit tails must not inherit planner authority");
  auto foreign_target=target;
  foreign_target.partitions[0].partition_guid[0]^=std::byte{1};
  check(!handoff(plan.value(),stage,foreign_target),"Target ESP substitution must refuse");
  foreign_target=target;
  foreign_target.partitions[2].offset_bytes+=512U;
  check(!handoff(plan.value(),stage,foreign_target),"Recovery extent drift must refuse");
}
void test_uefi_private_template_plan_rejects_bound_input_and_foreign_roles() {
  using namespace ytec::bootrepair;
  const std::wstring bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  const std::wstring setup=L"{7254a080-1510-4e85-ac0f-e7fb3d444736}";
  const std::wstring resume=L"{0c334284-9a41-4de1-99b3-a7e87e8ff07e}";
  const std::wstring fresh=L"{468ccfef-ed5a-11f1-8537-8429100dcfdb}";
  TemporaryBcdHive hive(false);
  hive.write_object_type(bootmgr,REG_DWORD,{2U,0U,0x10U,0x10U});
  hive.write_element(bootmgr,L"12000002",REG_SZ,
      bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"));
  hive.write_object_type(L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}",
      REG_DWORD,{3U,0U,0x20U,0x20U});
  hive.write_object_type(setup,REG_DWORD,{3U,0U,0x20U,0x10U});
  hive.write_element(setup,L"22000002",REG_SZ,bcd_graph_text(L"\\Windows"));
  hive.write_object_type(resume,REG_DWORD,{4U,0U,0x20U,0x10U});
  hive.write_element(resume,L"22000002",REG_SZ,bcd_graph_text(L"\\hiberfil.sys"));
  const auto roles=uefi_rebind_request();
  UefiPrivateTemplateRequest request{roles.target_windows,roles.target_esp,
      roles.target_windows_native_volume,roles.target_esp_native_volume,fresh};
  const auto before=bcd_graph_read_file(hive.path());
  const auto plan=build_uefi_private_template_plan(
      std::as_bytes(std::span(before)),request);
  check(plan&&plan.value().windows_loader_guid==fresh,
      "Unbound private BCD-Template must produce a new target loader plan");
  const auto& commands=plan.value().command_tails;
  check(!commands.empty()&&commands.front()==
      std::vector<std::wstring>{L"/create",fresh,L"/d",L"Microsoft Windows",
          L"/application",L"osloader"},
      "Template plan must create one explicit fresh Windows loader");
  check(std::find(commands.begin(),commands.end(),
      std::vector<std::wstring>{L"/set",fresh,L"device",
          L"partition="+request.target_windows_native_volume})!=commands.end()&&
      std::find(commands.begin(),commands.end(),
      std::vector<std::wstring>{L"/set",L"{bootmgr}",L"device",
          L"partition="+request.target_esp_native_volume})!=commands.end()&&
      std::find(commands.begin(),commands.end(),
      std::vector<std::wstring>{L"/default",fresh})!=commands.end()&&
      std::find(commands.begin(),commands.end(),
      std::vector<std::wstring>{L"/delete",std::wstring(setup),L"/f"})!=commands.end()&&
      std::find(commands.begin(),commands.end(),
      std::vector<std::wstring>{L"/delete",std::wstring(resume),L"/f"})==commands.end()&&
      std::find(plan.value().template_object_ids_expected_absent.begin(),
          plan.value().template_object_ids_expected_absent.end(),resume)!=
          plan.value().template_object_ids_expected_absent.end(),
      "Only reviewed target roles and old unbound template entries may be changed");
  check(bcd_graph_read_file(hive.path())==before,
      "Pure template planning must not edit input bytes");
  auto invalid=request;invalid.target_esp=invalid.target_windows;
  check(!build_uefi_private_template_plan(std::as_bytes(std::span(before)),invalid),
      "Target ESP may not alias Windows");
  invalid=request;invalid.target_esp.disk_guid[0]^=std::byte{1};
  check(!build_uefi_private_template_plan(std::as_bytes(std::span(before)),invalid),
      "Foreign ESP disk must refuse");
  invalid=request;invalid.new_windows_loader_guid=std::wstring(setup);
  check(!build_uefi_private_template_plan(std::as_bytes(std::span(before)),invalid),
      "Existing template GUID may not be reused");
  hive.write_element(setup,L"11000001",REG_BINARY,
      bcd_graph_native_bytes("actual-R-kind-2"));
  const auto bound=bcd_graph_read_file(hive.path());
  check(!build_uefi_private_template_plan(std::as_bytes(std::span(bound)),request),
      "A template with a bound old loader must refuse before private edits");
}
void test_uefi_private_template_bound_stage_rejects_stale_and_foreign_graph() {
  using namespace ytec::bootrepair;
  constexpr auto bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  constexpr auto settings=L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}";
  constexpr auto old=L"{7254a080-1510-4e85-ac0f-e7fb3d444736}";
  constexpr auto fresh=L"{468ccfef-ed5a-11f1-8537-8429100dcfdb}";
  TemporaryBcdHive source(false);
  source.write_object_type(bootmgr,REG_DWORD,{2U,0U,0x10U,0x10U});
  source.write_element(bootmgr,L"12000002",REG_SZ,
      bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"));
  source.write_object_type(settings,REG_DWORD,{3U,0U,0x20U,0x20U});
  source.write_object_type(old,REG_DWORD,{3U,0U,0x20U,0x10U});
  source.write_element(old,L"22000002",REG_SZ,bcd_graph_text(L"\\Windows"));
  const auto roles=uefi_rebind_request();
  const UefiPrivateTemplateRequest request{roles.target_windows,roles.target_esp,
      roles.target_windows_native_volume,roles.target_esp_native_volume,fresh};
  const auto source_bytes=bcd_graph_read_file(source.path());
  const auto plan=build_uefi_private_template_plan(
      std::as_bytes(std::span(source_bytes)),request);
  check(plan.has_value(),"Fixture must have a valid unbound BCD template");
  TemporaryBcdHive target_hive(false);
  const auto windows=bcd_graph_native_bytes("actual-R-kind-2");
  auto esp=windows;esp[32U]^=2U;
  target_hive.write_object_type(bootmgr,REG_DWORD,{2U,0U,0x10U,0x10U});
  target_hive.write_element(bootmgr,L"11000001",REG_BINARY,esp);
  target_hive.write_element(bootmgr,L"12000002",REG_SZ,
      bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"));
  target_hive.write_element(bootmgr,L"23000003",REG_SZ,bcd_graph_text(fresh));
  target_hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,
      bcd_graph_text(fresh,true));
  target_hive.write_object_type(fresh,REG_DWORD,{3U,0U,0x20U,0x10U});
  target_hive.write_element(fresh,L"11000001",REG_BINARY,windows);
  target_hive.write_element(fresh,L"21000001",REG_BINARY,windows);
  target_hive.write_element(fresh,L"12000002",REG_SZ,
      bcd_graph_text(L"\\Windows\\System32\\winload.efi"));
  target_hive.write_element(fresh,L"22000002",REG_SZ,bcd_graph_text(L"\\Windows"));
  EspBcdXmlTargetBinding target;
  target.disk_size_bytes=16ULL*1024ULL*1024ULL*1024ULL;
  target.disk_guid=roles.target_windows.disk_guid;
  target.partitions[0]={roles.target_esp.partition_guid,
      1024ULL*1024ULL,260ULL*1024ULL*1024ULL};
  target.partitions[1]={roles.target_windows.partition_guid,
      512ULL*1024ULL*1024ULL,8ULL*1024ULL*1024ULL*1024ULL};
  target.partitions[2]=target.partitions[1];
  const auto check_stage=[&](const UefiPrivateTemplatePlan& selected,
      const EspBcdXmlTargetBinding& destination){
    const auto edited=bcd_graph_read_file(target_hive.path());
    return validate_uefi_private_template_bound_stage(
        std::as_bytes(std::span(source_bytes)),
        std::as_bytes(std::span(edited)),request,selected,destination);};
  check(check_stage(plan.value(),target).has_value(),
      "Only a fresh target Windows loader and target ESP Boot Manager may pass");
  auto changed_target=target;
  changed_target.partitions[0].partition_guid[0]^=std::byte{1};
  check(!check_stage(plan.value(),changed_target),
      "A foreign ESP partition must refuse before WinRE staging");
  auto changed_plan=plan.value();
  changed_plan.command_tails[0][1]=old;
  check(!check_stage(changed_plan,target),
      "An altered command plan must not inherit template authority");
  auto foreign_windows=windows;foreign_windows[32U]^=4U;
  target_hive.write_element(fresh,L"21000001",REG_BINARY,foreign_windows);
  check(!check_stage(plan.value(),target),
      "A loader with a foreign Windows osdevice must refuse");
  target_hive.write_element(fresh,L"21000001",REG_BINARY,windows);
  target_hive.write_object_type(old,REG_DWORD,{3U,0U,0x20U,0x10U});
  check(!check_stage(plan.value(),target),
      "The old template loader must be absent from the edited BCD bytes");
}
void test_uefi_rebind_refuses_ambiguous_loader_and_foreign_target() {
  using namespace ytec::bootrepair;
  TemporaryBcdHive hive(false);write_uefi_rebind_fixture(hive);
  const auto source=bcd_graph_native_bytes("actual-R-kind-2");
  const auto call=[&](const UefiWindowsRebindRequest& request){
    const auto bytes=bcd_graph_read_file(hive.path());
    return build_uefi_windows_rebind_plan(std::as_bytes(std::span(bytes)),request);};
  auto request=uefi_rebind_request();
  auto bad=request;bad.target_windows.disk_guid[0]^=std::byte{1};
  check(!call(bad),"BCD loader must already identify the reviewed target disk");
  bad=request;bad.target_esp.disk_guid[0]^=std::byte{1};
  check(!call(bad),"Foreign ESP disk must refuse");
  bad=request;bad.target_esp=bad.target_windows;
  check(!call(bad),"Windows partition cannot also be the ESP");
  bad=request;bad.scratch_esp.partition_guid[0]^=std::byte{1};
  check(!call(bad),"Boot Manager must belong to the held scratch FAT32 disk");
  bad=request;bad.target_windows_native_volume=L"\\Device\\HarddiskVolume01";
  check(!call(bad),"Noncanonical native volume must refuse");
  hive.write_element(rebind_loader,L"21000001",REG_BINARY,
      bcd_graph_native_bytes("actual-R-kind-4"));
  check(!call(request),"Conflicting target Windows device and osdevice must refuse");
  hive.write_element(rebind_loader,L"21000001",REG_BINARY,source);
  hive.write_element(L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}",L"23000003",REG_SZ,
      bcd_graph_text(L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}"));
  check(!call(request),"Boot Manager default must identify the selected source loader");
}
void test_uefi_rebind_binds_associated_resume_only() {
  using namespace ytec::bootrepair;
  TemporaryBcdHive hive(false);write_uefi_rebind_fixture(hive,true);
  const auto request=uefi_rebind_request();
  const auto call=[&]{const auto bytes=bcd_graph_read_file(hive.path());
    return build_uefi_windows_rebind_plan(std::as_bytes(std::span(bytes)),request);};
  const auto plan=call();
  check(plan&&plan.value().resume_loader_guid==rebind_resume&&
      plan.value().command_tails.size()==7U&&
      plan.value().command_tails[2]==std::vector<std::wstring>{L"/set",rebind_resume,L"device",L"partition=\\Device\\HarddiskVolume42"}&&
      plan.value().command_tails[3]==std::vector<std::wstring>{L"/set",rebind_resume,L"filedevice",L"partition=\\Device\\HarddiskVolume42"},
      "The associated resume entry must receive both explicit target references");
  auto foreign=bcd_graph_native_bytes("actual-R-kind-4");
  hive.write_element(rebind_resume,L"11000001",REG_BINARY,foreign);
  check(!call(),"Foreign resume device must refuse");
}
void test_private_windows_path_normalization_checks_the_complete_edit() {
  using namespace ytec::bootrepair;
  TemporaryBcdHive hive(false);
  write_uefi_rebind_fixture(hive, true);
  const auto windows=uefi_rebind_request().target_windows;
  auto scratch=windows;
  scratch.partition_guid[0]^=std::byte{3};
  auto scratch_device=bcd_graph_native_bytes("actual-R-kind-2");
  scratch_device[32]^=3U;
  constexpr auto manager=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  constexpr auto tester=L"{b2721d73-1db4-4c62-bf78-c548a880142d}";
  hive.write_object_type(tester,REG_DWORD,{5U,0U,0x20U,0x10U});
  hive.write_element(manager,L"11000001",REG_BINARY,scratch_device);
  hive.write_element(manager,L"23000006",REG_SZ,bcd_graph_text(rebind_resume));
  hive.write_element(manager,L"24000010",REG_MULTI_SZ,bcd_graph_text(tester,true));
  hive.write_element(tester,L"11000001",REG_BINARY,scratch_device);
  hive.write_element(tester,L"12000002",REG_SZ,bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\memtest.efi"));
  const auto strings=[&](bool a,bool b,bool c){
    const std::wstring root=L"\\.ytec-image\\Windows", normal=L"\\Windows";
    hive.write_element(rebind_loader,L"12000002",REG_SZ,bcd_graph_text((a?normal:root)+L"\\System32\\winload.efi"));
    hive.write_element(rebind_loader,L"22000002",REG_SZ,bcd_graph_text(b?normal:root));
    hive.write_element(rebind_resume,L"12000002",REG_SZ,bcd_graph_text((c?normal:root)+L"\\System32\\winresume.efi"));
  };
  strings(false,false,false);
  const auto before=bcd_graph_read_file(hive.path());
  const auto verify=[&](const auto& left,const auto& right,const auto& w,const auto& s){
    return validate_uefi_private_boot_path_normalization(
        std::as_bytes(std::span(left)),std::as_bytes(std::span(right)),w,s).has_value();};
  strings(true,true,true);
  const auto after=bcd_graph_read_file(hive.path());
  check(verify(before,after,windows,scratch),"Three linked fields in a separate store must normalize");
  check(!verify(before,before,windows,scratch)&&!verify(after,after,windows,scratch),
        "Neither identical store proves a normalization");
  for(unsigned mask=1;mask<7;++mask){
    strings((mask&1)!=0,(mask&2)!=0,(mask&4)!=0);
    const auto mixed=bcd_graph_read_file(hive.path());
    check(!verify(mixed,after,windows,scratch)&&!verify(before,mixed,windows,scratch),
          "A mixed root on either side must refuse");
  }
  check(!verify(before,after,scratch,windows)&&!verify(before,after,windows,windows),
        "Scratch and Windows cannot be swapped or aliased");
  auto foreign=windows;foreign.disk_guid[0]^=std::byte{1};
  check(!verify(before,after,foreign,scratch),"A foreign disk cannot supply Windows");
  strings(true,true,true);
  hive.write_element(rebind_loader,L"12000004",REG_SZ,bcd_graph_text(L"Other description"));
  check(!verify(before,bcd_graph_read_file(hive.path()),windows,scratch),
        "Changing an otherwise unrelated BCD element must refuse");
  strings(false,false,false);
  hive.write_element(manager,L"23000006",REG_SZ,bcd_graph_text(rebind_loader));
  const auto mislinked=bcd_graph_read_file(hive.path());
  strings(true,true,true);
  check(!verify(mislinked,bcd_graph_read_file(hive.path()),windows,scratch),
        "Both images must reference the reviewed resume application");
  hive.write_element(manager,L"23000006",REG_SZ,bcd_graph_text(rebind_resume));
  hive.write_element(rebind_loader,L"12000004",REG_BINARY,{1U,2U});
  const auto malformed=bcd_graph_read_file(hive.path());
  strings(false,false,false);
  check(!verify(bcd_graph_read_file(hive.path()),malformed,windows,scratch),
        "Matching malformed element encodings must not pass the known profile");
  hive.write_element(rebind_loader,L"12000004",REG_SZ,bcd_graph_text(L"Windows"));
  strings(true,true,true);
  hive.write_object_type(L"{11111111-1111-1111-1111-111111111111}",REG_DWORD,{3U,0U,0x20U,0x20U});
  const auto unknown=bcd_graph_read_file(hive.path());
  strings(false,false,false);
  check(!verify(bcd_graph_read_file(hive.path()),unknown,windows,scratch),
        "Matching extra objects of unknown identity cannot gain admission");
}

void test_uefi_target_recovery_scratch_plan_binds_three_roles() {
  using namespace ytec::bootrepair;
  TemporaryBcdHive hive(false);write_uefi_rebind_fixture(hive,true);
  const auto base=uefi_rebind_request();
  auto recovery=base.target_windows;
  recovery.partition_guid[0]^=std::byte{3};
  auto recovery_device=bcd_graph_native_bytes("actual-R-kind-2");
  recovery_device[32U]^=3U;
  const std::wstring bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  const std::wstring memdiag=L"{b2721d73-1db4-4c62-bf78-c548a880142d}";
  hive.write_element(bootmgr,L"11000001",REG_BINARY,recovery_device);
  hive.write_object_type(memdiag,REG_DWORD,{5U,0U,0x20U,0x10U});
  hive.write_element(memdiag,L"11000001",REG_BINARY,recovery_device);
  hive.write_element(memdiag,L"12000002",REG_SZ,
      bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\memtest.efi"));
  const UefiTargetRecoveryScratchRequest request{
      recovery,base.target_windows,base.target_esp,
      L"\\Device\\HarddiskVolume41",L"\\Device\\HarddiskVolume42",
      L"\\Device\\HarddiskVolume43"};
  const auto before=bcd_graph_read_file(hive.path());
  const auto call=[&](const UefiTargetRecoveryScratchRequest& roles){
    const auto bytes=bcd_graph_read_file(hive.path());
    return build_uefi_target_recovery_scratch_plan(std::as_bytes(std::span(bytes)),roles);};
  const auto plan=call(request);
  check(plan&&plan.value().windows_loader_guid==rebind_loader&&
      plan.value().resume_loader_guid==rebind_resume&&
      plan.value().command_tails==std::vector<std::vector<std::wstring>>{
          {L"/set",L"{bootmgr}",L"device",L"partition=\\Device\\HarddiskVolume43"},
          {L"/set",L"{memdiag}",L"device",L"partition=\\Device\\HarddiskVolume43"},
          {L"/displayorder",rebind_loader},{L"/default",rebind_loader}},
      "One target recovery scratch must rebind only the two ESP applications");
  check(bcd_graph_read_file(hive.path())==before,"Pure planning must not edit scratch BCD");
  WinReBcdStagePlan stage;
  stage.binding.windows_loader_guid=plan.value().windows_loader_guid;
  stage.binding.windows_partition=request.target_windows;
  stage.binding.recovery_partition=request.target_recovery;
  stage.binding.firmware=BcdBootFirmware::uefi;
  stage.system_partition=request.target_esp;
  stage.resume_loader_guid=plan.value().resume_loader_guid;
  EspBcdXmlTargetBinding target;
  target.disk_size_bytes=16ULL*1024ULL*1024ULL*1024ULL;
  target.disk_guid=request.target_windows.disk_guid;
  target.partitions[0]={request.target_esp.partition_guid,
      1024ULL*1024ULL,260ULL*1024ULL*1024ULL};
  target.partitions[1]={request.target_windows.partition_guid,
      512ULL*1024ULL*1024ULL,8ULL*1024ULL*1024ULL*1024ULL};
  target.partitions[2]={request.target_recovery.partition_guid,
      9ULL*1024ULL*1024ULL*1024ULL,1024ULL*1024ULL*1024ULL};
  const auto handoff=[&](const UefiTargetRecoveryScratchPlan& candidate,
                         const WinReBcdStagePlan& recovery_stage,
                         const EspBcdXmlTargetBinding& reviewed){
    return validate_uefi_target_recovery_stage_handoff(
        std::as_bytes(std::span(before)),request,candidate,recovery_stage,reviewed);};
  check(handoff(plan.value(),stage,target).has_value(),
      "Recovery scratch, WinRE plan and distinct target GPT roles must agree");
  auto foreign_stage=stage;
  foreign_stage.binding.recovery_partition=request.target_windows;
  check(!handoff(plan.value(),foreign_stage,target),
      "WinRE may not substitute the target Windows partition for Recovery");
  auto altered_plan=plan.value();
  altered_plan.command_tails[1].back()=L"partition=\\Device\\HarddiskVolume99";
  check(!handoff(altered_plan,stage,target),
      "An edited Recovery scratch command cannot inherit the planner authority");
  auto foreign_target=target;
  foreign_target.partitions[2].offset_bytes=target.partitions[1].offset_bytes;
  check(!handoff(plan.value(),stage,foreign_target),
      "Overlapping Recovery and Windows extents must refuse");
  auto bad=request;bad.target_esp=bad.target_recovery;
  check(!call(bad),"Target ESP may not alias recovery scratch");
  bad=request;bad.target_recovery=bad.target_windows;
  check(!call(bad),"Recovery scratch may not alias Windows");
  bad=request;bad.target_recovery.disk_guid[0]^=std::byte{1};
  check(!call(bad),"Recovery scratch may not be on another disk");
  bad=request;bad.target_recovery_native_volume=L"\\Device\\HarddiskVolume43";
  check(!call(bad),"Recovery and ESP native names may not alias");
  auto foreign=recovery_device;foreign[32U]^=4U;
  hive.write_element(memdiag,L"11000001",REG_BINARY,foreign);
  check(!call(request),"Memory Tester may not retain an unreviewed device");
  hive.write_element(memdiag,L"11000001",REG_BINARY,recovery_device);
  hive.write_element(memdiag,L"12000002",REG_SZ,
      bcd_graph_text(L"\\EFI\\Other\\memtest.efi"));
  check(!call(request),"Memory Tester may not use an unreviewed EFI path");
  hive.write_element(memdiag,L"12000002",REG_SZ,
      bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\memtest.efi"));
  hive.write_object_type(memdiag,REG_DWORD,{3U,0U,0x20U,0x10U});
  check(!call(request),"Memory Tester may not masquerade as a Windows loader");
}
void test_uefi_cloned_source_rebind_requires_same_verified_winre_graph() {
  using namespace ytec::bootrepair;
  auto binding=bcd_graph_binding();binding.firmware=BcdBootFirmware::uefi;
  binding.ramdisk_options_guid=L"{7b665500-1234-4567-89ab-000000000099}";
  const auto source_windows=uefi_rebind_request().target_windows;
  auto source_recovery=source_windows;source_recovery.partition_guid[0]^=std::byte{4};
  auto source_esp=source_windows;source_esp.partition_guid[0]^=std::byte{2};
  binding.windows_partition=source_windows;binding.recovery_partition=source_recovery;
  auto elements=bcd_graph_elements(binding);
  auto windows=bcd_graph_native_bytes("actual-R-kind-2");
  auto recovery=bcd_graph_native_bytes("actual-R-kind-4");
  recovery[84U]^=4U;
  auto recovery_plain=windows;recovery_plain[32U]^=4U;
  for(auto index:{0U,1U})elements[index].bytes=windows;
  for(auto index:{6U,7U})elements[index].bytes=recovery;
  elements[11].bytes=recovery_plain;
  for(auto index:{2U,8U})elements[index].bytes=bcd_graph_text(L"\\Windows\\System32\\winload.efi");
  TemporaryBcdHive hive(false);write_bcd_graph(hive,elements,binding);
  constexpr auto bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  hive.write_object_type(bootmgr,REG_DWORD,{2U,0U,0x10U,0x10U});
  auto esp_device=windows;esp_device[32U]^=2U;
  hive.write_element(bootmgr,L"11000001",REG_BINARY,esp_device);
  hive.write_element(bootmgr,L"12000002",REG_SZ,bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"));
  hive.write_element(bootmgr,L"23000003",REG_SZ,bcd_graph_text(binding.windows_loader_guid));
  hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,bcd_graph_text(binding.windows_loader_guid,true));
  const auto before=bcd_graph_read_file(hive.path());
  auto target_windows=source_windows;target_windows.disk_guid[0]^=std::byte{1};
  target_windows.partition_guid[0]^=std::byte{1};
  auto target_esp=target_windows;target_esp.partition_guid[0]^=std::byte{2};
  const UefiClonedSourceRebindRequest good{
      {binding.recovery_loader_guid,source_windows,source_recovery,BcdBootFirmware::uefi,
          L"\\Recovery\\WindowsRE"},source_esp,target_windows,target_esp,
      L"\\Device\\HarddiskVolume42",L"\\Device\\HarddiskVolume43"};
  check(inspect_enabled_source_winre_bcd(std::as_bytes(std::span(before)),good.source_winre).has_value(),
      "The fixture must contain one independently verified source WinRE graph");
  const auto call=[&](const UefiClonedSourceRebindRequest& request){
    return build_uefi_cloned_source_rebind_plan(std::as_bytes(std::span(before)),request);};
  const auto plan=call(good);
  check(plan&&plan.value().windows_loader_guid==binding.windows_loader_guid&&
      plan.value().command_tails.size()==5U&&
      plan.value().command_tails[0]==std::vector<std::wstring>{L"/set",binding.windows_loader_guid,
          L"device",L"partition=\\Device\\HarddiskVolume42"},
      "The same verified source graph must produce only reviewed target references");
  const auto inspected=inspect_uefi_cloned_source_boot_graph(
      std::as_bytes(std::span(before)),good.source_winre,source_esp);
  check(inspected&&inspected.value().windows_loader_guid==binding.windows_loader_guid&&
      !inspected.value().normalize_bootmgr_path,
      "Owned source BCD must expose the checked boot graph without invented target roles");
  auto foreign_esp=source_esp;foreign_esp.partition_guid[0]^=std::byte{8};
  check(!inspect_uefi_cloned_source_boot_graph(
      std::as_bytes(std::span(before)),good.source_winre,foreign_esp),
      "A foreign source ESP must be rejected before target planning");
  auto foreign_registration=good.source_winre;
  foreign_registration.recovery_loader_guid=L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  check(!inspect_uefi_cloned_source_boot_graph(
      std::as_bytes(std::span(before)),foreign_registration,source_esp),
      "The source boot graph must share the XML registered WinRE loader");
  auto windows_hosted=binding;
  windows_hosted.recovery_partition=source_windows;
  auto hosted_elements=bcd_graph_elements(windows_hosted);
  for(auto index:{0U,1U,11U})hosted_elements[index].bytes=windows;
  for(auto index:{6U,7U})hosted_elements[index].bytes=bcd_graph_native_bytes("actual-R-kind-4");
  for(auto index:{2U,8U})hosted_elements[index].bytes=
      bcd_graph_text(L"\\Windows\\System32\\winload.efi");
  TemporaryBcdHive hosted_hive(false);
  write_bcd_graph(hosted_hive,hosted_elements,windows_hosted);
  hosted_hive.write_object_type(bootmgr,REG_DWORD,{2U,0U,0x10U,0x10U});
  hosted_hive.write_element(bootmgr,L"11000001",REG_BINARY,esp_device);
  hosted_hive.write_element(bootmgr,L"12000002",REG_SZ,
      bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"));
  hosted_hive.write_element(bootmgr,L"23000003",REG_SZ,
      bcd_graph_text(windows_hosted.windows_loader_guid));
  hosted_hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,
      bcd_graph_text(windows_hosted.windows_loader_guid,true));
  auto hosted_request=good.source_winre;
  hosted_request.recovery_partition=source_windows;
  const auto hosted_bytes=bcd_graph_read_file(hosted_hive.path());
  check(inspect_uefi_cloned_source_boot_graph(
      std::as_bytes(std::span(hosted_bytes)),hosted_request,source_esp).has_value(),
      "A Windows-hosted recovery image with distinct ESP must remain supported");
  auto bad=good;bad.source_winre.recovery_loader_guid=L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  check(!call(bad),"A different XML registration GUID must refuse the same BCD bytes");
  bad=good;bad.source_esp=source_recovery;
  check(!call(bad),"The recovery partition cannot impersonate the source ESP");
  bad=good;bad.source_esp.partition_guid[0]^=std::byte{8};
  check(!call(bad),"Boot Manager must identify the reviewed source ESP");
  bad=good;bad.target_windows.disk_guid=source_windows.disk_guid;
  check(!call(bad),"The destination must be a separate GPT disk");
  bad=good;bad.target_esp.disk_guid[0]^=std::byte{8};
  check(!call(bad),"The target ESP must belong to the target Windows disk");
  check(bcd_graph_read_file(hive.path())==before,"Planning may not edit the source BCD");
  auto padded=bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
  padded.insert(padded.end(),2U,0U);
  hive.write_element(bootmgr,L"12000002",REG_SZ,padded);
  auto padded_bytes=bcd_graph_read_file(hive.path());
  const auto normalized=build_uefi_cloned_source_rebind_plan(
      std::as_bytes(std::span(padded_bytes)),good);
  check(normalized&&normalized.value().command_tails.size()==6U&&
      normalized.value().command_tails[2]==std::vector<std::wstring>{
          L"/set",L"{bootmgr}",L"path",L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"},
      "One observed extra source path terminator must be normalized on the private stage");
  const auto padded_profile=inspect_uefi_cloned_source_boot_graph(
      std::as_bytes(std::span(padded_bytes)),good.source_winre,source_esp);
  check(padded_profile&&padded_profile.value().normalize_bootmgr_path,
      "The source preflight must preserve the one-extra-terminator normalization decision");
  padded.insert(padded.end(),2U,0U);
  hive.write_element(bootmgr,L"12000002",REG_SZ,padded);
  padded_bytes=bcd_graph_read_file(hive.path());
  check(!build_uefi_cloned_source_rebind_plan(std::as_bytes(std::span(padded_bytes)),good),
      "More than one extra source path terminator must refuse");
}
void test_bcd_stage_plan_refuses_corrupt_snapshots_and_invalid_expectations() {
  const auto b=bcd_graph_binding();TemporaryBcdHive hive(false);write_bcd_stage_fixture(hive,bcd_graph_elements(b),b);const auto good=bcd_stage_request();
  const auto bytes=bcd_graph_read_file(hive.path());auto corrupt=bytes;corrupt[8]^=1;
  check(!ytec::bootrepair::build_winre_bcd_stage_plan(std::as_bytes(std::span(corrupt)),good),"Dirty BCD must never produce mutating arguments");
  for(const auto size:{0U,4095U,16U*1024U*1024U+1U}){std::vector<std::byte> input(size);check(!ytec::bootrepair::build_winre_bcd_stage_plan(input,good),"Planning must retain the strict snapshot size bounds");}
  std::vector<ytec::bootrepair::WinReBcdStageRequest> bad(6U,good);
  bad[0].new_recovery_guid=L"{00000000-0000-0000-0000-000000000000}";
  bad[1].new_options_guid=L"{not-an-explicit-guid}";bad[2].recovery_directory=L"\\Recovery\\..\\WindowsRE";
  bad[3].firmware=static_cast<ytec::bootrepair::BcdBootFirmware>(255U);
  bad[4].windows_native_volume=bad[4].recovery_native_volume;
  std::get<ytec::bootrepair::BcdMbrPartitionReference>(bad[5].windows_partition).offset=0U;
  for(const auto& request:bad)check(!bcd_stage_plan_from_fixture(hive,request),"Invalid identities/firmware/directory/native association must produce no commands");
}

BcdGraphElements prepared_bcd_policy_elements(const ytec::bootrepair::WinReBcdBinding& b) {
  return {{b.windows_loader_guid,L"26000022",REG_BINARY,{0U}},
    {b.recovery_loader_guid,L"14000006",REG_MULTI_SZ,bcd_graph_text(L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}",true)},
    {b.recovery_loader_guid,L"25000020",REG_BINARY,std::vector<BYTE>(8U)},
    {b.recovery_loader_guid,L"15000065",REG_BINARY,{3U,0U,0U,0U,0U,0U,0U,0U}},
    {b.recovery_loader_guid,L"46000010",REG_BINARY,{1U}}};
}
void test_prepared_bcd_stage_requires_all_generated_policy_fields() {
  using namespace ytec::bootrepair;const auto b=bcd_graph_binding();WinReBcdStagePlan plan;plan.binding=b;
  TemporaryBcdHive hive(false);write_bcd_stage_fixture(hive,bcd_graph_elements(b),b);
  const auto policy=prepared_bcd_policy_elements(b);for(const auto& e:policy)hive.write_element(e.object,e.id,e.type,e.bytes);
  const auto validate=[&]{const auto raw=bcd_graph_read_file(hive.path());return validate_prepared_winre_bcd_stage(std::as_bytes(std::span(raw)),plan);};
  check(validate().has_value(),"Prepared profile must read back explicit non-PE, inherit, NX, recovery message and custom flag");
  for(const auto& e:policy){auto bad=e;bad.bytes[0]^=1U;hive.write_element(bad.object,bad.id,bad.type,bad.bytes);check(!validate(),"No generated policy mismatch may be hidden by a valid basic subgraph");
    hive.write_element(e.object,e.id,REG_DWORD,e.bytes);check(!validate(),"Each generated policy field must have its exact native registry type");hive.write_element(e.object,e.id,e.type,e.bytes);}
}
void test_prepared_bcd_stage_requires_resume_association_and_both_recovery_edges() {
  using namespace ytec::bootrepair;const auto b=bcd_graph_binding();WinReBcdStagePlan plan;plan.binding=b;plan.resume_loader_guid=bcd_stage_resume_id;
  TemporaryBcdHive hive(false);write_bcd_stage_fixture(hive,bcd_graph_elements(b),b);for(const auto& e:prepared_bcd_policy_elements(b))hive.write_element(e.object,e.id,e.type,e.bytes);
  hive.write_object_type(bcd_stage_resume_id,REG_DWORD,{4U,0U,0x20U,0x10U});
  auto resume=bcd_stage_resume_elements();resume.push_back({bcd_stage_resume_id,L"14000008",REG_MULTI_SZ,bcd_graph_text(b.recovery_loader_guid,true)});resume.push_back({bcd_stage_resume_id,L"16000009",REG_BINARY,{1U}});
  for(const auto& e:resume)hive.write_element(e.object,e.id,e.type,e.bytes);
  const auto validate=[&]{const auto raw=bcd_graph_read_file(hive.path());return validate_prepared_winre_bcd_stage(std::as_bytes(std::span(raw)),plan);};
  check(validate().has_value(),"Prepared profile must retain exact normal/resume association and bind the resume recovery pair");
  for(const auto& e:resume){auto bad=e;bad.bytes[0]^=1U;hive.write_element(bad.object,bad.id,bad.type,bad.bytes);check(!validate(),"Every resume association/profile/recovery edge must be read back");hive.write_element(e.object,e.id,e.type,e.bytes);}
  plan.resume_loader_guid.reset();check(!validate(),"An unexpected resume association must not silently become no-resume acceptance");
}

void test_prepared_stage_requires_filedevice_after_normalization() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();WinReBcdStagePlan plan;plan.binding=binding;plan.resume_loader_guid=bcd_stage_resume_id;
  TemporaryBcdHive hive(false);write_bcd_stage_fixture(hive,bcd_graph_elements(binding),binding);
  for(const auto& e:prepared_bcd_policy_elements(binding))hive.write_element(e.object,e.id,e.type,e.bytes);
  hive.write_object_type(bcd_stage_resume_id,REG_DWORD,{4U,0U,0x20U,0x10U});
  auto resume=bcd_stage_resume_elements();
  resume.push_back({bcd_stage_resume_id,L"14000008",REG_MULTI_SZ,bcd_graph_text(binding.recovery_loader_guid,true)});
  resume.push_back({bcd_stage_resume_id,L"16000009",REG_BINARY,{1U}});
  for(const auto& e:resume)if(e.object!=bcd_stage_resume_id||e.id!=L"21000001")hive.write_element(e.object,e.id,e.type,e.bytes);
  const auto validate=[&]{const auto snapshot=bcd_graph_read_file(hive.path());return validate_prepared_winre_bcd_stage(std::as_bytes(std::span(snapshot)),plan);};
  check(!validate(),"A prepared stage may not leave the fresh resume filedevice implicit");
  const auto& filedevice=resume[2];hive.write_element(filedevice.object,filedevice.id,filedevice.type,filedevice.bytes);
  check(validate().has_value(),"Adding only the independently bound filedevice must complete the otherwise verified stage");
}

void test_prepared_uefi_stage_requires_boot_manager_default_and_path() {
  using namespace ytec::bootrepair;
  auto binding=bcd_graph_binding();binding.firmware=BcdBootFirmware::uefi;
  binding.ramdisk_options_guid=L"{7b665500-1234-4567-89ab-000000000099}";
  const BcdGptPartitionReference gpt{
    {std::byte{0x88},std::byte{0xc0},std::byte{0xf4},std::byte{0x29},std::byte{0x07},std::byte{0xac},std::byte{0x9f},std::byte{0x49},std::byte{0xa2},std::byte{0x3d},std::byte{0x4d},std::byte{0x18},std::byte{0xeb},std::byte{0xeb},std::byte{0x79},std::byte{0xaa}},
    {std::byte{0x87},std::byte{0xc4},std::byte{0x99},std::byte{0xa2},std::byte{0x98},std::byte{0xc5},std::byte{0x8a},std::byte{0x4e},std::byte{0x92},std::byte{0x34},std::byte{0x1f},std::byte{0xe7},std::byte{0x3b},std::byte{0x07},std::byte{0x74},std::byte{0x73}}};
  binding.windows_partition=gpt;binding.recovery_partition=gpt;
  auto elements=bcd_graph_elements(binding);const auto plain=bcd_graph_native_bytes("actual-R-kind-2");
  const auto ram=bcd_graph_native_bytes("actual-R-kind-4");
  for(auto index:{0U,1U,11U})elements[index].bytes=plain;
  for(auto index:{6U,7U})elements[index].bytes=ram;
  for(auto index:{2U,8U})elements[index].bytes=bcd_graph_text(L"\\Windows\\System32\\winload.efi");
  WinReBcdStagePlan plan;plan.binding=binding;
  auto system=gpt;system.partition_guid[0]^=std::byte{1};plan.system_partition=system;
  TemporaryBcdHive hive(false);write_bcd_stage_fixture(hive,elements,binding);
  for(const auto& e:prepared_bcd_policy_elements(binding))hive.write_element(e.object,e.id,e.type,e.bytes);
  const std::wstring bootmgr=L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
  hive.write_object_type(bootmgr,REG_DWORD,{2U,0U,0x10U,0x10U});
  auto system_device=plain;system_device[32U]^=1U;
  hive.write_element(bootmgr,L"11000001",REG_BINARY,system_device);
  hive.write_element(bootmgr,L"12000002",REG_SZ,bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"));
  hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,bcd_graph_text(binding.windows_loader_guid,true));
  hive.write_element(bootmgr,L"23000003",REG_SZ,bcd_graph_text(binding.windows_loader_guid));
  const auto validate=[&]{const auto bytes=bcd_graph_read_file(hive.path());
    return validate_prepared_winre_bcd_stage(std::as_bytes(std::span(bytes)),plan);};
  check(validate().has_value(),"A coherent UEFI Boot Manager default must pass the prepared stage");
  EspBcdXmlTargetBinding target;
  target.disk_guid=gpt.disk_guid;
  target.disk_size_bytes=16ULL*1024ULL*1024ULL*1024ULL;
  target.partitions[0].partition_guid=system.partition_guid;
  target.partitions[1].partition_guid=gpt.partition_guid;
  target.partitions[2].partition_guid=gpt.partition_guid;
  target.partitions[0].offset_bytes=1024ULL*1024ULL;
  target.partitions[0].length_bytes=260ULL*1024ULL*1024ULL;
  target.partitions[1].offset_bytes=512ULL*1024ULL*1024ULL;
  target.partitions[1].length_bytes=8ULL*1024ULL*1024ULL*1024ULL;
  target.partitions[2]=target.partitions[1];
  const auto target_bound=[&](const EspBcdXmlTargetBinding& candidate,
      const WinReBcdStagePlan& candidate_plan){
    const auto bytes=bcd_graph_read_file(hive.path());
    return validate_prepared_uefi_bcd_target_binding(
        std::as_bytes(std::span(bytes)),candidate_plan,candidate);};
  check(target_bound(target,plan).has_value(),
      "A prepared UEFI graph must bind the independently reviewed GPT target");
  const std::string prepared_xml=
      "<WindowsRE version='2.0'><WinreBCD id='{8c984e33-4795-44cd-80ed-48b4424a416b}'/>"
      "<WinreLocation path='\\Recovery\\WindowsRE' id='0' offset='536870912' "
      "guid='{29f4c088-ac07-499f-a23d-4d18ebeb79aa}'/>"
      "<InstallState state='1'/></WindowsRE>";
  const auto pair_bound=[&](const std::string& xml,const EspBcdXmlTargetBinding& candidate){
    const auto bytes=bcd_graph_read_file(hive.path());
    return validate_prepared_uefi_bcd_xml_target_binding(
        std::as_bytes(std::span(bytes)),std::as_bytes(std::span(xml)),plan,candidate);};
  check(pair_bound(prepared_xml,target).has_value(),
      "One prepared BCD and Enabled XML registration must bind the same target GPT");
  CloneSourceWinReSnapshotContent same_set;
  same_set.snapshot_set_id=L"{da5c0011-1111-4111-8111-111111111111}";
  std::array<WinReMetadataFile,3> copied_inputs{};
  for(std::size_t i=0;i<copied_inputs.size();++i){
    same_set.files[i].length=i==0U?prepared_xml.size():4096U+i;
    same_set.files[i].sha256[0]=std::byte{static_cast<unsigned char>(i+1U)};
    copied_inputs[i].identity.length=same_set.files[i].length;
    copied_inputs[i].sha256=same_set.files[i].sha256;
  }
  // SHA-256 of the exact UTF-8 XML fixture above, without a trailing newline.
  constexpr std::array<unsigned char,32> xml_hash{
      0x51,0x99,0x3d,0x6a,0x55,0x5f,0xcc,0x77,0x2c,0x59,0x1d,0xbe,0xd9,0xe9,0xf0,0x66,
      0x54,0x29,0x73,0x10,0x20,0x57,0xcc,0x54,0x83,0x69,0x7d,0x8f,0xf0,0xee,0x7e,0xda};
  std::transform(xml_hash.begin(),xml_hash.end(),same_set.files[0].sha256.begin(),
      [](unsigned char value){return std::byte{value};});
  copied_inputs[0].sha256=same_set.files[0].sha256;
  const auto bcd_bytes=bcd_graph_read_file(hive.path());
  const auto prepare_pair=[&](const CloneSourceWinReSnapshotContent& source,
      std::wstring_view active_set,const std::array<WinReMetadataFile,3>& inputs,
      std::string_view target_xml,const EspBcdXmlTargetBinding& reviewed){
    return prepare_uefi_bcd_xml_same_snapshot(
        std::as_bytes(std::span(bcd_bytes)),plan,reviewed,source,active_set,
        std::as_bytes(std::span(prepared_xml)),
        std::as_bytes(std::span(target_xml)),inputs);
  };
  auto coherent=prepare_pair(same_set,same_set.snapshot_set_id,copied_inputs,
      prepared_xml,target);
  check(coherent&&validate_prepared_uefi_bcd_xml_target_binding(
      std::as_bytes(std::span(bcd_bytes)),coherent.value(),plan,target),
      "Same-set copied XML/WIM/SDI and prepared BCD must yield one target registration");
  check(!prepare_pair(same_set,L"{da5c0012-1111-4111-8111-111111111111}",
      copied_inputs,prepared_xml,target),"Foreign VSS set must refuse");
  auto foreign_inputs=copied_inputs;
  foreign_inputs[1].sha256[0]^=std::byte{1};
  check(!prepare_pair(same_set,same_set.snapshot_set_id,foreign_inputs,
      prepared_xml,target),"Foreign WIM content must refuse");
  auto changed_xml=prepared_xml;changed_xml.push_back(' ');
  check(!prepare_pair(same_set,same_set.snapshot_set_id,copied_inputs,
      changed_xml,target),"Changed target XML must refuse");
  auto replaced_xml=prepared_xml;
  replaced_xml.replace(replaced_xml.find("version='2.0'"),13U,"version=\"2.0\"");
  check(replaced_xml.size()==prepared_xml.size()&&pair_bound(replaced_xml,target),
      "Replacement XML is structurally valid and has the original length");
  check(!prepare_uefi_bcd_xml_same_snapshot(
      std::as_bytes(std::span(bcd_bytes)),plan,target,same_set,same_set.snapshot_set_id,
      std::as_bytes(std::span(replaced_xml)),std::as_bytes(std::span(replaced_xml)),
      copied_inputs),"Equal XML buffers must still match the held snapshot digest");
  auto foreign_pair_target=target;foreign_pair_target.disk_guid[0]^=std::byte{1};
  check(!prepare_pair(same_set,same_set.snapshot_set_id,copied_inputs,
      prepared_xml,foreign_pair_target),"Foreign GPT target must refuse");
  auto foreign_xml=prepared_xml;
  foreign_xml.replace(foreign_xml.find("8c984e33"),8U,"8c984e34");
  check(!pair_bound(foreign_xml,target),"A foreign registered BCD loader must refuse");
  foreign_xml=prepared_xml;
  foreign_xml.replace(foreign_xml.find("29f4c088"),8U,"29f4c089");
  check(!pair_bound(foreign_xml,target),"XML must identify the reviewed target disk GUID");
  foreign_xml=prepared_xml;
  foreign_xml.replace(foreign_xml.find("536870912"),9U,"536871424");
  check(!pair_bound(foreign_xml,target),"XML must identify the reviewed recovery extent");
  foreign_xml=prepared_xml;
  foreign_xml.replace(foreign_xml.find("state='1'"),9U,"state='0'");
  check(!pair_bound(foreign_xml,target),"A disabled XML registration cannot pass Enabled readback");
  auto wrong_target=target;
  wrong_target.disk_guid[0]^=std::byte{1};
  check(!target_bound(wrong_target,plan),"A foreign target disk must refuse");
  wrong_target=target;
  wrong_target.partitions[0].partition_guid[0]^=std::byte{1};
  check(!target_bound(wrong_target,plan),"A foreign target ESP must refuse");
  wrong_target=target;
  wrong_target.partitions[1].partition_guid[0]^=std::byte{1};
  check(!target_bound(wrong_target,plan),"A foreign target Windows volume must refuse");
  wrong_target=target;
  wrong_target.partitions[2].partition_guid[0]^=std::byte{1};
  check(!target_bound(wrong_target,plan),"A foreign target recovery volume must refuse");
  wrong_target=target;
  wrong_target.partitions[0].length_bytes=0U;
  check(!target_bound(wrong_target,plan),"An ESP with no reviewed extent must refuse");
  wrong_target=target;
  wrong_target.partitions[0].length_bytes=target.partitions[1].offset_bytes;
  check(!target_bound(wrong_target,plan),"Overlapping ESP and Windows extents must refuse");
  wrong_target=target;
  wrong_target.partitions[2].offset_bytes+=512U;
  check(!target_bound(wrong_target,plan),"One recovery GUID cannot identify two extents");
  auto missing_esp=plan;
  missing_esp.system_partition.reset();
  check(!target_bound(target,missing_esp),"A UEFI graph without an ESP must refuse");
  auto foreign_plan=plan;
  std::get<BcdGptPartitionReference>(*foreign_plan.system_partition).disk_guid[0]^=std::byte{1};
  auto foreign_device=system_device;foreign_device[56U]^=1U;
  hive.write_element(bootmgr,L"11000001",REG_BINARY,foreign_device);
  {const auto bytes=bcd_graph_read_file(hive.path());
    check(!validate_prepared_winre_bcd_stage(std::as_bytes(std::span(bytes)),foreign_plan),
        "A self-consistent foreign ESP must not validate against the Windows disk");}
  hive.write_element(bootmgr,L"11000001",REG_BINARY,system_device);
  auto aliased_plan=plan;aliased_plan.system_partition=binding.windows_partition;
  hive.write_element(bootmgr,L"11000001",REG_BINARY,plain);
  {const auto bytes=bcd_graph_read_file(hive.path());
    check(!validate_prepared_winre_bcd_stage(std::as_bytes(std::span(bytes)),aliased_plan),
        "A plan may not call the Windows partition an ESP");}
  hive.write_element(bootmgr,L"11000001",REG_BINARY,system_device);
  hive.write_element(bootmgr,L"11000001",REG_BINARY,plain);
  check(!validate(),"Boot Manager may not resolve to the Windows partition");
  hive.write_element(bootmgr,L"11000001",REG_BINARY,system_device);
  hive.write_element(bootmgr,L"11000001",REG_BINARY,bcd_graph_native_bytes("actual-R-kind-4"));
  check(!validate(),"A foreign Boot Manager device must not authorize a cloned ESP");
  hive.write_element(bootmgr,L"11000001",REG_BINARY,system_device);
  const auto foreign=L"{aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee}";
  hive.write_element(bootmgr,L"23000003",REG_SZ,bcd_graph_text(foreign));
  check(!validate(),"A foreign Boot Manager default must not authorize the cloned Windows loader");
  hive.write_element(bootmgr,L"23000003",REG_SZ,bcd_graph_text(binding.windows_loader_guid));
  hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,bcd_graph_text(foreign,true));
  check(!validate(),"A foreign first display entry must not select the cloned Windows loader");
  hive.write_element(bootmgr,L"24000001",REG_SZ,bcd_graph_text(binding.windows_loader_guid));
  check(!validate(),"Display order must have the native object-list registry type");
  auto extra=bcd_graph_text(binding.windows_loader_guid,true);
  const auto foreign_entry=bcd_graph_text(foreign,true);
  extra.resize(extra.size()-2U);
  extra.insert(extra.end(),foreign_entry.begin(),foreign_entry.end());
  hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,extra);
  check(!validate(),"A foreign display entry must not remain in the owned stage");
  hive.write_element(bootmgr,L"24000001",REG_MULTI_SZ,bcd_graph_text(binding.windows_loader_guid,true));
  hive.write_element(bootmgr,L"12000002",REG_SZ,bcd_graph_text(L"\\EFI\\Other\\bootmgfw.efi"));
  check(!validate(),"A different UEFI Boot Manager path must be refused");
  hive.write_element(bootmgr,L"12000002",REG_SZ,bcd_graph_text(L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"));
  hive.write_object_type(bootmgr,REG_DWORD,{3U,0U,0x20U,0x10U});
  check(!validate(),"A loader object must not impersonate the Boot Manager role");

  // Switch only the two ramdisk parents and SDI device to a dedicated
  // target partition. Source XML still names the original offset.
  hive.write_object_type(bootmgr,REG_DWORD,{2U,0U,0x10U,0x10U});
  auto recovery=gpt;
  recovery.partition_guid[0]^=std::byte{4};
  auto dedicated=target;
  dedicated.partitions[2]={recovery.partition_guid,10ULL<<30U,1ULL<<30U};
  auto dedicated_plan=plan;
  dedicated_plan.binding.recovery_partition=recovery;
  auto recovery_ram=ram;
  recovery_ram[84U]^=4U;
  for(auto index:{6U,7U})
    hive.write_element(elements[index].object,elements[index].id,REG_BINARY,recovery_ram);
  auto recovery_device=plain;
  recovery_device[32U]^=4U;
  hive.write_element(elements[11].object,elements[11].id,REG_BINARY,recovery_device);
  const auto dual_bcd=bcd_graph_read_file(hive.path());
  const auto graph=std::as_bytes(std::span(dual_bcd));
  check(validate_prepared_uefi_bcd_target_binding(graph,dedicated_plan,dedicated).has_value(),
      "Dual XML fixture requires a coherent three-partition target BCD");
  std::string recovery_text=prepared_xml;
  recovery_text.insert(recovery_text.find("</WindowsRE>"),"<RecoveryOptions marker='recovery-only'/>");
  const auto recovery_bytes=std::as_bytes(std::span(recovery_text));
  CloneSourceRecoveryXml recovery_source;
  recovery_source.bytes.assign(recovery_bytes.begin(),recovery_bytes.end());
  recovery_source.file.identity.length=recovery_text.size();
  constexpr std::array<unsigned char,32> recovery_digest{
      0x0a,0x05,0xd2,0xc6,0xbf,0xb5,0xb5,0x54,0x51,0xc7,0x32,0x2f,0x52,0xf5,0x7f,0x8a,
      0x1b,0xf2,0x6c,0x65,0x53,0x70,0x51,0x77,0x5d,0xfd,0xe8,0xb5,0x30,0x01,0xa5,0x58};
  std::transform(recovery_digest.begin(),recovery_digest.end(),recovery_source.file.sha256.begin(),
      [](unsigned char b){return std::byte{b};});
  auto dual_set=same_set;
  dual_set.recovery_xml=CloneWinReFileContent{recovery_text.size(),recovery_source.file.sha256};
  const auto prepare_dual=[&](const CloneSourceWinReSnapshotContent& evidence,
      const CloneSourceRecoveryXml* source,const CloneSourceRecoveryXml* copied,
      std::wstring_view epoch){
    return prepare_uefi_bcd_xml_documents(graph,dedicated_plan,dedicated,evidence,epoch,
        std::as_bytes(std::span(prepared_xml)),std::as_bytes(std::span(prepared_xml)),
        copied_inputs,source,copied);};
  auto replacement=prepare_dual(dual_set,&recovery_source,&recovery_source,same_set.snapshot_set_id);
  check(replacement&&replacement.value().recovery_xml,
      "Both same-set XML documents must be prepared together");
  const auto has_marker=[](const std::vector<std::byte>& bytes){
    return std::string_view(reinterpret_cast<const char*>(bytes.data()),bytes.size()).find(
        "recovery-only")!=std::string_view::npos;};
  for(const auto* document:{&replacement.value().windows_xml,&*replacement.value().recovery_xml}){
    const auto fields=inspect_winre_xml_binding(*document);
    check(fields&&fields.value().partition_offset==(10ULL<<30U)&&
        validate_prepared_uefi_bcd_xml_target_binding(graph,*document,dedicated_plan,dedicated),
        "Both XML documents must register the new recovery extent in the same BCD graph");
  }
  check(!has_marker(replacement.value().windows_xml)&&has_marker(*replacement.value().recovery_xml),
      "Recovery-specific XML settings must survive only in the Recovery document");
  auto substituted=recovery_source;
  substituted.bytes[recovery_text.find("recovery-only")]^=std::byte{1};
  check(!prepare_dual(dual_set,&recovery_source,&substituted,same_set.snapshot_set_id)&&
      !prepare_dual(dual_set,&substituted,&substituted,same_set.snapshot_set_id),
      "Same-length target or paired substitutions cannot use the held Recovery digest");
  check(!prepare_dual(dual_set,&recovery_source,nullptr,same_set.snapshot_set_id)&&
      !prepare_dual(dual_set,nullptr,&recovery_source,same_set.snapshot_set_id)&&
      !prepare_dual(same_set,nullptr,&recovery_source,same_set.snapshot_set_id),
      "Missing or unexpected Recovery documents must refuse before staging");
  check(!prepare_dual(dual_set,&recovery_source,&recovery_source,
      L"{da5c0012-1111-4111-8111-111111111111}"),
      "Two matching copies cannot authorize a different VSS generation");
  check(!prepare_uefi_bcd_xml_documents(std::as_bytes(std::span(bcd_bytes)),plan,target,
      dual_set,same_set.snapshot_set_id,std::as_bytes(std::span(prepared_xml)),
      std::as_bytes(std::span(prepared_xml)),copied_inputs,&recovery_source,&recovery_source),
      "A second XML cannot be registered against a Windows-hosted recovery role");
  check(!prepare_pair(dual_set,same_set.snapshot_set_id,copied_inputs,prepared_xml,target),
      "The single-document API cannot drop a second registration");
  auto foreign_registration=recovery_source;
  auto foreign_text=recovery_text;
  foreign_text.replace(foreign_text.find("536870912"),9U,"536871424");
  const auto foreign_bytes=std::as_bytes(std::span(foreign_text));
  foreign_registration.bytes.assign(foreign_bytes.begin(),foreign_bytes.end());
  constexpr std::array<unsigned char,32> foreign_digest{
      0x91,0x75,0xb2,0xab,0x44,0x79,0x93,0x29,0xa8,0x3a,0xcb,0xa8,0xb0,0xc6,0xa4,0x7d,
      0x1f,0xe1,0xef,0x1d,0x85,0xb3,0x3b,0x32,0x1b,0xc5,0xd8,0xda,0x5c,0x9e,0x9f,0x52};
  std::transform(foreign_digest.begin(),foreign_digest.end(),foreign_registration.file.sha256.begin(),
      [](unsigned char b){return std::byte{b};});
  auto foreign_set=dual_set;
  foreign_set.recovery_xml->sha256=foreign_registration.file.sha256;
  check(!prepare_dual(foreign_set,&foreign_registration,&foreign_registration,same_set.snapshot_set_id),
      "Even authentic Recovery XML must agree on the original recovery registration");

}

void test_source_bcd_inspection_selects_one_registered_enabled_graph() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();TemporaryBcdHive hive(false);
  write_bcd_graph(hive,bcd_graph_elements(binding),binding);
  const auto bytes=bcd_graph_read_file(hive.path());
  const WinReBcdSourceRequest request{binding.recovery_loader_guid,binding.windows_partition,
      binding.recovery_partition,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  const auto selected=inspect_enabled_source_winre_bcd(std::as_bytes(std::span(bytes)),request);
  check(selected.has_value(),"One coherent Enabled source graph must be selected from immutable bytes");
  check(selected.value().windows_loader_guid==L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}" &&
      selected.value().ramdisk_options_guid==L"{86a0755e-0be1-499f-b611-6423d55dec31}" &&
      selected.value().recovery_loader_guid==L"{8c984e33-4795-44cd-80ed-48b4424a416b}",
      "The selected main/recovery/options identities must be the literal linked objects");
  check(bcd_graph_read_file(hive.path())==bytes,"Source inspection must not modify the hive");
}

void test_source_bcd_accepts_observed_recovery_root_padding_without_changing_target_contract() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();auto elements=bcd_graph_elements(binding);
  // Native source v1037 has REG_SZ "\\windows\\0\\0" (20 bytes), not MULTI_SZ.
  elements[9].bytes=bcd_graph_text(L"\\windows");elements[9].bytes.insert(elements[9].bytes.end(),2U,0U);
  TemporaryBcdHive hive(false);write_bcd_graph(hive,elements,binding);
  const auto bytes=bcd_graph_read_file(hive.path());
  const WinReBcdSourceRequest request{binding.recovery_loader_guid,binding.windows_partition,
      binding.recovery_partition,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  const auto selected=inspect_enabled_source_winre_bcd(std::as_bytes(std::span(bytes)),request);
  check(selected&&selected.value().windows_loader_guid==L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}",
      "Observed source recovery systemroot with one extra zero WCHAR must retain its full verified graph");
  check(!validate_winre_bcd_bindings(std::as_bytes(std::span(bytes)),binding),
      "Source representation compatibility must not relax canonical target readback");
  check(bcd_graph_read_file(hive.path())==bytes,"Source compatibility inspection must leave the hive unchanged");
}

void test_source_bcd_root_padding_refuses_other_fields_and_ambiguous_bytes() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();const auto clean=bcd_graph_elements(binding);
  const WinReBcdSourceRequest request{binding.recovery_loader_guid,binding.windows_partition,
      binding.recovery_partition,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  for(unsigned scenario=0U;scenario<8U;++scenario) {
    auto elements=clean;auto& root=elements[9];root.bytes.insert(root.bytes.end(),2U,0U);
    if(scenario==0U)root.bytes.insert(root.bytes.end(),2U,0U);
    if(scenario==1U)root.bytes.back()=1U;
    if(scenario==2U)root.bytes.pop_back();
    if(scenario==3U)root.bytes[4]=0U;
    if(scenario==4U)root.type=REG_MULTI_SZ;
    if(scenario==5U){root.bytes=clean[9].bytes;elements[3].bytes.insert(elements[3].bytes.end(),2U,0U);}
    if(scenario==6U){root.bytes=clean[9].bytes;elements[8].bytes.insert(elements[8].bytes.end(),2U,0U);}
    if(scenario==7U)elements[7].bytes[108U]^=1U;
    TemporaryBcdHive hive(false);write_bcd_graph(hive,elements,binding);
    const auto bytes=bcd_graph_read_file(hive.path());
    check(!inspect_enabled_source_winre_bcd(std::as_bytes(std::span(bytes)),request),
        "Source padding support must reject extra/odd/nonzero/embedded bytes, wrong type/field and partition drift");
  }
}

void test_source_bcd_inspection_refuses_changed_edges_and_disabled_graphs() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();const auto clean=bcd_graph_elements(binding);
  TemporaryBcdHive hive(false);write_bcd_graph(hive,clean,binding);
  const WinReBcdSourceRequest request{binding.recovery_loader_guid,binding.windows_partition,
      binding.recovery_partition,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  const auto inspect=[&]{const auto bytes=bcd_graph_read_file(hive.path());return inspect_enabled_source_winre_bcd(std::as_bytes(std::span(bytes)),request);};
  for(const auto index:{0U,1U,2U,3U,4U,5U,6U,7U,8U,9U,10U,11U,12U}) {
    auto changed=clean[index];changed.bytes[0]^=1U;
    hive.write_element(changed.object,changed.id,changed.type,changed.bytes);
    check(!inspect(),"Source discovery must not skip a changed device/loader/Enabled/WinPE/recovery/SDI edge");
    const auto& original=clean[index];hive.write_element(original.object,original.id,original.type,original.bytes);
  }
  hive.write_element(binding.windows_loader_guid,L"26000022",REG_BINARY,{1U});
  check(!inspect(),"A matching WinPE entry cannot become the source normal Windows loader");
  hive.write_element(binding.windows_loader_guid,L"26000022",REG_BINARY,{0U});
  check(inspect().has_value(),"Explicit false WinPE still permits the coherent normal loader");
}

void test_source_bcd_inspection_refuses_ambiguous_normal_loader() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();const auto elements=bcd_graph_elements(binding);
  TemporaryBcdHive hive(false);write_bcd_graph(hive,elements,binding);
  const std::wstring duplicate=L"{aaaaaaaa-bbbb-cccc-dddd-000000000071}";
  hive.write_object_type(duplicate,REG_DWORD,{3U,0U,0x20U,0x10U});
  for(const auto& e:elements)if(e.object==binding.windows_loader_guid)hive.write_element(duplicate,e.id,e.type,e.bytes);
  const auto bytes=bcd_graph_read_file(hive.path());
  const WinReBcdSourceRequest request{binding.recovery_loader_guid,binding.windows_partition,
      binding.recovery_partition,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  check(!inspect_enabled_source_winre_bcd(std::as_bytes(std::span(bytes)),request),
      "Two coherent normal loaders for the same Windows partition must not select the first");
}

void test_source_bcd_inspection_binds_registration_and_full_partition_references() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();TemporaryBcdHive hive(false);
  write_bcd_graph(hive,bcd_graph_elements(binding),binding);const auto bytes=bcd_graph_read_file(hive.path());
  const WinReBcdSourceRequest good{binding.recovery_loader_guid,binding.windows_partition,
      binding.recovery_partition,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  std::vector<WinReBcdSourceRequest> wrong(10U,good);
  wrong[0].recovery_loader_guid=L"{current}";
  wrong[1].recovery_loader_guid=L"{aaaaaaaa-bbbb-cccc-dddd-000000000099}";
  wrong[2].windows_partition=BcdMbrPartitionReference{4118548139U,525336576U};
  wrong[3].windows_partition=BcdMbrPartitionReference{4118548138U,525337088U};
  wrong[4].recovery_partition=BcdMbrPartitionReference{4118548139U,39180042240ULL};
  wrong[5].recovery_partition=BcdMbrPartitionReference{4118548138U,39180042752ULL};
  wrong[6].firmware=BcdBootFirmware::uefi;
  wrong[7].firmware=static_cast<BcdBootFirmware>(255U);
  wrong[8].recovery_directory=L"\\Recovery\\..\\WindowsRE";
  wrong[9].recovery_directory=L"\\Windows\\System32\\Recovery";
  for(const auto& request:wrong)check(!inspect_enabled_source_winre_bcd(std::as_bytes(std::span(bytes)),request),
      "Literal XML registration, full source disk/offset, firmware and recovery directory must all bind");
}

void test_source_bcd_inspection_uses_only_the_immutable_snapshot() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();TemporaryBcdHive hive(false);
  write_bcd_graph(hive,bcd_graph_elements(binding),binding);const auto retained=bcd_graph_read_file(hive.path());
  const WinReBcdSourceRequest request{binding.recovery_loader_guid,binding.windows_partition,
      binding.recovery_partition,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  hive.write_element(binding.windows_loader_guid,L"16000009",REG_BINARY,{0U});
  const auto changed=bcd_graph_read_file(hive.path());
  check(inspect_enabled_source_winre_bcd(std::as_bytes(std::span(retained)),request).has_value(),
      "Later live-path changes must not replace already held snapshot bytes");
  check(!inspect_enabled_source_winre_bcd(std::as_bytes(std::span(changed)),request),
      "Separately captured Disabled bytes must not use prior Enabled evidence");
  auto corrupt=retained;corrupt[0]^=1;
  check(!inspect_enabled_source_winre_bcd(std::as_bytes(std::span(corrupt)),request),"Corrupt hive must fail");
  check(!inspect_enabled_source_winre_bcd(std::as_bytes(std::span(retained)).first(4095U),request),"Truncated hive must fail");
}

void test_source_registration_binds_retained_xml_and_bcd_to_reviewed_mbr_layout() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();TemporaryBcdHive hive(false);
  write_bcd_graph(hive,bcd_graph_elements(binding),binding);const auto bcd=bcd_graph_read_file(hive.path());
  const std::string xml="<WindowsRE version='2.0'><WinreBCD id='{8c984e33-4795-44cd-80ed-48b4424a416b}'/>"
      "<WinreLocation path='\\Recovery\\WindowsRE' id='4118548138' offset='39180042240' "
      "guid='{00000000-0000-0000-0000-000000000000}'/><InstallState state='1'/></WindowsRE>";
  const WinReSourceRegistrationRequest request{binding.windows_partition,binding.recovery_partition,
      39180042240ULL,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  const auto selected=inspect_enabled_source_winre_registration(
      std::as_bytes(std::span(xml)),std::as_bytes(std::span(bcd)),request);
  check(selected.has_value()&&selected.value().windows_loader_guid==L"{5b6722ef-cc5e-11f1-84e5-b39661c86d8b}",
      "Matching immutable XML/BCD must bind the independently reviewed source disk and exact extent");
}

void test_source_registration_requires_explicit_unambiguous_installed_state() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();TemporaryBcdHive hive(false);
  write_bcd_graph(hive,bcd_graph_elements(binding),binding);const auto bcd=bcd_graph_read_file(hive.path());
  const WinReSourceRegistrationRequest request{binding.windows_partition,binding.recovery_partition,
      39180042240ULL,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  for(const std::string state:{"","<InstallState state='0'/>","<InstallState state='2'/>",
      "<InstallState state='01'/>","<InstallState/>","<InstallState state='1'/><InstallState state='1'/>",
      "<InstallState xmlns='urn:untrusted' state='1'/>","<OEM><InstallState state='1'/></OEM>",
      "<InstallState state='1'>text</InstallState>","<InstallState state='1'><Child/></InstallState>"}) {
    const std::string xml="<WindowsRE version='2.0'><WinreBCD id='{8c984e33-4795-44cd-80ed-48b4424a416b}'/>"
        "<WinreLocation path='\\Recovery\\WindowsRE' id='4118548138' offset='39180042240' "
        "guid='{00000000-0000-0000-0000-000000000000}'/>"+state+"</WindowsRE>";
    check(!inspect_enabled_source_winre_registration(std::as_bytes(std::span(xml)),std::as_bytes(std::span(bcd)),request),
        "Missing, disabled, unknown, duplicate, namespaced, nested or nonempty InstallState must not establish an Enabled source profile");
  }
}

void test_source_registration_refuses_xml_bcd_and_reviewed_layout_drift() {
  using namespace ytec::bootrepair;
  const auto binding=bcd_graph_binding();TemporaryBcdHive hive(false);
  write_bcd_graph(hive,bcd_graph_elements(binding),binding);const auto bcd=bcd_graph_read_file(hive.path());
  const std::string xml="<WindowsRE version='2.0'><WinreBCD id='{8c984e33-4795-44cd-80ed-48b4424a416b}'/>"
      "<WinreLocation path='\\Recovery\\WindowsRE' id='4118548138' offset='39180042240' "
      "guid='{00000000-0000-0000-0000-000000000000}'/><InstallState state='1'/></WindowsRE>";
  const WinReSourceRegistrationRequest request{binding.windows_partition,binding.recovery_partition,
      39180042240ULL,BcdBootFirmware::bios,L"\\Recovery\\WindowsRE"};
  for(const auto& [before,after]:std::vector<std::pair<std::string,std::string>>{
      {"8c984e33-4795-44cd-80ed-48b4424a416b","aaaaaaaa-bbbb-cccc-dddd-000000000099"},
      {"4118548138","4118548139"},{"39180042240","39180042752"},
      {"00000000-0000-0000-0000-000000000000","aaaaaaaa-bbbb-cccc-dddd-000000000001"},
      {"\\Recovery\\WindowsRE","\\Windows\\System32\\Recovery"}}) {
    auto changed=xml;const auto at=changed.find(before);check(at!=std::string::npos,"Literal drift location must exist");
    changed.replace(at,before.size(),after);
    check(!inspect_enabled_source_winre_registration(std::as_bytes(std::span(changed)),std::as_bytes(std::span(bcd)),request),
        "Every source XML registration/location field must agree with the same BCD and independently reviewed extent");
  }
  auto changed_request=request;changed_request.recovery_partition_offset+=512U;
  check(!inspect_enabled_source_winre_registration(std::as_bytes(std::span(xml)),std::as_bytes(std::span(bcd)),changed_request),
      "Matching XML and BCD cannot override the separately reviewed recovery extent offset");
  hive.write_element(binding.windows_loader_guid,L"16000009",REG_BINARY,{0U});
  const auto disabled_bcd=bcd_graph_read_file(hive.path());
  check(!inspect_enabled_source_winre_registration(std::as_bytes(std::span(xml)),std::as_bytes(std::span(disabled_bcd)),request),
      "Installed XML cannot override a Disabled BCD recovery flag");
  std::wstring utf16=L"\ufeff";for(const auto c:xml)utf16.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
  check(inspect_enabled_source_winre_registration(std::as_bytes(std::span(utf16)),std::as_bytes(std::span(bcd)),request).has_value(),
      "The immutable coherence check must support BOM-marked UTF16 XML with the original retained Enabled BCD");
}

int main() {
  const std::vector<std::pair<std::string, std::function<void()>>> tests{
      {"source_bcd_inspection_selects_one_registered_enabled_graph",test_source_bcd_inspection_selects_one_registered_enabled_graph},
      {"source_bcd_accepts_observed_recovery_root_padding_without_changing_target_contract",test_source_bcd_accepts_observed_recovery_root_padding_without_changing_target_contract},
      {"source_bcd_root_padding_refuses_other_fields_and_ambiguous_bytes",test_source_bcd_root_padding_refuses_other_fields_and_ambiguous_bytes},
      {"source_registration_binds_retained_xml_and_bcd_to_reviewed_mbr_layout",test_source_registration_binds_retained_xml_and_bcd_to_reviewed_mbr_layout},
      {"source_registration_requires_explicit_unambiguous_installed_state",test_source_registration_requires_explicit_unambiguous_installed_state},
      {"source_registration_refuses_xml_bcd_and_reviewed_layout_drift",test_source_registration_refuses_xml_bcd_and_reviewed_layout_drift},
      {"source_bcd_inspection_refuses_changed_edges_and_disabled_graphs",test_source_bcd_inspection_refuses_changed_edges_and_disabled_graphs},
      {"source_bcd_inspection_refuses_ambiguous_normal_loader",test_source_bcd_inspection_refuses_ambiguous_normal_loader},
      {"source_bcd_inspection_binds_registration_and_full_partition_references",test_source_bcd_inspection_binds_registration_and_full_partition_references},
      {"source_bcd_inspection_uses_only_the_immutable_snapshot",test_source_bcd_inspection_uses_only_the_immutable_snapshot},
      {"bcdboot_arguments_are_fixed_and_separate",
       test_bcdboot_arguments_are_fixed_and_separate},
      {"bios_arguments_allow_active_windows_partition",
       test_bios_arguments_allow_active_windows_partition},
      {"fresh_store_policy_adds_fixed_c_switch",
       test_fresh_store_policy_adds_fixed_c_switch},
      {"invalid_store_policy_is_rejected",
       test_invalid_store_policy_is_rejected},
      {"bcd_store_path_is_fixed_by_firmware",
       test_bcd_store_path_is_fixed_by_firmware},
      {"windows_bcd_hive_verifier_rejects_missing_objects_and_hardlinks",
       test_windows_bcd_hive_verifier_rejects_missing_objects_and_hardlinks},
      {"fresh_store_transaction_replaces_prior_store",
       test_fresh_store_transaction_replaces_prior_store},
      {"backup_survives_serviced_directory_metadata_changes",
       test_backup_survives_serviced_directory_metadata_changes},
      {"fresh_store_invalid_hive_restores_prior_store",
       test_fresh_store_invalid_hive_restores_prior_store},
      {"fresh_store_failure_restores_prior_store",
       test_fresh_store_failure_restores_prior_store},
      {"fresh_store_missing_output_restores_prior_store",
       test_fresh_store_missing_output_restores_prior_store},
      {"fresh_store_stale_backup_stops_before_process",
       test_fresh_store_stale_backup_stops_before_process},
      {"multi_windows_bcd_transaction_is_one_ordered_commit",
       test_multi_windows_bcd_transaction_is_one_ordered_commit},
      {"multi_windows_failure_rolls_back_the_whole_store",
       test_multi_windows_failure_rolls_back_the_whole_store},
      {"multi_windows_missing_original_creates_verified_store",
       test_multi_windows_missing_original_creates_verified_store},
      {"multi_windows_missing_original_failure_removes_owned_partial",
       test_multi_windows_missing_original_failure_removes_owned_partial},
      {"multi_windows_identity_swap_blocks_partial_cleanup",
       test_multi_windows_identity_swap_blocks_partial_cleanup},
      {"multi_windows_invalid_plan_stops_before_mutation",
       test_multi_windows_invalid_plan_stops_before_mutation},
      {"windows_argument_escaping", test_windows_argument_escaping},
      {"execute_uses_system32_and_signature_gate",
       test_execute_uses_system32_and_signature_gate},
      {"invalid_path_stops_before_signature",
       test_invalid_path_stops_before_signature},
      {"signature_failure_stops_process", test_signature_failure_stops_process},
      {"nonzero_exit_is_not_success", test_nonzero_exit_is_not_success},
      {"default_streamed_runner_delivers_captured_output",
       test_default_streamed_runner_delivers_captured_output},
      {"offline_registry_reader_reads_synthetic_hive",
       test_offline_registry_reader_reads_synthetic_hive},
      {"winre_xml_inspection_reads_literal_mbr_and_gpt_fields",test_winre_xml_inspection_reads_literal_mbr_and_gpt_fields},
      {"winre_xml_inspection_refuses_ambiguous_or_unsafe_input",test_winre_xml_inspection_refuses_ambiguous_or_unsafe_input},
      {"winre_xml_snapshot_stream_parity_and_budget",test_winre_xml_snapshot_stream_parity_and_budget},
      {"winre_xml_derives_gpt_disk_guid_and_mbr_signature_from_bcd",test_winre_xml_derives_gpt_disk_guid_and_mbr_signature_from_bcd},
      {"winre_xml_target_derivation_refuses_incomplete_or_inconsistent_layout",test_winre_xml_target_derivation_refuses_incomplete_or_inconsistent_layout},
      {"winre_xml_rebinds_reviewed_mbr_without_losing_oem_settings",
       test_winre_xml_rebinds_reviewed_mbr_without_losing_oem_settings},
      {"winre_xml_refuses_changed_registration_and_bad_bindings",
       test_winre_xml_refuses_changed_registration_and_bad_bindings},
      {"winre_xml_refuses_ambiguous_and_external_documents",
       test_winre_xml_refuses_ambiguous_and_external_documents},
      {"winre_xml_supports_utf16_and_preserves_namespaced_oem_content",
       test_winre_xml_supports_utf16_and_preserves_namespaced_oem_content},
      {"winre_xml_bounds_input_depth_attributes_and_nodes",
       test_winre_xml_bounds_input_depth_attributes_and_nodes},
      {"bcd_object_reader_preserves_explicit_ids_and_types",
       test_bcd_object_reader_preserves_explicit_ids_and_types},
      {"winre_bcd_binding_accepts_one_coherent_native_profile",test_winre_bcd_binding_accepts_one_coherent_native_profile},
      {"winre_bcd_binding_refuses_each_wrong_partition_or_option_edge",test_winre_bcd_binding_refuses_each_wrong_partition_or_option_edge},
      {"winre_bcd_binding_refuses_wrong_scalar_types_values_and_paths",test_winre_bcd_binding_refuses_wrong_scalar_types_values_and_paths},
      {"winre_bcd_binding_refuses_missing_or_additional_sequence_and_bad_roles",test_winre_bcd_binding_refuses_missing_or_additional_sequence_and_bad_roles},
      {"winre_bcd_binding_validates_reviewed_shape_before_opening_a_file",test_winre_bcd_binding_validates_reviewed_shape_before_opening_a_file},
      {"winre_bcd_binding_accepts_gpt_uefi_and_rejects_either_guid_change",test_winre_bcd_binding_accepts_gpt_uefi_and_rejects_either_guid_change},
      {"gpt_esp_vss_registration_coherence_refuses_cross_epoch_and_drift",test_gpt_esp_vss_registration_coherence_refuses_cross_epoch_and_drift},
      {"winre_bcd_binding_requires_every_edge_and_exact_scalar_termination",test_winre_bcd_binding_requires_every_edge_and_exact_scalar_termination},
      {"winre_bcd_binding_present_optional_key_without_value_is_not_absent",test_winre_bcd_binding_present_optional_key_without_value_is_not_absent},
      {"winre_bcd_binding_fallback_directory_matches_both_wim_and_sdi",test_winre_bcd_binding_fallback_directory_matches_both_wim_and_sdi},
      {"winre_bcd_memory_snapshot_retains_reviewed_bytes_after_path_changes",test_winre_bcd_memory_snapshot_retains_reviewed_bytes_after_path_changes},
      {"winre_bcd_memory_snapshot_refuses_bounds_dirty_and_corrupt_hives",test_winre_bcd_memory_snapshot_refuses_bounds_dirty_and_corrupt_hives},
      {"bcd_stage_plan_selects_windows_and_emits_fixed_new_recovery_commands",test_bcd_stage_plan_selects_windows_and_emits_fixed_new_recovery_commands},
      {"bcd_stage_plan_refuses_missing_wrong_or_ambiguous_windows",test_bcd_stage_plan_refuses_missing_wrong_or_ambiguous_windows},
      {"bcd_stage_plan_does_not_take_the_first_recovery_loader",test_bcd_stage_plan_does_not_take_the_first_recovery_loader},
      {"bcd_stage_plan_binds_associated_resume_and_refuses_foreign_resume",test_bcd_stage_plan_binds_associated_resume_and_refuses_foreign_resume},
      {"bcd_stage_plan_normalizes_fresh_resume_missing_filedevice",test_bcd_stage_plan_normalizes_fresh_resume_missing_filedevice},
      {"bcd_stage_plan_refuses_existing_ids_and_unbound_device_syntax",test_bcd_stage_plan_refuses_existing_ids_and_unbound_device_syntax},
      {"bcd_stage_plan_requires_the_new_inherit_edge_destination",test_bcd_stage_plan_requires_the_new_inherit_edge_destination},
      {"bcd_stage_plan_supports_reviewed_gpt_efi_and_recovery_fallback",test_bcd_stage_plan_supports_reviewed_gpt_efi_and_recovery_fallback},
      {"uefi_rebind_selects_target_loader_and_esp_roles",test_uefi_rebind_selects_target_loader_and_esp_roles},
      {"uefi_private_template_plan_rejects_bound_input_and_foreign_roles",test_uefi_private_template_plan_rejects_bound_input_and_foreign_roles},
      {"uefi_private_template_bound_stage_rejects_stale_and_foreign_graph",test_uefi_private_template_bound_stage_rejects_stale_and_foreign_graph},
      {"uefi_rebind_refuses_ambiguous_loader_and_foreign_target",test_uefi_rebind_refuses_ambiguous_loader_and_foreign_target},
      {"uefi_rebind_binds_associated_resume_only",test_uefi_rebind_binds_associated_resume_only},
      {"private_windows_path_normalization",test_private_windows_path_normalization_checks_the_complete_edit},
      {"uefi_target_recovery_scratch_plan_binds_three_roles",test_uefi_target_recovery_scratch_plan_binds_three_roles},
      {"uefi_cloned_source_rebind_requires_same_verified_winre_graph",test_uefi_cloned_source_rebind_requires_same_verified_winre_graph},
      {"bcd_stage_plan_refuses_corrupt_snapshots_and_invalid_expectations",test_bcd_stage_plan_refuses_corrupt_snapshots_and_invalid_expectations},
      {"prepared_bcd_stage_requires_all_generated_policy_fields",test_prepared_bcd_stage_requires_all_generated_policy_fields},
      {"prepared_bcd_stage_requires_resume_association_and_both_recovery_edges",test_prepared_bcd_stage_requires_resume_association_and_both_recovery_edges},
      {"prepared_uefi_stage_requires_boot_manager_default_and_path",test_prepared_uefi_stage_requires_boot_manager_default_and_path},
      {"prepared_stage_requires_filedevice_after_normalization",test_prepared_stage_requires_filedevice_after_normalization},
      {"bcd_object_reader_rejects_incomplete_or_malformed_siblings",
       test_bcd_object_reader_rejects_incomplete_or_malformed_siblings},
      {"bcd_object_reader_bounds_paths_files_and_object_count",
       test_bcd_object_reader_bounds_paths_files_and_object_count},
      {"bcd_element_reader_binds_exact_object_and_preserves_raw_type",
       test_bcd_element_reader_binds_exact_object_and_preserves_raw_type},
      {"bcd_element_reader_rejects_dirty_corrupt_and_oversized_files",
       test_bcd_element_reader_rejects_dirty_corrupt_and_oversized_files},
      {"uefi_standalone_target_is_bound_to_esp_and_windows",
       test_uefi_standalone_target_is_bound_to_esp_and_windows},
      {"uefi_standalone_target_rejects_cross_disk_esp",
       test_uefi_standalone_target_rejects_cross_disk_esp},
      {"uefi_standalone_target_accepts_read_only_unassigned_esp_plan",
       test_uefi_standalone_target_accepts_read_only_unassigned_esp_plan},
      {"bios_standalone_target_requires_one_active_partition",
       test_bios_standalone_target_requires_one_active_partition},
      {"standalone_confirmation_is_target_specific",
       test_standalone_confirmation_is_target_specific},
      {"uefi_efi_ownership_is_rechecked_and_nvram_stays_disabled",
       test_uefi_efi_ownership_is_rechecked_and_nvram_stays_disabled},
      {"unassigned_uefi_system_volume_plan_is_exact_and_read_only",
       test_unassigned_uefi_system_volume_plan_is_exact_and_read_only},
      {"unassigned_system_volume_plan_rejects_existing_mount_or_ambiguity",
       test_unassigned_system_volume_plan_rejects_existing_mount_or_ambiguity},
      {"unassigned_system_volume_plan_skips_all_observed_drive_letters",
       test_unassigned_system_volume_plan_skips_all_observed_drive_letters},
      {"unassigned_bios_system_volume_requires_one_active_ntfs_partition",
       test_unassigned_bios_system_volume_requires_one_active_ntfs_partition},
      {"temporary_system_volume_mount_verifies_and_releases",
       test_temporary_system_volume_mount_verifies_and_releases},
      {"temporary_system_volume_mount_mismatch_cleans_up_and_fails",
       test_temporary_system_volume_mount_mismatch_cleans_up_and_fails},
      {"temporary_system_volume_release_failure_is_not_hidden",
       test_temporary_system_volume_release_failure_is_not_hidden},
      {"offline_windows_version_gate", test_offline_windows_version_gate},
      {"offline_windows_volume_root_is_strictly_bounded",
       test_offline_windows_volume_root_is_strictly_bounded},
  };

  int failures = 0;
  for (const auto& [name, test] : tests) {
    try {
      test();
      std::cout << "PASS " << name << '\n';
    } catch (const TestFailure& failure) {
      ++failures;
      std::cerr << "FAIL " << name << ": " << failure.message << '\n';
    } catch (const std::exception& exception) {
      ++failures;
      std::cerr << "FAIL " << name << ": unexpected exception: "
                << exception.what() << '\n';
    }
  }
  return failures == 0 ? 0 : 1;
}
