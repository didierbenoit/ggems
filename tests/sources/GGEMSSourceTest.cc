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
 * \brief Checks source behavior and observable contracts.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <optional>

#include <gtest/gtest.h>

#include "GGEMS/GGEMSTimeWindow.hh"
#include "GGEMS/GGEMSException.hh"
#include "GGEMS/particles/GGEMSParticleTypes.hh"
#include "GGEMS/sources/GGEMSSource.hh"
#include "GGEMS/sources/GGEMSSourceDescription.hh"
#include "GGEMS/sources/GGEMSSourceRunSnapshot.hh"
#include "GGEMS/sources/detail/GGEMSVoxelizedSource.hh"
#include "GGEMSVoxelizedSourceFixture.hh"
#include "GGEMS/sources/GGEMSSourceTypes.hh"
#include "GGEMS/sources/GGEMSSourceRecord.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/radioactivity/GGEMSRadionuclideDefinition.hh"
#include "GGEMS/radioactivity/GGEMSRadionuclideEmission.hh"
#include "GGEMS/sources/GGEMSEnergyDistribution.hh"
#include "GGEMS/sources/GGEMSSourcePopulation.hh"
#include "GGEMS/units/GGEMSActivityUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"
#include "GGEMS/units/GGEMSUnitConversion.hh"

// =============================================================================
// =============================================================================

[[nodiscard]] auto MakeTestRadionuclide(std::string canonical_name = "Test")
  -> std::shared_ptr<
    ggems::core::radioactivity::GGEMSRadionuclideDefinition const> {
  std::vector<ggems::core::radioactivity::GGEMSRadionuclideEmission> emissions;
  emissions.emplace_back(
    ggems::core::particles::GGEMSParticleType::Gamma, 1.0L,
    ggems::core::sources::GGEMSEnergyDistribution::BuildMono(1'000'000ULL));

  return std::make_shared<
    ggems::core::radioactivity::GGEMSRadionuclideDefinition const>(
    std::move(canonical_name), 10.0L, std::move(emissions));
}

// =============================================================================
// =============================================================================

namespace {

constexpr std::string_view k_population_finalized_diagnostic{
  "Cannot change GGEMSSource population mode after source initialization has "
  "been finalized."};

constexpr std::string_view k_energy_finalized_diagnostic{
  "Cannot change GGEMSSource energy after source initialization has been "
  "finalized."};

constexpr std::string_view k_activity_single_particle_diagnostic{
  "Cannot use single-particle configuration on an ActivityDriven "
  "GGEMSSource."};

template <typename Function>
auto ExpectGGEMSExceptionContaining(Function &&function,
                                    std::string_view expected) -> void {
  bool caught = false;

  try {
    std::forward<Function>(function)();
  } catch (ggems::core::GGEMSExceptionBase const &exception) {
    caught = true;
    EXPECT_NE(std::string_view{exception.what()}.find(expected),
              std::string_view::npos);
  }

  EXPECT_TRUE(caught);
}

} // namespace

// =============================================================================
// =============================================================================

auto ExpectSourceFramesEqual(
  ggems::core::sources::GGEMSSourceRecord const &actual,
  ggems::core::sources::GGEMSSourceRecord const &expected) -> void {
  EXPECT_FLOAT_EQ(actual.axis_x_x, expected.axis_x_x);
  EXPECT_FLOAT_EQ(actual.axis_x_y, expected.axis_x_y);
  EXPECT_FLOAT_EQ(actual.axis_x_z, expected.axis_x_z);

  EXPECT_FLOAT_EQ(actual.axis_y_x, expected.axis_y_x);
  EXPECT_FLOAT_EQ(actual.axis_y_y, expected.axis_y_y);
  EXPECT_FLOAT_EQ(actual.axis_y_z, expected.axis_y_z);

  EXPECT_FLOAT_EQ(actual.axis_z_x, expected.axis_z_x);
  EXPECT_FLOAT_EQ(actual.axis_z_y, expected.axis_z_y);
  EXPECT_FLOAT_EQ(actual.axis_z_z, expected.axis_z_z);
}

// =============================================================================
// =============================================================================

auto ExpectSourceRecordsEqual(
  ggems::core::sources::GGEMSSourceRecord const &actual,
  ggems::core::sources::GGEMSSourceRecord const &expected) -> void {
  EXPECT_EQ(actual.source_id, expected.source_id);
  EXPECT_EQ(actual.time_start_ps, expected.time_start_ps);
  EXPECT_EQ(actual.time_stop_ps, expected.time_stop_ps);
  EXPECT_EQ(actual.energy_micro_eV, expected.energy_micro_eV);

  EXPECT_EQ(actual.position_x_pm, expected.position_x_pm);
  EXPECT_EQ(actual.position_y_pm, expected.position_y_pm);
  EXPECT_EQ(actual.position_z_pm, expected.position_z_pm);

  EXPECT_EQ(actual.source_type, expected.source_type);
  EXPECT_EQ(actual.emitted_particle_type, expected.emitted_particle_type);
  EXPECT_EQ(actual.flags, expected.flags);
  EXPECT_EQ(actual.reserved_0, expected.reserved_0);

  EXPECT_FLOAT_EQ(actual.axis_x_x, expected.axis_x_x);
  EXPECT_FLOAT_EQ(actual.axis_x_y, expected.axis_x_y);
  EXPECT_FLOAT_EQ(actual.axis_x_z, expected.axis_x_z);

  EXPECT_FLOAT_EQ(actual.axis_y_x, expected.axis_y_x);
  EXPECT_FLOAT_EQ(actual.axis_y_y, expected.axis_y_y);
  EXPECT_FLOAT_EQ(actual.axis_y_z, expected.axis_y_z);

  EXPECT_FLOAT_EQ(actual.axis_z_x, expected.axis_z_x);
  EXPECT_FLOAT_EQ(actual.axis_z_y, expected.axis_z_y);
  EXPECT_FLOAT_EQ(actual.axis_z_z, expected.axis_z_z);

  EXPECT_EQ(actual.emission_geometry_type, expected.emission_geometry_type);
  EXPECT_EQ(actual.angular_distribution_type,
            expected.angular_distribution_type);
  EXPECT_EQ(actual.geometry_size_x_pm, expected.geometry_size_x_pm);
  EXPECT_EQ(actual.geometry_size_y_pm, expected.geometry_size_y_pm);
  EXPECT_EQ(actual.geometry_size_z_pm, expected.geometry_size_z_pm);
  EXPECT_EQ(actual.focus_position_x_pm, expected.focus_position_x_pm);
  EXPECT_EQ(actual.focus_position_y_pm, expected.focus_position_y_pm);
  EXPECT_EQ(actual.focus_position_z_pm, expected.focus_position_z_pm);
  EXPECT_FLOAT_EQ(actual.isotropic_cos_theta_lower,
                  expected.isotropic_cos_theta_lower);
  EXPECT_FLOAT_EQ(actual.isotropic_cos_theta_upper,
                  expected.isotropic_cos_theta_upper);
  EXPECT_FLOAT_EQ(actual.isotropic_phi_min_rad, expected.isotropic_phi_min_rad);
  EXPECT_FLOAT_EQ(actual.isotropic_phi_max_rad, expected.isotropic_phi_max_rad);
}

// =============================================================================
// =============================================================================

// Default and explicitly configured source state must remain consistent at
// the public boundary.
TEST(GGEMSSource, DefaultSourceIsAnalyticGammaPointSource) {
  ggems::core::sources::GGEMSSource source{};

  auto const &record = source.BuildRecord();

  EXPECT_EQ(record.source_type,
            ggems::core::sources::ToKernelSourceType(
              ggems::core::sources::GGEMSSourceType::Analytic));

  EXPECT_EQ(record.emitted_particle_type,
            ggems::core::particles::ToKernelParticleType(
              ggems::core::particles::GGEMSParticleType::Gamma));

  EXPECT_EQ(record.energy_micro_eV, 511'000'000'000ULL);

  EXPECT_EQ(record.time_start_ps, 0ULL);
  EXPECT_EQ(record.time_stop_ps, 0ULL);

  EXPECT_EQ(record.position_x_pm, 0LL);
  EXPECT_EQ(record.position_y_pm, 0LL);
  EXPECT_EQ(record.position_z_pm, 0LL);

  EXPECT_FLOAT_EQ(record.axis_x_x, 1.0F);
  EXPECT_FLOAT_EQ(record.axis_x_y, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_x_z, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_y_x, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_y_y, 1.0F);
  EXPECT_FLOAT_EQ(record.axis_y_z, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_z_x, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_z_y, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_z_z, 1.0F);
  EXPECT_EQ(record.emission_geometry_type,
            ggems::core::sources::ToKernelEmissionGeometryType(
              ggems::core::sources::GGEMSEmissionGeometryType::Point));
  EXPECT_EQ(record.angular_distribution_type,
            ggems::core::sources::ToKernelAngularDistributionType(
              ggems::core::sources::GGEMSAngularDistributionType::Fixed));
  EXPECT_EQ(record.geometry_size_x_pm, 0ULL);
  EXPECT_EQ(record.geometry_size_y_pm, 0ULL);
  EXPECT_EQ(record.geometry_size_z_pm, 0ULL);
  EXPECT_EQ(record.focus_position_x_pm, 0LL);
  EXPECT_EQ(record.focus_position_y_pm, 0LL);
  EXPECT_EQ(record.focus_position_z_pm, 0LL);
  EXPECT_FLOAT_EQ(record.isotropic_cos_theta_lower, -1.0F);
  EXPECT_FLOAT_EQ(record.isotropic_cos_theta_upper, 1.0F);
  EXPECT_FLOAT_EQ(record.isotropic_phi_min_rad, 0.0F);
  EXPECT_FLOAT_EQ(record.isotropic_phi_max_rad,
                  ggems::core::sources::k_isotropic_full_sphere_phi_max_rad);
}

// =============================================================================
// =============================================================================

// Default and explicitly configured source state must remain consistent at
// the public boundary.
TEST(GGEMSSource, PrimaryCountDefaultTo4096) {
  ggems::core::sources::GGEMSSource source{};

  EXPECT_EQ(source.GetPrimaryCount(), 4096ULL);
}

// =============================================================================
// =============================================================================

// Representation limits must remain exact and reject values that cannot be
// represented.
TEST(GGEMSSource, PrimaryCountIsFluentAndAcceptsWholeUint64Range) {
  ggems::core::sources::GGEMSSource source{};

  EXPECT_EQ(&source.SetPrimaryCount(17ULL), &source);
  EXPECT_EQ(source.GetPrimaryCount(), 17ULL);

  EXPECT_EQ(&source.SetPrimaryCount(0ULL), &source);
  EXPECT_EQ(source.GetPrimaryCount(), 0ULL);

  EXPECT_EQ(&source.SetPrimaryCount(std::numeric_limits<std::uint64_t>::max()),
            &source);
  EXPECT_EQ(source.GetPrimaryCount(),
            std::numeric_limits<std::uint64_t>::max());
}

// =============================================================================
// =============================================================================

// Default and explicitly configured source state must remain consistent at
// the public boundary.
TEST(GGEMSSource, PrimaryCountDoesNotAlterSourceRecord) {
  ggems::core::sources::GGEMSSource source{};

  auto record_before = source.BuildRecord();

  source.SetPrimaryCount(17ULL);

  auto record_after = source.BuildRecord();

  ExpectSourceRecordsEqual(record_after, record_before);
}

// =============================================================================
// =============================================================================

// Population modes must preserve absolute emission yields and their distinct
// ownership rules.
TEST(GGEMSSource, DefaultPopulationIsCountDriven) {
  using ggems::core::sources::GGEMSSourcePopulationMode;

  ggems::core::sources::GGEMSSource source{};

  EXPECT_EQ(source.GetPopulationMode(), GGEMSSourcePopulationMode::CountDriven);
  EXPECT_EQ(source.GetPrimaryCount(), 4096ULL);
}

// =============================================================================
// =============================================================================

// Published configuration must own its data and remain valid after the
// authoring inputs change.
TEST(GGEMSSource, BuildsOwnedActivityDrivenPopulationConfiguration) {
  using Configuration =
    ggems::core::sources::GGEMSActivityDrivenSourceConfiguration;
  using Definition = ggems::core::radioactivity::GGEMSRadionuclideDefinition;
  using Source = ggems::core::sources::GGEMSSource;

  constexpr long double k_activity_bq{12.5L};
  constexpr std::uint64_t k_reference_time_ps{37ULL};

  Source count_driven_source{};
  ExpectGGEMSExceptionContaining(
    [&count_driven_source] -> void {
      (void)count_driven_source.BuildActivityDrivenPopulationConfiguration();
    },
    "GGEMSSource is not configured in ActivityDriven mode.");

  auto radionuclide = MakeTestRadionuclide();
  auto replacement = MakeTestRadionuclide("Replacement");
  std::weak_ptr<Definition const> retained = radionuclide;
  auto const *definition_address = radionuclide.get();
  Configuration owned_configuration{};

  {
    Source source{};
    source.SetRadionuclide(
      radionuclide,
      ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
        .value(),
      k_reference_time_ps);

    owned_configuration = source.BuildActivityDrivenPopulationConfiguration();
    EXPECT_EQ(owned_configuration.radionuclide.get(), definition_address);
    EXPECT_EQ(
      owned_configuration.activity_at_reference_time,
      ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
        .value());
    EXPECT_EQ(owned_configuration.reference_time_ps, k_reference_time_ps);

    {
      auto editable_configuration = owned_configuration;
      editable_configuration.radionuclide = replacement;
      editable_configuration.activity_at_reference_time =
        ggems::units::MakeQuantity<ggems::units::Activity>(99.0L, "Bq").value();
      editable_configuration.reference_time_ps = 100ULL;

      auto const current_configuration =
        source.BuildActivityDrivenPopulationConfiguration();
      EXPECT_EQ(current_configuration.radionuclide.get(), definition_address);
      EXPECT_EQ(
        current_configuration.activity_at_reference_time,
        ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
          .value());
      EXPECT_EQ(current_configuration.reference_time_ps, k_reference_time_ps);
    }

    ExpectGGEMSExceptionContaining(
      [&source] -> void {
        source.SetRadionuclide(
          nullptr,
          ggems::units::MakeQuantity<ggems::units::Activity>(1.0L, "Bq")
            .value(),
          99ULL);
      },
      "ActivityDriven GGEMSSource requires a radionuclide definition.");
    EXPECT_EQ(owned_configuration.radionuclide.get(), definition_address);
    EXPECT_EQ(
      owned_configuration.activity_at_reference_time,
      ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
        .value());
    EXPECT_EQ(owned_configuration.reference_time_ps, k_reference_time_ps);

    EXPECT_NO_THROW(source.SetRadionuclide(
      replacement,
      ggems::units::MakeQuantity<ggems::units::Activity>(1.0L, "Bq").value(),
      0ULL));
    radionuclide.reset();
    EXPECT_FALSE(retained.expired());
  }

  EXPECT_FALSE(retained.expired());
  EXPECT_EQ(owned_configuration.radionuclide.get(), definition_address);
  EXPECT_EQ(
    owned_configuration.activity_at_reference_time,
    ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
      .value());
  EXPECT_EQ(owned_configuration.reference_time_ps, k_reference_time_ps);

  owned_configuration.radionuclide.reset();
  EXPECT_TRUE(retained.expired());
}

// =============================================================================
// =============================================================================

// Source populations must respect the exact run window and its persistent
// chronology.
TEST(GGEMSSource, CountDrivenPopulationAcceptsRunInitializationTimeDomains) {
  using ggems::core::GGEMSTimeWindow;
  using ggems::core::sources::GGEMSSourcePopulationMode;

  ggems::core::sources::GGEMSSource source{};
  source.SetPrimaryCount(17ULL);
  GGEMSTimeWindow const initial_time_window{
    .start_ps = 30ULL,
    .stop_ps = 40ULL,
  };

  EXPECT_NO_THROW(source.ValidatePopulationForRunInitialization(std::nullopt));
  EXPECT_EQ(source.GetPopulationMode(), GGEMSSourcePopulationMode::CountDriven);
  EXPECT_EQ(source.GetPrimaryCount(), 17ULL);

  EXPECT_NO_THROW(
    source.ValidatePopulationForRunInitialization(initial_time_window));
  EXPECT_EQ(source.GetPopulationMode(), GGEMSSourcePopulationMode::CountDriven);
  EXPECT_EQ(source.GetPrimaryCount(), 17ULL);
}

// =============================================================================
// =============================================================================

// Source populations must respect the exact run window and its persistent
// chronology.
TEST(GGEMSSource,
     ActivityDrivenPopulationValidatesRunInitializationTimeDomain) {
  using ggems::core::GGEMSTimeWindow;
  using ggems::core::sources::GGEMSSourcePopulationMode;

  constexpr long double k_activity_bq{12.5L};
  constexpr std::uint64_t k_reference_before_start_ps{20ULL};
  constexpr std::uint64_t k_window_start_ps{30ULL};
  constexpr std::uint64_t k_window_stop_ps{40ULL};
  constexpr std::uint64_t k_reference_after_start_ps{31ULL};

  auto radionuclide = MakeTestRadionuclide();
  ggems::core::sources::GGEMSSource source{};
  source.SetRadionuclide(
    radionuclide,
    ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
      .value(),
    k_reference_before_start_ps);
  GGEMSTimeWindow const empty_window{
    .start_ps = k_window_start_ps,
    .stop_ps = k_window_start_ps,
  };
  GGEMSTimeWindow const initial_time_window{
    .start_ps = k_window_start_ps,
    .stop_ps = k_window_stop_ps,
  };

  auto expect_configuration =
    [&](std::uint64_t expected_reference_time_ps) -> void {
    EXPECT_EQ(source.GetPopulationMode(),
              GGEMSSourcePopulationMode::ActivityDriven);
    auto const &configuration =
      source.BuildActivityDrivenPopulationConfiguration();
    EXPECT_EQ(configuration.radionuclide, radionuclide);
    EXPECT_EQ(
      configuration.activity_at_reference_time,
      ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
        .value());
    EXPECT_EQ(configuration.reference_time_ps, expected_reference_time_ps);
  };

  ExpectGGEMSExceptionContaining(
    [&source] -> void {
      source.ValidatePopulationForRunInitialization(std::nullopt);
    },
    "ActivityDriven GGEMSRun sources require a configured non-empty time "
    "schedule");
  expect_configuration(k_reference_before_start_ps);

  ExpectGGEMSExceptionContaining(
    [&source, &empty_window] -> void {
      source.ValidatePopulationForRunInitialization(empty_window);
    },
    "ActivityDriven GGEMSRun sources require a configured non-empty time "
    "schedule");
  expect_configuration(k_reference_before_start_ps);

  EXPECT_NO_THROW(
    source.ValidatePopulationForRunInitialization(initial_time_window));
  expect_configuration(k_reference_before_start_ps);

  EXPECT_NO_THROW(source.SetRadionuclide(
    radionuclide,
    ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
      .value(),
    k_window_start_ps));
  EXPECT_NO_THROW(
    source.ValidatePopulationForRunInitialization(initial_time_window));
  expect_configuration(k_window_start_ps);

  EXPECT_NO_THROW(source.SetRadionuclide(
    radionuclide,
    ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
      .value(),
    k_reference_after_start_ps));
  ExpectGGEMSExceptionContaining(
    [&source, &initial_time_window] -> void {
      source.ValidatePopulationForRunInitialization(initial_time_window);
    },
    "ActivityDriven source reference time must not follow the configured "
    "GGEMSRun start time");
  expect_configuration(k_reference_after_start_ps);
}

// =============================================================================
// =============================================================================

// Published configuration must own its data and remain valid after the
// authoring inputs change.
TEST(GGEMSSource, OwnsAtomicImmutableRadionuclideConfiguration) {
  using ggems::core::sources::GGEMSSourcePopulationMode;

  auto radionuclide = MakeTestRadionuclide();
  std::weak_ptr<ggems::core::radioactivity::GGEMSRadionuclideDefinition const>
    retained = radionuclide;
  auto const *definition_address = radionuclide.get();

  ggems::core::sources::GGEMSSource source{};
  EXPECT_EQ(
    &source.SetRadionuclide(
      radionuclide,
      ggems::units::MakeQuantity<ggems::units::Activity>(12.5L, "Bq").value(),
      37ULL),
    &source);
  radionuclide.reset();

  EXPECT_FALSE(retained.expired());
  EXPECT_EQ(source.GetPopulationMode(),
            GGEMSSourcePopulationMode::ActivityDriven);
  auto const &configuration =
    source.BuildActivityDrivenPopulationConfiguration();
  EXPECT_EQ(configuration.radionuclide.get(), definition_address);
  EXPECT_EQ(
    configuration.activity_at_reference_time,
    ggems::units::MakeQuantity<ggems::units::Activity>(12.5L, "Bq").value());
  EXPECT_EQ(configuration.reference_time_ps, 37ULL);
}

// =============================================================================
// =============================================================================

// An invalid update must leave the last usable source configuration intact.
TEST(GGEMSSource, RejectsNullRadionuclideWithoutChangingConfiguration) {
  auto radionuclide = MakeTestRadionuclide();
  ggems::core::sources::GGEMSSource source{};

  EXPECT_THROW(
    source.SetRadionuclide(
      nullptr,
      ggems::units::MakeQuantity<ggems::units::Activity>(1.0L, "Bq").value(),
      0ULL),
    ggems::core::GGEMSExceptionBase);
  EXPECT_EQ(source.GetPrimaryCount(), 4096ULL);

  source.SetRadionuclide(
    radionuclide,
    ggems::units::MakeQuantity<ggems::units::Activity>(3.0L, "Bq").value(),
    5ULL);
  auto const before = source.BuildActivityDrivenPopulationConfiguration();

  EXPECT_THROW(
    source.SetRadionuclide(
      nullptr,
      ggems::units::MakeQuantity<ggems::units::Activity>(1.0L, "Bq").value(),
      8ULL),
    ggems::core::GGEMSRecoverable);

  auto const after = source.BuildActivityDrivenPopulationConfiguration();
  EXPECT_EQ(after.radionuclide, before.radionuclide);
  EXPECT_EQ(after.activity_at_reference_time.value,
            before.activity_at_reference_time.value);
  EXPECT_EQ(after.reference_time_ps, before.reference_time_ps);
}

// =============================================================================
// =============================================================================

// Population modes must preserve absolute emission yields and their distinct
// ownership rules.
TEST(GGEMSSource, ActivityDrivenRejectsSingleParticleConfiguration) {
  constexpr std::array<double, 2U> k_energies{1.0, 2.0};
  constexpr std::array<double, 2U> k_weights{1.0, 1.0};

  ggems::core::sources::GGEMSSource source{};
  source.SetRadionuclide(
    MakeTestRadionuclide(),
    ggems::units::MakeQuantity<ggems::units::Activity>(1.0L, "Bq").value(),
    0ULL);

  EXPECT_THROW((void)source.GetPrimaryCount(), ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetPrimaryCount(1ULL), ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetEmittedParticleType(
                 ggems::core::particles::GGEMSParticleType::Electron),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetEnergyMicroElectronVolt(2'000'000ULL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetDiscreteEnergyLines(k_energies, k_weights, "keV"),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetRegularEnergySpectrum(k_energies, k_weights, "keV"),
               ggems::core::GGEMSExceptionBase);
  ExpectGGEMSExceptionContaining(
    [&source] -> void {
      source.LoadRegularEnergySpectrum(
        "activity-source-must-not-read-this-file.dat", "keV");
    },
    "single-particle configuration");
  EXPECT_THROW((void)source.GetEnergyDistribution(),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW((void)source.BuildRecord(), ggems::core::GGEMSExceptionBase);
  EXPECT_NO_THROW(source.Verbose());

  EXPECT_NO_THROW(
    source.SetPositionPicoMeter(1LL, 2LL, 3LL).SetDirection(1.0, 0.0, 0.0));
}

// =============================================================================
// =============================================================================

// Population modes must preserve absolute emission yields and their distinct
// ownership rules.
TEST(GGEMSSource, ExplicitlySwitchesBackToCountDrivenBeforeInitialization) {
  using ggems::core::sources::GGEMSSourcePopulationMode;

  ggems::core::sources::GGEMSSource source{};
  source.SetRadionuclide(
    MakeTestRadionuclide(),
    ggems::units::MakeQuantity<ggems::units::Activity>(1.0L, "Bq").value(),
    0ULL);

  EXPECT_EQ(&source.SetCountDrivenPopulation(19ULL), &source);
  EXPECT_EQ(source.GetPopulationMode(), GGEMSSourcePopulationMode::CountDriven);
  EXPECT_EQ(source.GetPrimaryCount(), 19ULL);
  EXPECT_NO_THROW(source
                    .SetEmittedParticleType(
                      ggems::core::particles::GGEMSParticleType::Electron)
                    .SetEnergyMicroElectronVolt(2'000'000ULL));
}

// =============================================================================
// =============================================================================

// Finalization must freeze the documented configuration while preserving
// permitted later updates.
TEST(GGEMSSource,
     DirectFinalizationFreezesPopulationAndEnergyButKeepsCountMutable) {
  auto radionuclide = MakeTestRadionuclide();
  ggems::core::sources::GGEMSSource source{};
  source.SetEnergyMicroElectronVolt(2'000'000ULL);

  source.FinalizeInitialization();

  ExpectGGEMSExceptionContaining(
    [&source] -> void { source.SetCountDrivenPopulation(7ULL); },
    k_population_finalized_diagnostic);
  ExpectGGEMSExceptionContaining(
    [&source, &radionuclide] -> void {
      source.SetRadionuclide(
        radionuclide,
        ggems::units::MakeQuantity<ggems::units::Activity>(1.0L, "Bq").value(),
        0ULL);
    },
    k_population_finalized_diagnostic);
  ExpectGGEMSExceptionContaining(
    [&source] -> void { source.SetEnergyMicroElectronVolt(3'000'000ULL); },
    k_energy_finalized_diagnostic);

  EXPECT_EQ(source.GetPopulationMode(),
            ggems::core::sources::GGEMSSourcePopulationMode::CountDriven);
  EXPECT_EQ(source.GetEnergyDistribution().GetMonoEnergyMicroElectronVolt(),
            2'000'000ULL);
  EXPECT_EQ(source.GetPrimaryCount(), 4096ULL);

  EXPECT_NO_THROW(source.SetPrimaryCount(17ULL));
  EXPECT_EQ(source.GetPrimaryCount(), 17ULL);
}

// =============================================================================
// =============================================================================

// Population modes must preserve absolute emission yields and their distinct
// ownership rules.
TEST(GGEMSSource,
     DirectActivityDrivenFinalizationPreservesConfigurationAndRejectsMutation) {
  auto radionuclide = MakeTestRadionuclide();
  auto replacement = MakeTestRadionuclide("Replacement");
  ggems::core::sources::GGEMSSource source{};
  source.SetRadionuclide(
    radionuclide,
    ggems::units::MakeQuantity<ggems::units::Activity>(12.5L, "Bq").value(),
    37ULL);

  source.FinalizeInitialization();

  ExpectGGEMSExceptionContaining(
    [&source] -> void { source.SetCountDrivenPopulation(7ULL); },
    k_population_finalized_diagnostic);
  ExpectGGEMSExceptionContaining(
    [&source, &replacement] -> void {
      source.SetRadionuclide(
        replacement,
        ggems::units::MakeQuantity<ggems::units::Activity>(12.5L, "Bq").value(),
        37ULL);
    },
    k_population_finalized_diagnostic);
  ExpectGGEMSExceptionContaining(
    [&source, &radionuclide] -> void {
      source.SetRadionuclide(
        radionuclide,
        ggems::units::MakeQuantity<ggems::units::Activity>(13.5L, "Bq").value(),
        37ULL);
    },
    k_population_finalized_diagnostic);
  ExpectGGEMSExceptionContaining(
    [&source, &radionuclide] -> void {
      source.SetRadionuclide(
        radionuclide,
        ggems::units::MakeQuantity<ggems::units::Activity>(12.5L, "Bq").value(),
        38ULL);
    },
    k_population_finalized_diagnostic);

  ExpectGGEMSExceptionContaining(
    [&source] -> void {
      source.SetEmittedParticleType(
        ggems::core::particles::GGEMSParticleType::Electron);
    },
    k_activity_single_particle_diagnostic);
  ExpectGGEMSExceptionContaining(
    [&source] -> void { source.SetEnergyMicroElectronVolt(2'000'000ULL); },
    k_activity_single_particle_diagnostic);
  ExpectGGEMSExceptionContaining(
    [&source] -> void { source.SetPrimaryCount(7ULL); },
    k_activity_single_particle_diagnostic);

  EXPECT_EQ(source.GetPopulationMode(),
            ggems::core::sources::GGEMSSourcePopulationMode::ActivityDriven);
  auto const &configuration =
    source.BuildActivityDrivenPopulationConfiguration();
  EXPECT_EQ(configuration.radionuclide, radionuclide);
  EXPECT_EQ(
    configuration.activity_at_reference_time,
    ggems::units::MakeQuantity<ggems::units::Activity>(12.5L, "Bq").value());
  EXPECT_EQ(configuration.reference_time_ps, 37ULL);
  EXPECT_NO_THROW(source.Verbose());
}

// =============================================================================
// =============================================================================

// Published configuration must own its data and remain valid after the
// authoring inputs change.
TEST(GGEMSSource, CopiesAndMovesActivityConfigurationByManagedOwnership) {
  auto radionuclide = MakeTestRadionuclide();
  ggems::core::sources::GGEMSSource source{};
  source.SetRadionuclide(
    radionuclide,
    ggems::units::MakeQuantity<ggems::units::Activity>(8.0L, "Bq").value(),
    9ULL);

  ggems::core::sources::GGEMSSource copied{source};
  auto const copied_configuration =
    copied.BuildActivityDrivenPopulationConfiguration();
  EXPECT_EQ(copied_configuration.radionuclide, radionuclide);
  EXPECT_EQ(
    copied_configuration.activity_at_reference_time,
    ggems::units::MakeQuantity<ggems::units::Activity>(8.0L, "Bq").value());

  ggems::core::sources::GGEMSSource moved{std::move(copied)};
  auto const moved_configuration =
    moved.BuildActivityDrivenPopulationConfiguration();
  EXPECT_EQ(moved_configuration.radionuclide, radionuclide);
  EXPECT_EQ(moved_configuration.reference_time_ps, 9ULL);
}

// =============================================================================
// =============================================================================

// Reachable invalid input must fail at its owning boundary instead of
// publishing unusable state.
TEST(GGEMSSource, RejectsZeroEnergy) {
  ggems::core::sources::GGEMSSource source{};

  EXPECT_THROW(source.SetEnergyMicroElectronVolt(0ULL),
               ggems::core::GGEMSExceptionBase);
}

// =============================================================================
// =============================================================================

// Source populations must respect the exact run window and its persistent
// chronology.
TEST(GGEMSSource, StandaloneRecordUsesCanonicalStaticTime) {
  ggems::core::sources::GGEMSSource source{};

  auto const record = source.BuildRecord();
  EXPECT_EQ(record.time_start_ps, 0ULL);
  EXPECT_EQ(record.time_stop_ps, 0ULL);
}

// =============================================================================
// =============================================================================

// Source orientation must remain normalized and right-handed, including
// nontrivial input directions.
TEST(GGEMSSource, RejectsZeroDirection) {
  ggems::core::sources::GGEMSSource source{};

  EXPECT_THROW(source.SetDirection(0.0F, 0.0F, 0.0F),
               ggems::core::GGEMSExceptionBase);
}

// =============================================================================
// =============================================================================

// Invalid values and unit spellings must fail instead of producing a
// canonical quantity.
TEST(GGEMSSource, RejectsNonFiniteDirectionComponents) {
  ggems::core::sources::GGEMSSource source{};

  auto nan = std::numeric_limits<double>::quiet_NaN();
  auto infinity = std::numeric_limits<double>::infinity();

  EXPECT_THROW(source.SetDirection(nan, 0.0F, 1.0F),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetDirection(0.0F, infinity, 1.0F),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetDirection(0.0F, 1.0F, -infinity),
               ggems::core::GGEMSExceptionBase);
}

// =============================================================================
// =============================================================================

// Fraction admission and normalization must preserve supported constituents
// and reject malformed totals.
TEST(GGEMSSource, NormalizesDirection) {
  ggems::core::sources::GGEMSSource source{};

  source.SetDirection(0.0, 0.0, 2.0);

  auto const record = source.BuildRecord();

  EXPECT_FLOAT_EQ(record.axis_z_x, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_z_y, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_z_z, 1.0F);
}

// =============================================================================
// =============================================================================

// Source orientation must remain normalized and right-handed, including
// nontrivial input directions.
TEST(GGEMSSource, SetDirectionBuildsAutomaticCtFrame) {
  ggems::core::sources::GGEMSSource source{};
  source.SetDirection(1.0, 0.0, 0.0);

  auto const record = source.BuildRecord();
  EXPECT_FLOAT_EQ(record.axis_x_x, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_x_y, 1.0F);
  EXPECT_FLOAT_EQ(record.axis_x_z, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_y_x, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_y_y, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_y_z, 1.0F);
  EXPECT_FLOAT_EQ(record.axis_z_x, 1.0F);
  EXPECT_FLOAT_EQ(record.axis_z_y, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_z_z, 0.0F);
}

// Source orientation must remain normalized and right-handed, including
// nontrivial input directions.
TEST(GGEMSSource, SetOrientationStoresValidatedCompleteFrame) {
  ggems::core::sources::GGEMSSource source{};
  source.SetOrientation({1.0, 0.0, 0.0}, {1.0, 0.0, 2.0});

  auto const record = source.BuildRecord();
  EXPECT_FLOAT_EQ(record.axis_x_x, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_x_y, 1.0F);
  EXPECT_FLOAT_EQ(record.axis_x_z, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_y_x, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_y_y, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_y_z, 1.0F);
  EXPECT_FLOAT_EQ(record.axis_z_x, 1.0F);
  EXPECT_FLOAT_EQ(record.axis_z_y, 0.0F);
  EXPECT_FLOAT_EQ(record.axis_z_z, 0.0F);
}

// Source orientation must remain normalized and right-handed, including
// nontrivial input directions.
TEST(GGEMSSource, RejectedOrientationDoesNotMutateExistingFrame) {
  ggems::core::sources::GGEMSSource source{};
  source.SetDirection(1.0, 0.0, 0.0);
  auto const before = source.BuildRecord();

  EXPECT_THROW(source.SetOrientation({0.0, 0.0, 1.0}, {0.001, 0.0, 1.0}),
               ggems::core::GGEMSExceptionBase);

  auto const after = source.BuildRecord();

  ExpectSourceFramesEqual(after, before);
}

// =============================================================================
// =============================================================================

// Published configuration must own its data and remain valid after the
// authoring inputs change.
TEST(GGEMSSource, BuildRecordReturnsIndependentOwnedSnapshots) {
  ggems::core::sources::GGEMSSource source{};

  source.SetAnalytic()
    .SetEmittedParticleType(ggems::core::particles::GGEMSParticleType::Gamma)
    .SetEnergyMicroElectronVolt(111'000'000'000ULL)
    .SetPositionPicoMeter(11LL, -22LL, 33LL)
    .SetDirection(1.0F, 0.0F, 0.0F);

  auto record_a = source.BuildRecord();

  source
    .SetEmittedParticleType(ggems::core::particles::GGEMSParticleType::Electron)
    .SetEnergyMicroElectronVolt(222'000'000'000ULL)
    .SetPositionPicoMeter(-44LL, 55LL, -66LL)
    .SetDirection(0.0F, -1.0F, 0.0F);

  auto record_b = source.BuildRecord();

  std::uint32_t analytic_source_type = ggems::core::sources::ToKernelSourceType(
    ggems::core::sources::GGEMSSourceType::Analytic);

  EXPECT_EQ(record_a.source_type, analytic_source_type);
  EXPECT_EQ(record_a.emitted_particle_type,
            ggems::core::particles::ToKernelParticleType(
              ggems::core::particles::GGEMSParticleType::Gamma));
  EXPECT_EQ(record_a.energy_micro_eV, 111'000'000'000ULL);
  EXPECT_EQ(record_a.time_start_ps, 0ULL);
  EXPECT_EQ(record_a.time_stop_ps, 0ULL);
  EXPECT_EQ(record_a.position_x_pm, 11LL);
  EXPECT_EQ(record_a.position_y_pm, -22LL);
  EXPECT_EQ(record_a.position_z_pm, 33LL);
  EXPECT_FLOAT_EQ(record_a.axis_x_x, 0.0F);
  EXPECT_FLOAT_EQ(record_a.axis_x_y, 1.0F);
  EXPECT_FLOAT_EQ(record_a.axis_x_z, 0.0F);
  EXPECT_FLOAT_EQ(record_a.axis_y_x, 0.0F);
  EXPECT_FLOAT_EQ(record_a.axis_y_y, 0.0F);
  EXPECT_FLOAT_EQ(record_a.axis_y_z, 1.0F);
  EXPECT_FLOAT_EQ(record_a.axis_z_x, 1.0F);
  EXPECT_FLOAT_EQ(record_a.axis_z_y, 0.0F);
  EXPECT_FLOAT_EQ(record_a.axis_z_z, 0.0F);

  EXPECT_EQ(record_b.source_type, analytic_source_type);
  EXPECT_EQ(record_b.emitted_particle_type,
            ggems::core::particles::ToKernelParticleType(
              ggems::core::particles::GGEMSParticleType::Electron));

  EXPECT_EQ(record_b.energy_micro_eV, 222'000'000'000ULL);
  EXPECT_EQ(record_b.time_start_ps, 0ULL);
  EXPECT_EQ(record_b.time_stop_ps, 0ULL);
  EXPECT_EQ(record_b.position_x_pm, -44LL);
  EXPECT_EQ(record_b.position_y_pm, 55LL);
  EXPECT_EQ(record_b.position_z_pm, -66LL);
  EXPECT_FLOAT_EQ(record_b.axis_x_x, 1.0F);
  EXPECT_FLOAT_EQ(record_b.axis_x_y, 0.0F);
  EXPECT_FLOAT_EQ(record_b.axis_x_z, 0.0F);
  EXPECT_FLOAT_EQ(record_b.axis_y_x, 0.0F);
  EXPECT_FLOAT_EQ(record_b.axis_y_y, 0.0F);
  EXPECT_FLOAT_EQ(record_b.axis_y_z, 1.0F);
  EXPECT_FLOAT_EQ(record_b.axis_z_x, 0.0F);
  EXPECT_FLOAT_EQ(record_b.axis_z_y, -1.0F);
  EXPECT_FLOAT_EQ(record_b.axis_z_z, 0.0F);
}

// =============================================================================
// =============================================================================

// Changing population mode must preserve the independently configured
// emission state.
TEST(GGEMSSource, ExecutionRecordPreservesSourceStateAcrossPopulationModes) {
  using ggems::core::particles::GGEMSParticleType;

  ggems::core::sources::GGEMSSource source{};
  source.SetEmittedParticleType(GGEMSParticleType::Electron)
    .SetEnergyMicroElectronVolt(123'456'000ULL)
    .SetBoxEmissionPicoMeter(11ULL, 13ULL, 17ULL)
    .SetPositionPicoMeter(101LL, -202LL, 303LL)
    .SetOrientation({1.0, 0.0, 0.0}, {0.0, 0.0, 1.0})
    .SetFocusedAngularDistributionPicoMeter(10'000LL, 20'000LL, -30'000LL);

  auto const count_driven_record = source.BuildRecord();
  ExpectSourceRecordsEqual(source.BuildExecutionRecord(), count_driven_record);

  auto expected_activity_record = count_driven_record;
  expected_activity_record.emitted_particle_type =
    ggems::core::particles::ToKernelParticleType(GGEMSParticleType::Unknown);
  expected_activity_record.energy_micro_eV = 0ULL;

  source.SetRadionuclide(
    MakeTestRadionuclide(),
    ggems::units::MakeQuantity<ggems::units::Activity>(7.5L, "Bq").value(),
    42ULL);
  auto const activity_driven_record = source.BuildExecutionRecord();

  ExpectSourceRecordsEqual(activity_driven_record, expected_activity_record);
  EXPECT_EQ(activity_driven_record.time_start_ps, 0ULL);
  EXPECT_EQ(activity_driven_record.time_stop_ps, 0ULL);
}

// =============================================================================
// =============================================================================

// Planar source shape changes must retain the authored support dimensions.
TEST(GGEMSSource, ConfiguresPointRectangleEllipseAndCircle) {
  using ggems::core::sources::FromKernelEmissionGeometryType;
  using ggems::core::sources::GGEMSEmissionGeometryType;

  ggems::core::sources::GGEMSSource source{};

  source.SetRectangleEmissionPicoMeter(40ULL, 20ULL);
  auto rectangle = source.BuildRecord();
  EXPECT_EQ(FromKernelEmissionGeometryType(rectangle.emission_geometry_type),
            GGEMSEmissionGeometryType::Rectangle);
  EXPECT_EQ(rectangle.geometry_size_x_pm, 40ULL);
  EXPECT_EQ(rectangle.geometry_size_y_pm, 20ULL);
  EXPECT_EQ(rectangle.geometry_size_z_pm, 0ULL);

  source.SetEllipseEmissionPicoMeter(30ULL, 10ULL);
  auto ellipse = source.BuildRecord();
  EXPECT_EQ(FromKernelEmissionGeometryType(ellipse.emission_geometry_type),
            GGEMSEmissionGeometryType::Ellipse);
  EXPECT_EQ(ellipse.geometry_size_x_pm, 30ULL);
  EXPECT_EQ(ellipse.geometry_size_y_pm, 10ULL);
  EXPECT_EQ(ellipse.geometry_size_z_pm, 0ULL);

  source.SetCircleEmissionPicoMeter(12ULL);
  auto circle = source.BuildRecord();
  EXPECT_EQ(FromKernelEmissionGeometryType(circle.emission_geometry_type),
            GGEMSEmissionGeometryType::Ellipse);
  EXPECT_EQ(circle.geometry_size_x_pm, 12ULL);
  EXPECT_EQ(circle.geometry_size_y_pm, 12ULL);
  EXPECT_EQ(circle.geometry_size_z_pm, 0ULL);

  source.SetPointEmission();
  auto point = source.BuildRecord();
  EXPECT_EQ(FromKernelEmissionGeometryType(point.emission_geometry_type),
            GGEMSEmissionGeometryType::Point);
  EXPECT_EQ(point.geometry_size_x_pm, 0ULL);
  EXPECT_EQ(point.geometry_size_y_pm, 0ULL);
  EXPECT_EQ(point.geometry_size_z_pm, 0ULL);
}

// =============================================================================
// =============================================================================

// An invalid update must leave the last usable source configuration intact.
TEST(GGEMSSource, RejectsInvalidEmissionDimensionsAtomically) {
  ggems::core::sources::GGEMSSource source{};
  source.SetRectangleEmissionPicoMeter(40ULL, 20ULL);
  auto const before = source.BuildRecord();

  EXPECT_THROW(source.SetRectangleEmissionPicoMeter(0ULL, 20ULL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetEllipseEmissionPicoMeter(10ULL, 0ULL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetCircleEmissionPicoMeter(0ULL),
               ggems::core::GGEMSExceptionBase);

  ExpectSourceRecordsEqual(source.BuildRecord(), before);
}

// =============================================================================
// =============================================================================

// Source support and angular bounds must preserve the authored geometry and
// endpoint conventions.
TEST(GGEMSSource, ConfiguresAngularDistributionsAndCanonicalizesFocus) {
  using ggems::core::sources::FromKernelAngularDistributionType;
  using ggems::core::sources::GGEMSAngularDistributionType;

  ggems::core::sources::GGEMSSource source{};
  source.SetPositionPicoMeter(10LL, 20LL, 30LL)
    .SetFocusedAngularDistributionPicoMeter(40LL, 50LL, 60LL);

  auto focused = source.BuildRecord();
  EXPECT_EQ(
    FromKernelAngularDistributionType(focused.angular_distribution_type),
    GGEMSAngularDistributionType::Focused);
  EXPECT_EQ(focused.focus_position_x_pm, 40LL);
  EXPECT_EQ(focused.focus_position_y_pm, 50LL);
  EXPECT_EQ(focused.focus_position_z_pm, 60LL);

  source.SetIsotropicAngularDistribution();
  auto isotropic = source.BuildRecord();
  EXPECT_EQ(
    FromKernelAngularDistributionType(isotropic.angular_distribution_type),
    GGEMSAngularDistributionType::Isotropic);
  EXPECT_EQ(isotropic.focus_position_x_pm, 0LL);
  EXPECT_EQ(isotropic.focus_position_y_pm, 0LL);
  EXPECT_EQ(isotropic.focus_position_z_pm, 0LL);

  source.SetFixedAngularDistribution();
  auto fixed = source.BuildRecord();
  EXPECT_EQ(FromKernelAngularDistributionType(fixed.angular_distribution_type),
            GGEMSAngularDistributionType::Fixed);
}

// =============================================================================
// =============================================================================

// Source support and angular bounds must preserve the authored geometry and
// endpoint conventions.
TEST(GGEMSSource, RejectsDegenerateFocusedConfigurations) {
  ggems::core::sources::GGEMSSource point{};

  EXPECT_THROW(point.SetFocusedAngularDistributionPicoMeter(0LL, 0LL, 0LL),
               ggems::core::GGEMSExceptionBase);

  ggems::core::sources::GGEMSSource rectangle{};
  rectangle.SetRectangleEmissionPicoMeter(10'000ULL, 20'000ULL);

  EXPECT_THROW(
    rectangle.SetFocusedAngularDistributionPicoMeter(10LL, 20LL, 0LL),
    ggems::core::GGEMSExceptionBase);

  EXPECT_NO_THROW(
    rectangle.SetFocusedAngularDistributionPicoMeter(10LL, 20LL, 1'000LL));
}

// =============================================================================
// =============================================================================

// Moving a source must preserve its independently selected angular
// distribution.
TEST(GGEMSSource, PoseChangesDoNotSelectAnotherAngularMode) {
  ggems::core::sources::GGEMSSource source{};
  source.SetIsotropicAngularDistribution()
    .SetDirection(1.0, 0.0, 0.0)
    .SetOrientation({0.0, 1.0, 0.0}, {0.0, 0.0, 1.0});

  EXPECT_EQ(ggems::core::sources::FromKernelAngularDistributionType(
              source.BuildRecord().angular_distribution_type),
            ggems::core::sources::GGEMSAngularDistributionType::Isotropic);
}

// =============================================================================
// =============================================================================

// Source support and angular bounds must preserve the authored geometry and
// endpoint conventions.
TEST(GGEMSSource, ConfiguresCanonicalVolumeDimensionsAndSwitching) {
  using ggems::core::sources::FromKernelEmissionGeometryType;
  using ggems::core::sources::GGEMSEmissionGeometryType;

  ggems::core::sources::GGEMSSource source{};

  source.SetBoxEmissionPicoMeter(40ULL, 20ULL, 10ULL);
  auto const box = source.BuildRecord();
  EXPECT_EQ(FromKernelEmissionGeometryType(box.emission_geometry_type),
            GGEMSEmissionGeometryType::Box);
  EXPECT_EQ(box.geometry_size_x_pm, 40ULL);
  EXPECT_EQ(box.geometry_size_y_pm, 20ULL);
  EXPECT_EQ(box.geometry_size_z_pm, 10ULL);

  source.SetSphereEmissionPicoMeter(12ULL);
  auto const sphere = source.BuildRecord();
  EXPECT_EQ(FromKernelEmissionGeometryType(sphere.emission_geometry_type),
            GGEMSEmissionGeometryType::Sphere);
  EXPECT_EQ(sphere.geometry_size_x_pm, 12ULL);
  EXPECT_EQ(sphere.geometry_size_y_pm, 12ULL);
  EXPECT_EQ(sphere.geometry_size_z_pm, 12ULL);

  source.SetCylinderEmissionPicoMeter(14ULL, 30ULL);
  auto const cylinder = source.BuildRecord();
  EXPECT_EQ(FromKernelEmissionGeometryType(cylinder.emission_geometry_type),
            GGEMSEmissionGeometryType::Cylinder);
  EXPECT_EQ(cylinder.geometry_size_x_pm, 14ULL);
  EXPECT_EQ(cylinder.geometry_size_y_pm, 14ULL);
  EXPECT_EQ(cylinder.geometry_size_z_pm, 30ULL);

  source.SetCircleEmissionPicoMeter(8ULL);
  auto const circle = source.BuildRecord();
  EXPECT_EQ(FromKernelEmissionGeometryType(circle.emission_geometry_type),
            GGEMSEmissionGeometryType::Ellipse);
  EXPECT_EQ(circle.geometry_size_x_pm, 8ULL);
  EXPECT_EQ(circle.geometry_size_y_pm, 8ULL);
  EXPECT_EQ(circle.geometry_size_z_pm, 0ULL);
}

// =============================================================================
// =============================================================================

// An invalid update must leave the last usable source configuration intact.
TEST(GGEMSSource, RejectsInvalidVolumeDimensionsAtomically) {
  ggems::core::sources::GGEMSSource source{};
  source.SetRectangleEmissionPicoMeter(40ULL, 20ULL);
  auto const before = source.BuildRecord();

  EXPECT_THROW(source.SetBoxEmissionPicoMeter(0ULL, 20ULL, 10ULL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetBoxEmissionPicoMeter(40ULL, 0ULL, 10ULL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetBoxEmissionPicoMeter(40ULL, 20ULL, 0ULL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetSphereEmissionPicoMeter(0ULL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetCylinderEmissionPicoMeter(0ULL, 10ULL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetCylinderEmissionPicoMeter(10ULL, 0ULL),
               ggems::core::GGEMSExceptionBase);

  ExpectSourceRecordsEqual(source.BuildRecord(), before);
}

// =============================================================================
// =============================================================================

// Source support and angular bounds must preserve the authored geometry and
// endpoint conventions.
TEST(GGEMSSource, ConfiguresBoundedAndCanonicalFullSphereIsotropicDomains) {
  constexpr long double k_pi{std::numbers::pi_v<long double>};
  using ggems::units::MakeRadians;

  ggems::core::sources::GGEMSSource source{};
  source.SetIsotropicAngularDistribution(
    MakeRadians(0.0L), MakeRadians(0.5L * k_pi), MakeRadians(-0.5L * k_pi),
    MakeRadians(0.5L * k_pi));

  auto const bounded = source.BuildRecord();
  EXPECT_NEAR(bounded.isotropic_cos_theta_lower, 0.0F,
              std::numeric_limits<float>::epsilon());
  EXPECT_FLOAT_EQ(bounded.isotropic_cos_theta_upper, 1.0F);
  EXPECT_FLOAT_EQ(bounded.isotropic_phi_min_rad,
                  static_cast<float>(-0.5L * k_pi));
  EXPECT_FLOAT_EQ(bounded.isotropic_phi_max_rad,
                  static_cast<float>(0.5L * k_pi));
  EXPECT_EQ(bounded.focus_position_x_pm, 0LL);
  EXPECT_EQ(bounded.focus_position_y_pm, 0LL);
  EXPECT_EQ(bounded.focus_position_z_pm, 0LL);

  source.SetIsotropicAngularDistribution(MakeRadians(0.0L), MakeRadians(k_pi),
                                         MakeRadians(0.0L),
                                         MakeRadians(2.0L * k_pi));
  auto const explicit_full_sphere = source.BuildRecord();

  ggems::core::sources::GGEMSSource no_argument{};
  no_argument.SetIsotropicAngularDistribution();
  auto const canonical_full_sphere = no_argument.BuildRecord();

  EXPECT_FLOAT_EQ(explicit_full_sphere.isotropic_cos_theta_lower,
                  canonical_full_sphere.isotropic_cos_theta_lower);
  EXPECT_FLOAT_EQ(explicit_full_sphere.isotropic_cos_theta_upper,
                  canonical_full_sphere.isotropic_cos_theta_upper);
  EXPECT_FLOAT_EQ(explicit_full_sphere.isotropic_phi_min_rad,
                  canonical_full_sphere.isotropic_phi_min_rad);
  EXPECT_FLOAT_EQ(explicit_full_sphere.isotropic_phi_max_rad,
                  canonical_full_sphere.isotropic_phi_max_rad);
}

// =============================================================================
// =============================================================================

// An invalid update must leave the last usable source configuration intact.
TEST(GGEMSSource, RejectsInvalidOrCollapsedAngularDomainsAtomically) {
  constexpr long double k_pi{std::numbers::pi_v<long double>};
  using ggems::units::MakeRadians;

  ggems::core::sources::GGEMSSource source{};
  source.SetIsotropicAngularDistribution(MakeRadians(0.1L), MakeRadians(1.0L),
                                         MakeRadians(-1.0L), MakeRadians(1.0L));
  auto const before = source.BuildRecord();
  long double const nan = std::numeric_limits<long double>::quiet_NaN();
  long double const infinity = std::numeric_limits<long double>::infinity();

  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 MakeRadians(nan), MakeRadians(1.0L), MakeRadians(0.0L),
                 MakeRadians(1.0L)),
               std::bad_expected_access<ggems::units::UnitConversionError>);
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 MakeRadians(0.0L), MakeRadians(infinity), MakeRadians(0.0L),
                 MakeRadians(1.0L)),
               std::bad_expected_access<ggems::units::UnitConversionError>);
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 MakeRadians(-0.1L), MakeRadians(1.0L), MakeRadians(0.0L),
                 MakeRadians(1.0L)),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 MakeRadians(1.0L), MakeRadians(1.0L), MakeRadians(0.0L),
                 MakeRadians(1.0L)),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 MakeRadians(0.0L), MakeRadians(k_pi + 0.1L), MakeRadians(0.0L),
                 MakeRadians(1.0L)),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 MakeRadians(0.0L), MakeRadians(1.0L), MakeRadians(1.0L),
                 MakeRadians(1.0L)),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 MakeRadians(0.0L), MakeRadians(1.0L), MakeRadians(0.0L),
                 MakeRadians((2.0L * k_pi) + 0.1L)),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 MakeRadians(0.0L), MakeRadians(1.0L), MakeRadians(1.0L),
                 MakeRadians(std::nextafter(1.0L, 2.0L))),
               ggems::core::GGEMSExceptionBase);

  ExpectSourceRecordsEqual(source.BuildRecord(), before);
}

// =============================================================================
// =============================================================================

// Source support and angular bounds must preserve the authored geometry and
// endpoint conventions.
TEST(GGEMSSource, CanonicalFullTurnBoundsPreserveDegreeAndRadianInputs) {
  using ggems::units::MakeDegrees;
  using ggems::units::MakeRadians;
  ggems::core::sources::GGEMSSource source{};
  source.SetIsotropicAngularDistribution();
  auto const canonical = source.BuildRecord();
  source.SetIsotropicAngularDistribution(MakeDegrees(0.0L), MakeDegrees(180.0L),
                                         MakeDegrees(0.0L),
                                         MakeDegrees(360.0L));
  ExpectSourceRecordsEqual(source.BuildRecord(), canonical);
  source.SetIsotropicAngularDistribution(
    MakeRadians(0.0L), MakeRadians(std::numbers::pi_v<long double>),
    MakeRadians(0.0L), MakeRadians(2.0L * std::numbers::pi_v<long double>));
  ExpectSourceRecordsEqual(source.BuildRecord(), canonical);
  for (long double const minimum : {-180.0L, -90.0L}) {
    EXPECT_NO_THROW(source.SetIsotropicAngularDistribution(
      MakeDegrees(0.0L), MakeDegrees(180.0L), MakeDegrees(minimum),
      MakeDegrees(minimum + 360.0L)));
  }
}

// =============================================================================
// =============================================================================

// Representation limits must remain exact and reject values that cannot be
// represented.
TEST(GGEMSSource, RejectsCanonicalAngularOverflowAndExcessTicksAtomically) {
  using ggems::units::Angle;
  using ggems::units::MakeDegrees;
  auto constexpr half_turn = MakeDegrees(180.0L);
  auto constexpr full_turn = MakeDegrees(360.0L);
  ggems::core::sources::GGEMSSource source{};
  source.SetIsotropicAngularDistribution();
  auto const before = source.BuildRecord();
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 Angle{}, Angle{half_turn.value + 1}, Angle{}, full_turn),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 Angle{}, half_turn, Angle{}, Angle{full_turn.value + 1}),
               ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source.SetIsotropicAngularDistribution(
                 Angle{}, half_turn,
                 Angle{std::numeric_limits<std::int64_t>::min()},
                 Angle{std::numeric_limits<std::int64_t>::max()}),
               ggems::core::GGEMSExceptionBase);
  ExpectSourceRecordsEqual(source.BuildRecord(), before);
}

// =============================================================================
// =============================================================================

// Source support and angular bounds must preserve the authored geometry and
// endpoint conventions.
TEST(GGEMSSource, RejectsFocusedTargetsInsideVolumeSupport) {
  ggems::core::sources::GGEMSSource box{};
  box.SetBoxEmissionPicoMeter(100ULL, 80ULL, 60ULL);
  EXPECT_THROW(box.SetFocusedAngularDistributionPicoMeter(0LL, 0LL, 0LL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_NO_THROW(
    box.SetFocusedAngularDistributionPicoMeter(1'000LL, 0LL, 0LL));

  ggems::core::sources::GGEMSSource sphere{};
  sphere.SetSphereEmissionPicoMeter(100ULL);
  EXPECT_THROW(sphere.SetFocusedAngularDistributionPicoMeter(50LL, 0LL, 0LL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_NO_THROW(
    sphere.SetFocusedAngularDistributionPicoMeter(1'000LL, 0LL, 0LL));

  ggems::core::sources::GGEMSSource cylinder{};
  cylinder.SetCylinderEmissionPicoMeter(100ULL, 200ULL);
  EXPECT_THROW(cylinder.SetFocusedAngularDistributionPicoMeter(0LL, 0LL, 100LL),
               ggems::core::GGEMSExceptionBase);
  EXPECT_NO_THROW(
    cylinder.SetFocusedAngularDistributionPicoMeter(0LL, 0LL, 1'000LL));
}

// =============================================================================
// =============================================================================

// Source orientation must remain normalized and right-handed, including
// nontrivial input directions.
TEST(GGEMSSource, RejectedDirectionMovingFocusedBoxPreservesRecord) {
  ggems::core::sources::GGEMSSource source{};
  source.SetBoxEmissionPicoMeter(100ULL, 2ULL, 2ULL)
    .SetFocusedAngularDistributionPicoMeter(0LL, 40LL, 0LL);
  auto const before = source.BuildRecord();

  EXPECT_THROW(source.SetDirection(1.0, 0.0, 0.0),
               ggems::core::GGEMSExceptionBase);

  ExpectSourceRecordsEqual(source.BuildRecord(), before);
}

// =============================================================================
// =============================================================================

TEST(GGEMSSource, VoxelizedUnitsPreserveSpatialMassAndNormalizeOnlyOnce) {
  using namespace ggems::core;
  using namespace ggems::units;
  ggems::test::GGEMSVoxelizedSourceFixture const files;
  auto const definition = MakeTestRadionuclide();

  for (std::string_view unit : {"Bq/mL", "Bq/voxel", "Relative"}) {
    SCOPED_TRACE(unit);
    sources::GGEMSSource source;
    source.SetPrimaryCount(17U).SetEnergyMicroElectronVolt(123U);
    EXPECT_EQ(&source.SetVoxelized(files.GetHeaderPath(), unit), &source);
    EXPECT_EQ(source.GetPrimaryCount(), 17U);
    auto const record = source.BuildRecord();
    EXPECT_EQ(record.source_type,
              sources::ToKernelSourceType(sources::GGEMSSourceType::Voxelized));
    EXPECT_EQ(record.energy_micro_eV, 123U);

    ASSERT_TRUE(source.GetVoxelizedSource());
    auto const &map = *source.GetVoxelizedSource();
    ASSERT_EQ(map.aliases.size(), 2U);
    EXPECT_EQ(map.unit, unit);
    EXPECT_EQ(map.spacing, (std::array{2_mm, 5_mm, 10_mm}));
    // Each column has 2^32 tickets. Count all paths to each original cell.
    constexpr auto tickets = 1ULL << 32U;
    std::array<std::uint64_t, 8> mass{};
    for (auto const &column : map.aliases) {
      mass.at(column.flat) += column.threshold;
      mass.at(column.alternate) += tickets - column.threshold;
    }
    EXPECT_EQ(mass, (std::array<std::uint64_t, 8>{0, tickets / 2, 0, 0,
                                                  3 * tickets / 2, 0, 0, 0}));

    if (unit == "Relative") {
      EXPECT_FALSE(map.activity);
      EXPECT_THROW(source.SetRadionuclide(definition), GGEMSRecoverable);
      source.SetRadionuclide(definition, 100_MBq, 0U);
    } else {
      EXPECT_EQ(&source.SetRadionuclide(definition), &source);
    }
    auto const population = source.BuildActivityDrivenPopulationConfiguration();
    EXPECT_EQ(population.reference_time_ps, 0U);
    // Each 2 x 5 x 10 mm cell occupies 0.1 mL.
    EXPECT_EQ(population.activity_at_reference_time,
              unit == "Relative" ? 100_MBq : (unit == "Bq/mL" ? 4_Bq : 40_Bq));
    auto const description = sources::DescribeSource(source);
    EXPECT_TRUE(description.contains("Voxelized"));
    EXPECT_TRUE(description.contains(unit));
    EXPECT_TRUE(description.contains("2 x 2 x 2"));
    EXPECT_TRUE(description.contains("Active voxels: 2"));
    EXPECT_TRUE(description.contains("Spacing:"));
    EXPECT_TRUE(description.contains("Activity at reference time:"));
    EXPECT_FALSE(description.contains("Emission: Point"));
  }

  ggems::test::GGEMSVoxelizedSourceFixture const small{
    {2, 1, 1}, "1 1 1", std::array{0.0004F, 0.0004F}};
  sources::GGEMSSource source;
  source.SetVoxelized(small.GetHeaderPath(), "Bq/voxel")
    .SetRadionuclide(definition);
  EXPECT_EQ(source.BuildActivityDrivenPopulationConfiguration()
              .activity_at_reference_time,
            1_mBq);
}

// =============================================================================
// =============================================================================

TEST(GGEMSSource, VoxelizedConcentrationRoundsHalfMilliBecquerelsUp) {
  using namespace ggems::core;
  using namespace ggems::units;
  auto const definition = MakeTestRadionuclide();
  std::array const cases{
    std::pair{std::nextafter(0.5F, 0.0F), 0_mBq},
    std::pair{0.5F, 1_mBq},
    std::pair{std::nextafter(0.5F, 1.0F), 1_mBq},
    std::pair{31.5F, 32_mBq},
  };
  for (auto const &[concentration, expected] : cases) {
    SCOPED_TRACE(concentration);
    ggems::test::GGEMSVoxelizedSourceFixture const files{
      {1, 1, 1}, "1 1 1", std::array{concentration}};
    sources::GGEMSSource source;
    source.SetVoxelized(files.GetHeaderPath(), "Bq/mL")
      .SetRadionuclide(definition);
    EXPECT_EQ(source.BuildActivityDrivenPopulationConfiguration()
                .activity_at_reference_time,
              expected);
  }
}

// =============================================================================
// =============================================================================

TEST(GGEMSSource, VoxelizedReconfigurationKeepsOneActivityAuthority) {
  using namespace ggems::core;
  using namespace ggems::units;
  ggems::test::GGEMSVoxelizedSourceFixture const files;
  auto const path = files.GetHeaderPath();
  auto const definition = MakeTestRadionuclide();
  sources::GGEMSSource source;
  EXPECT_THROW(source.SetRadionuclide(definition), GGEMSRecoverable);
  source.SetVoxelized(path, "Bq/mL")
    .SetRadionuclide(definition, 10U)
    .SetParticleOverride(particles::GGEMSParticleType::Aionino);
  EXPECT_THROW(source.ValidatePopulationForRunInitialization(
                 GGEMSTimeWindow{.start_ps = 9U, .stop_ps = 11U}),
               GGEMSRecoverable);
  EXPECT_THROW(source.SetRadionuclide(definition, 4_Bq, 10U), GGEMSRecoverable);
  EXPECT_THROW(source.SetVoxelized(path, "Relative"), GGEMSRecoverable);
  EXPECT_THROW(source.SetAnalytic(), GGEMSRecoverable);
  EXPECT_TRUE(
    source.BuildActivityDrivenPopulationConfiguration().aionino_override);

  source.SetVoxelized(path, "Bq/voxel");
  auto const population = source.BuildActivityDrivenPopulationConfiguration();
  EXPECT_EQ(population.activity_at_reference_time, 40_Bq);
  EXPECT_EQ(population.reference_time_ps, 10U);
  EXPECT_TRUE(population.aionino_override);
  source.SetRadionuclide(definition);
  EXPECT_FALSE(
    source.BuildActivityDrivenPopulationConfiguration().aionino_override);

  source.SetCountDrivenPopulation(0U)
    .SetVoxelized(path, "Relative")
    .SetRadionuclide(definition, 99_Bq, 0U);
  EXPECT_THROW(source.SetVoxelized(path, "Bq/mL"), GGEMSRecoverable);
  EXPECT_EQ(source.BuildActivityDrivenPopulationConfiguration()
              .activity_at_reference_time,
            99_Bq);
  source.SetCountDrivenPopulation(8U).SetAnalytic().SetSphereEmissionPicoMeter(
    4);
  EXPECT_FALSE(source.GetVoxelizedSource());
  EXPECT_THROW(source.SetRadionuclide(definition), GGEMSRecoverable);
}

// =============================================================================
// =============================================================================

TEST(GGEMSSource, InvalidVoxelizedInputDoesNotReplaceAValidMap) {
  using namespace ggems::core;
  using ggems::test::GGEMSVoxelizedSourceFixture;
  GGEMSVoxelizedSourceFixture const files;
  auto const path = files.GetHeaderPath();
  sources::GGEMSSource source;
  source.SetVoxelized(path, "Bq/mL").SetRadionuclide(MakeTestRadionuclide());
  auto const original = source.GetVoxelizedSource();
  auto const reject = [&](std::filesystem::path const &input,
                          std::string_view unit = "Bq/mL") -> void {
    EXPECT_THROW(source.SetVoxelized(input, unit), GGEMSRecoverable);
  };
  reject(path, "Bq/label");
  reject(path, "Bq/ml");
  reject(path, "");
  for (float value :
       {-1.0F, std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::max(), std::numeric_limits<float>::min()}) {
    SCOPED_TRACE(value);
    GGEMSVoxelizedSourceFixture const invalid{
      {2, 1, 1}, "1 1 1", std::array{1.0F, value}};
    reject(invalid.GetHeaderPath());
  }
  GGEMSVoxelizedSourceFixture const empty{
    {1, 1, 1}, "2 5 10", std::array{0.0F}};
  reject(empty.GetHeaderPath());

  std::ifstream input(path);
  std::string header;
  ASSERT_TRUE(std::getline(input, header, '\0'));
  input.close();
  for (auto const &[field, replacement] :
       std::array<std::pair<std::string_view, std::string_view>, 14>{
         {{"NDims = 3", "NDims = 2"},
          {"MET_FLOAT", "MET_USHORT"},
          {"BinaryData = True", "BinaryData = False"},
          {"ByteOrderMSB = False", "ByteOrderMSB = True"},
          {"CompressedData = False", "CompressedData = True"},
          {"2 2 2", "0 2 2"},
          {"2 2 2", "4294967295 4294967295 2"},
          {"2 5 10", "0.0000000001 5 10"},
          {"2 5 10", "-2 5 10"},
          {"2 5 10", "2 5 10\nOffset = 1 0 0"},
          {"2 5 10", "2 5 10\nPosition = 0 0 1"},
          {"2 5 10", "2 5 10\nTransformMatrix = 0 1 0 1 0 0 0 0 1"},
          {"2 5 10", "2 5 10\nElementNumberOfChannels = 2"},
          {"emission map.raw", "LOCAL"}}}) {
    SCOPED_TRACE(replacement);
    auto invalid = header;
    invalid.replace(header.find(field), field.size(), replacement);
    ASSERT_TRUE(std::ofstream(path, std::ios::binary) << invalid);
    reject(path);
  }
  ASSERT_TRUE(std::ofstream(path, std::ios::binary) << header);
  for (auto size : {31U, 33U}) {
    std::filesystem::resize_file(files.GetRawPath(), size);
    reject(path);
  }
  std::filesystem::remove(files.GetRawPath());
  reject(path);
  EXPECT_EQ(source.GetVoxelizedSource(), original);
  EXPECT_EQ(source.BuildActivityDrivenPopulationConfiguration()
              .activity_at_reference_time.value,
            4'000U);
  EXPECT_NO_THROW(static_cast<void>(source.BuildExecutionRecord()));
}

// =============================================================================
// =============================================================================

TEST(GGEMSSource, VoxelizedPoseOwnershipAndFinalization) {
  using namespace ggems::core;
  using namespace ggems::units;
  ggems::test::GGEMSVoxelizedSourceFixture const files;
  sources::GGEMSSource source;
  source.SetVoxelized(files.GetHeaderPath(), "Relative");
  auto const snapshot = sources::BuildSourceRunSnapshot(source);
  auto const original = sources::DescribeSourceRunSlot(0U, snapshot);
  EXPECT_TRUE(original.contains("Voxelized"));
  EXPECT_TRUE(original.contains("Relative"));
  EXPECT_FALSE(original.contains("Emission: Point"));
  auto copy = source;
  sources::GGEMSSource moved{std::move(copy)};
  sources::GGEMSSource assigned;
  assigned = moved;
  sources::GGEMSSource receiver;
  receiver = std::move(assigned);
  source.SetAnalytic();
  EXPECT_FALSE(source.GetVoxelizedSource());
  ASSERT_TRUE(receiver.GetVoxelizedSource());

  // A 3 mm target is outside the X half width but inside the Y half width.
  receiver.SetFocusedAngularDistributionPicoMeter(3'000'000'000LL, 0, 0);
  auto const before = receiver.BuildRecord();
  EXPECT_THROW(receiver.SetRotation(0_deg, 0_deg, 90_deg), GGEMSRecoverable);
  ExpectSourceRecordsEqual(receiver.BuildRecord(), before);
  receiver.SetFixedAngularDistribution().SetDirection(1, 0, 0).SetRotation(
    90_deg, 90_deg, MakeRadians(std::numbers::pi_v<long double> / 2));
  auto const rotated = receiver.BuildRecord();
  EXPECT_FLOAT_EQ(rotated.axis_x_z, -1.0F);
  EXPECT_FLOAT_EQ(rotated.axis_y_y, 1.0F);
  EXPECT_FLOAT_EQ(rotated.axis_z_x, 1.0F);
  receiver.SetOrientation({0, 0, 1}, {0, 1, 0});
  ExpectSourceFramesEqual(receiver.BuildRecord(), before);

  receiver.FinalizeInitialization();
  EXPECT_THROW(receiver.SetVoxelized(files.GetHeaderPath(), "Relative"),
               GGEMSRecoverable);
  EXPECT_THROW(receiver.SetAnalytic(), GGEMSRecoverable);
  EXPECT_THROW(receiver.SetPointEmission(), GGEMSRecoverable);
  EXPECT_THROW(receiver.SetRectangleEmissionPicoMeter(2, 4), GGEMSRecoverable);
  EXPECT_THROW(receiver.SetEllipseEmissionPicoMeter(2, 4), GGEMSRecoverable);
  EXPECT_THROW(receiver.SetCircleEmissionPicoMeter(2), GGEMSRecoverable);
  EXPECT_THROW(receiver.SetBoxEmissionPicoMeter(2, 4, 6), GGEMSRecoverable);
  EXPECT_THROW(receiver.SetSphereEmissionPicoMeter(2), GGEMSRecoverable);
  EXPECT_THROW(receiver.SetCylinderEmissionPicoMeter(2, 4), GGEMSRecoverable);
  EXPECT_THROW(receiver = source, GGEMSRecoverable);
  EXPECT_THROW(source = std::move(receiver), GGEMSRecoverable);
  receiver.SetPrimaryCount(0U).SetPositionPicoMeter(1, 2, 3).SetRotation(
    0_deg, 0_deg, 90_deg);
  EXPECT_EQ(receiver.GetPrimaryCount(), 0U);
  EXPECT_EQ(sources::DescribeSourceRunSlot(0U, snapshot), original);
  source.FinalizeInitialization();
  EXPECT_THROW(source.SetVoxelized(files.GetHeaderPath(), "Relative"),
               GGEMSRecoverable);
  EXPECT_NO_THROW(source.SetCircleEmissionPicoMeter(10));
}
