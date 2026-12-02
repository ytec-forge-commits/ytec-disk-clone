#include "ytec/mediabuilder/efi_boot_file.h"
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace {
void check(bool value,const char* name){if(!value){throw std::runtime_error(name);}}
void put(std::vector<std::byte>& bytes,std::size_t offset,std::uint32_t value,unsigned count){
  for(unsigned n=0;n<count;++n){bytes[offset+n]=static_cast<std::byte>((value>>(8U*n))&255U);}
}
}
int main(){try{
  // Hand-written AMD64 PE32+ EFI header, not derived from the production parser.
  std::vector<std::byte> good(65536U);
  put(good,0U,0x5a4dU,2U);put(good,60U,128U,4U);put(good,128U,0x4550U,4U);
  put(good,132U,0x8664U,2U);put(good,134U,1U,2U);put(good,148U,240U,2U);
  put(good,150U,0x22U,2U);put(good,152U,0x20bU,2U);put(good,220U,10U,2U);
  check(ytec::mediabuilder::is_amd64_efi_application(good),"complete AMD64 PE32+ EFI application is admitted");
  auto microsoft_boot=good;put(microsoft_boot,150U,0x2022U,2U);
  check(ytec::mediabuilder::is_amd64_efi_application(microsoft_boot),
      "actual Microsoft WinPE EFI boot manager with DLL characteristic remains an EFI application");
  for(const auto& change:std::vector<std::pair<std::size_t,std::uint32_t>>{
      {0U,0U},{128U,0U},{132U,0x14cU},{134U,0U},{148U,96U},{150U,0x20U},
      {152U,0x10bU},{220U,2U}}){
    auto invalid=good;put(invalid,change.first,change.second,2U);
    check(!ytec::mediabuilder::is_amd64_efi_application(invalid),"malformed or non-EFI image cannot become a boot manager");
  }
  auto invalid=good;put(invalid,60U,0xfffffff0U,4U);
  check(!ytec::mediabuilder::is_amd64_efi_application(invalid),"untrusted PE offset cannot overflow bounded reads");
  invalid=good;put(invalid,148U,65535U,2U);
  check(!ytec::mediabuilder::is_amd64_efi_application(invalid),"truncated optional header and section table rejected");
  check(!ytec::mediabuilder::is_amd64_efi_application(std::span<const std::byte>(good).first(65535U)),"undersized boot file rejected");
  std::cout<<"PASS: bounded AMD64 EFI boot file structural admission\n";return 0;
}catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}}
