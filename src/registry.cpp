#include "memviz/registry.hpp"
#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <new>

namespace memviz{
    namespace{
        constexpr unsigned kCapacityBits = 16;
        constexpr std::size_t kCapacity = std::size_t{1};
        constexpr std::size_t kMask = kCapacity - 1;
        constexpr std::size_t kMaxLive = kCapacity / 4 * 3;

        struct Entry{
            const void* ptr;
            std::size_t size;
            std::uint64_t sequence;
        };

        struct Registry {
            std::mutex mutex;
            Entry table[kCapacity];
            std::size_t live_allocations;
            std::size_t live_bytes;
            std::size_t peak_bytes;
            std::uint64_t total_allocations;
            std::uint64_t total_frees;
            std::uint64_t dropped;
            std::uint64_t next_sequence;
        };

        Registry g_registry{};

        thread_local bool t1_paused = false;

        // fibonacci hashing
        std::size_t slot_for(const void* p) noexcept {
            auto x = static_cast<u_int64_t>(reinterpret_cast<std::uintptr_t>(p));
            x >>= 4;
            return static_cast<std::size_t>((x*0x9E3779B97F4A7C15ull) >> (64 - kCapacityBits));
        }

        std::size_t find_slot(const void* p) noexcept {
            std::size_t i = slot_for(p);
            while(g_registry.table[i].ptr != nullptr){
                if(g_registry.table[i].ptr == p) return i;
                i = (i + 1) & kMask;
            }
            return kCapacity;
        }

        void erase_slot(std::size_t i) noexcept {
            Entry* t = g_registry.table;
            std::size_t j = i;
            for(;;){
                j = (j + 1) & kMask;
                if(t[j].ptr == nullptr) break;
                const std::size_t ideal = slot_for(t[j].ptr);

                const bool stays = (i <= j) ? (i < ideal && ideal <= j) : (i < ideal ||ideal <= j);
                if(stays) continue;
                t[i] = t[j];
                i = j;
            }
            t[i] = Entry{nullptr , 0 , 0};
        }

        void record_allocation(void* p, std::size_t n) noexcept {
            if(t1_paused) return;
            std::lock_guard<std::mutex> lock(g_registry.mutex);
            Registry& r = g_registry;
            if(r.live_allocations >= kMaxLive){
                ++r.dropped;
                return;
            }
            std::size_t i = slot_for(p);
            while(r.table[i].ptr != nullptr) i = (i + 1) & kMask;
            r.table[i] = Entry{p, n, ++r.next_sequence};
            ++r.live_allocations;
            r.live_bytes += n;
            ++r.total_allocations;
            r.peak_bytes = std::max(r.peak_bytes, r.live_bytes);
        }

        void record_free(void* p) noexcept {
            std::lock_guard<std::mutex> lock(g_registry.mutex);
            Registry& r = g_registry;
            const std::size_t i = find_slot(p);
            if(i == kCapacity) return;
            r.live_bytes -= r.table[i].size;
            --r.live_allocations;
            ++r.total_frees;
            erase_slot(i);
        }

        void* allocate(std::size_t n){
            for(;;){
                if(void* p = std::malloc(n != 0 ? n : 1)){
                    record_allocation(p , n);
                    return p;
                }
                if(std::new_handler h = std::get_new_handler()){
                    h();
                }
                else{
                    throw std::bad_alloc();
                }
            }
        }

        void deallocate(void* p) noexcept {
            if(p == nullptr) return;
            record_free(p);
            std::free(p);
        }
    }

    PauseTracking::PauseTracking() noexcept : previous_(t1_paused){ t1_paused = true; }
    PauseTracking::~PauseTracking(){ t1_paused = previous_; }

    Stats stats() noexcept {
        std::lock_guard<std::mutex> lock(g_registry.mutex);
        const Registry& r = g_registry;
        return Stats{r.live_allocations, r.live_bytes, r.peak_bytes,
        r.total_allocations , r.total_frees, r.dropped};
    }

    std::vector<Allocation> live_allocations(){
        PauseTracking pause;
        std::vector<Allocation> out;
        out.reserve(stats().live_allocation + 16);
        {
            std::lock_guard<std::mutex> lock(g_registry.mutex);
            for(const Entry& e : g_registry.table){
                if(e.ptr != nullptr && out.size() < out.capacity()){
                    out.push_back(Allocation{e.ptr, e.size, e.sequence});
                }
            }
        }

        std::sort(out.begin(), out.end(), [](const Allocation& a, const Allocation& b){
            return a.address < b.address; });
        return out;
    }

    std::optional<Allocation> find_containing(const void* p) noexcept {
        const auto addr = reinterpret_cast<std::uintptr_t>(p);
        std::lock_guard<std::mutex> lock(g_registry.mutex);
        for(const Entry& e : g_registry.table){
            if(e.ptr == nullptr) continue;
            const auto base = reinterpret_cast<std::uintptr_t>(e.ptr);
            if(addr >= base && addr < base + e.size) return Allocation{e.ptr, e.size, e.sequence};
        }
        return std::nullopt;

    }

}

void* operator new(std::size_t n) { return memviz::allocate(n); }
void* operator new[](std::size_t n) { return memviz::allocate(n); }
void operator delete(void* p) noexcept { memviz::deallocate(p); }
void operator delete[](void* p) noexcept { memviz::deallocate(p); }
void operator delete(void* p, std::size_t) noexcept { memviz::deallocate(p); }
void operator delete[](void* p, std::size_t) noexcept { memviz::deallocate(p); }