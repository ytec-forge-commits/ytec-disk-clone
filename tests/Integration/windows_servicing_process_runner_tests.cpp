#include "ytec/bootrepair/bcdboot.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include "../../src/BootRepair/src/windows_metadata_primitives.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value,const char* message){if(!value){throw std::runtime_error(message);}}
std::filesystem::path own_executable(){
  std::vector<wchar_t> path(32768U);
  const DWORD size=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
  check(size>0U&&size<path.size(),"bounded test executable identity");
  return std::filesystem::path(std::wstring(path.data(),size));
}
int child(const std::filesystem::path& marker,int exit_code,bool flood=false){
  std::cout<<"SERVICING_STARTED\n"<<std::flush;
  if(flood){
    const std::string block(4096U,'X');
    for(unsigned chunk=0U;chunk<1280U;++chunk){std::cout.write(block.data(),static_cast<std::streamsize>(block.size()));}
    std::cout<<std::flush;
  }
  Sleep(250U);
  ytec::clonecore::UniqueHandle output(CreateFileW(marker.c_str(),GENERIC_WRITE,FILE_SHARE_READ,
      nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
  if(!output){return 90;}
  DWORD written{};
  if(!WriteFile(output.get(),"terminal",8U,&written,nullptr)||written!=8U||!FlushFileBuffers(output.get())){return 91;}
  std::cout<<"SERVICING_TERMINAL\n"<<std::flush;
  return exit_code;
}
void servicing_wait_retains_live_child(const std::filesystem::path& executable,const std::filesystem::path& root){
  for(bool streamed:{false,true}){
    for(int code:{0,7}){
      const auto marker=root/(L"terminal-"+std::to_wstring(streamed)+L"-"+std::to_wstring(code)+L".txt");
      auto runner=ytec::bootrepair::make_windows_servicing_process_runner(30U);
      const std::vector<std::wstring> arguments{L"--servicing-child",marker.native(),std::to_wstring(code)};
      std::string observed;
      const auto begin=GetTickCount64();
      const auto result=streamed ? runner->run_streamed(executable.native(),arguments,root.native(),
          [&](std::string_view chunk){observed.append(chunk);}) : runner->run(executable.native(),arguments,root.native());
      check(result.has_value(),"observation deadline must not kill or abandon the servicing child");
      check(result.value().exit_code==static_cast<std::uint32_t>(code),"genuine terminal zero and failure exits must be preserved");
      check(GetTickCount64()-begin>=250U&&std::filesystem::file_size(marker)==8U,
          "writer must complete its actual output before caller releases session ownership");
      check(result.value().standard_output.find("SERVICING_TERMINAL")!=std::string::npos,
          "complete original child output returned after terminal wait");
      if(streamed){check(observed.find("SERVICING_STARTED")!=std::string::npos&&
          observed.find("SERVICING_TERMINAL")!=std::string::npos,"progress observer receives real child output");}
      check(std::filesystem::remove(marker),"remove only closed synthetic result");
    }
  }
}
// The child signals readiness before it can finish. The caller can observe the
// original process handle even when its direct parent exits unexpectedly.
int recovery_writer_child(const std::filesystem::path& root) {
  std::ofstream(root/L"pid") << GetCurrentProcessId();
  std::ofstream(root/L"ready") << "started";
  for(unsigned i=0;i<500 && !std::filesystem::exists(root/L"finish");++i) Sleep(10);
  std::ofstream(root/L"completed") << "terminal";
  return 0;
}

void guarded_recovery_writer(const std::filesystem::path& executable,const std::filesystem::path& root) {
  using namespace ytec;
  using bootrepair::detail::make_recovery_boot_process_runner;
  auto refuse=[] {return clonecore::Status::failure(
      {clonecore::ErrorCode::identity_mismatch,ERROR_DEVICE_NOT_CONNECTED,L"synthetic owner lost"});};
  const auto args=std::vector<std::wstring>{L"--recovery-writer",root.native()};
  auto denied=make_recovery_boot_process_runner(executable.native(),refuse,clonecore::success_status,10);
  auto result=denied->run((root/L"other.exe").native(),args,root.native());
  check(!result && result.error().native_code==ERROR_INVALID_NAME,"Refuse a different executable before launch");
  result=denied->run(executable.native(),args,root.native());
  check(!result && !std::filesystem::exists(root/L"ready"),"Refused owner must not launch writer");

  clonecore::UniqueHandle observed;
  auto revoke=[&] {
    if(!std::filesystem::exists(root/L"ready"))return clonecore::success_status();
    DWORD pid{};
    std::ifstream(root/L"pid")>>pid;
    observed.reset(OpenProcess(SYNCHRONIZE,FALSE,pid));
    return refuse();
  };
  auto interrupted=make_recovery_boot_process_runner(executable.native(),clonecore::success_status,revoke,10);
  result=interrupted->run(executable.native(),args,root.native());
  check(!result && result.error().native_code==ERROR_DEVICE_NOT_CONNECTED &&
      observed && WaitForSingleObject(observed.get(),0)==WAIT_OBJECT_0 &&
      !std::filesystem::exists(root/L"completed"),"Guard loss must end the original writer before returning");
  check(std::filesystem::remove(root/L"pid") && std::filesystem::remove(root/L"ready"),"Remove owned phase markers");

  std::ofstream(root/L"finish")<<"finish";
  auto healthy=make_recovery_boot_process_runner(executable.native(),clonecore::success_status,clonecore::success_status,10);
  result=healthy->run(executable.native(),args,root.native());
  check(result && result.value().exit_code==0 && std::filesystem::exists(root/L"completed"),
      "Observed writer must complete under the same owner");
  for(const auto leaf:{L"pid",L"ready",L"finish",L"completed"})
    check(std::filesystem::remove(root/leaf),"Remove exact owned success marker");
}

int recovery_supervisor(const std::filesystem::path& root) {
  const auto executable = own_executable();
  auto check_owner = [&] {
    // Simulate an abrupt controller exit after the observer holds the child.
    if (std::filesystem::exists(root / L"drop-owner")) ExitProcess(37);
    return ytec::clonecore::success_status();
  };
  auto runner = ytec::bootrepair::detail::make_recovery_boot_process_runner(
      executable.native(), ytec::clonecore::success_status, check_owner, 10);
  const auto result = runner->run(executable.native(),
      {L"--recovery-writer", root.native()}, root.native());
  return result ? 0 : 1;
}

void controller_exit_ends_writer(const std::filesystem::path& executable,
                                 const std::filesystem::path& root) {
  using ytec::bootrepair::quote_windows_argument;
  using ytec::clonecore::UniqueHandle;
  auto command = quote_windows_argument(executable.native()) + L" --recovery-supervisor " +
      quote_windows_argument(root.native());
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  check(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
      CREATE_NO_WINDOW, nullptr, root.c_str(), &startup, &process), "Start isolated supervisor");
  UniqueHandle owner(process.hProcess), thread(process.hThread);
  const auto deadline = GetTickCount64() + 20000;
  while (!std::filesystem::exists(root / L"ready") && GetTickCount64() < deadline &&
         WaitForSingleObject(owner.get(), 10) == WAIT_TIMEOUT) {}
  DWORD pid{};
  std::ifstream(root / L"pid") >> pid;
  UniqueHandle writer(OpenProcess(SYNCHRONIZE, FALSE, pid));
  check(writer && WaitForSingleObject(writer.get(), 0) == WAIT_TIMEOUT,
      "Observe the living synthetic writer before losing its parent");
  std::ofstream(root / L"drop-owner") << "exit";
  DWORD code{};
  check(WaitForSingleObject(owner.get(), 10000) == WAIT_OBJECT_0 &&
      GetExitCodeProcess(owner.get(), &code) && code == 37, "Supervisor exited without unwinding");
  check(WaitForSingleObject(writer.get(), 10000) == WAIT_OBJECT_0 &&
      !std::filesystem::exists(root / L"completed"), "The job must end the orphaned writer");
  for (const auto leaf : {L"pid", L"ready", L"drop-owner"})
    check(std::filesystem::remove(root / leaf), "Remove the observed supervisor fixture marker");
}

void legacy_deadline_remains_bounded(const std::filesystem::path& executable,const std::filesystem::path& root){
  const auto marker=root/L"bounded-control.txt";
  auto runner=ytec::bootrepair::make_windows_process_runner(30U);
  const auto result=runner->run(executable.native(),{L"--servicing-child",marker.native(),L"0"},root.native());
  check(!result&&result.error().native_code==ERROR_TIMEOUT&&!std::filesystem::exists(marker),
      "existing bounded non-servicing factory keeps its explicit timeout contract");
}
void failed_observer_and_oversized_output_do_not_abandon_writer(const std::filesystem::path& executable,const std::filesystem::path& root){
  for(bool overflow:{false,true}){
    const auto marker=root/(overflow?L"oversized-output.txt":L"observer-failure.txt");
    auto runner=ytec::bootrepair::make_windows_servicing_process_runner(30U);
    const auto result=runner->run_streamed(executable.native(),
        {L"--servicing-child",marker.native(),overflow?L"flood":L"0"},root.native(),
        [](std::string_view){throw std::runtime_error("Synthetic observer failure");});
    check(std::filesystem::file_size(marker)==8U,"output failure must still let original synthetic writer reach its terminal marker");
    if(overflow){check(!result&&result.error().native_code==ERROR_BUFFER_OVERFLOW,
        "oversized output is rejected only after draining and terminal writer completion");}
    else{check(result&&result.value().exit_code==0U,"a UI observer exception cannot stop or fail real servicing");}
    check(std::filesystem::remove(marker),"remove only closed synthetic output fixture");
  }
}
}
int wmain(int argc,wchar_t** argv){
  if(argc==3 && std::wstring_view(argv[1])==L"--recovery-supervisor")return recovery_supervisor(argv[2]);
  if(argc==3 && std::wstring_view(argv[1])==L"--recovery-writer")return recovery_writer_child(argv[2]);
  if(argc==4&&std::wstring_view(argv[1])==L"--servicing-child"){
    return child(argv[2],std::wstring_view(argv[3])==L"7"?7:0,std::wstring_view(argv[3])==L"flood");
  }
  try{
    check(argc==1,"test fixture only");
    const auto executable=own_executable();
    const auto root=executable.parent_path()/(L"servicing-runner-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    check(std::filesystem::create_directory(root),"new synthetic owned process fixture");
    servicing_wait_retains_live_child(executable,root);
    failed_observer_and_oversized_output_do_not_abandon_writer(executable,root);
    guarded_recovery_writer(executable,root);
    controller_exit_ends_writer(executable,root);
    legacy_deadline_remains_bounded(executable,root);
    check(std::filesystem::remove(root),"remove exact empty fixture directory only");
    std::cout<<"PASS: native servicing waits for terminal child while bounded control retains its contract\n";
    return 0;
  }catch(const std::exception& failure){std::cerr<<"FAIL: "<<failure.what()<<'\n';return 1;}
}
