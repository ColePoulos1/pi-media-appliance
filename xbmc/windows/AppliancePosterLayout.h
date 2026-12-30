/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <algorithm>

namespace KODI::APPLIANCE
{
// Measure width in the same units as height before converting to skin coordinates.
struct PosterLayout
{
  static constexpr int MORE_SIZE = 56;

  int columns;
  int previewColumns;
  int pitchX;
  int pitchY;
  int posterWidth;
  int posterHeight;
  int headerHeight;
  int left;
  int moreLeft;

  static PosterLayout Calculate(int width, int height, bool home)
  {
    constexpr int MIN_HEIGHT = 240;
    constexpr int MIN_GAP = 10; // Includes the six-unit progress strip.
    const int header = home ? 34 : 0;
    // Reserve the next row's heading and at least one fifth of its poster.
    const int available = height - header;
    const int rows = std::max(1, (available - MIN_HEIGHT / 5) / (MIN_HEIGHT + header + MIN_GAP));
    const int gap = home ? 16 : 28;
    // Aim for half a poster. If the last whole row would barely fit, grow the
    // artwork with the extra space, keeping its 2:3 shape and the gap bounded.
    const int artwork = available - rows * (header + gap);
    const int scale = std::max(MIN_HEIGHT / 3, 2 * artwork / (3 * (2 * rows + 1)));
    const int posterWidth = 2 * scale;
    const int posterHeight = 3 * scale;
    const int pitchY = std::clamp((available - posterHeight / 2) / rows,
                                  posterHeight + header + MIN_GAP, posterHeight + header + gap);

    const int columns = std::max(1, (width + MIN_GAP) / (posterWidth + MIN_GAP));
    // On wider shelves the small overflow button can fit after a full set of
    // posters. Otherwise center it in the last slot, outside the focusable list.
    const bool extra = home && columns * (posterWidth + MIN_GAP) + MORE_SIZE <= width;
    const int preview = extra ? columns : std::max(1, columns - 1);
    const int spacing = extra ? (width - MORE_SIZE) / columns - posterWidth
                              : (width - columns * posterWidth) / std::max(1, columns - 1);
    const int pitchX = posterWidth + std::clamp(spacing, MIN_GAP, 22);
    const int moreLeft = preview * pitchX + (extra ? 0 : (posterWidth - MORE_SIZE) / 2);
    const int used = extra ? moreLeft + MORE_SIZE : (columns - 1) * pitchX + posterWidth;
    return {columns, preview, pitchX, pitchY, posterWidth, posterHeight, header,
            (width - used) / 2, moreLeft};
  }
};
} // namespace KODI::APPLIANCE
