#include "ytec/mediabuilder/rescue_wim_bridge.h"
#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/mediabuilder/driver_execution.h"
#include "ytec/mediabuilder/driver_source_lease.h"
#include "ytec/mediabuilder/efi_boot_file.h"
#include "ytec/clonecore/unique_handle.h"
#include "ytec/imageformat/sha256.h"
#include "rescue_payload_pins.h"
#include <Windows.h>
#include <bcrypt.h>
#include <objbase.h>
#include <algorithm>
#include <array>
#include <map>
#include <mutex>
#include <span>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include <new>
#include <iterator>
#include <optional>
namespace {
bool memory_copy(void* destination,const void* source,std::size_t bytes) noexcept {
  if(!destination||!source){return false;}
  // Kernel-checked copies in this process only. Invalid source/output pages
  // fail without a broad SEH filter masking unrelated runtime exceptions.
  SIZE_T copied{};
  return ReadProcessMemory(GetCurrentProcess(),source,destination,bytes,&copied)!=FALSE&&copied==bytes;
}
struct AbiHeader {std::uint32_t bytes,version;};
std::uint32_t header(const void* input,std::uint32_t expected,std::uint32_t version=1U) noexcept {
  AbiHeader value{};
  if(!memory_copy(&value,input,sizeof(value))||value.bytes!=expected){return ERROR_INVALID_PARAMETER;}
  return value.version==version?ERROR_SUCCESS:ERROR_REVISION_MISMATCH;
}
bool copy_path(const wchar_t* input,std::wstring& value,bool optional=false){
  if(!input){return optional;}
  for(std::size_t index=0U;index<32768U;++index){
    wchar_t item{};if(!memory_copy(&item,input+index,sizeof(item))){return false;}
    if(item==0){return optional||!value.empty();}
    if(item<32){return false;}value.push_back(item);
  }
  return false;
}
bool local_path(const std::wstring& value){
  const std::filesystem::path path=value;
  const auto root=path.root_name().native();
  if(!path.is_absolute()||root.size()!=2U||root[1]!=L':'||path==path.root_path()){
    return false;
  }
  if((root[0]<L'A'||root[0]>L'Z')&&(root[0]<L'a'||root[0]>L'z')){return false;}
  // A drive-letter spelling also names mapped network drives. Reject them
  // before any source enumeration/open, not after a remote path was touched.
  const std::wstring drive=root+L"\\";
  const UINT type=GetDriveTypeW(drive.c_str());
  if(type==DRIVE_UNKNOWN||type==DRIVE_NO_ROOT_DIR||type==DRIVE_REMOTE){return false;}
  for(const auto& item:path){const auto text=item.native();
    if(item==L".."||item==L"."||(item!=path.root_name()&&text.find(L':')!=std::wstring::npos)){
      return false;
    }
  }
  return true;
}
struct Request {
  std::wstring root,adk,package,manufacturer;
  std::uint32_t intent{},boot_profile{};std::vector<std::string> ids;std::string media_id;
};
std::uint32_t parse_request(const YTecRescueWimRequestV1* input,Request& output){
  auto code=header(input,sizeof(YTecRescueWimRequestV1));if(code!=ERROR_SUCCESS){return code;}
  YTecRescueWimRequestV1 request{};
  if(!memory_copy(&request,input,sizeof(request))||request.reserved!=0U||request.reserved2!=0U||
      request.driver_intent>3U||request.selected_ids_bytes>16384U){return ERROR_INVALID_PARAMETER;}
  if((request.driver_intent==0U)!=(request.selected_ids_bytes==0U)){return ERROR_INVALID_PARAMETER;}
  std::string ids(request.selected_ids_bytes+1U,'\0');
  if(request.selected_ids){
    if(!memory_copy(ids.data(),request.selected_ids,ids.size())){return ERROR_INVALID_PARAMETER;}
  }else if(request.selected_ids_bytes!=0U){return ERROR_INVALID_PARAMETER;}
  if(ids.back()!=0){return ERROR_INVALID_PARAMETER;}ids.pop_back();
  std::string current;
  for(const auto ch:ids){
    if(ch=='\n'){
      if(current.empty()){return ERROR_INVALID_PARAMETER;}output.ids.push_back(std::move(current));current.clear();
    }else{
      if(ch<33||ch>126||current.size()>=128U){return ERROR_INVALID_PARAMETER;}current.push_back(ch);
    }
  }
  if(!ids.empty()){
    if(current.empty()){return ERROR_INVALID_PARAMETER;}output.ids.push_back(std::move(current));
  }
  if(output.ids.size()>64U){return ERROR_INVALID_PARAMETER;}
  if(!copy_path(request.new_root,output.root)||!copy_path(request.installed_adk_root,output.adk)||
      !copy_path(request.product_package_root,output.package)||!copy_path(request.manufacturer_root,output.manufacturer,true)||
      !local_path(output.root)||!local_path(output.adk)||!local_path(output.package)){
    return ERROR_INVALID_PARAMETER;
  }
  output.intent=request.driver_intent;
  if(output.intent<2U&&!output.manufacturer.empty()){return ERROR_INVALID_PARAMETER;}
  if(output.intent>=2U&&!local_path(output.manufacturer)){return ERROR_INVALID_PARAMETER;}
  return ERROR_SUCCESS;
}
std::uint32_t parse_request(const YTecRescueWimRequestV2* input,Request& output){
  const auto code=header(input,sizeof(YTecRescueWimRequestV2),2U);if(code!=ERROR_SUCCESS){return code;}
  YTecRescueWimRequestV2 request{};
  if(!memory_copy(&request,input,sizeof(request))||request.boot_profile>1U||request.reserved3!=0U){return ERROR_INVALID_PARAMETER;}
  const YTecRescueWimRequestV1 common{.struct_bytes=sizeof(YTecRescueWimRequestV1),.abi_version=1U,
      .driver_intent=request.driver_intent,.reserved=request.reserved,.new_root=request.new_root,
      .installed_adk_root=request.installed_adk_root,.product_package_root=request.product_package_root,
      .manufacturer_root=request.manufacturer_root,.selected_ids=request.selected_ids,
      .selected_ids_bytes=request.selected_ids_bytes,.reserved2=request.reserved2};
  const auto parsed=parse_request(&common,output);if(parsed!=ERROR_SUCCESS){return parsed;}
  output.boot_profile=request.boot_profile;
  if(request.media_id){
    std::array<char,37U> guid{};
    for(std::size_t index=0U;index<guid.size();++index){
      if(!memory_copy(&guid[index],request.media_id+index,sizeof(char))){return ERROR_INVALID_PARAMETER;}
      const auto ch=guid[index];if(index==36U){if(ch!=0){return ERROR_INVALID_PARAMETER;}break;}
      if(index==8U||index==13U||index==18U||index==23U){if(ch!='-'){return ERROR_INVALID_PARAMETER;}}
      else if(!((ch>='0'&&ch<='9')||(ch>='a'&&ch<='f'))){return ERROR_INVALID_PARAMETER;}
    }
    output.media_id.assign(guid.data(),36U);
  }
  return ERROR_SUCCESS;
}

namespace media=ytec::mediabuilder;
using ytec::clonecore::UniqueHandle;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(DWORD code){throw Failure{code?code:ERROR_GEN_FAILURE};}
void require(const ytec::clonecore::Status& status){if(!status){fail(status.error().native_code);}}
template<class T> T take(ytec::clonecore::Result<T> result){
  if(!result){fail(result.error().native_code);}return result.take_value();
}
std::string hex(const std::array<std::byte,32U>& digest){
  std::string value;value.reserve(64U);
  for(const auto byte:digest){const auto n=std::to_integer<unsigned>(byte);
    value.push_back("0123456789ABCDEF"[n>>4U]);value.push_back("0123456789ABCDEF"[n&15U]);}
  return value;
}
bool same_path(const std::filesystem::path& a,const std::filesystem::path& b){
  const auto x=a.lexically_normal().native(),y=b.lexically_normal().native();
  return CompareStringOrdinal(x.c_str(),static_cast<int>(x.size()),y.c_str(),static_cast<int>(y.size()),TRUE)==CSTR_EQUAL;
}
bool within(const std::filesystem::path& a,const std::filesystem::path& b){
  const auto p=a.lexically_normal(),c=b.lexically_normal();auto left=p.begin(),right=c.begin();
  for(;left!=p.end();++left,++right){if(right==c.end()||!same_path(*left,*right)){return false;}}return true;
}
UniqueHandle ordinary(const std::filesystem::path& path,bool directory,DWORD access,DWORD sharing){
  UniqueHandle handle(CreateFileW(path.c_str(),access,sharing,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:FILE_FLAG_SEQUENTIAL_SCAN),nullptr));
  if(!handle){fail(GetLastError());}
  FILE_ATTRIBUTE_TAG_INFO tag{};FILE_STANDARD_INFO standard{};
  if(!GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&tag,sizeof(tag))||
      !GetFileInformationByHandleEx(handle.get(),FileStandardInfo,&standard,sizeof(standard))){fail(GetLastError());}
  if(((tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0U)!=directory||
      (tag.FileAttributes&(FILE_ATTRIBUTE_DEVICE|FILE_ATTRIBUTE_REPARSE_POINT))!=0U||
      (!directory&&standard.NumberOfLinks!=1U)){fail(ERROR_REPARSE_TAG_INVALID);}
  std::vector<wchar_t> buffer(32768U);
  const auto count=GetFinalPathNameByHandleW(handle.get(),buffer.data(),static_cast<DWORD>(buffer.size()),VOLUME_NAME_DOS);
  if(count==0U||count>=buffer.size()){fail(GetLastError());}
  std::wstring final(buffer.data(),count);if(final.starts_with(L"\\\\?\\")){final.erase(0U,4U);}
  if(!same_path(final,path)){fail(ERROR_BAD_PATHNAME);}return handle;
}
media::StagedMediaWimSeal hash(HANDLE handle){
  LARGE_INTEGER size{};
  if(!GetFileSizeEx(handle,&size)||size.QuadPart<=0||size.QuadPart>128LL*1024LL*1024LL){fail(ERROR_FILE_INVALID);}
  auto digest=take(ytec::imageformat::sha256_from_reader(static_cast<std::uint64_t>(size.QuadPart),1024U*1024U,
      [handle](std::uint64_t offset,std::size_t length)->ytec::clonecore::Result<std::vector<std::byte>>{
        LARGE_INTEGER position{};position.QuadPart=static_cast<LONGLONG>(offset);
        std::vector<std::byte> bytes(length);DWORD read{};
        if(!SetFilePointerEx(handle,position,nullptr,FILE_BEGIN)||!ReadFile(handle,bytes.data(),static_cast<DWORD>(length),&read,nullptr)||read!=length){
          return ytec::clonecore::Result<std::vector<std::byte>>::failure({.code=ytec::clonecore::ErrorCode::io_failed,
              .native_code=GetLastError(),.operation=L"製品入力の照合",.message=L"完全な読取りを確認できません"});
        }
        return ytec::clonecore::Result<std::vector<std::byte>>::success(std::move(bytes));
      }));
  return {static_cast<std::uint64_t>(size.QuadPart),digest};
}
struct InputFile {
  std::filesystem::path relative,path;UniqueHandle projection,file;
  std::vector<UniqueHandle> parents;media::StagedMediaWimSeal seal;
};
std::vector<UniqueHandle> held_parents(const std::filesystem::path& file){
  std::vector<std::filesystem::path> paths;std::vector<UniqueHandle> result;
  for(auto parent=file.parent_path();!parent.empty();parent=parent.parent_path()){
    if(paths.size()>=256U){fail(ERROR_BAD_PATHNAME);}paths.push_back(parent);
    if(parent==parent.root_path()){break;}
  }
  for(auto it=paths.rbegin();it!=paths.rend();++it){result.push_back(ordinary(*it,true,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE));}
  return result;
}
InputFile held_input(const std::filesystem::path& path,const std::filesystem::path& relative){
  InputFile input;input.path=path;input.relative=relative;
  std::vector<std::filesystem::path> ancestors;
  for(auto parent=path.parent_path();!parent.empty();parent=parent.parent_path()){
    if(ancestors.size()>=256U){fail(ERROR_BAD_PATHNAME);}ancestors.push_back(parent);
    if(parent==parent.root_path()){break;}
  }
  for(auto it=ancestors.rbegin();it!=ancestors.rend();++it){input.parents.push_back(ordinary(*it,true,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE));}
  input.file=ordinary(path,false,GENERIC_READ,FILE_SHARE_READ);input.seal=hash(input.file.get());return input;
}
void copy_new(const InputFile& source,const std::filesystem::path& destination){
  auto parents=held_parents(destination);
  UniqueHandle output(CreateFileW(destination.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,
      nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  if(!output){fail(GetLastError());}
  LARGE_INTEGER start{};if(!SetFilePointerEx(source.file.get(),start,nullptr,FILE_BEGIN)){fail(GetLastError());}
  std::vector<std::byte> buffer(65536U);auto remaining=source.seal.bytes;
  while(remaining!=0U){const auto length=static_cast<DWORD>(std::min<std::uint64_t>(remaining,buffer.size()));DWORD read{},written{};
    if(!ReadFile(source.file.get(),buffer.data(),length,&read,nullptr)||read!=length||
        !WriteFile(output.get(),buffer.data(),length,&written,nullptr)||written!=length){fail(GetLastError());}
    remaining-=length;
  }
  if(!FlushFileBuffers(output.get())){fail(GetLastError());}
  const auto observed=hash(output.get());
  if(observed.bytes!=source.seal.bytes||observed.sha256!=source.seal.sha256){fail(ERROR_CRC);}
}
media::StagedMediaWimSeal text_new(const std::filesystem::path& path,std::string_view text){
  auto parents=held_parents(path);
  UniqueHandle output(CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,
      FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));if(!output){fail(GetLastError());}
  if(text.empty()||text.size()>65536U){fail(ERROR_INVALID_PARAMETER);}
  DWORD written{};
  if(!WriteFile(output.get(),text.data(),static_cast<DWORD>(text.size()),&written,nullptr)||written!=text.size()||!FlushFileBuffers(output.get())){fail(GetLastError());}
  LARGE_INTEGER start{};std::string observed(text.size(),'\0');DWORD read{};
  if(!SetFilePointerEx(output.get(),start,nullptr,FILE_BEGIN)||!ReadFile(output.get(),observed.data(),static_cast<DWORD>(observed.size()),&read,nullptr)||read!=text.size()||observed!=text){fail(ERROR_CRC);}
  return hash(output.get());
}
std::filesystem::path destination_relative(const std::filesystem::path& path){
  return path.begin()->native()==L"winpe"?path.filename():path;
}
class Build final {
 public:
  explicit Build(Request request):request_(std::move(request)){}
  void run(){
    if(within(request_.package,request_.root)||within(request_.root,request_.package)||
        within(request_.adk,request_.root)||within(request_.root,request_.adk)){fail(ERROR_BAD_PATHNAME);}
    // The native DLL embeds lengths/hashes of this build's self-authored PE
    // binaries and existing license/SBOM files, never caller trust assertions.
    for(const auto& pin:media::bridge_detail::payload_pins){
      auto input=held_input(std::filesystem::path(request_.package)/pin.relative,std::filesystem::path(pin.relative));
      if(input.seal.bytes!=pin.bytes||hex(input.seal.sha256)!=pin.sha256){fail(ERROR_CRC);}
      inputs_.push_back(std::move(input));
    }
    owner_=take(media::create_owned_media_wim_from_installed_adk(request_.root,request_.adk));
    adk_=take(owner_->installed_adk_report());
    if(request_.boot_profile==1U&&!(adk_.bootex_supported&&adk_.bootex_layout_ready)){fail(ERROR_NOT_SUPPORTED);}
    if(request_.intent!=0U){
      std::vector<media::DriverPackageCandidate> candidates;
      if(request_.intent==1U||request_.intent==3U){
        auto current=media::discover_current_pc_driver_candidates();if(!current.completed){fail(ERROR_INVALID_DATA);}
        candidates.insert(candidates.end(),std::make_move_iterator(current.candidates.begin()),std::make_move_iterator(current.candidates.end()));
      }
      if(request_.intent>=2U){
        if(within(request_.manufacturer,request_.root)||within(request_.root,request_.manufacturer)){fail(ERROR_BAD_PATHNAME);}
        auto manufacturer=media::discover_manufacturer_driver_candidates(request_.manufacturer);
        if(!manufacturer.completed){fail(ERROR_INVALID_DATA);}
        candidates.insert(candidates.end(),std::make_move_iterator(manufacturer.candidates.begin()),std::make_move_iterator(manufacturer.candidates.end()));
      }
      plan_=take(media::build_driver_injection_plan(adk_,owner_->mount_path(),candidates,request_.ids));
      sources_=take(media::hold_driver_injection_sources(*plan_));
    }
    stage_media();
    create_directory(owner_->root()/L"working/bootbins");
    const auto payload=owner_->root()/L"working/media/YtecDiskClone";
    create_directory(payload);create_directory(payload/L"licenses");create_directory(payload/L"data");
    for(const auto& input:inputs_){copy_new(input,payload/destination_relative(input.relative));}
    media_id_=request_.media_id;
    if(media_id_.empty()){
      GUID id{};if(CoCreateGuid(&id)!=S_OK){fail(ERROR_GEN_FAILURE);}std::array<wchar_t,40U> guid{};
      if(StringFromGUID2(id,guid.data(),static_cast<int>(guid.size()))!=39){fail(ERROR_INVALID_DATA);}
      for(std::size_t index=0U;index<36U;++index){const auto ch=guid[index+1U];
        media_id_.push_back(static_cast<char>(ch>=L'A'&&ch<=L'F'?ch+(L'a'-L'A'):ch));}
    }
    write_text(payload/L"rescue-media-id.txt",media_id_);
    write_text(payload/L"data/README.txt","Y-TEC Tsumugi Drive WinPE resume data directory.\r\n"
        "USB media retains active.checkpoint; ISO/CD-ROM does not support persistent resume.\r\n"
        "WinPEの再開データ保存先です。USBは再起動後も保持し、ISO/CD-ROMでは永続保存しません。\r\n");
    inspector_=take(media::make_windows_wim_mount_inspector(adk_,owner_));
    mounted_directories_begin_=directories_.size();
    mounted_=true;require(inspector_->mount_owned_rescue_wim());
    require(inspector_->add_owned_japanese_font());
    {
      auto lease=take(owner_->reserve_servicing());require(owner_->revalidate_mounted_wim(*inspector_));
      cache_boot_file(L"Windows/Boot/EFI/bootmgfw.efi",L"bootmgfw.efi");
      if(adk_.bootex_supported&&adk_.bootex_layout_ready){
        cache_boot_file(L"Windows/Boot/EFI_EX/bootmgfw_EX.efi",L"bootmgfw_EX.efi");
      }
      const auto target=owner_->mount_path()/L"YtecDiskClone";
      create_directory(target);create_directory(target/L"licenses");create_directory(target/L"data");
      for(const auto& input:inputs_){copy_new(input,target/destination_relative(input.relative));}
      write_text(target/L"rescue-media-id.txt",media_id_);
      write_text(target/L"data/README.txt","Y-TEC Tsumugi Drive WinPE resume data directory.\r\n"
          "USB media retains active.checkpoint; ISO/CD-ROM does not support persistent resume.\r\n"
          "WinPEの再開データ保存先です。USBは再起動後も保持し、ISO/CD-ROMでは永続保存しません。\r\n");
      write_text(target/L"launch.cmd","@echo off\r\nchcp 65001 >nul\r\n"
          "%SYSTEMDRIVE%\\YtecDiskClone\\ytec-winpe-app.exe --text\r\n");
      write_text(owner_->mount_path()/L"Windows/System32/winpeshl.ini","[LaunchApps]\r\n"
          "%SYSTEMROOT%\\System32\\wpeinit.exe\r\n"
          "%SYSTEMDRIVE%\\YtecDiskClone\\ytec-winpe-app.exe, --launch-gui-from-media\r\n");
      require(owner_->revalidate_mounted_wim(*inspector_));
    }
    require(inspector_->close());inspector_.reset();
    if(plan_){
      auto platform=take(media::make_windows_driver_injection_platform(adk_,owner_));
      const auto report=take(media::execute_driver_injection(*plan_,*platform));
      if(report.completed_commands!=plan_->items().size()){fail(ERROR_INVALID_DATA);}
      completed_=static_cast<std::uint32_t>(report.completed_commands);
    }
    inspector_=take(media::make_windows_wim_mount_inspector(adk_,owner_));
    require(owner_->revalidate_mounted_wim(*inspector_));
    // Re-read every fixed payload file from the actual owned mount immediately
    // before commit. Hashes derive from held originals, not caller completion.
    for(const auto& input:inputs_){
      auto file=ordinary(owner_->mount_path()/L"YtecDiskClone"/destination_relative(input.relative),false,GENERIC_READ,FILE_SHARE_READ);
      const auto observed=hash(file.get());if(observed.bytes!=input.seal.bytes||observed.sha256!=input.seal.sha256){fail(ERROR_CRC);}
    }
    for(const auto& generated:generated_){
      auto parents=held_parents(generated.first);
      auto file=ordinary(generated.first,false,GENERIC_READ,FILE_SHARE_READ);
      const auto observed=hash(file.get());
      if(observed.bytes!=generated.second.bytes||observed.sha256!=generated.second.sha256){fail(ERROR_CRC);}
    }
    // Like the native working binding, holds on newly created mounted
    // directories must end before DISM removes the mount projection.
    directories_.erase(directories_.begin()+static_cast<std::ptrdiff_t>(mounted_directories_begin_),directories_.end());
    require(inspector_->commit_owned_rescue_wim());mounted_=false;
    require(inspector_->close());inspector_.reset();
    reader_=take(owner_->hold_quiescent_wim_for_reading());require(reader_->revalidate());
    require(owner_->revalidate_installed_adk_inputs());
    result_.struct_bytes=sizeof(result_);result_.completed_drivers=completed_;result_.wim_bytes=reader_->seal().bytes;
    const auto digest=hex(reader_->seal().sha256);
    std::copy(digest.begin(),digest.end(),result_.wim_sha256);std::copy(media_id_.begin(),media_id_.end(),result_.media_id);
  }
  bool abort_known() noexcept {
    try{
      if(inspector_){if(!inspector_->close()){return false;}inspector_.reset();}
      if(!owner_){return true;}
      if(!owner_->revalidate_installed_adk_inputs()){return false;}
      if(mounted_){
        directories_.erase(directories_.begin()+static_cast<std::ptrdiff_t>(mounted_directories_begin_),directories_.end());
        inspector_=take(media::make_windows_wim_mount_inspector(adk_,owner_));
        if(!inspector_->discard_owned_rescue_wim()||!inspector_->close()){return false;}
        inspector_.reset();mounted_=false;
      }
      return true;
    }catch(...){if(owner_){owner_->quarantine_binding_until_process_exit();}return false;}
  }
  ytec::clonecore::Status revalidate(){
    try{
      require(reader_->revalidate());
      for(const auto& input:boot_files_){const auto seal=hash(input.file.get());
        if(seal.bytes!=input.seal.bytes||seal.sha256!=input.seal.sha256){fail(ERROR_CRC);}}
      return ytec::clonecore::success_status();
    }catch(const Failure& error){return ytec::clonecore::Status::failure({.code=ytec::clonecore::ErrorCode::verification_failed,
        .native_code=error.code,.operation=L"所有起動ファイルの再照合",.message=L"保持した起動ファイルを確認できません"});}
  }
  const YTecRescueWimResultV1& result() const {return result_;}
 private:
  void cache_boot_file(const std::filesystem::path& relative,const wchar_t* name){
    // Both paths are private fixed recipe constants. Native mounted identity
    // and a live servicing token were checked by the only caller above.
    InputFile source;source.path=(owner_->mount_path()/relative).lexically_normal();
    if(!within(owner_->mount_path(),source.path)){fail(ERROR_BAD_PATHNAME);}
    source.parents=held_parents(source.path);
    source.projection.reset(CreateFileW(source.path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    FILE_ATTRIBUTE_TAG_INFO tag{};FILE_STANDARD_INFO standard{};FILE_ID_INFO before{},after{};
    if(!source.projection||!GetFileInformationByHandleEx(source.projection.get(),FileAttributeTagInfo,&tag,sizeof(tag))||
        !GetFileInformationByHandleEx(source.projection.get(),FileStandardInfo,&standard,sizeof(standard))||
        !GetFileInformationByHandleEx(source.projection.get(),FileIdInfo,&before,sizeof(before))){fail(GetLastError());}
    if((tag.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE))!=0U||standard.NumberOfLinks==0U||standard.NumberOfLinks>64U||
        ((tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)!=0U&&tag.ReparseTag!=IO_REPARSE_TAG_WIM)){
      fail(ERROR_REPARSE_TAG_INVALID);
    }
    // WinPE's own boot managers have WinSxS hard links. Enumerate and hold
    // every name inside this exact owned mount; an external alias is rejected.
    std::vector<UniqueHandle> aliases;std::vector<std::filesystem::path> names;
    std::vector<wchar_t> link(32768U);DWORD length=static_cast<DWORD>(link.size());
    const HANDLE raw_names=FindFirstFileNameW(source.path.c_str(),0U,&length,link.data());
    if(raw_names==INVALID_HANDLE_VALUE){fail(GetLastError());}
    struct Names final {HANDLE value;~Names(){FindClose(value);}} enumeration{raw_names};
    for(;;){
      if(link[0]!=L'\\'||
          std::find(link.begin(),link.end(),L'\0')==link.end()||names.size()>=64U){fail(ERROR_INVALID_DATA);}
      const auto alias=(source.path.root_path()/std::filesystem::path(link.data()+1U)).lexically_normal();
      if(!within(owner_->mount_path(),alias)||std::any_of(names.begin(),names.end(),
          [&](const auto& name){return same_path(name,alias);})){fail(ERROR_BAD_PATHNAME);}
      auto parents=held_parents(alias);for(auto& parent:parents){source.parents.push_back(std::move(parent));}
      UniqueHandle held(CreateFileW(alias.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
          FILE_FLAG_OPEN_REPARSE_POINT,nullptr));FILE_ID_INFO id{};FILE_ATTRIBUTE_TAG_INFO alias_tag{};
      if(!held||!GetFileInformationByHandleEx(held.get(),FileIdInfo,&id,sizeof(id))||
          !GetFileInformationByHandleEx(held.get(),FileAttributeTagInfo,&alias_tag,sizeof(alias_tag))){fail(GetLastError());}
      if(id.VolumeSerialNumber!=before.VolumeSerialNumber||
          std::memcmp(id.FileId.Identifier,before.FileId.Identifier,sizeof(before.FileId.Identifier))!=0||
          (alias_tag.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE))!=0U||
          ((alias_tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)!=0U&&alias_tag.ReparseTag!=IO_REPARSE_TAG_WIM)){
        fail(ERROR_FILE_INVALID);
      }
      aliases.push_back(std::move(held));names.push_back(alias);
      length=static_cast<DWORD>(link.size());std::fill(link.begin(),link.end(),L'\0');
      if(!FindNextFileNameW(raw_names,&length,link.data())){const auto error=GetLastError();
        if(error!=ERROR_HANDLE_EOF){fail(error);}break;}
    }
    FILE_STANDARD_INFO observed_links{};
    if(!GetFileInformationByHandleEx(source.projection.get(),FileStandardInfo,&observed_links,sizeof(observed_links))){fail(GetLastError());}
    if(names.size()!=standard.NumberOfLinks||observed_links.NumberOfLinks!=standard.NumberOfLinks){fail(ERROR_FILE_INVALID);}
    source.file.reset(CreateFileW(source.path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    if(!source.file||!GetFileInformationByHandleEx(source.file.get(),FileIdInfo,&after,sizeof(after))){fail(GetLastError());}
    if(before.VolumeSerialNumber!=after.VolumeSerialNumber||
        std::memcmp(before.FileId.Identifier,after.FileId.Identifier,sizeof(before.FileId.Identifier))!=0){fail(ERROR_FILE_INVALID);}
    std::vector<wchar_t> final(32768U);const auto count=GetFinalPathNameByHandleW(source.file.get(),final.data(),
        static_cast<DWORD>(final.size()),VOLUME_NAME_DOS);
    if(count==0U||count>=final.size()){fail(ERROR_BAD_PATHNAME);}
    std::wstring actual(final.data(),count);if(actual.starts_with(L"\\\\?\\")){actual.erase(0U,4U);}
    if(!same_path(actual,source.path)){fail(ERROR_BAD_PATHNAME);}
    source.seal=hash(source.file.get());
    if(source.seal.bytes<65536U||source.seal.bytes>16U*1024U*1024U){fail(ERROR_FILE_INVALID);}
    const auto destination=(owner_->root()/L"working/bootbins"/name).lexically_normal();
    copy_new(source,destination);auto cached=held_input(destination,name);
    std::vector<std::byte> bytes(static_cast<std::size_t>(cached.seal.bytes));LARGE_INTEGER start{};DWORD read{};
    if(!SetFilePointerEx(cached.file.get(),start,nullptr,FILE_BEGIN)||!ReadFile(cached.file.get(),bytes.data(),
        static_cast<DWORD>(bytes.size()),&read,nullptr)||read!=bytes.size()){fail(GetLastError());}
    if(!media::is_amd64_efi_application(bytes)){fail(ERROR_BAD_EXE_FORMAT);}
    auto environment=media::make_windows_adk_environment();require(environment->verify_microsoft_signed_executable(destination));
    const auto after_source=hash(source.file.get());
    if(after_source.bytes!=source.seal.bytes||after_source.sha256!=source.seal.sha256||
        cached.seal.bytes!=source.seal.bytes||cached.seal.sha256!=source.seal.sha256){fail(ERROR_CRC);}
    boot_files_.push_back(std::move(cached));
    require(owner_->revalidate_mounted_wim(*inspector_));require(owner_->revalidate_installed_adk_inputs());
  }
  void write_text(const std::filesystem::path& path,std::string_view text){generated_.emplace_back(path,text_new(path,text));}
  void create_directory(const std::filesystem::path& path){
    auto parents=held_parents(path);
    if(!CreateDirectoryW(path.c_str(),nullptr)){fail(GetLastError());}
    directories_.push_back(ordinary(path,true,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE));
  }
  void stage_media(){
    require(owner_->revalidate_installed_adk_inputs());
    const auto source=adk_.winpe_root/L"amd64/Media",destination=owner_->root()/L"working/media";
    auto held=take(media::hold_driver_source_tree(source));
    std::error_code ec;std::filesystem::recursive_directory_iterator it(source,std::filesystem::directory_options::none,ec),end;
    if(ec){fail(ERROR_READ_FAULT);}std::size_t count{};
    for(;it!=end;it.increment(ec)){
      if(ec||++count>65536U){fail(ERROR_INVALID_DATA);}const auto relative=it->path().lexically_relative(source);
      if(same_path(relative,L"sources/boot.wim")){fail(ERROR_ALREADY_EXISTS);}
      const auto attributes=GetFileAttributesW(it->path().c_str());
      if(attributes==INVALID_FILE_ATTRIBUTES||(attributes&FILE_ATTRIBUTE_REPARSE_POINT)!=0U){fail(ERROR_REPARSE_TAG_INVALID);}
      if((attributes&FILE_ATTRIBUTE_DIRECTORY)!=0U){
        if(same_path(relative,L"sources")){auto existing=ordinary(destination/relative,true,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE);}
        else{create_directory(destination/relative);}
      }else{auto file=held_input(it->path(),relative);copy_new(file,destination/relative);}
    }
    if(ec){fail(ERROR_READ_FAULT);}require(held->revalidate());require(owner_->revalidate_installed_adk_inputs());
  }
  Request request_;std::vector<InputFile> inputs_,boot_files_;std::vector<UniqueHandle> directories_;
  std::vector<std::pair<std::filesystem::path,media::StagedMediaWimSeal>> generated_;
  media::AdkCandidateReport adk_;std::shared_ptr<media::OwnedMediaWim> owner_;
  std::optional<media::DriverInjectionPlan> plan_;std::unique_ptr<media::IDriverInjectionSourceLease> sources_;
  std::unique_ptr<media::IWimMountInspector> inspector_;std::unique_ptr<media::ReadOnlyMediaWimLease> reader_;
  bool mounted_{};std::size_t mounted_directories_begin_{};
  std::uint32_t completed_{};std::string media_id_;YTecRescueWimResultV1 result_{};
};
std::mutex builds_mutex;
std::map<std::uint64_t,std::unique_ptr<Build>> builds;
}
template<class Input> std::uint32_t create_bridge(
    const Input* request,std::uint64_t* handle) noexcept {
  const std::uint64_t empty{};
  if(!memory_copy(handle,&empty,sizeof(empty))){return ERROR_INVALID_PARAMETER;}
  try{
    Request parsed;const auto code=parse_request(request,parsed);if(code!=ERROR_SUCCESS){return code;}
    std::lock_guard lock(builds_mutex);if(builds.size()>=8U){return ERROR_BUSY;}
    std::uint64_t token{};
    if(BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&token),sizeof(token),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0||token==0U||builds.contains(token)){
      return ERROR_GEN_FAILURE;
    }
    auto build=std::make_unique<Build>(std::move(parsed));
    try{build->run();}
    catch(...){if(!build->abort_known()){(void)build.release();}throw;}
    builds.emplace(token,std::move(build));
    if(!memory_copy(handle,&token,sizeof(token))){builds.erase(token);return ERROR_INVALID_PARAMETER;}
    return ERROR_SUCCESS;
  }catch(const Failure& error){return error.code;
  }catch(const std::bad_alloc&){return ERROR_NOT_ENOUGH_MEMORY;}catch(...){return ERROR_INVALID_PARAMETER;}
}
extern "C" std::uint32_t __stdcall YTecCreateRescueWimV1(
    const YTecRescueWimRequestV1* request,std::uint64_t* handle) noexcept {return create_bridge(request,handle);}
extern "C" std::uint32_t __stdcall YTecQueryRescueWimV1(
    std::uint64_t handle,YTecRescueWimResultV1* result) noexcept {
  const auto code=header(result,sizeof(YTecRescueWimResultV1));
  if(code!=ERROR_SUCCESS){return code;}
  try{
    std::lock_guard lock(builds_mutex);const auto it=builds.find(handle);if(it==builds.end()){return ERROR_INVALID_HANDLE;}
    require(it->second->revalidate());return memory_copy(result,&it->second->result(),sizeof(*result))?ERROR_SUCCESS:ERROR_INVALID_PARAMETER;
  }catch(const Failure& error){return error.code;}catch(...){return ERROR_GEN_FAILURE;}
}
extern "C" std::uint32_t __stdcall YTecCloseRescueWimV1(
    std::uint64_t handle) noexcept {
  try{
    std::lock_guard lock(builds_mutex);const auto it=builds.find(handle);if(it==builds.end()){return ERROR_INVALID_HANDLE;}
    require(it->second->revalidate());builds.erase(it);return ERROR_SUCCESS;
  }catch(const Failure& error){return error.code;}catch(...){return ERROR_GEN_FAILURE;}
}
extern "C" std::uint32_t __stdcall YTecCreateRescueWimV2(
    const YTecRescueWimRequestV2* request,std::uint64_t* handle) noexcept {return create_bridge(request,handle);}
