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
 * \brief Checks activity-driven birth values and RNG draw order against
 * explicit draws.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include "random/GGEMSRandom.clh"
#include "sources/GGEMSSource.clh"
#include "sources/GGEMSSourceRecord.clh"
#include "sources/GGEMSSourcePopulationRecord.clh"
#include "sources/GGEMSSourceEmissionRecord.clh"
#include "sources/GGEMSEnergyDistribution.clh"
#include "sources/GGEMSEnergyDistributionRecord.clh"
#include "particles/GGEMSParticleState.clh"
#include "radioactivity/GGEMSRadioactiveTimeSampling.clh"

// =============================================================================
// =============================================================================

/*!
 * \brief Compares one activity-driven birth with an explicit draw sequence.
 *
 * \param[in,out] sample_states Global RNG state advanced by initialization.
 * \param[in,out] reference_states Identical initial state for explicit draws.
 * \param[in] source Isotropic rectangle or single centered 1 mm cube.
 * \param[in] population Population descriptor with scaled decay.
 * \param[in] emission Selected emission with its effective particle type.
 * \param[in] energy_distribution Discrete energy descriptor.
 * \param[in] energy_values_micro_eV Line energies in microelectronvolts.
 * \param[in] cumulative_ticket_upper Exclusive line ticket bounds.
 * \param[out] sampled_positions Sampled and reference XYZ triples in pm.
 * \param[out] sampled_directions Sampled and reference direction triples.
 * \param[out] sampled_values Paired times in ps and energies in micro-eV,
 * followed by the sampled particle type.
 * \param[out] next_words Next raw word from each stream, sample first.
 * \param[in] grid Single-cell descriptor, unused for the rectangle.
 * \param[in] aliases Single alias column, unused for the rectangle.
 */
__kernel void activity_source_random_order_probe(
  __global GGEMSRandomState *sample_states,
  __global GGEMSRandomState *reference_states,
  __global GGEMSSourceRecord const *source,
  __global GGEMSSourcePopulationRecord const *population,
  __global GGEMSSourceEmissionRecord const *emission,
  __global GGEMSEnergyDistributionRecord const *energy_distribution,
  __global ulong const *energy_values_micro_eV,
  __global ulong const *cumulative_ticket_upper,
  __global float *sampled_positions, __global float *sampled_directions,
  __global ulong *sampled_values, __global uint *next_words,
  __global GGEMSVoxelSourceGrid const *grid,
  __global GGEMSVoxelAlias const *aliases) {
  if (get_global_id(0) != 0U) {
    return;
  }

  uint const voxelized = source->source_type == GGEMS_SOURCE_TYPE_VOXELIZED;
  GGEMSParticleState particle;
  GGEMS_SourceInitializeActivityDrivenPrimary(
    19UL, 23UL, source, population, emission, energy_distribution,
    energy_values_micro_eV, cumulative_ticket_upper, voxelized ? grid : 0,
    aliases, sample_states, 0U, &particle);

  uint const reference_time_word = GGEMS_RndmUInt32(reference_states, 0U);

  float3 reference_position;
  if (voxelized) {
    // One centered 1 mm cell. No rejection, both tickets select it.
    (void)GGEMS_RndmUInt32(reference_states, 0U);
    (void)GGEMS_RndmUInt32(reference_states, 0U);
    float const x = GGEMS_RndmUniform(reference_states, 0U);
    float const y = GGEMS_RndmUniform(reference_states, 0U);
    float const z = GGEMS_RndmUniform(reference_states, 0U);
    reference_position = ((float3)(x, y, z) - 0.5f) * 1.0e9f;
  } else {
    reference_position = GGEMS_SourceSamplePositionFromUniforms(
      source, GGEMS_RndmUniform4(reference_states, 0U));
  }

  float4 const reference_direction_uniforms =
    GGEMS_RndmUniform4(reference_states, 0U);

  uint const reference_energy_word = GGEMS_RndmUInt32(reference_states, 0U);

  ulong const reference_time = GGEMS_SampleRadioactiveTimeFromRaw(
    source->time_start_ps, source->time_stop_ps, population->scaled_decay,
    reference_time_word);

  float3 const reference_direction = GGEMS_SourceSampleDirectionFromUniforms(
    source, reference_position, reference_direction_uniforms);

  ulong const reference_energy = GGEMS_EnergyDistributionSampleWithTicket(
    energy_distribution, energy_values_micro_eV, cumulative_ticket_upper,
    reference_energy_word);

  sampled_positions[0] = particle.position_x_pm;
  sampled_positions[1] = particle.position_y_pm;
  sampled_positions[2] = particle.position_z_pm;
  sampled_positions[3] = reference_position.x;
  sampled_positions[4] = reference_position.y;
  sampled_positions[5] = reference_position.z;

  sampled_directions[0] = particle.direction_x;
  sampled_directions[1] = particle.direction_y;
  sampled_directions[2] = particle.direction_z;
  sampled_directions[3] = reference_direction.x;
  sampled_directions[4] = reference_direction.y;
  sampled_directions[5] = reference_direction.z;

  sampled_values[0] = particle.time_ps;
  sampled_values[1] = reference_time;
  sampled_values[2] = particle.energy_micro_eV;
  sampled_values[3] = reference_energy;
  sampled_values[4] = particle.particle_type;

  next_words[0] = GGEMS_RndmUInt32(sample_states, 0U);
  next_words[1] = GGEMS_RndmUInt32(reference_states, 0U);
}
