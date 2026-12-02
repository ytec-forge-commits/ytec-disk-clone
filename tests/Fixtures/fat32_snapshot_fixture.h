#pragma once
#include <algorithm>
#include <vector>
#include <cstddef>
#include <cstdint>
namespace ytec::test {
void put(std::vector<std::byte>& b,std::size_t p,std::uint32_t v,unsigned n=4){
  for(unsigned i=0;i<n;++i)b.at(p+i)=static_cast<std::byte>((v>>(8*i))&255U);
}
constexpr std::size_t data=1058U*512U;
void fat(std::vector<std::byte>& b,unsigned c,std::uint32_t v){put(b,32U*512U+c*4U,v);put(b,545U*512U+c*4U,v);}
std::vector<std::byte> image(){
  // Independently laid out FAT32: 32 reserved, two 513-sector FATs,
  // 65536 data clusters, root=2, one three-byte file in cluster 3.
  std::vector<std::byte> b(66594U*512U);
  put(b,11,512,2);put(b,13,1,1);put(b,14,32,2);put(b,16,2,1);put(b,21,0xf8,1);
  put(b,32,66594);put(b,36,513);put(b,44,2);put(b,48,1,2);put(b,50,6,2);
  put(b,510,0xaa55,2);std::copy_n(b.begin(),512,b.begin()+3072);
  for(auto p:{512U,3584U}){put(b,p,0x41615252);put(b,p+484,0x61417272);put(b,p+488,0xffffffff);put(b,p+492,0xffffffff);put(b,p+508,0xaa550000);}
  fat(b,0,0x0ffffff8);fat(b,1,0x0fffffff);fat(b,2,0x0fffffff);fat(b,3,0x0fffffff);
  const char name[]="ONE     BIN";for(unsigned i=0;i<11;++i)b[data+i]=static_cast<std::byte>(name[i]);
  put(b,data+11,0x20,1);put(b,data+26,3,2);put(b,data+28,3);b[data+512]=std::byte{1};b[data+513]=std::byte{2};b[data+514]=std::byte{3};
  return b;
}
}
