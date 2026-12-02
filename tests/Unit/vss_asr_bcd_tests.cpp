#include "ytec/vssrequester/asr_bcd.h"
#include "ytec/vssrequester/workflow.h"
#include <functional>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec::vssrequester;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
constexpr GUID instance{0x12345678,0x1234,0x1234,{1,2,3,4,5,6,7,8}};
// Only VSS's ownership/lease boundary is replaced. Semantic validation is the
// real production function; relatching malformed observations below lets those
// tests reach its validation rather than pass solely due to this test double.
void pin_observations(SnapshotCopyContext& c) {
  c.revalidate_asr_evidence=[set=c.snapshot_set_id,mappings=c.mappings,evidence=c.asr_bcd](const SnapshotCopyContext& observed) {
    if(observed.snapshot_set_id!=set || observed.mappings!=mappings || observed.asr_bcd!=evidence)
      return ytec::clonecore::Status::failure({ytec::clonecore::ErrorCode::identity_mismatch,
          ERROR_INVALID_DATA,L"owned epoch",L"changed epoch"});
    return ytec::clonecore::success_status();
  };
}
SnapshotCopyContext context() {
  SnapshotCopyContext c;
  c.snapshot_set_id=L"{aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa}";
  c.mappings.push_back({L"\\\\?\\Volume{c559044f-0000-0000-0000-100000000000}\\",
      L"{bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb}",
      L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy7",
      L"{cccccccc-cccc-cccc-cccc-cccccccccccc}",1001});
  c.revalidate_snapshot_generation=[] {return ytec::clonecore::success_status();};
  // Manually specified synthetic copy of the observed Win10 BCD descriptor.
  // The real validator must reject any loss of its snapshot/Writer bindings.
  c.asr_bcd=AsrBcdSnapshotEvidence{c.snapshot_set_id,
      {{asr_writer_id,instance,VSS_UT_BOOTABLESYSTEMSTATE,VSS_ST_OTHER,0,
          {{L"BCD",L"BCD",VSS_CT_FILEGROUP,false,0,0,0,0,
              {{L"\\\\?\\Volume{c559044f-0000-0000-0000-100000000000}\\Boot",
                  L"*.*",L"",true,0x0f0f}}}}}},
      {{asr_writer_id,instance,VSS_WS_STABLE,S_OK}},
      {{asr_writer_id,instance,VSS_WS_WAITING_FOR_BACKUP_COMPLETE,S_OK}}};
  pin_observations(c);
  return c;
}
void accepts_same_epoch_and_rechecks_live_generation() {
  auto c=context(); int calls=0;
  c.revalidate_snapshot_generation=[&] {++calls;return ytec::clonecore::success_status();};
  check(validate_asr_ntfs_bcd_snapshot(c,c.mappings[0]).has_value(),
      "Same-requester ASR BCD metadata and both successful Writer observations must be accepted");
  check(calls>=1,"Metadata alone must not replace the live snapshot capability");
  c.asr_bcd->after_snapshot[0].state=VSS_WS_STABLE;
  pin_observations(c);
  check(validate_asr_ntfs_bcd_snapshot(c,c.mappings[0]).has_value(),
      "Stable post-snapshot Writer is valid");
}
void rejects_metadata_substitution_and_ambiguous_descriptors() {
  using Change=std::function<void(AsrBcdSnapshotEvidence&)>;
  const Change changes[]={
    [](auto& e){e.metadata.clear();},
    [](auto& e){e.metadata.push_back(e.metadata[0]);},
    [](auto& e){e.metadata[0].writer_id=GUID_NULL;},
    [](auto& e){e.metadata[0].instance_id=GUID_NULL;},
    [](auto& e){e.metadata[0].usage=VSS_UT_USERDATA;},
    [](auto& e){e.metadata[0].source=VSS_ST_TRANSACTEDDB;},
    [](auto& e){e.metadata[0].excluded_file_count=1;},
    [](auto& e){e.metadata[0].bcd_components.clear();},
    [](auto& e){auto& m=e.metadata[0];m.bcd_components.push_back(m.bcd_components[0]);},
    [](auto& e){e.metadata[0].bcd_components[0].logical_path=L"Other";},
    [](auto& e){e.metadata[0].bcd_components[0].name=L"Other";},
    [](auto& e){e.metadata[0].bcd_components[0].type=VSS_CT_DATABASE;},
    [](auto& e){e.metadata[0].bcd_components[0].selectable=true;},
    [](auto& e){e.metadata[0].bcd_components[0].flags=4;},
    [](auto& e){e.metadata[0].bcd_components[0].database_count=1;},
    [](auto& e){e.metadata[0].bcd_components[0].log_count=1;},
    [](auto& e){e.metadata[0].bcd_components[0].dependency_count=1;},
    [](auto& e){e.metadata[0].bcd_components[0].files.clear();},
    [](auto& e){auto& f=e.metadata[0].bcd_components[0].files;f.push_back(f[0]);},
    [](auto& e){e.metadata[0].bcd_components[0].files[0].directory=L"C:\\Boot";},
    [](auto& e){e.metadata[0].bcd_components[0].files[0].directory+=L"\\..\\Boot";},
    [](auto& e){e.metadata[0].bcd_components[0].files[0].directory+=std::wstring(1,L'\0');},
    [](auto& e){e.metadata[0].bcd_components[0].files[0].filespec=L"BCD.log";},
    [](auto& e){e.metadata[0].bcd_components[0].files[0].alternate_location=L"C:\\Boot";},
    [](auto& e){e.metadata[0].bcd_components[0].files[0].recursive=false;},
    [](auto& e){e.metadata[0].bcd_components[0].files[0].backup_type_mask=0xf0e;},
    [](auto& e){e.metadata[0].bcd_components[0].files[0].backup_type_mask=0xe0f;},
    [](auto& e){e.metadata[0].bcd_components[0].files[0].backup_type_mask|=0x10000;},
    [](auto& e){e.snapshot_set_id=L"{dddddddd-dddd-dddd-dddd-dddddddddddd}";}
  };
  for(const auto& change:changes) {auto c=context();change(*c.asr_bcd);pin_observations(c);
    check(!validate_asr_ntfs_bcd_snapshot(c,c.mappings[0]),"Ambiguous or foreign metadata must be refused");}
}
void rejects_missing_changed_duplicate_or_failed_writer_at_either_stage() {
  for(int stage=0;stage<2;++stage) for(int mode=0;mode<9;++mode) {
    auto c=context();auto& observations=stage==0?c.asr_bcd->after_prepare:c.asr_bcd->after_snapshot;
    if(mode==0)observations.clear();
    if(mode==1)observations[0].writer_id=GUID_NULL;
    if(mode==2)observations[0].instance_id.Data1++;
    if(mode==3)observations[0].failure=E_FAIL;
    if(mode==4)observations[0].failure=S_FALSE;
    if(mode==5)observations[0].state=VSS_WS_UNKNOWN;
    if(mode==6)observations[0].state=VSS_WS_FAILED_AT_FREEZE;
    if(mode==7)observations.push_back(observations[0]);
    if(mode==8){auto other=observations[0];other.writer_id.Data1++;observations.push_back(other);}
    pin_observations(c);
    check(!validate_asr_ntfs_bcd_snapshot(c,c.mappings[0]),"Both stages must bind one successful ASR instance");
  }
}
void rejects_foreign_mapping_and_unavailable_capability() {
  for(int mode=0;mode<15;++mode) {
    auto c=context();auto system=c.mappings[0];
    if(mode==0)c.asr_bcd.reset();
    if(mode==1)c.revalidate_snapshot_generation={};
    if(mode==2)c.revalidate_snapshot_generation=[]() -> ytec::clonecore::Status {throw std::runtime_error("expired");};
    if(mode==3)c.revalidate_snapshot_generation=[] {return ytec::clonecore::Status::failure(
        {ytec::clonecore::ErrorCode::access_denied,ERROR_INVALID_HANDLE,L"expired",L"expired"});};
    if(mode==4)system.original_volume_guid_path[12]=L'd';
    if(mode==5)system.snapshot_id[1]=L'd';
    if(mode==6)system.snapshot_device_path+=L"8";
    if(mode==7)system.provider_id[1]=L'd';
    if(mode==8)system.creation_timestamp++;
    if(mode==9)c.mappings.clear();
    if(mode==10)c.mappings.push_back(c.mappings[0]);
    if(mode==11)c.snapshot_set_id=std::wstring(38,L'0');
    if(mode==12)c.revalidate_asr_evidence={};
    if(mode==13)c.revalidate_asr_evidence=[](const auto&) -> ytec::clonecore::Status {
      throw std::runtime_error("expired ASR owner");};
    if(mode==14)c.revalidate_asr_evidence=[](const auto&) {return ytec::clonecore::Status::failure(
        {ytec::clonecore::ErrorCode::access_denied,ERROR_INVALID_HANDLE,L"expired",L"expired"});};
    check(!validate_asr_ntfs_bcd_snapshot(c,system),"Foreign mappings and expired authority must fail closed");
  }
}
void rejects_coherent_substitution_of_the_whole_epoch() {
  for(int mode=0;mode<4;++mode) {
    auto c=context();
    if(mode==0)c.snapshot_set_id=c.asr_bcd->snapshot_set_id=L"{dddddddd-dddd-dddd-dddd-dddddddddddd}";
    if(mode==1) {
      c.mappings[0].original_volume_guid_path=L"\\\\?\\Volume{dddddddd-dddd-dddd-dddd-dddddddddddd}\\";
      c.mappings[0].snapshot_id=L"{eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee}";
      c.mappings[0].snapshot_device_path=L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy8";
      c.asr_bcd->metadata[0].bcd_components[0].files[0].directory=c.mappings[0].original_volume_guid_path+L"Boot";
    }
    if(mode==2) {
      c.asr_bcd->metadata[0].instance_id.Data1++;
      c.asr_bcd->after_prepare[0].instance_id=c.asr_bcd->metadata[0].instance_id;
      c.asr_bcd->after_snapshot[0].instance_id=c.asr_bcd->metadata[0].instance_id;
    }
    if(mode==3)c.asr_bcd->after_snapshot[0].state=VSS_WS_STABLE;
    check(!validate_asr_ntfs_bcd_snapshot(c,c.mappings[0]),
        "A self-consistent substituted set, mapping, Writer instance or status must not replace the owner's observation");
  }
}
}  // namespace
int main() {
  unsigned failed=0;
  const std::pair<const char*,void(*)()> tests[]={
    {"same epoch",accepts_same_epoch_and_rechecks_live_generation},
    {"metadata refusals",rejects_metadata_substitution_and_ambiguous_descriptors},
    {"writer refusals",rejects_missing_changed_duplicate_or_failed_writer_at_either_stage},
    {"mapping and lifetime",rejects_foreign_mapping_and_unavailable_capability},
    {"whole epoch substitution",rejects_coherent_substitution_of_the_whole_epoch}};
  for(const auto& [name,test]:tests)try{test();std::cout<<"PASS "<<name<<'\n';}
    catch(const std::exception& e){++failed;std::cerr<<"FAIL "<<name<<": "<<e.what()<<'\n';}
  return failed==0?0:1;
}
