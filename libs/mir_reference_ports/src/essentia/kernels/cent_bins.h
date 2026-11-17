// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "essentiamath.h"
#include <cstdint>

namespace mir_essentia_native::standard {
inline int frequencyCentBin(Real frequency, Real binsInOctave, Real reference, const char* diagnostic) {
  return checkedIntIndex(std::floor(binsInOctave * mir_essentia_native::log2(frequency) + reference), diagnostic);
}

// Clip the neighborhood in wide integer arithmetic before narrowing.
inline std::pair<int,int> centBinInterval(int center, int radius, int bins) {
  const auto lower = std::max<std::int64_t>(0, std::int64_t(center) - radius);
  const auto upper = std::min<std::int64_t>(bins - 1, std::int64_t(center) + radius);
  return {static_cast<int>(lower), static_cast<int>(upper)};
}

inline Real centBinWeight(std::size_t distance, int radius) {
  return std::pow(std::cos((Real(distance) / radius) * M_PI / 2), 2);
}
}
