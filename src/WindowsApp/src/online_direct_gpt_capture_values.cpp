#include "ytec/windowsapp/online_direct_gpt_capture_values.h"
#include "ytec/imageformat/sha256.h"

#include <algorithm>
#include <array>
#include <string_view>

namespace ytec::windowsapp {
namespace {
clonecore::Error mismatch() {
  return {clonecore::ErrorCode::identity_mismatch, ERROR_INVALID_DATA,
      L"Online GPT snapshot recovery mapping",
      L"同一VSS世代のGPT回復入力対応が一致しません。 / GPT recovery inputs do not match the owned snapshot set."};
}

bool equal_path(std::wstring_view left, std::wstring_view right) {
  return left.size() == right.size() &&
      _wcsnicmp(left.data(), right.data(), left.size()) == 0;
}

template <std::size_t N>
std::optional<std::wstring> bounded_string(const std::array<wchar_t, N>& value) {
  const auto end = std::find(value.begin(), value.end(), L'\0');
  if (end == value.begin() || end == value.end()) return std::nullopt;
  return std::wstring(value.begin(), end);
}
}  // namespace

clonecore::Status OnlineDirectGptOwnedCapture::revalidate_recovery_owner(
    const bootrepair::ICloneSourceWinReSnapshot* expected) const {
  if (!expected || held_recovery.get() != expected)
    return clonecore::Status::failure({clonecore::ErrorCode::identity_mismatch, ERROR_INVALID_HANDLE,
        L"GPT source owner", L"コピー元の回復ファイルの所有が変わりました。 / The source recovery owner changed."});
  return held_recovery->revalidate();
}

clonecore::Result<OnlineDirectGptCaptureValues>
build_online_direct_gpt_capture_values(
    const vssrequester::SnapshotCopyContext& context,
    const OnlineDirectSourceLayout& layout,
    const bootrepair::CloneSourceWinReState& source_winre,
    const diskmodel::DiskInfo& reviewed_source) {
  using R = clonecore::Result<OnlineDirectGptCaptureValues>;
  if (layout.partition_style != OnlineDirectClonePartitionStyle::gpt ||
      !layout.esp_partition ||
      reviewed_source.partition_style != diskmodel::PartitionStyle::gpt ||
      !reviewed_source.is_system_disk ||
      source_winre.enablement != bootrepair::WinReEnablement::enabled ||
      !source_winre.registered_partition_offset ||
      context.snapshot_set_id.empty() || !context.owned_esp_ntfs_evidence ||
      context.mappings.size() != layout.snapshot_partitions.size())
    return R::failure(mismatch());

  const auto& native = *context.owned_esp_ntfs_evidence;
  const auto loader = bounded_string(native.recovery_loader_id);
  const auto directory = bounded_string(native.recovery_directory);
  if (!loader || loader->size() != 38U || !directory)
    return R::failure(mismatch());
  OnlineDirectGptCaptureValues values{};
  values.request = {.source = source_winre,
      .reviewed_source = reviewed_source,
      .snapshot_set_id = context.snapshot_set_id};
  const std::array<std::uint64_t, 2> role_offsets{
      source_winre.windows_partition_offset,
      *source_winre.registered_partition_offset};
  for (std::size_t i = 0; i < context.mappings.size(); ++i) {
    if (!equal_path(context.mappings[i].original_volume_guid_path,
                    layout.snapshot_partitions[i].volume_guid_path))
      return R::failure(mismatch());
  }
  for (std::size_t role = 0; role < role_offsets.size(); ++role) {
    const auto part = std::find_if(layout.snapshot_partitions.begin(),
        layout.snapshot_partitions.end(), [&](const auto& item) {
          return item.disk_offset == role_offsets[role];
        });
    if (part == layout.snapshot_partitions.end())
      return R::failure(mismatch());
    const auto index = static_cast<std::size_t>(
        part - layout.snapshot_partitions.begin());
    const auto& mapping = context.mappings[index];
    if (mapping.snapshot_id.empty() || mapping.snapshot_device_path.empty() ||
        mapping.provider_id.empty() || mapping.creation_timestamp <= 0)
      return R::failure(mismatch());
    values.request.volumes[role] = {mapping.original_volume_guid_path,
        mapping.snapshot_device_path, mapping.snapshot_id,
        mapping.provider_id, mapping.creation_timestamp,
        part->disk_offset, part->length};
  }
  values.evidence.content.snapshot_set_id = context.snapshot_set_id;
  if(native.recovery_xml){
    if(role_offsets[0]==role_offsets[1] ||
        source_winre.registered_path_kind!=bootrepair::WinReRegisteredPathKind::recovery_windows_re ||
        !equal_path(*directory,L"\\Recovery\\WindowsRE"))return R::failure(mismatch());
    values.request.recovery_xml=bootrepair::CloneWinReFileContent{
        native.recovery_xml->length,native.recovery_xml->sha256};
    values.evidence.content.recovery_xml=values.request.recovery_xml;
  }
  for (std::size_t i = 0; i < native.files.size(); ++i)
    values.evidence.content.files[i] = {
        native.files[i].length, native.files[i].sha256};
  values.evidence.disk_id = native.disk_id;
  values.evidence.esp_partition_id = native.esp_partition_id;
  values.evidence.windows_partition_id = native.windows_partition_id;
  values.evidence.recovery_partition_id = native.recovery_partition_id;
  values.evidence.recovery_loader_id = *loader;
  values.evidence.recovery_directory = *directory;
  return R::success(std::move(values));
}

clonecore::Result<OnlineDirectGptOwnedCapture>
open_online_direct_owned_gpt_capture(
    const vssrequester::SnapshotCopyContext& context,
    const OnlineDirectSourceLayout& layout,
    const bootrepair::CloneSourceWinReState& source_winre,
    const diskmodel::DiskInfo& reviewed_source,
    vssrequester::CallbackEspDelivery&& delivery,
    const bootrepair::CloneSourceSnapshotGuard& owner_guard) {
  using R = clonecore::Result<OnlineDirectGptOwnedCapture>;
  if (!context.revalidate_snapshot_generation ||
      !context.revalidate_asr_evidence || !owner_guard ||
      !layout.esp_partition ||
      delivery.snapshot_set_id() != context.snapshot_set_id ||
      delivery.retained_bcd().empty() ||
      delivery.esp_reader().size_bytes() < 512U ||
      delivery.esp_reader().size_bytes() != layout.esp_partition->length)
    return R::failure(mismatch());
  try {
    auto checked = context.revalidate_snapshot_generation();
    if (!checked) return R::failure(checked.error());
    checked = context.revalidate_asr_evidence(context);
    if (!checked) return R::failure(checked.error());
    checked = owner_guard();
    if (!checked) return R::failure(checked.error());
    auto esp_first = delivery.esp_reader().read(0U, 512U);
    if (!esp_first) return R::failure(esp_first.error());
    auto esp_last = delivery.esp_reader().read(
        delivery.esp_reader().size_bytes() - 512U, 512U);
    if (!esp_last) return R::failure(esp_last.error());
    auto values = build_online_direct_gpt_capture_values(
        context, layout, source_winre, reviewed_source);
    if (!values) return R::failure(values.error());
    auto held = bootrepair::open_clone_source_winre_snapshot(
        values.value().request, owner_guard);
    if (!held) return R::failure(held.error());
    if (!held.value()) return R::failure(mismatch());
    auto bound = bootrepair::bind_owned_clone_source_gpt_snapshot_evidence(
        values.value().request, values.value().evidence,
        *held.value(), delivery.retained_bcd(), owner_guard);
    if (!bound) return R::failure(bound.error());
    const auto& registration = bound.value().source_plan.registration;
    auto boot_graph = bootrepair::inspect_uefi_cloned_source_boot_graph(
        delivery.retained_bcd(),
        bootrepair::WinReBcdSourceRequest{
            bound.value().registration_binding.recovery_loader_guid,
            registration.windows_partition, registration.recovery_partition,
            registration.firmware, registration.recovery_directory},
        bootrepair::BcdGptPartitionReference{
            values.value().evidence.disk_id,
            values.value().evidence.esp_partition_id});
    if (!boot_graph) return R::failure(boot_graph.error());
    checked = context.revalidate_snapshot_generation();
    if (!checked) return R::failure(checked.error());
    checked = context.revalidate_asr_evidence(context);
    if (!checked) return R::failure(checked.error());
    checked = owner_guard();
    if (!checked) return R::failure(checked.error());
    checked = held.value()->revalidate();
    if (!checked) return R::failure(checked.error());
    esp_last = delivery.esp_reader().read(
        delivery.esp_reader().size_bytes() - 512U, 512U);
    if (!esp_last) return R::failure(esp_last.error());
    return R::success({values.take_value(), held.take_value(),
        bound.take_value(), boot_graph.take_value(), std::move(delivery)});
  } catch (...) {
    return R::failure(mismatch());
  }
}

static clonecore::Result<bootrepair::PreparedWinReXmlDocuments>
prepare_online_direct_gpt_documents(
    const vssrequester::SnapshotCopyContext& context,
    OnlineDirectGptOwnedCapture& source,
    const bootrepair::CloneSourceSnapshotGuard& source_guard,
    bootrepair::IWindowsEspBcdEditedStore& target_bcd,
    bootrepair::IWindowsWinReRecoveryInputs& target_recovery,
    bootrepair::IWinReRegistrationTargetGuard& target_guard) {
  using R=clonecore::Result<bootrepair::PreparedWinReXmlDocuments>;
  if(!context.revalidate_snapshot_generation ||
      !context.revalidate_asr_evidence || !source_guard ||
      !source.held_recovery || context.snapshot_set_id.empty() ||
      !equal_path(context.snapshot_set_id,
          source.values.request.snapshot_set_id) ||
      !equal_path(context.snapshot_set_id,
          source.values.evidence.content.snapshot_set_id) ||
      !equal_path(context.snapshot_set_id,
          source.delivery.snapshot_set_id()) ||
      source.delivery.retained_bcd().empty() ||
      source.delivery.esp_reader().size_bytes()<512U)
    return R::failure(mismatch());
  const auto revalidate=[&]()->clonecore::Status {
    auto proof=context.revalidate_snapshot_generation();if(!proof)return proof;
    proof=context.revalidate_asr_evidence(context);if(!proof)return proof;
    proof=source_guard();if(!proof)return proof;
    proof=source.held_recovery->revalidate();if(!proof)return proof;
    return context.revalidate_snapshot_generation();
  };
  auto proof=revalidate();if(!proof)return R::failure(proof.error());
  const auto length=source.delivery.esp_reader().size_bytes();
  auto first=source.delivery.esp_reader().read(0U,512U);
  if(!first)return R::failure(first.error());
  auto last=source.delivery.esp_reader().read(length-512U,512U);
  if(!last)return R::failure(last.error());
  auto bound=bootrepair::bind_owned_clone_source_gpt_snapshot_evidence(
      source.values.request,source.values.evidence,
      *source.held_recovery,source.delivery.retained_bcd(),source_guard);
  if(!bound)return R::failure(bound.error());
  auto prepared=bootrepair::prepare_windows_esp_bcd_xml_documents(
      target_bcd,*source.held_recovery,source.values.evidence.content,
      context.snapshot_set_id,source_guard,target_recovery,target_guard);
  if(!prepared)return R::failure(prepared.error());
  proof=revalidate();if(!proof)return R::failure(proof.error());
  last=source.delivery.esp_reader().read(length-512U,512U);
  if(!last)return R::failure(last.error());
  return prepared;
}

clonecore::Result<std::vector<std::byte>>
prepare_online_direct_owned_gpt_xml(
    const vssrequester::SnapshotCopyContext& context,
    OnlineDirectGptOwnedCapture& source,
    const bootrepair::CloneSourceSnapshotGuard& source_guard,
    bootrepair::IWindowsEspBcdEditedStore& target_bcd,
    bootrepair::IWindowsWinReRecoveryInputs& target_recovery,
    bootrepair::IWinReRegistrationTargetGuard& target_guard) {
  using R=clonecore::Result<std::vector<std::byte>>;
  if(source.values.evidence.content.recovery_xml)return R::failure(mismatch());
  auto docs=prepare_online_direct_gpt_documents(
      context,source,source_guard,target_bcd,target_recovery,target_guard);
  if(!docs)return R::failure(docs.error());
  return R::success(std::move(docs.value().windows_xml));
}

clonecore::Result<std::unique_ptr<bootrepair::IWindowsEspBcdXmlStagedPair>>
stage_online_direct_owned_gpt_bcd_xml(
    const vssrequester::SnapshotCopyContext& context,
    OnlineDirectGptOwnedCapture& source,
    const bootrepair::CloneSourceSnapshotGuard& source_guard,
    std::unique_ptr<bootrepair::IWindowsEspBcdEditedStore> target_bcd,
    std::unique_ptr<bootrepair::IWindowsWinReRecoveryInputs> target_recovery,
    bootrepair::IWinReRegistrationTargetGuard& target_guard) {
  using R=clonecore::Result<std::unique_ptr<bootrepair::IWindowsEspBcdXmlStagedPair>>;
  if (!target_bcd || !target_recovery || !source.held_recovery)
    return R::failure(mismatch());
  auto xml=prepare_online_direct_gpt_documents(
      context,source,source_guard,*target_bcd,*target_recovery,target_guard);
  if(!xml)return R::failure(xml.error());
  auto staged=bootrepair::prepare_windows_esp_bcd_xml_staged_pair(
      std::move(target_bcd),std::move(target_recovery),
      *source.held_recovery,source.values.evidence.content,
      context.snapshot_set_id,source_guard,target_guard);
  if(!staged)return R::failure(staged.error());
  const auto& plan=staged.value()->preparation();
  const auto& docs=xml.value();
  const auto verify=[](const bootrepair::WinReMetadataFile& staged_file,
      const std::vector<std::byte>& bytes)->clonecore::Status {
    auto digest=imageformat::sha256(bytes);
    if(!digest)return clonecore::Status::failure(digest.error());
    if(staged_file.identity.length!=bytes.size() || staged_file.sha256!=digest.value())
      return clonecore::Status::failure(mismatch());
    return clonecore::success_status();
  };
  if(plan.recovery_xml.has_value()!=docs.recovery_xml.has_value())return R::failure(mismatch());
  auto checked=verify(plan.staged_xml,docs.windows_xml);
  if(!checked)return R::failure(checked.error());
  if(plan.recovery_xml){
    checked=verify(plan.recovery_xml->staged,*docs.recovery_xml);
    if(!checked)return R::failure(checked.error());
  }
  auto proof=staged.value()->revalidate();
  if(!proof)return R::failure(proof.error());
  proof=context.revalidate_snapshot_generation();
  if(!proof)return R::failure(proof.error());
  proof=context.revalidate_asr_evidence(context);
  if(!proof)return R::failure(proof.error());
  proof=source_guard();
  if(!proof)return R::failure(proof.error());
  return staged;
}
}  // namespace ytec::windowsapp
