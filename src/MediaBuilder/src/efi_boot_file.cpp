#include "ytec/mediabuilder/efi_boot_file.h"
#include <cstdint>
namespace ytec::mediabuilder {
bool is_amd64_efi_application(std::span<const std::byte> bytes) noexcept {
  if(bytes.size()<65536U||bytes.size()>16U*1024U*1024U){return false;}
  const auto u16=[bytes](std::size_t offset){return
      std::to_integer<std::uint32_t>(bytes[offset])|
      (std::to_integer<std::uint32_t>(bytes[offset+1U])<<8U);};
  const auto u32=[bytes](std::size_t offset){std::uint32_t result{};
    for(unsigned n=0U;n<4U;++n){result|=std::to_integer<std::uint32_t>(bytes[offset+n])<<(8U*n);}
    return result;};
  if(u16(0U)!=0x5a4dU){return false;}
  const auto pe=static_cast<std::size_t>(u32(60U));
  if(pe<64U||pe>bytes.size()-24U||u32(pe)!=0x4550U||u16(pe+4U)!=0x8664U){return false;}
  const auto sections=u16(pe+6U),optional=u16(pe+20U),flags=u16(pe+22U);
  const auto header=pe+24U;
  if(sections==0U||sections>96U||optional<112U||optional>bytes.size()-header||
      static_cast<std::size_t>(sections)*40U>bytes.size()-header-optional||
      (flags&0x2U)==0U){return false;}
  return u16(header)==0x20bU&&u16(header+68U)==10U;
}
}
