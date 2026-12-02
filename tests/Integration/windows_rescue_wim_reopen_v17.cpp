// Completes observation of the already committed v17 fixture. No new WIM,
// driver injection, mount, root adoption or recovery of unknown state occurs.
#define wmain historical_owned_wim_acceptance_entry
#include "windows_current_sdk_owned_wim_acceptance.cpp"
#undef wmain
#include "windows_wim_content_test_util.h"
int wmain(){try{
  verify_guest_boundary();
  const auto area=std::filesystem::path(L"C:/Y-TEC-Test/Rescue-Wim-Bridge-v17").lexically_normal();
  const auto mount=(area/L"working/mount").lexically_normal();
  const auto wim=(area/L"working/media/sources/boot.wim").lexically_normal();
  const auto package=std::filesystem::path(L"C:/Y-TEC-Test/Bridge-Recipe-Payload-v17").lexically_normal();
  auto environment=media::make_windows_adk_environment();
  auto adk=media::inspect_adk_candidate(L"C:/Program Files (x86)/Windows Kits/10/Assessment and Deployment Kit",L"amd64",*environment);
  adk.dism_path=adk.dism_path.lexically_normal();
  check(adk.media_creation_permitted&&adk.dism_file_version==media::FileVersion{10,0,26100,9457},"exact locally verified current ADK");
  auto runtime_result=media::hold_signed_dism_api_runtime_tree(adk.dism_path);
  check(runtime_result.has_value(),"original trusted SDK runtime held");auto runtime=runtime_result.take_value();
  UniqueHandle source(CreateFileW(adk.base_winpe_wim_path.c_str(),GENERIC_READ,FILE_SHARE_READ,
      nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));check(source.valid(),"original ADK WIM read hold");
  const auto source_before=hash_handle(source.get());
  UniqueHandle output(CreateFileW(wim.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT,nullptr));check(output.valid(),"known committed v17 WIM held");const auto before=hash_handle(output.get());
  check(before.sha256!=source_before.sha256,"v17 is serviced content");
  auto query_owner_result=media::create_owned_media_wim_work_area(area/L"readonly-observation-owner-v4");
  check(query_owner_result.has_value(),"fresh owned SDK query log/scratch area only");auto query_owner=query_owner_result.take_value();
  auto query_result=media::make_windows_wim_mount_inspector(adk,query_owner);
  if(!query_result){std::cerr<<"SDK_QUERY_OPEN_ERROR code="<<query_result.error().native_code<<std::endl;}
  check(query_result.has_value(),"actual read-only SDK query");
  auto query=query_result.take_value();auto rows=query->inspect();check(rows.has_value(),"actual mounted rows");
  check(rows.value().size()==1U&&rows.value()[0].mount_path.lexically_normal()==mount&&
      rows.value()[0].image_file_path.lexically_normal()==wim&&rows.value()[0].image_index==1U&&
      !rows.value()[0].read_write&&rows.value()[0].ready,"only exact known healthy readonly v17 mount");
  check(query->close().has_value(),"confirmed SDK query shutdown");query.reset();
  for(const auto* relative:{L"winpe/ytec-winpe-app.exe",L"winpe/ytec-winpe-gui.exe",L"LICENSE",L"NOTICE",
      L"THIRD-PARTY-NOTICES.txt",L"SBOM.spdx.json",L"licenses/README.md",L"licenses/LINE-Seed-JP-OFL-1.1.txt",
      L"licenses/Zstandard-BSD-3-Clause.txt",L"licenses/Argon2-Apache-2.0.txt"}){
    const std::filesystem::path path=relative;const auto target=path.begin()->native()==L"winpe"?path.filename():path;
    UniqueHandle original(CreateFileW((package/path).c_str(),GENERIC_READ,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));check(original.valid(),"known source payload held");
    auto added=read_wim_content(mount,mount/L"YtecDiskClone"/target);
    const auto a=hash_handle(original.get()),b=hash_handle(added.content.get());
    check(a.bytes==b.bytes&&a.sha256==b.sha256,"committed payload reads exact original bytes through guarded WIM content handle");
  }
  {auto font=read_wim_content(mount,mount/L"Windows/Fonts/msgothic.ttc");
    check(hash_handle(font.content.get()).bytes>100000U,"actual committed Japanese font bytes");}
  auto discovery=media::discover_current_pc_driver_candidates();
  const auto selected=std::find_if(discovery.candidates.begin(),discovery.candidates.end(),[](const auto& item){return item.selectable;});
  check(discovery.completed&&selected!=discovery.candidates.end(),"same stable selectable current driver discovery");
  UniqueHandle inf(CreateFileW(selected->evidence.inf_path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
      OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));check(inf.valid(),"original INF held");const auto inf_seal=hash_handle(inf.get());
  check(exact_inf_copies(mount,hex(inf_seal.sha256),inf_seal.bytes).size()==1U,"actual selected INF remains committed");
  std::cout<<"V17_FONT_PAYLOAD_DRIVER_PERSISTENCE_PASS=1; WIM_SHA256="<<hex(before.sha256)<<std::endl;
  output.reset();
  const auto scratch=(area/L"readonly-test-scratch").lexically_normal(),log=(area/L"readonly-v17-final-v4.log").lexically_normal();
  check(run_dism(adk.dism_path,{L"/English",L"/Unmount-Image",L"/MountDir:"+mount.native(),L"/Discard",
      L"/LogPath:"+log.native(),L"/ScratchDir:"+scratch.native()},area,scratch,"v17-readonly-final-discard-v4")==0,"exact known readonly test mount discarded");
  query_result=media::make_windows_wim_mount_inspector(adk,query_owner);check(query_result.has_value(),"post-discard actual SDK query");
  query=query_result.take_value();rows=query->inspect();check(rows.has_value()&&rows.value().empty(),"zero actual mounts");
  check(query->close().has_value()&&runtime->revalidate().has_value(),"original runtime unchanged and SDK confirmed closed");query.reset();
  output.reset(CreateFileW(wim.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
  check(output.valid()&&hash_handle(output.get()).sha256==before.sha256&&hash_handle(source.get()).sha256==source_before.sha256&&
      hash_handle(inf.get()).sha256==inf_seal.sha256,"readonly observation changes no WIM or original input");
  verify_guest_boundary();std::cout<<"V17_READONLY_OBSERVATION_AND_EXACT_RELEASE_PASS=1; no final ISO/USB or GUI acceptance"<<std::endl;return 0;
}catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<std::endl;return 1;}}
