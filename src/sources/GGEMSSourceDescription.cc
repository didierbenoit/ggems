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
 * \brief Formats source shapes, energy laws, and run population descriptions.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <span>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/sources/GGEMSSource.hh"
#include "GGEMS/sources/detail/GGEMSVoxelizedSource.hh"
#include "GGEMS/units/GGEMSActivityUnits.hh"
#include "GGEMS/sources/GGEMSEnergyDistributionRecord.hh"
#include "GGEMS/sources/GGEMSSourceDescription.hh"
#include "GGEMS/sources/GGEMSSourceTypes.hh"
#include "GGEMS/sources/GGEMSSourceRecord.hh"
#include "GGEMS/sources/GGEMSSourceRunRange.hh"
#include "GGEMS/sources/GGEMSSourceRunSnapshot.hh"
#include "GGEMS/sources/GGEMSSourcePopulation.hh"
#include "GGEMS/sources/GGEMSSourcePopulationRecord.hh"
#include "GGEMS/sources/GGEMSSourceValidation.hh"
#include "GGEMS/particles/GGEMSParticleTypes.hh"
#include "GGEMS/units/GGEMSTimeUnits.hh"
#include "GGEMS/units/GGEMSEnergyUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/units/GGEMSUnitFormatting.hh"
#include "GGEMS/radioactivity/GGEMSRadionuclideDefinition.hh"

namespace ggems::core::sources {

// =============================================================================
// =============================================================================

namespace {
/*!
 * \brief Formats a source time window or fixed birth time.
 *
 * \param[in] record Source record to describe.
 * \return Time description in centrally formatted units.
 */
[[nodiscard]] auto DescribeTime(GGEMSSourceRecord const &record)
  -> std::string {
  std::string const time_start =
    ggems::units::HumanReadable(ggems::units::Time{record.time_start_ps});

  if (record.time_stop_ps <= record.time_start_ps) {
    return std::format("Time: fixed at {}", time_start);
  }

  std::string const time_stop =
    ggems::units::HumanReadable(ggems::units::Time{record.time_stop_ps});

  return std::format("Time window: [{}, {})", time_start, time_stop);
}

// =============================================================================
// =============================================================================

/*!
 * \brief Formats the spatial shape and its full sizes or diameters.
 *
 * \param[in] record Source record to describe.
 * \return Spatial-law description.
 */
[[nodiscard]] auto DescribeEmission(GGEMSSourceRecord const &record)
  -> std::string {
  if (record.source_type == ToKernelSourceType(GGEMSSourceType::Voxelized)) {
    return "Emission: Voxelized";
  }

  GGEMSEmissionGeometryType const geometry_type =
    FromKernelEmissionGeometryType(record.emission_geometry_type);

  if (geometry_type == GGEMSEmissionGeometryType::Rectangle) {
    return std::format("Emission: Rectangle | Size: {} x {}",
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_x_pm}),
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_y_pm}));
  }

  if (geometry_type == GGEMSEmissionGeometryType::Ellipse) {
    return std::format("Emission: Ellipse | Diameter: {} x {}",
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_x_pm}),
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_y_pm}));
  }

  if (geometry_type == GGEMSEmissionGeometryType::Box) {
    return std::format("Emission: Box | Size: {} x {} x {}",
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_x_pm}),
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_y_pm}),
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_z_pm}));
  }

  if (geometry_type == GGEMSEmissionGeometryType::Sphere) {
    return std::format("Emission: Sphere | Diameter: {}",
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_x_pm}));
  }

  if (geometry_type == GGEMSEmissionGeometryType::Cylinder) {
    return std::format("Emission: Cylinder | Diameter: {} | Height: {}",
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_x_pm}),
                       ggems::units::HumanReadable(
                         ggems::units::Length{record.geometry_size_z_pm}));
  }

  return std::format("Emission: {}", ToLongName(geometry_type));
}

// =============================================================================
// =============================================================================

/*!
 * \brief Formats the direction law and any angular or global focus bounds.
 *
 * \param[in] record Source record to describe.
 * \return Angular-law description.
 */
[[nodiscard]] auto DescribeAngularDistribution(GGEMSSourceRecord const &record)
  -> std::string {
  GGEMSAngularDistributionType const distribution_type =
    FromKernelAngularDistributionType(record.angular_distribution_type);

  if (distribution_type == GGEMSAngularDistributionType::Isotropic) {
    if (IsDefaultFullSphereIsotropicDomain(record)) {
      return "Angular: Isotropic | Domain: Full sphere";
    }

    long double const theta_min = std::acos(std::clamp(
      static_cast<long double>(record.isotropic_cos_theta_upper), -1.0L, 1.0L));
    long double const theta_max = std::acos(std::clamp(
      static_cast<long double>(record.isotropic_cos_theta_lower), -1.0L, 1.0L));

    return std::format(
      "Angular: Isotropic | Theta: {} to {} | Phi: {} to {}",
      ggems::units::HumanReadable(ggems::units::MakeRadians(theta_min)),
      ggems::units::HumanReadable(ggems::units::MakeRadians(theta_max)),
      ggems::units::HumanReadable(ggems::units::MakeRadians(
        static_cast<long double>(record.isotropic_phi_min_rad))),
      ggems::units::HumanReadable(ggems::units::MakeRadians(
        static_cast<long double>(record.isotropic_phi_max_rad))));
  }

  if (distribution_type != GGEMSAngularDistributionType::Focused) {
    return std::format("Angular: {}", ToLongName(distribution_type));
  }

  return std::format(
    "Angular: Focused | Focus: ({}, {}, {})",
    ggems::units::HumanReadableSignedLength(record.focus_position_x_pm),
    ggems::units::HumanReadableSignedLength(record.focus_position_y_pm),
    ggems::units::HumanReadableSignedLength(record.focus_position_z_pm));
}

// =============================================================================
// =============================================================================

/*!
 * \brief Formats monoenergy or a checked table descriptor.
 *
 * \param[in] source_record Source carrying the monoenergy when applicable.
 * \param[in] energy_record Energy-law kind and table slice.
 * \param[in] energy_values Packed canonical energy table in micro-eV.
 * \return Energy-law description.
 * \throws GGEMSInternal If kind, offset, or table count is inconsistent.
 */
[[nodiscard]] auto
DescribeEnergy(GGEMSSourceRecord const &source_record,
               GGEMSEnergyDistributionRecord const &energy_record,
               std::span<std::uint64_t const> energy_values) -> std::string {
  GGEMSEnergyDistributionType const distribution_type =
    FromKernelEnergyDistributionType(energy_record.distribution_type);

  if (distribution_type == GGEMSEnergyDistributionType::Mono) {
    return std::format("Energy: Mono ({})",
                       ggems::units::HumanReadable(
                         ggems::units::Energy{source_record.energy_micro_eV}));
  }

  if (!(distribution_type == GGEMSEnergyDistributionType::DiscreteLines ||
        distribution_type == GGEMSEnergyDistributionType::RegularSpectrum)) {
    throw GGEMSInternal(
      "Unsupported source energy distribution in description.");
  }

  if (!(energy_record.table_offset <=
        static_cast<std::uint64_t>(energy_values.size()))) {
    throw GGEMSInternal("Source energy description table offset is invalid.");
  }

  auto const table_offset =
    static_cast<std::size_t>(energy_record.table_offset);

  auto const table_count = static_cast<std::size_t>(energy_record.table_count);

  if (!(table_count >= 2U &&
        table_count <= energy_values.size() - table_offset)) {
    throw GGEMSInternal("Source energy description table range is invalid.");
  }

  std::string const first = ggems::units::HumanReadable(
    ggems::units::Energy{energy_values[table_offset]});

  std::string const last = ggems::units::HumanReadable(
    ggems::units::Energy{energy_values[table_offset + table_count - 1U]});

  if (distribution_type == GGEMSEnergyDistributionType::DiscreteLines) {
    return std::format("Energy: Discrete lines | Line count: {} | "
                       "Energy range: [{}, {}]",
                       table_count, first, last);
  }

  return std::format("Energy: Regular spectrum | Bin count: {} | "
                     "Center range: [{}, {}] | Bin width: {}",
                     table_count, first, last,
                     ggems::units::HumanReadable(ggems::units::Energy{
                       energy_record.regular_bin_width_micro_eV,
                     }));
}

} // namespace

// =============================================================================
// =============================================================================

auto DescribeVoxelSource(GGEMSVoxelizedSource const &map,
                         std::optional<units::Activity> activity)
  -> std::string {
  auto const &dimensions = map.dimensions;
  auto const &spacing = map.spacing;
  auto description = std::format(
    "Grid: {} x {} x {} | Spacing: {} x {} x {} | Active voxels: {} | Unit: {}",
    dimensions[0], dimensions[1], dimensions[2],
    units::HumanReadable(spacing[0]), units::HumanReadable(spacing[1]),
    units::HumanReadable(spacing[2]), map.aliases.size(), map.unit);

  if (activity) {
    description +=
      " | Activity at reference time: " + units::HumanReadable(*activity);
  } else if (map.activity) {
    description += " | Map integral: " + units::HumanReadable(*map.activity);
  }

  return description;
}

// =============================================================================
// =============================================================================

auto DescribeSource(GGEMSSource const &source) -> std::string {
  auto const &map = source.GetVoxelizedSource();
  auto const grid = map ? " | " + DescribeVoxelSource(*map, std::nullopt) : "";

  if (source.GetPopulationMode() == GGEMSSourcePopulationMode::CountDriven) {
    GGEMSSourceRecord const source_record = source.BuildRecord();
    auto const &energy_distribution = source.GetEnergyDistribution();
    GGEMSEnergyDistributionRecord const energy_record =
      energy_distribution.BuildRecord(0ULL);

    return DescribeSource(
             source_record, source.GetPrimaryCount(), energy_record,
             energy_distribution.GetEnergyValuesMicroElectronVolt()) +
           grid;
  }

  GGEMSSourceRecord const source_record = source.BuildExecutionRecord();
  auto const configuration =
    source.BuildActivityDrivenPopulationConfiguration();
  auto const &radionuclide = *configuration.radionuclide;

  return std::format(
    "Type: {} | Population: ActivityDriven | Radionuclide: {}{} | "
    "Activity at reference time: {} | Reference time: {} | "
    "Emission count: {} | {} | {} | Position: ({}, {}, {}) | "
    "Axis Z: ({}, {}, {})",
    ToLongName(FromKernelSourceType(source_record.source_type)),
    radionuclide.GetCanonicalName(),
    configuration.aionino_override ? " | Particle override: Aionino" : "",
    ggems::units::HumanReadable(configuration.activity_at_reference_time),
    ggems::units::HumanReadable(
      ggems::units::TimePoint{.value = configuration.reference_time_ps}),
    radionuclide.GetEmissions().size(), DescribeEmission(source_record) + grid,
    DescribeAngularDistribution(source_record),
    ggems::units::HumanReadableSignedLength(source_record.position_x_pm),
    ggems::units::HumanReadableSignedLength(source_record.position_y_pm),
    ggems::units::HumanReadableSignedLength(source_record.position_z_pm),
    source_record.axis_z_x, source_record.axis_z_y, source_record.axis_z_z);
}

// =============================================================================
// =============================================================================

auto DescribeSource(GGEMSSourceRecord const &record,
                    std::uint64_t primary_count) -> std::string {
  if (!(record.energy_micro_eV > 0ULL)) {
    throw GGEMSInternal(
      "The energy-aware DescribeSource overload is required for a "
      "table-backed source.");
  }

  GGEMSEnergyDistributionRecord const energy_record{
    .distribution_type =
      ToKernelEnergyDistributionType(GGEMSEnergyDistributionType::Mono)};

  return DescribeSource(record, primary_count, energy_record, {});
}

// =============================================================================
// =============================================================================

auto DescribeSource(GGEMSSourceRecord const &record,
                    std::uint64_t primary_count,
                    GGEMSEnergyDistributionRecord const &energy_record,
                    std::span<std::uint64_t const> energy_values)
  -> std::string {

  GGEMSSourceType const source_type = FromKernelSourceType(record.source_type);

  particles::GGEMSParticleType const particle_type =
    particles::FromKernelParticleType(record.emitted_particle_type);

  return std::format(
    "Type: {} | Primary count: {} | Particle: {} ({}) | "
    "{} | {} | {} | {} | Position: ({}, {}, {}) | "
    "Axis Z: ({}, {}, {})",
    ToLongName(source_type), primary_count,
    particles::ToLongName(particle_type), particles::ToShortName(particle_type),
    DescribeEmission(record), DescribeAngularDistribution(record),
    DescribeEnergy(record, energy_record, energy_values), DescribeTime(record),
    ggems::units::HumanReadableSignedLength(record.position_x_pm),
    ggems::units::HumanReadableSignedLength(record.position_y_pm),
    ggems::units::HumanReadableSignedLength(record.position_z_pm),
    record.axis_z_x, record.axis_z_y, record.axis_z_z);
}

// =============================================================================
// =============================================================================

auto DescribeSourceRunSlot(std::size_t source_index,
                           GGEMSSourceRunSnapshot const &snapshot)
  -> std::string {
  auto const &records = snapshot.GetRecords();
  auto const &ranges = snapshot.GetRanges();
  auto const &population_records = snapshot.GetPopulationRecords();
  auto const &energy_records = snapshot.GetEnergyDistributionRecords();

  if (source_index >= records.size()) {
    throw GGEMSInternal(
      "Source description index is outside the run snapshot.");
  }

  auto const slots = snapshot.GetSourceConfiguration().GetVoxelizedSources();
  std::string grid;

  if (!slots.empty() && slots[source_index].map) {
    auto const &slot = slots[source_index];
    grid = " | " + DescribeVoxelSource(*slot.map, slot.activity);
  }

  auto const &population = population_records[source_index];
  if (population.population_mode ==
      ToKernelSourcePopulationMode(GGEMSSourcePopulationMode::ActivityDriven)) {
    auto const &record = records[source_index];
    auto const &range = ranges[source_index];
    auto const &emission_records = snapshot.GetEmissionRecords();
    auto const &group_ranges = snapshot.GetGroupRanges();
    auto const &definition =
      *snapshot.GetRadionuclideDefinitions()[source_index];
    auto const originals = definition.GetEmissions();

    std::string groups;
    for (std::uint32_t offset = 0U; offset < population.emission_count;
         ++offset) {
      std::size_t const emission_index =
        static_cast<std::size_t>(population.first_emission_index) + offset;
      auto const &emission = emission_records[emission_index];

      if (!groups.empty()) {
        groups += "; ";
      }

      auto const original = originals[offset].GetParticleType();
      auto const effective =
        particles::FromKernelParticleType(emission.particle_type);

      groups += std::format("#{} {}", offset, particles::ToLongName(original));

      if (original != effective) {
        groups += std::format(" -> {}", particles::ToLongName(effective));
      }

      groups +=
        std::format(" count={}", group_ranges[emission_index].primary_count);
    }

    return std::format(
      "Source slot: {} | Projection primary begin: {} | Type: {} | "
      "Population: ActivityDriven | Radionuclide: {}{} | Primary count: {} | "
      "Emission groups: {} [{}] | {} | {} | {} | Position: ({}, {}, {}) | "
      "Axis Z: ({}, {}, {})",
      source_index, range.projection_primary_begin,
      ToLongName(FromKernelSourceType(record.source_type)),
      definition.GetCanonicalName(),
      record.emitted_particle_type ==
          particles::ToKernelParticleType(particles::GGEMSParticleType::Aionino)
        ? " | Particle override: Aionino"
        : "",
      range.primary_count, population.emission_count, groups,
      DescribeEmission(record) + grid, DescribeAngularDistribution(record),
      DescribeTime(record),
      ggems::units::HumanReadableSignedLength(record.position_x_pm),
      ggems::units::HumanReadableSignedLength(record.position_y_pm),
      ggems::units::HumanReadableSignedLength(record.position_z_pm),
      record.axis_z_x, record.axis_z_y, record.axis_z_z);
  }

  return DescribeSourceRunSlot(source_index, records[source_index],
                               ranges[source_index],
                               energy_records[source_index],
                               snapshot.GetEnergyValuesMicroElectronVolt()) +
         grid;
}

// =============================================================================
// =============================================================================

auto DescribeSourceRunSlot(std::size_t source_index,
                           GGEMSSourceRecord const &record,
                           GGEMSSourceRunRange const &range) -> std::string {
  return std::format("Source slot: {} | Projection primary begin: {} | {}",
                     source_index, range.projection_primary_begin,
                     DescribeSource(record, range.primary_count));
}

// =============================================================================
// =============================================================================

auto DescribeSourceRunSlot(std::size_t source_index,
                           GGEMSSourceRecord const &record,
                           GGEMSSourceRunRange const &range,
                           GGEMSEnergyDistributionRecord const &energy_record,
                           std::span<std::uint64_t const> energy_values)
  -> std::string {

  return std::format(
    "Source slot: {} | Projection primary begin: {} | {}", source_index,
    range.projection_primary_begin,
    DescribeSource(record, range.primary_count, energy_record, energy_values));
}

} // namespace ggems::core::sources
