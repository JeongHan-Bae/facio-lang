#pragma once

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <new>

namespace subleq::runtime {

// One fixed CPU allocation. The caller owns the backing array and must outlive
// every runtime_arr using this resource.
class CpuStorageResource final : public std::pmr::memory_resource {
public:
    CpuStorageResource(std::uint32_t* storage, std::size_t capacity_cells) noexcept
        : storage_(storage), capacity_cells_(capacity_cells) {}

    [[nodiscard]] const std::uint32_t* data() const noexcept { return storage_; }
    [[nodiscard]] std::size_t capacity_cells() const noexcept { return capacity_cells_; }
    [[nodiscard]] std::size_t allocations() const noexcept { return allocations_; }
    [[nodiscard]] std::size_t deallocations() const noexcept { return deallocations_; }
    [[nodiscard]] bool occupied() const noexcept { return occupied_; }

private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        if (occupied_ || storage_ == nullptr || bytes == 0 || alignment == 0 ||
            capacity_cells_ > static_cast<std::size_t>(-1) / sizeof(std::uint32_t) ||
            bytes > capacity_cells_ * sizeof(std::uint32_t) ||
            alignment > alignof(std::uint32_t) ||
            reinterpret_cast<std::uintptr_t>(storage_) % alignment != 0)
            throw std::bad_alloc{};
        occupied_ = true;
        ++allocations_;
        return storage_;
    }

    void do_deallocate(void* pointer, std::size_t, std::size_t) override {
        if (pointer == storage_ && occupied_) {
            occupied_ = false;
            ++deallocations_;
        }
    }

    [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this == &other;
    }

    std::uint32_t* storage_;
    std::size_t capacity_cells_;
    std::size_t allocations_ = 0;
    std::size_t deallocations_ = 0;
    bool occupied_ = false;
};

} // namespace subleq::runtime
