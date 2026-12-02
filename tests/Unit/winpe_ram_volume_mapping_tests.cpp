#include "ytec/restoreresume/storage.h"
#include <iostream>
#include <stdexcept>
using namespace ytec::restoreresume;
void check(bool result,const char* message){if(!result){throw std::runtime_error(message);}}
int main(){try{
  WinPeRamDataMappingEvidenceV1 valid{
      .winpe_environment=true,
      .data_path=L"X:\\YtecDiskClone\\data",
      .executable_path=L"X:\\YtecDiskClone\\ytec-winpe-gui.exe",
      .windows_directory=L"X:\\Windows",
      .dos_device_targets={L"\\Device\\Ramdisk{d9b257fc-684e-4dcb-ab79-03cfa2f6b750}"},
      .opened_nt_path=L"\\Device\\Ramdisk{d9b257fc-684e-4dcb-ab79-03cfa2f6b750}\\YtecDiskClone\\data"};
  check(matches_winpe_ram_data_mapping_v1(valid),"observed WinPE RAM mapping must classify without a physical disk number");
  auto changed=valid;changed.winpe_environment=false;
  check(!matches_winpe_ram_data_mapping_v1(changed),"normal Windows X letter must not imply WinPE RAM");
  changed=valid;changed.dos_device_targets={L"\\Device\\HarddiskVolume1"};
  check(!matches_winpe_ram_data_mapping_v1(changed),"physical X mapping must not enter RAM path");
  changed=valid;changed.dos_device_targets.push_back(L"\\Device\\HarddiskVolume2");
  check(!matches_winpe_ram_data_mapping_v1(changed),"ambiguous mappings must not authorize RAM classification");
  changed=valid;changed.opened_nt_path=L"\\Device\\Ramdisk{00000000-0000-0000-0000-000000000001}\\YtecDiskClone\\data";
  check(!matches_winpe_ram_data_mapping_v1(changed),"opened handle and DOS mapping must identify the same device");
  changed=valid;changed.data_path=L"X:\\Other\\data";
  check(!matches_winpe_ram_data_mapping_v1(changed),"only EXE-adjacent data can classify as RAM checkpoint data");
  changed=valid;changed.windows_directory=L"C:\\Windows";
  check(!matches_winpe_ram_data_mapping_v1(changed),"RAM data must belong to the running WinPE system drive");
  changed=valid;changed.data_path=L"X:\\YtecDiskClone\\..\\YtecDiskClone\\data";
  check(!matches_winpe_ram_data_mapping_v1(changed),"relative elements must not relink the fixed data directory");
  changed=valid;changed.dos_device_targets[0]=L"\\Device\\Ramdisk{not-a-guid}";
  check(!matches_winpe_ram_data_mapping_v1(changed),"RAM device prefix alone is insufficient");
  changed=valid;changed.opened_nt_path=L"\\Device\\Ramdisk{d9b257fc-684e-4dcb-ab79-03cfa2f6b750}\\Other\\data";
  check(!matches_winpe_ram_data_mapping_v1(changed),"opened data path must match the complete canonical suffix");
  changed=valid;changed.dos_device_targets.clear();
  check(!matches_winpe_ram_data_mapping_v1(changed),"missing kernel mapping must fail closed");
  changed=valid;changed.dos_device_targets[0]=L"\\Device\\Ramdisk{00000000-0000-0000-0000-000000000000}";
  check(!matches_winpe_ram_data_mapping_v1(changed),"zero device identity cannot classify RAM storage");
  changed=valid;changed.data_path=L"X:\\YtecDiskClone\\data.";
  check(!matches_winpe_ram_data_mapping_v1(changed),"trailing-dot aliases cannot classify RAM data");
  changed=valid;changed.data_path=L"x:\\YTECDISKCLONE\\DATA";
  check(matches_winpe_ram_data_mapping_v1(changed),"ordinary case variation keeps the same opened RAM identity");
  std::cout<<"PASS: WinPE RAM mapping and negative physical/alias cases\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}}
