// Reuse only isolated-VM native observations/process helpers. The historical
// entry point remains uncalled; this entry exercises the resident DLL ABI.
#define wmain historical_owned_wim_acceptance_entry
#include "windows_current_sdk_owned_wim_acceptance.cpp"
#undef wmain
#include "ytec/mediabuilder/rescue_wim_bridge.h"

#include "windows_wim_content_test_util.h"

int wmain(int argc,wchar_t** argv){
  std::uint64_t bridge{};bool readonly_mounted=false;
#ifdef YTEC_BRIDGE_BOOT_CACHE_V20
  const std::filesystem::path area=L"C:/Y-TEC-Test/Rescue-Wim-Bridge-v20";
#elif defined(YTEC_BRIDGE_BOOT_CACHE_V19)
  const std::filesystem::path area=L"C:/Y-TEC-Test/Rescue-Wim-Bridge-v19";
#elif defined(YTEC_BRIDGE_BOOT_CACHE_V18)
  const std::filesystem::path area=L"C:/Y-TEC-Test/Rescue-Wim-Bridge-v18";
#elif defined(YTEC_BRIDGE_ACCEPTANCE_RETRY_V17)
  const std::filesystem::path area=L"C:/Y-TEC-Test/Rescue-Wim-Bridge-v17";
#elif defined(YTEC_BRIDGE_ACCEPTANCE_RETRY_V16)
  const std::filesystem::path area=L"C:/Y-TEC-Test/Rescue-Wim-Bridge-v16";
#else
  const std::filesystem::path area=L"C:/Y-TEC-Test/Rescue-Wim-Bridge-v15";
#endif
  try{
    check(argc==2,"one explicit self-authored product package fixture");verify_guest_boundary();
    const std::filesystem::path adk=L"C:/Program Files (x86)/Windows Kits/10/Assessment and Deployment Kit";
    const std::filesystem::path package=argv[1];
    auto environment=media::make_windows_adk_environment();
    const auto report=media::inspect_adk_candidate(adk,L"amd64",*environment);
    check(report.media_creation_permitted&&report.version_and_servicing_verified,"real ready ADK");
    const auto candidates=media::discover_current_pc_driver_candidates();
    const auto selected=std::find_if(candidates.candidates.begin(),candidates.candidates.end(),[](const auto& item){return item.selectable;});
    check(candidates.completed&&selected!=candidates.candidates.end(),"actual signed x64 candidate");
    const auto& id=selected->evidence.candidate_id;
    UniqueHandle inf(CreateFileW(selected->evidence.inf_path.c_str(),GENERIC_READ,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(inf.valid(),"independent selected original INF hold");const auto inf_seal=hash_handle(inf.get());
    const auto original=report.base_winpe_wim_path;
    UniqueHandle input(CreateFileW(original.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));check(input.valid(),"independent source WIM hold");
    const auto original_seal=hash_handle(input.get());
    const auto root=area.native(),adk_name=adk.native(),package_name=package.native();
#ifdef YTEC_BRIDGE_BOOT_CACHE_V19
    constexpr const char* existing_media_id="ad0cae59-d03c-4ee8-aa17-80d8c4aa7279";
    check(report.bootex_supported&&report.bootex_layout_ready,"actual 2023 CA fixture supports both boot managers");
    const YTecRescueWimRequestV2 request{.struct_bytes=sizeof(YTecRescueWimRequestV2),.abi_version=2U,
        .driver_intent=1U,.new_root=root.c_str(),.installed_adk_root=adk_name.c_str(),
        .product_package_root=package_name.c_str(),.selected_ids=id.c_str(),
        .selected_ids_bytes=static_cast<std::uint32_t>(id.size()),.boot_profile=1U,.media_id=existing_media_id};
    const auto built=YTecCreateRescueWimV2(&request,&bridge);
#else
    const YTecRescueWimRequestV1 request{.struct_bytes=sizeof(YTecRescueWimRequestV1),.abi_version=1U,
        .driver_intent=1U,.new_root=root.c_str(),.installed_adk_root=adk_name.c_str(),
        .product_package_root=package_name.c_str(),.selected_ids=id.c_str(),
        .selected_ids_bytes=static_cast<std::uint32_t>(id.size())};
    const auto built=YTecCreateRescueWimV1(&request,&bridge);
#endif
    std::cout<<"RESIDENT_BUILD_RESULT code="<<built<<std::endl;
    check(built==ERROR_SUCCESS&&bridge!=0U,"resident bridge must build the full font/payload/driver WIM recipe");
    YTecRescueWimResultV1 result{.struct_bytes=sizeof(YTecRescueWimResultV1)};
    check(YTecQueryRescueWimV1(bridge,&result)==ERROR_SUCCESS&&result.completed_drivers==1U&&
        result.wim_bytes>0U&&result.wim_sha256[64]=='\0'&&std::strlen(result.media_id)==36U,"bounded actual build result");
#ifdef YTEC_BRIDGE_BOOT_CACHE_V19
    check(std::strcmp(result.media_id,existing_media_id)==0,"refresh request preserves exact supplied media identity");
#endif
    const auto wim=(area/L"working/media/sources/boot.wim").lexically_normal();
    const auto mount=(area/L"working/mount").lexically_normal();
    UniqueHandle output(CreateFileW(wim.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));check(output.valid(),"actual committed WIM exists");
    const auto committed=hash_handle(output.get());
    check(committed.bytes==result.wim_bytes&&hex(committed.sha256)==result.wim_sha256&&
        committed.sha256!=original_seal.sha256,"independent committed output hash");
    UniqueHandle writer(CreateFileW(wim.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    check(!writer.valid()&&GetLastError()==ERROR_SHARING_VIOLATION,"resident returned WIM hold excludes writers");
    const auto scratch=(area/L"readonly-test-scratch").lexically_normal();check(CreateDirectoryW(scratch.c_str(),nullptr)!=FALSE,"fresh read-only verification scratch");
    const auto log=(area/L"readonly-test.log").lexically_normal();readonly_mounted=true;
    check(run_dism(report.dism_path,{L"/English",L"/Mount-Image",L"/ImageFile:"+wim.native(),L"/Index:1",
        L"/MountDir:"+mount.native(),L"/ReadOnly",L"/CheckIntegrity",L"/LogPath:"+log.native(),
        L"/ScratchDir:"+scratch.native()},area,scratch,"bridge-readonly-reopen")==0,"independent readonly reopen");
    check(exact_inf_copies(mount,hex(inf_seal.sha256),inf_seal.bytes).size()==1U,"selected exact INF persists through full recipe commit");
    for(const auto* relative:{L"winpe/ytec-winpe-app.exe",L"winpe/ytec-winpe-gui.exe",L"LICENSE",L"NOTICE",
        L"THIRD-PARTY-NOTICES.txt",L"SBOM.spdx.json",L"licenses/README.md",L"licenses/LINE-Seed-JP-OFL-1.1.txt",
        L"licenses/Zstandard-BSD-3-Clause.txt",L"licenses/Argon2-Apache-2.0.txt"}){
      const std::filesystem::path relative_path=relative;
      const auto destination=relative_path.begin()->native()==L"winpe"?relative_path.filename():relative_path;
      UniqueHandle source_file(CreateFileW((package/relative_path).c_str(),GENERIC_READ,FILE_SHARE_READ,
          nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
      auto added_file=read_wim_content(mount,mount/L"YtecDiskClone"/destination);
      check(source_file.valid(),"all fixed product files exist after commit");
      const auto a=hash_handle(source_file.get()),b=hash_handle(added_file.content.get());
      check(a.bytes==b.bytes&&a.sha256==b.sha256,"every committed product file matches independently held source");
    }
    {auto font=read_wim_content(mount,mount/L"Windows/Fonts/msgothic.ttc");
    check(hash_handle(font.content.get()).bytes>100000U,"Japanese font bytes persist after commit");}
#if defined(YTEC_BRIDGE_BOOT_CACHE_V18) || defined(YTEC_BRIDGE_BOOT_CACHE_V19)
    for(const auto& [relative,name]:std::vector<std::pair<std::filesystem::path,std::filesystem::path>>{
        {L"Windows/Boot/EFI/bootmgfw.efi",L"bootmgfw.efi"},
        {L"Windows/Boot/EFI_EX/bootmgfw_EX.efi",L"bootmgfw_EX.efi"}}){
      if(name==L"bootmgfw_EX.efi"&&!(report.bootex_supported&&report.bootex_layout_ready)){continue;}
      auto projected=read_wim_content(mount,mount/relative);const auto expected=hash_handle(projected.content.get());
      const auto cache=area/L"working/bootbins"/name;
      UniqueHandle copied(CreateFileW(cache.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
          FILE_FLAG_OPEN_REPARSE_POINT,nullptr));check(copied.valid(),"required local boot cache exists");
      FILE_ATTRIBUTE_TAG_INFO tag{};check(GetFileInformationByHandleEx(copied.get(),FileAttributeTagInfo,&tag,sizeof(tag))&&
          (tag.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DEVICE))==0U,
          "boot cache is materialized ordinary content");
      const auto actual=hash_handle(copied.get());
      check(actual.bytes==expected.bytes&&actual.sha256==expected.sha256&&
          environment->verify_microsoft_signed_executable(cache).has_value(),"cached boot manager preserves actual signed committed WIM bytes");
      std::cout<<"RESIDENT_BOOT_CACHE_PASS name="<<name.string()<<" sha256="<<hex(actual.sha256)<<std::endl;
    }
#endif
    std::cout<<"RESIDENT_FONT_PAYLOAD_DRIVER_COMMIT_REOPEN_PASS=1"<<std::endl;
    check(run_dism(report.dism_path,{L"/English",L"/Unmount-Image",L"/MountDir:"+mount.native(),L"/Discard",
        L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},area,scratch,"bridge-readonly-discard")==0,"exact readonly test mount discarded");
    readonly_mounted=false;output.reset();
    check(YTecCloseRescueWimV1(bridge)==ERROR_SUCCESS,"terminal resident input release");
    check(YTecQueryRescueWimV1(bridge,&result)==ERROR_INVALID_HANDLE&&
        YTecCloseRescueWimV1(bridge)==ERROR_INVALID_HANDLE,"stale handles cannot adopt completed build");bridge=0U;
    check(hash_handle(input.get()).sha256==original_seal.sha256&&hash_handle(inf.get()).sha256==inf_seal.sha256,"original WIM/INF unchanged");
    verify_guest_boundary();std::cout<<"RESIDENT_WIM_RECIPE_PASS=1; GUI and final media remain unaccepted"<<std::endl;return 0;
  }catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<std::endl;
    if(readonly_mounted){std::cerr<<"Readonly test mount preserved for exact inspection"<<std::endl;}
    return 1;
  }
}
