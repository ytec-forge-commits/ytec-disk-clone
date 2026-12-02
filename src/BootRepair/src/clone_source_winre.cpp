#include "ytec/bootrepair/clone_source_winre.h"
#include "ytec/bootrepair/offline_windows.h"
#include "ytec/diskmodel/physical_disk.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <vector>

namespace ytec::bootrepair {
namespace {
using clonecore::Result;
using clonecore::Status;
clonecore::Error source_error() {
  return {.code=clonecore::ErrorCode::verification_failed,
      .native_code=ERROR_INVALID_DATA,.operation=L"クローン元WinRE状態の照合",
      .message=L"実行中Windows、コピー元の識別・区画構成、またはWinREの明示的な有効状態を確認できません"};
}
bool same_layout(const diskmodel::DiskInfo& a,const diskmodel::DiskInfo& b) {
  if(a.disk_number!=b.disk_number || a.is_system_disk!=b.is_system_disk ||
      a.physical_sector_size!=b.physical_sector_size || a.bus_type!=b.bus_type ||
      a.partition_style!=b.partition_style || a.disk_identifier!=b.disk_identifier ||
      a.partitions.size()!=b.partitions.size() || a.offline!=b.offline ||
      a.read_only!=b.read_only || a.removable!=b.removable) return false;
  for(std::size_t i=0;i<a.partitions.size();++i) {
    const auto& x=a.partitions[i]; const auto& y=b.partitions[i];
    if(x.number!=y.number || x.offset_bytes!=y.offset_bytes || x.size_bytes!=y.size_bytes ||
        x.style!=y.style || x.type!=y.type || x.identifier!=y.identifier ||
        x.name!=y.name || x.bootable!=y.bootable) return false;
  }
  return true;
}
bool supported_source(const diskmodel::DiskInfo& disk) {
  if(!disk.is_system_disk || !disk.offline.has_value() || disk.offline.value() ||
      !disk.removable.has_value() || disk.removable.value() || !disk.read_only.has_value() ||
      (disk.partition_style!=diskmodel::PartitionStyle::mbr && disk.partition_style!=diskmodel::PartitionStyle::gpt) ||
      disk.partitions.empty()) return false;
  for(std::size_t i=0;i<disk.partitions.size();++i) {
    const auto& p=disk.partitions[i];
    if(p.number==0 || p.offset_bytes==0 || p.size_bytes==0 || p.offset_bytes>disk.size_bytes ||
        p.size_bytes>disk.size_bytes-p.offset_bytes || p.style!=disk.partition_style) return false;
    for(std::size_t j=0;j<i;++j) {
      const auto& q=disk.partitions[j];
      if(p.number==q.number || (p.offset_bytes<q.offset_bytes+q.size_bytes &&
          q.offset_bytes<p.offset_bytes+p.size_bytes)) return false;
    }
  }
  return true;
}
const diskmodel::PartitionInfo* partition_at(const diskmodel::DiskInfo& disk,std::uint64_t offset) {
  const auto found=std::find_if(disk.partitions.begin(),disk.partitions.end(),
      [&](const auto& p) {return p.offset_bytes==offset;});
  return found==disk.partitions.end()?nullptr:&*found;
}
bool bound_windows_volume(const BootVolumeObservation& v,const diskmodel::DiskInfo& disk) {
  const auto normalized=normalize_offline_windows_volume_root(v.volume_name);
  if(!normalized || normalized.value().size()!=49U || !normalized.value().starts_with(L"\\\\?\\Volume{") ||
      v.location.disk_number!=disk.disk_number || _wcsicmp(v.location.file_system.c_str(),L"NTFS")!=0) return false;
  const auto* p=partition_at(disk,v.location.starting_offset);
  return p!=nullptr && p->size_bytes==v.location.extent_length;
}
bool same_volume(const BootVolumeObservation& a,const BootVolumeObservation& b) {
  return _wcsicmp(a.volume_name.c_str(),b.volume_name.c_str())==0 &&
      a.location.disk_number==b.location.disk_number && a.location.starting_offset==b.location.starting_offset &&
      a.location.extent_length==b.location.extent_length &&
      _wcsicmp(a.location.file_system.c_str(),b.location.file_system.c_str())==0;
}
class WindowsRunningWinReProbe final:public IRunningWindowsWinReProbe {
 public:
  Result<BootVolumeObservation> observe_running_windows_volume_read_only() override {
    std::vector<wchar_t> windows(32768U);
    const auto length=GetSystemWindowsDirectoryW(windows.data(),static_cast<UINT>(windows.size()));
    if(length==0 || length>=windows.size()) return Result<BootVolumeObservation>::failure(source_error());
    std::vector<wchar_t> root(32768U); std::array<wchar_t,64> name{};
    if(!GetVolumePathNameW(windows.data(),root.data(),static_cast<DWORD>(root.size())) ||
        !GetVolumeNameForVolumeMountPointW(root.data(),name.data(),static_cast<DWORD>(name.size()))) {
      return Result<BootVolumeObservation>::failure(clonecore::make_win32_error(
          clonecore::ErrorCode::query_failed,L"実行中WindowsのVolume GUID確認",GetLastError()));
    }
    auto volumes=enumerate_windows_boot_volumes_read_only();
    if(!volumes) return Result<BootVolumeObservation>::failure(volumes.error());
    std::optional<BootVolumeObservation> observed;
    for(auto& v:volumes.value()) {
      if(_wcsicmp(v.volume_name.c_str(),name.data())!=0) continue;
      if(observed) return Result<BootVolumeObservation>::failure(source_error());
      observed=std::move(v);
    }
    if(!observed) return Result<BootVolumeObservation>::failure(source_error());
    std::array<wchar_t,64> after{};
    if(!GetVolumeNameForVolumeMountPointW(root.data(),after.data(),static_cast<DWORD>(after.size())) ||
        _wcsicmp(name.data(),after.data())!=0) return Result<BootVolumeObservation>::failure(source_error());
    return Result<BootVolumeObservation>::success(std::move(*observed));
  }
  Result<RunningWinReStatus> inspect_running_status_read_only() override {
    std::vector<wchar_t> system(32768U);
    const auto length=GetSystemDirectoryW(system.data(),static_cast<UINT>(system.size()));
    if(length==0 || length>=system.size()) return Result<RunningWinReStatus>::failure(source_error());
    auto trust=make_windows_authenticode_verifier();
    auto runner=make_windows_process_runner(120000U);
    return inspect_running_winre_status(std::wstring(system.data(),length),*trust,*runner);
  }
};
}  // namespace

clonecore::Status validate_clone_source_winre_state(const CloneSourceWinReState& state,
    const diskmodel::DiskInfo& disk) {
  if(!supported_source(disk) || !state.source.is_system_disk ||
      state.source.disk_number!=disk.disk_number) return Status::failure(source_error());
  const auto identity=diskmodel::make_stable_disk_identity(disk,true);
  if(!identity) return Status::failure(identity.error());
  const auto matched=clonecore::validate_stable_identity(identity.value(),state.source,L"WinREコピー元");
  if(!matched) return matched;
  if((state.enablement!=WinReEnablement::enabled && state.enablement!=WinReEnablement::disabled) ||
      partition_at(disk,state.windows_partition_offset)==nullptr ||
      state.registered_partition_offset.has_value()!=state.registered_path_kind.has_value() ||
      (state.enablement==WinReEnablement::enabled && !state.registered_partition_offset)) {
    return Status::failure(source_error());
  }
  if(state.registered_partition_offset) {
    if(partition_at(disk,*state.registered_partition_offset)==nullptr ||
        (*state.registered_path_kind!=WinReRegisteredPathKind::recovery_windows_re &&
         *state.registered_path_kind!=WinReRegisteredPathKind::windows_system32_recovery) ||
        (*state.registered_path_kind==WinReRegisteredPathKind::windows_system32_recovery &&
         *state.registered_partition_offset!=state.windows_partition_offset)) return Status::failure(source_error());
  }
  return clonecore::success_status();
}

clonecore::Result<RunningWinReStatus> inspect_running_winre_status(const std::wstring& directory,
    IExecutableTrustVerifier& trust,IProcessRunner& runner) {
  // Separate online command: the native adapter obtains System32 from the OS,
  // never from the cloned filesystem. No /target, path probe or mutation.
  if(directory.size()<19 || directory.size()>32767 || directory.find(L'\0')!=std::wstring::npos ||
      !((directory[0]>=L'A' && directory[0]<=L'Z') || (directory[0]>=L'a' && directory[0]<=L'z')) ||
      directory[1]!=L':' || directory[2]!=L'\\' || directory.find(L"..")!=std::wstring::npos ||
      directory.find_first_of(L"\r\n\"*?/")!=std::wstring::npos ||
      _wcsicmp(directory.c_str()+directory.size()-17,L"\\Windows\\System32")!=0) {
    return Result<RunningWinReStatus>::failure(source_error());
  }
  const auto executable=directory+L"\\reagentc.exe";
  const auto verified=trust.verify_microsoft_signed(executable);
  if(!verified) return Result<RunningWinReStatus>::failure(verified.error());
  const auto child=runner.run(executable,{L"/info"},directory);
  if(!child) return Result<RunningWinReStatus>::failure(child.error());
  if(child.value().exit_code!=0) return Result<RunningWinReStatus>::failure(source_error());
  const auto enablement=parse_reagentc_enablement(child.value().standard_output);
  if(!enablement) return Result<RunningWinReStatus>::failure(enablement.error());
  if(enablement.value()!=WinReEnablement::enabled && enablement.value()!=WinReEnablement::disabled)
    return Result<RunningWinReStatus>::failure(source_error());
  const auto location=parse_reagentc_registered_location(child.value().standard_output);
  if(!location) return Result<RunningWinReStatus>::failure(location.error());
  return Result<RunningWinReStatus>::success({.enablement=enablement.value(),.registered_location=location.value()});
}

clonecore::Result<CloneSourceWinReState> inspect_clone_source_winre(const diskmodel::DiskInfo& reviewed,
    diskmodel::IDiskInventoryProvider& inventory,IRunningWindowsWinReProbe& probe) {
  using R=Result<CloneSourceWinReState>;
  if(!supported_source(reviewed)) return R::failure(source_error());
  const auto expected=diskmodel::make_stable_disk_identity(reviewed,true);
  if(!expected) return R::failure(expected.error());
  const auto before=diskmodel::reidentify_read_only_physical_disk(expected.value(),inventory);
  if(!before) return R::failure(before.error());
  if(!same_layout(reviewed,before.value().observed)) return R::failure(source_error());
  const auto windows=probe.observe_running_windows_volume_read_only();
  if(!windows) return R::failure(windows.error());
  if(!bound_windows_volume(windows.value(),before.value().observed)) return R::failure(source_error());
  const auto status=probe.inspect_running_status_read_only();
  if(!status) return R::failure(status.error());
  CloneSourceWinReState state{.source=before.value().identity,.enablement=status.value().enablement,
      .windows_partition_offset=windows.value().location.starting_offset};
  if(status.value().registered_location) {
    const auto& registered=*status.value().registered_location;
    if(registered.disk_number!=before.value().observed.disk_number) return R::failure(source_error());
    const auto& partitions=before.value().observed.partitions;
    const auto found=std::find_if(partitions.begin(),partitions.end(),[&](const auto& p) {return p.number==registered.partition_number;});
    if(found==partitions.end()) return R::failure(source_error());
    state.registered_partition_offset=found->offset_bytes;
    state.registered_path_kind=registered.path_kind;
  }
  const auto valid=validate_clone_source_winre_state(state,reviewed);
  if(!valid) return R::failure(valid.error());
  const auto windows_after=probe.observe_running_windows_volume_read_only();
  if(!windows_after) return R::failure(windows_after.error());
  if(!bound_windows_volume(windows_after.value(),reviewed) || !same_volume(windows.value(),windows_after.value()))
    return R::failure(source_error());
  const auto after=diskmodel::reidentify_read_only_physical_disk(expected.value(),inventory);
  if(!after) return R::failure(after.error());
  if(!same_layout(reviewed,after.value().observed)) return R::failure(source_error());
  return R::success(std::move(state));
}
clonecore::Result<CloneSourceWinReState> inspect_clone_source_winre_with_windows_apis(const diskmodel::DiskInfo& reviewed) {
  auto inventory=diskmodel::make_windows_disk_inventory_provider();
  WindowsRunningWinReProbe probe;
  return inspect_clone_source_winre(reviewed,*inventory,probe);
}
}  // namespace ytec::bootrepair
