#pragma once

#include <vector>

#include "Common.h"

namespace repaircore::detail {

/// Morphological opening of a power spectrum (min then max over +-radius bins): removes peaks
/// narrower than 2 * radius + 1 bins (the partials) and keeps the broadband floor.
void spectralFloor(const double* power, int bins, int radius, std::vector<double>& out);

/// Which bins belong to a spectral peak (`peak`, prominence above the floor) and which of those
/// peaks belong to up to two harmonic series (`harmonic`: 2 on a strong partial, 1 on a weak one;
/// the notes being played). Returns true when a series was found; `f0s` receives each series'
/// fundamental.
bool findMusic(const double* power, const std::vector<double>& floor, const StftGrid& grid, std::vector<char>& peak,
               std::vector<char>& harmonic, std::vector<double>* f0s = nullptr);

/// Marks the bins that partials of the notes `f0s` may occupy in a frame, vibrato included
/// (wider for higher harmonics), up to Nyquist.
void markHarmonicBands(const std::vector<double>& f0s, const StftGrid& grid, std::vector<char>& mask);

}  // namespace repaircore::detail
