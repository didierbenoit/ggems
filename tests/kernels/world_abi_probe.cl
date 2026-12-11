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
 * \brief Probes World, Transport-counter, and Observer device layouts.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include "geometry/GGEMSWorldRecord.clh"
#include "geometry/GGEMSAnalyticOccurrenceRecord.clh"
#include "observer/GGEMSObserverRecord.clh"
#include "transport/GGEMSTransportCounters.clh"

typedef struct WorldAlignmentProbe {
  uchar prefix;
  GGEMSWorldRecord record;
} WorldAlignmentProbe;

typedef struct CounterAlignmentProbe {
  uchar prefix;
  GGEMSTransportCounters record;
} CounterAlignmentProbe;

typedef struct ObserverAlignmentProbe {
  uchar prefix;
  GGEMSObserverRecord record;
} ObserverAlignmentProbe;

__kernel void
world_abi_probe(__global GGEMSWorldRecord const *worlds,
                __global GGEMSTransportCounters *counts,
                __global GGEMSObserverRecord *observations,
                __global ulong *layout,
                __global GGEMSAnalyticOccurrenceRecord const *occurrences,
                __global uchar const *auxiliary) {
  GGEMSWorldRecord world;
  GGEMSTransportCounters counter;
  GGEMSObserverRecord observer;
  WorldAlignmentProbe world_alignment;
  CounterAlignmentProbe counter_alignment;
  ObserverAlignmentProbe observer_alignment;
  layout[0] = sizeof(world);
  layout[1] = (ulong)((__private uchar *)&world.half_extent_y_pm -
                      (__private uchar *)&world);
  layout[2] = (ulong)((__private uchar *)&world.half_extent_z_pm -
                      (__private uchar *)&world);
  layout[3] = (ulong)((__private uchar *)&world_alignment.record -
                      (__private uchar *)&world_alignment);
  layout[4] =
    (ulong)((__global uchar *)&worlds[1] - (__global uchar *)&worlds[0]);
  layout[5] = sizeof(counter);
  layout[6] = (ulong)((__private uchar *)&counter.outside_world_count -
                      (__private uchar *)&counter);
  layout[7] = (ulong)((__private uchar *)&counter.unresolved_geometry_count -
                      (__private uchar *)&counter);
  layout[8] = (ulong)((__private uchar *)&counter.escaped_world_count -
                      (__private uchar *)&counter);
  layout[9] = (ulong)((__private uchar *)&counter_alignment.record -
                      (__private uchar *)&counter_alignment);
  layout[10] =
    (ulong)((__global uchar *)&counts[1] - (__global uchar *)&counts[0]);
  layout[11] = sizeof(observer);
  layout[12] = (ulong)((__private uchar *)&observer_alignment.record -
                       (__private uchar *)&observer_alignment);
  layout[13] = (ulong)((__global uchar *)&observations[1] -
                       (__global uchar *)&observations[0]);
  layout[14] = (ulong)as_uint(worlds[1].half_extent_x_pm);
  layout[15] = (ulong)as_uint(worlds[1].half_extent_y_pm);
  layout[16] = (ulong)as_uint(worlds[1].half_extent_z_pm);
  layout[17] = __builtin_offsetof(GGEMSWorldRecord, occurrence_count);
  layout[18] = __builtin_offsetof(GGEMSWorldRecord, max_boundary_events);
  layout[19] = worlds[1].occurrence_count;
  layout[20] = worlds[1].max_boundary_events;
  layout[21] = sizeof(GGEMSAnalyticOccurrenceRecord);
  layout[22] = __alignof(GGEMSAnalyticOccurrenceRecord);
  layout[23] = __builtin_offsetof(GGEMSAnalyticOccurrenceRecord, record_index);
  layout[24] =
    __builtin_offsetof(GGEMSAnalyticOccurrenceRecord, auxiliary_offset);
  layout[25] = occurrences[1].record_index;
  layout[26] = occurrences[1].auxiliary_offset;
  layout[27] = (ulong)((__global uchar *)&occurrences[1] -
                       (__global uchar *)&occurrences[0]);

  layout[28] = __builtin_offsetof(GGEMSWorldRecord, hierarchy_depth);
  layout[29] = worlds[1].hierarchy_depth;
  layout[30] =
    __builtin_offsetof(GGEMSAnalyticOccurrenceRecord, parent_volume_id);
  layout[31] =
    __builtin_offsetof(GGEMSAnalyticOccurrenceRecord, first_child_id);
  layout[32] =
    __builtin_offsetof(GGEMSAnalyticOccurrenceRecord, next_sibling_id);
  layout[33] = occurrences[1].parent_volume_id;
  layout[34] = occurrences[1].first_child_id;
  layout[35] = occurrences[1].next_sibling_id;
  layout[36] = __builtin_offsetof(GGEMSWorldRecord, voxelized_count);
  layout[37] = worlds[1].voxelized_count;
  layout[38] = __builtin_offsetof(GGEMSAnalyticOccurrenceRecord, family);
  layout[39] = occurrences[1].family;
  layout[40] = __builtin_offsetof(GGEMSAnalyticOccurrenceRecord, minimum_pm);
  layout[41] = __builtin_offsetof(GGEMSAnalyticOccurrenceRecord, maximum_pm);
  for (uint axis = 0U; axis < 3U; ++axis) {
    layout[42U + axis] = as_uint(occurrences[1].minimum_pm[axis]);
    layout[45U + axis] = as_uint(occurrences[1].maximum_pm[axis]);
  }
  layout[48] =
    __builtin_offsetof(GGEMSAnalyticOccurrenceRecord, sibling_bvh_offset);
  layout[49] = sizeof(GGEMSAnalyticBVHNode);
  layout[50] = __alignof(GGEMSAnalyticBVHNode);
  layout[51] = __builtin_offsetof(GGEMSAnalyticBVHNode, minimum_pm);
  layout[52] = __builtin_offsetof(GGEMSAnalyticBVHNode, first_offset);
  layout[53] = __builtin_offsetof(GGEMSAnalyticBVHNode, maximum_pm);
  layout[54] = __builtin_offsetof(GGEMSAnalyticBVHNode, count);
  __global GGEMSAnalyticOccurrenceRecord const *scene =
    (__global GGEMSAnalyticOccurrenceRecord const *)auxiliary;
  layout[55] = scene[0].sibling_bvh_offset;
  __global GGEMSAnalyticBVHNode const *root =
    (__global GGEMSAnalyticBVHNode const *)(auxiliary +
                                            scene[0].sibling_bvh_offset);
  layout[56] = (ulong)(long)root->count;
  layout[57] = as_uint(root->minimum_pm[0]);
  layout[58] = as_uint(root->maximum_pm[0]);
  __global GGEMSAnalyticBVHNode const *children =
    (__global GGEMSAnalyticBVHNode const *)(auxiliary + root->first_offset);
  for (uint child = 0U; child < 4U; ++child) {
    layout[59U + child] = children[child].count;
    __global uint const *ids =
      (__global uint const *)(auxiliary + children[child].first_offset);
    uint mask = 0U;
    for (int i = 0; i < children[child].count; ++i) {
      mask |= 1U << ids[i];
    }
    layout[63U + child] = mask;
  }

  counts[1].outside_world_count = 7U;
  counts[1].unresolved_geometry_count = 11U;
  counts[1].escaped_world_count = 13U;

  observations[1].energy_micro_eV = 9223372036854775806UL;
}
