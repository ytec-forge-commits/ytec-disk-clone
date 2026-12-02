#include "ytec/mediabuilder/owned_media_wim.h"
#include <Windows.h>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool good,const char* message){if(!good){throw std::runtime_error(message);}}
void unchecked_adk_is_not_a_media_input(){
  namespace media=ytec::mediabuilder;
  const auto root=std::filesystem::current_path()/(L"adk-media-input-test-"+
      std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
  check(CreateDirectoryW(root.c_str(),nullptr)!=FALSE,"fresh synthetic root");
  const auto adk=root/L"unverified-adk";
  const auto source=adk/L"Windows Preinstallation Environment/amd64/en-us/winpe.wim";
  std::filesystem::create_directories(source.parent_path());
  {std::ofstream file(source,std::ios::binary);file<<"abc";}
  const auto output=root/L"work";
  const auto attempted=media::create_owned_media_wim_from_installed_adk(output,adk);
  check(!attempted,"unverified installed ADK must not issue a media working object");
  check(!std::filesystem::exists(output),"ADK refusal must precede new output creation");
  for(const auto& invalid:std::vector<std::filesystem::path>{L"relative/adk",L"\\\\localhost\\not-a-share\\adk",
      adk/L"../unverified-adk",adk.native()+L":alternate"}){
    check(!media::create_owned_media_wim_from_installed_adk(output,invalid),"nonlocal or unbounded ADK locator rejected");
    check(!std::filesystem::exists(output),"invalid locator cannot create a work area");
  }
  check(!media::create_owned_media_wim_from_installed_adk(adk/L"work",adk)&&
      !std::filesystem::exists(adk/L"work"),"working object must not alter the input tree");
  for(const auto& path:{source,source.parent_path(),source.parent_path().parent_path(),
      source.parent_path().parent_path().parent_path(),adk,root}){
    std::error_code error;std::filesystem::remove(path,error);check(!error,"exact closed synthetic fixture cleanup");
  }
}
}
int main(){try{unchecked_adk_is_not_a_media_input();std::cout<<"PASS: native installed ADK admission refuses unchecked inputs\n";return 0;}
  catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}}
