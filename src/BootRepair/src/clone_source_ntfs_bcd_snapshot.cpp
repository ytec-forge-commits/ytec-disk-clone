#include "ytec/bootrepair/clone_source_ntfs_bcd_snapshot.h"
#include "windows_metadata_primitives.h"
#include <algorithm>
#include <bcrypt.h>
#include <cstring>
#include <objbase.h>
#include <vector>

namespace ytec::bootrepair {
namespace {
bool same(std::wstring_view a,std::wstring_view b) {
  return a.size()==b.size() && _wcsnicmp(a.data(),b.data(),a.size())==0;
}
bool nonzero_guid(std::wstring_view value) {
  if(value.size()!=38U || value.front()!=L'{' || value.back()!=L'}')return false;
  for(std::size_t i=1U;i<37U;++i) {
    if(i==9U || i==14U || i==19U || i==24U) {if(value[i]!=L'-')return false;}
    else if(std::wstring_view(L"0123456789abcdefABCDEF").find(value[i])==std::wstring_view::npos)return false;
  }
  const std::wstring text(value);GUID id{};
  return SUCCEEDED(CLSIDFromString(text.c_str(),&id)) && !IsEqualGUID(id,GUID_NULL);
}
std::optional<BcdDeviceGuid> guid_bytes(std::wstring_view value) {
  if(!nonzero_guid(value))return std::nullopt;
  const std::wstring text(value);
  GUID id{};
  if(FAILED(CLSIDFromString(text.c_str(),&id)))return std::nullopt;
  BcdDeviceGuid bytes{};
  static_assert(sizeof(id)==sizeof(bytes));
  std::memcpy(bytes.data(),&id,bytes.size());
  return bytes;
}
bool canonical_mapping(const CloneWinReSnapshotVolume& v) {
  constexpr std::wstring_view prefix=L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy";
  if(v.original_volume_name.size()!=49U || !v.original_volume_name.starts_with(L"\\\\?\\Volume") ||
      v.original_volume_name.back()!=L'\\' || !nonzero_guid(std::wstring_view(v.original_volume_name).substr(10U,38U)) ||
      !v.snapshot_device_path.starts_with(prefix) || v.snapshot_device_path.size()<=prefix.size() ||
      v.snapshot_device_path.size()>prefix.size()+20U || !nonzero_guid(v.snapshot_id) ||
      !nonzero_guid(v.provider_id) || v.creation_timestamp<=0)return false;
  const auto digits=std::wstring_view(v.snapshot_device_path).substr(prefix.size());
  return digits.front()!=L'0' && std::all_of(digits.begin(),digits.end(),[](auto c){return c>=L'0' && c<=L'9';});
}
std::optional<std::array<std::byte,32>> sha256(std::span<const std::byte> bytes) {
  if(bytes.empty() || bytes.size()>65536U)return std::nullopt;
  struct Hash final {
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    std::vector<UCHAR> object;
    ~Hash(){if(hash)BCryptDestroyHash(hash);if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0U);}
  } holder;
  auto status=BCryptOpenAlgorithmProvider(&holder.algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0U);
  if(!BCRYPT_SUCCESS(status))return std::nullopt;
  ULONG object_length{},digest_length{},returned{};
  status=BCryptGetProperty(holder.algorithm,BCRYPT_OBJECT_LENGTH,
      reinterpret_cast<PUCHAR>(&object_length),sizeof(object_length),&returned,0U);
  if(!BCRYPT_SUCCESS(status)||returned!=sizeof(object_length)||object_length==0U)return std::nullopt;
  status=BCryptGetProperty(holder.algorithm,BCRYPT_HASH_LENGTH,
      reinterpret_cast<PUCHAR>(&digest_length),sizeof(digest_length),&returned,0U);
  if(!BCRYPT_SUCCESS(status)||returned!=sizeof(digest_length)||digest_length!=32U)return std::nullopt;
  try {holder.object.resize(object_length);}catch(const std::bad_alloc&){return std::nullopt;}
  status=BCryptCreateHash(holder.algorithm,&holder.hash,holder.object.data(),object_length,nullptr,0U,0U);
  if(!BCRYPT_SUCCESS(status))return std::nullopt;
  status=BCryptHashData(holder.hash,reinterpret_cast<PUCHAR>(const_cast<std::byte*>(bytes.data())),
      static_cast<ULONG>(bytes.size()),0U);
  if(!BCRYPT_SUCCESS(status))return std::nullopt;
  std::array<std::byte,32> digest{};
  status=BCryptFinishHash(holder.hash,reinterpret_cast<PUCHAR>(digest.data()),
      static_cast<ULONG>(digest.size()),0U);
  if(!BCRYPT_SUCCESS(status))return std::nullopt;
  return digest;
}
}

bool detail::matches_snapshot_xml(
    std::span<const std::byte> xml, const CloneWinReFileContent& evidence) {
  if (xml.size() != evidence.length) return false;
  const auto digest = sha256(xml);
  return digest && *digest == evidence.sha256;
}

clonecore::Result<CloneSourceNtfsBcdSnapshotPlan>
build_clone_source_ntfs_bcd_snapshot_plan(
    const CloneSourceWinReSnapshotRequest& recovery,const CloneWinReSnapshotVolume& system) {
  using R=clonecore::Result<CloneSourceNtfsBcdSnapshotPlan>;
  const auto reject=[](){return R::failure({.code=clonecore::ErrorCode::verification_failed,
      .native_code=ERROR_INVALID_DATA,.operation=L"Source NTFS BCD snapshot",
      .message=L"コピー元BCDのSnapshot対応を確認できません。 / Source BCD snapshot mapping is not verified."});};
  const auto recovery_plan=build_clone_source_winre_snapshot_plan(recovery);
  if(!recovery_plan)return R::failure(recovery_plan.error());
  if(recovery.reviewed_source.partition_style!=diskmodel::PartitionStyle::mbr || !canonical_mapping(system))return reject();
  const diskmodel::PartitionInfo* selected=nullptr;
  for(const auto& partition:recovery.reviewed_source.partitions) {
    if(!partition.bootable)continue;
    if(selected || !same(partition.type,L"0x07"))return reject();
    selected=&partition;
  }
  if(!selected || selected->offset_bytes!=system.partition_offset || selected->size_bytes!=system.length)return reject();
  for(const auto& other:recovery.volumes) {
    if(other.partition_offset==system.partition_offset) {
      if(other.length!=system.length || !same(other.original_volume_name,system.original_volume_name) ||
          !same(other.snapshot_device_path,system.snapshot_device_path) || !same(other.snapshot_id,system.snapshot_id) ||
          !same(other.provider_id,system.provider_id) || other.creation_timestamp!=system.creation_timestamp)return reject();
    }else if(same(other.original_volume_name,system.original_volume_name) ||
        same(other.snapshot_device_path,system.snapshot_device_path) || same(other.snapshot_id,system.snapshot_id))return reject();
  }
  const auto& location=recovery_plan.value().expected_location;
  return R::success({.bcd_path=system.snapshot_device_path+L"\\Boot\\BCD",
      .registration={.windows_partition=BcdMbrPartitionReference{
          location.mbr_signature,recovery.source.windows_partition_offset},
          .recovery_partition=BcdMbrPartitionReference{location.mbr_signature,location.partition_offset},
          .recovery_partition_offset=location.partition_offset,.firmware=BcdBootFirmware::bios,
          .recovery_directory=location.location_path}});
}

clonecore::Result<CloneSourceGptSnapshotPlan>
build_clone_source_gpt_snapshot_plan(
    const CloneSourceWinReSnapshotRequest& request) {
  using R=clonecore::Result<CloneSourceGptSnapshotPlan>;
  const auto reject=[](){return R::failure({.code=clonecore::ErrorCode::verification_failed,
      .native_code=ERROR_INVALID_DATA,.operation=L"Source GPT NTFS snapshot",
      .message=L"GPTのESP・Windows・回復区画と同じVSS世代の対応を確認できません。 / GPT roles and same-generation NTFS mappings are not verified."});};
  const auto recovery=build_clone_source_winre_snapshot_plan(request);
  if(!recovery)return R::failure(recovery.error());
  const auto& disk=request.reviewed_source;
  if(disk.partition_style!=diskmodel::PartitionStyle::gpt || !disk.is_system_disk ||
      !request.source.source.is_system_disk || !nonzero_guid(disk.disk_identifier) ||
      !request.source.registered_partition_offset)return reject();
  constexpr std::wstring_view efi=L"{C12A7328-F81F-11D2-BA4B-00A0C93EC93B}";
  constexpr std::wstring_view basic=L"{EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}";
  constexpr std::wstring_view winre=L"{DE94BBA4-06D1-4D40-A16A-BFD50179D6AC}";
  const diskmodel::PartitionInfo *esp=nullptr,*windows=nullptr,*recovery_partition=nullptr;
  for(std::size_t i=0;i<disk.partitions.size();++i) {
    const auto& part=disk.partitions[i];
    if(part.style!=diskmodel::PartitionStyle::gpt || part.size_bytes==0 ||
        part.offset_bytes>disk.size_bytes ||
        part.size_bytes>disk.size_bytes-part.offset_bytes ||
        !nonzero_guid(part.identifier))return reject();
    for(std::size_t j=0;j<i;++j)
      if(same(part.identifier,disk.partitions[j].identifier))return reject();
    if(same(part.type,efi)) {
      if(esp) return reject();
      esp=&part;
    }
    if(part.offset_bytes==request.source.windows_partition_offset) {
      if(windows)return reject();
      windows=&part;
    }
    if(part.offset_bytes==*request.source.registered_partition_offset) {
      if(recovery_partition)return reject();
      recovery_partition=&part;
    }
  }
  if(!esp || !windows || !recovery_partition ||
      !same(windows->type,basic) ||
      (recovery_partition!=windows && !same(recovery_partition->type,winre)) ||
      !nonzero_guid(esp->identifier) ||
      !nonzero_guid(windows->identifier) ||
      !nonzero_guid(recovery_partition->identifier) ||
      same(esp->identifier,windows->identifier) ||
      (recovery_partition!=windows &&
       (same(esp->identifier,recovery_partition->identifier) ||
        same(windows->identifier,recovery_partition->identifier))))return reject();
  const auto overlaps=[](const diskmodel::PartitionInfo& left,
                         const diskmodel::PartitionInfo& right) {
    return left.offset_bytes<right.offset_bytes+right.size_bytes &&
        right.offset_bytes<left.offset_bytes+left.size_bytes;
  };
  if(overlaps(*esp,*windows) ||
      (recovery_partition!=windows &&
       (overlaps(*esp,*recovery_partition) ||
        overlaps(*windows,*recovery_partition))) ||
      esp->offset_bytes==request.volumes[0].partition_offset ||
      esp->offset_bytes==request.volumes[1].partition_offset)return reject();
  const auto disk_guid=guid_bytes(disk.disk_identifier);
  const auto windows_guid=guid_bytes(windows->identifier);
  const auto recovery_guid=guid_bytes(recovery_partition->identifier);
  if(!disk_guid || !windows_guid || !recovery_guid)return reject();
  return R::success({.recovery=recovery.value(),
      .registration={.windows_partition=BcdGptPartitionReference{*disk_guid,*windows_guid},
          .recovery_partition=BcdGptPartitionReference{*disk_guid,*recovery_guid},
          .recovery_partition_offset=recovery_partition->offset_bytes,
          .firmware=BcdBootFirmware::uefi,
          .recovery_directory=recovery.value().expected_location.location_path},
      .disk_guid=disk.disk_identifier,
      .esp_partition_guid=esp->identifier,
      .windows_partition_guid=windows->identifier,
      .recovery_partition_guid=recovery_partition->identifier});
}

clonecore::Result<CloneSourceGptCoherence>
bind_clone_source_gpt_snapshot_evidence(
    const CloneSourceWinReSnapshotRequest& request,
    const CloneSourceGptSnapshotEvidence& evidence,
    const std::array<WinReMetadataFile,3>& held_files,
    std::span<const std::byte> held_xml,
    std::span<const std::byte> retained_esp_bcd,const CloneSourceRecoveryXml* recovery_xml) {
  using R=clonecore::Result<CloneSourceGptCoherence>;
  const auto reject=[](){return R::failure({.code=clonecore::ErrorCode::verification_failed,
      .native_code=ERROR_INVALID_DATA,.operation=L"Source GPT recovery coherence",
      .message=L"同じVSS世代のGPT回復入力を照合できません。 / Same-generation GPT recovery inputs are not coherent."});};
  const auto plan=build_clone_source_gpt_snapshot_plan(request);
  if(!plan)return R::failure(plan.error());
  if(!same(evidence.content.snapshot_set_id,request.snapshot_set_id) ||
      !same(evidence.recovery_directory,plan.value().registration.recovery_directory) ||
      !nonzero_guid(evidence.recovery_loader_id))return reject();
  const auto disk=guid_bytes(plan.value().disk_guid);
  const auto esp=guid_bytes(plan.value().esp_partition_guid);
  const auto windows=guid_bytes(plan.value().windows_partition_guid);
  const auto recovery=guid_bytes(plan.value().recovery_partition_guid);
  if(!disk || !esp || !windows || !recovery ||
      evidence.disk_id!=*disk || evidence.esp_partition_id!=*esp ||
      evidence.windows_partition_id!=*windows ||
      evidence.recovery_partition_id!=*recovery)return reject();
  if(request.recovery_xml!=evidence.content.recovery_xml)return reject();
  const auto contents=verify_clone_source_winre_snapshot_content(
      evidence.content,held_files,recovery_xml?&recovery_xml->file:nullptr);
  if(!contents)return R::failure(contents.error());
  if(recovery_xml && !detail::matches_snapshot_xml(recovery_xml->bytes,*request.recovery_xml))
    return reject();
  if(!detail::matches_snapshot_xml(held_xml,evidence.content.files[0]))return reject();
  const auto binding=inspect_enabled_source_winre_registration(
      held_xml,retained_esp_bcd,plan.value().registration);
  if(!binding)return R::failure(binding.error());
  if(!same(binding.value().recovery_loader_guid,evidence.recovery_loader_id) ||
      !same(binding.value().recovery_directory,evidence.recovery_directory))return reject();
  return R::success({plan.value(),binding.value()});
}

clonecore::Result<CloneSourceGptCoherence>
bind_owned_clone_source_gpt_snapshot_evidence(
    const CloneSourceWinReSnapshotRequest& request,
    const CloneSourceGptSnapshotEvidence& evidence,
    ICloneSourceWinReSnapshot& held_ntfs,
    std::span<const std::byte> retained_esp_bcd,
    const CloneSourceSnapshotGuard& owner_guard) {
  using R=clonecore::Result<CloneSourceGptCoherence>;
  const auto reject=[](){return R::failure({.code=clonecore::ErrorCode::verification_failed,
      .native_code=ERROR_INVALID_DATA,.operation=L"Owned GPT recovery snapshot",
      .message=L"所有中のVSS回復入力を確認できません。 / Owned VSS recovery inputs are not verified."});};
  if(!owner_guard)return reject();
  try {
    auto checked=owner_guard();if(!checked)return R::failure(checked.error());
    checked=held_ntfs.revalidate();if(!checked)return R::failure(checked.error());
    auto bound=bind_clone_source_gpt_snapshot_evidence(request,evidence,
        held_ntfs.files(),held_ntfs.xml_snapshot(),retained_esp_bcd,held_ntfs.recovery_xml());
    if(!bound)return bound;
    checked=held_ntfs.revalidate();if(!checked)return R::failure(checked.error());
    checked=owner_guard();if(!checked)return R::failure(checked.error());
    return bound;
  } catch (...) {return reject();}
}
}  // namespace ytec::bootrepair
