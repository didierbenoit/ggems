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
 * \brief Creates scalar MHD/RAW emission images without material inputs.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <random>
#include <span>
#include <string_view>
#include <system_error>

#include <gtest/gtest.h>

namespace ggems::test {

/*! \brief Owns an external little-endian float image for source tests. */
class GGEMSVoxelizedSourceFixture {
public:
  /*! \brief Two active cells at X-fastest indices 1 and 4. */
  static constexpr std::array<float, 8> k_samples{0, 10, 0, 0, 30, 0, 0, 0};

  /*!
   * \brief Writes one MHD header and its relative RAW payload.
   * \param[in] dimensions Local X, Y, Z cell counts.
   * \param[in] spacing MHD spacing in millimeters.
   * \param[in] samples Intensities in X-fastest order.
   */
  explicit GGEMSVoxelizedSourceFixture(
    std::array<std::size_t, 3> dimensions = {2U, 2U, 2U},
    std::string_view spacing = "2 5 10",
    std::span<float const> samples = k_samples)
      : root_(std::filesystem::path{::testing::TempDir()} /
              std::format(
                "ggems_emission_{}_{}",
                std::chrono::steady_clock::now().time_since_epoch().count(),
                std::random_device{}())) {
    std::filesystem::create_directory(root_);
    std::ofstream metadata;
    metadata.exceptions(std::ios::failbit | std::ios::badbit);
    metadata.open(GetHeaderPath(), std::ios::binary);
    auto const &[nx, ny, nz] = dimensions;
    metadata
      << "ObjectType = Image\nNDims = 3\nBinaryData = True\n"
         "BinaryDataByteOrderMSB = False\nCompressedData = False\n"
      << std::format("DimSize = {} {} {}\n", nx, ny, nz)
      << "ElementSpacing = " << spacing
      << "\nElementType = MET_FLOAT\nElementDataFile = emission map.raw\n";
    metadata.close();

    std::ofstream raw;
    raw.exceptions(std::ios::failbit | std::ios::badbit);
    raw.open(GetRawPath(), std::ios::binary);
    for (float sample : samples) {
      auto const bits = std::bit_cast<std::uint32_t>(sample);
      for (unsigned shift = 0; shift < 32; shift += 8) {
        raw.put(static_cast<char>((bits >> shift) & 0xFFU));
      }
    }
    raw.close();
  }

  /*! \brief Removes the files owned by this fixture. */
  ~GGEMSVoxelizedSourceFixture() {
    std::error_code ignored;
    std::filesystem::remove_all(root_, ignored);
  }

  /*! \brief Keeps the temporary directory under a single owner. */
  GGEMSVoxelizedSourceFixture(GGEMSVoxelizedSourceFixture const &) = delete;

  /*! \brief Prevents replacement of a live directory owner. */
  auto operator=(GGEMSVoxelizedSourceFixture const &)
    -> GGEMSVoxelizedSourceFixture & = delete;

  /*! \brief Keeps the directory path valid until destruction. */
  GGEMSVoxelizedSourceFixture(GGEMSVoxelizedSourceFixture &&) = delete;

  /*! \brief Prevents transfers of cleanup responsibility. */
  auto operator=(GGEMSVoxelizedSourceFixture &&)
    -> GGEMSVoxelizedSourceFixture & = delete;

  /*! \brief Locates the MHD header for import. */
  [[nodiscard]] auto GetHeaderPath() const -> std::filesystem::path {
    return root_ / "emission.mhd";
  }

  /*! \brief Locates the RAW payload for size and lifetime checks. */
  [[nodiscard]] auto GetRawPath() const -> std::filesystem::path {
    return root_ / "emission map.raw";
  }

private:
  /*! \brief Unique directory below the configured test temp root. */
  std::filesystem::path root_;
};

} // namespace ggems::test
