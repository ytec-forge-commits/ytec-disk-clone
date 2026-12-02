#include "ytec/bootrepair/clone_source_winre.h"
#include "ytec/windowsapp/online_direct_clone.h"
#include "ytec/clonecore/mbr.h"
#include "ytec/bootrepair/clone_source_winre_snapshot.h"
#include "ytec/bootrepair/clone_source_ntfs_bcd_snapshot.h"
#include "ytec/imageformat/tsumugi_physical_restore.h"

#include <Windows.h>
#include <winioctl.h>
#include <wincrypt.h>
#include "ytec/clonecore/unique_handle.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace {
void require(bool condition,const char* message) {
  if(!condition) throw std::runtime_error(message);
}
}

// Never registered with host CTest. No disk mutation, mount, registration or
// metadata publication. Optional VSS validation permits ordinary Windows/VSS
// diff-area activity; no clone engine or target writer is invoked.
// Runs only in the reviewed synthetic VM14 guest area.
int wmain(int argc, wchar_t** argv) {
  try {
    std::vector<wchar_t> module(32768U);
    const auto length=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
    require(length>0 && length<module.size(),"module path required");
    const auto executable=std::filesystem::path(module.data());
    const auto root=executable.parent_path();
    const auto leaf=root.filename().wstring();
    const std::wstring prefix=L"WinRE-Source-";
    require(executable.filename()==L"probe.exe" && root.parent_path()==L"R:\\Y-TEC-Test" &&
        leaf.starts_with(prefix) && leaf.size()==prefix.size()+32U &&
        leaf.substr(prefix.size()).find_first_not_of(L"0123456789abcdef")==std::wstring::npos,
        "exact isolated guest execution path required");
    const bool snapshot_boundaries = argc == 2 && std::wstring_view(argv[1]) == L"--snapshot-boundaries";
    const bool snapshot_asr = argc == 2 && std::wstring_view(argv[1]) == L"--snapshot-asr";
    const bool snapshot_registration = snapshot_asr || (argc == 2 && std::wstring_view(argv[1]) == L"--snapshot-registration");
    const bool snapshot_payload = snapshot_registration || (argc == 2 && std::wstring_view(argv[1]) == L"--snapshot-payload");
    const bool snapshot_plan = snapshot_boundaries || snapshot_payload || (argc == 2 && std::wstring_view(argv[1]) == L"--snapshot-plan");
    require(argc == 1 || snapshot_plan, "only the explicit snapshot-plan mode is allowed");
    std::ifstream marker(L"C:\\Y-TEC-Test\\System-Corpus-v247\\owned-source.txt",std::ios::binary);
    require(std::string(std::istreambuf_iterator<char>(marker),{})==
        "Y-TEC VM14 owned synthetic system clone source v247","owned synthetic source marker required");
    auto inventory=ytec::diskmodel::make_windows_disk_inventory_provider();
    const auto disks=inventory->enumerate();
    require(disks && disks.value().issues.empty(),"clean native inventory required");
    const auto source_matches=[](const auto& disk) {
      return disk.is_system_disk && disk.size_bytes==40ULL*1024*1024*1024 &&
          disk.model==L"VMware Virtual SATA Hard Drive";
    };
    require(std::count_if(disks.value().disks.begin(),disks.value().disks.end(),source_matches)==1,
        "unique owned synthetic source required");
    const auto source=std::find_if(disks.value().disks.begin(),disks.value().disks.end(),source_matches);
    const auto state=ytec::bootrepair::inspect_clone_source_winre_with_windows_apis(*source);
    if(!state) {
      std::cout<<"PREFLIGHT_FAILURE code="<<static_cast<unsigned>(state.error().code)
          <<" native="<<state.error().native_code<<'\n';
    }
    require(state.has_value(),"native production source preflight must succeed");
    require(state.value().enablement==ytec::bootrepair::WinReEnablement::enabled &&
        state.value().registered_partition_offset && state.value().registered_path_kind,
        "original synthetic source must retain explicit Enabled and a bound registration");
    std::cout<<"PREFLIGHT_PASS enabled=1 windows_offset="<<state.value().windows_partition_offset
        <<" recovery_offset="<<*state.value().registered_partition_offset<<'\n';
    auto changed=*source;
    changed.partitions.front().size_bytes+=512U;
    require(!ytec::bootrepair::inspect_clone_source_winre_with_windows_apis(changed),
        "changed reviewed layout must fail closed");
    changed=*source; changed.is_system_disk=false;
    require(!ytec::bootrepair::inspect_clone_source_winre_with_windows_apis(changed),
        "a data source cannot inspect running Windows state");
    std::cout<<"PREFLIGHT_REFUSALS_PASS layout_drift=1 data_source=1\n"
        <<"SOURCE_OBSERVATION_ONLY; no target WinRE registration or boot acceptance\n";
    if (snapshot_plan) {
      auto deps = ytec::windowsapp::make_online_direct_clone_windows_dependencies();
      auto opened = deps.open_read_only_source(state.value().source);
      require(opened.has_value() && opened.value().reader != nullptr, "native reviewed source reader required");
      const auto mbr = ytec::clonecore::parse_mbr(*opened.value().reader);
      require(mbr.has_value(), "owned source MBR must parse");
      const auto bindings = deps.query_mbr_bindings(*source, mbr.value());
      require(bindings.has_value(), "native bindings must include the recovery volume");
      const auto layout = ytec::windowsapp::build_online_direct_source_layout(
          *source, *opened.value().reader, bindings.value());
      require(layout.has_value(), "native source snapshot plan required");
      const auto includes = [&](std::uint64_t offset) {
        return std::count_if(layout.value().snapshot_partitions.begin(),
            layout.value().snapshot_partitions.end(),
            [offset](const auto& p) { return p.disk_offset == offset; }) == 1;
      };
      require(includes(state.value().windows_partition_offset) &&
          includes(*state.value().registered_partition_offset),
          "Windows and registered recovery must share the snapshot plan");
      ytec::vssrequester::WorkflowRequest request{.administrator = true};
      for (const auto& p : layout.value().snapshot_partitions) {
        request.volumes.push_back({.volume_guid_path = p.volume_guid_path, .file_system = L"NTFS"});
      }
      bool copied = false;
      std::function<ytec::clonecore::Status()> expired_capability;
      std::function<ytec::clonecore::Status()> expired_asr_capability;
      const auto workflow = deps.run_snapshot_workflow(request, {}, nullptr,
          [&](const ytec::vssrequester::SnapshotCopyContext& context) {
            try {
            require(!copied && !context.snapshot_set_id.empty() &&
                context.mappings.size() == layout.value().snapshot_partitions.size(),
                "one complete actual snapshot set required");
            unsigned boundary_failures{};
            for (std::size_t i = 0; i < context.mappings.size(); ++i) {
              const auto& mapping = context.mappings[i];
              const auto& partition = layout.value().snapshot_partitions[i];
              require(_wcsicmp(mapping.original_volume_guid_path.c_str(), partition.volume_guid_path.c_str()) == 0 &&
                  !mapping.snapshot_id.empty() && !mapping.provider_id.empty() && mapping.creation_timestamp != 0,
                  "actual source-volume and snapshot generation binding required");
              auto snapshot = deps.open_snapshot_reader({.snapshot_device_path = mapping.snapshot_device_path,
                  .expected_size_bytes = partition.length, .logical_sector_size = 512U});
              if (!snapshot) return ytec::clonecore::Status::failure(snapshot.error());
              const auto boot = snapshot.value()->read(0U, 512U);
              if (!boot) return ytec::clonecore::Status::failure(boot.error());
              require(boot.value().size() == 512U && boot.value()[3] == std::byte{'N'} &&
                  boot.value()[4] == std::byte{'T'} && boot.value()[5] == std::byte{'F'} &&
                  boot.value()[6] == std::byte{'S'}, "actual NTFS snapshot sector required");
              if(snapshot_boundaries) {
                require(context.revalidate_snapshot_generation && context.revalidate_snapshot_generation(),
                    "active snapshot generation required for boundary observation");
                std::wstring path=mapping.snapshot_device_path;
                if(path.ends_with(L'\\'))path.pop_back();
                for(const auto bytes:{512U,4096U}) {
                  ytec::clonecore::UniqueHandle raw(CreateFileW(path.c_str(),GENERIC_READ,
                      FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
                      FILE_ATTRIBUTE_NORMAL,nullptr));
                  require(static_cast<bool>(raw),"fresh read-only snapshot handle required");
                  const auto offset=partition.length-bytes;
                  const auto actual=snapshot.value()->read(offset,bytes);
                  if(!actual)++boundary_failures;
                  std::cout<<"BOUNDARY production partition="<<i<<" offset="<<offset
                      <<" length="<<bytes<<" ok="<<actual.has_value()
                      <<" native="<<(actual?0U:actual.error().native_code)<<'\n';
                  LARGE_INTEGER where{};where.QuadPart=static_cast<LONGLONG>(offset);
                  std::vector<std::byte> buffer(bytes);DWORD read{};
                  require(SetFilePointerEx(raw.get(),where,nullptr,FILE_BEGIN)!=FALSE,"boundary seek required");
                  SetLastError(ERROR_SUCCESS);
                  const BOOL before=ReadFile(raw.get(),buffer.data(),bytes,&read,nullptr);
                  const DWORD before_error=before?ERROR_SUCCESS:GetLastError();
                  std::cout<<"BOUNDARY raw-before partition="<<i<<" length="<<bytes
                      <<" ok="<<(before!=FALSE)<<" read="<<read<<" native="<<before_error<<'\n';
                  DWORD returned{};
                  require(DeviceIoControl(raw.get(),FSCTL_ALLOW_EXTENDED_DASD_IO,nullptr,0,nullptr,0,&returned,nullptr)!=FALSE,
                      "read-only snapshot extended partition access required for experiment");
                  require(SetFilePointerEx(raw.get(),where,nullptr,FILE_BEGIN)!=FALSE,"extended boundary seek required");
                  SetLastError(ERROR_SUCCESS);read=0;
                  const BOOL after=ReadFile(raw.get(),buffer.data(),bytes,&read,nullptr);
                  const DWORD after_error=after?ERROR_SUCCESS:GetLastError();
                  std::cout<<"BOUNDARY raw-after partition="<<i<<" length="<<bytes
                      <<" ok="<<(after!=FALSE)<<" read="<<read<<" native="<<after_error<<'\n';
                  require(after && read==bytes,"explicit read-only access must read the exact bounded tail");
                  if(actual)require(actual.value()==buffer,"production tail must equal independent same-snapshot read");
                }
                require(!snapshot.value()->read(partition.length,512U),"out-of-partition read must remain rejected");
              }
            }
            if(snapshot_boundaries)require(boundary_failures==0U,"production snapshot tails must be readable exactly");
            if(snapshot_payload) {
              if(!context.revalidate_snapshot_generation)std::cout<<"SNAPSHOT_CAPABILITY_MISSING\n";
              require(static_cast<bool>(context.revalidate_snapshot_generation),
                  "active native snapshot-generation capability required");
              expired_capability=context.revalidate_snapshot_generation;
              ytec::bootrepair::CloneSourceWinReSnapshotRequest capture;
              capture.source=state.value();capture.reviewed_source=*source;
              capture.snapshot_set_id=context.snapshot_set_id;
              const std::array<std::uint64_t,2> offsets{state.value().windows_partition_offset,
                  *state.value().registered_partition_offset};
              for(std::size_t role=0;role<2U;++role) {
                const auto p=std::find_if(layout.value().snapshot_partitions.begin(),layout.value().snapshot_partitions.end(),
                    [&](const auto& item){return item.disk_offset==offsets[role];});
                require(p!=layout.value().snapshot_partitions.end(),"snapshot payload role required");
                const auto index=static_cast<std::size_t>(p-layout.value().snapshot_partitions.begin());
                const auto& m=context.mappings[index];
                capture.volumes[role]={m.original_volume_guid_path,m.snapshot_device_path,m.snapshot_id,
                    m.provider_id,m.creation_timestamp,p->disk_offset,p->length};
              }
              const auto expected_layout=ytec::imageformat::hash_tsumugi_physical_restore_target_layout_v1(*source);
              require(expected_layout.has_value(),"reviewed source layout hash required");
              bool guard_allowed=true;unsigned guard_calls{};
              const ytec::bootrepair::CloneSourceSnapshotGuard owner_guard=[&] {
                ++guard_calls;
                if(!guard_allowed)return ytec::clonecore::Status::failure({
                    .code=ytec::clonecore::ErrorCode::cancelled,.native_code=ERROR_CANCELLED});
                auto active=context.revalidate_snapshot_generation();if(!active)return active;
                const auto observed=ytec::diskmodel::reidentify_read_only_physical_disk(state.value().source,*inventory);
                if(!observed)return ytec::clonecore::Status::failure(observed.error());
                const auto hash=ytec::imageformat::hash_tsumugi_physical_restore_target_layout_v1(observed.value().observed);
                if(!hash)return ytec::clonecore::Status::failure(hash.error());
                if(hash.value()!=expected_layout.value())return ytec::clonecore::Status::failure({
                    .code=ytec::clonecore::ErrorCode::identity_mismatch,.native_code=ERROR_INVALID_DATA});
                return context.revalidate_snapshot_generation();
              };
              ytec::bootrepair::ICloneSourceRegisteredWinReSnapshot* registration=nullptr;
              DWORD handles_before{};
              if(snapshot_registration) {
                require(owner_guard().has_value(),"native owner warmup required");
                const BYTE warmup=0U;std::array<BYTE,32> digest{};DWORD size=static_cast<DWORD>(digest.size());
                require(CryptHashCertificate2(L"SHA256",0U,nullptr,&warmup,1U,digest.data(),&size)!=FALSE,
                    "independent hasher warmup required before handle baseline");
                require(GetProcessHandleCount(GetCurrentProcess(),&handles_before)!=FALSE,
                    "native process handle baseline required");
              }
              auto held=[&]() -> ytec::clonecore::Result<std::unique_ptr<ytec::bootrepair::ICloneSourceWinReSnapshot>> {
                using R=ytec::clonecore::Result<std::unique_ptr<ytec::bootrepair::ICloneSourceWinReSnapshot>>;
                if(!snapshot_registration)return ytec::bootrepair::open_clone_source_winre_snapshot(capture,owner_guard);
                const auto active=std::find_if(source->partitions.begin(),source->partitions.end(),
                    [](const auto& p){return p.bootable;});
                require(active!=source->partitions.end() && std::count_if(source->partitions.begin(),source->partitions.end(),
                    [](const auto& p){return p.bootable;})==1,"unique native Active system partition required");
                const auto p=std::find_if(layout.value().snapshot_partitions.begin(),layout.value().snapshot_partitions.end(),
                    [&](const auto& item){return item.disk_offset==active->offset_bytes;});
                require(p!=layout.value().snapshot_partitions.end(),"system BCD must have its actual NTFS snapshot mapping");
                const auto& m=context.mappings[static_cast<std::size_t>(p-layout.value().snapshot_partitions.begin())];
                if(snapshot_asr) {
                  const auto asr=ytec::vssrequester::validate_asr_ntfs_bcd_snapshot(context,m);
                  if(!asr)std::cout<<"ASR_SNAPSHOT_FAILURE evidence="<<context.asr_bcd.has_value()
                      <<" native="<<asr.error().native_code<<'\n';
                  require(asr.has_value(),"native ASR metadata and both same-instance status observations required");
                  auto changed_context=context;
                  changed_context.asr_bcd->metadata[0].instance_id.Data1++;
                  require(!ytec::vssrequester::validate_asr_ntfs_bcd_snapshot(changed_context,m),
                      "foreign ASR instance must be refused within a live callback");
                  auto changed_mapping=m;changed_mapping.creation_timestamp++;
                  require(!ytec::vssrequester::validate_asr_ntfs_bcd_snapshot(context,changed_mapping),
                      "foreign snapshot generation must be refused");
                  auto replaced_epoch=context;
                  replaced_epoch.snapshot_set_id=replaced_epoch.asr_bcd->snapshot_set_id=
                      L"{dddddddd-dddd-dddd-dddd-dddddddddddd}";
                  require(!ytec::vssrequester::validate_asr_ntfs_bcd_snapshot(replaced_epoch,m),
                      "coherent whole-set substitution must not replace the owning requester epoch");
                  replaced_epoch=context;
                  auto replaced_system=m;
                  replaced_system.original_volume_guid_path=L"\\\\?\\Volume{dddddddd-dddd-dddd-dddd-dddddddddddd}\\";
                  replaced_system.snapshot_id=L"{eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee}";
                  replaced_system.snapshot_device_path=L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy9999";
                  for(auto& mapping:replaced_epoch.mappings)
                    if(mapping.snapshot_id==m.snapshot_id)mapping=replaced_system;
                  replaced_epoch.asr_bcd->metadata[0].bcd_components[0].files[0].directory=
                      replaced_system.original_volume_guid_path+L"Boot";
                  require(!ytec::vssrequester::validate_asr_ntfs_bcd_snapshot(replaced_epoch,replaced_system),
                      "coherent mapping and BCD path substitution must not authorize another source");
                  expired_asr_capability=[context,m] {
                    return ytec::vssrequester::validate_asr_ntfs_bcd_snapshot(context,m);
                  };
                  std::cout<<"ASR_SNAPSHOT_PASS metadata=1 same_instance=1 same_set=1 fixed_bcd=1 refusals=4\n";
                  for(const auto& observation:context.asr_bcd->after_prepare)
                    if(IsEqualGUID(observation.writer_id,ytec::vssrequester::asr_writer_id))
                      std::cout<<"ASR_PREPARE_STATE "<<static_cast<unsigned>(observation.state)<<'\n';
                  for(const auto& observation:context.asr_bcd->after_snapshot)
                    if(IsEqualGUID(observation.writer_id,ytec::vssrequester::asr_writer_id))
                      std::cout<<"ASR_SNAPSHOT_STATE "<<static_cast<unsigned>(observation.state)<<'\n';
                }
                const ytec::bootrepair::CloneWinReSnapshotVolume system{m.original_volume_guid_path,m.snapshot_device_path,
                    m.snapshot_id,m.provider_id,m.creation_timestamp,p->disk_offset,p->length};
                auto registered=ytec::bootrepair::open_clone_source_registered_winre_snapshot(capture,system,owner_guard);
                if(!registered)return R::failure(registered.error());
                registration=registered.value().get();
                return R::success(registered.take_value());
              }();
              if(!held) {
                std::cout<<"SNAPSHOT_PAYLOAD_FAILURE code="<<static_cast<unsigned>(held.error().code)
                    <<" native="<<held.error().native_code<<'\n';
                return ytec::clonecore::Status::failure(held.error());
              }
              require(held.value()->revalidate().has_value() && guard_calls>1U && !held.value()->xml_snapshot().empty(),
                  "native held snapshot payload and repeated generation checks required");
              const std::array<std::string_view,3> expected_hashes{
                  "1EFC0B22BAC868DC3B28B4FAB0D8FF3F35F9BF2291BF4854077F56BBC88DAF14",
                  "514469C3CA3153B798E9ECF7D3F7185E180B3A6E298AC036FB7DF91CD430BB4A",
                  "CD2C00CE027687CE4A8BDC967F26A8AB82F651C9BECD703658BA282EC49702BD"};
              for(std::size_t i=0;i<3U;++i) {
                std::string hash;
                constexpr char hex[]="0123456789ABCDEF";
                for(auto b:held.value()->files()[i].sha256) {
                  const auto value=std::to_integer<unsigned>(b);hash+=hex[value>>4U];hash+=hex[value&15U];
                }
                require(hash==expected_hashes[i],"held source payload must match the independent owned-VM fixture hashes");
              }
              std::cout<<"SNAPSHOT_PAYLOAD_PASS retained=3 xml_location=1 full_hashes=1 bytes="
                  <<held.value()->files()[0].identity.length<<','<<held.value()->files()[1].identity.length<<','
                  <<held.value()->files()[2].identity.length<<'\n';
              if(snapshot_registration) {
                require(registration!=nullptr && registration->bcd_snapshot().size()==registration->bcd_file().identity.length,
                    "complete bounded BCD bytes from the held native file required");
                std::array<std::byte,32> independent_hash{};DWORD hash_length=static_cast<DWORD>(independent_hash.size());
                require(CryptHashCertificate2(L"SHA256",0U,nullptr,
                    reinterpret_cast<const BYTE*>(registration->bcd_snapshot().data()),
                    static_cast<DWORD>(registration->bcd_snapshot().size()),
                    reinterpret_cast<BYTE*>(independent_hash.data()),&hash_length)!=FALSE &&
                    hash_length==independent_hash.size() && independent_hash==registration->bcd_file().sha256,
                    "independent hash of retained BCD bytes must equal the exact held-file digest");
                const auto& b=registration->registration_binding();
                require(b.windows_partition==ytec::bootrepair::BcdPartitionReference{
                        ytec::bootrepair::BcdMbrPartitionReference{3310945359U,525336576ULL}} &&
                    b.recovery_partition==ytec::bootrepair::BcdPartitionReference{
                        ytec::bootrepair::BcdMbrPartitionReference{3310945359U,39180042240ULL}} &&
                    _wcsicmp(b.recovery_loader_guid.c_str(),L"{22f4b329-c72e-11f1-af80-e4ac4e4911eb}")==0,
                    "registered source binding must match the independently pinned synthetic fixture");
                require(registration->revalidate().has_value(),"all native held source files must revalidate together");
                std::cout<<"SNAPSHOT_REGISTRATION_PASS retained=4 xml_bcd=1 independent_bcd_hash=1 bcd_bytes="
                    <<registration->bcd_file().identity.length<<'\n';
              }
              guard_allowed=false;
              const auto stopped=held.value()->revalidate();
              require(!stopped && stopped.error().native_code==ERROR_CANCELLED,"owner rejection must stop retained use");
              std::cout<<"SNAPSHOT_OWNER_REFUSAL_PASS\n";
              if(snapshot_registration) {
                held.value().reset();registration=nullptr;
                DWORD handles_after{};
                require(GetProcessHandleCount(GetCurrentProcess(),&handles_after)!=FALSE,
                    "post-release native process handle count required");
                std::cout<<"SNAPSHOT_REGISTRATION_RELEASE_OBSERVATION handles_before="<<handles_before
                    <<" handles_after="<<handles_after<<'\n';
              }
            }
            copied = true;
            return ytec::clonecore::success_status();
            } catch (...) {
              return ytec::clonecore::Status::failure({
                  .code = ytec::clonecore::ErrorCode::verification_failed,
                  .native_code = ERROR_INVALID_DATA,
                  .operation = L"VM same-set snapshot validation",
                  .message = L"Synthetic source snapshot verification failed",
              });
            }
          });
      if (!workflow) {
        std::cout << "SNAPSHOT_PLAN_FAILURE code=" << static_cast<unsigned>(workflow.error().code)
                  << " native=" << workflow.error().native_code << '\n';
      }
      require(workflow.has_value() && copied && workflow.value().snapshot_data_copied &&
          workflow.value().backup_completed && workflow.value().snapshots_deleted,
          "actual workflow, reader validation and cleanup must complete");
      if(snapshot_payload) {
        require(static_cast<bool>(expired_capability) && !expired_capability(),
            "escaped snapshot capability must fail after callback and backend destruction");
        std::cout<<"SNAPSHOT_CAPABILITY_EXPIRED_PASS\n";
      }
      if(snapshot_asr) {
        require(expired_asr_capability && !expired_asr_capability(),
            "ASR evidence retained after callback must not authorize source capture");
        std::cout<<"ASR_CAPABILITY_EXPIRED_PASS\n";
      }
      std::cout << "SNAPSHOT_PLAN_PASS same_set=1 windows=1 recovery=1 count="
                << layout.value().snapshot_partitions.size() << " readers_verified=1 cleanup=1\n";
    }
    return 0;
  } catch(const std::exception& error) {
    std::cerr<<"FAIL "<<error.what()<<'\n';
    return 1;
  }
}
