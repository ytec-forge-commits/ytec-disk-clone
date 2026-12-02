#include "ytec/bootrepair/bcd_store_set.h"
#include "ytec/clonecore/disk_identity.h"
#include "ytec/diskmodel/disk_inventory.h"

#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec;

void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

bootrepair::WinReMetadataFile member(std::uint8_t file_id,
                                     std::uint64_t length) {
  bootrepair::WinReMetadataFile file;
  file.identity.volume_serial_number = 71;
  file.identity.file_id[0] = std::byte{file_id};
  file.identity.length = length;
  file.identity.last_write_time = 100;
  file.identity.change_time = 100;
  file.sha256[0] = std::byte{file_id};
  return file;
}

bootrepair::BcdStoreMemberSet normal_set() {
  bootrepair::BcdStoreMemberSet files{};
  files[0] = member(1, 8192);
  files[1] = member(2, 0);
  files[2] = member(3, 4096);
  files[3] = member(4, 4096);
  return files;
}

void accepts_bounded_same_volume_bcd_and_optional_logs() {
  const auto complete = normal_set();
  check(bootrepair::validate_bcd_store_member_set(complete).has_value(),
        "A complete same-volume BCD/LOG set must be accepted");
  auto without_logs = complete;
  without_logs[1].reset();
  without_logs[2].reset();
  without_logs[3].reset();
  check(bootrepair::validate_bcd_store_member_set(without_logs).has_value(),
        "Absent LOG sidecars are valid when BCD is present");
}

void refuses_missing_bcd_foreign_or_ambiguous_members() {
  for (unsigned mode = 0; mode < 8; ++mode) {
    auto files = normal_set();
    if (mode == 0) files[0].reset();
    if (mode == 1) files[1]->identity.volume_serial_number = 72;
    if (mode == 2) files[2]->identity.file_id = files[0]->identity.file_id;
    if (mode == 3) files[3]->identity.file_id.fill(std::byte{});
    if (mode == 4) files[2]->sha256.fill(std::byte{});
    if (mode == 5) files[0]->identity.length = 16ULL * 1024 * 1024 + 1;
    if (mode == 6) files[1]->identity.length = 64ULL * 1024 * 1024 + 1;
    if (mode == 7) files[0]->identity.length = 4095;
    check(!bootrepair::validate_bcd_store_member_set(files),
          "Missing, foreign, duplicate, unverified or unbounded member must refuse");
  }
}

bootrepair::EspBcdXmlPreparation prepared_pair() {
  bootrepair::EspBcdXmlPreparation plan;
  plan.transaction_id[0] = std::byte{0x71};
  plan.prior_bcd = normal_set();
  plan.staged_bcd = normal_set();
  for (std::size_t i = 0; i < plan.staged_bcd.size(); ++i) {
    plan.staged_bcd[i]->identity.file_id[0] = std::byte{static_cast<std::uint8_t>(i + 5)};
  }
  plan.prior_xml = member(9, 4096);
  plan.staged_xml = member(10, 4096);
  plan.prior_xml.identity.volume_serial_number = 72;
  plan.staged_xml.identity.volume_serial_number = 72;
  plan.target.stable_identity_sha256[0] = std::byte{0x7a};
  plan.target.disk_size_bytes = 16ULL * 1024 * 1024 * 1024;
  plan.target.disk_guid[0] = std::byte{0x11};
  for (std::size_t i = 0; i < plan.target.partitions.size(); ++i)
    plan.target.partitions[i].partition_guid[0] =
        std::byte{static_cast<std::uint8_t>(i + 1)};
  plan.target.partitions[0].offset_bytes = 1024 * 1024;
  plan.target.partitions[0].length_bytes = 260ULL * 1024 * 1024;
  plan.target.partitions[1].offset_bytes = 512ULL * 1024 * 1024;
  plan.target.partitions[1].length_bytes = 8ULL * 1024 * 1024 * 1024;
  plan.target.partitions[2].offset_bytes = 9ULL * 1024 * 1024 * 1024;
  plan.target.partitions[2].length_bytes = 1024ULL * 1024 * 1024;
  return plan;
}

void prepared_esp_bcd_and_xml_require_distinct_held_objects() {
  auto plan = prepared_pair();
  check(bootrepair::validate_esp_bcd_xml_preparation(plan).has_value(),
        "Held old/staged BCD, optional LOG and XML form a bounded preparation");
  plan.staged_bcd[1].reset();
  check(bootrepair::validate_esp_bcd_xml_preparation(plan).has_value(),
        "A staged LOG may be absent even when an old LOG was present");
  auto windows_recovery = prepared_pair();
  windows_recovery.target.partitions[2] = windows_recovery.target.partitions[1];
  check(bootrepair::validate_esp_bcd_xml_preparation(windows_recovery).has_value(),
        "WinRE within the same reviewed Windows partition is permitted");
  for (unsigned mode = 0; mode < 12; ++mode) {
    auto invalid = prepared_pair();
    if (mode == 0) invalid.transaction_id.fill(std::byte{});
    if (mode == 1) invalid.staged_bcd[0]->identity.file_id =
        invalid.prior_bcd[0]->identity.file_id;
    if (mode == 2) invalid.staged_bcd[2]->identity.volume_serial_number = 73;
    if (mode == 3) invalid.prior_xml.identity.length = 0;
    if (mode == 4) invalid.staged_xml.identity.length = 256ULL * 1024 + 1;
    if (mode == 5) invalid.staged_xml.identity.file_id =
        invalid.prior_xml.identity.file_id;
    if (mode == 6) invalid.staged_xml.identity.volume_serial_number = 73;
    if (mode == 7) invalid.staged_xml.sha256.fill(std::byte{});
    if (mode == 8) invalid.staged_bcd[0].reset();
    if (mode == 9) invalid.target = {};
    if (mode == 10) invalid.target.partitions[2].offset_bytes =
        invalid.target.partitions[1].offset_bytes + 512;
    if (mode == 11) invalid.target.partitions[2].partition_guid =
        invalid.target.partitions[0].partition_guid;
    check(!bootrepair::validate_esp_bcd_xml_preparation(invalid),
          "Ambiguous or unbounded prepared BCD/LOG/XML objects must refuse");
  }
}

void target_digest_binds_stable_fields_without_disk_number() {
  clonecore::StableDiskIdentity target;
  target.disk_number = 9;
  target.model = L"VMware Disk";
  target.size_bytes = 16ULL * 1024 * 1024 * 1024;
  target.logical_sector_size = 512;
  target.serial_suffix = "SER42";
  target.device_instance_id = L"PCI\\VEN_1234";
  const auto digest = bootrepair::reviewed_target_identity_sha256(target);
  check(digest.has_value(), "A reviewed target must have a digest");
  static constexpr char hex[] = "0123456789abcdef";
  std::string actual;
  for (const auto byte : digest.value()) {
    const auto value = std::to_integer<unsigned>(byte);
    actual += hex[value >> 4U];
    actual += hex[value & 15U];
  }
  check(actual == "dbda744a0195790cd041be356b65094d652f73b5ad7c567d8aa6356ac7f30365",
        "Stable target fields must use canonical length-prefixed LE encoding");
  target.disk_number = 15;
  check(bootrepair::reviewed_target_identity_sha256(target).value() == digest.value(),
        "OS disk renumbering must not change target binding");
  target.serial_suffix = "SER43";
  check(bootrepair::reviewed_target_identity_sha256(target).value() != digest.value(),
        "Changing the stable serial must change target binding");
  target.model.clear();
  check(!bootrepair::reviewed_target_identity_sha256(target),
        "A target without a model must not be bound");
}

void target_binding_rejects_gpt_identity_and_role_drift() {
  clonecore::StableDiskIdentity reviewed;
  reviewed.disk_number = 9;
  reviewed.model = L"VMware Disk";
  reviewed.size_bytes = 16ULL * 1024 * 1024 * 1024;
  reviewed.logical_sector_size = 512;
  reviewed.serial_suffix = "SER42";
  reviewed.device_instance_id = L"PCI\\VEN_1234";
  auto plan = prepared_pair();
  plan.target.stable_identity_sha256 =
      bootrepair::reviewed_target_identity_sha256(reviewed).value();
  diskmodel::DiskInfo observed;
  observed.disk_number = 15;
  observed.model = reviewed.model;
  observed.size_bytes = reviewed.size_bytes;
  observed.logical_sector_size = reviewed.logical_sector_size;
  observed.serial_suffix = reviewed.serial_suffix;
  observed.device_instance_id = reviewed.device_instance_id;
  observed.partition_style = diskmodel::PartitionStyle::gpt;
  observed.disk_identifier = L"{00000011-0000-0000-0000-000000000000}";
  observed.offline = false;
  observed.read_only = false;
  observed.removable = false;
  observed.partitions = {
      {1, 1024 * 1024, 260ULL * 1024 * 1024,
       diskmodel::PartitionStyle::gpt,
       L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}",
       L"{00000001-0000-0000-0000-000000000000}"},
      {2, 512ULL * 1024 * 1024, 8ULL * 1024 * 1024 * 1024,
       diskmodel::PartitionStyle::gpt,
       L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",
       L"{00000002-0000-0000-0000-000000000000}"},
      {3, 9ULL * 1024 * 1024 * 1024, 1024ULL * 1024 * 1024,
       diskmodel::PartitionStyle::gpt,
       L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}",
       L"{00000003-0000-0000-0000-000000000000}"}};
  const std::array role_offsets{
      observed.partitions[0].offset_bytes,
      observed.partitions[1].offset_bytes,
      observed.partitions[2].offset_bytes};
  const auto built = bootrepair::build_esp_bcd_xml_target_binding(
      reviewed, observed, role_offsets);
  check(built && built.value().stable_identity_sha256 ==
          plan.target.stable_identity_sha256 &&
          built.value().disk_guid == plan.target.disk_guid &&
          built.value().partitions[0].partition_guid ==
              plan.target.partitions[0].partition_guid &&
          built.value().partitions[1].partition_guid ==
              plan.target.partitions[1].partition_guid &&
          built.value().partitions[2].partition_guid ==
              plan.target.partitions[2].partition_guid,
        "Reviewed target inventory must yield the fresh GPT roles");
  auto recovery_within_windows = observed;
  recovery_within_windows.partitions.pop_back();
  auto shared_offsets = role_offsets;
  shared_offsets[2] = shared_offsets[1];
  const auto shared = bootrepair::build_esp_bcd_xml_target_binding(
      reviewed, recovery_within_windows, shared_offsets);
  check(shared && shared.value().partitions[2].partition_guid ==
          shared.value().partitions[1].partition_guid &&
          shared.value().partitions[2].offset_bytes ==
          shared.value().partitions[1].offset_bytes,
        "WinRE inside the reviewed Windows partition may share that role");
  auto bad_offsets = role_offsets;
  bad_offsets[2] += 512;
  check(!bootrepair::build_esp_bcd_xml_target_binding(
            reviewed, observed, bad_offsets),
        "An unobserved recovery offset must refuse");
  auto wrong_role = observed;
  wrong_role.partitions[0].type = observed.partitions[1].type;
  check(!bootrepair::build_esp_bcd_xml_target_binding(
            reviewed, wrong_role, role_offsets),
        "An ESP represented as basic data must refuse");
  wrong_role = observed;
  wrong_role.partitions[2].identifier = wrong_role.partitions[1].identifier;
  check(!bootrepair::build_esp_bcd_xml_target_binding(
            reviewed, wrong_role, role_offsets),
        "Duplicate target partition GUIDs must refuse");
  wrong_role = observed;
  wrong_role.serial_suffix = "SER43";
  check(!bootrepair::build_esp_bcd_xml_target_binding(
            reviewed, wrong_role, role_offsets),
        "A replaced target stable identity must refuse");
  check(bootrepair::verify_esp_bcd_xml_target_binding(plan, reviewed, observed).has_value(),
        "Renumbered but otherwise identical reviewed GPT target must match");
  auto foreign = observed;
  foreign.partitions[0].type = observed.partitions[1].type;
  check(!bootrepair::verify_esp_bcd_xml_target_binding(plan, reviewed, foreign),
        "A basic-data FAT32 partition must not be accepted as the ESP");
  foreign = observed;
  foreign.partitions[2].identifier = L"{00000004-0000-0000-0000-000000000000}";
  check(!bootrepair::verify_esp_bcd_xml_target_binding(plan, reviewed, foreign),
        "A replaced recovery partition must refuse");
  foreign = observed;
  foreign.disk_identifier = L"{00000012-0000-0000-0000-000000000000}";
  check(!bootrepair::verify_esp_bcd_xml_target_binding(plan, reviewed, foreign),
        "A replaced GPT disk must refuse");
  foreign = observed;
  foreign.read_only = true;
  check(!bootrepair::verify_esp_bcd_xml_target_binding(plan, reviewed, foreign),
        "A now read-only target must refuse");
  foreign = observed;
  foreign.serial_suffix = "SER43";
  check(!bootrepair::verify_esp_bcd_xml_target_binding(plan, reviewed, foreign),
        "Stable serial drift must refuse");
  foreign = observed;
  foreign.partitions.push_back({4, 11ULL * 1024 * 1024 * 1024,
      1024ULL * 1024 * 1024, diskmodel::PartitionStyle::gpt,
      L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}",
      observed.partitions[0].identifier});
  check(!bootrepair::verify_esp_bcd_xml_target_binding(plan, reviewed, foreign),
        "A duplicate ESP GUID elsewhere on target must refuse");
}

void independent_lookup_must_match_held_content_and_identity() {
  const auto reviewed = member(1, 8192);
  auto held = reviewed;
  held.identity.file_id[0] = std::byte{2};
  held.identity.change_time = 101;
  auto lookup = held;
  check(bootrepair::verify_esp_bcd_xml_lookup_readback(
            reviewed, held, lookup, true).has_value(),
        "A FAT32 rename may change the file index when the independent bytes agree");
  auto changed = lookup;
  changed.sha256[0] ^= std::byte{1};
  check(!bootrepair::verify_esp_bcd_xml_lookup_readback(
            reviewed, held, changed, true),
        "A different independent namespace hash must refuse");
  changed = lookup;
  changed.identity.file_id[0] = std::byte{3};
  check(!bootrepair::verify_esp_bcd_xml_lookup_readback(
            reviewed, held, changed, true),
        "A substituted namespace object must refuse even with matching bytes");
  check(!bootrepair::verify_esp_bcd_xml_lookup_readback(
            reviewed, held, lookup, false),
        "NTFS cannot adopt FAT32 file-index drift");
  auto renamed_ntfs = reviewed;
  renamed_ntfs.identity.change_time = reviewed.identity.change_time + 1;
  check(bootrepair::verify_esp_bcd_xml_lookup_readback(
            reviewed, renamed_ntfs, renamed_ntfs, false).has_value(),
        "An owned NTFS rename may change change-time while the file ID and independent bytes agree");
  auto replaced_ntfs = renamed_ntfs;
  replaced_ntfs.identity.file_id[0] ^= std::byte{1};
  check(!bootrepair::verify_esp_bcd_xml_lookup_readback(
            reviewed, replaced_ntfs, replaced_ntfs, false),
        "An NTFS file ID substitution must still refuse after a rename");
  check(bootrepair::verify_esp_bcd_xml_lookup_readback(
            reviewed, reviewed, reviewed, false).has_value(),
        "A retained NTFS object and separate matching readback must pass");
}
}  // namespace

int main() {
  try {
    accepts_bounded_same_volume_bcd_and_optional_logs();
    refuses_missing_bcd_foreign_or_ambiguous_members();
    prepared_esp_bcd_and_xml_require_distinct_held_objects();
    target_digest_binds_stable_fields_without_disk_number();
    target_binding_rejects_gpt_identity_and_role_drift();
    independent_lookup_must_match_held_content_and_identity();
    std::cout << "BCD store member set: PASS\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "BCD store member set: FAIL: " << error.what() << '\n';
    return 1;
  }
}
