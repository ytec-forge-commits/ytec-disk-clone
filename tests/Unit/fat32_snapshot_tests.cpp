#include "ytec/clonecore/fat32_snapshot.h"
#include <algorithm>
#include "../Fixtures/fat32_snapshot_fixture.h"
#include <functional>
#include <iostream>
#include <stdexcept>
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif
using namespace ytec::clonecore;
using namespace ytec::test;
namespace {
void check(bool v,const char* message){if(!v)throw std::runtime_error(message);}
void accepts(){auto b=image();auto r=inspect_fat32_snapshot(b,512);check(r.has_value(),"valid FAT32 rejected");
  check(r.value().size()==1&&r.value()[0].path==L"ONE.BIN"&&!r.value()[0].directory&&r.value()[0].length==3,"wrong inventory");
  const auto& ranges=r.value()[0].ranges;check(ranges.size()==1&&ranges[0].offset==542208&&ranges[0].length==3,"wrong file bytes");
}
void refuses(){const std::function<void(std::vector<std::byte>&)> mutations[]={
  [](auto& b){b.resize(511);},[](auto& b){put(b,36,0xffffffff);},
  [](auto& b){put(b,40,0x80,2);},[](auto& b){put(b,32,0xffffffff);},
  [](auto& b){b[3072+11]=std::byte{1};},[](auto& b){fat(b,1,0x07ffffff);},
  [](auto& b){put(b,545*512+12,0);},[](auto& b){fat(b,3,3);},
  [](auto& b){fat(b,3,0);},[](auto& b){fat(b,3,0x0ffffff7);},
  [](auto& b){fat(b,4,0x0fffffff);},[](auto& b){put(b,data+28,513);},
  [](auto& b){put(b,data+28,0);},[](auto& b){put(b,data+26,2,2);},
  [](auto& b){std::copy_n(b.begin()+data,32,b.begin()+data+32);},
  [](auto& b){b[data]=std::byte{'/'};},[](auto& b){b[data]=std::byte{0x80};},
  [](auto& b){put(b,data+11,0x0f,1);},[](auto& b){put(b,512,0);}
  };
  unsigned index=0;for(const auto& mutate:mutations){auto b=image();mutate(b);if(inspect_fat32_snapshot(b,512))throw std::runtime_error("malformed FAT32 accepted case "+std::to_string(index));++index;}
  auto b=image();check(!inspect_fat32_snapshot(b,4096),"sector mismatch accepted");
}
void long_entry(std::vector<std::byte>& b,const std::wstring& name){
  std::copy_n(b.begin()+data,32,b.begin()+data+32);
  unsigned sum{};for(unsigned i=0;i<11;++i)sum=(((sum&1U)<<7)+(sum>>1)+std::to_integer<unsigned>(b[data+32+i]))&255U;
  std::fill_n(b.begin()+data,32,std::byte{});put(b,data,0x41,1);put(b,data+11,15,1);put(b,data+13,sum,1);
  constexpr unsigned places[]={1,3,5,7,9,14,16,18,20,22,24,28,30};
  for(unsigned i=0;i<13;++i)put(b,data+places[i],i<name.size()?static_cast<unsigned>(name[i]):i==name.size()?0U:0xffffU,2);
}
void names_and_directories(){
  auto b=image();long_entry(b,L"日本語.bin");auto r=inspect_fat32_snapshot(b,512);
  check(r&&r.value()[0].path==L"日本語.bin","valid UTF16 LFN rejected");
  for(const auto field:{13U,12U,26U,1U}){auto broken=b;put(broken,data+field,field==12?1U:field==13?255U:0xd800U,field==13||field==12?1U:2U);check(!inspect_fat32_snapshot(broken,512),"invalid LFN accepted");}
  auto collision=b;std::copy_n(collision.begin()+data+32,32,collision.begin()+data+64);put(collision,data+64+26,0,2);put(collision,data+64+28,0);
  check(!inspect_fat32_snapshot(collision,512),"short alias collision accepted");
  auto orphan=b;std::copy_n(orphan.begin()+data+32,32,orphan.begin()+data+64);std::copy_n(orphan.begin()+data,32,orphan.begin()+data+32);
  check(!inspect_fat32_snapshot(orphan,512),"orphan complete LFN accepted");
  b=image();put(b,data+11,16,1);put(b,data+28,0);
  auto dot=[&](unsigned slot,bool up){const auto p=data+512+slot*32;std::fill_n(b.begin()+p,11,std::byte{32});put(b,p,'.',1);if(up)put(b,p+1,'.',1);put(b,p+11,16,1);put(b,p+26,up?0U:3U,2);};
  std::fill_n(b.begin()+data+512,512,std::byte{});dot(0,false);dot(1,true);
  r=inspect_fat32_snapshot(b,512);check(r&&r.value().size()==1&&r.value()[0].directory,"valid subdirectory rejected");
  auto deleted=b;deleted[data+512]=deleted[data+544]=std::byte{0xe5};check(!inspect_fat32_snapshot(deleted,512),"deleted dot entries accepted");
  put(b,data+512+32+26,2,2);check(!inspect_fat32_snapshot(b,512),"root parent must use zero cluster");
}
void fragmented_content(){auto b=image();fat(b,3,5);fat(b,5,0x0fffffff);put(b,data+28,515);
  auto r=inspect_fat32_snapshot(b,512);check(r&&r.value()[0].ranges.size()==2,"fragmented file rejected");
  check(r.value()[0].ranges[0].offset==542208&&r.value()[0].ranges[0].length==512&&r.value()[0].ranges[1].offset==543232&&r.value()[0].ranges[1].length==3,"fragmented ranges wrong");
  put(b,data+28,3);check(!inspect_fat32_snapshot(b,512),"overlong chain accepted");
}
void refuses_lfn_in_dot_slots(){auto b=image();
  put(b,data+11,16,1);put(b,data+28,0);
  const auto p=data+512;std::fill_n(b.begin()+p,512,std::byte{});
  const char alias[]="ZERO    BIN";unsigned checksum{};
  for(unsigned i=0;i<11;++i){b[p+64+i]=static_cast<std::byte>(alias[i]);checksum=(((checksum&1U)<<7)+(checksum>>1)+static_cast<unsigned>(alias[i]))&255U;}
  constexpr unsigned places[]={1,3,5,7,9,14,16,18,20,22,24,28,30};
  const std::wstring name=L"abcdefghijklmn";
  for(unsigned slot=0;slot<2;++slot){const unsigned seq=2-slot;const auto at=p+slot*32;
    put(b,at,seq|(slot==0?64U:0U),1);put(b,at+11,15,1);put(b,at+13,checksum,1);
    for(unsigned i=0;i<13;++i){const auto k=(seq-1)*13+i;put(b,at+places[i],k<name.size()?static_cast<unsigned>(name[k]):k==name.size()?0:0xffff,2);}
  }
check(!inspect_fat32_snapshot(b,512),"LFN bypassed required dot entries");}
void resource_bounds(){
  auto b=image();put(b,data+11,16,1);put(b,data+28,0);
  for(unsigned c=3;c<=35;++c){fat(b,c,0x0fffffff);const auto p=data+(c-2)*512;
    std::fill_n(b.begin()+p,512,std::byte{});
    for(unsigned slot=0;slot<2;++slot){std::fill_n(b.begin()+p+slot*32,11,std::byte{32});put(b,p+slot*32,'.',1);if(slot)put(b,p+slot*32+1,'.',1);put(b,p+slot*32+11,16,1);put(b,p+slot*32+26,slot?(c==3?0:c-1):c,2);}
    if(c<35){const char name[]="NEXT    DIR";for(unsigned i=0;i<11;++i)b[p+64+i]=static_cast<std::byte>(name[i]);put(b,p+64+11,16,1);put(b,p+64+26,c+1,2);}
  }
  check(!inspect_fat32_snapshot(b,512),"depth budget not enforced");
  b=image();std::fill(b.begin()+data,b.end(),std::byte{});fat(b,3,0);
  for(unsigned i=0;i<257;++i){const unsigned c=i==0?2:i+3,next=i==256?0x0fffffff:i+4;fat(b,c,next);}
  for(unsigned i=0;i<4097;++i){const unsigned c=i/16==0?2:i/16+3;const auto p=data+(c-2)*512+(i%16)*32;
    const auto digits=std::to_string(i);const auto name="F"+std::string(7-digits.size(),'0')+digits+"BIN";
    for(unsigned j=0;j<11;++j)b[p+j]=static_cast<std::byte>(name[j]);
  }
  check(!inspect_fat32_snapshot(b,512),"entry budget not enforced");
  const auto last=data+(259-2)*512;put(b,last,0,1);
  check(inspect_fat32_snapshot(b,512).has_value(),"entry budget boundary rejected");
}

class FatAllocationAudit final : public std::pmr::memory_resource {
 public:
  std::size_t requests = 0;
  std::size_t live_bytes = 0;
  std::size_t fail_at = 0;

 private:
  void* do_allocate(std::size_t bytes, std::size_t alignment) override {
    if (++requests == fail_at) throw std::bad_alloc();
    auto* result = std::pmr::new_delete_resource()->allocate(bytes, alignment);
    live_bytes += bytes;
    return result;
  }
  void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override {
    live_bytes -= bytes;
    std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
  }
  bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
    return this == &other;
  }
};

void scoped_inventory() {
  auto bytes = image();
  long_entry(bytes, L"日本語12345.bin");
  const auto visit = [](void* context, const Fat32SnapshotNodeView& node) {
    ++*static_cast<unsigned*>(context);
    return node.path == L"日本語12345.bin" && !node.directory && node.length == 3 &&
        node.ranges.size() == 1 && node.ranges[0].offset == 542208 && node.ranges[0].length == 3;
  };
  FatAllocationAudit arena;
  FatAllocationAudit fallback;
  fallback.fail_at = 1;
  unsigned visits = 0;
  auto* previous = std::pmr::set_default_resource(&fallback);
  const bool accepted = visit_fat32_snapshot(bytes, 512, arena, visit, &visits);
  std::pmr::set_default_resource(previous);
  check(accepted && visits == 1, "allocator-bound FAT32 inventory must preserve the validated long name and range");
  check(arena.requests > 1 && arena.live_bytes == 0 && fallback.requests == 0,
      "all FAT32 working and inventory allocations must use the caller resource");

  for (std::size_t ordinal = 1; ordinal <= arena.requests; ++ordinal) {
    FatAllocationAudit failed_arena;
    failed_arena.fail_at = ordinal;
    visits = 0;
    check(!visit_fat32_snapshot(bytes, 512, failed_arena, visit, &visits) &&
        visits == 0 && failed_arena.live_bytes == 0,
        "allocation refusal must unwind and withhold the whole FAT32 inventory");
  }
  struct Progress { unsigned checks = 0; unsigned visits = 0; } progress;
  check(!visit_fat32_snapshot(bytes, 512, arena,
      [](void* context, const Fat32SnapshotNodeView&) {
        ++static_cast<Progress*>(context)->visits;
        return true;
      }, &progress, [](void* context) noexcept {
        return ++static_cast<Progress*>(context)->checks < 3;
      }) && progress.checks == 3 && progress.visits == 0 && arena.live_bytes == 0,
      "cancellation during FAT comparisons must withhold the inventory");
  fat(bytes, 4, 0x0fffffff);
  visits = 0;
  check(!visit_fat32_snapshot(bytes, 512, arena, visit, &visits) && visits == 0 &&
      arena.live_bytes == 0, "an orphan chain discovered last must withhold every inventory entry");
}
}
int main() {
#if defined(_MSC_VER) && defined(_DEBUG)
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  _set_abort_behavior(0, _CALL_REPORTFAULT);
#endif
  try {
    accepts();
    refuses();
    names_and_directories();
    fragmented_content();
    refuses_lfn_in_dot_slots();
    resource_bounds();
    scoped_inventory();
    std::cout << "PASS FAT32 inventory and corruption refusal\n";
    return 0;
  } catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
