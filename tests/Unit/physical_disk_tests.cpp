#include "ytec/diskmodel/physical_disk.h"

#include <Windows.h>
#include <winioctl.h>
#include <cstring>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <memory>
#include <span>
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

void test_physical_extent_rejects_ram_sentinel_and_malformed_ranges() {
  VOLUME_DISK_EXTENTS input{};
  input.NumberOfDiskExtents=1U;
  input.Extents[0].DiskNumber=0U;
  input.Extents[0].StartingOffset.QuadPart=1048576;
  input.Extents[0].ExtentLength.QuadPart=8388608;
  const auto decode=[&]{return ytec::diskmodel::decode_single_physical_volume_extent(
      std::as_bytes(std::span(&input,1U)));};
  auto accepted=decode();
  check(accepted && accepted.value().disk_number==0U &&
      accepted.value().offset_bytes==1048576U && accepted.value().length_bytes==8388608U,
      "ordinary single physical extent preserves its disk and range");
  input.Extents[0].DiskNumber=MAXDWORD;
  check(!decode(),"WinPE RAM sentinel must never identify a physical disk");
  input.Extents[0].DiskNumber=0U;
  input.Extents[0].StartingOffset.QuadPart=-1;
  check(!decode(),"negative physical start cannot become an unsigned range");
  input.Extents[0].StartingOffset.QuadPart=0;
  input.Extents[0].ExtentLength.QuadPart=0;
  check(!decode(),"empty physical extent cannot identify backing storage");
  input.Extents[0].ExtentLength.QuadPart=8388608;
  input.Extents[0].StartingOffset.QuadPart=MAXLONGLONG;
  check(!decode(),"overflowing signed native range cannot become backing storage");
  input.Extents[0].StartingOffset.QuadPart=0;
  for(const DWORD count:{0U,2U,MAXDWORD}){
    input.NumberOfDiskExtents=count;
    check(!decode(),"unknown and multi-disk extents cannot select the first disk");
  }
  input.NumberOfDiskExtents=1U;
  const auto bytes=std::as_bytes(std::span(&input,1U));
  check(!ytec::diskmodel::decode_single_physical_volume_extent(bytes.first(bytes.size()-1U)),
      "truncated native extent cannot be dereferenced");
}

ytec::clonecore::Error fake_error(const std::wstring& operation) {
  return ytec::clonecore::Error{
      .code = ytec::clonecore::ErrorCode::io_failed,
      .native_code = ERROR_GEN_FAILURE,
      .operation = operation,
      .message = L"モック物理ディスク失敗",
  };
}

class FakeInventory final : public ytec::diskmodel::IDiskInventoryProvider {
 public:
  ytec::clonecore::Result<ytec::diskmodel::InventoryReport> enumerate()
      override {
    ++call_count;
    return ytec::clonecore::Result<ytec::diskmodel::InventoryReport>::success(
        report);
  }

  ytec::diskmodel::InventoryReport report;
  int call_count{};
};

class DummySource final : public ytec::clonecore::ISourceDiskReader {
 public:
  DummySource(const std::uint64_t size, const std::uint32_t sector)
      : size_(size), sector_(sector) {}

  std::uint64_t size_bytes() const noexcept override { return size_; }
  std::uint32_t logical_sector_size() const noexcept override {
    return sector_;
  }
  ytec::clonecore::Result<std::vector<std::byte>> read(
      const std::uint64_t,
      const std::size_t length) const override {
    return ytec::clonecore::Result<std::vector<std::byte>>::success(
        std::vector<std::byte>(length));
  }

 private:
  std::uint64_t size_{};
  std::uint32_t sector_{};
};

class DummyTarget final : public ytec::clonecore::ITargetDiskWriter {
 public:
  DummyTarget(const std::uint64_t size, const std::uint32_t sector)
      : size_(size), sector_(sector) {}

  std::uint64_t size_bytes() const noexcept override { return size_; }
  std::uint32_t logical_sector_size() const noexcept override {
    return sector_;
  }
  ytec::clonecore::Status write_target(
      const std::uint64_t,
      const std::span<const std::byte>) override {
    return ytec::clonecore::success_status();
  }
  ytec::clonecore::Result<std::vector<std::byte>> read_back(
      const std::uint64_t,
      const std::size_t length) const override {
    return ytec::clonecore::Result<std::vector<std::byte>>::success(
        std::vector<std::byte>(length));
  }
  ytec::clonecore::Status flush_target() override {
    return ytec::clonecore::success_status();
  }

 private:
  std::uint64_t size_{};
  std::uint32_t sector_{};
};

class FakeBackend final
    : public ytec::diskmodel::IWindowsPhysicalDiskBackend {
 public:
  explicit FakeBackend(FakeInventory& inventory) : inventory_(inventory) {}

  ytec::clonecore::Result<
      std::unique_ptr<ytec::clonecore::ISourceDiskReader>>
  open_source(const ytec::diskmodel::DiskInfo& disk) override {
    ++source_open_count;
    if (fail_source_open) {
      return ytec::clonecore::Result<
          std::unique_ptr<ytec::clonecore::ISourceDiskReader>>::failure(
          fake_error(L"モックコピー元オープン"));
    }
    if (after_source_open) { after_source_open(); }
    return ytec::clonecore::Result<
        std::unique_ptr<ytec::clonecore::ISourceDiskReader>>::success(
        std::make_unique<DummySource>(
            wrong_source_geometry ? disk.size_bytes - 512
                                  : disk.size_bytes,
            disk.logical_sector_size));
  }

  ytec::clonecore::Result<
      std::unique_ptr<ytec::clonecore::ITargetDiskWriter>>
  open_offline_target(const ytec::diskmodel::DiskInfo& disk) override {
    ++target_open_count;
    if (fail_target_open) {
      return ytec::clonecore::Result<
          std::unique_ptr<ytec::clonecore::ITargetDiskWriter>>::failure(
          fake_error(L"モックコピー先オープン"));
    }
    return ytec::clonecore::Result<
        std::unique_ptr<ytec::clonecore::ITargetDiskWriter>>::success(
        std::make_unique<DummyTarget>(
            wrong_target_geometry ? disk.size_bytes - 512
                                  : disk.size_bytes,
            disk.logical_sector_size));
  }

  ytec::clonecore::Status set_target_offline(
      const ytec::diskmodel::DiskInfo& disk,
      const bool offline) override {
    ++state_change_count;
    if (fail_state_change) {
      return ytec::clonecore::Status::failure(
          fake_error(L"モックoffline状態変更"));
    }
    if (reflect_state_change) {
      for (auto& candidate : inventory_.report.disks) {
        if (candidate.disk_number == disk.disk_number) {
          candidate.offline = offline;
        }
      }
    }
    return ytec::clonecore::success_status();
  }

  ytec::clonecore::Status set_source_read_only(
      const ytec::diskmodel::DiskInfo& disk,
      const bool read_only) override {
    ++source_read_only_change_count;
    if (fail_source_read_only_change) {
      return ytec::clonecore::Status::failure(
          fake_error(L"モックread-only状態変更"));
    }
    if (reflect_source_read_only_change) {
      for (auto& candidate : inventory_.report.disks) {
        if (candidate.disk_number == disk.disk_number) {
          candidate.read_only = read_only;
        }
      }
    }
    return ytec::clonecore::success_status();
  }

  FakeInventory& inventory_;
  ytec::clonecore::Status refresh_target_layout(const ytec::diskmodel::DiskInfo& selected) override {
    ++refresh_calls;
    if(fail_refresh){return ytec::clonecore::Status::failure(fake_error(L"refresh"));}
    for(auto& d:inventory_.report.disks){if(d.disk_number==selected.disk_number){
      d.partition_style=ytec::diskmodel::PartitionStyle::gpt;d.disk_identifier=L"published-gpt";
      if(make_online_after_refresh){d.offline=false;}if(replace_after_refresh){d.serial_suffix="OTHER";}}}
    return ytec::clonecore::success_status();
  }
  int refresh_calls{};bool fail_refresh{},make_online_after_refresh{},replace_after_refresh{};
  int source_open_count{};
  int target_open_count{};
  int state_change_count{};
  int source_read_only_change_count{};
  bool reflect_state_change{true};
  bool fail_source_open{};
  std::function<void()> after_source_open;
  bool wrong_source_geometry{};
  bool fail_target_open{};
  bool wrong_target_geometry{};
  bool fail_state_change{};
  bool reflect_source_read_only_change{true};
  bool fail_source_read_only_change{};
};

ytec::diskmodel::DiskInfo disk(
    const std::uint32_t number,
    std::wstring model,
    std::string serial,
    std::wstring instance,
    const std::uint64_t size,
    const bool offline,
    const bool system) {
  ytec::diskmodel::DiskInfo value;
  value.disk_number = number;
  value.device_path = L"\\\\.\\PhysicalDrive" + std::to_wstring(number);
  value.device_instance_id = std::move(instance);
  value.model = std::move(model);
  value.size_bytes = size;
  value.sector_count = size / 512;
  value.logical_sector_size = 512;
  value.physical_sector_size = 4096;
  value.bus_type = L"Virtual";
  value.serial_suffix = std::move(serial);
  value.partition_style = ytec::diskmodel::PartitionStyle::gpt;
  value.offline = offline;
  value.read_only = false;
  value.removable = false;
  value.is_system_disk = system;
  return value;
}

struct Fixture final {
  Fixture() {
    inventory.report.disks.push_back(disk(
        3,
        L"VBOX SOURCE",
        "SRC00001",
        L"SCSI\\SOURCE",
        16U * 1024U * 1024U,
        false,
        false));
    inventory.report.disks.push_back(disk(
        7,
        L"VBOX TARGET",
        "DST00002",
        L"SCSI\\TARGET",
        20U * 1024U * 1024U,
        false,
        false));
    source = ytec::diskmodel::make_stable_disk_identity(
                 inventory.report.disks[0], false)
                 .take_value();
    target = ytec::diskmodel::make_stable_disk_identity(
                 inventory.report.disks[1], false)
                 .take_value();
    confirmation.first_step_acknowledged = true;
    confirmation.typed_token =
        ytec::clonecore::make_target_confirmation_token(target);
  }

  FakeInventory inventory;
  ytec::clonecore::StableDiskIdentity source;
  ytec::clonecore::StableDiskIdentity target;
  ytec::clonecore::TargetConfirmation confirmation;
};

void test_reidentification_does_not_trust_disk_number() {
  Fixture fixture;
  fixture.inventory.report.disks[0].disk_number = 9;
  fixture.inventory.report.disks[0].device_path = L"\\\\.\\PhysicalDrive9";
  const auto observed = ytec::diskmodel::reidentify_physical_clone(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      fixture.inventory);
  check(observed.has_value(), "Stable signals should survive disk renumbering");
  check(observed.value().source.disk_number == 9,
        "The current disk number should come from fresh enumeration");
}

void test_read_only_clone_selection_precedes_confirmation() {
  Fixture fixture;
  fixture.confirmation.typed_token = L"ok";
  const auto observed =
      ytec::diskmodel::reidentify_physical_clone_selection(
          fixture.source, fixture.target, fixture.inventory);
  check(
      observed.has_value(),
      "Read-only OperationCore selection should not consume confirmation");
  const auto destructive = ytec::diskmodel::reidentify_physical_clone(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      fixture.inventory);
  check(
      !destructive.has_value() &&
          destructive.error().code ==
              ytec::clonecore::ErrorCode::confirmation_required,
      "Destructive boundary must still reject lowercase confirmation");
}

void test_distinct_vm_disks_with_colliding_serial_suffix() {
  Fixture fixture;
  auto source = fixture.source;
  auto target = fixture.target;
  target.model = source.model;
  target.serial_suffix = source.serial_suffix;
  check(target.disk_number != source.disk_number &&
            target.device_instance_id != source.device_instance_id &&
            target.size_bytes > source.size_bytes,
        "VM regression requires distinct disk numbers, PnP identities and capacities");
  check(ytec::clonecore::validate_clone_selection(
            source, source, target, target).has_value(),
        "Short serial suffix collision must not merge different-size VM disks");
  auto same_instance = target;
  same_instance.device_instance_id = source.device_instance_id;
  check(!ytec::clonecore::validate_clone_selection(
            source, source, same_instance, same_instance),
        "Matching PnP identity must remain a same-disk refusal");
  auto same_size = target;
  same_size.size_bytes = source.size_bytes;
  check(!ytec::clonecore::validate_clone_selection(
            source, source, same_size, same_size),
        "Colliding serial and equal geometry must remain conservative");
  auto unknown_instance = target;
  unknown_instance.device_instance_id.clear();
  check(!ytec::clonecore::validate_clone_selection(
            source, source, unknown_instance, unknown_instance),
        "Serial collision without two PnP identities must remain refused");
  auto same_number = target;
  same_number.disk_number = source.disk_number;
  check(!ytec::clonecore::validate_clone_selection(
            source, source, same_number, same_number),
        "One disk number cannot be source and target in the same inventory");
}

void test_confirmation_failure_blocks_backend() {
  Fixture fixture;
  fixture.confirmation.typed_token = L"ERASE WRONG";
  FakeBackend backend(fixture.inventory);
  const auto status = ytec::diskmodel::set_verified_target_offline(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      true,
      fixture.inventory,
      backend);
  check(!status.has_value(), "Wrong confirmation must fail");
  check(backend.state_change_count == 0,
        "No state change may occur after failed confirmation");
}

void test_system_target_is_rejected() {
  Fixture fixture;
  fixture.inventory.report.disks[1].is_system_disk = true;
  FakeBackend backend(fixture.inventory);
  const auto status = ytec::diskmodel::set_verified_target_offline(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      true,
      fixture.inventory,
      backend);
  check(!status.has_value(), "The running system disk must be rejected");
  check(backend.state_change_count == 0,
        "System target rejection must happen before backend access");
}

void test_offline_transition_is_reenumerated() {
  Fixture fixture;
  FakeBackend backend(fixture.inventory);
  const auto status = ytec::diskmodel::set_verified_target_offline(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      true,
      fixture.inventory,
      backend);
  check(status.has_value(), "A reflected offline transition should pass");
  check(backend.state_change_count == 1, "The target changes state once");
  check(fixture.inventory.call_count == 2,
        "State transition must enumerate before and after the change");
}

void test_unverified_offline_transition_fails_closed() {
  Fixture fixture;
  FakeBackend backend(fixture.inventory);
  backend.reflect_state_change = false;
  const auto status = ytec::diskmodel::set_verified_target_offline(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      true,
      fixture.inventory,
      backend);
  check(!status.has_value(), "Unreflected state change must fail");
  check(status.error().code ==
            ytec::clonecore::ErrorCode::verification_failed,
        "The failure should identify post-change verification");
}

void test_open_requires_offline_writable_target() {
  Fixture fixture;
  FakeBackend backend(fixture.inventory);
  auto handles = ytec::diskmodel::open_verified_physical_clone(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      fixture.inventory,
      backend);
  check(!handles.has_value(), "An online target must not be opened for writing");
  check(backend.source_open_count == 0 && backend.target_open_count == 0,
        "Attribute validation must precede all raw opens");

  fixture.inventory.report.disks[1].offline = true;
  handles = ytec::diskmodel::open_verified_physical_clone(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      fixture.inventory,
      backend);
  check(handles.has_value(), "An offline writable target should open");
  check(backend.source_open_count == 1 && backend.target_open_count == 1,
        "Source and target opens should both be reached after validation");
}

void test_phase1_rejects_running_system_source() {
  Fixture fixture;
  fixture.inventory.report.disks[0].is_system_disk = true;
  fixture.inventory.report.disks[1].offline = true;
  FakeBackend backend(fixture.inventory);
  const auto handles = ytec::diskmodel::open_verified_physical_clone(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      fixture.inventory,
      backend);
  check(!handles.has_value(),
        "Phase 1 must not raw-clone the running Windows system disk");
  check(backend.source_open_count == 0 && backend.target_open_count == 0,
        "System source rejection must happen before raw opens");
}

void test_inventory_diagnostic_blocks_destructive_path() {
  Fixture fixture;
  fixture.inventory.report.issues.push_back(ytec::diskmodel::InventoryIssue{
      .device = L"mock",
      .error = fake_error(L"モック列挙診断"),
  });
  FakeBackend backend(fixture.inventory);
  const auto status = ytec::diskmodel::set_verified_target_offline(
      fixture.source,
      fixture.target,
      fixture.confirmation,
      true,
      fixture.inventory,
      backend);
  check(!status.has_value(), "Any unresolved inventory issue must block writes");
  check(backend.state_change_count == 0,
        "Inventory diagnostics must block the backend");
}

void test_restore_target_confirmation_blocks_backend() {
  Fixture fixture;
  fixture.confirmation.typed_token = L"ERASE WRONG";
  FakeBackend backend(fixture.inventory);
  const auto status =
      ytec::diskmodel::set_verified_physical_target_offline(
          fixture.target,
          fixture.confirmation,
          true,
          fixture.inventory,
          backend);
  check(!status.has_value(),
        "Wrong restore target confirmation must fail closed");
  check(backend.state_change_count == 0 &&
            backend.target_open_count == 0 &&
            backend.source_open_count == 0,
        "Wrong restore confirmation must precede every backend access");
}

void test_restore_target_rejects_system_removable_and_unknown() {
  Fixture fixture;
  FakeBackend backend(fixture.inventory);
  fixture.inventory.report.disks[1].is_system_disk = true;
  auto observed = ytec::diskmodel::reidentify_physical_target(
      fixture.target, fixture.confirmation, fixture.inventory);
  check(!observed.has_value(),
        "The running system disk must not be a restore target");

  fixture.inventory.report.disks[1].is_system_disk = false;
  fixture.inventory.report.disks[1].removable = true;
  observed = ytec::diskmodel::reidentify_physical_target(
      fixture.target, fixture.confirmation, fixture.inventory);
  check(!observed.has_value(),
        "A removable disk must not pass the product restore gate");

  fixture.inventory.report.disks[1].removable.reset();
  observed = ytec::diskmodel::reidentify_physical_target(
      fixture.target, fixture.confirmation, fixture.inventory);
  check(!observed.has_value(),
        "Unknown destructive target attributes must fail closed");
  check(backend.state_change_count == 0 &&
            backend.target_open_count == 0,
        "Restore target policy failures must not reach the backend");
}

void test_restore_target_offline_transition_is_reverified() {
  Fixture fixture;
  FakeBackend backend(fixture.inventory);
  const auto status =
      ytec::diskmodel::set_verified_physical_target_offline(
          fixture.target,
          fixture.confirmation,
          true,
          fixture.inventory,
          backend);
  check(status.has_value(),
        "A reflected restore-target offline transition should pass");
  check(backend.state_change_count == 1,
        "Restore target should change state exactly once");
  check(fixture.inventory.call_count == 2,
        "Restore target state must be enumerated before and after change");
  check(backend.source_open_count == 0,
        "Target-only restore boundary must never open a source disk");
}

void test_restore_target_open_requires_offline_and_rechecks_geometry() {
  Fixture fixture;
  FakeBackend backend(fixture.inventory);
  auto opened = ytec::diskmodel::open_verified_physical_target(
      fixture.target,
      fixture.confirmation,
      fixture.inventory,
      backend);
  check(!opened.has_value(),
        "An online restore target must not open for writing");
  check(backend.target_open_count == 0,
        "Offline validation must precede the target open");

  fixture.inventory.report.disks[1].offline = true;
  backend.wrong_target_geometry = true;
  opened = ytec::diskmodel::open_verified_physical_target(
      fixture.target,
      fixture.confirmation,
      fixture.inventory,
      backend);
  check(!opened.has_value(),
        "Substituted target writer geometry must fail closed");
  check(opened.error().code ==
            ytec::clonecore::ErrorCode::identity_mismatch,
        "Writer geometry substitution should be an identity mismatch");

  backend.wrong_target_geometry = false;
  opened = ytec::diskmodel::open_verified_physical_target(
      fixture.target,
      fixture.confirmation,
      fixture.inventory,
      backend);
  check(opened.has_value(),
        "An offline verified restore target should open");
  check(backend.source_open_count == 0,
        "Restore target open must remain target-only");
}

void test_read_only_source_reidentifies_and_allows_system_disk() {
  Fixture fixture;
  fixture.inventory.report.disks[0].disk_number = 9;
  fixture.inventory.report.disks[0].device_path =
      L"\\\\.\\PhysicalDrive9";
  fixture.inventory.report.disks[0].is_system_disk = true;
  const auto expected = ytec::diskmodel::make_stable_disk_identity(
      fixture.inventory.report.disks[0], true);
  check(expected.has_value(), "System source identity should build");
  FakeBackend backend(fixture.inventory);
  const auto opened =
      ytec::diskmodel::open_verified_read_only_physical_disk(
          expected.value(), fixture.inventory, backend);
  check(
      opened.has_value(),
      "Read-only image source may be the running system disk");
  check(
      opened.value().observed.observed.disk_number == 9 &&
          opened.value().observed.identity.is_system_disk &&
          backend.source_open_count == 1 &&
          backend.target_open_count == 0,
      "Read-only source must use fresh identity and never open a target");
}

void test_read_only_source_reader_geometry_is_rechecked() {
  Fixture fixture;
  FakeBackend backend(fixture.inventory);
  backend.wrong_source_geometry = true;
  const auto opened =
      ytec::diskmodel::open_verified_read_only_physical_disk(
          fixture.source, fixture.inventory, backend);
  check(!opened.has_value(), "Substituted reader geometry must fail");
  check(
      opened.error().code ==
          ytec::clonecore::ErrorCode::identity_mismatch,
      "Reader geometry substitution should be an identity mismatch");
}

void test_read_only_source_same_geometry_substitution_is_rejected_while_handle_held() {
  for (int substitution = 0; substitution < 4; ++substitution) {
    Fixture fixture;
    FakeBackend backend(fixture.inventory);
    backend.after_source_open = [&]() {
      auto& disk = fixture.inventory.report.disks[0];
      switch (substitution) {
        case 0: disk.serial_suffix = "SWAP00001"; break;
        case 1: disk.model = L"Synthetic substituted disk"; break;
        case 2: disk.device_instance_id = L"SYNTHETIC\\SUBSTITUTED"; break;
        case 3:
          disk.disk_number = 19U;
          disk.device_path = L"\\\\.\\PhysicalDrive19";
          break;
      }
    };
    auto opened = ytec::diskmodel::open_verified_read_only_physical_disk(
        fixture.source, fixture.inventory, backend);
    check(!opened && opened.error().code == ytec::clonecore::ErrorCode::identity_mismatch &&
              backend.source_open_count == 1 && backend.target_open_count == 0,
          "Same-geometry identity or opened disk-number substitution must fail before returning a reader");
  }
}

void test_opened_descriptor_rejects_same_geometry_other_model_serial_and_malformed_offsets() {
  Fixture fixture;
  const auto& expected = fixture.inventory.report.disks[0];
  std::vector<std::byte> bytes(sizeof(STORAGE_DEVICE_DESCRIPTOR), std::byte{});
  STORAGE_DEVICE_DESCRIPTOR descriptor{};
  descriptor.Version = sizeof(descriptor);
  const auto add_text = [&](const std::string& text) {
    const auto offset = static_cast<DWORD>(bytes.size());
    for (const char character : text) { bytes.push_back(static_cast<std::byte>(character)); }
    bytes.push_back(std::byte{});
    return offset;
  };
  descriptor.VendorIdOffset = add_text("VBOX");
  descriptor.ProductIdOffset = add_text("SOURCE");
  descriptor.SerialNumberOffset = add_text(expected.serial_suffix);
  descriptor.Size = static_cast<DWORD>(bytes.size());
  std::memcpy(bytes.data(), &descriptor, sizeof(descriptor));
  check(ytec::diskmodel::validate_opened_physical_descriptor_identity(expected, bytes).has_value(),
        "The same opened descriptor must match the normalized reviewed identity");
  for (int fault = 0; fault < 5; ++fault) {
    auto changed = bytes;
    switch (fault) {
      case 0: changed[descriptor.ProductIdOffset] = std::byte{'X'}; break;
      case 1: changed[descriptor.SerialNumberOffset + 7U] = std::byte{'X'}; break;
      case 2: {
        auto invalid = descriptor;
        invalid.SerialNumberOffset = MAXDWORD;
        std::memcpy(changed.data(), &invalid, sizeof(invalid));
        break;
      }
      case 3: changed.back() = std::byte{'X'}; break;
      case 4: changed.resize(offsetof(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties)); break;
    }
    check(!ytec::diskmodel::validate_opened_physical_descriptor_identity(expected, changed),
          "Other same-geometry model/serial or malformed descriptor must fail before raw reader/writer publication");
  }
}

void test_inventory_diagnostic_blocks_read_only_source_open() {
  Fixture fixture;
  fixture.inventory.report.issues.push_back(
      ytec::diskmodel::InventoryIssue{
          .device = L"mock",
          .error = fake_error(L"モック列挙診断"),
      });
  FakeBackend backend(fixture.inventory);
  const auto opened =
      ytec::diskmodel::open_verified_read_only_physical_disk(
          fixture.source, fixture.inventory, backend);
  check(!opened.has_value(), "Inventory issue must block source identity");
  check(
      backend.source_open_count == 0,
      "Inventory diagnostics must stop before raw source open");
}

void test_source_read_only_transition_is_nonpersistent_boundary() {
  Fixture fixture;
  FakeBackend backend(fixture.inventory);
  const auto protected_source =
      ytec::diskmodel::set_verified_source_read_only(
          fixture.source, true, fixture.inventory, backend);
  check(protected_source.has_value(),
        "A reflected source read-only transition should pass");
  check(backend.source_read_only_change_count == 1,
        "The source attribute should change exactly once");
  check(fixture.inventory.call_count == 2,
        "Source identity and attribute must be checked before and after");
  check(fixture.inventory.report.disks[0].read_only.value_or(false),
        "The mock inventory must reflect the protected source");

  const auto restored_source =
      ytec::diskmodel::set_verified_source_read_only(
          fixture.source, false, fixture.inventory, backend);
  check(restored_source.has_value(),
        "The temporary source attribute should be restorable");
  check(backend.source_read_only_change_count == 2,
        "Protection and restoration should each change state once");
  check(!fixture.inventory.report.disks[0].read_only.value_or(true),
        "The mock source must return to its original writable state");
}

void test_unverified_source_read_only_transition_fails_closed() {
  Fixture fixture;
  FakeBackend backend(fixture.inventory);
  backend.reflect_source_read_only_change = false;
  const auto status = ytec::diskmodel::set_verified_source_read_only(
      fixture.source, true, fixture.inventory, backend);
  check(!status.has_value(),
        "An unreflected source protection transition must fail");
  check(status.error().code ==
            ytec::clonecore::ErrorCode::verification_failed,
        "Failure to observe read-only must be a verification failure");
  check(backend.source_open_count == 0 && backend.target_open_count == 0,
        "Source protection verification must not open data handles");
}

void test_local_path_disk_mapping_rejects_nonlocal_and_parent_traversal() {
  check(
      !ytec::diskmodel::query_single_disk_number_for_local_path(
           L"relative\\backup.dcmig")
           .has_value(),
      "Relative destination paths must fail before volume access");
  check(
      !ytec::diskmodel::query_single_disk_number_for_local_path(
           L"\\\\server\\share\\backup.dcmig")
           .has_value(),
      "UNC destination paths must fail before volume access");
  check(
      !ytec::diskmodel::query_single_disk_number_for_local_path(
           L"C:\\safe\\..\\backup.dcmig")
           .has_value(),
      "Parent traversal must fail before destination mapping");
}

void test_layout_refresh_gates_and_revalidates_without_data_handles() {
  Fixture f;FakeBackend b(f.inventory);f.inventory.report.disks[1].offline=true;
  f.inventory.report.disks[1].partition_style=ytec::diskmodel::PartitionStyle::raw;
  auto result=ytec::diskmodel::refresh_verified_physical_target_layout(f.target,f.confirmation,f.inventory,b);
  check(result.has_value() && f.inventory.report.disks[1].disk_identifier==L"published-gpt" &&
      f.inventory.report.disks[1].offline.value_or(false),"completed target layout must become visible while offline");
  check(b.source_open_count==0 && b.target_open_count==0 && b.state_change_count==0,"refresh must not open data writers or change disk attributes");
  for(int variant=0;variant<4;++variant){Fixture blocked;FakeBackend backend(blocked.inventory);blocked.inventory.report.disks[1].offline=true;
    if(variant==0){blocked.confirmation.typed_token=L"ok";}if(variant==1){blocked.inventory.report.disks[1].is_system_disk=true;}
    if(variant==2){blocked.inventory.report.disks[1].offline=false;}if(variant==3){blocked.inventory.report.disks[1].serial_suffix="OTHER";}
    check(!ytec::diskmodel::refresh_verified_physical_target_layout(blocked.target,blocked.confirmation,blocked.inventory,backend) && backend.refresh_calls==0,
        "unconfirmed/system/online/replaced targets must fail before OS refresh");
    if(variant==0){check(blocked.inventory.call_count==0,"unconfirmed publication must stop before native inventory access");}}
  for(int variant=0;variant<3;++variant){Fixture changed;FakeBackend backend(changed.inventory);changed.inventory.report.disks[1].offline=true;
    backend.fail_refresh=variant==0;backend.make_online_after_refresh=variant==1;backend.replace_after_refresh=variant==2;
    check(!ytec::diskmodel::refresh_verified_physical_target_layout(changed.target,changed.confirmation,changed.inventory,backend),
        "OS failure, online transition and identity drift must never count as publication");}
}
}  // namespace

int main() {
  const std::vector<std::pair<std::string, std::function<void()>>> tests{
      {"layout_refresh_gates_and_revalidates_without_data_handles",test_layout_refresh_gates_and_revalidates_without_data_handles},
      {"physical_extent_rejects_ram_sentinel_and_malformed_ranges",
       test_physical_extent_rejects_ram_sentinel_and_malformed_ranges},
      {"reidentification_does_not_trust_disk_number",
       test_reidentification_does_not_trust_disk_number},
      {"read_only_clone_selection_precedes_confirmation",
       test_read_only_clone_selection_precedes_confirmation},
      {"distinct_vm_disks_with_colliding_serial_suffix",
       test_distinct_vm_disks_with_colliding_serial_suffix},
      {"confirmation_failure_blocks_backend",
       test_confirmation_failure_blocks_backend},
      {"system_target_is_rejected", test_system_target_is_rejected},
      {"offline_transition_is_reenumerated",
       test_offline_transition_is_reenumerated},
      {"unverified_offline_transition_fails_closed",
       test_unverified_offline_transition_fails_closed},
      {"open_requires_offline_writable_target",
       test_open_requires_offline_writable_target},
      {"phase1_rejects_running_system_source",
       test_phase1_rejects_running_system_source},
      {"inventory_diagnostic_blocks_destructive_path",
       test_inventory_diagnostic_blocks_destructive_path},
      {"restore_target_confirmation_blocks_backend",
       test_restore_target_confirmation_blocks_backend},
      {"restore_target_rejects_system_removable_and_unknown",
       test_restore_target_rejects_system_removable_and_unknown},
      {"restore_target_offline_transition_is_reverified",
       test_restore_target_offline_transition_is_reverified},
      {"restore_target_open_requires_offline_and_rechecks_geometry",
       test_restore_target_open_requires_offline_and_rechecks_geometry},
      {"read_only_source_reidentifies_and_allows_system_disk",
       test_read_only_source_reidentifies_and_allows_system_disk},
      {"read_only_source_reader_geometry_is_rechecked",
       test_read_only_source_reader_geometry_is_rechecked},
      {"read_only_source_same_geometry_substitution_is_rejected_while_handle_held",
       test_read_only_source_same_geometry_substitution_is_rejected_while_handle_held},
      {"opened_descriptor_rejects_same_geometry_other_model_serial_and_malformed_offsets",
       test_opened_descriptor_rejects_same_geometry_other_model_serial_and_malformed_offsets},
      {"inventory_diagnostic_blocks_read_only_source_open",
       test_inventory_diagnostic_blocks_read_only_source_open},
      {"source_read_only_transition_is_nonpersistent_boundary",
       test_source_read_only_transition_is_nonpersistent_boundary},
      {"unverified_source_read_only_transition_fails_closed",
       test_unverified_source_read_only_transition_fails_closed},
      {"local_path_disk_mapping_rejects_nonlocal_and_parent_traversal",
       test_local_path_disk_mapping_rejects_nonlocal_and_parent_traversal},
  };

  int failed = 0;
  for (const auto& [name, test] : tests) {
    try {
      test();
      std::cout << "PASS " << name << '\n';
    } catch (const TestFailure& failure) {
      ++failed;
      std::cerr << "FAIL " << name << ": " << failure.message << '\n';
    } catch (const std::exception& exception) {
      ++failed;
      std::cerr << "FAIL " << name << ": " << exception.what() << '\n';
    }
  }
  return failed == 0 ? 0 : 1;
}
