#include "ytec/vssrequester/asr_bcd.h"
#include "ytec/vssrequester/workflow.h"
#include <algorithm>
#include <string_view>

namespace ytec::vssrequester {
namespace {
clonecore::Status refused() {
  return clonecore::Status::failure({clonecore::ErrorCode::verification_failed,
      ERROR_INVALID_DATA, L"ASR BCD snapshot",
      L"同じSnapshot処理のASR・BCD情報を確認できません。 / ASR and BCD evidence does not match the snapshot operation."});
}
bool equal_id(std::wstring_view a, std::wstring_view b) {
  return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](wchar_t x,wchar_t y) {
    const auto lower=[](wchar_t c){return c>=L'A'&&c<=L'Z'?c+(L'a'-L'A'):c;};
    return lower(x)==lower(y);
  });
}
bool guid_text(std::wstring_view s) {
  if(s.size()!=38 || s.front()!=L'{' || s.back()!=L'}')return false;
  bool nonzero=false;
  for(std::size_t i=1;i<37;++i) {
    if(i==9 || i==14 || i==19 || i==24) {if(s[i]!=L'-')return false;}
    else {
      const auto c=s[i];
      if(!((c>=L'0'&&c<=L'9') || (c>=L'a'&&c<=L'f') || (c>=L'A'&&c<=L'F')))return false;
      nonzero=nonzero || c!=L'0';
    }
  }
  return nonzero;
}
bool volume_path(std::wstring_view s) {
  return s.size()==49 && equal_id(s.substr(0,10),L"\\\\?\\Volume") &&
      guid_text(s.substr(10,38)) && s.back()==L'\\';
}
bool mapping_valid(const SnapshotMapping& m) {
  constexpr std::wstring_view prefix=L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy";
  const auto& p=m.snapshot_device_path;
  return volume_path(m.original_volume_guid_path) && guid_text(m.snapshot_id) && guid_text(m.provider_id) &&
      m.creation_timestamp>0 && p.size()>prefix.size() && p.size()<=prefix.size()+20 &&
      equal_id(std::wstring_view(p).substr(0,prefix.size()),prefix) &&
      p[prefix.size()]>=L'1' && p[prefix.size()]<=L'9' &&
      std::all_of(p.begin()+static_cast<std::ptrdiff_t>(prefix.size()),p.end(),
          [](wchar_t c){return c>=L'0'&&c<=L'9';});
}
bool same_mapping(const SnapshotMapping& a,const SnapshotMapping& b) {
  return equal_id(a.original_volume_guid_path,b.original_volume_guid_path) && equal_id(a.snapshot_id,b.snapshot_id) &&
      equal_id(a.snapshot_device_path,b.snapshot_device_path) && equal_id(a.provider_id,b.provider_id) &&
      a.creation_timestamp==b.creation_timestamp;
}
bool writer_observed(const std::vector<AsrWriterObservation>& observations,
    const GUID& instance_id,bool after_snapshot) {
  if(observations.empty() || observations.size()>256)return false;
  unsigned matches=0;
  for(const auto& o:observations) {
    if(IsEqualGUID(o.writer_id,asr_writer_id)) {
      ++matches;
      if(!IsEqualGUID(o.instance_id,instance_id) || o.failure!=S_OK ||
          !(o.state==VSS_WS_STABLE || (after_snapshot && o.state==VSS_WS_WAITING_FOR_BACKUP_COMPLETE)))return false;
    } else if(IsEqualGUID(o.instance_id,instance_id))return false;
  }
  return matches==1;
}
}  // namespace

clonecore::Status validate_asr_ntfs_bcd_snapshot(
    const SnapshotCopyContext& c, const SnapshotMapping& system) {
  try {
    if(!c.revalidate_snapshot_generation || !c.revalidate_asr_evidence)return refused();
    const auto active=c.revalidate_snapshot_generation();
    if(!active)return active;
    const auto owned=c.revalidate_asr_evidence(c);
    if(!owned)return owned;
    if(!c.asr_bcd || !guid_text(c.snapshot_set_id) || !mapping_valid(system) ||
        c.mappings.empty() || c.mappings.size()>64)return refused();
    const auto& e=*c.asr_bcd;
    if(!equal_id(e.snapshot_set_id,c.snapshot_set_id) || e.metadata.size()!=1)return refused();
    const auto& m=e.metadata[0];
    if(!IsEqualGUID(m.writer_id,asr_writer_id) || IsEqualGUID(m.instance_id,GUID_NULL) ||
        m.usage!=VSS_UT_BOOTABLESYSTEMSTATE || m.source!=VSS_ST_OTHER || m.excluded_file_count!=0 ||
        m.bcd_components.size()!=1)return refused();
    const auto& component=m.bcd_components[0];
    if(component.logical_path!=L"BCD" || component.name!=L"BCD" || component.type!=VSS_CT_FILEGROUP ||
        component.selectable || component.flags!=0 || component.database_count!=0 ||
        component.log_count!=0 || component.dependency_count!=0 || component.files.size()!=1)return refused();
    const auto& file=component.files[0];
    constexpr DWORD required=VSS_FSBT_FULL_BACKUP_REQUIRED|VSS_FSBT_FULL_SNAPSHOT_REQUIRED;
    constexpr DWORD allowed=VSS_FSBT_ALL_BACKUP_REQUIRED|VSS_FSBT_ALL_SNAPSHOT_REQUIRED;
    if(!equal_id(file.directory,system.original_volume_guid_path+L"Boot") ||
        file.filespec!=L"*.*" || !file.alternate_location.empty() || !file.recursive ||
        (file.backup_type_mask&required)!=required || (file.backup_type_mask&~allowed)!=0)return refused();
    if(!writer_observed(e.after_prepare,m.instance_id,false) || !writer_observed(e.after_snapshot,m.instance_id,true))return refused();
    unsigned system_count=0;
    for(std::size_t i=0;i<c.mappings.size();++i) {
      const auto& mapping=c.mappings[i];
      if(!mapping_valid(mapping))return refused();
      if(same_mapping(mapping,system))++system_count;
      for(std::size_t j=0;j<i;++j) {
        const auto& other=c.mappings[j];
        if(equal_id(mapping.original_volume_guid_path,other.original_volume_guid_path) ||
            equal_id(mapping.snapshot_id,other.snapshot_id) ||
            equal_id(mapping.snapshot_device_path,other.snapshot_device_path))return refused();
      }
    }
    if(system_count!=1)return refused();
    return c.revalidate_asr_evidence(c);
  } catch(...) {return refused();}
}
}  // namespace ytec::vssrequester
