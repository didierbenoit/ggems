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
 * \brief Declares host diagnostics for a validated geometry publication.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace ggems::geometry {

class GGEMSWorld;

namespace detail {

/*!
 * \brief Tests both directions of the compiled physical priority graph.
 * \param[in] world Validated source of physical placements.
 * \param[in] first Zero-based index of one sibling.
 * \param[in] second Zero-based index of the other sibling.
 * \return True when one sibling has priority over the other.
 */
[[nodiscard]] auto OrderedPair(GGEMSWorld const &world, std::size_t first,
                               std::size_t second) -> bool;

/*!
 * \brief Groups potential sibling conflicts for one geometry publication.
 * \param[in] world World with the current poses and component offsets.
 * \pre The current scene passed GGEMSWorld::Validate().
 * \return Bounded Geometry messages for the Run to log after upload.
 */
[[nodiscard]] auto BuildOverlapWarnings(GGEMSWorld const &world)
  -> std::vector<std::string>;

} // namespace detail
} // namespace ggems::geometry
