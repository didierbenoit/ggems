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
 * \brief Exercises imposed source variates, initialized births, and RNG draw
 * counts.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include "random/GGEMSRandom.clh"
#include "sources/GGEMSSource.clh"
#include "sources/GGEMSSourceRecord.clh"
#include "sources/GGEMSEnergyDistribution.clh"
#include "particles/GGEMSParticleState.clh"
#include "sources/GGEMSEnergyDistributionRecord.clh"

// =============================================================================
// =============================================================================

/*!
 * \brief Evaluates one birth position and direction with imposed variates.
 *
 * \param[in] source Global pose, shape, and angular law.
 * \param[in] uniform_values Four position and four direction variates.
 * \param[out] sampled_position Global XYZ coordinates in pm.
 * \param[out] sampled_direction Global direction components.
 * \param[in] grid Emission grid, unused for analytic sources.
 * \param[in] flat X-fastest voxel index, unused for analytic sources.
 */
__kernel void source_sampling_imposed_probe(
  __global GGEMSSourceRecord const *source,
  __global float const *uniform_values, __global float *sampled_position,
  __global float *sampled_direction, __global GGEMSVoxelSourceGrid const *grid,
  uint flat) {
  if (get_global_id(0) != 0U) {
    return;
  }

  float4 const position_uniforms =
    (float4)(uniform_values[0], uniform_values[1], uniform_values[2],
             uniform_values[3]);

  float4 const direction_uniforms =
    (float4)(uniform_values[4], uniform_values[5], uniform_values[6],
             uniform_values[7]);

  float3 const position =
    source->source_type == GGEMS_SOURCE_TYPE_VOXELIZED
      ? GGEMS_SourceVoxelPosition(source, grid, flat, position_uniforms.xyz)
      : GGEMS_SourceSamplePositionFromUniforms(source, position_uniforms);

  float3 const direction = GGEMS_SourceSampleDirectionFromUniforms(
    source, position, direction_uniforms);

  sampled_position[0] = position.x;
  sampled_position[1] = position.y;
  sampled_position[2] = position.z;
  sampled_direction[0] = direction.x;
  sampled_direction[1] = direction.y;
  sampled_direction[2] = direction.z;
}

// =============================================================================
// =============================================================================

/*!
 * \brief Checks the analytic count-driven draw plan for one worker.
 *
 * \param[in,out] sample_states Global RNG state advanced by initialization.
 * \param[in,out] reference_states Identical initial state for explicit draws.
 * \param[in] source Analytic source with a prescribed window start.
 * \param[in] energy_distribution Monoenergetic or discrete line descriptor.
 * \param[in] energy_values_micro_eV Line energies in microelectronvolts.
 * \param[in] cumulative_ticket_upper Exclusive line ticket bounds.
 * \param[in] expected_position_vector_draw_count Position vector draws.
 * \param[in] expected_direction_vector_draw_count Direction vector draws.
 * \param[in] expected_energy_raw_draw_count Raw energy ticket draws.
 * \param[in] source_local_primary_id Unused source-local index.
 * \param[out] sampled_positions Sampled and reference XYZ triples in pm.
 * \param[out] sampled_directions Sampled and reference direction triples.
 * \param[out] sampled_values Paired times in ps and energies in micro-eV.
 */
__kernel void source_initialization_random_state_probe(
  __global GGEMSRandomState *sample_states,
  __global GGEMSRandomState *reference_states,
  __global GGEMSSourceRecord const *source,
  __global GGEMSEnergyDistributionRecord const *energy_distribution,
  __global ulong const *energy_values_micro_eV,
  __global ulong const *cumulative_ticket_upper,
  uint expected_position_vector_draw_count,
  uint expected_direction_vector_draw_count,
  uint expected_energy_raw_draw_count, ulong source_local_primary_id,
  __global float *sampled_positions, __global float *sampled_directions,
  __global ulong *sampled_values) {
  if (get_global_id(0) != 0U) {
    return;
  }

  (void)source_local_primary_id;

  GGEMSParticleState particle;
  GGEMS_SourceInitializePrimary(19UL, source, energy_distribution,
                                energy_values_micro_eV, cumulative_ticket_upper,
                                0, 0, sample_states, 0U, &particle);

  float4 reference_position_uniforms = (float4)(0.0f);
  for (uint draw = 0U; draw < expected_position_vector_draw_count; ++draw) {
    reference_position_uniforms = GGEMS_RndmUniform4(reference_states, 0U);
  }

  float4 reference_direction_uniforms = (float4)(0.0f);
  for (uint draw = 0U; draw < expected_direction_vector_draw_count; ++draw) {
    reference_direction_uniforms = GGEMS_RndmUniform4(reference_states, 0U);
  }

  uint reference_raw_ticket = 0U;
  for (uint draw = 0U; draw < expected_energy_raw_draw_count; ++draw) {
    reference_raw_ticket = GGEMS_RndmUInt32(reference_states, 0U);
  }

  float3 const reference_position =
    GGEMS_SourceSamplePositionFromUniforms(source, reference_position_uniforms);

  float3 const reference_direction = GGEMS_SourceSampleDirectionFromUniforms(
    source, reference_position, reference_direction_uniforms);

  ulong reference_energy = source->energy_micro_eV;

  if (expected_energy_raw_draw_count != 0U) {
    reference_energy = GGEMS_EnergyDistributionSampleWithTicket(
      energy_distribution, energy_values_micro_eV, cumulative_ticket_upper,
      reference_raw_ticket);
  }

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
  sampled_values[1] = source->time_start_ps;
  sampled_values[2] = particle.energy_micro_eV;
  sampled_values[3] = reference_energy;
}

// =============================================================================
// =============================================================================

/*!
 * \brief Samples voxel births with a fixed worker-to-stream assignment.
 *
 * \param[in,out] states One global RNG state per worker.
 * \param[in] source Global source record with the emission pose.
 * \param[in] grid Immutable descriptor for this source.
 * \param[in] aliases Global alias columns indexed from the grid offset.
 * \param[in] samples_per_worker Number of consecutive births per worker.
 * \param[out] positions Packed global XYZ triples in pm, in worker order.
 */
__kernel void source_voxel_sampling_probe(
  __global GGEMSRandomState *states, __global GGEMSSourceRecord const *source,
  __global GGEMSVoxelSourceGrid const *grid,
  __global GGEMSVoxelAlias const *aliases, uint samples_per_worker,
  __global float *positions) {
  uint const worker = (uint)get_global_id(0);
  for (uint draw = 0U; draw < samples_per_worker; ++draw) {
    float4 const position =
      GGEMS_SourceSamplePosition(source, grid, aliases, states, worker);
    vstore3(position.xyz, worker * samples_per_worker + draw, positions);
  }
}
