#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
// Dedicated process only. Count requested C++ allocation bytes, including
// aligned/array/nothrow variants; exclude malloc bookkeeping and C allocations.
namespace {
struct Header {void* base;std::size_t bytes;bool tracked;};
constinit std::atomic<bool> enabled{};
constinit std::atomic<std::uint64_t> live{},peak{},allocations{};
void* allocate(std::size_t size,std::size_t alignment) {
    if(size>std::numeric_limits<std::size_t>::max()-alignment-sizeof(Header))throw std::bad_alloc();
    void* base=std::malloc(size+alignment+sizeof(Header));if(!base)throw std::bad_alloc();
    auto address=(reinterpret_cast<std::uintptr_t>(base)+sizeof(Header)+alignment-1)&~(alignment-1);
    auto* header=reinterpret_cast<Header*>(address)-1;
    *header={base,size,enabled.load()};
    if(header->tracked) {++allocations;auto current=live.fetch_add(size)+size;auto seen=peak.load();while(seen<current && !peak.compare_exchange_weak(seen,current)){} }
    return reinterpret_cast<void*>(address);
}
void release(void* ptr) noexcept {
    if(!ptr)return;auto* h=reinterpret_cast<Header*>(ptr)-1;
    if(h->tracked)live.fetch_sub(h->bytes);std::free(h->base);
}
}
void* operator new(std::size_t n){return allocate(n,alignof(std::max_align_t));}
void* operator new[](std::size_t n){return ::operator new(n);}
void* operator new(std::size_t n,std::align_val_t a){return allocate(n,static_cast<std::size_t>(a));}
void* operator new[](std::size_t n,std::align_val_t a){return ::operator new(n,a);}
void operator delete(void* p)noexcept{release(p);}
void operator delete[](void* p)noexcept{release(p);}
void operator delete(void* p,std::size_t)noexcept{release(p);}
void operator delete[](void* p,std::size_t)noexcept{release(p);}
void operator delete(void* p,std::align_val_t)noexcept{release(p);}
void operator delete[](void* p,std::align_val_t)noexcept{release(p);}
void operator delete(void* p,std::size_t,std::align_val_t)noexcept{release(p);}
void operator delete[](void* p,std::size_t,std::align_val_t)noexcept{release(p);}
void* operator new(std::size_t n,const std::nothrow_t&)noexcept{try{return ::operator new(n);}catch(...){return nullptr;}}
void* operator new[](std::size_t n,const std::nothrow_t&)noexcept{try{return ::operator new[](n);}catch(...){return nullptr;}}
void* operator new(std::size_t n,std::align_val_t a,const std::nothrow_t&)noexcept{try{return ::operator new(n,a);}catch(...){return nullptr;}}
void* operator new[](std::size_t n,std::align_val_t a,const std::nothrow_t&)noexcept{try{return ::operator new[](n,a);}catch(...){return nullptr;}}
void operator delete(void* p,const std::nothrow_t&)noexcept{release(p);}
void operator delete[](void* p,const std::nothrow_t&)noexcept{release(p);}
void operator delete(void* p,std::align_val_t,const std::nothrow_t&)noexcept{release(p);}
void operator delete[](void* p,std::align_val_t,const std::nothrow_t&)noexcept{release(p);}
extern "C" void restart_peak_begin(){live=0;peak=0;allocations=0;enabled=true;}
extern "C" void restart_peak_end(std::uint64_t* out){enabled=false;out[0]=peak;out[1]=live;out[2]=allocations;}
extern "C" int restart_peak_selftest(){
    restart_peak_begin();void* first=::operator new(137);void* second=::operator new(257,std::align_val_t{64});
    std::uint64_t out[3];restart_peak_end(out);bool okay=out[0]==394 && out[1]==394 && out[2]==2 && reinterpret_cast<std::uintptr_t>(second)%64==0;
    ::operator delete(first);::operator delete(second,std::align_val_t{64});return okay && live==0;
}
