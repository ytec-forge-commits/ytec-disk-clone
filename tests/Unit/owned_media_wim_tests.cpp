#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace media=ytec::mediabuilder;
void check(bool ok,const char* message){if(!ok){throw std::runtime_error(message);}}
// Double replaces only the external mounted-image query. Owner creation,
// file identities, source hash, file opens and path holds are native.
class Mounts final : public media::IWimMountInspector {
 public:
  ytec::clonecore::Status close() override{return ytec::clonecore::success_status();}
  std::vector<media::MountedMediaWimObservation> rows;
  bool fails{};
  bool unknown{};
  unsigned queries{};
  ytec::clonecore::Result<std::vector<media::MountedMediaWimObservation>> inspect() override {
    ++queries;
    if(unknown){return decltype(inspect())::failure({.code=ytec::clonecore::ErrorCode::internal_error,
        .native_code=ERROR_INVALID_STATE,.operation=L"Synthetic SDK memory release unknown",.message=L"unknown"});}
    if(fails){return decltype(inspect())::failure({.code=ytec::clonecore::ErrorCode::query_failed,
        .native_code=ERROR_ACCESS_DENIED,.operation=L"Synthetic external DISM query",.message=L"unknown"});}
    return decltype(inspect())::success(rows);
  }
};
void ownership_file_identity_and_mount_binding() {
  const auto base=std::filesystem::current_path()/
      (L"owned-wim-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
  auto created=media::create_owned_media_wim_work_area(base);
  check(created.has_value(),"new native work area must be owned");
  auto owner=created.take_value();
  HANDLE token{};TOKEN_ELEVATION elevated{};DWORD returned{};
  check(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)!=FALSE,"test token query");
  ytec::clonecore::UniqueHandle token_hold(token);
  check(GetTokenInformation(token,TokenElevation,&elevated,sizeof(elevated),&returned)!=FALSE,"test elevation query");
  if(!elevated.TokenIsElevated) {
    const auto denied=media::make_windows_wim_mount_inspector(media::AdkCandidateReport{},owner);
    check(!denied && denied.error().native_code==ERROR_ELEVATION_REQUIRED,"native DISM query must reject unelevated execution without UAC");
  }
  auto duplicate=media::create_owned_media_wim_work_area(base);
  check(!duplicate && duplicate.error().native_code==ERROR_ALREADY_EXISTS,"existing root must never be adopted");
  Mounts query;
  check(!owner->revalidate_mounted_wim(query) && query.queries==0U,"unsealed working file must not query/authorize a mount");
  check(!owner->reserve_servicing(),"unsealed owner must not reserve a servicing session");
  check(!owner->hold_quiescent_wim_for_reading(),"unsealed owner is not a media input");
  std::filesystem::create_directories(owner->wim_path().parent_path());
  std::filesystem::create_directory(owner->mount_path());
  // SHA-256 of ASCII abc, independently published known answer.
  {std::ofstream wim(owner->wim_path(),std::ios::binary);wim<<"abc";}
  media::StagedMediaWimSeal seal{.bytes=3U,.sha256={
      std::byte{0xba},std::byte{0x78},std::byte{0x16},std::byte{0xbf},std::byte{0x8f},std::byte{0x01},std::byte{0xcf},std::byte{0xea},
      std::byte{0x41},std::byte{0x41},std::byte{0x40},std::byte{0xde},std::byte{0x5d},std::byte{0xae},std::byte{0x22},std::byte{0x23},
      std::byte{0xb0},std::byte{0x03},std::byte{0x61},std::byte{0xa3},std::byte{0x96},std::byte{0x17},std::byte{0x7a},std::byte{0x9c},
      std::byte{0xb4},std::byte{0x10},std::byte{0xff},std::byte{0x61},std::byte{0xf2},std::byte{0x00},std::byte{0x15},std::byte{0xad}}};
  auto wrong=seal;wrong.sha256[0]=std::byte{0};
  check(!owner->capture_staged_wim(wrong),"wrong base-WIM hash must not seal the staged object");
  const auto alias=base/L"working-wim-alias.wim";
  if(CreateHardLinkW(alias.c_str(),owner->wim_path().c_str(),nullptr)) {
    check(!owner->capture_staged_wim(seal),"a hardlinked working WIM must not become an owned servicing object");
    check(DeleteFileW(alias.c_str())!=FALSE,"remove only the exact synthetic hardlink");
  } else {
    check(GetLastError()==ERROR_NOT_SUPPORTED || GetLastError()==ERROR_INVALID_FUNCTION,"hardlink characterization must run or have a known unsupported filesystem");
    std::cout<<"NOT RUN: native hardlink case unsupported on this filesystem\n";
  }
  check(owner->capture_staged_wim(seal).has_value(),"same held staged bytes must be sealed");
  check(!owner->hold_quiescent_wim_for_reading(),"servicing hold must be released before media reads");
  check(!owner->capture_staged_wim(seal),"staged owner cannot be rebound to a second object");
  {
    ytec::clonecore::UniqueHandle owner_only_deletion(CreateFileW(owner->wim_path().c_str(),DELETE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(!owner_only_deletion.valid() && GetLastError()==ERROR_SHARING_VIOLATION,
        "owner alone must prevent deletion before a servicing opener exists");
  }
  // Real DISM characterization rejects a retained write-data handle, while a
  // read handle permitting writers is compatible. Reproduce a servicing open
  // which denies write sharing; retain identity/delete exclusion throughout.
  // This performs no synthetic content write, but exercises native sharing.
  ytec::clonecore::UniqueHandle servicing(CreateFileW(owner->wim_path().c_str(),GENERIC_READ|GENERIC_WRITE,
      FILE_SHARE_READ,nullptr,OPEN_EXISTING,0U,nullptr));
  check(servicing.valid(),"sealed identity hold must permit a servicing opener that excludes write sharing");
  ytec::clonecore::UniqueHandle deletion(CreateFileW(owner->wim_path().c_str(),DELETE,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr));
  check(!deletion.valid() && GetLastError()==ERROR_SHARING_VIOLATION,"held working WIM cannot be deleted or replaced");
  query.rows={{owner->mount_path(),owner->wim_path(),1U,true,true}};
  check(owner->revalidate_mounted_wim(query).has_value(),"only the expected writable ready index1 mount is authorized");
  servicing.reset();
  const auto good=query.rows[0];
  for(unsigned mutation=0;mutation<8U;++mutation) {
    query.rows={good};query.fails=false;
    switch(mutation) {
      case 0:query.rows.clear();break;
      case 1:query.rows[0].image_file_path=base/L"other.wim";break;
      case 2:query.rows[0].mount_path=base/L"other-mount";break;
      case 3:query.rows[0].image_index=2U;break;
      case 4:query.rows[0].read_write=false;break;
      case 5:query.rows[0].ready=false;break;
      case 6:query.rows.push_back(good);break;
      case 7:query.fails=true;break;
    }
    check(!owner->revalidate_mounted_wim(query),"unknown, changed, read-only, invalid or ambiguous mount must fail closed");
  }
  query.fails=false;query.rows={good};
  const auto rename_to=base.native()+L"-renamed";
  const BOOL renamed=MoveFileExW(base.c_str(),rename_to.c_str(),0U);
  const DWORD rename_error=GetLastError();
  if(renamed){MoveFileExW(rename_to.c_str(),base.c_str(),0U);}
  check(!renamed && rename_error==ERROR_SHARING_VIOLATION,"owned work area cannot be renamed while bound");
  auto reserved=owner->reserve_servicing();
  check(reserved.has_value(),"sealed owned WIM must reserve a servicing lease");
  auto lease=reserved.take_value();
  check(!owner->reserve_servicing(),"second simultaneous servicing lease rejected");
  const auto busy=owner->release_staged_wim_for_unmount();
  check(!busy&&busy.error().native_code==ERROR_BUSY,"active servicing lease must prevent external hold release");
  check(owner->revalidate_mounted_wim(query).has_value(),"blocked external release preserves exact mount authorization");
  {
    ytec::clonecore::UniqueHandle blocked(CreateFileW(owner->wim_path().c_str(),DELETE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(!blocked.valid()&&GetLastError()==ERROR_SHARING_VIOLATION,"lease keeps native exclusion after refused release");
  }
  lease.reset();
  check(owner->release_staged_wim_for_unmount().has_value(),"working holds release before commit/discard");
  check(!owner->reserve_servicing(),"released owner cannot issue a new servicing lease");
  const auto previous_queries=query.queries;
  check(!owner->revalidate_mounted_wim(query) && query.queries==previous_queries,"released binding cannot authorize servicing again");
  check(!owner->capture_staged_wim(seal),"released owner cannot acquire a second staged WIM");
  {
    ytec::clonecore::UniqueHandle existing_writer(CreateFileW(owner->wim_path().c_str(),GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(existing_writer.valid(),"release permits the terminal servicing writer before read handoff");
    check(!owner->hold_quiescent_wim_for_reading(),"a still-open writer prevents read handoff");
  }
  // A commit can change bytes; media evidence must hash the post-servicing
  // input rather than report the original abc seal. No real WIM is used here.
  {std::ofstream wim(owner->wim_path(),std::ios::binary|std::ios::trunc);wim<<"hello";}
  const media::StagedMediaWimSeal media_seal{.bytes=5U,.sha256={
      std::byte{0x2c},std::byte{0xf2},std::byte{0x4d},std::byte{0xba},std::byte{0x5f},std::byte{0xb0},std::byte{0xa3},std::byte{0x0e},
      std::byte{0x26},std::byte{0xe8},std::byte{0x3b},std::byte{0x2a},std::byte{0xc5},std::byte{0xb9},std::byte{0xe2},std::byte{0x9e},
      std::byte{0x1b},std::byte{0x16},std::byte{0x1e},std::byte{0x5c},std::byte{0x1f},std::byte{0xa7},std::byte{0x42},std::byte{0x5e},
      std::byte{0x73},std::byte{0x04},std::byte{0x33},std::byte{0x62},std::byte{0x93},std::byte{0x8b},std::byte{0x98},std::byte{0x24}}};
  auto read_result=owner->hold_quiescent_wim_for_reading();
  check(read_result.has_value(),"released quiescent WIM becomes held media input");
  auto media_input=read_result.take_value();
  check(media_input->seal().bytes==media_seal.bytes&&media_input->seal().sha256==media_seal.sha256,
      "media input hashes the complete held bytes");
  check(media_input->wim_path()==owner->wim_path()&&media_input->revalidate().has_value(),
      "media input preserves its concrete file identity");
  check(!owner->hold_quiescent_wim_for_reading(),"media read handoff is single-use");
  const auto sources=owner->wim_path().parent_path();
  check(!MoveFileExW(sources.c_str(),(sources.native()+L"-replaced").c_str(),0U)&&GetLastError()==ERROR_SHARING_VIOLATION,
      "media input excludes renaming its held parent directory");
  {
    ytec::clonecore::UniqueHandle unwanted_writer(CreateFileW(owner->wim_path().c_str(),GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(!unwanted_writer.valid()&&GetLastError()==ERROR_SHARING_VIOLATION,
        "media consumer phase must exclude a new writer to its WIM input");
  }
  const auto input_path=owner->wim_path();
  owner.reset();
  check(!DeleteFileW(input_path.c_str())&&GetLastError()==ERROR_SHARING_VIOLATION,
      "media lease retains file and owner after external owner release");
  media_input.reset();
  deletion.reset();
  check(DeleteFileW(input_path.c_str())!=FALSE,"last media reader release restores working-file deletion access");
  // Explicit exact synthetic artifacts only; preserve nonmatching files.
  for(const auto& p:{L"working/mount",L"working/media/sources",L"working/media",L"working",L""}) {
    std::error_code error;std::filesystem::remove(base/p,error);
  }
  const std::filesystem::path quarantined_root(base.native()+L"-quarantined");
  auto quarantined=media::create_owned_media_wim_work_area(quarantined_root);check(quarantined.has_value(),"new synthetic quarantine fixture");
  auto held_owner=quarantined.take_value();
  std::filesystem::create_directories(held_owner->wim_path().parent_path());std::filesystem::create_directory(held_owner->mount_path());
  {std::ofstream wim(held_owner->wim_path(),std::ios::binary);wim<<"abc";}
  check(held_owner->capture_staged_wim(seal).has_value(),"quarantine fixture captures original owned bytes");
  auto held_lease=held_owner->reserve_servicing();check(held_lease.has_value(),"quarantine fixture reserves active servicing");
  query.unknown=true;
  check(!held_owner->revalidate_mounted_wim(query),"native inspector unknown-state error must stop the current binding");
  query.unknown=false;held_lease.take_value().reset();
  check(!held_owner->release_staged_wim_for_unmount()&&!held_owner->reserve_servicing(),"unknown API quarantine persists after servicing token destruction");
  check(!held_owner->hold_quiescent_wim_for_reading(),"quarantined WIM cannot become media input");
  held_owner->quarantine_binding_until_process_exit();
  query.rows={{held_owner->mount_path(),held_owner->wim_path(),1U,true,true}};const auto old_queries=query.queries;
  check(!held_owner->revalidate_mounted_wim(query)&&query.queries==old_queries,"quarantined binding cannot query or authorize again");
  check(!DeleteFileW(held_owner->wim_path().c_str())&&GetLastError()==ERROR_SHARING_VIOLATION,"quarantine preserves the real native WIM exclusion");
  // There is no live native SDK in this synthetic case; destroy the sole
  // fixture owner and remove only its exact known artifacts.
  held_owner.reset();
  for(const auto& p:{L"working/media/sources/boot.wim",L"working/mount",L"working/media/sources",L"working/media",L"working",L""}){
    std::error_code error;std::filesystem::remove(quarantined_root/p,error);
  }
  for(unsigned changed=0U;changed<2U;++changed){
    const std::filesystem::path identity_root(base.native()+L"-handoff-identity-"+std::to_wstring(changed));
    auto fixture=media::create_owned_media_wim_work_area(identity_root);
    check(fixture.has_value(),"new exclusive identity fixture");auto identity_owner=fixture.take_value();
    std::filesystem::create_directories(identity_owner->wim_path().parent_path());
    std::filesystem::create_directory(identity_owner->mount_path());
    {std::ofstream wim(identity_owner->wim_path(),std::ios::binary);wim<<"abc";}
    check(identity_owner->capture_staged_wim(seal).has_value(),"identity fixture original capture");
    check(identity_owner->release_staged_wim_for_unmount().has_value(),"identity fixture terminal release");
    const auto original=identity_owner->wim_path();const auto parent=original.parent_path();
    if(changed==0U){
      check(MoveFileExW(original.c_str(),(original.native()+L"-original").c_str(),0U)!=FALSE,"move released original without reusing its file ID");
      {std::ofstream replacement(original,std::ios::binary);replacement<<"abc";}
    }else{
      const std::filesystem::path old_parent(parent.native()+L"-original");
      check(MoveFileExW(parent.c_str(),old_parent.c_str(),0U)!=FALSE,"move released parent");
      check(CreateDirectoryW(parent.c_str(),nullptr)!=FALSE,"replacement parent");
      check(MoveFileExW((old_parent/L"boot.wim").c_str(),original.c_str(),0U)!=FALSE,"original file ID in a different parent");
    }
    check(!identity_owner->hold_quiescent_wim_for_reading(),
        "same bytes or same WIM ID cannot authorize a replaced handoff file or parent");
    identity_owner.reset();
    for(const auto& p:{L"working/media/sources/boot.wim-original",L"working/media/sources/boot.wim",L"working/mount",
        L"working/media/sources-original",L"working/media/sources",L"working/media",L"working",L""}){
      std::error_code error;std::filesystem::remove(identity_root/p,error);
    }
  }
}
}
int main(){try{ownership_file_identity_and_mount_binding();std::cout<<"PASS: owned staged WIM and offline mount binding\n";return 0;}
  catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}}
