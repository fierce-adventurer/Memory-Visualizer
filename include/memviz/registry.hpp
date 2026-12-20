#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace memviz{


struct Allocation {
    const void* address;
    std::size_t size;
    std::uint64_t sequence;
};

struct Stats {
    std::size_t live_allocation;
    std::size_t live_bytes;
    std::size_t peak_bytes;
    std::uint64_t total_allocations;
    std::uint64_t total_frees;
    std::uint64_t dropped;
};

class PauseTracking {
    public:
        PauseTracking() noexcept;
        ~PauseTracking();
        PauseTracking(const PauseTracking&) = delete;
        PauseTracking& operator = (const PauseTracking&) = delete;

    private:
        bool previous_;
};

Stats stats() noexcept;

std::vector<Allocation> live_allocations();

std::optional<Allocation> find_containing(const void* p) noexcept;
}