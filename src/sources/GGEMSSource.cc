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
 * \brief Implements source authoring and initialization locks.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <utility>
#include <numbers>
#include <variant>
#include <memory>
#include <optional>

#include "GGEMS/GGEMSTimeWindow.hh"
#include "GGEMS/geometry/GGEMSRotation3D.hh"
#include "GGEMS/sources/detail/GGEMSVoxelizedSource.hh"
#include "GGEMS/sources/GGEMSEnergyDistribution.hh"
#include "GGEMS/sources/GGEMSSource.hh"
#include "GGEMS/sources/GGEMSSourceTypes.hh"
#include "GGEMS/sources/GGEMSSourcePopulation.hh"
#include "GGEMS/GGEMSException.hh"
#include "GGEMS/logging/GGEMSLogMacros.hh"
#include "GGEMS/particles/GGEMSParticleTypes.hh"
#include "GGEMS/sources/GGEMSSourceDescription.hh"
#include "GGEMS/sources/GGEMSSourceFrame.hh"
#include "GGEMS/sources/GGEMSSourceRecord.hh"
#include "GGEMS/sources/GGEMSSourceValidation.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/units/GGEMSActivityUnits.hh"

namespace ggems::core::sources {
namespace {

// =============================================================================
// =============================================================================

/*!
 * \brief Copies an orientation basis into a shared source record.
 *
 * \param[in,out] record Destination record.
 * \param[in] frame Prepared local-to-global basis.
 */
auto StoreSourceFrame(GGEMSSourceRecord &record,
                      GGEMSSourceFrame const &frame) noexcept -> void {
  record.axis_x_x = frame.axis_x.x;
  record.axis_x_y = frame.axis_x.y;
  record.axis_x_z = frame.axis_x.z;

  record.axis_y_x = frame.axis_y.x;
  record.axis_y_y = frame.axis_y.y;
  record.axis_y_z = frame.axis_y.z;

  record.axis_z_x = frame.axis_z.x;
  record.axis_z_y = frame.axis_z.y;
  record.axis_z_z = frame.axis_z.z;
}

// =============================================================================
// =============================================================================

/*!
 * \brief Validates a candidate before replacing the current source record.
 *
 * \param[in,out] record Destination preserved if validation fails.
 * \param[in] candidate Proposed record.
 * \throws GGEMSRecoverable If source-record validation fails.
 */
auto CommitValidatedRecord(GGEMSSourceRecord &record,
                           GGEMSSourceRecord candidate) -> void {
  ValidateSourceRecord(candidate);
  record = candidate;
}

// =============================================================================
// =============================================================================

/*!
 * \brief Restores the full-sphere cosine and azimuth bounds.
 *
 * \param[in,out] record Record whose angular domain is reset.
 */
auto StoreFullSphereIsotropicDomain(GGEMSSourceRecord &record) noexcept
  -> void {
  record.isotropic_cos_theta_lower = -1.0F;
  record.isotropic_cos_theta_upper = 1.0F;
  record.isotropic_phi_min_rad = 0.0F;
  record.isotropic_phi_max_rad = 2.0F * std::numbers::pi_v<float>;
}

} // namespace

// =============================================================================
// =============================================================================

auto GGEMSSource::CheckCountDrivenConfiguration() const -> void {
  if (GetPopulationMode() != GGEMSSourcePopulationMode::CountDriven) {
    throw ggems::core::GGEMSRecoverable(
      "Cannot use single-particle configuration on an ActivityDriven "
      "GGEMSSource.");
  }
}

// -----------------------------------------------------------------------------

auto GGEMSSource::CheckEnergyConfigurationMutable() const -> void {
  CheckCountDrivenConfiguration();
  if (initialization_finalized_) {
    throw ggems::core::GGEMSRecoverable(
      "Cannot change GGEMSSource energy after source "
      "initialization has been finalized.");
  }
}

// -----------------------------------------------------------------------------

auto GGEMSSource::CheckPopulationConfigurationMutable() const -> void {
  if (initialization_finalized_) {
    throw ggems::core::GGEMSRecoverable(
      "Cannot change GGEMSSource population mode after "
      "source initialization has been finalized.");
  }
}

// -----------------------------------------------------------------------------

auto GGEMSSource::FinalizeInitialization() noexcept -> void {
  initialization_finalized_ = true;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::BuildExecutionRecord() const -> GGEMSSourceRecord {
  GGEMSSourceRecord record = record_;

  if (auto const *activity =
        std::get_if<GGEMSActivityDrivenSourceConfiguration>(
          &population_configuration_)) {
    record.emitted_particle_type = particles::ToKernelParticleType(
      activity->aionino_override ? particles::GGEMSParticleType::Aionino
                                 : particles::GGEMSParticleType::Unknown);
    record.energy_micro_eV = 0ULL;
  }

  ValidateSourceRecord(record);
  return record;
}

// -----------------------------------------------------------------------------

GGEMSSource::GGEMSSource(GGEMSSource &&other) {
  other.CheckPopulationConfigurationMutable();

  population_configuration_ = std::move(other.population_configuration_);
  record_ = other.record_;
  voxelized_source_ = other.voxelized_source_;
  energy_distribution_ = std::move(other.energy_distribution_);
}

// -----------------------------------------------------------------------------

auto GGEMSSource::operator=(GGEMSSource const &other) -> GGEMSSource & {
  if (this == &other) {
    return *this;
  }

  CheckPopulationConfigurationMutable();
  GGEMSSource candidate{other};

  population_configuration_ = std::move(candidate.population_configuration_);
  record_ = candidate.record_;
  voxelized_source_ = std::move(candidate.voxelized_source_);
  energy_distribution_ = std::move(candidate.energy_distribution_);
  initialization_finalized_ = candidate.initialization_finalized_;
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::operator=(GGEMSSource &&other) -> GGEMSSource & {
  if (this == &other) {
    return *this;
  }

  CheckPopulationConfigurationMutable();
  other.CheckPopulationConfigurationMutable();

  population_configuration_ = std::move(other.population_configuration_);
  record_ = other.record_;
  voxelized_source_ = other.voxelized_source_;
  energy_distribution_ = std::move(other.energy_distribution_);
  initialization_finalized_ = false;
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::CommitEnergyDistribution(
  GGEMSEnergyDistribution distribution) noexcept -> void {
  std::uint64_t const source_record_energy =
    distribution.GetType() == GGEMSEnergyDistributionType::Mono
      ? distribution.GetMonoEnergyMicroElectronVolt()
      : 0ULL;

  energy_distribution_ = std::move(distribution);
  record_.energy_micro_eV = source_record_energy;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetPrimaryCount(std::uint64_t primary_count)
  -> GGEMSSource & {
  CheckCountDrivenConfiguration();
  std::get<GGEMSCountDrivenSourceConfiguration>(population_configuration_)
    .primary_count = primary_count;
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::GetPrimaryCount() const -> std::uint64_t {
  CheckCountDrivenConfiguration();
  return std::get<GGEMSCountDrivenSourceConfiguration>(
           population_configuration_)
    .primary_count;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetCountDrivenPopulation(std::uint64_t primary_count)
  -> GGEMSSource & {
  CheckPopulationConfigurationMutable();
  population_configuration_ =
    GGEMSCountDrivenSourceConfiguration{.primary_count = primary_count};
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetRadionuclide(
  std::shared_ptr<radioactivity::GGEMSRadionuclideDefinition const>
    radionuclide,
  units::Activity activity_at_reference_time, std::uint64_t reference_time_ps)
  -> GGEMSSource & {
  if (voxelized_source_ && voxelized_source_->activity) {
    throw GGEMSRecoverable(
      "An absolute voxel map already supplies the activity. Use Relative "
      "to specify an explicit total.");
  }

  return ConfigureRadionuclide(std::move(radionuclide),
                               activity_at_reference_time, reference_time_ps);
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetRadionuclide(
  std::shared_ptr<radioactivity::GGEMSRadionuclideDefinition const>
    radionuclide,
  std::uint64_t reference_time_ps) -> GGEMSSource & {
  if (!voxelized_source_ || !voxelized_source_->activity) {
    throw GGEMSRecoverable(
      "Omitting activity requires a Bq/voxel or Bq/mL source map.");
  }

  return ConfigureRadionuclide(std::move(radionuclide),
                               *voxelized_source_->activity, reference_time_ps);
}

// -----------------------------------------------------------------------------

auto GGEMSSource::ConfigureRadionuclide(
  std::shared_ptr<radioactivity::GGEMSRadionuclideDefinition const>
    radionuclide,
  units::Activity activity, std::uint64_t reference_time_ps) -> GGEMSSource & {
  CheckPopulationConfigurationMutable();

  if (radionuclide == nullptr) {
    throw ggems::core::GGEMSRecoverable(
      "ActivityDriven GGEMSSource requires a radionuclide definition.");
  }

  population_configuration_ = GGEMSActivityDrivenSourceConfiguration{
    .radionuclide = std::move(radionuclide),
    .activity_at_reference_time = activity,
    .reference_time_ps = reference_time_ps,
  };

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetParticleOverride(
  particles::GGEMSParticleType particle_type) -> GGEMSSource & {
  CheckPopulationConfigurationMutable();

  auto *activity = std::get_if<GGEMSActivityDrivenSourceConfiguration>(
    &population_configuration_);

  if (activity == nullptr) {
    throw ggems::core::GGEMSRecoverable(
      "A particle override requires an ActivityDriven GGEMSSource.");
  }

  if (particle_type != particles::GGEMSParticleType::Aionino) {
    throw ggems::core::GGEMSRecoverable(
      "Only Aionino is supported as a diagnostic particle override.");
  }

  activity->aionino_override = true;
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::GetPopulationMode() const noexcept
  -> GGEMSSourcePopulationMode {
  return std::holds_alternative<GGEMSCountDrivenSourceConfiguration>(
           population_configuration_)
           ? GGEMSSourcePopulationMode::CountDriven
           : GGEMSSourcePopulationMode::ActivityDriven;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::BuildActivityDrivenPopulationConfiguration() const
  -> GGEMSActivityDrivenSourceConfiguration {
  if (GetPopulationMode() != GGEMSSourcePopulationMode::ActivityDriven) {
    throw ggems::core::GGEMSRecoverable(
      "GGEMSSource is not configured in ActivityDriven mode.");
  }

  return std::get<GGEMSActivityDrivenSourceConfiguration>(
    population_configuration_);
}

// -----------------------------------------------------------------------------

auto GGEMSSource::ValidatePopulationForRunInitialization(
  std::optional<GGEMSTimeWindow> const &initial_time_window) const -> void {
  if (GetPopulationMode() == GGEMSSourcePopulationMode::CountDriven) {
    return;
  }

  if (!(initial_time_window.has_value() &&
        initial_time_window->start_ps < initial_time_window->stop_ps)) {
    throw ggems::core::GGEMSRecoverable(
      "ActivityDriven GGEMSRun sources require a configured non-empty "
      "time schedule.");
  }

  auto const &configuration =
    std::get<GGEMSActivityDrivenSourceConfiguration>(population_configuration_);
  if (configuration.reference_time_ps > initial_time_window->start_ps) {
    throw ggems::core::GGEMSRecoverable(
      "ActivityDriven source reference time must not follow the configured "
      "GGEMSRun start time.");
  }
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetAnalytic() -> GGEMSSource & {
  if (!voxelized_source_) {
    return *this;
  }

  CheckPopulationConfigurationMutable();

  if (voxelized_source_->activity &&
      GetPopulationMode() == GGEMSSourcePopulationMode::ActivityDriven) {
    throw GGEMSRecoverable("Cannot remove the map supplying parent activity.");
  }

  auto candidate = record_;
  candidate.source_type = ToKernelSourceType(GGEMSSourceType::Analytic);
  candidate.emission_geometry_type =
    ToKernelEmissionGeometryType(GGEMSEmissionGeometryType::Point);
  candidate.geometry_size_x_pm = 0ULL;
  candidate.geometry_size_y_pm = 0ULL;
  candidate.geometry_size_z_pm = 0ULL;

  CommitValidatedRecord(record_, candidate);

  voxelized_source_.reset();

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetVoxelized(std::filesystem::path const &mhd,
                               std::string_view unit) -> GGEMSSource & {
  CheckPopulationConfigurationMutable();
  auto map = LoadVoxelizedSource(mhd, unit);
  auto *activity = std::get_if<GGEMSActivityDrivenSourceConfiguration>(
    &population_configuration_);
  if (activity != nullptr &&
      map->activity.has_value() !=
        (voxelized_source_ && voxelized_source_->activity.has_value())) {
    throw GGEMSRecoverable("Replacing the map cannot change between explicit "
                           "and inferred activity.");
  }

  // The box bounds the entire grid for frame and focus checks.
  auto candidate = record_;
  candidate.source_type = ToKernelSourceType(GGEMSSourceType::Voxelized);
  candidate.emission_geometry_type =
    ToKernelEmissionGeometryType(GGEMSEmissionGeometryType::Box);
  candidate.geometry_size_x_pm = map->size[0].value;
  candidate.geometry_size_y_pm = map->size[1].value;
  candidate.geometry_size_z_pm = map->size[2].value;

  CommitValidatedRecord(record_, candidate);

  if (activity != nullptr && map->activity) {
    activity->activity_at_reference_time = *map->activity;
  }

  voxelized_source_ = std::move(map);

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetAnalyticShape(GGEMSEmissionGeometryType shape,
                                   std::array<std::uint64_t, 3> size)
  -> GGEMSSource & {
  auto candidate = record_;
  candidate.emission_geometry_type = ToKernelEmissionGeometryType(shape);
  candidate.geometry_size_x_pm = size[0];
  candidate.geometry_size_y_pm = size[1];
  candidate.geometry_size_z_pm = size[2];

  ValidateAnalyticSourceRecord(candidate);

  record_ = candidate;

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetPointEmission() -> GGEMSSource & {
  return SetAnalyticShape(GGEMSEmissionGeometryType::Point, {0ULL, 0ULL, 0ULL});
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetRectangleEmissionPicoMeter(std::uint64_t width_pm,
                                                std::uint64_t height_pm)
  -> GGEMSSource & {
  return SetAnalyticShape(GGEMSEmissionGeometryType::Rectangle,
                          {width_pm, height_pm, 0ULL});
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetEllipseEmissionPicoMeter(std::uint64_t diameter_x_pm,
                                              std::uint64_t diameter_y_pm)
  -> GGEMSSource & {
  return SetAnalyticShape(GGEMSEmissionGeometryType::Ellipse,
                          {diameter_x_pm, diameter_y_pm, 0ULL});
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetCircleEmissionPicoMeter(std::uint64_t diameter_pm)
  -> GGEMSSource & {
  return SetEllipseEmissionPicoMeter(diameter_pm, diameter_pm);
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetBoxEmissionPicoMeter(std::uint64_t width_pm,
                                          std::uint64_t height_pm,
                                          std::uint64_t depth_pm)
  -> GGEMSSource & {
  return SetAnalyticShape(GGEMSEmissionGeometryType::Box,
                          {width_pm, height_pm, depth_pm});
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetSphereEmissionPicoMeter(std::uint64_t diameter_pm)
  -> GGEMSSource & {
  return SetAnalyticShape(GGEMSEmissionGeometryType::Sphere,
                          {diameter_pm, diameter_pm, diameter_pm});
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetCylinderEmissionPicoMeter(std::uint64_t diameter_pm,
                                               std::uint64_t height_pm)
  -> GGEMSSource & {
  return SetAnalyticShape(GGEMSEmissionGeometryType::Cylinder,
                          {diameter_pm, diameter_pm, height_pm});
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetFixedAngularDistribution() -> GGEMSSource & {
  GGEMSSourceRecord candidate = record_;
  candidate.angular_distribution_type =
    ToKernelAngularDistributionType(GGEMSAngularDistributionType::Fixed);
  candidate.focus_position_x_pm = 0ULL;
  candidate.focus_position_y_pm = 0ULL;
  candidate.focus_position_z_pm = 0ULL;
  StoreFullSphereIsotropicDomain(candidate);
  CommitValidatedRecord(record_, candidate);
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetIsotropicAngularDistribution() -> GGEMSSource & {
  GGEMSSourceRecord candidate = record_;
  candidate.angular_distribution_type =
    ToKernelAngularDistributionType(GGEMSAngularDistributionType::Isotropic);
  candidate.focus_position_x_pm = 0ULL;
  candidate.focus_position_y_pm = 0ULL;
  candidate.focus_position_z_pm = 0ULL;
  StoreFullSphereIsotropicDomain(candidate);
  CommitValidatedRecord(record_, candidate);
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetIsotropicAngularDistribution(ggems::units::Angle theta_min,
                                                  ggems::units::Angle theta_max,
                                                  ggems::units::Angle phi_min,
                                                  ggems::units::Angle phi_max)
  -> GGEMSSource & {
  constexpr auto k_pi = ggems::units::MakeDegrees(180.0L);
  constexpr auto k_two_pi = ggems::units::MakeDegrees(360.0L);
  if (theta_min.value < 0 || theta_min >= theta_max || theta_max > k_pi) {
    throw ggems::core::GGEMSRecoverable(
      "Isotropic theta bounds must satisfy 0 <= min < max <= pi.");
  }

  // Unsigned subtraction preserves the entire ordered signed span without UB.
  auto const phi_width = static_cast<std::uint64_t>(phi_max.value) -
                         static_cast<std::uint64_t>(phi_min.value);
  if (phi_max <= phi_min ||
      phi_width > static_cast<std::uint64_t>(k_two_pi.value)) {
    throw ggems::core::GGEMSRecoverable(
      "Isotropic phi bounds must have width in (0, 2*pi].");
  }

  long double const theta_min_rad = ggems::units::ToRadians(theta_min);
  long double const theta_max_rad = ggems::units::ToRadians(theta_max);
  long double const phi_min_rad = ggems::units::ToRadians(phi_min);
  long double const phi_max_rad = ggems::units::ToRadians(phi_max);

  GGEMSSourceRecord candidate = record_;
  candidate.angular_distribution_type =
    ToKernelAngularDistributionType(GGEMSAngularDistributionType::Isotropic);
  candidate.focus_position_x_pm = 0LL;
  candidate.focus_position_y_pm = 0LL;
  candidate.focus_position_z_pm = 0LL;

  candidate.isotropic_cos_theta_lower =
    static_cast<float>(std::cos(theta_max_rad));
  candidate.isotropic_cos_theta_upper =
    static_cast<float>(std::cos(theta_min_rad));
  candidate.isotropic_phi_min_rad = static_cast<float>(phi_min_rad);
  candidate.isotropic_phi_max_rad = static_cast<float>(phi_max_rad);

  CommitValidatedRecord(record_, candidate);
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetFocusedAngularDistributionPicoMeter(
  std::int64_t focus_x_pm, std::int64_t focus_y_pm, std::int64_t focus_z_pm)
  -> GGEMSSource & {
  GGEMSSourceRecord candidate = record_;
  candidate.angular_distribution_type =
    ToKernelAngularDistributionType(GGEMSAngularDistributionType::Focused);
  candidate.focus_position_x_pm = focus_x_pm;
  candidate.focus_position_y_pm = focus_y_pm;
  candidate.focus_position_z_pm = focus_z_pm;
  StoreFullSphereIsotropicDomain(candidate);
  CommitValidatedRecord(record_, candidate);
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetEmittedParticleType(
  particles::GGEMSParticleType particle_type) -> GGEMSSource & {
  CheckCountDrivenConfiguration();
  record_.emitted_particle_type =
    particles::ToKernelParticleType(particle_type);

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetEnergyMicroElectronVolt(std::uint64_t energy_micro_eV)
  -> GGEMSSource & {
  CheckEnergyConfigurationMutable();
  CommitEnergyDistribution(GGEMSEnergyDistribution::BuildMono(energy_micro_eV));
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetDiscreteEnergyLines(
  std::span<double const> energies, std::span<double const> relative_weights,
  std::string_view unit) -> GGEMSSource & {
  CheckEnergyConfigurationMutable();
  CommitEnergyDistribution(GGEMSEnergyDistribution::BuildDiscreteLines(
    energies, relative_weights, unit));
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetRegularEnergySpectrum(
  std::span<double const> bin_centers,
  std::span<double const> relative_bin_weights, std::string_view unit)
  -> GGEMSSource & {
  CheckEnergyConfigurationMutable();
  CommitEnergyDistribution(GGEMSEnergyDistribution::BuildRegularSpectrum(
    bin_centers, relative_bin_weights, unit));
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::LoadRegularEnergySpectrum(
  std::filesystem::path const &filename, std::string_view unit)
  -> GGEMSSource & {
  CheckEnergyConfigurationMutable();
  CommitEnergyDistribution(
    GGEMSEnergyDistribution::LoadRegularSpectrum(filename, unit));
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::GetEnergyDistribution() const
  -> GGEMSEnergyDistribution const & {
  CheckCountDrivenConfiguration();
  return energy_distribution_;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetPositionPicoMeter(std::int64_t x_pm, std::int64_t y_pm,
                                       std::int64_t z_pm) -> GGEMSSource & {
  GGEMSSourceRecord candidate = record_;
  candidate.position_x_pm = x_pm;
  candidate.position_y_pm = y_pm;
  candidate.position_z_pm = z_pm;
  CommitValidatedRecord(record_, candidate);

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetRotation(units::Angle rx, units::Angle ry, units::Angle rz)
  -> GGEMSSource & {
  auto const rotation = geometry::BuildRotationXYZ(rx, ry, rz);
  auto const &forward = rotation.axis_z;
  auto const &up = rotation.axis_y;
  return SetOrientation({forward.x, forward.y, forward.z}, {up.x, up.y, up.z});
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetDirection(double dir_x, double dir_y, double dir_z)
  -> GGEMSSource & {
  GGEMSSourceFrame const frame =
    BuildSourceFrameWithAutomaticUp({dir_x, dir_y, dir_z});
  GGEMSSourceRecord candidate = record_;
  StoreSourceFrame(candidate, frame);
  CommitValidatedRecord(record_, candidate);
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::SetOrientation(std::array<double, 3U> const &direction,
                                 std::array<double, 3U> const &up_reference)
  -> GGEMSSource & {
  GGEMSSourceFrame const frame = BuildSourceFrame(direction, up_reference);
  GGEMSSourceRecord candidate = record_;
  StoreSourceFrame(candidate, frame);
  CommitValidatedRecord(record_, candidate);
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSSource::BuildRecord() const -> GGEMSSourceRecord {
  CheckCountDrivenConfiguration();
  return BuildExecutionRecord();
}

// -----------------------------------------------------------------------------

auto GGEMSSource::Verbose() const -> void {
  GGEMS_INFO("Source", "{}", DescribeSource(*this));
}
} // namespace ggems::core::sources
