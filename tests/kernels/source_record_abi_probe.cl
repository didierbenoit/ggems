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
 * \brief Checks source and run-range device layouts and host/device field
 * transfer.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include "sources/GGEMSSourceRecord.clh"
#include "sources/GGEMSSourceRunRange.clh"

// =============================================================================
// =============================================================================

typedef struct GGEMSSourceRecordAlignmentProbe {
  uchar prefix;
  GGEMSSourceRecord record;
} GGEMSSourceRecordAlignmentProbe;

// =============================================================================
// =============================================================================
typedef struct GGEMSSourceRunRangeAlignmentProbe {
  uchar prefix;
  GGEMSSourceRunRange range;
} GGEMSSourceRunRangeAlignmentProbe;

// =============================================================================
// =============================================================================

__kernel void source_record_abi_probe(__global ulong *layout,
                                      __global GGEMSSourceRecord *records,
                                      __global GGEMSSourceRunRange *ranges,
                                      __global ulong *host_values) {
  if (get_global_id(0) != 0U) {
    return;
  }

  GGEMSSourceRecord private_record;
  __private uchar const *record_base = (__private uchar const *)&private_record;

#define GGEMS_WRITE_RECORD_OFFSET(INDEX, FIELD)                                \
  layout[INDEX] =                                                              \
    (ulong)((__private uchar const *)&private_record.FIELD - record_base)

  layout[0] = (ulong)(sizeof(GGEMSSourceRecord));
  GGEMS_WRITE_RECORD_OFFSET(1, source_id);
  GGEMS_WRITE_RECORD_OFFSET(2, time_start_ps);
  GGEMS_WRITE_RECORD_OFFSET(3, time_stop_ps);
  GGEMS_WRITE_RECORD_OFFSET(4, energy_micro_eV);
  GGEMS_WRITE_RECORD_OFFSET(5, position_x_pm);
  GGEMS_WRITE_RECORD_OFFSET(6, position_y_pm);
  GGEMS_WRITE_RECORD_OFFSET(7, position_z_pm);
  GGEMS_WRITE_RECORD_OFFSET(8, source_type);
  GGEMS_WRITE_RECORD_OFFSET(9, emitted_particle_type);
  GGEMS_WRITE_RECORD_OFFSET(10, flags);
  GGEMS_WRITE_RECORD_OFFSET(11, reserved_0);
  GGEMS_WRITE_RECORD_OFFSET(12, axis_x_x);
  GGEMS_WRITE_RECORD_OFFSET(13, axis_x_y);
  GGEMS_WRITE_RECORD_OFFSET(14, axis_x_z);
  GGEMS_WRITE_RECORD_OFFSET(15, axis_y_x);
  GGEMS_WRITE_RECORD_OFFSET(16, axis_y_y);
  GGEMS_WRITE_RECORD_OFFSET(17, axis_y_z);
  GGEMS_WRITE_RECORD_OFFSET(18, axis_z_x);
  GGEMS_WRITE_RECORD_OFFSET(19, axis_z_y);
  GGEMS_WRITE_RECORD_OFFSET(20, axis_z_z);
  GGEMS_WRITE_RECORD_OFFSET(21, emission_geometry_type);
  GGEMS_WRITE_RECORD_OFFSET(22, angular_distribution_type);
  GGEMS_WRITE_RECORD_OFFSET(23, geometry_size_x_pm);
  GGEMS_WRITE_RECORD_OFFSET(24, geometry_size_y_pm);
  GGEMS_WRITE_RECORD_OFFSET(25, focus_position_x_pm);
  GGEMS_WRITE_RECORD_OFFSET(26, focus_position_y_pm);
  GGEMS_WRITE_RECORD_OFFSET(27, focus_position_z_pm);
  GGEMS_WRITE_RECORD_OFFSET(28, geometry_size_z_pm);
  GGEMS_WRITE_RECORD_OFFSET(29, isotropic_cos_theta_lower);
  GGEMS_WRITE_RECORD_OFFSET(30, isotropic_cos_theta_upper);
  GGEMS_WRITE_RECORD_OFFSET(31, isotropic_phi_min_rad);
  GGEMS_WRITE_RECORD_OFFSET(32, isotropic_phi_max_rad);

#undef GGEMS_WRITE_RECORD_OFFSET

  layout[33] = (ulong)((__global uchar const *)&records[1] -
                       (__global uchar const *)&records[0]);

  GGEMSSourceRecordAlignmentProbe record_alignment_probe;
  __private uchar const *record_alignment_base =
    (__private uchar const *)&record_alignment_probe;
  layout[34] = (ulong)((__private uchar const *)&record_alignment_probe.record -
                       record_alignment_base);

  GGEMSSourceRunRange private_range;
  __private uchar const *range_base = (__private uchar const *)&private_range;

  layout[35] = (ulong)(sizeof(GGEMSSourceRunRange));
  layout[36] =
    (ulong)((__private uchar const *)&private_range.projection_primary_begin -
            range_base);
  layout[37] =
    (ulong)((__private uchar const *)&private_range.primary_count - range_base);
  layout[38] = (ulong)((__global uchar const *)&ranges[1] -
                       (__global uchar const *)&ranges[0]);

  GGEMSSourceRunRangeAlignmentProbe range_alignment_probe;
  __private uchar const *range_alignment_base =
    (__private uchar const *)&range_alignment_probe;
  layout[39] = (ulong)((__private uchar const *)&range_alignment_probe.range -
                       range_alignment_base);

  host_values[0] = records[0].source_id;
  host_values[1] = records[0].time_start_ps;
  host_values[2] = records[0].time_stop_ps;
  host_values[3] = records[0].energy_micro_eV;
  host_values[4] = (ulong)as_uint(records[0].position_x_pm);
  host_values[5] = (ulong)as_uint(records[0].position_y_pm);
  host_values[6] = (ulong)as_uint(records[0].position_z_pm);
  host_values[7] = (ulong)(records[0].source_type);
  host_values[8] = (ulong)(records[0].emitted_particle_type);
  host_values[9] = (ulong)(records[0].flags);
  host_values[10] = (ulong)(records[0].reserved_0);
  host_values[11] = (ulong)(as_uint(records[0].axis_x_x));
  host_values[12] = (ulong)(as_uint(records[0].axis_x_y));
  host_values[13] = (ulong)(as_uint(records[0].axis_x_z));
  host_values[14] = (ulong)(as_uint(records[0].axis_y_x));
  host_values[15] = (ulong)(as_uint(records[0].axis_y_y));
  host_values[16] = (ulong)(as_uint(records[0].axis_y_z));
  host_values[17] = (ulong)(as_uint(records[0].axis_z_x));
  host_values[18] = (ulong)(as_uint(records[0].axis_z_y));
  host_values[19] = (ulong)(as_uint(records[0].axis_z_z));
  host_values[20] = (ulong)(records[0].emission_geometry_type);
  host_values[21] = (ulong)(records[0].angular_distribution_type);
  host_values[22] = (ulong)as_uint(records[0].geometry_size_x_pm);
  host_values[23] = (ulong)as_uint(records[0].geometry_size_y_pm);
  host_values[24] = (ulong)as_uint(records[0].focus_position_x_pm);
  host_values[25] = (ulong)as_uint(records[0].focus_position_y_pm);
  host_values[26] = (ulong)as_uint(records[0].focus_position_z_pm);
  host_values[27] = (ulong)as_uint(records[0].geometry_size_z_pm);
  host_values[28] = (ulong)(as_uint(records[0].isotropic_cos_theta_lower));
  host_values[29] = (ulong)(as_uint(records[0].isotropic_cos_theta_upper));
  host_values[30] = (ulong)(as_uint(records[0].isotropic_phi_min_rad));
  host_values[31] = (ulong)(as_uint(records[0].isotropic_phi_max_rad));
  host_values[32] = ranges[0].projection_primary_begin;
  host_values[33] = ranges[0].primary_count;

  records[1].source_id = 201UL;
  records[1].time_start_ps = 202UL;
  records[1].time_stop_ps = 203UL;
  records[1].energy_micro_eV = 204UL;
  records[1].position_x_pm = -205L;
  records[1].position_y_pm = 206L;
  records[1].position_z_pm = -207L;
  records[1].source_type = 208U;
  records[1].emitted_particle_type = 209U;
  records[1].flags = 210U;
  records[1].reserved_0 = 211U;
  records[1].axis_x_x = -7.25f;
  records[1].axis_x_y = 8.5f;
  records[1].axis_x_z = -9.75f;
  records[1].axis_y_x = 10.125f;
  records[1].axis_y_y = -11.25f;
  records[1].axis_y_z = 12.5f;
  records[1].axis_z_x = -13.75f;
  records[1].axis_z_y = 14.875f;
  records[1].axis_z_z = -15.5f;
  records[1].emission_geometry_type = GGEMS_EMISSION_GEOMETRY_TYPE_ELLIPSE;
  records[1].angular_distribution_type =
    GGEMS_ANGULAR_DISTRIBUTION_TYPE_FOCUSED;
  records[1].geometry_size_x_pm = 212UL;
  records[1].geometry_size_y_pm = 213UL;
  records[1].focus_position_x_pm = -214L;
  records[1].focus_position_y_pm = 215L;
  records[1].focus_position_z_pm = -216L;
  records[1].geometry_size_z_pm = 217UL;
  records[1].isotropic_cos_theta_lower = -0.75f;
  records[1].isotropic_cos_theta_upper = 0.875f;
  records[1].isotropic_phi_min_rad = -1.25f;
  records[1].isotropic_phi_max_rad = 2.5f;

  ranges[1].projection_primary_begin = 401UL;
  ranges[1].primary_count = 402UL;
}

// =============================================================================
// =============================================================================

/*!
 * \brief Reports device layout and second-element values for both arrays.
 *
 * \param[in] grids Two global voxel source descriptors.
 * \param[in] aliases Two global alias columns.
 * \param[out] output Global array of 27 words containing byte sizes,
 * alignments, offsets, strides, field values, and the voxelized source tag.
 */
__kernel void voxel_source_abi_probe(__global GGEMSVoxelSourceGrid const *grids,
                                     __global GGEMSVoxelAlias const *aliases,
                                     __global ulong *output) {
  struct {
    uchar prefix;
    GGEMSVoxelSourceGrid record;
  } grid_alignment;
  struct {
    uchar prefix;
    GGEMSVoxelAlias record;
  } alias_alignment;
  __global uchar const *grid = (__global uchar const *)&grids[0];
  __global uchar const *entry = (__global uchar const *)&aliases[0];
  output[0] = sizeof(GGEMSVoxelSourceGrid);
  output[1] = (__private uchar const *)&grid_alignment.record -
              (__private uchar const *)&grid_alignment;
  output[2] = (__global uchar const *)&grids[0].dimensions - grid;
  output[3] = (__global uchar const *)&grids[0].spacing_pm - grid;
  output[4] = (__global uchar const *)&grids[0].offset - grid;
  output[5] = (__global uchar const *)&grids[0].count - grid;
  output[6] = (__global uchar const *)&grids[0].rejection - grid;
  output[7] = (__global uchar const *)&grids[1] - grid;
  output[8] = sizeof(GGEMSVoxelAlias);
  output[9] = (__private uchar const *)&alias_alignment.record -
              (__private uchar const *)&alias_alignment;
  output[10] = (__global uchar const *)&aliases[0].flat - entry;
  output[11] = (__global uchar const *)&aliases[0].alternate - entry;
  output[12] = (__global uchar const *)&aliases[0].threshold - entry;
  output[13] = (__global uchar const *)&aliases[1] - entry;
  for (uint axis = 0U; axis < 3U; ++axis) {
    output[14U + axis] = grids[1].dimensions[axis];
    output[17U + axis] = as_uint(grids[1].spacing_pm[axis]);
  }
  output[20] = grids[1].offset;
  output[21] = grids[1].count;
  output[22] = grids[1].rejection;
  output[23] = aliases[1].flat;
  output[24] = aliases[1].alternate;
  output[25] = aliases[1].threshold;
  output[26] = GGEMS_SOURCE_TYPE_VOXELIZED;
}
