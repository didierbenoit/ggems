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
 * \brief Reads the common MHD header and external scalar payload.
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <ios>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "GGEMS/io/detail/GGEMSMetaImage.hh"
#include "GGEMS/GGEMSException.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"
#include "GGEMS/units/GGEMSUnitConversion.hh"

namespace ggems::io::detail {
namespace {

/*!
 * \brief Reads unique nonempty fields of the supported MHD profile.
 * \param[in] image_file MHD header path.
 * \return Field names and their original trimmed values.
 * \throws core::GGEMSRecoverable If the header is unreadable or malformed.
 */
auto ReadFields(std::filesystem::path const &image_file)
  -> std::map<std::string, std::string, std::less<>> {
  std::ifstream metadata{image_file};

  if (!metadata) {
    throw core::GGEMSRecoverable(
      std::format("Cannot read MHD file '{}'.", image_file.string()));
  }

  std::array<std::string_view, 14> const admitted_fields{
    "ObjectType",
    "NDims",
    "BinaryData",
    "BinaryDataByteOrderMSB",
    "CompressedData",
    "DimSize",
    "ElementSpacing",
    "ElementType",
    "ElementDataFile",
    "TransformMatrix",
    "Offset",
    "Position",
    "ElementNumberOfChannels",
    "HeaderSize",
  };

  std::map<std::string, std::string, std::less<>> fields;
  std::string line;
  std::size_t line_number{};

  while (std::getline(metadata, line)) {
    ++line_number;

    auto const text = Trim(line);

    if (text.empty() || text.starts_with('#')) {
      continue;
    }

    auto const separator = text.find('=');

    if (separator == std::string_view::npos) {
      throw core::GGEMSRecoverable(
        std::format("{}: line {}: expected MHD key = value.",
                    image_file.string(), line_number));
    }

    auto const key = Trim(text.substr(0U, separator));
    auto const value = Trim(text.substr(separator + 1U));

    if (std::ranges::find(admitted_fields, key) == admitted_fields.end()) {
      throw core::GGEMSRecoverable(std::format(
        "{}: unsupported MHD field '{}'.", image_file.string(), key));
    }

    if (value.empty() ||
        !fields.emplace(std::string{key}, std::string{value}).second) {
      throw core::GGEMSRecoverable(std::format(
        "{}: empty or repeated MHD field '{}'.", image_file.string(), key));
    }
  }

  if (metadata.bad()) {
    throw core::GGEMSRecoverable(
      std::format("Failed reading MHD file '{}'.", image_file.string()));
  }

  return fields;
}

// =============================================================================
// =============================================================================

/*!
 * \brief Validates the centered MHD profile before reading samples.
 * \param[in] image_file MHD header path.
 * \param[in] element_type Required scalar encoding.
 * \param[out] grid Dimensions, spacing and full grid size.
 * \return External RAW path resolved against the header directory.
 * \throws core::GGEMSRecoverable If metadata or quantities are invalid.
 */
auto ReadMetadata(std::filesystem::path const &image_file,
                  std::string_view element_type, GGEMSMetaImage &grid)
  -> std::filesystem::path {
  auto const fields = ReadFields(image_file);
  auto required = [&](std::string_view key) -> std::string const & {
    auto const found = fields.find(key);

    if (found == fields.end()) {
      throw core::GGEMSRecoverable(
        std::format("{}: missing MHD field '{}'.", image_file.string(), key));
    }

    return found->second;
  };

  std::array<std::pair<std::string_view, std::string_view>, 6> const profile{
    {
      {"ObjectType", "Image"},
      {"NDims", "3"},
      {"BinaryData", "True"},
      {"BinaryDataByteOrderMSB", "False"},
      {"CompressedData", "False"},
      {"ElementType", element_type},
    },
  };

  for (auto const &[key, value] : profile) {
    if (required(key) != value) {
      throw core::GGEMSRecoverable(std::format(
        "{}: MHD {} must be '{}'.", image_file.string(), key, value));
    }
  }

  if (auto const found = fields.find("TransformMatrix");
      found != fields.end()) {
    auto const matrix =
      ParseValues<double, 9>(found->second, image_file, "TransformMatrix");

    std::array<double, 9> const identity{1, 0, 0, 0, 1, 0, 0, 0, 1};

    if (matrix != identity) {
      throw core::GGEMSRecoverable(
        "GGEMS only admits the identity MHD TransformMatrix.");
    }
  }

  for (auto const *const key : {"Offset", "Position"}) {
    if (auto const found = fields.find(key);
        found != fields.end() &&
        ParseValues<double, 3>(found->second, image_file, key) !=
          std::array<double, 3>{}) {
      throw core::GGEMSRecoverable(
        std::format("GGEMS only admits zero MHD {}.", key));
    }
  }

  for (auto const &[key, value] :
       std::array<std::pair<std::string_view, std::uint32_t>, 2>{
         {{"ElementNumberOfChannels", 1U}, {"HeaderSize", 0U}},
       }) {
    if (auto const found = fields.find(key);
        found != fields.end() &&
        ParseValues<std::uint32_t, 1>(found->second, image_file, key).front() !=
          value) {
      throw core::GGEMSRecoverable(
        std::format("GGEMS requires MHD {} = {}.", key, value));
    }
  }

  auto &[dimensions, spacing, size] = grid;
  dimensions =
    ParseValues<std::size_t, 3>(required("DimSize"), image_file, "DimSize");

  auto const spacing_mm = ParseValues<double, 3>(required("ElementSpacing"),
                                                 image_file, "ElementSpacing");

  for (std::size_t axis = 0U; axis < dimensions.size(); ++axis) {
    auto const count = dimensions[axis];
    auto const converted =
      units::MakeQuantity<units::Length>(spacing_mm[axis], "mm");

    if (count == 0U || !converted || converted->value == 0U ||
        count > std::numeric_limits<std::uint64_t>::max() / converted->value) {
      throw core::GGEMSRecoverable("Grid dimensions, spacing and extents must "
                                   "be positive and representable.");
    }

    spacing[axis] = *converted;
    size[axis] = units::Length{converted->value * count};
  }

  std::filesystem::path const raw_name{required("ElementDataFile")};

  auto const raw_text = raw_name.string();
  if (raw_name.has_root_path() || raw_text == "LOCAL" || raw_text == "LIST" ||
      raw_text.starts_with("LIST ") || raw_text.contains('\0') ||
      raw_text.find_first_of("\t\r\n%*?") != std::string::npos) {
    throw core::GGEMSRecoverable(
      "ElementDataFile must name one relative external RAW file.");
  }

  return image_file.parent_path() / raw_name;
}

} // namespace

// =============================================================================
// =============================================================================

template <typename Scalar>
auto ReadMetaImage(std::filesystem::path const &image_file,
                   std::vector<Scalar> &values, std::size_t max_count)
  -> GGEMSMetaImage {
  constexpr bool is_float = std::is_same_v<Scalar, float>;
  GGEMSMetaImage grid{};
  auto const raw_path =
    ReadMetadata(image_file, is_float ? "MET_FLOAT" : "MET_USHORT", grid);

  auto const limit = std::min(values.max_size(), max_count);
  std::size_t voxel_count{1U};
  for (auto const count : grid.dimensions) {
    if (count > limit / voxel_count) {
      throw core::GGEMSRecoverable(
        "MHD grid exceeds the supported cell count.");
    }
    voxel_count *= count;
  }

  auto const byte_count = voxel_count * sizeof(Scalar);
  std::ifstream raw{raw_path, std::ios::binary | std::ios::ate};

  if (!raw) {
    throw core::GGEMSRecoverable(
      std::format("Cannot read RAW file '{}'.", raw_path.string()));
  }

  auto const file_size = static_cast<std::streamoff>(raw.tellg());
  if (!std::in_range<std::streamsize>(byte_count) ||
      !std::cmp_equal(file_size, byte_count)) {
    throw core::GGEMSRecoverable(std::format(
      "{}: RAW size must be exactly {} bytes.", raw_path.string(), byte_count));
  }

  values.resize(voxel_count);
  raw.seekg(0, std::ios::beg);
  raw.read(reinterpret_cast<char *>(values.data()),
           static_cast<std::streamsize>(byte_count));

  if (!raw) {
    throw core::GGEMSRecoverable(
      std::format("Failed reading RAW file '{}'.", raw_path.string()));
  }

  if constexpr (std::endian::native == std::endian::big) {
    for (auto &value : values) {
      std::ranges::reverse(std::as_writable_bytes(std::span{&value, 1U}));
    }
  }

  return grid;
}

/*!
 * \brief Instantiates the external RAW reader for material labels.
 * \return Centered grid metadata alongside the loaded values.
 */
template auto ReadMetaImage(std::filesystem::path const &,
                            std::vector<std::uint16_t> &, std::size_t)
  -> GGEMSMetaImage;

/*!
 * \brief Instantiates the external RAW reader for emission samples.
 * \return Centered grid metadata alongside the loaded values.
 */
template auto ReadMetaImage(std::filesystem::path const &, std::vector<float> &,
                            std::size_t) -> GGEMSMetaImage;

} // namespace ggems::io::detail
