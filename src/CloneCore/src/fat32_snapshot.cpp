#include "ytec/clonecore/fat32_snapshot.h"
#include <algorithm>
#include <array>
#include <deque>
#include <set>
namespace ytec::clonecore {
namespace {
struct InvalidFat32 {};
void require(bool v){if(!v)throw InvalidFat32{};}
struct NamesLess {
  bool operator()(std::wstring_view a, std::wstring_view b) const noexcept {
    return CompareStringOrdinal(a.data(),static_cast<int>(a.size()),b.data(),static_cast<int>(b.size()),TRUE)==CSTR_LESS_THAN;
  }
};

struct InventoryNode final {
  std::pmr::wstring path;
  bool directory;
  std::uint64_t length;
  std::pmr::vector<ByteRange> ranges;

  InventoryNode(std::wstring_view name, bool is_directory, std::uint64_t size,
      std::pmr::memory_resource& memory)
      : path(name, &memory), directory(is_directory), length(size), ranges(0, &memory) {}
};

struct Parser {
  std::span<const std::byte> b;
  std::pmr::memory_resource& memory;
  Fat32SnapshotCheckpoint checkpoint;
  void* context;
  std::uint64_t sector{},spc{},reserved{},fat_sectors{},total{},first_data{},count{},cluster_bytes{};
  std::pmr::vector<unsigned char> claimed;
  std::pmr::deque<InventoryNode> nodes;
  std::size_t path_budget{},range_budget{},directory_budget{};

  Parser(std::span<const std::byte> bytes, std::pmr::memory_resource& resource,
      Fat32SnapshotCheckpoint check, void* visit_context)
      : b(bytes), memory(resource), checkpoint(check), context(visit_context),
        claimed(0, &resource), nodes(&resource) {}

  // MSVC debug iterators allocate bookkeeping even for empty containers.
  // Count constructors and in-place nodes keep allocator failures catchable.

  void check_progress() const {
    if (checkpoint) require(checkpoint(context));
  }

  void require_equal(std::size_t first, std::size_t second, std::size_t length) const {
    constexpr std::size_t chunk_size = 64U << 10;
    while (length != 0) {
      check_progress();
      const auto chunk = (std::min)(length, chunk_size);
      const auto left = b.subspan(first, chunk);
      const auto right = b.subspan(second, chunk);
      require(std::equal(left.begin(), left.end(), right.begin()));
      first += chunk;
      second += chunk;
      length -= chunk;
    }
  }

  std::uint32_t read(std::uint64_t p,unsigned n=4) const {
    require(p<=b.size()&&n<=b.size()-p);std::uint32_t v{};
    for(unsigned i=0;i<n;++i)v|=std::to_integer<std::uint32_t>(b[static_cast<std::size_t>(p)+i])<<(8*i);
    return v;
  }
  std::uint32_t fat(std::uint32_t c)const{return read(reserved*sector+static_cast<std::uint64_t>(c)*4)&0x0fffffff;}
  std::uint64_t offset(std::uint32_t c)const{return (first_data+(c-2)*spc)*sector;}
  void chain(std::uint32_t c, std::pmr::vector<std::uint32_t>& out){
    for(;;){require(c>=2&&c<count+2&&!claimed[c]);claimed[c]=true;
      if (range_budget % 4096 == 0) check_progress();
      require(++range_budget<=262144);out.push_back(c);const auto next=fat(c);
      if(next>=0x0ffffff8)return;
      require(next>=2&&next<count+2);c=next;
    }
  }
  void geometry(std::uint32_t expected){
    require(b.size()>=512&&b.size()<=1024ULL*1024*1024);
    sector=read(11,2);spc=read(13,1);reserved=read(14,2);fat_sectors=read(36);total=read(32);
    require((sector==512||sector==1024||sector==2048||sector==4096)&&sector==expected&&spc&&spc<=128&&(spc&(spc-1))==0);
    require(read(510,2)==0xaa55&&reserved>=2&&read(16,1)==2&&read(17,2)==0&&read(19,2)==0&&read(22,2)==0&&read(40,2)==0&&read(42,2)==0);
    require(fat_sectors&&total&&total*sector<=b.size());first_data=reserved+2*fat_sectors;
    require(first_data<total);count=(total-first_data)/spc;cluster_bytes=sector*spc;
    require(count>=65525&&count<=2097152&&(count+2)*4<=fat_sectors*sector);
    const auto fat_begin=static_cast<std::size_t>(reserved*sector);
    const auto fat_size=static_cast<std::size_t>(fat_sectors*sector);
    require_equal(fat_begin, fat_begin + fat_size, fat_size);
    require(read(21,1)>=0xf0&&fat(0)==(0x0fffff00U|read(21,1))&&fat(1)==0x0fffffff);
    const auto info=read(48,2),backup=read(50,2);
    require(info>0&&info<reserved&&backup>0&&backup<reserved&&backup!=info&&backup+info<reserved);
    require_equal(0, static_cast<std::size_t>(backup*sector), 512);
    for(const auto p:{info*sector,(backup+info)*sector}){
      require(read(p)==0x41615252&&read(p+484)==0x61417272&&read(p+508)==0xaa550000);
      const auto free=read(p+488),next=read(p+492);
      require((free==0xffffffff||free<=count)&&(next==0xffffffff||(next>=2&&next<count+2)));
    }
    claimed.resize(static_cast<std::size_t>(count+2));
  }
  static void name_valid(std::wstring_view s){
    require(!s.empty()&&s.size()<=255&&s!=L"."&&s!=L".."&&s.back()!=L' '&&s.back()!=L'.');
    for(std::size_t i=0;i<s.size();++i){const auto c=static_cast<unsigned>(s[i]);
      require(c>=32&&c!=0xffff&&std::wstring_view(L"\\/:*?\"<>|").find(s[i])==std::wstring_view::npos);
      if(c>=0xd800&&c<=0xdbff){require(i+1<s.size()&&s[i+1]>=0xdc00&&s[i+1]<=0xdfff);++i;}
      else require(c<0xdc00||c>0xdfff);
    }
  }
  void read_short_name(std::uint64_t p, std::pmr::wstring& s){
    for(unsigned part=0;part<2;++part){std::pmr::wstring piece(L"", &memory);const unsigned start=part?8U:0U,end=part?11U:8U;
      bool padding=false;
      for(unsigned i=start;i<end;++i){const auto c=read(p+i,1);if(c==32){padding=true;continue;}
        require(!padding&&c>32&&c<127&&std::wstring_view(L"\"*+,./:;<=>?[\\]|").find(static_cast<wchar_t>(c))==std::wstring_view::npos);
        piece+=static_cast<wchar_t>(c);
      }
      if(!part){require(!piece.empty());s=piece;}
      else if(!piece.empty()){s+=L'.';s+=piece;}
    }
    name_valid(s);
  }
  void directory(std::uint32_t first,std::uint32_t parent,std::wstring_view path,unsigned depth){
    require(depth<=32);
    std::pmr::vector<std::uint32_t> clusters(0, &memory);
    chain(first, clusters);
    std::pmr::set<std::pmr::wstring,NamesLess> names(&memory);
    std::array<wchar_t,260> lfn{};unsigned pending{},parts{},checksum{};bool ended=false,label=false;std::size_t ordinal{};
    const auto insert=[&](const std::pmr::wstring& name){require(names.insert(name).second);};
    for(const auto c:clusters){
      check_progress();
      require(directory_budget+cluster_bytes<=8U*1024*1024);directory_budget+=static_cast<std::size_t>(cluster_bytes);
      if(ended)continue;
      for(std::uint64_t p=offset(c);p<offset(c)+cluster_bytes;p+=32,++ordinal){
        const auto lead=read(p,1),attr=read(p+11,1);
        if(lead==0){require(!pending);ended=true;break;}
        // Non-root directories must start with their two real dot entries;
        // LFN/deleted slots cannot advance the ordinal past this contract.
        if(!path.empty()&&ordinal<2)require(lead=='.'&&attr!=15);
        if(lead==0xe5){require(path.empty()||ordinal>=2);pending=parts=0;continue;}
        if(attr==15){
          const auto seq=lead&31U;require(seq>=1&&seq<=20&&(lead&0xa0U)==0&&read(p+12,1)==0&&read(p+26,2)==0);
          if(lead&64U){require(!pending&&!parts);parts=pending=seq;checksum=read(p+13,1);lfn.fill(static_cast<wchar_t>(0xffff));}
          require(pending==seq&&read(p+13,1)==checksum);
          constexpr unsigned places[]={1,3,5,7,9,14,16,18,20,22,24,28,30};
          for(unsigned i=0;i<13;++i)lfn[(seq-1)*13+i]=static_cast<wchar_t>(read(p+places[i],2));
          --pending;continue;
        }
        require(!pending&&(attr&0xc0U)==0&&(read(p+12,1)&~0x18U)==0);
        const auto cluster=(read(p+20,2)<<16)|read(p+26,2),length=read(p+28);
        require((cluster&0xf0000000U)==0);
        if(lead=='.'){
          require(path.size()>0&&!parts&&(attr&0x10U)&&length==0&&ordinal<2);
          const bool up=read(p+1,1)=='.';require(up==(ordinal==1));
          for(unsigned i=up?2U:1U;i<11;++i)require(read(p+i,1)==32);
          require(cluster==(up?parent:first));continue;
        }
        if(!path.empty()&&ordinal<2)require(false);
        if(attr&8U){require(path.empty()&&!label&&!parts&&attr==8&&cluster==0&&length==0);label=true;continue;}
        std::pmr::wstring alias(L"", &memory);
        read_short_name(p, alias);
        std::pmr::wstring name(alias,&memory);
        if(parts){unsigned sum{};for(unsigned i=0;i<11;++i)sum=(((sum&1U)<<7)+(sum>>1)+read(p+i,1))&255U;require(sum==checksum);
          bool terminated=false;name.clear();
          for(unsigned i=0;i<parts*13;++i){const auto ch=lfn[i];if(terminated){require(ch==0xffff);continue;}if(ch==0){terminated=true;continue;}require(ch!=0xffff);name+=ch;}
          name_valid(name);require(name.size()>(parts-1)*13);parts=0;
        }
        insert(name);if(CompareStringOrdinal(name.data(),static_cast<int>(name.size()),alias.data(),static_cast<int>(alias.size()),TRUE)!=CSTR_EQUAL)insert(alias);
        std::pmr::wstring relative(path,&memory);
        if(!path.empty())relative+=L'/';
        relative+=name;
        require(relative.size()<=1024&&nodes.size()<4096&&path_budget+relative.size()*2<=8U*1024*1024);path_budget+=relative.size()*2;
        const bool is_dir=(attr&16U)!=0;
        auto& node=nodes.emplace_back(relative,is_dir,length,memory);
        if(is_dir){require(length==0&&cluster>=2);directory(cluster,path.empty()?0:first,relative,depth+1);}
        else {
          if(!length)require(cluster==0);
          else {std::pmr::vector<std::uint32_t> allocated(0, &memory);
            chain(cluster, allocated);
            require(allocated.size()==(static_cast<std::uint64_t>(length)+cluster_bytes-1)/cluster_bytes);
            std::uint64_t remaining=length;for(auto f:allocated){const auto n=(std::min)(remaining,cluster_bytes);node.ranges.push_back({offset(f),n});remaining-=n;}}
        }
      }
    }
    require(!parts&&!pending&&(path.empty()||ordinal>=2));
  }

  void inspect(std::uint32_t sector_size) {
    check_progress();
    geometry(sector_size);
    directory(read(44), 0, {}, 0);
    for(std::uint32_t c=2;c<count+2;++c) {
      if(c%4096==0) check_progress();
      require((fat(c)!=0)==(claimed[c]!=0));
    }
    check_progress();
  }
};
}

bool visit_fat32_snapshot(std::span<const std::byte> bytes, std::uint32_t sector_size,
    std::pmr::memory_resource& resource, Fat32SnapshotVisitor visit, void* context,
    Fat32SnapshotCheckpoint checkpoint) noexcept {
  if (!visit) return false;
  try {
    Parser parser(bytes, resource, checkpoint, context);
    parser.inspect(sector_size);
    for (const auto& node : parser.nodes) {
      parser.check_progress();
      if (!visit(context, {node.path, node.directory, node.length, node.ranges})) return false;
    }
    parser.check_progress();
    return true;
  } catch (...) {
    return false;
  }
}

Result<std::vector<Fat32SnapshotNode>> inspect_fat32_snapshot(
    std::span<const std::byte> bytes, std::uint32_t sector_size) {
  std::vector<Fat32SnapshotNode> nodes;
  const auto append = [](void* context, const Fat32SnapshotNodeView& view) {
    static_cast<std::vector<Fat32SnapshotNode>*>(context)->push_back({
        std::wstring(view.path), view.directory, view.length,
        {view.ranges.begin(), view.ranges.end()}});
    return true;
  };
  if (visit_fat32_snapshot(bytes, sector_size, *std::pmr::new_delete_resource(), append, &nodes)) {
    return Result<std::vector<Fat32SnapshotNode>>::success(std::move(nodes));
  }
  return Result<std::vector<Fat32SnapshotNode>>::failure({ErrorCode::invalid_data,
      ERROR_INVALID_DATA,L"FAT32 snapshot",L"FAT32コピーを検証できません。 / FAT32 snapshot validation failed."});
}
}
