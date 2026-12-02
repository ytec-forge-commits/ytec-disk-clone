#include "ytec/mediabuilder/owned_media_wim.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include <winioctl.h>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace media=ytec::mediabuilder;
void check(bool value,const char* message){if(!value){throw std::runtime_error(message);}}
const media::StagedMediaWimSeal abc{.bytes=3U,.sha256={
    std::byte{0xba},std::byte{0x78},std::byte{0x16},std::byte{0xbf},std::byte{0x8f},std::byte{0x01},std::byte{0xcf},std::byte{0xea},
    std::byte{0x41},std::byte{0x41},std::byte{0x40},std::byte{0xde},std::byte{0x5d},std::byte{0xae},std::byte{0x22},std::byte{0x23},
    std::byte{0xb0},std::byte{0x03},std::byte{0x61},std::byte{0xa3},std::byte{0x96},std::byte{0x17},std::byte{0x7a},std::byte{0x9c},
    std::byte{0xb4},std::byte{0x10},std::byte{0xff},std::byte{0x61},std::byte{0xf2},std::byte{0x00},std::byte{0x15},std::byte{0xad}}};
void staged_copy_retains_its_original_input(){
  const auto fixture=std::filesystem::current_path()/(L"wim-stage-test-"+
      std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
  check(CreateDirectoryW(fixture.c_str(),nullptr)!=FALSE,"exclusive synthetic fixture");
  const auto input=fixture/L"input";
  check(CreateDirectoryW(input.c_str(),nullptr)!=FALSE,"new synthetic input directory");
  const auto source=input/L"source.wim";
  {std::ofstream file(source,std::ios::binary);file<<"abc";}
  const auto reject_without_output=[&](const std::filesystem::path& rejected_source,const wchar_t* name){
    const auto output=fixture/name;
    check(!media::create_owned_media_wim_from_source(output,rejected_source),"invalid or changing source must be rejected");
    check(!std::filesystem::exists(output),"source refusal must precede output creation");
  };
  reject_without_output(L"relative/source.wim",L"rejected-relative");
  reject_without_output(L"\\\\localhost\\not-a-share\\source.wim",L"rejected-network");
  reject_without_output(input/L"../input/source.wim",L"rejected-traversal");
  reject_without_output(source.native()+L":alternate",L"rejected-stream");
  reject_without_output(input,L"rejected-directory");
  {std::ofstream empty(input/L"empty.wim",std::ios::binary);}
  reject_without_output(input/L"empty.wim",L"rejected-empty");
  {
    ytec::clonecore::UniqueHandle writer(CreateFileW(source.c_str(),GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0U,nullptr));
    check(writer.valid(),"source writer before staging");
    reject_without_output(source,L"rejected-live-writer");
  }
  const auto alias=input/L"alias.wim";
  if(CreateHardLinkW(alias.c_str(),source.c_str(),nullptr)){
    reject_without_output(source,L"rejected-hardlink");
    check(DeleteFileW(alias.c_str())!=FALSE,"remove only exact synthetic alias");
  }else{
    check(GetLastError()==ERROR_NOT_SUPPORTED||GetLastError()==ERROR_INVALID_FUNCTION,"known unsupported hardlink case only");
    std::cout<<"NOT RUN: source hardlink on unsupported filesystem\n";
  }
  const auto oversized=input/L"oversized.wim";
  {
    ytec::clonecore::UniqueHandle sparse(CreateFileW(oversized.c_str(),GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
    check(sparse.valid(),"new sparse bound fixture");DWORD returned{};
    if(DeviceIoControl(sparse.get(),FSCTL_SET_SPARSE,nullptr,0U,nullptr,0U,&returned,nullptr)){
      LARGE_INTEGER length{};length.QuadPart=32LL*1024LL*1024LL*1024LL+1LL;
      check(SetFilePointerEx(sparse.get(),length,nullptr,FILE_BEGIN)&&SetEndOfFile(sparse.get()),"sparse logical bound only, no giant allocation");
      sparse.reset();reject_without_output(oversized,L"rejected-oversized");
    }else{
      check(GetLastError()==ERROR_NOT_SUPPORTED||GetLastError()==ERROR_INVALID_FUNCTION,"known unsupported sparse case only");
      std::cout<<"NOT RUN: sparse size bound on unsupported filesystem\n";
    }
  }
  check(!media::create_owned_media_wim_from_source(input/L"nested-work",source)&&
      !std::filesystem::exists(input/L"nested-work"),"working root cannot alter the input package tree");
  auto created=media::create_owned_media_wim_from_source(fixture/L"owned",source);
  check(created.has_value(),"fresh owner");auto owner=created.take_value();
  check(!owner->installed_adk_report()&&!owner->revalidate_installed_adk_inputs(),
      "generic byte ownership must not imply native installed-ADK admission");
  const auto original_seal=owner->source_wim_seal();
  check(original_seal.has_value()&&original_seal.value().bytes==abc.bytes&&original_seal.value().sha256==abc.sha256,
      "original held bytes match independent abc digest");
  std::ifstream copied(owner->wim_path(),std::ios::binary);
  const std::string actual{std::istreambuf_iterator<char>(copied),std::istreambuf_iterator<char>()};
  copied.close();check(actual=="abc","working copy has complete original bytes");
  check(owner->revalidate_source_wim().has_value(),"held source identity revalidation");
  check(!owner->capture_staged_wim(abc),"native staging is already sealed, never caller-resealed");
  const auto duplicate=media::create_owned_media_wim_from_source(owner->root(),source);
  check(!duplicate&&duplicate.error().native_code==ERROR_ALREADY_EXISTS,"existing output must not be adopted or overwritten");
  ytec::clonecore::UniqueHandle source_writer(CreateFileW(source.c_str(),GENERIC_WRITE,
      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0U,nullptr));
  check(!source_writer.valid()&&GetLastError()==ERROR_SHARING_VIOLATION,
      "staged WIM lifetime must exclude writers to its original source");
  check(!DeleteFileW(source.c_str())&&GetLastError()==ERROR_SHARING_VIOLATION,"source deletion excluded");
  check(!MoveFileExW(input.c_str(),(input.native()+L"-moved").c_str(),0U)&&GetLastError()==ERROR_SHARING_VIOLATION,
      "source parent rename excluded");
  auto reserved=owner->reserve_servicing();check(reserved.has_value(),"synthetic servicing token");
  auto servicing=reserved.take_value();std::weak_ptr<media::OwnedMediaWim> weak=owner;owner.reset();
  check(!DeleteFileW(source.c_str())&&GetLastError()==ERROR_SHARING_VIOLATION,"servicing token retains source after outer owner release");
  owner=weak.lock();check(owner!=nullptr,"servicing token retained original owner");servicing.reset();
  check(owner->release_staged_wim_for_unmount().has_value(),"release synthetic staged binding");
  auto reading=owner->hold_quiescent_wim_for_reading();check(reading.has_value(),"native staged copy supports media reader handoff");
  auto reader=reading.take_value();owner.reset();
  check(!DeleteFileW(source.c_str())&&GetLastError()==ERROR_SHARING_VIOLATION,"media reader retains original source after staged binding release");
  reader.reset();
  {
    ytec::clonecore::UniqueHandle writer(CreateFileW(source.c_str(),GENERIC_WRITE,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,0U,nullptr));
    check(writer.valid(),"last owner release restores source access without modifying bytes");
  }
  std::ifstream unchanged(source,std::ios::binary);
  const std::string original{std::istreambuf_iterator<char>(unchanged),std::istreambuf_iterator<char>()};
  unchanged.close();check(original=="abc","staging and handoff never modify source bytes");
  for(const auto& relative:{L"owned/working/media/sources/boot.wim",L"owned/working/mount",L"owned/working/media/sources",
      L"owned/working/media",L"owned/working",L"owned",L"input/empty.wim",L"input/oversized.wim",L"input/source.wim",L"input",L""}){
    std::error_code error;std::filesystem::remove(fixture/relative,error);
    check(!error,"exact closed synthetic fixture removal");
  }
}
}
int main(){try{staged_copy_retains_its_original_input();std::cout<<"PASS: native WIM staging retains its original input\n";return 0;}
  catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}}
