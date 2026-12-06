#include "ytec/windowsapp/online_direct_gpt_capture_values.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void check(bool value, const char* reason) {
  if (!value) throw std::runtime_error(reason);
}

void test_same_set_recovery_mapping_and_foreign_volume_refusal() {
  ytec::windowsapp::OnlineDirectSourceLayout layout{};
  layout.partition_style = ytec::windowsapp::OnlineDirectClonePartitionStyle::gpt;
  layout.esp_partition = ytec::windowsapp::OnlineDirectEspPartition{
      .partition_index = 1U, .disk_offset = 1048576U, .length = 1048576U};
  layout.snapshot_partitions = {
      {.partition_index = 2U, .disk_offset = 2097152U, .length = 2097152U,
       .volume_guid_path = L"\\\\?\\Volume{22222222-2222-2222-2222-222222222222}\\"},
      {.partition_index = 3U, .disk_offset = 4194304U, .length = 1048576U,
       .volume_guid_path = L"\\\\?\\Volume{33333333-3333-3333-3333-333333333333}\\"}};
  ytec::diskmodel::DiskInfo reviewed{};
  reviewed.is_system_disk = true;
  reviewed.partition_style = ytec::diskmodel::PartitionStyle::gpt;
  reviewed.disk_identifier = L"{11111111-1111-1111-1111-111111111111}";
  ytec::bootrepair::CloneSourceWinReState state{};
  state.enablement = ytec::bootrepair::WinReEnablement::enabled;
  state.windows_partition_offset = 2097152U;
  state.registered_partition_offset = 4194304U;
  ytec::vssrequester::SnapshotCopyContext context{};
  context.snapshot_set_id = L"{aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa}";
  context.mappings = {
      {layout.snapshot_partitions[0].volume_guid_path,
       L"{bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb}",
       L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy11",
       L"{dddddddd-dddd-dddd-dddd-dddddddddddd}", 100},
      {layout.snapshot_partitions[1].volume_guid_path,
       L"{cccccccc-cccc-cccc-cccc-cccccccccccc}",
       L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy12",
       L"{dddddddd-dddd-dddd-dddd-dddddddddddd}", 101}};
  ytec::vssrequester::EspNtfsEvidence evidence{};
  evidence.files[0].length = 1024U;
  evidence.files[1].length = 4096U;
  evidence.files[2].length = 512U;
  evidence.files[0].sha256[0] = std::byte{0x21};
  constexpr wchar_t loader[] = L"{eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee}";
  std::copy_n(loader, std::size(loader), evidence.recovery_loader_id.begin());
  constexpr wchar_t directory[] = L"\\Recovery\\WindowsRE";
  std::copy_n(directory, std::size(directory), evidence.recovery_directory.begin());
  context.owned_esp_ntfs_evidence = evidence;

  const auto bound = ytec::windowsapp::build_online_direct_gpt_capture_values(
      context, layout, state, reviewed);
  check(bound.has_value(), "Same-set GPT recovery roles should map");
  check(bound.value().request.snapshot_set_id == context.snapshot_set_id &&
            bound.value().request.volumes[0].partition_offset == 2097152U &&
            bound.value().request.volumes[1].partition_offset == 4194304U &&
            bound.value().request.volumes[1].snapshot_device_path ==
                L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy12" &&
            bound.value().evidence.content.files[0].sha256[0] == std::byte{0x21} &&
            bound.value().evidence.recovery_loader_id ==
                L"{eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee}",
        "The exact snapshot generation and diagnostic values must be retained");
  state.registered_path_kind=ytec::bootrepair::WinReRegisteredPathKind::recovery_windows_re;
  evidence.recovery_xml=ytec::vssrequester::EspNtfsEvidence::File{2048,{std::byte{0x42}}};
  context.owned_esp_ntfs_evidence=evidence;
  const auto dual=ytec::windowsapp::build_online_direct_gpt_capture_values(context,layout,state,reviewed);
  check(dual && dual.value().request.recovery_xml && dual.value().evidence.content.recovery_xml &&
        dual.value().request.recovery_xml->length==2048 &&
        dual.value().evidence.content.recovery_xml->sha256==evidence.recovery_xml->sha256,
        "Retain separate Recovery XML evidence for the same snapshot as the three original inputs");

  context.mappings[1].original_volume_guid_path =
      L"\\\\?\\Volume{99999999-9999-9999-9999-999999999999}\\";
  check(!ytec::windowsapp::build_online_direct_gpt_capture_values(
            context, layout, state, reviewed),
        "A foreign snapshot volume must fail before recovery acquisition");
}

void test_foreign_esp_delivery_refused_before_file_acquisition() {
  auto lease = std::make_shared<char>(static_cast<char>(0));
  auto factory = ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-1111-1111-1111-111111111111}",
      std::vector<std::byte>(512U), std::vector<std::byte>(8U),
      512U, lease, GetCurrentThreadId(),
      [] { return ytec::clonecore::success_status(); });
  check(factory.has_value(), "Synthetic ESP delivery factory must open");
  auto delivery = factory.value()();
  check(delivery.has_value(), "Synthetic ESP delivery must be retained");
  ytec::vssrequester::SnapshotCopyContext context{};
  context.snapshot_set_id = L"{22222222-2222-2222-2222-222222222222}";
  context.revalidate_snapshot_generation =
      [] { return ytec::clonecore::success_status(); };
  context.revalidate_asr_evidence =
      [](const auto&) { return ytec::clonecore::success_status(); };
  ytec::windowsapp::OnlineDirectSourceLayout layout{};
  layout.esp_partition = ytec::windowsapp::OnlineDirectEspPartition{
      .partition_index = 1U, .disk_offset = 1048576U, .length = 512U};
  int guard_calls = 0;
  const ytec::bootrepair::CloneSourceSnapshotGuard guard = [&] {
    ++guard_calls;
    return ytec::clonecore::success_status();
  };
  const auto opened = ytec::windowsapp::open_online_direct_owned_gpt_capture(
      context, layout, {}, {}, std::move(delivery.take_value()), guard);
  check(!opened && guard_calls == 0,
        "Foreign ESP set must fail before source recovery acquisition");
}

class ForeignStage final:public ytec::bootrepair::IWindowsEspBcdEditedStore {
 public:
  const std::wstring& edit_directory() const noexcept override{return path_;}
  const ytec::bootrepair::BcdStoreMemberSet& members() const noexcept override{return members_;}
  const ytec::bootrepair::WinReBcdStagePlan& winre_plan() const noexcept override{return plan_;}
  const ytec::bootrepair::WindowsEspBcdTargetRoles& target_roles() const noexcept override{return roles_;}
  ytec::clonecore::Result<std::vector<std::byte>> bcd_snapshot() override{
    return ytec::clonecore::Result<std::vector<std::byte>>::success({});}
  ytec::clonecore::Status revalidate() override{return ytec::clonecore::success_status();}
 private:
  std::wstring path_;
  ytec::bootrepair::BcdStoreMemberSet members_{};
  ytec::bootrepair::WinReBcdStagePlan plan_{};
  ytec::bootrepair::WindowsEspBcdTargetRoles roles_{};
};
class ForeignRecovery final:public ytec::bootrepair::IWindowsWinReRecoveryInputs {
 public:
  std::span<const std::byte> xml_snapshot() const noexcept override{return {};}
  ytec::clonecore::Status revalidate() override{return ytec::clonecore::success_status();}
};
class ForeignSource final:public ytec::bootrepair::ICloneSourceWinReSnapshot {
 public:
  const std::array<ytec::bootrepair::WinReMetadataFile,3>& files() const noexcept override{return files_;}
  std::span<const std::byte> xml_snapshot() const noexcept override{return {};}
  ytec::clonecore::Status revalidate() override {
    ++checks;
    if (available) return ytec::clonecore::success_status();
    return ytec::clonecore::Status::failure({ytec::clonecore::ErrorCode::io_failed,
        ERROR_INVALID_HANDLE, L"held source recovery file", L"synthetic unavailable handle"});
  }
  unsigned checks{};
  bool available{true};
 private:
  std::array<ytec::bootrepair::WinReMetadataFile,3> files_{};
};
class ForeignGuard final:public ytec::bootrepair::IWinReRegistrationTargetGuard {
 public:
  ytec::clonecore::Status revalidate_target() override{++calls;return ytec::clonecore::success_status();}
  unsigned calls{};
};
void test_only_the_original_live_recovery_owner_can_authorize_a_write() {
  auto lease=std::make_shared<char>();
  auto factory=ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-1111-1111-1111-111111111111}", std::vector<std::byte>(512U),
      std::vector<std::byte>(8U), 512U, lease, GetCurrentThreadId(),
      []{return ytec::clonecore::success_status();});
  check(factory.has_value(), "Synthetic ESP factory required");
  auto delivery=factory.value()();
  check(delivery.has_value(), "Held ESP required");
  auto held=std::make_unique<ForeignSource>();
  const auto original=held.get();
  ytec::windowsapp::OnlineDirectGptOwnedCapture capture{
      {},std::move(held),{},{},delivery.take_value()};
  check(capture.revalidate_recovery_owner(original).has_value() && original->checks==1U,
        "Writer must inspect the current source handles");
  original->available=false;
  const auto revoked=capture.revalidate_recovery_owner(original);
  check(!revoked && revoked.error().native_code==ERROR_INVALID_HANDLE && original->checks==2U,
        "An independently revoked source handle must stop a writer despite a live ESP");
  auto previous=std::move(capture.held_recovery);
  auto replacement=std::make_unique<ForeignSource>();
  const auto other=replacement.get();
  capture.held_recovery=std::move(replacement);
  check(!capture.revalidate_recovery_owner(original) && other->checks==0U,
        "Another healthy recovery owner cannot replace the original");
  capture.held_recovery.reset();
  check(!capture.revalidate_recovery_owner(nullptr), "Missing source recovery owner must refuse");
}

void test_owned_gpt_xml_foreign_epoch_refuses_before_target() {
  auto lease=std::make_shared<char>(static_cast<char>(0));
  auto factory=ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-1111-1111-1111-111111111111}",
      std::vector<std::byte>(512U),std::vector<std::byte>(8U),
      512U,lease,GetCurrentThreadId(),
      []{return ytec::clonecore::success_status();});
  check(factory.has_value(),"Synthetic ESP factory required");
  auto delivery=factory.value()();check(delivery.has_value(),"Held ESP required");
  ytec::windowsapp::OnlineDirectGptOwnedCapture source{
      {},std::make_unique<ForeignSource>(),{},{},delivery.take_value()};
  source.values.request.snapshot_set_id=L"{11111111-1111-1111-1111-111111111111}";
  source.values.evidence.content.snapshot_set_id=source.values.request.snapshot_set_id;
  ytec::vssrequester::SnapshotCopyContext context{};
  context.snapshot_set_id=L"{22222222-2222-2222-2222-222222222222}";
  unsigned source_calls{};
  const ytec::bootrepair::CloneSourceSnapshotGuard guard=[&]{
    ++source_calls;return ytec::clonecore::success_status();};
  ForeignStage stage;ForeignRecovery recovery;ForeignGuard target;
  check(!ytec::windowsapp::prepare_online_direct_owned_gpt_xml(
      context,source,guard,stage,recovery,target),
      "Different active set must refuse before touching target");
  check(source_calls==0U&&target.calls==0U,
      "Foreign epoch must not reach source or target guards");
}
void test_owned_gpt_five_role_stage_foreign_epoch_refuses_before_target() {
  auto lease=std::make_shared<char>(static_cast<char>(0));
  auto factory=ytec::vssrequester::make_callback_esp_delivery(
      L"{11111111-1111-1111-1111-111111111111}",
      std::vector<std::byte>(512U),std::vector<std::byte>(8U),
      512U,lease,GetCurrentThreadId(),
      []{return ytec::clonecore::success_status();});
  check(factory.has_value(),"Synthetic ESP factory required");
  auto delivery=factory.value()();check(delivery.has_value(),"Held ESP required");
  ytec::windowsapp::OnlineDirectGptOwnedCapture source{
      {},std::make_unique<ForeignSource>(),{},{},delivery.take_value()};
  source.values.request.snapshot_set_id=L"{11111111-1111-1111-1111-111111111111}";
  source.values.evidence.content.snapshot_set_id=source.values.request.snapshot_set_id;
  ytec::vssrequester::SnapshotCopyContext context{};
  context.snapshot_set_id=L"{22222222-2222-2222-2222-222222222222}";
  unsigned source_calls{};
  const ytec::bootrepair::CloneSourceSnapshotGuard guard=[&]{
    ++source_calls;return ytec::clonecore::success_status();};
  auto stage=std::make_unique<ForeignStage>();
  auto recovery=std::make_unique<ForeignRecovery>();
  ForeignGuard target;
  check(!ytec::windowsapp::stage_online_direct_owned_gpt_bcd_xml(
      context,source,guard,std::move(stage),std::move(recovery),target),
      "Foreign epoch must refuse before staging any target role");
  check(source_calls==0U&&target.calls==0U,
      "Foreign epoch must not reach source or target guards");
}
}  // namespace

int main() {
  try {
    test_same_set_recovery_mapping_and_foreign_volume_refusal();
    test_foreign_esp_delivery_refused_before_file_acquisition();
    test_only_the_original_live_recovery_owner_can_authorize_a_write();
    test_owned_gpt_xml_foreign_epoch_refuses_before_target();
    test_owned_gpt_five_role_stage_foreign_epoch_refuses_before_target();
    std::cout << "PASS GPT capture values\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
