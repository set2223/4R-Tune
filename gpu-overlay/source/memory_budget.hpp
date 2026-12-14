#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdlib>

namespace stage1 {

struct AllocationBudget {
    std::size_t limit;
    std::size_t used = 0, peak = 0;
    bool failed = false;

    struct alignas(std::max_align_t) Block { std::size_t bytes; };

    void* allocate(std::size_t bytes) {
        if (bytes > limit - used || sizeof(Block) > limit - used - bytes) {
            failed = true;
            return nullptr;
        }
        const std::size_t total = sizeof(Block) + bytes;
        auto* block = static_cast<Block*>(std::malloc(total));
        if (!block) {
            failed = true;
            return nullptr;
        }
        block->bytes = total;
        used += total;
        peak = std::max(peak, used);
        return block + 1;
    }

    void release(void* ptr) {
        if (ptr) {
            auto* block = static_cast<Block*>(ptr) - 1;
            used -= block->bytes;
            std::free(block);
        }
    }
};

} // namespace stage1
