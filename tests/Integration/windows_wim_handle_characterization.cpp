#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/bootrepair/bcdboot.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/imageformat/sha256.h"
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace media=ytec::mediabuilder;
using ytec::clonecore::UniqueHandle;
void check(bool ok,const char* message){if(!ok){throw std::runtime_error(message);}}
bool same_path(const std::filesystem::path& a,const std::filesystem::path& b){
  return _wcsicmp(a.lexically_normal().c_str(),b.lexically_normal().c_str())==0;
}
auto digest(HANDLE file) {
  LARGE_INTEGER size{};check(GetFileSizeEx(file,&size) && size.QuadPart>0 && size.QuadPart<32LL*1024LL*1024LL*1024LL,"bounded local WIM required");
  auto hash=ytec::imageformat::sha256_from_reader(static_cast<std::uint64_t>(size.QuadPart),4U*1024U*1024U,
      [file](std::uint64_t offset,std::size_t length)->ytec::clonecore::Result<std::vector<std::byte>>{
        LARGE_INTEGER p{};p.QuadPart=static_cast<LONGLONG>(offset);DWORD count{};std::vector<std::byte> bytes(length);
        if(!SetFilePointerEx(file,p,nullptr,FILE_BEGIN) || !ReadFile(file,bytes.data(),static_cast<DWORD>(length),&count,nullptr) || count!=length){
          return ytec::clonecore::Result<std::vector<std::byte>>::failure({.code=ytec::clonecore::ErrorCode::io_failed,
            .native_code=GetLastError(),.operation=L"VM WIM characterization",.message=L"bounded source read failed"});}
        return ytec::clonecore::Result<std::vector<std::byte>>::success(std::move(bytes));
      });
  check(hash.has_value(),"full SHA-256 read required");return hash.take_value();
}
UniqueHandle hold(const std::filesystem::path& path,bool directory,DWORD access) {
  UniqueHandle handle(CreateFileW(path.c_str(),access,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:0U),nullptr));
  check(handle.valid(),"exact test hold open failed");FILE_ATTRIBUTE_TAG_INFO tag{};
  check(GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&tag,sizeof(tag)) &&
      (tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)==0U &&
      ((tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0U)==directory,"ordinary test node required");
  return handle;
}
std::vector<media::MountedMediaWimObservation> query(const media::AdkCandidateReport& adk,
    const std::filesystem::path& new_query_root) {
  auto owner=media::create_owned_media_wim_work_area(new_query_root);check(owner.has_value(),"new native query owner required");
  auto inspector=media::make_windows_wim_mount_inspector(adk,owner.take_value());check(inspector.has_value(),"typed signed native inspector required");
  auto rows=inspector.value()->inspect();check(rows.has_value(),"native mount query required");return rows.take_value();
}
}

// Diagnostic, not product acceptance. Dedicated offline synthetic VM only.
// Each mask adds a known Win32 hold to a fresh sealed WIM copy. All temporary
// holds are released before exact-owned discard; unknown/partial mount state
// stops with a recovery marker. No driver add, physical device or cleanup-all.
int wmain(int argc,wchar_t** argv) {
  bool operation_pending=false;std::filesystem::path pending;
  try {
    wchar_t machine[256]{};DWORD size=256;
    check(GetComputerNameW(machine,&size) && _wcsicmp(machine,L"YTDCLONE-W10")==0,"dedicated synthetic VM required");
    check(argc==3,"usage: characterization signed-NTFS-dism.exe read-only-ISO-boot.wim");
    const std::filesystem::path dism=argv[1],source=argv[2];
    check(GetDriveTypeW(source.root_path().c_str())==DRIVE_CDROM,"read-only attached ISO source required");
    check(GetDriveTypeW(dism.root_path().c_str())==DRIVE_FIXED,"private NTFS runtime required");
    UniqueHandle input(CreateFileW(source.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    check(input.valid(),"source reader required");const auto source_hash=digest(input.get());
    const std::filesystem::path base=L"C:/Y-TEC-Test/Wim-Handle-Characterization-v2";
    auto new_base=media::create_owned_media_wim_work_area(base);check(new_base.has_value(),"new exclusive diagnostic base required");
    // Control case deliberately has no retained directory/content handles.
    // This diagnostic does not confer a product ownership capability.
    new_base.take_value().reset();
    media::AdkCandidateReport adk{.architecture=L"amd64",.dism_path=dism,.microsoft_tools_trusted=true};
    check(query(adk,base/L"initial-query").empty(),"serial lab requires no preexisting WIM mounts");
    auto runner=ytec::bootrepair::make_windows_process_runner(10U*60U*1000U);
    struct Case {const char* name;bool owner;DWORD wim_access;bool mount;bool parents;bool runtime;bool api;};
    const Case cases[]={
      {"no-retained-holds",false,0U,false,false,false,false},
      {"owner-root-and-ancestors",true,0U,false,false,false,false},
      {"working-wim-read",false,GENERIC_READ,false,false,false,false},
      {"working-wim-write-data",false,FILE_WRITE_DATA,false,false,false,false},
      {"mount-directory-read",false,0U,true,false,false,false},
      {"working-parent-directories-read",false,0U,false,true,false,false},
      {"signed-runtime-source-lease",false,0U,false,false,true,false},
      {"owner-plus-native-api",true,0U,false,false,false,true},
      {"full-current-hold-shape",true,FILE_WRITE_DATA,true,true,false,true}
    };
    std::size_t successes{},failures{};bool control_succeeded=false;
    for(std::size_t number=0;number<std::size(cases);++number) {
      const auto& item=cases[number];const auto root=base/(L"case-"+std::to_wstring(number));
      auto created=media::create_owned_media_wim_work_area(root);check(created.has_value(),"fresh case owner required");
      auto owner=created.take_value();const auto wim=owner->wim_path(),mount=owner->mount_path();
      const auto scratch=root/L"cli-scratch",log=root/L"cli.log";
      std::filesystem::create_directories(wim.parent_path());std::filesystem::create_directory(mount);
      std::filesystem::create_directory(scratch);
      check(CopyFileW(source.c_str(),wim.c_str(),TRUE) && SetFileAttributesW(wim.c_str(),FILE_ATTRIBUTE_NORMAL),"new owned working copy required");
      {auto verify=hold(wim,false,GENERIC_READ);check(digest(verify.get())==source_hash,"working full SHA must match source");}
      auto trusted=media::hold_signed_dism_api_runtime_tree(dism);check(trusted.has_value(),"signed runtime preflight required");
      const auto runtime_hash=trusted.value()->fingerprint().sha256;
      std::unique_ptr<media::IDriverSourceTreeLease> runtime;
      if(item.runtime){runtime=trusted.take_value();}else{trusted.take_value().reset();}
      std::unique_ptr<media::IWimMountInspector> inspector;
      if(item.api){auto opened=media::make_windows_wim_mount_inspector(adk,owner);check(opened.has_value(),"pre-mount native API init required");inspector=opened.take_value();}
      std::vector<UniqueHandle> holds;
      if(item.wim_access){holds.push_back(hold(wim,false,item.wim_access));}
      if(item.mount){holds.push_back(hold(mount,true,GENERIC_READ));}
      if(item.parents){for(const auto& p:{L"working",L"working/media",L"working/media/sources"}){holds.push_back(hold(root/p,true,GENERIC_READ));}}
      if(!item.owner){owner.reset();}
      pending=mount;operation_pending=true;
      const auto mounted=runner->run(dism.native(),{L"/English",L"/Mount-Image",L"/ImageFile:"+wim.native(),L"/Index:1",
          L"/MountDir:"+mount.native(),L"/CheckIntegrity",L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},dism.parent_path().native());
      check(mounted.has_value(),"mount process must reach terminal result");
      const auto mount_exit=mounted.value().exit_code;
      {
        std::ofstream out(root/L"cli-mount-stdout.txt",std::ios::binary);
        std::ofstream err(root/L"cli-mount-stderr.txt",std::ios::binary);
        out<<mounted.value().standard_output;err<<mounted.value().standard_error;
        check(out.good()&&err.good(),"preserve exact mount outputs");
      }
      // End all experimental holds before querying/disposing the exact case.
      holds.clear();inspector.reset();runtime.reset();owner.reset();
      auto after_runtime=media::hold_signed_dism_api_runtime_tree(dism);check(after_runtime.has_value() &&
          after_runtime.value()->fingerprint().sha256==runtime_hash,"runtime unchanged after characterization");
      after_runtime.take_value().reset();
      auto rows=query(adk,base/(L"query-mounted-"+std::to_wstring(number)));
      std::size_t matches{};
      for(const auto& row:rows){
        const bool m=same_path(row.mount_path,mount),w=same_path(row.image_file_path,wim);
        if(m||w){check(m&&w&&row.image_index==1U&&row.read_write&&row.ready,"unknown/partial case mount requires inspection");++matches;}
      }
      if(mount_exit==0U){
        check(matches==1U,"successful case mount must have exact real native binding");
        const auto discard=runner->run(dism.native(),{L"/English",L"/Unmount-Image",L"/MountDir:"+mount.native(),L"/Discard",
            L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},dism.parent_path().native());
        check(discard && discard.value().exit_code==0U,"exact case discard required");
        rows=query(adk,base/(L"query-discarded-"+std::to_wstring(number)));
        for(const auto& row:rows){check(!same_path(row.mount_path,mount)&&!same_path(row.image_file_path,wim),"discarded case must be absent");}
        ++successes;
        if(number==0U){control_succeeded=true;}
      }else{check(matches==0U,"failed mount must be confirmed absent before next case");++failures;}
      operation_pending=false;
      std::cout<<"CASE="<<number<<";NAME="<<item.name<<";MOUNT_EXIT="<<mount_exit
        <<";EXACT_BINDING="<<(mount_exit==0U?1:0)<<";FINAL_ABSENT=1\n"<<std::flush;
    }
    check(digest(input.get())==source_hash,"read-only source must remain unchanged");
    check(control_succeeded,"no-retained-holds control must mount, bind, discard and become absent");
    std::cout<<"WIM_HANDLE_CHARACTERIZATION_PASS=1;SUCCEEDED="<<successes<<";FAILED="<<failures
        <<"\nDiagnostic only; no driver injection or final-media acceptance\n";
    return 0;
  } catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';
    if(operation_pending){std::cerr<<"OWNED_MOUNT_RECOVERY_REQUIRED=1\nInspect exact diagnostic mount "<<pending.generic_string()<<"; no global cleanup.\n";}
    return 1;}
}
