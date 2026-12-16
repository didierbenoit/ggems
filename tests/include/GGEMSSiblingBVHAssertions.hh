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
 * \brief Checks the packed sibling tree at the direct traversal threshold.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

#include <gtest/gtest.h>

#include "GGEMS/geometry/GGEMSAnalyticOccurrenceRecord.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"

namespace ggems::test {

/*!
 * \brief Checks direct traversal or the two leaves of a five-placement tree.
 * \param[in] world Admitted scene with a descriptor prefix.
 * \param[in] first_id Physical ID of the first sibling, including grids.
 * \param[in] expected Sorted eligible IDs, or an empty list for direct search.
 */
inline auto ExpectSiblingIDs(geometry::GGEMSWorld const &world,
                             std::uint32_t first_id,
                             std::initializer_list<std::uint32_t> expected)
  -> void {
  using geometry::GGEMSAnalyticBVHNode;
  using geometry::GGEMSAnalyticOccurrenceRecord;
  ASSERT_NO_THROW(world.Validate());
  auto const links = world.BuildOccurrenceRecords();
  auto const meshes =
    std::ranges::count(links, geometry::GGEMSOccurrenceFamily::Mesh,
                       &GGEMSAnalyticOccurrenceRecord::family);
  std::vector<std::uint32_t> const materials(static_cast<std::size_t>(meshes),
                                             1U);
  auto const bytes = world.BuildAnalyticAuxiliaryBuffer(materials);
  ASSERT_GE(bytes.size(), links.size() * sizeof(links.front()));
  ASSERT_EQ(std::memcmp(bytes.data(), links.data(),
                        links.size() * sizeof(links.front())),
            0);
  auto const offset = links.at(first_id - 1U).sibling_bvh_offset;
  if (expected.size() == 0U) {
    EXPECT_EQ(offset, 0U);
    return;
  }

  ASSERT_NE(offset, 0U);
  GGEMSAnalyticBVHNode root{};
  ASSERT_LE(offset + sizeof(root), bytes.size());
  std::memcpy(&root, bytes.data() + offset, sizeof(root));
  ASSERT_EQ(root.count, 0U);
  std::array<GGEMSAnalyticBVHNode, 2> leaves{};
  ASSERT_LE(root.first_offset + sizeof(leaves), bytes.size());
  std::memcpy(leaves.data(), bytes.data() + root.first_offset, sizeof(leaves));
  for (std::size_t axis = 0; axis < root.minimum_pm.size(); ++axis) {
    EXPECT_EQ(root.minimum_pm[axis],
              std::min(leaves[0].minimum_pm[axis], leaves[1].minimum_pm[axis]));
    EXPECT_EQ(root.maximum_pm[axis],
              std::max(leaves[0].maximum_pm[axis], leaves[1].maximum_pm[axis]));
  }
  std::vector<std::uint32_t> ids;
  for (auto const &leaf : leaves) {
    ASSERT_GE(leaf.count, 1U);
    ASSERT_LE(leaf.count, 4U);
    auto const size = leaf.count * sizeof(std::uint32_t);
    ASSERT_LE(leaf.first_offset + size, bytes.size());
    std::vector<std::uint32_t> group(leaf.count);
    std::memcpy(group.data(), bytes.data() + leaf.first_offset, size);
    EXPECT_TRUE(std::ranges::is_sorted(group));
    ids.append_range(group);
  }
  std::ranges::sort(ids);
  EXPECT_EQ(ids, std::vector<std::uint32_t>(expected));
}

} // namespace ggems::test
