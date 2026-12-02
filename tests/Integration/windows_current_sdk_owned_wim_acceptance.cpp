#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/mediabuilder/driver_execution.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/imageformat/sha256.h"
#include <WinSock2.h>
#include <ws2ipdef.h>
#include <Windows.h>
#include <Msi.h>
#include <iphlpapi.h>
#include <array>
#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <cstring>

// Explicit isolated-VM component acceptance. A regression that releases the
// working binding early, accepts a plain directory, or queries another WIM
// must fail here. This now exercises the real ADK detector and one selected
// current-VM driver through the product session, without publishing media.
namespace {
using ytec::clonecore::UniqueHandle;
namespace media=ytec::mediabuilder;
void check(bool ok,const char* message) { if(!ok) { throw std::runtime_error(message); } }
#ifdef YTEC_OWNED_WIM_ADK_INPUTS_V10
void check_input_delete_handle(const std::filesystem::path& path,bool excluded){
  UniqueHandle handle(CreateFileW(path.c_str(),DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
      nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(excluded){check(!handle.valid()&&GetLastError()==ERROR_SHARING_VIOLATION,"held ADK font/script must exclude deletion");}
  else{check(handle.valid(),"last owner release restores ADK font/script delete-handle access without deleting");}
}
#endif
std::string utf8(const std::wstring& value) {
  if(value.empty()){return {};}
  check(value.size()<65536U,"bounded error diagnostic");
  const auto size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),
      static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
  check(size>0,"valid Unicode error diagnostic");
  std::string result(static_cast<std::size_t>(size),'\0');
  check(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),
      result.data(),size,nullptr,nullptr)==size,"complete UTF8 error diagnostic");
  return result;
}
#if defined(YTEC_OWNED_WIM_DIAGNOSTIC_V4) || defined(YTEC_OWNED_WIM_DIAGNOSTIC_V5) || defined(YTEC_OWNED_WIM_COMMIT_V6) || defined(YTEC_OWNED_WIM_RECOVERY_V1)
#ifdef YTEC_OWNED_WIM_RECOVERY_V1
#ifdef YTEC_OWNED_WIM_RECOVERY_SOURCE_V8
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Explicit-Recovery-v3";
constexpr unsigned baseline_count=1U;
constexpr std::array<unsigned,baseline_count> baseline_versions{8U};
#else
#ifdef YTEC_OWNED_WIM_RECOVERY_RETRY_V2
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Explicit-Recovery-v2";
#else
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Explicit-Recovery-v1";
#endif
constexpr unsigned baseline_count=3U;
constexpr std::array<unsigned,baseline_count> baseline_versions{3U,4U,6U};
#endif
#elif defined(YTEC_OWNED_WIM_COMMIT_V6)
#ifdef YTEC_OWNED_WIM_SOURCE_READER_V8
#ifdef YTEC_OWNED_WIM_ADK_INPUTS_V10
#ifdef YTEC_OWNED_WIM_METADATA_V11
#ifdef YTEC_OWNED_WIM_NATIVE_SERVICING_V13
#ifdef YTEC_OWNED_WIM_NATIVE_SERVICING_RETRY_V14
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v14";
#else
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v13";
#endif
#else
#ifdef YTEC_OWNED_WIM_METADATA_RETRY_V12
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v12";
#else
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v11";
#endif
#endif
#else
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v10";
#endif
#elif defined(YTEC_OWNED_WIM_SOURCE_READER_RETRY_V9)
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v9";
#else
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v8";
#endif
constexpr unsigned baseline_count=0U;
#elif defined(YTEC_OWNED_WIM_COMMIT_RETRY_V7)
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v7";
constexpr unsigned baseline_count=3U;
constexpr std::array<unsigned,baseline_count> baseline_versions{3U,4U,6U};
#else
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v6";
constexpr unsigned baseline_count=2U;
constexpr std::array<unsigned,baseline_count> baseline_versions{3U,4U};
#endif
#elif defined(YTEC_OWNED_WIM_DIAGNOSTIC_V5)
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v5";
constexpr unsigned baseline_count=2U;
constexpr std::array<unsigned,baseline_count> baseline_versions{3U,4U};
#else
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v4";
constexpr unsigned baseline_count=1U;
constexpr std::array<unsigned,baseline_count> baseline_versions{3U};
#endif
bool preserved_baseline(const std::vector<media::MountedMediaWimObservation>& observed) {
#ifdef YTEC_OWNED_WIM_SOURCE_READER_V8
  return observed.empty();
#else
  if(observed.size()!=baseline_count){return false;}
  for(unsigned index=0U;index<baseline_count;++index){
    const std::filesystem::path root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v"+std::to_wstring(baseline_versions[index]);
    const auto found=std::find_if(observed.begin(),observed.end(),[&](const auto& item){
      return item.mount_path==(root/L"working/mount").lexically_normal() &&
          item.image_file_path==(root/L"working/media/sources/boot.wim").lexically_normal() &&
          item.image_index==1U && item.read_write &&
#ifdef YTEC_OWNED_WIM_RECOVERY_RETRY_V2
          (baseline_versions[index]==3U ? !item.ready : item.ready);
#else
          item.ready;
#endif
    });
    if(found==observed.end()){return false;}
  }
  return true;
#endif
}
#else
constexpr const wchar_t* work_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v3";
bool preserved_baseline(const std::vector<media::MountedMediaWimObservation>& observed) {return observed.empty();}
#endif
struct OriginalChildGuard final {
  HANDLE process;
  ~OriginalChildGuard() noexcept {
    // Installed after successful creation, before any allocation or reporting.
    // Never unwind the caller's source/SDK/WIM holds while this child lives.
    if(WaitForSingleObject(process,INFINITE)!=WAIT_OBJECT_0) {
      for(;;) {Sleep(INFINITE);}
    }
  }
};
void verify_guest_boundary() {
  MIB_IF_TABLE2* interfaces{};
  check(GetIfTable2(&interfaces)==NO_ERROR && interfaces!=nullptr,"native network inventory");
  struct TableGuard {MIB_IF_TABLE2* value;~TableGuard(){FreeMibTable(value);}} guard{interfaces};
  for(ULONG index=0;index<interfaces->NumEntries;++index) {
    check(!interfaces->Table[index].InterfaceAndOperStatusFlags.HardwareInterface,"no physical network adapter in dedicated VM");
  }
  for(const wchar_t* code:{L"{A748CBCD-A4EA-8B0E-26F4-8361852E3D5A}",L"{6E30C55D-3215-F656-5C0F-5DC148F16E82}",
      L"{BE487CBE-40A4-4A08-2D36-B4A13FC3E584}",L"{CFCDD5A7-FCA2-78B6-2A43-A30C5411FFAE}",
      L"{3EDA100C-328E-E7CB-F374-03FADB19E73B}",L"{D0C2EFF9-83FA-CF5C-57FB-CC322859B360}",
      L"{649819FE-9A8C-F268-8544-6EE2DE26DE74}",L"{B8AF719B-8125-6051-ADF1-675DBD8B9B78}",
      L"{345B3E17-D011-5E85-E2F7-DBF7595C6BFF}"}) {
    wchar_t version[64]{};DWORD characters=64;
    check(MsiQueryProductStateW(code)==INSTALLSTATE_DEFAULT &&
        MsiGetProductInfoW(code,INSTALLPROPERTY_VERSIONSTRING,version,&characters)==ERROR_SUCCESS &&
        wcscmp(version,L"10.1.26100.9457")==0,"exact installed current MSI identities");
  }
}

auto hash_handle(HANDLE handle) {
  LARGE_INTEGER bytes{};
  check(GetFileSizeEx(handle,&bytes)!=FALSE && bytes.QuadPart>0 &&
      bytes.QuadPart<32LL*1024LL*1024LL*1024LL,"bounded source size");
  auto hash=ytec::imageformat::sha256_from_reader(static_cast<std::uint64_t>(bytes.QuadPart),4U*1024U*1024U,
      [&](std::uint64_t offset,std::size_t length)->ytec::clonecore::Result<std::vector<std::byte>> {
        LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
        DWORD read{};std::vector<std::byte> buffer(length);
        if(!SetFilePointerEx(handle,position,nullptr,FILE_BEGIN) ||
            !ReadFile(handle,buffer.data(),static_cast<DWORD>(length),&read,nullptr) || read!=length) {
          return ytec::clonecore::Result<std::vector<std::byte>>::failure({
              .code=ytec::clonecore::ErrorCode::io_failed,.native_code=GetLastError(),
              .operation=L"Isolated VM source hash",.message=L"Short read"});
        }
        return ytec::clonecore::Result<std::vector<std::byte>>::success(std::move(buffer));
      });
  check(hash.has_value(),"complete held source hash");
  return media::StagedMediaWimSeal{static_cast<std::uint64_t>(bytes.QuadPart),hash.take_value()};
}
std::string hex(const std::array<std::byte,32U>& value) {
  std::ostringstream result;result<<std::uppercase<<std::hex<<std::setfill('0');
  for(const auto item:value) {result<<std::setw(2)<<std::to_integer<unsigned>(item);}
  return result.str();
}
#ifdef YTEC_OWNED_WIM_COMMIT_V6
// Observe actual INF bytes instead of treating DISM exit0 as driver presence.
// Missing injection, discarded changes or an unrelated package must fail.
std::vector<std::filesystem::path> exact_inf_copies(const std::filesystem::path& mount,
    const std::string& expected_hash,std::uint64_t expected_size) {
  check(expected_size>0U && expected_size<1024U*1024U,"bounded selected INF");
  std::vector<UniqueHandle> parents;
  for(const auto& path:{mount,mount/L"Windows",mount/L"Windows/INF"}){
    UniqueHandle directory(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    FILE_ATTRIBUTE_TAG_INFO tag{};
    check(directory.valid() && GetFileInformationByHandleEx(directory.get(),FileAttributeTagInfo,&tag,sizeof(tag)) &&
        (tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0U && (tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)==0U,
        "offline INF ancestors must be held ordinary directories");
    parents.push_back(std::move(directory));
  }
  std::vector<std::filesystem::path> matches;
  std::error_code failure;
  std::filesystem::directory_iterator it(mount/L"Windows/INF",std::filesystem::directory_options::none,failure),end;
  check(!failure,"offline INF directory is enumerable");
  unsigned count{};
  for(;it!=end;it.increment(failure)) {
    check(!failure && ++count<=4096U,"bounded complete offline INF inventory");
    if(_wcsicmp(it->path().extension().c_str(),L".inf")!=0){continue;}
    UniqueHandle file(CreateFileW(it->path().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    check(file.valid(),"offline INF read hold");
    FILE_ATTRIBUTE_TAG_INFO tag{};LARGE_INTEGER size{};FILE_ID_INFO identity{};
    check(GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&tag,sizeof(tag)) &&
        GetFileInformationByHandleEx(file.get(),FileIdInfo,&identity,sizeof(identity)) &&
        GetFileSizeEx(file.get(),&size) && size.QuadPart>=0 &&
        (tag.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE))==0U &&
        ((tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)==0U || tag.ReparseTag==IO_REPARSE_TAG_WIM),
        "offline INF is ordinary content or an exact WIM projection, never an arbitrary link");
    if(static_cast<std::uint64_t>(size.QuadPart)!=expected_size){continue;}
    UniqueHandle content(CreateFileW(it->path().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    FILE_ID_INFO opened{};
    check(content.valid() && GetFileInformationByHandleEx(content.get(),FileIdInfo,&opened,sizeof(opened)) &&
        identity.VolumeSerialNumber==opened.VolumeSerialNumber &&
        std::memcmp(identity.FileId.Identifier,opened.FileId.Identifier,sizeof(identity.FileId.Identifier))==0,
        "WIM content reader observes the exact previously held INF identity");
    std::vector<wchar_t> final(32768U);
    const DWORD count_path=GetFinalPathNameByHandleW(content.get(),final.data(),static_cast<DWORD>(final.size()),VOLUME_NAME_DOS);
    check(count_path>0U && count_path<final.size(),"bounded WIM INF final path");
    std::wstring actual(final.data(),count_path);if(actual.starts_with(L"\\\\?\\")){actual.erase(0,4);}
    check(_wcsicmp(actual.c_str(),it->path().lexically_normal().c_str())==0,"WIM content cannot escape exact held path");
    if(hex(hash_handle(content.get()).sha256)==expected_hash){matches.push_back(it->path());}
  }
  check(!failure,"complete offline INF traversal");
  return matches;
}
bool exact_readonly_reopen(const std::vector<media::MountedMediaWimObservation>& rows,
    const std::shared_ptr<media::OwnedMediaWim>& owner) {
  if(rows.size()!=baseline_count+1U){return false;}
  std::vector<media::MountedMediaWimObservation> others;
  unsigned matches{};
  for(const auto& row:rows){
    if(row.mount_path==owner->mount_path().lexically_normal()){
      if(row.image_file_path!=owner->wim_path().lexically_normal()||row.image_index!=1U||row.read_write||!row.ready){return false;}
      ++matches;
    }else{others.push_back(row);}
  }
  return matches==1U && preserved_baseline(others);
}
#endif

// No timeout termination and no retry launch. The original child handle remains
// owned until signaled. An indeterminate wait parks this test, retaining the
// caller's source/runtime/WIM ownership; the host must preserve that VM state.
DWORD run_dism(const std::filesystem::path& executable,const std::vector<std::wstring>& arguments,
    const std::filesystem::path& work,const std::filesystem::path& scratch,
    const char* step) {
  const auto quote=[](const std::wstring& value) {
    check(!value.empty() && value.find_first_of(L"\"\r\n") == std::wstring::npos &&
        value.back()!=L'\\',"fixed test argument must be safely quotable");
    return L"\""+value+L"\"";
  };
  std::wstring command=quote(executable.native());
  for(const auto& argument:arguments) {command+=L" "+quote(argument);}
  SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
  const auto stdout_path=work/(std::string(step)+".stdout.log");
  const auto stderr_path=work/(std::string(step)+".stderr.log");
  UniqueHandle output(CreateFileW(stdout_path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,&security,
      CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
  UniqueHandle error(CreateFileW(stderr_path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,&security,
      CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
  UniqueHandle input(CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&security,
      OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
  check(output.valid() && error.valid() && input.valid(),"new owned child logs and null input");
  SIZE_T attribute_bytes{};
  (void)InitializeProcThreadAttributeList(nullptr,1,0,&attribute_bytes);
  check(attribute_bytes>0,"child attribute size");
  std::vector<std::byte> storage(attribute_bytes);
  auto attributes=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
  check(InitializeProcThreadAttributeList(attributes,1,0,&attribute_bytes)!=FALSE,"child attributes");
  struct AttributeGuard {LPPROC_THREAD_ATTRIBUTE_LIST value;~AttributeGuard(){DeleteProcThreadAttributeList(value);}} guard{attributes};
  HANDLE inherited[]={input.get(),output.get(),error.get()};
  check(UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,inherited,
      sizeof(inherited),nullptr,nullptr)!=FALSE,"only owned stdio handles may be inherited");
  STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);
  startup.StartupInfo.dwFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW;
  startup.StartupInfo.wShowWindow=SW_HIDE;
  startup.StartupInfo.hStdInput=input.get();startup.StartupInfo.hStdOutput=output.get();
  startup.StartupInfo.hStdError=error.get();startup.lpAttributeList=attributes;
  std::wstring environment;
  for(const auto& entry:std::vector<std::wstring>{L"PATH=C:\\Windows\\System32",L"SystemDrive=C:",
      L"SystemRoot=C:\\Windows",L"TEMP="+scratch.native(),L"TMP="+scratch.native(),L"windir=C:\\Windows"}) {
    environment+=entry;environment.push_back(L'\0');
  }
  environment.push_back(L'\0');
  PROCESS_INFORMATION process{};
  check(CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,TRUE,
      CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT|EXTENDED_STARTUPINFO_PRESENT,
      environment.data(),executable.parent_path().c_str(),&startup.StartupInfo,&process)!=FALSE,
      "absolute signed SDK child launch");
  UniqueHandle child(process.hProcess),thread(process.hThread);
  OriginalChildGuard original{child.get()};
  std::cout<<"SDK_CHILD_STARTED step="<<step<<" pid="<<process.dwProcessId<<std::endl;
  for(;;) {
    const auto waited=WaitForSingleObject(child.get(),15000);
    if(waited==WAIT_TIMEOUT) {std::cout<<"SDK_CHILD_LIVE pid="<<process.dwProcessId<<std::endl;continue;}
    if(waited!=WAIT_OBJECT_0) {
      std::cerr<<"SDK_CHILD_STATE_UNKNOWN_PRESERVE_VM code="<<GetLastError()<<std::endl;
      for(;;) {Sleep(INFINITE);}
    }
    DWORD exit{};
    if(!GetExitCodeProcess(child.get(),&exit)) {
      std::cerr<<"SDK_CHILD_EXIT_UNKNOWN_PRESERVE_VM code="<<GetLastError()<<std::endl;
      for(;;) {Sleep(INFINITE);}
    }
    std::cout<<"SDK_CHILD_TERMINAL step="<<step<<" exit="<<exit<<std::endl;
    return exit;
  }
}
}

int wmain(int argc,wchar_t** argv) {
  bool mount_started=false,discarded=false;
  try {
    wchar_t machine[256]{};DWORD size=256;
#ifdef YTEC_OWNED_WIM_RECOVERY_SOURCE_V8
    constexpr int expected_argc=3;
#else
    constexpr int expected_argc=2;
#endif
    check(argc==expected_argc && GetComputerNameW(machine,&size)!=FALSE &&
        _wcsicmp(machine,L"YTDADK-W10")==0,"dedicated synthetic VM only");
    verify_guest_boundary();
    auto environment=media::make_windows_adk_environment();
    const auto discovery=media::detect_windows_adk(*environment);
    if(!discovery.media_creation_permitted()) {
      for(const auto& candidate:discovery.candidates) {
        for(const auto& diagnostic:candidate.diagnostics) {
          std::cerr<<"PRODUCT_ADK_DIAGNOSTIC code="<<diagnostic.code
                   <<" native="<<diagnostic.native_code<<std::endl;
        }
      }
    }
    check(discovery.selected_candidate_index.has_value() &&
        discovery.media_creation_permitted(),"real product current ADK detection");
    const auto& verified_adk=discovery.candidates[*discovery.selected_candidate_index];
    check(verified_adk.deployment_tools_version==L"10.1.26100.9457" &&
        verified_adk.dism_file_version==media::FileVersion{10,0,26100,9457} &&
        !verified_adk.oscdimg_servicing_patch_applied &&
        !verified_adk.dism_servicing_patch_applied,"exact product9457 without fabricated legacy MSPs");
    std::cout<<"CURRENT_PRODUCT_ADK9457_DETECTION_PASS=1"<<std::endl;
    UniqueHandle receipt(CreateFileW(L"C:/Y-TEC-Test/ADK-Offline-Install-v7/install-receipt.json",
        GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(receipt.valid(),"original postinstall receipt read-only hold");
    const auto receipt_hash=hex(hash_handle(receipt.get()).sha256);
    check(std::wstring(receipt_hash.begin(),receipt_hash.end())==argv[1],"wrapper-bound original installed receipt");
#ifdef YTEC_OWNED_WIM_RECOVERY_SOURCE_V8
    UniqueHandle failed_receipt(CreateFileW(L"C:/Y-TEC-Test/vm14-source-reader-acceptance-v8.json",
        GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(failed_receipt.valid(),"known original source-reader terminal failure receipt held");
    const auto failed_hash=hex(hash_handle(failed_receipt.get()).sha256);
    check(std::wstring(failed_hash.begin(),failed_hash.end())==argv[2],"wrapper-authorized exact failed test evidence");
#endif
    const std::filesystem::path root=L"C:/Program Files (x86)/Windows Kits/10/Assessment and Deployment Kit";
    auto dism=root/L"Deployment Tools/amd64/DISM/dism.exe";
    auto source=root/L"Windows Preinstallation Environment/amd64/en-us/winpe.wim";
    // Native module identity compares Windows paths. Preserve the product's
    // exact loaded-module check; supply its canonical separator contract.
    dism.make_preferred();source.make_preferred();
    check(verified_adk.dism_path==dism && verified_adk.base_winpe_wim_path==source,
          "detected product inputs match exact fixture source");
    auto runtime_result=media::hold_signed_dism_api_runtime_tree(dism);
    check(runtime_result.has_value(),"fresh held Microsoft-signed installed runtime");
    auto runtime=runtime_result.take_value();
    UniqueHandle tool(CreateFileW(dism.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(tool.valid() && hex(hash_handle(tool.get()).sha256)==
        "D1C3112796A419A9ABB4EA6163ECFD50204C4868628F2EFCB3BFF74EA7F2B8C4",
        "exact current native DISM tool");
    UniqueHandle source_hold(CreateFileW(source.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    check(source_hold.valid(),"original installed WIM read-only no-delete hold");
    FILE_ATTRIBUTE_TAG_INFO tag{};
    check(GetFileInformationByHandleEx(source_hold.get(),FileAttributeTagInfo,&tag,sizeof(tag)) &&
        (tag.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))==0,"regular source WIM");
    const auto seal=hash_handle(source_hold.get());
    check(seal.bytes==340134390U && hex(seal.sha256)==
        "FBCBDB1C6651AB3A69384E9D4F95F2C02321318603849453B252E21E827C8197",
        "exact current WinPE base WIM");
#ifdef YTEC_OWNED_WIM_ADK_INPUTS_V10
    auto area=media::create_owned_media_wim_from_installed_adk(work_root,root);
#elif defined(YTEC_OWNED_WIM_SOURCE_READER_V8)
    auto area=media::create_owned_media_wim_from_source(work_root,source);
#else
    auto area=media::create_owned_media_wim_work_area(work_root);
#endif
    check(area.has_value(),"exclusive new owned work area");auto owner=area.take_value();
#ifdef YTEC_OWNED_WIM_RECOVERY_V1
    // Explicit lab recovery only. Never global cleanup, remount adoption,
    // automatic failure cleanup or product servicing on an existing root.
    auto native=media::make_windows_wim_mount_inspector(verified_adk,owner);
    check(native.has_value(),"new recovery query owner with verified signed runtime");
    auto inspector=native.take_value();
    auto before=inspector->inspect();
    check(before.has_value() && preserved_baseline(before.value()),"only the three known completed diagnostic mounts may be recovered");
    const auto scratch=owner->root()/L"recovery-cli-scratch";
    check(std::filesystem::create_directory(scratch),"new explicit recovery scratch");
    const auto log=owner->root()/L"explicit-recovery.log";
    for(unsigned index=0U;index<baseline_count;++index){
      const std::filesystem::path previous=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v"+std::to_wstring(baseline_versions[index]);
      const auto mount=previous/L"working/mount",wim=previous/L"working/media/sources/boot.wim";
      std::vector<UniqueHandle> directories;
      for(const auto& relative:{L"",L"working",L"working/mount",L"working/media",L"working/media/sources"}){
        const auto path=previous/relative;
        UniqueHandle held(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr));
        FILE_ATTRIBUTE_TAG_INFO directory_tag{};
        check(held.valid() && GetFileInformationByHandleEx(held.get(),FileAttributeTagInfo,&directory_tag,sizeof(directory_tag)) &&
            (directory_tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0U && (directory_tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)==0U,
            "recovery roots and exact mount parents are held ordinary directories");
        directories.push_back(std::move(held));
      }
      UniqueHandle staged(CreateFileW(wim.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
          nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
      FILE_ATTRIBUTE_TAG_INFO staged_tag{};FILE_STANDARD_INFO standard{};
      check(staged.valid() && GetFileInformationByHandleEx(staged.get(),FileAttributeTagInfo,&staged_tag,sizeof(staged_tag)) &&
          GetFileInformationByHandleEx(staged.get(),FileStandardInfo,&standard,sizeof(standard)) && standard.NumberOfLinks==1U &&
          (staged_tag.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE))==0U,
          "exact old diagnostic WIM is held as a single ordinary file");
      const auto old_seal=hash_handle(staged.get());
      check(old_seal.bytes==seal.bytes && old_seal.sha256==seal.sha256,
          "recovery must not discard a modified or unrelated WIM artifact");
      std::cout<<"EXPLICIT_DIAGNOSTIC_DISCARD_AUTHORIZED version="<<baseline_versions[index]<<" base_wim_unchanged=1"<<std::endl;
#ifdef YTEC_OWNED_WIM_RECOVERY_RETRY_V2
      // The original discard reached terminal c1420117 because this recovery
      // held the mount root open. Match the production terminal-release shape:
      // retain the exact outer root/ancestors, release all WIM descendants.
      // This is serial lab recovery of fixed known artifacts, not a general
      // adoption/servicing authorization for invalid mounts.
      staged.reset();directories.resize(1U);
#endif
      check(run_dism(dism,{L"/English",L"/Unmount-Image",L"/MountDir:"+mount.lexically_normal().native(),
          L"/Discard",L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},owner->root(),scratch,
          ("discard-v"+std::to_string(baseline_versions[index])).c_str())==0,"discard only the exact unmodified completed diagnostic mount");
      auto after=inspector->inspect();check(after.has_value() && after.value().size()==baseline_count-index-1U,"only one exact diagnostic mount removed");
      for(const auto& row:after.value()){
        bool expected{};
        for(unsigned remaining=index+1U;remaining<baseline_count;++remaining){
          const std::filesystem::path remaining_root=L"C:/Y-TEC-Test/Current-SDK-Owned-Wim-v"+std::to_wstring(baseline_versions[remaining]);
          if(row.mount_path==(remaining_root/L"working/mount").lexically_normal() &&
              row.image_file_path==(remaining_root/L"working/media/sources/boot.wim").lexically_normal() &&
              row.image_index==1U && row.read_write && row.ready){expected=true;}
        }
        check(expected,"only the exact remaining diagnostic mounts are unchanged");
      }
    }
    check(inspector->close().has_value(),"explicit recovery query SDK shutdown");
    const auto after_source=hash_handle(source_hold.get());
    check(after_source.bytes==seal.bytes && after_source.sha256==seal.sha256,"original ADK base WIM remains unchanged after explicit recovery");
    verify_guest_boundary();
    std::cout<<"EXPLICIT_DIAGNOSTIC_MOUNT_RECOVERY_PASS=1; zero mounts; no WIM root or log deletion"<<std::endl;
    return 0;
#else
#ifndef YTEC_OWNED_WIM_SOURCE_READER_V8
    std::filesystem::create_directories(owner->wim_path().parent_path());
    check(std::filesystem::create_directory(owner->mount_path()),"new mount directory");
#endif
    const auto scratch=owner->root()/L"cli-scratch";
    check(std::filesystem::create_directory(scratch),"new scratch directory");
#ifdef YTEC_OWNED_WIM_SOURCE_READER_V8
    const auto native_source=owner->source_wim_seal();
    check(native_source.has_value()&&native_source.value().bytes==seal.bytes&&native_source.value().sha256==seal.sha256,
        "native copied/verified original input agrees with independently pinned current WIM");
#ifdef YTEC_OWNED_WIM_ADK_INPUTS_V10
    auto held_adk=owner->installed_adk_report();
    check(held_adk.has_value()&&held_adk.value().dism_path==dism&&
        held_adk.value().dism_file_version==media::FileVersion{10,0,26100,9457},"native input factory's installed ADK metadata");
    held_adk.value().dism_path=L"C:/not-an-adk/dism.exe";held_adk.value().media_creation_permitted=false;
    check(owner->installed_adk_report().value().dism_path==dism,
        "returned metadata cannot mutate native held input admission");
    runtime.reset();
    check(owner->revalidate_installed_adk_inputs().has_value(),"native owner retains all inputs after external runtime lease release");
    check_input_delete_handle(verified_adk.winpe_root/L"amd64/WinPE_OCs/WinPE-FontSupport-JA-JP.cab",true);
    check_input_delete_handle(verified_adk.make_winpe_media_path,true);
    std::cout<<"CURRENT_PRODUCT_NATIVE_ADK_INPUT_BUNDLE_PASS=1"<<std::endl;
#endif
    source_hold.reset();
    check(owner->revalidate_source_wim().has_value(),"source factory retains concrete original input after outer source reader closes");
    UniqueHandle source_delete(CreateFileW(source.c_str(),DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(!source_delete.valid()&&GetLastError()==ERROR_SHARING_VIOLATION,"native source alone excludes original deletion throughout WIM servicing");
    std::cout<<"CURRENT_PRODUCT_NATIVE_SOURCE_COPY_HOLD_PASS=1"<<std::endl;
#else
    check(CopyFileW(source.c_str(),owner->wim_path().c_str(),TRUE)!=FALSE,"copy original source into owned WIM only");
    check(SetFileAttributesW(owner->wim_path().c_str(),FILE_ATTRIBUTE_NORMAL)!=FALSE,"working copy attributes only");
    check(owner->capture_staged_wim(seal).has_value(),"held source-to-working complete seal");
#endif
    auto native=media::make_windows_wim_mount_inspector(verified_adk,owner);
    if(!native){std::cerr<<"SDK_INITIALIZATION_ERROR code="<<native.error().native_code<<std::endl;}
    check(native.has_value(),"typed native SDK inspector initialization");auto inspector=native.take_value();
    auto before=inspector->inspect();check(before.has_value() && preserved_baseline(before.value()),"exact baseline mounts preserved before new owned mount");
#ifdef YTEC_OWNED_WIM_METADATA_V11
    const auto image=inspector->inspect_owned_rescue_wim();
    if(!image){std::cerr<<"OWNED_RESCUE_WIM_METADATA_ERROR code="<<image.error().native_code
        <<" message="<<utf8(image.error().message)<<std::endl;}
    check(image.has_value(),"real native owned WIM format/x64/WindowsPE verification before mount");
    check(image.value().image_index==1U&&image.value().architecture==PROCESSOR_ARCHITECTURE_AMD64&&
        image.value().major_version==10U&&image.value().installation_type==L"WindowsPE"&&image.value().image_bytes>0U,
        "independent current WinPE metadata expectations");
    std::cout<<"CURRENT_PRODUCT_NATIVE_WIM_METADATA_PASS=1 index="<<image.value().image_index
        <<" architecture="<<image.value().architecture<<" build="<<image.value().build<<std::endl;
#endif
    check(!owner->revalidate_mounted_wim(*inspector),"plain unmounted directory must be rejected");
#ifdef YTEC_OWNED_WIM_ADK_INPUTS_V10
    check(owner->revalidate_installed_adk_inputs().has_value(),"all installed ADK inputs still held before servicing");
#else
    check(runtime->revalidate().has_value(),"runtime still held before servicing");
#endif
    const auto log=owner->root()/L"cli-servicing.log";
    mount_started=true;
#ifdef YTEC_OWNED_WIM_NATIVE_SERVICING_V13
    const auto native_mount=inspector->mount_owned_rescue_wim();
    if(!native_mount){std::cerr<<"NATIVE_MOUNT_ERROR code="<<native_mount.error().native_code
        <<" message="<<utf8(native_mount.error().message)<<std::endl;}
    check(native_mount.has_value(),"native fixed-path mount must succeed without caller DISM command");
    std::cout<<"CURRENT_PRODUCT_NATIVE_WIM_MOUNT_PASS=1"<<std::endl;
    check(!inspector->mount_owned_rescue_wim(),"duplicate native mount rejected while first mount remains owned");
#else
    check(run_dism(dism,{L"/English",L"/Mount-Image",L"/ImageFile:"+owner->wim_path().native(),
        L"/Index:1",L"/MountDir:"+owner->mount_path().native(),L"/CheckIntegrity",
        L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},owner->root(),scratch,"mount")==0,
        "owned current WIM index1 read-write mount");
#endif
    auto binding=owner->revalidate_mounted_wim(*inspector);
    if(!binding){std::cerr<<"SDK_BINDING_ERROR code="<<binding.error().native_code<<std::endl;}
    check(binding.has_value(),"native source/index/read-write/status and owned identities agree");
    std::cout<<"CURRENT_SDK_NATIVE_WIM_BINDING_PASS=1"<<std::endl;

    // Closing the first inspector relinquishes the global API reservation.
    // The native product platform must create its own fresh inspector, input
    // leases and one-shot process workspace; no fake SDK or runner is supplied.
    check(inspector->close().has_value(),"close initial inspector before product session");
    const auto drivers=media::discover_current_pc_driver_candidates();
    const auto selected=std::find_if(drivers.candidates.begin(),drivers.candidates.end(),
        [](const auto& candidate){return candidate.selectable;});
    std::cout<<"CURRENT_VM_DRIVER_CANDIDATES count="<<drivers.candidates.size()
             <<" completed="<<drivers.completed<<std::endl;
    check(drivers.completed && selected!=drivers.candidates.end(),
          "selectable signed x64 current-VM driver must exist");
    const std::array<std::string,1U> selection{selected->evidence.candidate_id};
    auto plan=media::build_driver_injection_plan(verified_adk,owner->mount_path(),
        drivers.candidates,selection);
    if(!plan){std::cerr<<"PRODUCT_DRIVER_PLAN_ERROR code="<<plan.error().native_code<<std::endl;}
    check(plan.has_value() && plan.value().items().size()==1U,
          "one explicitly selected current-VM package plan");
#ifdef YTEC_OWNED_WIM_COMMIT_V6
    UniqueHandle selected_inf(CreateFileW(plan.value().items()[0].inf_path.c_str(),GENERIC_READ,
        FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(selected_inf.valid(),"selected original INF held through commit/reopen");
    const auto inf_seal=hash_handle(selected_inf.get());
    const auto inf_hash=hex(inf_seal.sha256);
    check(exact_inf_copies(owner->mount_path(),inf_hash,inf_seal.bytes).empty(),
        "fixture driver bytes must be absent before actual injection");
    std::cout<<"SELECTED_INF_ABSENT_BEFORE_INJECTION_PASS=1 sha256="<<inf_hash<<std::endl;
#endif
    auto platform=media::make_windows_driver_injection_platform(verified_adk,owner);
    check(platform.has_value(),"real native product driver platform");
    auto injected=media::execute_driver_injection(plan.value(),*platform.value());
    if(!injected){std::cerr<<"PRODUCT_DRIVER_SESSION_ERROR code="<<injected.error().native_code
        <<" operation="<<utf8(injected.error().operation)<<" message="<<utf8(injected.error().message)<<std::endl;}
    check(injected.has_value() && injected.value().completed_commands==1U,
          "native product selected driver add and confirmed SDK finish");
    std::cout<<"CURRENT_PRODUCT_DRIVER_SESSION_PASS=1 completed=1"<<std::endl;
#ifdef YTEC_OWNED_WIM_SOURCE_READER_V8
    platform.value().reset();
#endif
    auto reopened=media::make_windows_wim_mount_inspector(verified_adk,owner);
    check(reopened.has_value(),"fresh inspector after finished product session");
    inspector=reopened.take_value();
    check(owner->revalidate_mounted_wim(*inspector).has_value(),
          "owned binding still exact after selected driver servicing");
#ifdef YTEC_OWNED_WIM_COMMIT_V6
    const auto added=exact_inf_copies(owner->mount_path(),inf_hash,inf_seal.bytes);
    check(added.size()==1U && added[0].filename().native().starts_with(L"oem"),
        "exact selected INF must have one newly published OEM copy");
    const auto published_name=added[0].filename();
    std::cout<<"SELECTED_INF_ADDED_PASS=1 published="<<utf8(published_name.native())<<std::endl;
#endif
#ifdef YTEC_OWNED_WIM_SOURCE_READER_V8
    const auto after_source=[&]{
      UniqueHandle observed_source(CreateFileW(source.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
          OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
      check(observed_source.valid()&&owner->revalidate_source_wim().has_value(),"independent original source observation after driver servicing");
      return hash_handle(observed_source.get());
    }();
#else
    const auto after_source=hash_handle(source_hold.get());
#endif
    check(after_source.bytes==seal.bytes && after_source.sha256==seal.sha256,"original source unchanged while working copy mounted");
#ifndef YTEC_OWNED_WIM_NATIVE_SERVICING_V13
    check(owner->release_staged_wim_for_unmount().has_value(),"release exact working binding before discard");
    check(!owner->revalidate_mounted_wim(*inspector),"released binding cannot authorize again");
#endif
#ifdef YTEC_OWNED_WIM_COMMIT_V6
#ifdef YTEC_OWNED_WIM_NATIVE_SERVICING_V13
    const auto native_commit=inspector->commit_owned_rescue_wim();
    if(!native_commit){std::cerr<<"NATIVE_COMMIT_ERROR code="<<native_commit.error().native_code
        <<" message="<<utf8(native_commit.error().message)<<std::endl;}
    check(native_commit.has_value(),"native exact owned commit must preserve selected driver without caller command");
    check(!owner->revalidate_mounted_wim(*inspector),"native commit terminally releases working binding");
    check(!inspector->commit_owned_rescue_wim(),"second commit rejected without a mounted WIM");
    std::cout<<"CURRENT_PRODUCT_NATIVE_WIM_COMMIT_PASS=1"<<std::endl;
#else
    check(run_dism(dism,{L"/English",L"/Unmount-Image",L"/MountDir:"+owner->mount_path().native(),
        L"/Commit",L"/CheckIntegrity",L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},owner->root(),scratch,"commit")==0,
        "commit only exact owned working WIM after successful product session");
#endif
    auto committed_mounts=inspector->inspect();
    check(committed_mounts.has_value() && preserved_baseline(committed_mounts.value()),"own writable mount absent after commit");
#ifdef YTEC_OWNED_WIM_SOURCE_READER_V8
    mount_started=false;
#endif
    UniqueHandle committed(CreateFileW(owner->wim_path().c_str(),GENERIC_READ,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    check(committed.valid(),"quiescent committed artifact held against writers and deletion");
    const auto committed_seal=hash_handle(committed.get());
#ifdef YTEC_OWNED_WIM_SOURCE_READER_V8
    mount_started=true;
#endif
    check(committed_seal.sha256!=seal.sha256,"committed output differs from unchanged source WIM");
    check(run_dism(dism,{L"/English",L"/Mount-Image",L"/ImageFile:"+owner->wim_path().native(),
        L"/Index:1",L"/MountDir:"+owner->mount_path().native(),L"/ReadOnly",L"/CheckIntegrity",
        L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},owner->root(),scratch,"reopen-readonly")==0,
        "remount committed artifact read-only without adopting or resealing owner");
    auto readonly_mounts=inspector->inspect();
    check(readonly_mounts.has_value() && exact_readonly_reopen(readonly_mounts.value(),owner),
        "native committed readonly image identity/index/state and prior baselines agree");
    check(!owner->revalidate_mounted_wim(*inspector),"released owner must not authorize reopened readonly servicing");
    const auto persisted=exact_inf_copies(owner->mount_path(),inf_hash,inf_seal.bytes);
    check(persisted.size()==1U && persisted[0].filename()==published_name,
        "exact added INF bytes and published name persist through commit/reopen");
    const auto readonly_seal=hash_handle(committed.get());
    check(readonly_seal.bytes==committed_seal.bytes && readonly_seal.sha256==committed_seal.sha256,
        "readonly remount cannot change held committed WIM bytes");
    const auto original_inf_after=hash_handle(selected_inf.get());
    check(original_inf_after.bytes==inf_seal.bytes && original_inf_after.sha256==inf_seal.sha256,
        "original driver INF unchanged after commit/reopen");
    std::cout<<"CURRENT_PRODUCT_DRIVER_COMMIT_REOPEN_PASS=1 wim_sha256="<<hex(committed_seal.sha256)<<std::endl;
    committed.reset();
#endif
    check(run_dism(dism,{L"/English",L"/Unmount-Image",L"/MountDir:"+owner->mount_path().native(),
        L"/Discard",L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},owner->root(),scratch,"discard")==0,
        "discard exact owned mount only");
    auto after=inspector->inspect();check(after.has_value() && preserved_baseline(after.value()),"new native mount absent and exact baseline preserved after own discard");
    discarded=true;
#ifdef YTEC_OWNED_WIM_ADK_INPUTS_V10
    check(owner->revalidate_installed_adk_inputs().has_value(),"installed ADK bundle unchanged through terminal servicing");
#else
    check(runtime->revalidate().has_value(),"signed runtime unchanged through terminal servicing");
#endif
    check(inspector->close().has_value(),"confirmed native API shutdown");
#ifdef YTEC_OWNED_WIM_SOURCE_READER_V8
    auto read_handoff=owner->hold_quiescent_wim_for_reading();
    if(!read_handoff){std::cerr<<"NATIVE_COMMITTED_READER_ERROR code="<<read_handoff.error().native_code
        <<" message="<<utf8(read_handoff.error().message)<<std::endl;}
    check(read_handoff.has_value(),"actual DISM commit/reopen preserves original WIM/parent IDs for native readonly handoff");
    auto media_reader=read_handoff.take_value();
    check(media_reader->seal().bytes==committed_seal.bytes&&media_reader->seal().sha256==committed_seal.sha256,
        "native final reader agrees with independently held committed bytes after readonly discard");
    std::cout<<"CURRENT_PRODUCT_NATIVE_COMMITTED_READER_PASS=1 sha256="<<hex(media_reader->seal().sha256)<<std::endl;
    inspector.reset();owner.reset();
    UniqueHandle after_delete(CreateFileW(source.c_str(),DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(!after_delete.valid()&&GetLastError()==ERROR_SHARING_VIOLATION,"final media reader alone retains original input after SDK/outer owner release");
#ifdef YTEC_OWNED_WIM_ADK_INPUTS_V10
    check_input_delete_handle(verified_adk.winpe_root/L"amd64/WinPE_OCs/WinPE-FontSupport-JA-JP.cab",true);
    check_input_delete_handle(verified_adk.make_winpe_media_path,true);
#endif
    check(media_reader->revalidate().has_value(),"final artifact identity unchanged after readonly reopen/discard");
    media_reader.reset();
#ifdef YTEC_OWNED_WIM_ADK_INPUTS_V10
    check_input_delete_handle(verified_adk.winpe_root/L"amd64/WinPE_OCs/WinPE-FontSupport-JA-JP.cab",false);
    check_input_delete_handle(verified_adk.make_winpe_media_path,false);
    std::cout<<"CURRENT_PRODUCT_NATIVE_ADK_INPUT_LIFETIME_PASS=1"<<std::endl;
#endif
    {
      UniqueHandle released_source(CreateFileW(source.c_str(),DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
          nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      check(released_source.valid(),"last native media-reader release restores source delete-handle access without deletion");
    }
    source_hold.reset(CreateFileW(source.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    check(source_hold.valid(),"original input readable after final lease release");
    const auto final_source=hash_handle(source_hold.get());
    check(final_source.bytes==seal.bytes&&final_source.sha256==seal.sha256,"native source input bytes unchanged through final media-reader release");
    std::cout<<"CURRENT_PRODUCT_NATIVE_SOURCE_READER_LIFETIME_PASS=1"<<std::endl;
#endif
    verify_guest_boundary();
    std::cout<<"CURRENT_SDK_OWNED_WIM_COMPONENT_PASS=1\n"
#ifdef YTEC_OWNED_WIM_COMMIT_V6
             <<"One package commit/reopen passed; GUI and final media remain unaccepted"<<std::endl;
#else
             <<"One current-VM package session passed; GUI, commit/reopen and final media remain unaccepted"<<std::endl;
#endif
    return 0;
#endif
  } catch(const std::exception& failure) {
    std::cerr<<"FAIL: "<<failure.what()<<std::endl;
    if(mount_started && !discarded) {std::cerr<<"EXACT_OWNED_MOUNT_RECOVERY_REQUIRED=1 No automatic cleanup; preserve "<<utf8(work_root)<<std::endl;}
    return 1;
  }
}
