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
 * \brief Declares the private centered MetaImage import profile.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <format>
#include <limits>
#include <string_view>
#include <system_error>
#include <vector>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"

/*!
 * \namespace ggems::io::detail
 * \brief Shared input checks for centered scalar grids.
 */
namespace ggems::io::detail {

/*! \brief Centered grid geometry in original X, Y, Z order. */
struct GGEMSMetaImage {
  /*! \brief Positive cell counts. */
  std::array<std::size_t, 3> dimensions{};

  /*! \brief Canonical picometer spacing. */
  std::array<units::Length, 3> spacing{};

  /*! \brief Full local widths, including odd picometer values. */
  std::array<units::Length, 3> size{};
};

/*!
 * \brief Reads one uncompressed 3D image with an external little-endian RAW.
 *
 * \tparam Scalar Unsigned 16-bit labels or binary32 scalar values.
 * \param[in] image_file Path to the MHD header.
 * \param[out] values Original samples in X-fastest order.
 * \param[in] max_count Maximum element count supported by the consumer.
 * \return Validated grid dimensions, spacing and full widths.
 * \throws core::GGEMSRecoverable If the header or payload is incompatible.
 */
template <typename Scalar>
[[nodiscard]] auto
ReadMetaImage(std::filesystem::path const &image_file,
              std::vector<Scalar> &values,
              std::size_t max_count = std::numeric_limits<std::size_t>::max())
  -> GGEMSMetaImage;

/*!
 * \brief Removes surrounding ASCII whitespace from one imported field.
 * \param[in] text Borrowed input field.
 * \return Trimmed view into the same input.
 */
inline auto Trim(std::string_view text) noexcept -> std::string_view {
  auto const first = text.find_first_not_of(" \t\r\n\f\v");

  if (first == std::string_view::npos) {
    return {};
  }

  return text.substr(first, text.find_last_not_of(" \t\r\n\f\v") - first + 1U);
}

/*!
 * \brief Parses the exact numeric arity of one admitted metadata field.
 * \tparam Number Integer or floating-point field type.
 * \tparam Count Required number of values.
 * \param[in] text Whitespace-separated numeric values.
 * \param[in] file Diagnostic input path.
 * \param[in] field Diagnostic field name.
 * \return Parsed values without trailing tokens.
 * \throws core::GGEMSRecoverable If a value or the field arity is invalid.
 */
template <typename Number, std::size_t Count>
auto ParseValues(std::string_view text, std::filesystem::path const &file,
                 std::string_view field) -> std::array<Number, Count> {
  std::array<Number, Count> values{};

  for (auto &value : values) {
    text = Trim(text);

    auto const separator = text.find_first_of(" \t\r\n\f\v");
    auto const token = text.substr(0U, separator);

    if (token.empty()) {
      throw core::GGEMSRecoverable(
        std::format("{}: missing value in {}.", file.string(), field));
    }

    auto const *const end = token.data() + token.size();
    auto const parsed = std::from_chars(token.data(), end, value);

    if (parsed.ec != std::errc{} || parsed.ptr != end) {
      throw core::GGEMSRecoverable(
        std::format("{}: invalid {} value '{}'.", file.string(), field, token));
    }

    text = separator == std::string_view::npos ? std::string_view{}
                                               : text.substr(separator);
  }

  if (!Trim(text).empty()) {
    throw core::GGEMSRecoverable(
      std::format("{}: extra values in {}.", file.string(), field));
  }

  return values;
}

} // namespace ggems::io::detail
