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
 * \brief Defines flat references for physical occurrences in the scene.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <array>
#include <cstdint>

namespace ggems::geometry {

/*! \brief Selects one of the implemented physical geometry families. */
enum class GGEMSOccurrenceFamily : std::uint32_t {
  Analytic = 0U,  /*!< \brief Evaluated analytical solid. */
  Voxelized = 1U, /*!< \brief Regular material grid. */
  Mesh = 2U,      /*!< \brief Homogeneous closed triangle mesh. */
};

/*!
 * \brief Stores hierarchy links, family references, and World-space
 * bounds for analytical, mesh and hybrid grid placements.
 *
 * Multi-occurrence, voxelized, and mesh scene auxiliary buffers begin with
 * occurrence_count descriptors. Physical VolumeID is the descriptor index
 * plus one. record_index is dense within the selected geometry family.
 * auxiliary_offset addresses the analytical pose or the complete mesh
 * placement record in bytes from the auxiliary buffer's beginning.
 * Sphere and voxelized entries use offset zero; the voxel record owns its pose.
 * Links use global physical VolumeIDs: zero denotes World for the parent and
 * no occurrence for child/sibling links. The first World child is VolumeID one.
 * Parents precede children in insertion order.
 */
struct GGEMSAnalyticOccurrenceRecord {
  /*! \brief Dense zero-based occurrence index within the selected family. */
  std::uint32_t record_index{0};

  /*! \brief Buffer byte offset of the analytical pose or mesh placement. */
  std::uint32_t auxiliary_offset{0};

  /*! \brief Parent physical VolumeID; zero selects the World. */
  std::uint32_t parent_volume_id{0};

  /*! \brief First direct child VolumeID; zero means no child. */
  std::uint32_t first_child_id{0};

  /*! \brief Next direct sibling VolumeID; zero ends the sibling list. */
  std::uint32_t next_sibling_id{0};

  /*! \brief Physical geometry family selected by record_index. */
  GGEMSOccurrenceFamily family{GGEMSOccurrenceFamily::Analytic};

  /*! \brief Inclusive support lower corner in global FP32 pm. */
  std::array<float, 3U> minimum_pm{};

  /*! \brief Inclusive support upper corner in global FP32 pm. */
  std::array<float, 3U> maximum_pm{};

  /*!
   * \brief On the first sibling, byte offset of the collection's BVH root.
   * Zero selects direct sibling traversal.
   */
  std::uint32_t sibling_bvh_offset{0};
};

/*!
 * \brief Selects a shared priority list for one physical placement.
 *
 * In hybrid scenes a parallel array of these records immediately follows
 * the occurrence descriptors. The immutable lists contain sorted target
 * group IDs. The active count and ancestor scan mask depend on the pose.
 */
struct GGEMSPriorityRecord {
  /*! \brief Nearest targeted ancestor's VolumeID, including self, or zero. */
  std::uint32_t target_id{0};

  /*! \brief Absolute auxiliary byte offset of the list, zero if absent. */
  std::uint32_t list_offset{0};

  /*! \brief List length in uint32 entries, zero if all targets are disjoint. */
  std::uint32_t active_count{0};

  /*!
   * \brief Bit zero requests a sibling scan, then one bit per parent up to
   * World. A clear bit rules out an interruption at that level. Daughters
   * are independent of this mask.
   */
  std::uint32_t ancestor_scan_mask{0};
};

/*! \brief Bounds a partition of analytical and mesh siblings. */
struct GGEMSAnalyticBVHNode {
  /*! \brief Inclusive lower corner in global FP32 pm. */
  std::array<float, 3U> minimum_pm;

  /*! \brief Auxiliary byte offset of two child nodes or a leaf's VolumeIDs. */
  std::uint32_t first_offset;

  /*! \brief Inclusive upper corner in global FP32 pm. */
  std::array<float, 3U> maximum_pm;

  /*! \brief Number of consecutive physical VolumeIDs, or zero for a branch. */
  std::uint32_t count;
};

} // namespace ggems::geometry
