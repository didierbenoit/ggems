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
 * \brief Checks Observer record layout, capture configuration, and coordinate
 * export.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include "observer/GGEMSObserverRecord.clh"
#include "particles/GGEMSParticleState.clh"

typedef struct GGEMSObserverConfigAlignmentProbe {
  uchar prefix;
  GGEMSObserverConfigRecord config;
} GGEMSObserverConfigAlignmentProbe;

__kernel void
observer_record_abi_probe(__global ulong *layout,
                          __global GGEMSObserverRecord *records,
                          __global GGEMSObserverConfigRecord *configs) {
  if (get_global_id(0) != 0U) {
    return;
  }

  GGEMSObserverRecord private_record;

  __private uchar const *base = (__private uchar const *)&private_record;

#define GGEMS_WRITE_RECORD_OFFSET(INDEX, FIELD)                                \
  layout[INDEX] = (ulong)((__private uchar const *)&private_record.FIELD - base)

  layout[0] = (ulong)(sizeof(GGEMSObserverRecord));
  GGEMS_WRITE_RECORD_OFFSET(1, run_id);
  GGEMS_WRITE_RECORD_OFFSET(2, global_primary_id);
  GGEMS_WRITE_RECORD_OFFSET(3, source_local_primary_id);
  GGEMS_WRITE_RECORD_OFFSET(4, global_particle_id);
  GGEMS_WRITE_RECORD_OFFSET(5, track_id);
  GGEMS_WRITE_RECORD_OFFSET(6, parent_track_id);
  GGEMS_WRITE_RECORD_OFFSET(7, time_ps);
  GGEMS_WRITE_RECORD_OFFSET(8, position_x_pm);
  GGEMS_WRITE_RECORD_OFFSET(9, position_y_pm);
  GGEMS_WRITE_RECORD_OFFSET(10, position_z_pm);
  GGEMS_WRITE_RECORD_OFFSET(11, record_kind);
  GGEMS_WRITE_RECORD_OFFSET(12, particle_type);
  GGEMS_WRITE_RECORD_OFFSET(13, status);
  GGEMS_WRITE_RECORD_OFFSET(14, generation);
  GGEMS_WRITE_RECORD_OFFSET(15, direction_x);
  GGEMS_WRITE_RECORD_OFFSET(16, direction_y);
  GGEMS_WRITE_RECORD_OFFSET(17, direction_z);
  GGEMS_WRITE_RECORD_OFFSET(18, direction_w);
  GGEMS_WRITE_RECORD_OFFSET(19, energy_micro_eV);
  GGEMS_WRITE_RECORD_OFFSET(20, deposited_energy_micro_eV);
  GGEMS_WRITE_RECORD_OFFSET(21, source_index);
  GGEMS_WRITE_RECORD_OFFSET(31, position_valid);
  layout[32] = (ulong)sizeof(private_record.run_id);

#undef GGEMS_WRITE_RECORD_OFFSET

  layout[22] = (ulong)((__global uchar const *)&records[1] -
                       (__global uchar const *)&records[0]);

  records[0].energy_micro_eV = 101UL;
  records[0].deposited_energy_micro_eV = 202UL;
  records[0].source_index = 3U;

  records[1].energy_micro_eV = 303UL;
  records[1].deposited_energy_micro_eV = 404UL;
  records[1].source_index = 5U;

  GGEMSObserverConfigRecord private_config;
  __private uchar const *config_base = (__private uchar const *)&private_config;

#define GGEMS_WRITE_CONFIG_OFFSET(INDEX, FIELD)                                \
  layout[INDEX] =                                                              \
    (ulong)((__private uchar const *)&private_config.FIELD - config_base)

  layout[23] = (ulong)(sizeof(GGEMSObserverConfigRecord));
  GGEMS_WRITE_CONFIG_OFFSET(24, enabled);
  GGEMS_WRITE_CONFIG_OFFSET(25, capture_first_primary_count_per_source);
  GGEMS_WRITE_CONFIG_OFFSET(26, capture_specific_primary_enabled);
  GGEMS_WRITE_CONFIG_OFFSET(27, capture_source_index);
  GGEMS_WRITE_CONFIG_OFFSET(28, capture_source_local_primary_id);

#undef GGEMS_WRITE_CONFIG_OFFSET

  layout[29] = (ulong)((__global uchar const *)&configs[1] -
                       (__global uchar const *)&configs[0]);

  GGEMSObserverConfigAlignmentProbe alignment_probe;
  __private uchar const *alignment_base =
    (__private uchar const *)&alignment_probe;

  layout[30] =
    (ulong)((__private uchar const *)&alignment_probe.config - alignment_base);

  configs[0].enabled = 1U;
  configs[0].capture_first_primary_count_per_source = 3U;
  configs[0].capture_specific_primary_enabled = 1U;
  configs[0].capture_source_index = 7U;
  configs[0].capture_source_local_primary_id = 11UL;

  configs[1].enabled = 0U;
  configs[1].capture_first_primary_count_per_source = 5U;
  configs[1].capture_specific_primary_enabled = 1U;
  configs[1].capture_source_index = 9U;
  configs[1].capture_source_local_primary_id = 13UL;
}

__kernel void observer_particle_export_probe(
  __global GGEMSParticleState const *particles,
  volatile __global GGEMSObserverCounters *counters,
  __global GGEMSObserverRecord *records, uint count) {
  if (get_global_id(0) != 0U) {
    return;
  }
  for (uint index = 0U; index < count; ++index) {
    GGEMS_ObserverRecordParticle(counters, records, count,
                                 GGEMS_OBSERVER_RECORD_KIND_STEP, 9U, 11UL,
                                 (ulong)index, 0U, particles[index], 0UL);
  }
}
