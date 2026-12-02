#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/bootrepair/bcdboot.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/imageformat/sha256.h"
#include <Windows.h>
#include <array>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok,const char* message){if(!ok){throw std::runtime_error(message);}}
std::string utf8(const std::wstring& text) {
  const int size=WideCharToMultiByte(CP_UTF8,0,text.c_str(),static_cast<int>(text.size()),nullptr,0,nullptr,nullptr);
  if(size<=0){return "(unavailable diagnostic)";}
  std::string result(static_cast<std::size_t>(size),'\0');
  WideCharToMultiByte(CP_UTF8,0,text.c_str(),static_cast<int>(text.size()),result.data(),size,nullptr,nullptr);return result;
}
}
// Explicit dedicated-VM acceptance only. Copies a read-only local ISO WIM
// into a new owned directory, mounts index1, queries the native typed API,
// releases holds and discards that exact working mount. Never touches a
// physical disk, current Windows image, global cleanup, or source writer.
int wmain(int argc,wchar_t** argv) {
  namespace media=ytec::mediabuilder;
  bool mount_command_started=false;
  bool owned_mount_discarded=false;
  try {
    wchar_t machine[256]{};DWORD characters=256;
    check(GetComputerNameW(machine,&characters) && _wcsicmp(machine,L"YTDCLONE-W10")==0,"dedicated synthetic VM required");
    check(argc==4,"usage: acceptance staged-signed-adk-dism.exe read-only-iso-boot.wim original-iso-dism.exe");
    const auto cd_runtime=media::hold_signed_dism_api_runtime_tree(argv[3]);
    if(!cd_runtime){std::cout<<"CD_RUNTIME_SOURCE_REJECTED code="<<cd_runtime.error().native_code
      <<", operation="<<utf8(cd_runtime.error().operation)<<", message="<<utf8(cd_runtime.error().message)<<'\n';}
    const std::filesystem::path dism=argv[1],source=argv[2];
    check(GetDriveTypeW(source.root_path().c_str())==DRIVE_CDROM,"source must be the attached read-only ISO");
    ytec::clonecore::UniqueHandle source_hold(CreateFileW(source.c_str(),GENERIC_READ,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    check(source_hold.valid(),"source read-only handle required");
    LARGE_INTEGER bytes{};check(GetFileSizeEx(source_hold.get(),&bytes) && bytes.QuadPart>0 && bytes.QuadPart<32LL*1024LL*1024LL*1024LL,"source size bound");
    const auto hash=ytec::imageformat::sha256_from_reader(static_cast<std::uint64_t>(bytes.QuadPart),4U*1024U*1024U,
        [&](std::uint64_t offset,std::size_t length)->ytec::clonecore::Result<std::vector<std::byte>> {
          LARGE_INTEGER p{};p.QuadPart=static_cast<LONGLONG>(offset);DWORD read{};std::vector<std::byte> b(length);
          if(!SetFilePointerEx(source_hold.get(),p,nullptr,FILE_BEGIN) || !ReadFile(source_hold.get(),b.data(),static_cast<DWORD>(length),&read,nullptr) || read!=length) {
            return ytec::clonecore::Result<std::vector<std::byte>>::failure({.code=ytec::clonecore::ErrorCode::io_failed,
                .native_code=GetLastError(),.operation=L"VM source reader",.message=L"short read"});}
          return ytec::clonecore::Result<std::vector<std::byte>>::success(std::move(b));
        });
    check(hash.has_value(),"source full SHA-256");
    auto owned=media::create_owned_media_wim_work_area(L"C:/Y-TEC-Test/Owned-Wim-Native-v5");
    check(owned.has_value(),"new exclusive work area");auto owner=owned.take_value();
    std::filesystem::create_directories(owner->wim_path().parent_path());
    std::filesystem::create_directory(owner->mount_path());
    const auto scratch=owner->root()/L"cli-scratch";std::filesystem::create_directory(scratch);
    check(CopyFileW(source.c_str(),owner->wim_path().c_str(),TRUE)!=FALSE,"source copy into new owned WIM only");
    // CD-ROM copy can preserve READONLY. Only the exact newly created working
    // file is changed; the source handle remains GENERIC_READ throughout.
    check(SetFileAttributesW(owner->wim_path().c_str(),FILE_ATTRIBUTE_NORMAL)!=FALSE,"owned working WIM attributes");
    check(owner->capture_staged_wim({static_cast<std::uint64_t>(bytes.QuadPart),hash.value()}).has_value(),"source-to-working full seal");
    media::AdkCandidateReport adk{.architecture=L"amd64",.dism_path=dism,.microsoft_tools_trusted=true};
    auto native=media::make_windows_wim_mount_inspector(adk,owner);
    if(!native){std::cerr<<"native initialization code="<<native.error().native_code<<", operation="<<utf8(native.error().operation)<<", message="<<utf8(native.error().message)<<'\n';}
    check(native.has_value(),"signed ADK native query initialization");
    auto inspector=native.take_value();
    check(!owner->revalidate_mounted_wim(*inspector),"ordinary unmounted directory must be rejected by real DISM API");
    auto runner=ytec::bootrepair::make_windows_process_runner(10U*60U*1000U);
    const auto log=owner->root()/L"cli-mount.log";
    mount_command_started=true;
    const auto mounted=runner->run(dism.native(),{L"/English",L"/Mount-Image",L"/ImageFile:"+owner->wim_path().native(),
        L"/Index:1",L"/MountDir:"+owner->mount_path().native(),L"/CheckIntegrity",L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},dism.parent_path().native());
    if(mounted){std::cout<<mounted.value().standard_output<<mounted.value().standard_error;}
    check(mounted && mounted.value().exit_code==0U,"owned read-write index1 mount must succeed");
    const auto binding=owner->revalidate_mounted_wim(*inspector);
    if(!binding){std::cerr<<"native binding code="<<binding.error().native_code<<", operation="<<utf8(binding.error().operation)<<", message="<<utf8(binding.error().message)<<'\n';}
    check(binding.has_value(),"real API mount source/index/mode/status and held identities must agree");
    std::cout<<"NATIVE_WIM_BINDING_PASS=1\nSource bytes="<<bytes.QuadPart<<'\n';
    check(owner->release_staged_wim_for_unmount().has_value(),"release before exact discard");
    check(!owner->revalidate_mounted_wim(*inspector),"released capability must not authorize again");
    const auto discarded=runner->run(dism.native(),{L"/English",L"/Unmount-Image",L"/MountDir:"+owner->mount_path().native(),
        L"/Discard",L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},dism.parent_path().native());
    if(discarded){std::cout<<discarded.value().standard_output<<discarded.value().standard_error;}
    check(discarded && discarded.value().exit_code==0U,"exact owned mount discard must succeed");
    const auto after=inspector->inspect();check(after.has_value(),"post-discard native query");
    for(const auto& row:after.value()){check(_wcsicmp(row.mount_path.c_str(),owner->mount_path().c_str())!=0,"owned mount must be absent after discard");}
    owned_mount_discarded=true;
    std::cout<<"OWNED_WIM_NATIVE_ACCEPTANCE_PASS=1\nNo drivers added; no final media or GUI acceptance\n";
    return 0;
  } catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';
    if(mount_command_started && !owned_mount_discarded) {
      std::cerr<<"OWNED_MOUNT_RECOVERY_REQUIRED=1\nUnaccepted; inspect exact owned mount C:/Y-TEC-Test/Owned-Wim-Native-v5/working/mount and its working boot.wim before any discard. No global cleanup.\n";
    }
    return 1;}
}
