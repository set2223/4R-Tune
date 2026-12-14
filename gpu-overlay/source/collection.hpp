#pragma once

#include <algorithm>

namespace stage1 {

inline constexpr unsigned CollectionColumns = 2, CollectionTiles = 4, CollectionExtras = 3;

constexpr unsigned gridMove(unsigned index, unsigned count, int vertical, int horizontal) {
    if (!count)
        return 0;
    if (vertical < 0 && index >= CollectionColumns)
        index -= CollectionColumns;
    if (vertical > 0 && index / CollectionColumns < (count - 1) / CollectionColumns)
        index = std::min(index + CollectionColumns, count - 1);
    if (horizontal < 0 && index % CollectionColumns)
        --index;
    if (horizontal > 0 && index % CollectionColumns == 0 && index + 1 < count)
        ++index;
    return index;
}

constexpr unsigned gridFirst(unsigned index, unsigned first, unsigned count) {
    if (count <= CollectionTiles)
        return 0;
    const unsigned row = index / CollectionColumns;
    const unsigned lastRow = (count - 1) / CollectionColumns;
    unsigned firstRow = std::min(first / CollectionColumns, lastRow - 1);
    firstRow = std::clamp(firstRow, row ? row - 1 : 0u, row);
    return firstRow * CollectionColumns;
}

} // namespace stage1
