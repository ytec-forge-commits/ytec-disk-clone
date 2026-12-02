#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/bootrepair/bcdboot.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/imageformat/sha256.h"
#include <Windows.h>
#include <dismapi.h>
#include <bit>
#include <filesystem>
#include <iostream>
#include <iomanip>
#include <stdexcept>

namespace {
namespace media=ytec::mediabuilder;using ytec::clonecore::UniqueHandle;
void check(bool ok,const char* message){if(!ok){throw std::runtime_error(message);}}
std::string text(const wchar_t* p){
  if(!p||wcsnlen_s(p,32768U)>=32768U){throw std::runtime_error("bounded SDK path required");}
  const int count=WideCharToMultiByte(CP_UTF8,0,p,-1,nullptr,0,nullptr,nullptr);check(count>0,"UTF8 path required");
  std::string s(static_cast<std::size_t>(count),'\0');WideCharToMultiByte(CP_UTF8,0,p,-1,s.data(),count,nullptr,nullptr);s.pop_back();return s;
}
auto hash(HANDLE h){
  LARGE_INTEGER size{};check(GetFileSizeEx(h,&size)&&size.QuadPart>0&&size.QuadPart<32LL*1024LL*1024LL*1024LL,"bounded WIM");
  auto result=ytec::imageformat::sha256_from_reader(static_cast<std::uint64_t>(size.QuadPart),4U*1024U*1024U,
      [h](std::uint64_t offset,std::size_t length)->ytec::clonecore::Result<std::vector<std::byte>>{
        LARGE_INTEGER p{};p.QuadPart=static_cast<LONGLONG>(offset);DWORD read{};std::vector<std::byte> bytes(length);
        if(!SetFilePointerEx(h,p,nullptr,FILE_BEGIN)||!ReadFile(h,bytes.data(),static_cast<DWORD>(length),&read,nullptr)||read!=length){
          return ytec::clonecore::Result<std::vector<std::byte>>::failure({.code=ytec::clonecore::ErrorCode::io_failed,
            .native_code=GetLastError(),.operation=L"VM root sharing probe",.message=L"bounded read failed"});}
        return ytec::clonecore::Result<std::vector<std::byte>>::success(std::move(bytes));
      });check(result.has_value(),"full SHA required");return result.take_value();
}
UniqueHandle node(const std::filesystem::path& p,bool directory,DWORD share){
  UniqueHandle h(CreateFileW(p.c_str(),GENERIC_READ,share,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:0U),nullptr));
  check(h.valid(),"replacement hold open failed");FILE_ATTRIBUTE_TAG_INFO tag{};
  check(GetFileInformationByHandleEx(h.get(),FileAttributeTagInfo,&tag,sizeof(tag))&&
      (tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)==0U&&((tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0U)==directory,"ordinary source node required");return h;
}
template<class T>T entry(HMODULE m,const char* name){static_assert(sizeof(T)==sizeof(FARPROC));return std::bit_cast<T>(GetProcAddress(m,name));}
struct Api {
  enum class State { unknown, inactive, active };
  HMODULE module{};State state{State::unknown};
  std::vector<UniqueHandle> input_holds;
  decltype(&DismInitialize) initialize{};decltype(&DismShutdown) shutdown{};
  decltype(&DismGetMountedImageInfo) query{};decltype(&DismDelete) dispose{};
  ~Api(){
    if(state==State::active){state=shutdown()==S_OK?State::inactive:State::unknown;}
    if(state==State::inactive){if(module){FreeLibrary(module);}}
    else {
      // VM diagnostic fail-stop: do not unload a possibly active DLL or drop
      // its input exclusions. The OS reclaims these only at process exit.
      for(auto& held:input_holds){static_cast<void>(held.release());}
      std::cerr<<"API_STATE_UNKNOWN_MODULE_AND_INPUTS_HELD_UNTIL_PROCESS_EXIT=1\n"<<std::flush;
    }
  }
};
struct Observation {UINT mode{},status{};};
void report_hr(const char* phase,HRESULT hr){
  std::cout<<"API_PHASE="<<phase<<";HRESULT=0x"<<std::hex<<std::uppercase
      <<static_cast<std::uint32_t>(hr)<<std::dec<<'\n'<<std::flush;
}
HRESULT query_state(Api& api,const char* phase){
  DismMountedImageInfo* rows{};UINT count{};const auto hr=api.query(&rows,&count);
  report_hr(phase,hr);std::cout<<"QUERY_COUNT="<<count<<'\n'<<std::flush;
  if(rows){api.dispose(rows);}return hr;
}
void require_inactive(Api& api,const char* phase){
  api.state=Api::State::unknown;
  check(static_cast<std::uint32_t>(query_state(api,phase))==DISMAPI_E_DISMAPI_NOT_INITIALIZED,
      "API must be confirmed not initialized");
  api.state=Api::State::inactive;
}
bool equal_path(const std::filesystem::path& a,const std::filesystem::path& b){
  const auto x=a.lexically_normal().native(),y=b.lexically_normal().native();
  return x.size()<32768U&&y.size()<32768U&&CompareStringOrdinal(x.c_str(),static_cast<int>(x.size()),y.c_str(),static_cast<int>(y.size()),TRUE)==CSTR_EQUAL;
}
Observation observe(Api& api,const char* phase,const std::filesystem::path& mount,const std::filesystem::path& wim){
  DismMountedImageInfo* rows{};UINT count{};const auto hr=api.query(&rows,&count);
  struct Release{DismMountedImageInfo* rows;decltype(&DismDelete) dispose;~Release(){if(rows){dispose(rows);}}} release{rows,api.dispose};
  check(hr==S_OK&&count==1U&&rows,"one real probe mount required");
  const auto& r=rows[0];
  std::cout<<"RAW_PHASE="<<phase<<";INDEX="<<r.ImageIndex<<";MODE="<<static_cast<UINT>(r.MountMode)
      <<";STATUS="<<static_cast<UINT>(r.MountStatus)<<";MOUNT="<<text(r.MountPath)<<";WIM="<<text(r.ImageFilePath)<<'\n'<<std::flush;
  check(r.ImageIndex==1U&&equal_path(r.MountPath,mount)&&equal_path(r.ImageFilePath,wim),"exact probe paths/index required");
  return {static_cast<UINT>(r.MountMode),static_cast<UINT>(r.MountStatus)};
}
}

// Diagnostic only: keep every runtime file and non-root directory protected,
// toggle a single additional volume-root READ/shared-READ hold, inspect raw SDK
// enums in the same initialized API session, and discard only our fresh WIM.
int wmain(int argc,wchar_t** argv){
  bool pending=false;
  try{
    wchar_t machine[256]{};DWORD count=256;check(GetComputerNameW(machine,&count)&&_wcsicmp(machine,L"YTDCLONE-W10")==0,"dedicated synthetic VM required");
    check(argc==3,"usage: root-share-probe signed-private-dism.exe attached-ISO-boot.wim");
    const std::filesystem::path dism=argv[1],source=argv[2],base=L"C:/Y-TEC-Test/Wim-Root-Share-Probe-v2";
    check(GetDriveTypeW(source.root_path().c_str())==DRIVE_CDROM&&GetDriveTypeW(dism.root_path().c_str())==DRIVE_FIXED,"isolated local inputs required");
    UniqueHandle input(CreateFileW(source.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(input.valid(),"read-only source required");const auto digest=hash(input.get());
    auto created=media::create_owned_media_wim_work_area(base);check(created.has_value(),"new exclusive probe root required");
    auto owner=created.take_value();const auto wim=owner->wim_path(),mount=owner->mount_path();
    std::filesystem::create_directories(wim.parent_path());std::filesystem::create_directory(mount);std::filesystem::create_directory(base/L"scratch");
    check(CopyFileW(source.c_str(),wim.c_str(),TRUE)&&SetFileAttributesW(wim.c_str(),FILE_ATTRIBUTE_NORMAL),"new owned copy required");
    {auto copy=node(wim,false,FILE_SHARE_READ);check(hash(copy.get())==digest,"full copy seal required");}
    media::AdkCandidateReport adk{.architecture=L"amd64",.dism_path=dism,.microsoft_tools_trusted=true};
    {auto initial=media::make_windows_wim_mount_inspector(adk,owner);check(initial.has_value(),"signed native preflight required");
      auto rows=initial.value()->inspect();check(rows&&rows.value().empty(),"serial lab must have no mounts");}
    owner.reset();auto runner=ytec::bootrepair::make_windows_process_runner(10U*60U*1000U);
    const auto log=base/L"cli.log";pending=true;
    auto mounted=runner->run(dism.native(),{L"/English",L"/Mount-Image",L"/ImageFile:"+wim.native(),L"/Index:1",L"/MountDir:"+mount.native(),
        L"/CheckIntegrity",L"/LogPath:"+log.native(),L"/ScratchDir:"+(base/L"scratch").native()},dism.parent_path().native());
    check(mounted&&mounted.value().exit_code==0U,"control mount must complete");
    auto query_owner=media::create_owned_media_wim_work_area(base/L"query-owner");check(query_owner.has_value(),"new query owner required");
    owner=query_owner.take_value();auto strict=media::make_windows_wim_mount_inspector(adk,owner);check(strict.has_value(),"current signed factory required");
    // Acquire every replacement input hold while the verified factory still
    // pins the original tree. No file/parent exclusion gap is introduced.
    std::vector<UniqueHandle> holds;const auto runtime=dism.parent_path();
    for(auto p=runtime;!p.empty();p=p.parent_path()){
      holds.push_back(node(p,true,p==p.root_path()?FILE_SHARE_READ|FILE_SHARE_WRITE:FILE_SHARE_READ));if(p==p.root_path()){break;}
    }
    std::size_t nodes{};
    for(const auto& e:std::filesystem::recursive_directory_iterator(runtime)){
      check(++nodes<=8192U,"bounded runtime tree required");holds.push_back(node(e.path(),e.is_directory(),FILE_SHARE_READ));
    }
    Api api;api.input_holds=std::move(holds);const auto dll=runtime/L"dismapi.dll";
    api.module=LoadLibraryExW(dll.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);check(api.module!=nullptr,"retain verified loaded module");
    api.initialize=entry<decltype(&DismInitialize)>(api.module,"DismInitialize");api.shutdown=entry<decltype(&DismShutdown)>(api.module,"DismShutdown");
    api.query=entry<decltype(&DismGetMountedImageInfo)>(api.module,"DismGetMountedImageInfo");api.dispose=entry<decltype(&DismDelete)>(api.module,"DismDelete");
    check(api.initialize&&api.shutdown&&api.query&&api.dispose,"typed exports required");
    const auto a=observe(api,"current-factory-strict-root",mount,wim);
    strict.take_value().reset();
    require_inactive(api,"after-factory-destruction");
    std::filesystem::create_directory(base/L"raw-scratch");
    const auto slash_log=base/L"raw-api.log",slash_scratch=base/L"raw-scratch";
    std::cout<<"INIT_LOG="<<text(slash_log.c_str())<<";SCRATCH="<<text(slash_scratch.c_str())<<'\n'<<std::flush;
    api.state=Api::State::unknown;
    auto init_hr=api.initialize(DismLogErrors,slash_log.c_str(),slash_scratch.c_str());
    report_hr("raw-slash-path-initialize",init_hr);
    if(init_hr!=S_OK){
      require_inactive(api,"after-failed-raw-initialize");
      const auto normalized_log=slash_log.lexically_normal(),normalized_scratch=slash_scratch.lexically_normal();
      std::cout<<"INIT_LOG="<<text(normalized_log.c_str())<<";SCRATCH="<<text(normalized_scratch.c_str())<<'\n'<<std::flush;
      api.state=Api::State::unknown;
      init_hr=api.initialize(DismLogErrors,normalized_log.c_str(),normalized_scratch.c_str());
      report_hr("raw-normalized-path-initialize",init_hr);
      if(init_hr!=S_OK){require_inactive(api,"after-failed-normalized-initialize");}
    }
    check(init_hr==S_OK,"raw session init required");api.state=Api::State::active;
    const auto b=observe(api,"volume-root-write-shared",mount,wim);
    auto narrow=node(dism.root_path(),true,FILE_SHARE_READ);
    const auto c=observe(api,"same-session-add-strict-root",mount,wim);narrow.reset();
    const auto d=observe(api,"same-session-remove-strict-root",mount,wim);
    const auto shutdown_hr=api.shutdown();report_hr("raw-session-shutdown",shutdown_hr);
    api.state=shutdown_hr==S_OK?Api::State::inactive:Api::State::unknown;
    check(shutdown_hr==S_OK,"probe API shutdown must complete");FreeLibrary(api.module);api.module=nullptr;
    api.input_holds.clear();owner.reset();
    auto discarded=runner->run(dism.native(),{L"/English",L"/Unmount-Image",L"/MountDir:"+mount.native(),L"/Discard",L"/LogPath:"+log.native(),
        L"/ScratchDir:"+(base/L"scratch").native()},dism.parent_path().native());check(discarded&&discarded.value().exit_code==0U,"exact probe discard required");
    {auto final_owner=media::create_owned_media_wim_work_area(base/L"final-query");check(final_owner.has_value(),"new final query root required");
      auto final=media::make_windows_wim_mount_inspector(adk,final_owner.take_value());check(final.has_value(),"final signed native query required");
      auto rows=final.value()->inspect();check(rows&&rows.value().empty(),"all diagnostic mounts must be absent");}
    pending=false;check(hash(input.get())==digest,"source unchanged required");
    check(a.status==static_cast<UINT>(DismMountStatusOk)&&b.status==static_cast<UINT>(DismMountStatusOk)&&
        c.status==static_cast<UINT>(DismMountStatusOk)&&d.status==static_cast<UINT>(DismMountStatusOk),"all phases must keep healthy status");
    check(a.mode==static_cast<UINT>(DismReadOnly)&&b.mode==static_cast<UINT>(DismReadWrite)&&
        c.mode==static_cast<UINT>(DismReadOnly)&&d.mode==static_cast<UINT>(DismReadWrite),"volume-root-sharing hypothesis not proven by raw same-session mode cycle");
    std::cout<<"WIM_ROOT_SHARE_PROBE_PASS=1\nDiagnostic only; no driver or final-media acceptance\n";return 0;
  }catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';if(pending){std::cerr<<"OWNED_MOUNT_RECOVERY_REQUIRED=1\nInspect exact C:/Y-TEC-Test/Wim-Root-Share-Probe-v2/working/mount; no global cleanup.\n";}return 1;}
}
