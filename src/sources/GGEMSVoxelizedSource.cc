// *****************************************************************************
// * This file is part of GGEMS.                                               *
// *                                                                           *
// * SPDX-License-Identifier: GPL-3.0-or-later                                 *
// * Copyright (C) 2017-2026 CHRU de Brest, Université de Bretagne Occidentale,*
// * Inserm.                                                                   *
// *                                                                           *
// * GGEMS is free software: you can redistribute it and/or modify             *
// * it under the terms of the GNU General Public License as published by      *
// * the Free Software Foundation, either version 3 of the License, or         *
// * (at your option) any later version.                                       *
// *                                                                           *
// * GGEMS is distributed in the hope that it will be useful,                  *
// * but WITHOUT ANY WARRANTY; without even the implied warranty of            *
// * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the              *
// * GNU General Public License for more details.                              *
// *                                                                           *
// * You should have received a copy of the GNU General Public License         *
// * along with GGEMS. If not, see <https://www.gnu.org/licenses/>.            *
// *****************************************************************************

/*!
 * \file
 * \brief Prepares voxel emission probabilities and integrated activity.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include "GGEMS/sources/detail/GGEMSVoxelizedSource.hh"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/io/detail/GGEMSMetaImage.hh"
#include "GGEMS/units/GGEMSActivityUnits.hh"
#include "GGEMS/units/GGEMSUnitConversion.hh"

namespace ggems::core::sources {
namespace {

/*!
 * \brief Pairs underfull and overfull columns in a Walker alias table.
 *
 * The common voxel volume cancels in the normalized probabilities. Each
 * active cell owns one column before redistribution. Both indices refer
 * directly to the image, so selection requires only one random table read.
 *
 * \param[in] samples Finite nonnegative X-fastest input samples.
 * \param[in] active Number of positive samples.
 * \param[in] total Positive unrounded sum of all samples.
 * \return Columns with 32-bit conditional tickets and original indices.
 * \throws GGEMSRecoverable If a positive cell has no reachable ticket or
 * the working arrays exceed the host allocation limit.
 */
[[nodiscard]] auto BuildAliasTable(std::span<float const> samples,
                                   std::size_t active, long double total)
  -> std::vector<GGEMSVoxelAlias> {
  std::vector<GGEMSVoxelAlias> aliases;
  std::vector<long double> quotas;
  std::vector<std::uint32_t> pending;
  if (active >
      std::min({aliases.max_size(), quotas.max_size(), pending.max_size()})) {
    throw GGEMSRecoverable(
      "The voxel alias table exceeds the host size limit.");
  }

  aliases.reserve(active);
  quotas.reserve(active);
  pending.resize(active);

  // The two stacks grow from opposite ends of one array of column indices.
  std::size_t small{0U};
  std::size_t large{active};
  constexpr long double tickets{0x1p32L};
  for (std::size_t index = 0U; index < samples.size(); ++index) {
    if (samples[index] == 0.0F) {
      continue;
    }

    auto const quota = static_cast<long double>(samples[index]) *
                       static_cast<long double>(active) / total;
    if (quota * tickets < 0.5L) {
      throw GGEMSRecoverable(std::format(
        "Positive voxel {} has no reachable 32-bit alias ticket.", index));
    }

    auto const column = static_cast<std::uint32_t>(aliases.size());
    auto const flat = static_cast<std::uint32_t>(index);
    aliases.push_back({.flat = flat, .alternate = flat, .threshold = 0U});
    quotas.push_back(quota);
    if (quota < 1.0L) {
      pending[small++] = column;
    } else {
      pending[--large] = column;
    }
  }

  // A full column (including a quota rounded up to 2^32 tickets) retains
  // its original index on either outcome of the comparison.
  while (small > 0U && large < active) {
    auto const low = pending[--small];
    auto const high = pending[large];
    auto const threshold = std::round(quotas[low] * tickets);
    if (threshold < tickets) {
      aliases[low].threshold = static_cast<std::uint32_t>(threshold);
      aliases[low].alternate = aliases[high].flat;
    }

    quotas[high] -= 1.0L - quotas[low];
    if (quotas[high] < 1.0L) {
      ++large;
      pending[small++] = high;
    }
  }
  return aliases;
}

} // namespace

// =============================================================================
// =============================================================================

auto LoadVoxelizedSource(std::filesystem::path const &image_file,
                         std::string_view unit)
  -> std::shared_ptr<GGEMSVoxelizedSource const> {
  if (unit != "Relative" && unit != "Bq/voxel" && unit != "Bq/mL") {
    throw GGEMSRecoverable(
      "Voxelized source unit must be Bq/voxel, Bq/mL or Relative.");
  }

  std::vector<float> samples;
  // Both X-fastest indices and the active count must fit in uint32.
  auto const grid = io::detail::ReadMetaImage(
    image_file, samples, std::numeric_limits<std::uint32_t>::max());
  std::size_t active{0U};
  long double total{0.0L};
  long double correction{0.0L};
  for (std::size_t index = 0U; index < samples.size(); ++index) {
    auto const value = samples[index];
    if (!std::isfinite(value) || value < 0.0F) {
      throw GGEMSRecoverable(
        std::format("{}: voxel {} must be finite and nonnegative.",
                    image_file.string(), index));
    }
    if (value > 0.0F) {
      ++active;
      auto const adjusted = static_cast<long double>(value) - correction;
      auto const next = total + adjusted;
      correction = (next - total) - adjusted;
      total = next;
    }
  }
  if (active == 0U) {
    throw GGEMSRecoverable(
      "A voxelized source requires at least one positive sample.");
  }

  auto source = std::make_shared<GGEMSVoxelizedSource>();
  std::ranges::transform(grid.dimensions, source->dimensions.begin(),
                         [](std::size_t count) -> std::uint32_t {
                           return static_cast<std::uint32_t>(count);
                         });
  source->spacing = grid.spacing;
  source->size = grid.size;
  source->unit = unit;
  if (unit != "Relative") {
    long double activity_value = total;
    std::string_view activity_unit{"Bq"};
    if (unit == "Bq/mL") {
      long double volume_mm3{1.0L};
      for (auto const width : grid.spacing) {
        volume_mm3 *= *units::ConvertTo(width, "mm");
      }
      // 1 Bq/mL is 1 mBq/mm³. A round trip through Bq can shift halfway values.
      activity_value = total * volume_mm3;
      activity_unit = "mBq";
    }
    auto const activity =
      units::MakeQuantity<units::Activity>(activity_value, activity_unit);
    if (!activity) {
      throw GGEMSRecoverable("Integrated voxel activity is out of range.");
    }
    source->activity = *activity;
  }

  source->aliases = BuildAliasTable(samples, active, total);
  return source;
}

} // namespace ggems::core::sources
