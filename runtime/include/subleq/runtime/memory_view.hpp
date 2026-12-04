#pragma once

#include <subleq/machine.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace subleq::runtime {

// Read-only signed observation of the uint32_t CPU words. It never owns or
// allocates Guest Memory; copy() is only for diagnostics and test snapshots.
class MemoryView final {
public:
    MemoryView(const std::uint32_t* words, std::size_t count) noexcept
        : words_(words), count_(count) {}

    [[nodiscard]] std::size_t size() const noexcept { return count_; }
    [[nodiscard]] Cell operator[](std::size_t index) const noexcept {
        return std::bit_cast<Cell>(words_[index]);
    }
    [[nodiscard]] std::vector<Cell> copy() const {
        std::vector<Cell> result;
        result.reserve(count_);
        for (std::size_t index = 0; index < count_; ++index)
            result.push_back((*this)[index]);
        return result;
    }

    [[nodiscard]] bool operator==(MemoryView other) const noexcept {
        if (count_ != other.count_) return false;
        for (std::size_t index = 0; index < count_; ++index)
            if (words_[index] != other.words_[index]) return false;
        return true;
    }
    [[nodiscard]] bool operator==(const std::vector<Cell>& other) const noexcept {
        if (count_ != other.size()) return false;
        for (std::size_t index = 0; index < count_; ++index)
            if ((*this)[index] != other[index]) return false;
        return true;
    }

private:
    const std::uint32_t* words_;
    std::size_t count_;
};

} // namespace subleq::runtime
