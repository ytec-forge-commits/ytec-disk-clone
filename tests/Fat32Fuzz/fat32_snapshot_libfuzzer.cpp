#include "ytec/clonecore/fat32_snapshot.h"
#include "../Fixtures/fat32_snapshot_fixture.h"
#include <cstdlib>
// Compact mutation program over an independently constructed synthetic FAT.
// Each six-byte instruction is LE32 offset + byte value + operation selector.
// Whole raw spans are also inspected, covering short headers without allocating
// a fixture for oversized fuzz programs. No OS files or native images in corpus.
extern "C" int LLVMFuzzerTestOneInput(const unsigned char* data,std::size_t size){
  (void)ytec::clonecore::inspect_fat32_snapshot(
      {reinterpret_cast<const std::byte*>(data),size},512);
  if(size>192)return 0;
  auto b=ytec::test::image();
  for(std::size_t i=0;i+6<=size;i+=6){
    std::uint32_t offset{};for(unsigned j=0;j<4;++j)offset|=static_cast<std::uint32_t>(data[i+j])<<(j*8);
    offset%=static_cast<std::uint32_t>(b.size());
    if(data[i+5]&1)b[offset]^=static_cast<std::byte>(data[i+4]);else b[offset]=static_cast<std::byte>(data[i+4]);
  }
  const auto result=ytec::clonecore::inspect_fat32_snapshot(b,512);
  if(result)for(const auto& n:result.value())for(const auto& r:n.ranges)
    if(r.offset>b.size()||r.length>b.size()-r.offset)std::abort();
  return 0;
}
