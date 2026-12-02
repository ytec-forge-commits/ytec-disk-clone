#include "ytec/vssrequester/asr_esp.h"
#include "asr_esp_internal.h"
#include "ytec/vssrequester/workflow.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <string_view>

namespace ytec::vssrequester {
namespace {
clonecore::Result<AsrEspFileSet> refused() {
  return clonecore::Result<AsrEspFileSet>::failure({
      clonecore::ErrorCode::verification_failed, ERROR_INVALID_DATA,
      L"ASR EFI file set",
      L"EFI取得元のASR情報を確認できません。 / The ASR EFI file set could not be verified."});
}
wchar_t lower(wchar_t c) {return c>=L'A'&&c<=L'Z'?static_cast<wchar_t>(c+32):c;}
bool equal(std::wstring_view a,std::wstring_view b) {
  return a.size()==b.size()&&std::equal(a.begin(),a.end(),b.begin(),
      [](wchar_t x,wchar_t y){return lower(x)==lower(y);});
}
bool guid_text(std::wstring_view s) {
  if(s.size()!=38U||s.front()!=L'{'||s.back()!=L'}')return false;
  bool nonzero=false;
  for(std::size_t i=1;i<37U;++i) {
    if(i==9U||i==14U||i==19U||i==24U){if(s[i]!=L'-')return false;}
    else {const auto c=lower(s[i]);if(!((c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f')))return false;
      nonzero=nonzero||c!=L'0';}
  }
  return nonzero;
}
std::wstring local_volume(std::wstring_view s) {
  constexpr std::wstring_view device=L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume";
  constexpr std::wstring_view volume=L"\\\\?\\Volume";
  if(s.size()>device.size()&&equal(s.substr(0,device.size()),device)) {
    const auto suffix=s.substr(device.size());
    if(suffix.size()>10U||suffix.front()<L'1'||suffix.front()>L'9')return {};
    std::uint64_t value{};
    for(const auto c:suffix){if(c<L'0'||c>L'9')return {};value=value*10U+static_cast<unsigned>(c-L'0');}
    if(value>std::numeric_limits<DWORD>::max())return {};
    return std::wstring(device)+std::wstring(suffix);
  }
  if(s.size()==volume.size()+38U&&equal(s.substr(0,volume.size()),volume)&&guid_text(s.substr(volume.size()))) {
    std::wstring id(s.substr(volume.size()));std::transform(id.begin(),id.end(),id.begin(),lower);
    return std::wstring(volume)+id;
  }
  return {};
}
bool valid_mapping(const SnapshotMapping& m) {
  const std::wstring_view volume=m.original_volume_guid_path;
  constexpr std::wstring_view shadow=L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy";
  const std::wstring_view path=m.snapshot_device_path;
  if(volume.size()!=49U||volume.back()!=L'\\'||
      !equal(volume.substr(0,10),L"\\\\?\\Volume")||!guid_text(volume.substr(10,38))||
      !guid_text(m.snapshot_id)||!guid_text(m.provider_id)||m.creation_timestamp<=0||
      path.size()<=shadow.size()||path.size()>shadow.size()+10U||
      !equal(path.substr(0,shadow.size()),shadow))return false;
  const auto number=path.substr(shadow.size());
  if(number.front()<L'1'||number.front()>L'9')return false;
  std::uint64_t value{};
  for(const auto ch:number){if(ch<L'0'||ch>L'9')return false;value=value*10U+static_cast<unsigned>(ch-L'0');}
  return value<=std::numeric_limits<DWORD>::max();
}
bool writer_observed(std::span<const AsrWriterObservation> rows,
    const GUID& instance,VSS_WRITER_STATE state) {
  if(rows.empty()||rows.size()>256U)return false;
  unsigned matches{};
  for(const auto& row:rows) {
    if(IsEqualGUID(row.writer_id,asr_writer_id)) {
      if(++matches!=1U||!IsEqualGUID(row.instance_id,instance)||row.failure!=S_OK||row.state!=state)return false;
    }else if(IsEqualGUID(row.instance_id,instance))return false;
  }
  return matches==1U;
}
}  // namespace

clonecore::Result<AsrEspFileSet> detail::describe_latched_asr_esp(
    std::wstring_view snapshot_set, std::span<const SnapshotMapping> mappings,
    std::span<const AsrBcdMetadata> metadata,
    std::span<const AsrWriterObservation> after_prepare,
    std::span<const AsrWriterObservation> after_snapshot) {
  if(!guid_text(snapshot_set)||mappings.empty()||mappings.size()>64U||metadata.size()!=1U)return refused();
  auto described=describe_asr_esp_file_set(metadata.front());
  if(!described)return described;
  const auto& instance=metadata.front().instance_id;
  if(!writer_observed(after_prepare,instance,VSS_WS_STABLE)||
      !writer_observed(after_snapshot,instance,VSS_WS_WAITING_FOR_BACKUP_COMPLETE))return refused();
  for(std::size_t i=0;i<mappings.size();++i) {
    const auto& m=mappings[i];
    if(!valid_mapping(m))return refused();
    // A GLOBALROOT alias still needs an independent physical binding later.
    if(equal(std::wstring_view(m.original_volume_guid_path).substr(0,48),described.value().volume_device_path))return refused();
    for(const auto& prior:mappings.first(i)) {
      if(equal(m.original_volume_guid_path,prior.original_volume_guid_path)||
          equal(m.snapshot_id,prior.snapshot_id)||equal(m.snapshot_device_path,prior.snapshot_device_path))return refused();
    }
  }
  return described;
}

clonecore::Result<AsrEspFileSet> describe_asr_esp_for_owned_snapshot(
    const SnapshotCopyContext& c) {
  try {
    if(!c.revalidate_snapshot_generation||!c.revalidate_asr_evidence)return refused();
    const auto active=c.revalidate_snapshot_generation();
    if(!active)return clonecore::Result<AsrEspFileSet>::failure(active.error());
    const auto owned=c.revalidate_asr_evidence(c);
    if(!owned)return clonecore::Result<AsrEspFileSet>::failure(owned.error());
    if(!c.asr_bcd)return refused();
    const auto& e=*c.asr_bcd;
    if(!equal(e.snapshot_set_id,c.snapshot_set_id))return refused();
    auto described=detail::describe_latched_asr_esp(c.snapshot_set_id,c.mappings,e.metadata,
        e.after_prepare,e.after_snapshot);
    if(!described)return described;
    const auto still_owned=c.revalidate_asr_evidence(c);
    if(!still_owned)return clonecore::Result<AsrEspFileSet>::failure(still_owned.error());
    return described;
  }catch(...) {return refused();}
}

clonecore::Result<AsrEspFileSet> describe_asr_esp_file_set(const AsrBcdMetadata& m) {
  try {
    if(!IsEqualGUID(m.writer_id,asr_writer_id)||IsEqualGUID(m.instance_id,GUID_NULL)||
        m.usage!=VSS_UT_BOOTABLESYSTEMSTATE||m.source!=VSS_ST_OTHER||m.excluded_file_count!=0U||
        m.bcd_components.size()!=1U)return refused();
    const auto& c=m.bcd_components[0];
    if(c.logical_path!=L"BCD"||c.name!=L"BCD"||c.type!=VSS_CT_FILEGROUP||!c.selectable||
        c.flags!=0U||c.database_count!=0U||c.log_count!=0U||c.dependency_count!=0U||c.files.size()!=1U)return refused();
    const auto& f=c.files[0];
    // Deliberately limited to the observed EFI profile. Unknown flags and all
    // snapshot-required variants must not silently become live-read plans.
    if(f.filespec!=L"*.*"||!f.recursive||!f.alternate_location.empty()||
        f.backup_type_mask!=VSS_FSBT_ALL_BACKUP_REQUIRED||f.directory.size()>256U)return refused();
    constexpr std::wstring_view subtree=L"\\EFI\\Microsoft\\Boot";
    const std::wstring_view path=f.directory;
    if(path.size()<=subtree.size()||!equal(path.substr(path.size()-subtree.size()),subtree))return refused();
    auto root=local_volume(path.substr(0,path.size()-subtree.size()));
    if(root.empty())return refused();
    auto directory=root+std::wstring(subtree);
    return clonecore::Result<AsrEspFileSet>::success({std::move(root),std::move(directory)});
  } catch(...) {return refused();}
}
}  // namespace ytec::vssrequester
