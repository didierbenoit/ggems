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
 * \brief Checks observer defaults and shared record ABI contracts.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <gtest/gtest.h>

#include "GGEMS/particles/GGEMSParticleTypes.hh"
#include "GGEMS/observer/GGEMSObserverRecord.hh"
#include "GGEMS/observer/GGEMSObserverTypes.hh"

// =============================================================================
// =============================================================================

// Protects the observer configuration record layout exchanged with kernels.
TEST(GGEMSObserverRecord, ConfigRecordIsKernelFriendly) {
  using ConfigRecord = ggems::core::observer::GGEMSObserverConfigRecord;

  EXPECT_TRUE(std::is_standard_layout_v<ConfigRecord>);
  EXPECT_TRUE(std::is_trivially_copyable_v<ConfigRecord>);
  EXPECT_EQ(sizeof(ConfigRecord), 24U);
  EXPECT_EQ(alignof(ConfigRecord), 8U);

  EXPECT_EQ(offsetof(ConfigRecord, enabled), 0U);
  EXPECT_EQ(offsetof(ConfigRecord, capture_first_primary_count_per_source), 4U);
  EXPECT_EQ(offsetof(ConfigRecord, capture_specific_primary_enabled), 8U);
  EXPECT_EQ(offsetof(ConfigRecord, capture_source_index), 12U);
  EXPECT_EQ(offsetof(ConfigRecord, capture_source_local_primary_id), 16U);

  ConfigRecord const config{};

  EXPECT_EQ(config.enabled, 0U);
  EXPECT_EQ(config.capture_first_primary_count_per_source, 0U);
  EXPECT_EQ(config.capture_specific_primary_enabled, 0U);
  EXPECT_EQ(config.capture_source_index,
            ggems::core::particles::k_invalid_id_u32);
  EXPECT_EQ(config.capture_source_local_primary_id,
            ggems::core::particles::k_invalid_id_u64);
}

// =============================================================================
// =============================================================================

// Protects widths and offsets of observer counters shared with kernels.
TEST(GGEMSObserverRecord, CountersAreKernelFriendly) {
  EXPECT_TRUE(
    std::is_standard_layout_v<ggems::core::observer::GGEMSObserverCounters>);
  EXPECT_TRUE(
    std::is_trivially_copyable_v<ggems::core::observer::GGEMSObserverCounters>);
  EXPECT_EQ(sizeof(ggems::core::observer::GGEMSObserverCounters), 16U);
}

// =============================================================================
// =============================================================================

// Protects observer record field widths, alignment, and device stride.
TEST(GGEMSObserverRecord, RecordIsKernelFriendly) {
  using ObserverRecord = ggems::core::observer::GGEMSObserverRecord;

  EXPECT_TRUE(std::is_standard_layout_v<ObserverRecord>);
  EXPECT_TRUE(std::is_trivially_copyable_v<ObserverRecord>);

  EXPECT_EQ(sizeof(ObserverRecord), 136U);
  EXPECT_EQ(alignof(ObserverRecord), 8U);

  EXPECT_TRUE(
    (std::is_same_v<decltype(ObserverRecord::run_id), std::uint32_t>));
  EXPECT_EQ(offsetof(ObserverRecord, run_id), 0U);
  EXPECT_EQ(offsetof(ObserverRecord, global_primary_id), 8U);
  EXPECT_EQ(offsetof(ObserverRecord, source_local_primary_id), 16U);
  EXPECT_EQ(offsetof(ObserverRecord, global_particle_id), 24U);
  EXPECT_EQ(offsetof(ObserverRecord, track_id), 32U);
  EXPECT_EQ(offsetof(ObserverRecord, parent_track_id), 40U);
  EXPECT_EQ(offsetof(ObserverRecord, time_ps), 48U);

  EXPECT_EQ(offsetof(ObserverRecord, position_x_pm), 56U);
  EXPECT_EQ(offsetof(ObserverRecord, position_y_pm), 64U);
  EXPECT_EQ(offsetof(ObserverRecord, position_z_pm), 72U);

  EXPECT_EQ(offsetof(ObserverRecord, record_kind), 80U);
  EXPECT_EQ(offsetof(ObserverRecord, particle_type), 84U);
  EXPECT_EQ(offsetof(ObserverRecord, status), 88U);
  EXPECT_EQ(offsetof(ObserverRecord, generation), 92U);

  EXPECT_EQ(offsetof(ObserverRecord, direction_x), 96U);
  EXPECT_EQ(offsetof(ObserverRecord, direction_y), 100U);
  EXPECT_EQ(offsetof(ObserverRecord, direction_z), 104U);
  EXPECT_EQ(offsetof(ObserverRecord, direction_w), 108U);

  EXPECT_EQ(offsetof(ObserverRecord, energy_micro_eV), 112U);
  EXPECT_EQ(offsetof(ObserverRecord, deposited_energy_micro_eV), 120U);
  EXPECT_EQ(offsetof(ObserverRecord, source_index), 128U);
  EXPECT_EQ(offsetof(ObserverRecord, position_valid), 132U);
}

// =============================================================================
// =============================================================================

// Ensures unused observer records cannot resemble completed particle histories.
TEST(GGEMSObserverRecord, DefaultRecordIsEmptyAndInactive) {
  ggems::core::observer::GGEMSObserverRecord record{};

  EXPECT_EQ(record.run_id, 0U);
  EXPECT_EQ(record.position_valid, 1U);
  EXPECT_EQ(record.global_primary_id, ggems::core::particles::k_invalid_id_u64);
  EXPECT_EQ(record.source_local_primary_id,
            ggems::core::particles::k_invalid_id_u64);
  EXPECT_EQ(record.source_index, ggems::core::particles::k_invalid_id_u32);
  EXPECT_EQ(record.global_particle_id,
            ggems::core::particles::k_invalid_id_u64);
  EXPECT_EQ(record.track_id, ggems::core::particles::k_invalid_id_u64);
  EXPECT_EQ(record.parent_track_id, ggems::core::particles::k_invalid_id_u64);

  EXPECT_EQ(record.record_kind,
            ggems::core::observer::ToKernelObserverRecordKind(
              ggems::core::observer::GGEMSObserverRecordKind::Unknown));

  EXPECT_EQ(record.particle_type,
            ggems::core::particles::ToKernelParticleType(
              ggems::core::particles::GGEMSParticleType::Unknown));

  EXPECT_EQ(record.status,
            ggems::core::particles::ToKernelParticleStatus(
              ggems::core::particles::GGEMSParticleStatus::Inactive));

  EXPECT_FLOAT_EQ(record.direction_x, 0.0F);
  EXPECT_FLOAT_EQ(record.direction_y, 0.0F);
  EXPECT_FLOAT_EQ(record.direction_z, 1.0F);
  EXPECT_EQ(record.energy_micro_eV, 0ULL);
  EXPECT_EQ(record.deposited_energy_micro_eV, 0ULL);
}

// =============================================================================
// =============================================================================

// Preserves numeric record-kind codes written by device kernels.
TEST(GGEMSObserverTypes, RecordKindsAreKernelCompatible) {
  using ggems::core::observer::GGEMSObserverRecordKind;
  using ggems::core::observer::ToKernelObserverRecordKind;

  EXPECT_EQ(ToKernelObserverRecordKind(GGEMSObserverRecordKind::Unknown), 0U);
  EXPECT_EQ(ToKernelObserverRecordKind(GGEMSObserverRecordKind::Source), 1U);
  EXPECT_EQ(ToKernelObserverRecordKind(GGEMSObserverRecordKind::Step), 2U);
  EXPECT_EQ(ToKernelObserverRecordKind(GGEMSObserverRecordKind::SecondaryStep),
            3U);
  EXPECT_EQ(ToKernelObserverRecordKind(GGEMSObserverRecordKind::Terminal), 4U);
  EXPECT_EQ(ToKernelObserverRecordKind(GGEMSObserverRecordKind::Anomaly), 5U);
}
