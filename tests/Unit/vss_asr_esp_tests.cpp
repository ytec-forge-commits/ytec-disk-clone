#include "ytec/vssrequester/asr_esp.h"
#include "ytec/vssrequester/workflow.h"
#include <functional>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ytec::vssrequester;
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
AsrBcdMetadata metadata() {
  // Literal synthetic instance and the independently observed v1137 EFI descriptor.
  return {asr_writer_id,{0x12345678,0x1234,0x1234,{1,2,3,4,5,6,7,8}},
      VSS_UT_BOOTABLESYSTEMSTATE,VSS_ST_OTHER,0,
      {{L"BCD",L"BCD",VSS_CT_FILEGROUP,true,0,0,0,0,
          {{L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3\\EFI\\Microsoft\\Boot",
              L"*.*",L"",true,0x0f}}}}};
}
// Replace only the OS/requester ownership boundary. Relatch malformed values
// in semantic tests so success cannot depend on a test double rejecting them.
void pin(SnapshotCopyContext& c) {
  c.revalidate_asr_evidence=[set=c.snapshot_set_id,mappings=c.mappings,evidence=c.asr_bcd](const auto& observed){
    if(observed.snapshot_set_id!=set||observed.mappings!=mappings||observed.asr_bcd!=evidence)
      return ytec::clonecore::Status::failure({ytec::clonecore::ErrorCode::identity_mismatch,
          ERROR_INVALID_DATA,L"owner",L"substitution"});
    return ytec::clonecore::success_status();
  };
}
SnapshotCopyContext context() {
  SnapshotCopyContext c;
  c.snapshot_set_id=L"{aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa}";
  c.mappings={{L"\\\\?\\Volume{bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb}\\",
      L"{cccccccc-cccc-cccc-cccc-cccccccccccc}",
      L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy7",
      L"{dddddddd-dddd-dddd-dddd-dddddddddddd}",1001}};
  c.revalidate_snapshot_generation=[] {return ytec::clonecore::success_status();};
  const auto m=metadata();
  c.asr_bcd=AsrBcdSnapshotEvidence{c.snapshot_set_id,{m},
      {{asr_writer_id,m.instance_id,VSS_WS_STABLE,S_OK}},
      {{asr_writer_id,m.instance_id,VSS_WS_WAITING_FOR_BACKUP_COMPLETE,S_OK}}};
  pin(c);
  return c;
}
void accepts_owned_efi_description_but_never_an_esp_snapshot() {
  auto c=context();
  const auto result=describe_asr_esp_for_owned_snapshot(c);
  check(result.has_value(),"The observed participating EFI writer may describe a live ESP in its owned callback");
  check(result.value().volume_device_path==L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3",
      "Return the live ESP alias rather than fabricating a snapshot device");
  c.asr_bcd->after_snapshot[0].state=VSS_WS_STABLE;pin(c);
  check(!describe_asr_esp_for_owned_snapshot(c),"Stable alone must not establish this EFI profile's post-snapshot participation");
}
void rejects_missing_expired_or_replaced_owner() {
  const std::function<void(SnapshotCopyContext&)> changes[]={
    [](auto& c){c.revalidate_snapshot_generation={};},
    [](auto& c){c.revalidate_asr_evidence={};},
    [](auto& c){c.revalidate_snapshot_generation=[]()->ytec::clonecore::Status{throw std::runtime_error("expired");};},
    [](auto& c){c.revalidate_asr_evidence=[](const auto&)->ytec::clonecore::Status{throw std::runtime_error("expired");};},
    [](auto& c){c.snapshot_set_id=c.asr_bcd->snapshot_set_id=L"{eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee}";},
    [](auto& c){c.mappings[0].snapshot_id=L"{eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee}";c.mappings[0].creation_timestamp++;},
    [](auto& c){auto& e=*c.asr_bcd;e.metadata[0].instance_id.Data1++;e.after_prepare[0].instance_id=e.metadata[0].instance_id;e.after_snapshot[0].instance_id=e.metadata[0].instance_id;}
  };
  for(const auto& change:changes){auto c=context();change(c);
    check(!describe_asr_esp_for_owned_snapshot(c),"Expired or coherently replaced owner must refuse live ESP description");}
  auto c=context();unsigned calls=0;
  c.revalidate_asr_evidence=[&](const auto&){
    if(++calls==1)return ytec::clonecore::success_status();
    return ytec::clonecore::Status::failure({ytec::clonecore::ErrorCode::access_denied,ERROR_INVALID_HANDLE,L"lease",L"expired"});};
  check(!describe_asr_esp_for_owned_snapshot(c),"A lease lost during validation must not yield an accepted ESP description");
}
void rejects_invalid_owned_epoch_even_when_the_owner_latched_it() {
  const std::function<void(SnapshotCopyContext&)> changes[]={
    [](auto& c){c.asr_bcd.reset();},
    [](auto& c){c.snapshot_set_id=L"{00000000-0000-0000-0000-000000000000}";c.asr_bcd->snapshot_set_id=c.snapshot_set_id;},
    [](auto& c){c.asr_bcd->snapshot_set_id=L"{eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee}";},
    [](auto& c){c.asr_bcd->metadata.clear();},
    [](auto& c){c.asr_bcd->metadata.push_back(c.asr_bcd->metadata[0]);},
    [](auto& c){c.asr_bcd->metadata[0].bcd_components[0].files[0].backup_type_mask=0xf0f;},
    [](auto& c){c.mappings.clear();},
    [](auto& c){c.mappings.push_back(c.mappings[0]);},
    [](auto& c){c.mappings[0].original_volume_guid_path=L"C:\\";},
    [](auto& c){c.mappings[0].snapshot_id=L"{00000000-0000-0000-0000-000000000000}";},
    [](auto& c){c.mappings[0].provider_id=L"invalid";},
    [](auto& c){c.mappings[0].creation_timestamp=0;},
    [](auto& c){c.mappings[0].snapshot_device_path=L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3";},
    [](auto& c){c.mappings[0].snapshot_device_path+=L"\\..\\";},
    [](auto& c){c.asr_bcd->metadata[0].bcd_components[0].files[0].directory=c.mappings[0].original_volume_guid_path+L"EFI\\Microsoft\\Boot";}
  };
  for(const auto& change:changes){auto c=context();change(c);pin(c);
    check(!describe_asr_esp_for_owned_snapshot(c),"Invalid owned epoch or a live ESP conflated with a snapshotted NTFS volume must be refused");}
  for(int stage=0;stage<2;++stage)for(int mode=0;mode<7;++mode){
    auto c=context();auto& rows=stage==0?c.asr_bcd->after_prepare:c.asr_bcd->after_snapshot;
    if(mode==0)rows.clear();
    if(mode==1)rows[0].instance_id.Data1++;
    if(mode==2)rows[0].failure=S_FALSE;
    if(mode==3)rows[0].state=VSS_WS_FAILED_AT_FREEZE;
    if(mode==4)rows.push_back(rows[0]);
    if(mode==5){auto row=rows[0];row.writer_id.Data1++;rows.push_back(row);}
    if(mode==6)rows[0].writer_id=GUID_NULL;
    pin(c);check(!describe_asr_esp_for_owned_snapshot(c),"Both ASR observations require one healthy identical instance");
  }
}
void accepts_local_efi_alias_without_granting_snapshot_authority() {
  auto m=metadata();
  const auto result=describe_asr_esp_file_set(m);
  check(result.has_value(),"Observed EFI live-backup descriptor must be describable");
  check(result.value().volume_device_path==L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3",
      "Return only the local volume root; never a directory or source disk number");
  check(result.value().bcd_directory==L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3\\EFI\\Microsoft\\Boot",
      "Retain the exact EFI BCD subtree");
  m.bcd_components[0].files[0].directory=L"\\\\?\\volume{C559044F-0000-0000-0000-100000000000}\\efi\\MICROSOFT\\boot";
  const auto volume=describe_asr_esp_file_set(m);
  check(volume.has_value(),"Canonical local volume GUID form must be describable");
  check(volume.value().volume_device_path==L"\\\\?\\Volume{c559044f-0000-0000-0000-100000000000}",
      "Normalize only ASCII case; retain the volume GUID identity");
  check(volume.value().bcd_directory==L"\\\\?\\Volume{c559044f-0000-0000-0000-100000000000}\\EFI\\Microsoft\\Boot",
      "Return a fixed canonical subtree");
}
void rejects_untrusted_or_ambiguous_metadata() {
  const std::function<void(AsrBcdMetadata&)> changes[]={
    [](auto& m){m.writer_id=GUID_NULL;}, [](auto& m){m.instance_id=GUID_NULL;},
    [](auto& m){m.usage=VSS_UT_USERDATA;}, [](auto& m){m.source=VSS_ST_TRANSACTEDDB;},
    [](auto& m){m.excluded_file_count=1;}, [](auto& m){m.bcd_components.clear();},
    [](auto& m){m.bcd_components.push_back(m.bcd_components[0]);},
    [](auto& m){m.bcd_components[0].logical_path=L"Other";},
    [](auto& m){m.bcd_components[0].name=L"Other";},
    [](auto& m){m.bcd_components[0].type=VSS_CT_DATABASE;},
    [](auto& m){m.bcd_components[0].selectable=false;},
    [](auto& m){m.bcd_components[0].flags=4;},
    [](auto& m){m.bcd_components[0].database_count=1;},
    [](auto& m){m.bcd_components[0].log_count=1;},
    [](auto& m){m.bcd_components[0].dependency_count=1;},
    [](auto& m){m.bcd_components[0].files.clear();},
    [](auto& m){auto& f=m.bcd_components[0].files;f.push_back(f[0]);},
    [](auto& m){m.bcd_components[0].files[0].filespec=L"BCD";},
    [](auto& m){m.bcd_components[0].files[0].recursive=false;},
    [](auto& m){m.bcd_components[0].files[0].alternate_location=L"C:\\Boot";}
  };
  for(const auto& change:changes){auto m=metadata();change(m);
    check(!describe_asr_esp_file_set(m),"Malformed or foreign ASR metadata must not yield an EFI alias");}
  for(const DWORD mask:{0U,0x0eU,0x10U,0xf0fU,0x10fU,0x8000000fU}) {
    auto m=metadata();m.bcd_components[0].files[0].backup_type_mask=mask;
    check(!describe_asr_esp_file_set(m),"Missing/unknown/snapshot-required mask must not authorize live-file description");
  }
}
void rejects_paths_that_could_escape_or_hide_another_target() {
  const wchar_t* paths[]={L"",L"C:\\EFI\\Microsoft\\Boot",L"\\\\server\\share\\EFI\\Microsoft\\Boot",
    L"%SystemRoot%\\EFI\\Microsoft\\Boot",L"\\\\.\\PhysicalDrive0\\EFI\\Microsoft\\Boot",
    L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume0\\EFI\\Microsoft\\Boot",
    L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume03\\EFI\\Microsoft\\Boot",
    L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume4294967296\\EFI\\Microsoft\\Boot",
    L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3x\\EFI\\Microsoft\\Boot",
    L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3\\EFI\\Microsoft\\Boot\\",
    L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3\\EFI\\Microsoft\\Boot:stream",
    L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3\\EFI\\Microsoft\\..\\Boot",
    L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3\\Boot",
    L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume3/EFI/Microsoft/Boot",
    L"\\\\?\\Volume{00000000-0000-0000-0000-000000000000}\\EFI\\Microsoft\\Boot",
    L"\\\\?\\Volume{c559044f_0000-0000-0000-100000000000}\\EFI\\Microsoft\\Boot"};
  for(const auto* path:paths){auto m=metadata();m.bcd_components[0].files[0].directory=path;
    check(!describe_asr_esp_file_set(m),"Unbound, nonlocal or noncanonical device path must be refused");}
  auto m=metadata();m.bcd_components[0].files[0].directory+=std::wstring(1,L'\0');
  check(!describe_asr_esp_file_set(m),"Embedded/terminal NUL must not truncate the checked path");
  m=metadata();m.bcd_components[0].files[0].directory=std::wstring(65536,L'A');
  check(!describe_asr_esp_file_set(m),"Unbounded path must be refused");
}
}  // namespace
int main() {
  unsigned failed=0;
  const std::pair<const char*,void(*)()> tests[]={
    {"local EFI aliases",accepts_local_efi_alias_without_granting_snapshot_authority},
    {"metadata and mask refusal",rejects_untrusted_or_ambiguous_metadata},
    {"path confinement",rejects_paths_that_could_escape_or_hide_another_target},
    {"owned live EFI description",accepts_owned_efi_description_but_never_an_esp_snapshot},
    {"owner expiry and substitution",rejects_missing_expired_or_replaced_owner},
    {"owned epoch semantics",rejects_invalid_owned_epoch_even_when_the_owner_latched_it}};
  for(const auto& [name,test]:tests)try{test();std::cout<<"PASS "<<name<<'\n';}
    catch(const std::exception& e){++failed;std::cerr<<"FAIL "<<name<<": "<<e.what()<<'\n';}
  return failed==0?0:1;
}
