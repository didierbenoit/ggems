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
 * \brief Executes validated device assignments and aggregates launch
 * diagnostics.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <algorithm>
#include <array>
#include <cstring>
#include <unordered_map>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <memory>
#include <optional>

#include "GGEMS/observer/GGEMSObserverRecord.hh"
#include "GGEMS/observer/GGEMSObserverCounterArithmetic.hh"
#include "GGEMS/opencl/GGEMSOpenCLLaunchGeometry.hh"
#include "GGEMS/opencl/GGEMSOpenCLExternal.hh"
#include "GGEMS/GGEMSException.hh"
#include "GGEMS/random/GGEMSRandom.hh"
#include "GGEMS/sources/GGEMSSourceRecord.hh"
#include "GGEMS/sources/GGEMSSourceTypes.hh"
#include "GGEMS/sources/detail/GGEMSVoxelizedSource.hh"
#include "GGEMS/sources/GGEMSSourceDeviceRecord.hh"
#include "GGEMS/sources/GGEMSEnergyDistributionRecord.hh"
#include "GGEMS/sources/GGEMSSourceRunSnapshot.hh"
#include "GGEMS/sources/GGEMSSourceRunRange.hh"
#include "GGEMS/sources/GGEMSSourcePopulationRecord.hh"
#include "GGEMS/sources/GGEMSSourcePopulation.hh"
#include "GGEMS/sources/GGEMSSourceEmissionRecord.hh"
#include "GGEMS/sources/GGEMSSourceEmissionRange.hh"
#include "GGEMS/transport/GGEMSDiagnosticProjection.hh"
#include "GGEMS/geometry/GGEMSWorldRecord.hh"
#include "GGEMS/geometry/GGEMSVoxelizedVolumeRecord.hh"
#include "GGEMS/geometry/GGEMSAnalyticVolumeRecord.hh"
#include "GGEMS/opencl/GGEMSOpenCLDevice.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/particles/GGEMSParticleTypes.hh"
#include "GGEMS/transport/GGEMSTransportCounters.hh"
#include "GGEMS/transport/GGEMSTransportWorkload.hh"
#include "GGEMS/transport/GGEMSTransportWorkloadPlan.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/opencl/GGEMSOpenCL.hh"
#include "GGEMS/opencl/GGEMSOpenCLKernel.hh"
#include "GGEMS/opencl/GGEMSOpenCLProfiler.hh"
#include "GGEMS/opencl/GGEMSOpenCLSVMHostAccess.hh"
#include "GGEMS/units/GGEMSBytesUnits.hh"
#include "GGEMS/units/GGEMSTimeUnits.hh"
#include "GGEMS/units/GGEMSUnitConversion.hh"

namespace {

// =============================================================================
// =============================================================================

/*! \brief Shared diagnostic-selection record copied into workload SVM. */
using ObserverConfigRecord = ggems::core::observer::GGEMSObserverConfigRecord;

/*! \brief Raw per-launch uint32 diagnostic-capture counters. */
using ObserverCounters = ggems::core::observer::GGEMSObserverCounters;

/*! \brief Shared captured-particle record stored in the bounded SVM buffer. */
using ObserverRecord = ggems::core::observer::GGEMSObserverRecord;

/*! \brief Immutable radioactive particle/energy descriptor uploaded to SVM. */
using SourceEmissionRecord = ggems::core::sources::GGEMSSourceEmissionRecord;

/*! \brief Per-run source-local primary interval uploaded for each emission. */
using SourceEmissionRange = ggems::core::sources::GGEMSSourceEmissionRange;

/*! \brief Per-source mode and radioactive-time descriptor uploaded to SVM. */
using SourcePopulationRecord =
  ggems::core::sources::GGEMSSourcePopulationRecord;

/*! \brief Packed source pose and birth law uploaded each run. */
using SourceRecord = ggems::core::sources::GGEMSSourceRecord;

/*! \brief Source interval within the concatenated run population. */
using SourceRunRange = ggems::core::sources::GGEMSSourceRunRange;

/*! \brief Shared raw uint32 counters copied from each completed launch. */
using TransportCounters = ggems::core::transport::GGEMSTransportCounters;

/*! \brief Packed descriptor into immutable SVM energy-selection arrays. */
using EnergyDistributionRecord =
  ggems::core::sources::GGEMSEnergyDistributionRecord;

// =============================================================================
// =============================================================================

/*!
 * \brief Checks a worker stream range and computes its SVM byte count.
 *
 * \param[in] random Selected engine.
 * \param[in] worker_count Positive number of worker states.
 * \param[in] first_stream_id First assigned worker stream.
 * \return Bytes required by the selected engine.
 * \throws GGEMSRecoverable If worker count is zero or the engine rejects the
 * stream range.
 */
[[nodiscard]] auto
ComputeRandomStatesSize(ggems::core::random::GGEMSRandom const &random,
                        std::uint32_t worker_count,
                        std::uint64_t first_stream_id) -> ggems::units::Bytes {
  if (!(worker_count > 0U)) {
    throw ggems::core::GGEMSRecoverable(
      "Transport worker count must be non-zero.");
  }

  random.ValidateStateRange(first_stream_id, worker_count);

  return ggems::units::Bytes{
    static_cast<std::uint64_t>(worker_count) *
      static_cast<std::uint64_t>(random.GetStateSize()),
  };
}

// =============================================================================
// =============================================================================

/*!
 * \brief Computes the storage for a positive diagnostic capture capacity.
 *
 * \param[in] observer_record_capacity Positive maximum record count.
 * \return Capture buffer size in bytes.
 * \throws GGEMSRecoverable If capacity is zero.
 */
[[nodiscard]] auto
ComputeObserverRecordsSize(std::uint32_t observer_record_capacity)
  -> ggems::units::Bytes {
  if (!(observer_record_capacity > 0U)) {
    throw ggems::core::GGEMSRecoverable(
      "Transport observer record capacity must be non-zero.");
  }

  return ggems::units::Bytes{
    static_cast<std::uint64_t>(observer_record_capacity) *
      sizeof(ObserverRecord),
  };
}

// =============================================================================
// =============================================================================

/*!
 * \brief Reserves at least one SVM element for possibly empty logical arrays.
 *
 * \param[in] logical_entry_count Logical entry count.
 * \param[in] element_size Element size in bytes; product must fit uint64.
 * \return Byte count for max(1, logical_entry_count) elements.
 */
[[nodiscard]] auto ComputeArrayBufferSize(std::uint64_t logical_entry_count,
                                          std::uint64_t element_size)
  -> ggems::units::Bytes {
  std::uint64_t const physical_entry_count =
    std::max(std::uint64_t{1U}, logical_entry_count);

  return ggems::units::Bytes{physical_entry_count * element_size};
}

// =============================================================================
// =============================================================================

/*!
 * \brief Rejects an empty source configuration before narrowing its count.
 *
 * \param[in] source_count Nonzero source count, required by the caller to fit
 * uint32.
 * \return Count narrowed to the shared uint32 field.
 * \throws GGEMSRecoverable If source_count is zero.
 */
[[nodiscard]] auto CheckedSourceCount(std::size_t source_count)
  -> std::uint32_t {
  if (!(source_count > 0U)) {
    throw ggems::core::GGEMSRecoverable(
      "Transport source count must be non-zero.");
  }

  return static_cast<std::uint32_t>(source_count);
}

// =============================================================================
// =============================================================================

/*!
 * \brief Checks that packed energy and ticket arrays have equal lengths.
 *
 * \param[in] source_configuration Immutable source assets.
 * \return Number of entries in either parallel array.
 * \throws GGEMSInternal If the array lengths differ.
 */
[[nodiscard]] auto CheckedEnergyTableEntryCount(
  ggems::core::sources::GGEMSSourceConfigurationSnapshot const
    &source_configuration) -> std::uint64_t {
  if (!(source_configuration.GetEnergyValuesMicroElectronVolt().size() ==
        source_configuration.GetCumulativeTicketUpperBounds().size())) {
    throw ggems::core::GGEMSInternal("Transport source configuration energy "
                                     "and ticket counts do not match.");
  }

  return static_cast<std::uint64_t>(
    source_configuration.GetEnergyValuesMicroElectronVolt().size());
}

// =============================================================================
// =============================================================================

/*! \brief Maximum diagnostic source and terminal records per primary. */
inline constexpr std::uint32_t k_observer_records_per_primary{2U};

/*!
 * \brief Bounds launches to keep diagnostic record counts representable.
 *
 * \param[in] transport_limit Admitted transport primary limit.
 * \param[in] observer_enabled Whether capture may produce source and terminal
 * records.
 * \return Transport limit, reduced to UINT32_MAX/2 when observation is enabled.
 */
[[nodiscard]] auto
ComputeObserverSafeLaunchPrimaryCount(std::uint32_t transport_limit,
                                      bool observer_enabled) noexcept
  -> std::uint32_t {
  if (!observer_enabled) {
    return transport_limit;
  }

  std::uint32_t const observer_limit =
    std::numeric_limits<std::uint32_t>::max() / k_observer_records_per_primary;
  return std::min(transport_limit, observer_limit);
}

// =============================================================================
// =============================================================================

/*!
 * \brief Selects or checks a chunk limit preserving atomic-cursor headroom.
 *
 * \param[in] worker_count Number of workers that each perform a terminal claim.
 * \param[in] requested_limit Requested limit, or zero for the computed maximum.
 * \return Limit at most UINT32_MAX - worker_count.
 * \throws GGEMSRecoverable If a nonzero request exceeds the computed limit.
 */
[[nodiscard]] auto ResolveLaunchPrimaryCountLimit(std::uint32_t worker_count,
                                                  std::uint32_t requested_limit)
  -> std::uint32_t {
  std::uint32_t const safe_limit =
    ggems::core::transport::ComputeSafeTransportLaunchPrimaryCount(
      worker_count);

  if (requested_limit == 0U) {
    return safe_limit;
  }

  if (!(requested_limit <= safe_limit)) {
    throw ggems::core::GGEMSRecoverable(
      "Requested transport launch-primary limit exceeds the safe uint32 "
      "atomic stream capacity.");
  }
  return requested_limit;
}

} // namespace

namespace ggems::core::transport {

// =============================================================================
// =============================================================================

auto ValidateTransportRunConfig(
  GGEMSTransportRunConfig const &config, std::uint32_t stable_source_count,
  std::uint32_t stable_emission_count,
  [[maybe_unused]] std::uint32_t worker_count,
  [[maybe_unused]] std::uint32_t launch_primary_count_limit) -> void {
  if (!(config.total_primary_count > 0U)) {
    throw ggems::core::GGEMSRecoverable(
      "Transport primary count must be non-zero.");
  }

  if (config.source_records.size() != config.source_ranges.size() ||
      config.source_records.size() != config.source_population_records.size()) {
    throw ggems::core::GGEMSRecoverable(
      "Transport source record, population, and range counts must match.");
  }

  if (!(config.source_records.size() ==
        static_cast<std::size_t>(stable_source_count))) {
    throw ggems::core::GGEMSRecoverable(
      "Transport source arrays do not match the stable source count.");
  }

  if (!(config.source_emission_ranges.size() ==
        static_cast<std::size_t>(stable_emission_count))) {
    throw ggems::core::GGEMSRecoverable(
      "Transport source emission ranges do not match the "
      "stable emission count.");
  }

  ggems::core::transport::ValidateDiagnosticTransportSources(
    config.source_records, config.source_ranges);

  std::uint64_t projection_primary_count{0ULL};

  std::uint64_t next_emission_index{0ULL};

  for (std::size_t source_index = 0U;
       source_index < config.source_ranges.size(); ++source_index) {
    SourceRunRange const &range = config.source_ranges[source_index];
    SourcePopulationRecord const &population =
      config.source_population_records[source_index];

    if (!(range.projection_primary_begin == projection_primary_count)) {
      throw ggems::core::GGEMSRecoverable(std::format(
        "Transport source range {} begins at {}, expected {}.", source_index,
        range.projection_primary_begin, projection_primary_count));
    }

    projection_primary_count += range.primary_count;

    std::uint32_t const count_driven_mode =
      ggems::core::sources::ToKernelSourcePopulationMode(
        ggems::core::sources::GGEMSSourcePopulationMode::CountDriven);
    std::uint32_t const activity_driven_mode =
      ggems::core::sources::ToKernelSourcePopulationMode(
        ggems::core::sources::GGEMSSourcePopulationMode::ActivityDriven);

    if (population.population_mode == count_driven_mode) {
      continue;
    }

    if (!(population.population_mode == activity_driven_mode)) {
      throw ggems::core::GGEMSRecoverable(std::format(
        "Source population record {} has an unknown mode.", source_index));
    }

    if (!(population.first_emission_index == next_emission_index)) {
      throw ggems::core::GGEMSRecoverable(std::format(
        "ActivityDriven source population record {} begins at "
        "emission {}, expected {}.",
        source_index, population.first_emission_index, next_emission_index));
    }

    std::uint64_t const emission_end =
      next_emission_index + population.emission_count;

    if (!(emission_end <= stable_emission_count)) {
      throw ggems::core::GGEMSRecoverable(
        std::format("ActivityDriven source population record {} exceeds the "
                    "stable emission range.",
                    source_index));
    }

    std::uint64_t source_local_primary_count{0ULL};
    for (std::uint64_t emission_index = next_emission_index;
         emission_index < emission_end; ++emission_index) {
      SourceEmissionRange const &emission_range =
        config.source_emission_ranges[static_cast<std::size_t>(emission_index)];

      if (!(emission_range.source_local_primary_begin ==
            source_local_primary_count)) {
        throw ggems::core::GGEMSRecoverable(
          std::format("Source emission range {} begins at {}, expected {}.",
                      emission_index, emission_range.source_local_primary_begin,
                      source_local_primary_count));
      }

      source_local_primary_count += emission_range.primary_count;
    }

    if (!(source_local_primary_count == range.primary_count)) {
      throw ggems::core::GGEMSRecoverable(
        std::format("ActivityDriven source population record {} emission total "
                    "does not match its source range.",
                    source_index));
    }
    next_emission_index = emission_end;
  }

  if (!(next_emission_index == stable_emission_count)) {
    throw ggems::core::GGEMSRecoverable(
      "Transport source populations do not cover every stable emission.");
  }

  std::uint64_t const workload_primary_count = config.total_primary_count;

  if (config.device_primary_offset >= projection_primary_count ||
      workload_primary_count >
        projection_primary_count - config.device_primary_offset) {
    throw GGEMSRecoverable(
      "Transport workload primary interval is outside the source ranges.");
  }
}

// =============================================================================
// =============================================================================

GGEMSTransportWorkload::GGEMSTransportWorkload(
  ggems::ocl::GGEMSOpenCLContext &context,
  std::filesystem::path const &kernel_root, random::GGEMSRandom const &random,
  std::uint32_t worker_count,
  sources::GGEMSSourceConfigurationSnapshot const &source_configuration,
  std::uint64_t random_stream_offset, std::uint32_t context_index,
  std::uint32_t observer_record_capacity,
  std::uint32_t launch_primary_count_limit, geometry::GGEMSWorld const *world,
  std::span<geometry::GGEMSAnalyticVolumeRecord const> volumes,
  geometry::GGEMSVoxelizedSceneData const &voxelized_data,
  std::span<std::byte const> scene_auxiliary)
    : context_{&context}, worker_count_{worker_count},
      source_count_{CheckedSourceCount(source_configuration.GetSourceCount())},
      emission_count_{
        static_cast<std::uint32_t>(source_configuration.GetEmissionCount()),
      },
      context_index_{context_index},
      device_name_{context.GetDevice().GetName()},
      observer_record_capacity_{observer_record_capacity},
      launch_primary_count_limit_{
        ResolveLaunchPrimaryCountLimit(worker_count,
                                       launch_primary_count_limit),
      },
      world_{world},
      world_buffer_{
        context.CreateSVMBuffer(
          ggems::units::Bytes{sizeof(geometry::GGEMSWorldRecord)}),
      },
      volume_buffer_{
        context.CreateSVMBuffer(ComputeArrayBufferSize(
          volumes.size(), sizeof(geometry::GGEMSAnalyticVolumeRecord))),
      },
      voxelized_volume_buffer_{
        context.CreateSVMBuffer(
          ComputeArrayBufferSize(voxelized_data.records.size(),
                                 sizeof(geometry::GGEMSVoxelizedVolumeRecord))),
      },
      voxel_material_labels_buffer_{
        context.CreateSVMBuffer(ComputeArrayBufferSize(
          voxelized_data.material_labels.size(), sizeof(std::uint16_t))),
      },
      voxel_material_ids_buffer_{
        context.CreateSVMBuffer(ComputeArrayBufferSize(
          voxelized_data.material_ids.size(), sizeof(std::uint32_t))),
      },
      random_states_buffer_{
        context.CreateSVMBuffer(
          ComputeRandomStatesSize(random, worker_count, random_stream_offset)),
      },
      counters_buffer_{
        context.CreateSVMBuffer(ggems::units::Bytes{sizeof(TransportCounters)}),
      },
      source_records_buffer_{
        context.CreateSVMBuffer(ggems::units::Bytes{
          static_cast<std::uint64_t>(source_count_) *
            sizeof(sources::GGEMSSourceDeviceRecord),
        }),
      },
      source_population_records_buffer_{
        context.CreateSVMBuffer(ggems::units::Bytes{
          static_cast<std::uint64_t>(source_count_) *
            sizeof(SourcePopulationRecord),
        }),
      },
      source_ranges_buffer_{
        context.CreateSVMBuffer(ggems::units::Bytes{
          static_cast<std::uint64_t>(source_count_) * sizeof(SourceRunRange),
        }),
      },
      source_emission_records_buffer_{
        context.CreateSVMBuffer(ComputeArrayBufferSize(
          emission_count_, sizeof(SourceEmissionRecord))),
      },
      source_emission_ranges_buffer_{
        context.CreateSVMBuffer(
          ComputeArrayBufferSize(emission_count_, sizeof(SourceEmissionRange))),
      },
      energy_distribution_records_buffer_{
        context.CreateSVMBuffer(ComputeArrayBufferSize(
          static_cast<std::uint64_t>(
            source_configuration.GetEnergyDistributionRecords().size()),
          sizeof(EnergyDistributionRecord))),
      },
      energy_values_buffer_{
        context.CreateSVMBuffer(ComputeArrayBufferSize(
          CheckedEnergyTableEntryCount(source_configuration),
          sizeof(std::uint64_t))),
      },
      cumulative_ticket_upper_buffer_{
        context.CreateSVMBuffer(ComputeArrayBufferSize(
          CheckedEnergyTableEntryCount(source_configuration),
          sizeof(std::uint64_t))),
      },
      observer_config_buffer_{
        context.CreateSVMBuffer(
          ggems::units::Bytes{sizeof(ObserverConfigRecord)}),
      },
      observer_counters_buffer_{
        context.CreateSVMBuffer(ggems::units::Bytes{sizeof(ObserverCounters)}),
      },
      observer_records_buffer_{
        context.CreateSVMBuffer(
          ComputeObserverRecordsSize(observer_record_capacity)),
      } {
  auto const world_record =
    world != nullptr ? world->BuildRecord() : geometry::GGEMSWorldRecord{};

  std::uint32_t mesh_count{};
  for (std::size_t index = 0; index < world_record.occurrence_count; ++index) {
    mesh_count +=
      static_cast<std::uint32_t>(world->GetMeshVolume(index) != nullptr);
  }
  bool const has_mesh = mesh_count != 0U;

  if ((has_mesh && scene_auxiliary.empty()) ||
      voxelized_data.records.size() != world_record.voxelized_count ||
      (world_record.occurrence_count != 0U &&
       volumes.size() != world_record.occurrence_count -
                           world_record.voxelized_count - mesh_count)) {
    throw GGEMSRecoverable("Transport geometry record counts do not match "
                           "the World occurrence families.");
  }

  auto &opencl = ggems::ocl::GGEMSOpenCL::GetInstance();
  std::filesystem::path const kernel_transport_root = kernel_root / "transport";

  std::vector<std::byte> ordinary_auxiliary;
  auto auxiliary = scene_auxiliary;

  if (world != nullptr && auxiliary.empty() &&
      world_record.occurrence_count != 0U) {
    ordinary_auxiliary = world->BuildAnalyticAuxiliaryBuffer();
    auxiliary = ordinary_auxiliary;
  }

  if (!auxiliary.empty()) {
    box_pose_buffer_.emplace(
      context.CreateSVMBuffer(ggems::units::Bytes{auxiliary.size()}));
  }

  std::string const build_options = std::format(
    "-I{} {} "
    "-DGGEMS_ENABLE_TRANSPORT_OBSERVER=1{}{}",
    kernel_root.generic_string(), random.GetKernelBuildDefinition(),
    has_mesh ? " -DGGEMS_HAS_MESH=1" : "",
    world != nullptr && world->HasPriorities() ? " -DGGEMS_HAS_PRIORITIES=1"
                                               : "");

  auto const &program =
    opencl.GetOrCreateProgram(*context_, kernel_transport_root,
                              "particle_stream_transport", build_options);

  cl::Kernel raw_kernel = program.CreateKernel("particle_stream_transport");
  kernel_ = std::make_unique<ggems::ocl::GGEMSOpenCLKernel>(
    *context_, std::move(raw_kernel), "particle_stream_transport");

  cl_uint argument_index{0U};
  kernel_->SetArgSVMPointer(argument_index++, random_states_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++, counters_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++, source_records_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++, source_ranges_buffer_.GetData());
  kernel_->SetArg(argument_index++, static_cast<cl_uint>(source_count_));
  kernel_->SetArg(argument_index++, cl_uint{0U});
  kernel_->SetArg(argument_index++, cl_ulong{0ULL});
  kernel_->SetArg(argument_index++, cl_ulong{0ULL});
  kernel_->SetArgSVMPointer(argument_index++,
                            observer_config_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++,
                            observer_counters_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++,
                            observer_records_buffer_.GetData());
  kernel_->SetArg(argument_index++, cl_uint{0U});
  kernel_->SetArg(argument_index++, cl_uint{0ULL});
  kernel_->SetArg(argument_index++, static_cast<cl_uint>(worker_count_));
  kernel_->SetArgSVMPointer(argument_index++,
                            energy_distribution_records_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++, energy_values_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++,
                            cumulative_ticket_upper_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++,
                            source_population_records_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++,
                            source_emission_records_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++,
                            source_emission_ranges_buffer_.GetData());

  kernel_->SetArgSVMPointer(argument_index++, world_buffer_.GetData());
  ggems::ocl::WriteSVMFromHost(world_buffer_, world_record);

  kernel_->SetArgSVMPointer(argument_index++, volume_buffer_.GetData());
  // The immutable auxiliary buffer holds occurrence views and shared profiles.
  // Keep every kernel argument bound
  // to live SVM storage: a null pointer can leave it unset on OpenCL drivers.
  kernel_->SetArgSVMPointer(argument_index++, box_pose_buffer_
                                                ? box_pose_buffer_->GetData()
                                                : volume_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++,
                            voxelized_volume_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++,
                            voxel_material_labels_buffer_.GetData());
  kernel_->SetArgSVMPointer(argument_index++,
                            voxel_material_ids_buffer_.GetData());
  UploadVoxelSources(source_configuration);
  kernel_->SetArgSVMPointer(
    argument_index++, voxel_source_grids_ ? voxel_source_grids_->GetData()
                                          : source_records_buffer_.GetData());
  kernel_->SetArgSVMPointer(
    argument_index++, voxel_source_aliases_ ? voxel_source_aliases_->GetData()
                                            : source_records_buffer_.GetData());
  UploadGeometry(volumes, voxelized_data.records, auxiliary);
  if (voxelized_data.material_labels.empty()) {
    ggems::ocl::WriteSVMFromHost(voxel_material_labels_buffer_,
                                 std::uint16_t{0U});
  } else {
    ggems::ocl::WriteSVMFromHost(
      voxel_material_labels_buffer_,
      std::span<std::uint16_t const>{voxelized_data.material_labels});
  }
  if (voxelized_data.material_ids.empty()) {
    ggems::ocl::WriteSVMFromHost(voxel_material_ids_buffer_, std::uint32_t{0U});
  } else {
    ggems::ocl::WriteSVMFromHost(
      voxel_material_ids_buffer_,
      std::span<std::uint32_t const>{voxelized_data.material_ids});
  }

  auto const &source_emission_records =
    source_configuration.GetEmissionRecords();

  auto const &energy_distribution_records =
    source_configuration.GetEnergyDistributionRecords();

  auto const &energy_values_micro_eV =
    source_configuration.GetEnergyValuesMicroElectronVolt();

  auto const &cumulative_ticket_upper =
    source_configuration.GetCumulativeTicketUpperBounds();

  if (source_emission_records.empty()) {
    ggems::ocl::WriteSVMFromHost(source_emission_records_buffer_,
                                 SourceEmissionRecord{});
    ggems::ocl::WriteSVMFromHost(source_emission_ranges_buffer_,
                                 SourceEmissionRange{});
  } else {
    ggems::ocl::WriteSVMFromHost(
      source_emission_records_buffer_,
      std::span<SourceEmissionRecord const>{source_emission_records});
  }

  ggems::ocl::WriteSVMFromHost(
    energy_distribution_records_buffer_,
    std::span<EnergyDistributionRecord const>{energy_distribution_records});

  if (energy_values_micro_eV.empty()) {
    ggems::ocl::WriteSVMFromHost(energy_values_buffer_, std::uint64_t{0ULL});
    ggems::ocl::WriteSVMFromHost(cumulative_ticket_upper_buffer_,
                                 std::uint64_t{0ULL});
  } else {
    ggems::ocl::WriteSVMFromHost(
      energy_values_buffer_,
      std::span<std::uint64_t const>{energy_values_micro_eV});
    ggems::ocl::WriteSVMFromHost(
      cumulative_ticket_upper_buffer_,
      std::span<std::uint64_t const>{cumulative_ticket_upper});
  }

  InitializeRandomStatesInSVM(random, random_stream_offset);
  ResetCountersInSVM();
  ResetObserverCountersInSVM();
  ggems::ocl::FillSVMFromHost(observer_records_buffer_,
                              observer_record_capacity_, ObserverRecord{});
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::UploadVoxelSources(
  sources::GGEMSSourceConfigurationSnapshot const &configuration) -> void {
  auto const slots = configuration.GetVoxelizedSources();
  if (slots.empty()) {
    return;
  }

  std::vector<sources::GGEMSVoxelSourceGrid> grids(slots.size());
  voxel_source_sizes_.resize(slots.size());
  std::unordered_map<sources::GGEMSVoxelizedSource const *, std::uint32_t>
    offsets;
  std::uint32_t count{0U};
  for (std::size_t index = 0U; index < slots.size(); ++index) {
    auto const &map = slots[index].map;
    if (!map) {
      continue;
    }
    auto const [entry, inserted] = offsets.try_emplace(map.get(), count);
    if (inserted) {
      if (map->aliases.size() >
          std::numeric_limits<std::uint32_t>::max() - count) {
        throw GGEMSRecoverable("Voxel source alias offsets exceed uint32.");
      }
      count += static_cast<std::uint32_t>(map->aliases.size());
    }
    grids[index] = sources::BuildVoxelSourceGrid(*map, entry->second);
    voxel_source_sizes_[index] = {map->size[0].value, map->size[1].value,
                                  map->size[2].value};
  }

  voxel_source_grids_.emplace(context_->CreateSVMBuffer(ComputeArrayBufferSize(
    grids.size(), sizeof(sources::GGEMSVoxelSourceGrid))));
  ggems::ocl::WriteSVMFromHost(*voxel_source_grids_, std::span{grids});

  using Alias = sources::GGEMSVoxelAlias;
  voxel_source_aliases_.emplace(
    context_->CreateSVMBuffer(ComputeArrayBufferSize(count, sizeof(Alias))));
  // Copy directly into disjoint slices without a second host alias table.
  auto &buffer = *voxel_source_aliases_;
  buffer.Map(CL_MAP_WRITE);
  auto destination =
    std::span{static_cast<std::byte *>(buffer.GetData()),
              static_cast<std::size_t>(buffer.GetSize().value)};
  std::uint32_t next{0U};
  for (std::size_t index = 0U; index < slots.size(); ++index) {
    auto const &grid = grids[index];
    if (grid.count == 0U || grid.offset != next) {
      continue;
    }
    auto const bytes = std::as_bytes(std::span{slots[index].map->aliases});
    std::memcpy(destination.data(), bytes.data(), bytes.size());
    destination = destination.subspan(bytes.size());
    next += grid.count;
  }
  buffer.Unmap();
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::UploadGeometry(
  std::span<geometry::GGEMSAnalyticVolumeRecord const> volumes,
  std::span<geometry::GGEMSVoxelizedVolumeRecord const> voxels,
  std::span<std::byte const> auxiliary) -> void {
  if (ComputeArrayBufferSize(volumes.size(), sizeof(volumes.front())).value !=
        volume_buffer_.GetSize().value ||
      ComputeArrayBufferSize(voxels.size(), sizeof(voxels.front())).value !=
        voxelized_volume_buffer_.GetSize().value ||
      auxiliary.size() !=
        (box_pose_buffer_ ? box_pose_buffer_->GetSize().value : 0U)) {
    throw GGEMSRecoverable(
      "Geometry upload must preserve the initialized buffer sizes.");
  }
  if (volumes.empty()) {
    ggems::ocl::WriteSVMFromHost(volume_buffer_,
                                 geometry::GGEMSAnalyticVolumeRecord{});
  } else {
    ggems::ocl::WriteSVMFromHost(volume_buffer_, volumes);
  }
  if (voxels.empty()) {
    ggems::ocl::WriteSVMFromHost(voxelized_volume_buffer_,
                                 geometry::GGEMSVoxelizedVolumeRecord{});
  } else {
    ggems::ocl::WriteSVMFromHost(voxelized_volume_buffer_, voxels);
  }
  if (box_pose_buffer_) {
    ggems::ocl::WriteSVMFromHost(*box_pose_buffer_, auxiliary);
  }
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::ValidateRunConfig(
  GGEMSTransportRunConfig const &config) const -> void {
  ValidateTransportRunConfig(config, source_count_, emission_count_,
                             worker_count_, launch_primary_count_limit_);

  for (std::size_t index = 0U; index < config.source_records.size(); ++index) {
    auto const &record = config.source_records[index];
    if (config.source_ranges[index].primary_count == 0ULL) {
      continue;
    }
    bool const voxelized =
      record.source_type ==
      sources::ToKernelSourceType(sources::GGEMSSourceType::Voxelized);
    bool const has_map =
      !voxel_source_sizes_.empty() && voxel_source_sizes_[index][0] != 0ULL;
    if (voxelized != has_map ||
        (voxelized &&
         voxel_source_sizes_[index] != std::array{record.geometry_size_x_pm,
                                                  record.geometry_size_y_pm,
                                                  record.geometry_size_z_pm})) {
      throw GGEMSRecoverable(std::format(
        "Source slot {} does not match the initialized voxel map.", index));
    }
    if (!particles::IsProcessFree(
          particles::FromKernelParticleType(record.emitted_particle_type))) {
      continue;
    }

    if (world_ == nullptr) {
      throw GGEMSRecoverable(std::format(
        "Source slot {} requires an explicit finite World for geometry "
        "transport.",
        index));
    }

    // Static preflight of the authored origin only: the device classifies
    // every generated birth and reports outside positions separately.
    if (!world_->Contains(geometry::MakePositionPM(
          record.position_x_pm, record.position_y_pm, record.position_z_pm))) {
      throw GGEMSRecoverable(
        std::format("Source slot {} origin lies outside the World.", index));
    }
  }
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::InitializeRandomStatesInSVM(
  random::GGEMSRandom const &random, std::uint64_t random_stream_offset)
  -> void {
  std::uint64_t const state_bytes = random_states_buffer_.GetSize().value;

  auto *state_storage =
    static_cast<std::byte *>(random_states_buffer_.GetData());

  random_states_buffer_.Map(CL_MAP_WRITE);

  random.InitializeStates(
    random_stream_offset,
    std::span<std::byte>{state_storage, static_cast<std::size_t>(state_bytes)});

  random_states_buffer_.Unmap();
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::ResetCountersInSVM() -> void {
  ggems::ocl::WriteSVMFromHost(counters_buffer_, TransportCounters{});
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::ReadCountersFromSVM() -> GGEMSTransportCounters {
  return ggems::ocl::ReadSVMToHost<TransportCounters>(counters_buffer_);
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::ReadObserverCountersFromSVM()
  -> observer::GGEMSObserverCounters {
  return ggems::ocl::ReadSVMToHost<ObserverCounters>(observer_counters_buffer_);
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::ResetObserverCountersInSVM() -> void {
  ggems::ocl::WriteSVMFromHost(observer_counters_buffer_, ObserverCounters{});
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::WriteObserverConfigToSVM(
  observer::GGEMSObserverConfigRecord const &observer_config) -> void {
  ggems::ocl::WriteSVMFromHost(observer_config_buffer_, observer_config);
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::ReadObserverRecordsFromSVM(
  std::uint32_t record_count) -> std::vector<observer::GGEMSObserverRecord> {
  std::uint32_t const bounded_record_count =
    std::min(record_count, observer_record_capacity_);

  std::vector<ObserverRecord> records(bounded_record_count);

  if (records.empty()) {
    return records;
  }

  ggems::ocl::ReadSVMToHost(observer_records_buffer_,
                            std::span<ObserverRecord>{records});

  return records;
}

// -----------------------------------------------------------------------------

auto GGEMSTransportWorkload::Run(GGEMSTransportRunConfig const &config)
  -> GGEMSTransportRunReport {
  std::vector<sources::GGEMSSourceDeviceRecord> device_sources;
  device_sources.reserve(config.source_records.size());
  for (std::size_t index = 0U; index < config.source_records.size(); ++index) {
    device_sources.push_back(
      config.source_ranges[index].primary_count == 0ULL
        ? sources::GGEMSSourceDeviceRecord{}
        : sources::BuildSourceDeviceRecord(config.source_records[index]));
  }

  ggems::ocl::WriteSVMFromHost(
    source_records_buffer_,
    std::span<sources::GGEMSSourceDeviceRecord const>{device_sources});

  ggems::ocl::WriteSVMFromHost(
    source_population_records_buffer_,
    std::span<SourcePopulationRecord const>{config.source_population_records});

  ggems::ocl::WriteSVMFromHost(
    source_ranges_buffer_,
    std::span<SourceRunRange const>{config.source_ranges});

  if (!config.source_emission_ranges.empty()) {
    ggems::ocl::WriteSVMFromHost(
      source_emission_ranges_buffer_,
      std::span<SourceEmissionRange const>{config.source_emission_ranges});
  }

  WriteObserverConfigToSVM(config.observer_config);

  kernel_->SetArg(6U, static_cast<cl_ulong>(config.projection_history_offset));
  kernel_->SetArg(12U, static_cast<cl_uint>(config.run_id));

  constexpr std::size_t k_local_size{64U};
  auto const padded_global_work_size =
    ggems::ocl::detail::TryComputePaddedGlobalWorkSize(worker_count_,
                                                       k_local_size);
  if (!padded_global_work_size.has_value()) {
    throw ggems::core::GGEMSInternal(
      "Unable to compute the padded OpenCL global work size.");
  }
  std::size_t const global_size = *padded_global_work_size;

  GGEMSTransportRunReport report{};
  report.context_index = context_index_;
  report.device_name = device_name_;
  report.observer_records.reserve(observer_record_capacity_);

  std::uint32_t const logical_launch_primary_count_limit =
    ComputeObserverSafeLaunchPrimaryCount(launch_primary_count_limit_,
                                          config.observer_config.enabled != 0U);
  GGEMSTransportChunkIterator chunks{config.device_primary_offset,
                                     config.total_primary_count,
                                     logical_launch_primary_count_limit};

  while (chunks.HasNext()) {
    GGEMSTransportChunk const chunk = chunks.Next();
    std::size_t const remaining_observer_capacity =
      static_cast<std::size_t>(observer_record_capacity_) -
      report.observer_records.size();
    auto const chunk_observer_capacity =
      static_cast<std::uint32_t>(remaining_observer_capacity);

    ResetCountersInSVM();
    ResetObserverCountersInSVM();
    kernel_->SetArg(5U, static_cast<cl_uint>(chunk.primary_count));
    kernel_->SetArg(7U, static_cast<cl_ulong>(chunk.device_primary_offset));
    kernel_->SetArg(11U, static_cast<cl_uint>(chunk_observer_capacity));

    ggems::ocl::GGEMSOpenCLProfiler profiler{};
    profiler.Start();
    cl::Event event = kernel_->RunAndGetEvent({global_size}, {k_local_size});
    profiler.Stop();
    profiler.RecordKernelEvent(event);

    TransportCounters counters = ReadCountersFromSVM();
    ObserverCounters const observer_counters = ReadObserverCountersFromSVM();
    std::vector<ObserverRecord> observer_records =
      ReadObserverRecordsFromSVM(observer_counters.record_count);

    if (!(counters.next_primary_id >= chunk.primary_count)) {
      throw ggems::core::GGEMSInternal(
        "Transport chunk primary cursor stopped before its assigned range.");
    }

    // The exhausted claim range proves admission; this stream has one track
    // per history, so each actual completion is exactly one terminal particle.
    counters.consumed_primary_count = chunk.primary_count;
    counters.terminal_particle_count = counters.completed_history_count;
    report.counters.next_primary_id += chunk.primary_count;
    report.counters.consumed_primary_count += counters.consumed_primary_count;
    report.counters.completed_history_count += counters.completed_history_count;
    report.counters.terminal_particle_count += counters.terminal_particle_count;
    report.counters.created_secondary_count += counters.created_secondary_count;
    report.counters.aionino_to_gamma_count += counters.aionino_to_gamma_count;
    report.counters.gamma_to_electron_count += counters.gamma_to_electron_count;
    report.counters.electron_to_electron_count +=
      counters.electron_to_electron_count;
    report.counters.overflow_count += counters.overflow_count;
    report.counters.total_fake_step_count += counters.total_fake_step_count;
    report.counters.outside_world_count += counters.outside_world_count;
    report.counters.unresolved_geometry_count +=
      counters.unresolved_geometry_count;
    report.counters.escaped_world_count += counters.escaped_world_count;
    report.counters.max_stack_depth =
      std::max(report.counters.max_stack_depth,
               static_cast<std::uint64_t>(counters.max_stack_depth));

    report.logical_observer_counters.captured_primary_count +=
      observer_counters.captured_primary_count;
    report.logical_observer_counters.overflow_count +=
      observer_counters.overflow_count;

    if (!(observer_records.size() <= remaining_observer_capacity)) {
      throw ggems::core::GGEMSInternal(
        "Transport chunk exceeded its remaining logical Observer capacity.");
    }
    report.observer_records.insert(report.observer_records.end(),
                                   observer_records.begin(),
                                   observer_records.end());

    report.host_time.value += profiler.GetElapsedTime().value;
    report.kernel_time.value += profiler.GetKernelTime().value;
    report.command_time.value += profiler.GetCommandTime().value;
  }

  report.logical_observer_counters.record_count =
    report.observer_records.size();

  report.observer_counters.record_count =
    static_cast<std::uint32_t>(report.observer_records.size());
  report.observer_counters.overflow_count =
    observer::detail::SaturateObserverCounter(
      report.logical_observer_counters.overflow_count);
  report.observer_counters.captured_primary_count =
    observer::detail::SaturateObserverCounter(
      report.logical_observer_counters.captured_primary_count);

  auto compute_rate = [](std::uint64_t count,
                         ggems::units::Duration duration) noexcept -> double {
    if (duration.value == 0ULL) {
      return 0.0;
    }

    auto const seconds = *ggems::units::ConvertTo(duration, "s");
    return static_cast<double>(count) / static_cast<double>(seconds);
  };

  report.host_histories_per_second =
    compute_rate(report.counters.completed_history_count, report.host_time);
  report.kernel_histories_per_second =
    compute_rate(report.counters.completed_history_count, report.kernel_time);
  report.host_terminal_particles_per_second =
    compute_rate(report.counters.terminal_particle_count, report.host_time);
  report.kernel_terminal_particles_per_second =
    compute_rate(report.counters.terminal_particle_count, report.kernel_time);

  return report;
}

} // namespace ggems::core::transport
