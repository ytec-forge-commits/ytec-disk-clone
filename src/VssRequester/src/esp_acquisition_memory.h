#pragma once
#ifndef YTEC_VSS_ESP_SOURCE_DIAGNOSTIC
#error Diagnostic target only
#endif
// Diagnostic-only allocation domain. No product authority.
#include <array>
#include <algorithm>
#include <new>
#include <atomic>
#include <memory>
#include <memory_resource>
#include <thread>
#include <limits>
namespace esp_memory {
constexpr std::size_t bootstrap_bytes=65536;
enum class Category:std::size_t {Raw,IO,Bcd,Fat,Ledger,Ntfs,Control,Read,Count};
constexpr auto categories=static_cast<std::size_t>(Category::Count);
enum class Error {limit,allocation,thread,revoked,alignment,overflow,busy};
struct Failure {Error error;};
struct Limits {std::size_t root=272ULL*1024*1024;std::array<std::size_t,categories> child={100ULL<<20,4ULL<<20,96ULL<<20,32ULL<<20,16ULL<<20,4ULL<<20,4ULL<<20,16ULL<<20};};
struct Usage {std::size_t root{},peak{},ordinal{};std::array<std::size_t,categories> live{},peaks{};};

inline std::atomic_bool bootstrap_busy{false};
template<class T>struct BootstrapAllocator {
 using value_type=T;
 std::size_t reserved{};
 explicit BootstrapAllocator(std::size_t r=0):reserved(r){}
 template<class U>BootstrapAllocator(const BootstrapAllocator<U>& a)noexcept:reserved(a.reserved){}
 T* allocate(std::size_t count){
  if(reserved>bootstrap_bytes||count>(bootstrap_bytes-reserved)/sizeof(T))throw Failure{Error::limit};
  bool free=false;if(!bootstrap_busy.compare_exchange_strong(free,true))throw Failure{Error::busy};
  try{return static_cast<T*>(::operator new(count*sizeof(T),std::align_val_t{alignof(T)}));}
  catch(...){bootstrap_busy.store(false);throw Failure{Error::allocation};}
 }
 void deallocate(T* p,std::size_t)noexcept{::operator delete(p,std::align_val_t{alignof(T)});bootstrap_busy.store(false);}
 template<class U>bool operator==(const BootstrapAllocator<U>& a)const noexcept{return reserved==a.reserved;}
};
class Domain final {
 class Resource final:public std::pmr::memory_resource {
  Domain* domain_;Category category_;
  void* do_allocate(std::size_t n,std::size_t a)override{return domain_->allocate(category_,n,a);}
  void do_deallocate(void* p,std::size_t n,std::size_t a)override{domain_->deallocate(category_,p,n,a);}
  bool do_is_equal(const std::pmr::memory_resource& x)const noexcept override{return this==&x;}
 public:Resource(Domain* d,Category c):domain_(d),category_(c){}
 };
 const Limits limits_;std::pmr::memory_resource* const upstream_;
 const std::size_t fail_at_;
 const std::thread::id owner_=std::this_thread::get_id();
 std::atomic_bool revoked_{false};
 std::atomic_bool loan_{false};
 mutable std::atomic_flag lock_=ATOMIC_FLAG_INIT;
 Usage usage_{};
 std::array<Resource,categories> resources_;
 struct Lock {const Domain& d;explicit Lock(const Domain& v):d(v){while(d.lock_.test_and_set(std::memory_order_acquire))std::this_thread::yield();}~Lock(){d.lock_.clear(std::memory_order_release);}};
 [[noreturn]]void fail(Error e){revoke();throw Failure{e};}
 void* allocate(Category c,std::size_t n,std::size_t a){
  check();if(a==0||(a&(a-1))!=0)fail(Error::alignment);
  const auto i=static_cast<std::size_t>(c);
  {
   Lock hold(*this);
   if(n>limits_.child[i]-usage_.live[i]||n>limits_.root-usage_.root)fail(Error::limit);
   if(usage_.ordinal==(std::numeric_limits<std::size_t>::max)())fail(Error::overflow);
   ++usage_.ordinal;usage_.live[i]+=n;usage_.root+=n;
   if(fail_at_!=0&&usage_.ordinal==fail_at_){usage_.live[i]-=n;usage_.root-=n;fail(Error::allocation);}
  }
  void* p{};
  try{p=upstream_->allocate(n,a);}catch(...){Lock hold(*this);usage_.live[i]-=n;usage_.root-=n;fail(Error::allocation);}
  {Lock hold(*this);usage_.peak=(std::max)(usage_.peak,usage_.root);usage_.peaks[i]=(std::max)(usage_.peaks[i],usage_.live[i]);}
  return p;
 }
 void deallocate(Category c,void* p,std::size_t n,std::size_t a)noexcept{
  upstream_->deallocate(p,n,a);
  Lock hold(*this);usage_.root-=n;usage_.live[static_cast<std::size_t>(c)]-=n;
 }
 struct BuildTag {explicit BuildTag()=default;};
public:
 Domain(BuildTag,Limits l,std::pmr::memory_resource* u,std::size_t fault):limits_(l),upstream_(u),fail_at_(fault),
 resources_{Resource(this,Category::Raw),Resource(this,Category::IO),Resource(this,Category::Bcd),Resource(this,Category::Fat),Resource(this,Category::Ledger),Resource(this,Category::Ntfs),Resource(this,Category::Control),Resource(this,Category::Read)}{
  if(!u||l.root<bootstrap_bytes||l.child[6]<bootstrap_bytes)throw Failure{Error::limit};
  usage_.root=usage_.peak=bootstrap_bytes;usage_.live[6]=usage_.peaks[6]=bootstrap_bytes;
 }
 Domain(const Domain&)=delete;Domain& operator=(const Domain&)=delete;
 static std::shared_ptr<Domain> create(Limits l={},std::pmr::memory_resource* u=std::pmr::new_delete_resource(),std::size_t fault=0,std::size_t reserved=0){
  return std::allocate_shared<Domain>(BootstrapAllocator<Domain>{reserved},BuildTag{},l,u,fault);
 }
 std::pmr::memory_resource* resource(Category c){const auto i=static_cast<std::size_t>(c);if(i>=categories)fail(Error::limit);return &resources_[i];}
 Usage usage()const{Lock hold(*this);return usage_;}
 void claim_read(){check();if(loan_.exchange(true))fail(Error::limit);}
 void release_read()noexcept{loan_.store(false);}
 void revoke()noexcept{revoked_.store(true);}
 bool revoked()const noexcept{return revoked_.load();}
 void check(){if(owner_!=std::this_thread::get_id())fail(Error::thread);if(revoked())fail(Error::revoked);}
};

template<class T>struct ControlAllocator {
 using value_type=T;
 std::shared_ptr<Domain> owner;
 explicit ControlAllocator(std::shared_ptr<Domain> d):owner(std::move(d)){}
 template<class U>ControlAllocator(const ControlAllocator<U>& a)noexcept:owner(a.owner){}
 T* allocate(std::size_t count){
  if(count>(std::numeric_limits<std::size_t>::max)()/sizeof(T)){owner->revoke();throw Failure{Error::overflow};}
  return static_cast<T*>(owner->resource(Category::Control)->allocate(count*sizeof(T),alignof(T)));
 }
 void deallocate(T* p,std::size_t count)noexcept{owner->resource(Category::Control)->deallocate(p,count*sizeof(T),alignof(T));}
 template<class U>bool operator==(const ControlAllocator<U>& a)const noexcept{return owner==a.owner;}
};
template<class T,class... A>std::shared_ptr<T> control(const std::shared_ptr<Domain>& d,A&&... a){
 try{return std::allocate_shared<T>(ControlAllocator<T>{d},std::forward<A>(a)...);}catch(...){d->revoke();throw;}
}
}
