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
 * \brief Defines immutable voxel emission maps and their OpenCL records.
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "GGEMS/units/GGEMSActivityUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"

namespace ggems::core::sources {

/*! \brief One equiprobable alias column with X-fastest voxel indices. */
struct GGEMSVoxelAlias {
  /*! \brief Original flat index for a random word below the threshold. */
  std::uint32_t flat;

  /*! \brief Other flat index, equal to flat for a full column. */
  std::uint32_t alternate;

  /*! \brief Exclusive upper bound on the independent 32-bit ticket. */
  std::uint32_t threshold;
};

/*! \brief Immutable OpenCL grid descriptor indexed by source slot. */
struct GGEMSVoxelSourceGrid {
  /*! \brief Cell counts in X, Y, Z order. */
  std::array<std::uint32_t, 3> dimensions;

  /*! \brief Local cell widths in picometers. */
  std::array<float, 3> spacing_pm;

  /*! \brief First column in the workload's alias buffer, in entries. */
  std::uint32_t offset;

  /*! \brief Number of active cells and equiprobable columns. */
  std::uint32_t count;

  /*! \brief Remainder of 2^32 divided by count for unbiased column draws. */
  std::uint32_t rejection;
};

/*! \brief Host emission data shared across poses and source snapshots. */
struct GGEMSVoxelizedSource {
  /*! \brief Cell counts in X, Y, Z order. */
  std::array<std::uint32_t, 3> dimensions;

  /*! \brief Local cell widths. */
  std::array<units::Length, 3> spacing;

  /*! \brief Full widths of the centered grid envelope. */
  std::array<units::Length, 3> size;

  /*! \brief Stored sample unit, Bq/voxel, Bq/mL or Relative. */
  std::string unit;

  /*! \brief Integrated parent activity for absolute maps only. */
  std::optional<units::Activity> activity;

  /*! \brief One device-ready column per positive input sample. */
  std::vector<GGEMSVoxelAlias> aliases;
};

/*!
 * \brief Prepares the spatial distribution of one scalar emission image.
 * \param[in] image_file MHD header referencing a little-endian MET_FLOAT RAW.
 * \param[in] unit Stored sample unit, Bq/voxel, Bq/mL or Relative.
 * \return Immutable grid and alias table independent of source pose.
 * \throws GGEMSRecoverable If the image, unit or distribution is invalid or
 * unrepresentable.
 */
[[nodiscard]] auto LoadVoxelizedSource(std::filesystem::path const &image_file,
                                       std::string_view unit)
  -> std::shared_ptr<GGEMSVoxelizedSource const>;

} // namespace ggems::core::sources
