#include "ytec/bootrepair/bcdboot.h"
#include "ytec/clonecore/unique_handle.h"
#include <Windows.h>
#include <filesystem>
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
    legacy_deadline_remains_bounded(executable,root);
    check(std::filesystem::remove(root),"remove exact empty fixture directory only");
    std::cout<<"PASS: native servicing waits for terminal child while bounded control retains its contract\n";
    return 0;
  }catch(const std::exception& failure){std::cerr<<"FAIL: "<<failure.what()<<'\n';return 1;}
}
