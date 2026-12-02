#include "ytec/mediabuilder/rescue_wim_bridge.h"
#include <Windows.h>
#include <iostream>
#include <stdexcept>
#include <string>
namespace {
void check(bool value,const char* name){if(!value){throw std::runtime_error(name);}}
}
int main(){
  try{
    std::uint64_t handle=123U;
    check(YTecCreateRescueWimV1(nullptr,&handle)==ERROR_INVALID_PARAMETER&&handle==0U,
        "invalid ABI request clears handle and cannot start a build");
    YTecRescueWimRequestV1 request{.struct_bytes=sizeof(YTecRescueWimRequestV1),.abi_version=99U};
    check(YTecCreateRescueWimV1(&request,&handle)==ERROR_REVISION_MISMATCH&&handle==0U,
        "unknown ABI revision cannot become a baseline build");
    request.abi_version=1U;request.driver_intent=1U;
    request.new_root=L"C:/YTec-Invalid-Request-Must-Not-Create";
    request.installed_adk_root=L"C:/YTec-Unverified-ADK";
    request.product_package_root=L"C:/YTec-Unverified-Payload";
    check(YTecCreateRescueWimV1(&request,&handle)==ERROR_INVALID_PARAMETER&&handle==0U,
        "selected request missing explicit IDs is rejected before filesystem work");
    request.driver_intent=0U;request.selected_ids="driver";request.selected_ids_bytes=6U;
    check(YTecCreateRescueWimV1(&request,&handle)==ERROR_INVALID_PARAMETER&&handle==0U,
        "baseline intent cannot discard a nonempty selected request");
    request.driver_intent=1U;request.selected_ids_bytes=0xffffffffU;
    check(YTecCreateRescueWimV1(&request,&handle)==ERROR_INVALID_PARAMETER,
        "untrusted selection length is bounded before reading");
    YTecRescueWimResultV1 result{.struct_bytes=sizeof(YTecRescueWimResultV1)};
    check(YTecQueryRescueWimV1(0U,&result)==ERROR_INVALID_HANDLE&&
        YTecCloseRescueWimV1(0U)==ERROR_INVALID_HANDLE,"no caller pointer can forge a resident owner");
    void* blocked=VirtualAlloc(nullptr,4096U,MEM_RESERVE|MEM_COMMIT,PAGE_NOACCESS);
    check(blocked!=nullptr,"controlled inaccessible ABI page");
    struct Page {void* value;~Page(){VirtualFree(value,0U,MEM_RELEASE);}} page{blocked};
    check(YTecCreateRescueWimV1(static_cast<const YTecRescueWimRequestV1*>(blocked),&handle)==ERROR_INVALID_PARAMETER&&
        handle==0U,"inaccessible request rejected before reading beyond caller buffer");
    check(YTecCreateRescueWimV1(nullptr,static_cast<std::uint64_t*>(blocked))==ERROR_INVALID_PARAMETER,
        "inaccessible output buffer never starts filesystem work");
    check(YTecQueryRescueWimV1(0U,static_cast<YTecRescueWimResultV1*>(blocked))==ERROR_INVALID_PARAMETER,
        "inaccessible query buffer cannot bypass ABI bounds");
    handle=456U;
    check(YTecCreateRescueWimV2(nullptr,&handle)==ERROR_INVALID_PARAMETER&&handle==0U,
        "v2 null request cannot keep a stale build handle");
    YTecRescueWimRequestV2 version2{.struct_bytes=sizeof(YTecRescueWimRequestV2),.abi_version=99U};
    check(YTecCreateRescueWimV2(&version2,&handle)==ERROR_REVISION_MISMATCH&&handle==0U,
        "v2 refuses unknown version before creating any output");
    version2.abi_version=2U;version2.boot_profile=2U;
    check(YTecCreateRescueWimV2(&version2,&handle)==ERROR_INVALID_PARAMETER,"unknown boot profile cannot downgrade to 2011 CA");
    version2.boot_profile=0U;version2.new_root=L"C:/YTec-Invalid-Request-Must-Not-Create";
    version2.installed_adk_root=L"C:/YTec-Unverified-ADK";version2.product_package_root=L"C:/YTec-Unverified-Payload";
    for(const char* invalid:{"","not-a-guid","00000000-0000-0000-0000-00000000000g","000000000000-0000-0000-000000000000"}){
      version2.media_id=invalid;
      check(YTecCreateRescueWimV2(&version2,&handle)==ERROR_INVALID_PARAMETER&&handle==0U,
          "malformed media marker is rejected before WIM or filesystem work");
    }
    version2.media_id=static_cast<const char*>(blocked);
    check(YTecCreateRescueWimV2(&version2,&handle)==ERROR_INVALID_PARAMETER,"inaccessible v2 media marker is bounded");
    check(YTecCreateRescueWimV2(static_cast<const YTecRescueWimRequestV2*>(blocked),&handle)==ERROR_INVALID_PARAMETER,
        "inaccessible v2 request cannot start native servicing");
    // A nonexistent drive must be rejected as an input, before the recipe
    // tries to open even the deliberately nonexistent local package.
    const DWORD drives=GetLogicalDrives();
    check(drives!=0U,"drive inventory for isolated ABI fixture");
    std::wstring absent;
    for(unsigned letter=0U;letter<26U;++letter){
      if((drives&(1UL<<letter))==0U){
        absent=std::wstring(1U,static_cast<wchar_t>(L'A'+letter))+L":/YTec-No-Drive";
        break;
      }
    }
    check(!absent.empty(),"one unassigned drive letter required by ABI fixture");
    version2.media_id=nullptr;
    const wchar_t* local=L"C:/YTec-Unverified-Payload";
    for(unsigned role=0U;role<4U;++role){
      version2.new_root=role==0U?absent.c_str():local;
      version2.installed_adk_root=role==1U?absent.c_str():local;
      version2.product_package_root=role==2U?absent.c_str():local;
      version2.manufacturer_root=role==3U?absent.c_str():nullptr;
      version2.driver_intent=role==3U?2U:0U;
      version2.selected_ids=role==3U?"one":nullptr;
      version2.selected_ids_bytes=role==3U?3U:0U;
      check(YTecCreateRescueWimV2(&version2,&handle)==ERROR_INVALID_PARAMETER&&handle==0U,
          "every request root rejects an unassigned drive before source opens");
    }
    std::cout<<"Resident ABI invalid requests rejected before filesystem work"<<std::endl;return 0;
  }catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<std::endl;return 1;}
}
