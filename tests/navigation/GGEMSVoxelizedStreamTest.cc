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
 * \brief Checks complete voxel and hybrid histories through the production
 * OpenCL worker.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "GGEMSAnalyticStreamFixture.hh"
#include "GGEMSNavigationTestDevices.hh"
#include "GGEMSOpenCLDeviceInventory.hh"
#include "GGEMSVoxelizedTestFixture.hh"
#include "GGEMS/GGEMSRun.hh"
#include "GGEMS/geometry/GGEMSAnalyticOccurrenceRecord.hh"
#include "GGEMS/geometry/GGEMSBox.hh"
#include "GGEMS/geometry/GGEMSBoxPoseRecord.hh"
#include "GGEMS/geometry/GGEMSCons.hh"
#include "GGEMS/geometry/GGEMSEllipsoid.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/GGEMSMesh.hh"
#include "GGEMS/geometry/GGEMSPolyhedra.hh"
#include "GGEMS/geometry/GGEMSRigidPose.hh"
#include "GGEMS/geometry/GGEMSSphere.hh"
#include "GGEMS/geometry/GGEMSTrap.hh"
#include "GGEMS/geometry/GGEMSTrd.hh"
#include "GGEMS/geometry/GGEMSTubs.hh"
#include "GGEMS/geometry/GGEMSVolumeAuthoring.hh"
#include "GGEMS/geometry/GGEMSVoxelizedVolume.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/materials/GGEMSEMMaterialPackage.hh"
#include "GGEMS/materials/GGEMSMaterial.hh"
#include "GGEMS/materials/builtins/GGEMSBuiltInMaterials.hh"
#include "GGEMS/opencl/GGEMSOpenCL.hh"
#include "GGEMS/particles/GGEMSParticleState.hh"
#include "GGEMS/particles/GGEMSParticleTypes.hh"
#include "GGEMS/random/GGEMSRandom.hh"
#include "GGEMS/sources/GGEMSSource.hh"
#include "GGEMS/sources/GGEMSSourceRecord.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"
#include "GGEMS/units/GGEMSUnitConversion.hh"

namespace {
using namespace ggems;
using namespace ggems::core;
using namespace ggems::units;
using Vector = std::array<double, 3>;
using ggems::test::GGEMSVoxelizedTestFixture;
constexpr std::uint32_t k_exterior{0xFFFF'FFFFU};
constexpr double k_mm{1.0e9};

/*! \brief A source ray, with position in millimeters and stored direction. */
struct Ray {
  Vector start;
  Vector direction;
};

/*! \brief Independent physical crossing in millimeters along the test ray. */
struct Crossing {
  double parameter_mm;
  std::uint32_t owner;
  std::uint32_t material;
  std::uint32_t event;
  std::optional<std::uint32_t> faces;
};

/*! \brief Creates a finite World with no material identity ambiguity. */
auto World() -> geometry::GGEMSWorld {
  geometry::GGEMSWorld world;
  world.SetSize(100_mm, 100_mm, 100_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Vacuum"));
  return world;
}

/*! \brief Runs the real production stream, capturing accepted transactions. */
auto Trace(geometry::GGEMSWorld const &world, Ray const &ray,
           bool instrument = true, std::uint32_t boundary_limit = 0U,
           geometry::GGEMSVoxelizedSceneData const *prepared = nullptr)
  -> test::StreamResult {
  auto const &start = ray.start;
  auto const &direction = ray.direction;
  std::vector<materials::GGEMSMaterial> media{world.GetMaterial()};
  for (std::size_t index = 0; index < world.GetVolumeCount(); ++index) {
    if (world.GetVoxelizedVolume(index) == nullptr &&
        world.GetMeshVolume(index) == nullptr) {
      media.push_back(*world.GetVolumeMaterial(index));
    }
  }
  // Match BuildSceneRecords ordering for the dense scene identities.
  auto const mesh_begin = media.size();
  for (std::size_t index = 0; index < world.GetVolumeCount(); ++index) {
    if (auto const *mesh = world.GetMeshVolume(index)) {
      media.push_back(mesh->GetMaterial());
    }
  }
  auto const palette_begin = media.size();
  for (std::size_t index = 0; index < world.GetVolumeCount(); ++index) {
    if (auto const *grid = world.GetVoxelizedVolume(index)) {
      auto const palette = grid->GetMaterials();
      media.insert(media.end(), palette.begin(), palette.end());
    }
  }
  materials::GGEMSEMMaterialPackage const package{media};
  auto const identities = package.GetMaterialIds();
  auto const analytic =
    world.BuildAnalyticDeviceRecords(identities.subspan(1U, mesh_begin - 1U));
  auto const mesh_ids =
    identities.subspan(mesh_begin, palette_begin - mesh_begin);
  geometry::GGEMSVoxelizedSceneData voxel;
  if (prepared == nullptr) {
    voxel = world.BuildVoxelizedDeviceData(identities.subspan(palette_begin));
    prepared = &voxel;
  }
  auto const auxiliary = world.BuildAnalyticAuxiliaryBuffer(mesh_ids);
  auto record = world.BuildRecord();
  if (boundary_limit != 0U) {
    record.max_boundary_events = boundary_limit;
  }
  sources::GGEMSSourceRecord source{};
  source.emitted_particle_type =
    particles::ToKernelParticleType(particles::GGEMSParticleType::Aionino);
  source.position_x_pm = std::llround(start[0] * k_mm);
  source.position_y_pm = std::llround(start[1] * k_mm);
  source.position_z_pm = std::llround(start[2] * k_mm);
  source.axis_z_x = static_cast<float>(direction[0]);
  source.axis_z_y = static_cast<float>(direction[1]);
  source.axis_z_z = static_cast<float>(direction[2]);
  source.energy_micro_eV = 123456789U;
  source.time_start_ps = 17U;
  source.time_stop_ps = 17U;
  auto &context = test::GetSelectedOpenCLContext();
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  std::filesystem::path const root{GGEMS_TEST_KERNEL_ROOT};
  auto const &production = ocl::GGEMSOpenCL::GetInstance().GetOrCreateProgram(
    context, root / "transport", "particle_stream_transport",
    std::format("-I{} {} -DGGEMS_ENABLE_TRANSPORT_OBSERVER=1{}{}",
                root.generic_string(), random.GetKernelBuildDefinition(),
                mesh_ids.empty() ? "" : " -DGGEMS_HAS_MESH=1",
                world.HasPriorities() ? " -DGGEMS_HAS_PRIORITIES=1" : ""));
  auto const trace_source =
    instrument ? test::InstrumentStream(root) : std::string{};
  auto const &program =
    instrument ? test::GetAnalyticTraceProgram(trace_source,
                                               production.GetBuildOptions())
               : production.GetProgramNative();
  return test::RunStream(context, program, random, record, std::span{analytic},
                         source, nullptr, instrument, auxiliary, *prepared);
}

/*! \brief Derives the finite World's independent terminal plane intersection.
 */
auto WorldExit(geometry::GGEMSWorld const &world, Ray const &ray) -> Crossing {
  auto const half = world.GetHalfExtentPM();
  Vector const half_mm{static_cast<double>(half.x) / k_mm,
                       static_cast<double>(half.y) / k_mm,
                       static_cast<double>(half.z) / k_mm};
  double parameter = std::numeric_limits<double>::infinity();
  std::uint32_t faces{};
  for (std::size_t axis = 0; axis < 3U; ++axis) {
    if (ray.direction[axis] == 0.0) {
      continue;
    }
    double const candidate =
      (std::copysign(half_mm[axis], ray.direction[axis]) - ray.start[axis]) /
      ray.direction[axis];
    auto const face = 1U << ((2U * axis) + (ray.direction[axis] > 0 ? 1U : 0U));
    if (candidate < parameter) {
      parameter = candidate;
      faces = face;
    } else if (candidate == parameter) {
      faces |= face;
    }
  }
  return {
    .parameter_mm = parameter,
    .owner = k_exterior,
    .material = k_exterior,
    .event = 1U,
    .faces = faces,
  };
}

/*! \brief Decodes the accepted FP32 point recorded by the actual transaction.
 */
auto Point(test::StreamResult const &result, std::size_t offset)
  -> std::array<float, 3> {
  return {
    std::bit_cast<float>(static_cast<std::uint32_t>(result.trace[offset + 3U])),
    std::bit_cast<float>(static_cast<std::uint32_t>(result.trace[offset + 4U])),
    std::bit_cast<float>(static_cast<std::uint32_t>(result.trace[offset + 5U])),
  };
}

/*! \brief Requires ordinary finite escape without random or physical changes.
 */
auto CheckCompletion(test::StreamResult const &result) -> void {
  auto const &counts = result.counts;
  std::array const actual{
    counts.completed_history_count,
    counts.escaped_world_count,
    counts.unresolved_geometry_count,
    counts.outside_world_count,
    counts.overflow_count,
  };
  EXPECT_EQ(actual, (std::array{1U, 1U, 0U, 0U, 0U}));
  EXPECT_TRUE(result.unchanged_rng);
  ASSERT_EQ(result.observer_counts.record_count, 2U);
  auto const &terminal = result.records[1];
  EXPECT_EQ(terminal.status, particles::ToKernelParticleStatus(
                               particles::GGEMSParticleStatus::EscapedWorld));
  std::array<std::uint64_t, 3> const physical{
    terminal.energy_micro_eV,
    terminal.time_ps,
    terminal.deposited_energy_micro_eV,
  };
  EXPECT_EQ(physical, (std::array<std::uint64_t, 3>{123456789U, 17U, 0U}));
  EXPECT_EQ(sizeof(particles::GGEMSParticleState), 80U);
}

/*! \brief Compares exact owner, material, event and any prescribed face mask.
 */
auto CheckTopology(test::StreamResult const &result, std::size_t offset,
                   Crossing const &item, std::uint32_t departure) -> void {
  std::array const actual{
    static_cast<std::uint32_t>(result.trace[offset]),
    static_cast<std::uint32_t>(result.trace[offset + 1U]),
    static_cast<std::uint32_t>(result.trace[offset + 6U]),
    static_cast<std::uint32_t>(result.trace[offset + 7U]),
  };
  std::array const expected{
    departure,
    item.owner,
    item.event,
    item.material,
  };
  EXPECT_EQ(actual, expected) << "departure, arrival, event, material";
  if (item.faces) {
    EXPECT_EQ(result.trace[offset + 2U], *item.faces);
  }
}

/*! \brief Independent coordinate and physical-motion reference for one axis. */
struct CoordinateCheck {
  float actual;
  double ideal;
  double budget;
};

/*! \brief Compares a short trajectory within its admitted FP32 band. */
auto CheckCoordinate(CoordinateCheck const &reference) -> void {
  EXPECT_TRUE(std::isfinite(reference.actual));
  EXPECT_LE(std::abs(reference.actual - reference.ideal), reference.budget)
    << std::format("expected {} pm, got {} pm", reference.ideal,
                   reference.actual);
}

/*! \brief Independent physical flight and its frozen spatial error budget. */
struct ParameterCheck {
  double expected;
  double norm;
  double budget;
};

/*! \brief Checks the physical parameter independently of accepted position. */
auto CheckParameter(test::StreamResult const &result,
                    ParameterCheck const &reference, std::size_t offset)
  -> void {
  auto const parameter =
    std::bit_cast<float>(static_cast<std::uint32_t>(result.trace[offset + 8U]));
  EXPECT_TRUE(std::isfinite(parameter));
  EXPECT_GT(parameter, 0.0F);
  EXPECT_LE(std::abs((parameter - reference.expected) * reference.norm),
            reference.budget)
    << std::format("expected segment {} pm, got {} pm", reference.expected,
                   parameter);
}
/*! \brief Checks all accepted physical intervals without reproducing the
 * kernel. */
auto CheckTrajectory(test::StreamResult const &result,
                     std::uint32_t initial_owner, Ray const &ray,
                     std::span<Crossing const> expected, double budget)
  -> void {
  double const norm =
    std::hypot(ray.direction[0], ray.direction[1], ray.direction[2]);
  double previous{};
  auto departure = initial_owner;
  for (std::size_t index = 0; index < expected.size(); ++index) {
    SCOPED_TRACE(std::format("boundary index {}", index));
    auto const offset = 1U + (test::k_trace_stride * index);
    auto const &item = expected[index];
    CheckTopology(result, offset, item, departure);
    CheckParameter(result,
                   {
                     .expected = (item.parameter_mm - previous) * k_mm,
                     .norm = norm,
                     .budget = budget,
                   },
                   offset);
    auto const point = Point(result, offset);
    for (std::size_t axis = 0; axis < 3U; ++axis) {
      SCOPED_TRACE(std::format("axis {}", axis));
      double const ideal =
        (ray.start[axis] + (item.parameter_mm * ray.direction[axis])) * k_mm;
      CheckCoordinate({
        .actual = point[axis],
        .ideal = ideal,
        .budget = budget,
      });
    }
    previous = item.parameter_mm;
    departure = item.owner;
  }
}

/*! \brief Checks a hand-derived trajectory through one valid physical scene. */
auto Check(geometry::GGEMSWorld const &world, Vector const &start,
           Vector const &direction, std::span<Crossing const> crossings,
           std::uint32_t initial_owner = 0U,
           std::uint32_t initial_material = 0U,
           geometry::GGEMSVoxelizedSceneData const *prepared = nullptr)
  -> void {
  SCOPED_TRACE(std::format("origin=({}, {}, {}) mm, direction=({}, {}, {})",
                           start[0], start[1], start[2], direction[0],
                           direction[1], direction[2]));
  ASSERT_NO_THROW(world.Validate());
  Ray const ray{.start = start, .direction = direction};
  std::vector<Crossing> expected{crossings.begin(), crossings.end()};
  expected.push_back(WorldExit(world, ray));
  auto const result = Trace(world, ray, true, 0U, prepared);
  ASSERT_EQ(result.trace[0], expected.size()) << "accepted boundary count";
  CheckCompletion(result);
  auto const initial = test::k_initial_owner_index;
  std::array const actual{
    result.trace[initial],
    result.trace[initial + 1U],
    result.trace[initial + 2U],
  };
  std::array<std::int64_t, 3> const owner{initial_owner, initial_material, 0U};
  EXPECT_EQ(actual, owner) << "initial owner, material, location status";
  double band = world.GetNavigationTolerancePM();
  for (std::size_t index = 0; index < world.GetVolumeCount(); ++index) {
    band = std::max(
      band, static_cast<double>(world.GetVolumeNavigationTolerancePM(index)));
  }
  CheckTrajectory(result, initial_owner, ray, expected, band);
}
using GGEMSVoxelizedStream = GGEMSNavigationDeviceTest;
} // namespace

TEST_F(GGEMSVoxelizedStream, InternalFacesAdvanceBothSignsOnEveryAxis) {
  std::array<std::uint16_t, 8> const labels{10, 20, 20, 20, 20, 20, 20, 20};
  GGEMSVoxelizedTestFixture const files{
    {2U, 2U, 2U},
    "2 2 2",
    labels,
    "10 10 Water\n20 20 Air\n",
  };
  auto world = World();
  world.AddVolume(files.Import());
  for (std::size_t axis = 0; axis < 3U; ++axis) {
    for (double const sign : {-1.0, 1.0}) {
      SCOPED_TRACE(std::format("axis {} sign {}", axis, sign));
      Vector start{-1, -1, -1};
      start[axis] = -sign;
      Vector direction{};
      direction[axis] = sign;
      auto const faces = 1U << ((2U * axis) + (sign > 0 ? 1U : 0U));
      std::array const crossings{
        Crossing{
          .parameter_mm = 1,
          .owner = 1U,
          .material = sign > 0 ? 2U : 1U,
          .event = 4U,
          .faces = faces,
        },
        Crossing{
          .parameter_mm = 3,
          .owner = 0U,
          .material = 0U,
          .event = 3U,
          .faces = faces,
        },
      };
      Check(world, start, direction, crossings, 1U, sign > 0 ? 1U : 2U);
    }
  }
}

TEST_F(GGEMSVoxelizedStream, InternalEdgeAndCornerAreSingleMultiAxisEvents) {
  std::array<std::uint16_t, 8> const labels{10, 20, 20, 20, 20, 20, 20, 20};
  GGEMSVoxelizedTestFixture const files{
    {2U, 2U, 2U},
    "2 2 2",
    labels,
    "10 10 Water\n20 20 Air\n",
  };
  auto world = World();
  world.AddVolume(files.Import());
  for (std::size_t axes : {2U, 3U}) {
    for (double const sign : {-1.0, 1.0}) {
      SCOPED_TRACE(std::format("axes {} sign {}", axes, sign));
      Vector start{-1, -1, -1};
      Vector direction{};
      std::uint32_t faces{};
      for (std::size_t axis = 0; axis < axes; ++axis) {
        start[axis] = -sign;
        direction[axis] = sign;
        faces |= 1U << ((2U * axis) + (sign > 0 ? 1U : 0U));
      }
      std::array const crossings{
        Crossing{
          .parameter_mm = 1,
          .owner = 1U,
          .material = sign > 0 ? 2U : 1U,
          .event = 4U,
          .faces = faces,
        },
        Crossing{
          .parameter_mm = 3,
          .owner = 0U,
          .material = 0U,
          .event = 3U,
          .faces = faces,
        },
      };
      Check(world, start, direction, crossings, 1U, sign > 0 ? 1U : 2U);
    }
  }
}

TEST_F(GGEMSVoxelizedStream, SameMaterialStopsAtPhysicalGridExit) {
  std::array<std::uint16_t, 4> const labels{10, 10, 10, 10};
  GGEMSVoxelizedTestFixture const files{
    {4U, 1U, 1U},
    "1 2 2",
    labels,
    "10 10 Water\n",
  };
  auto world = World();
  world.AddVolume(files.Import());
  std::array const crossings{
    Crossing{
      .parameter_mm = 1,
      .owner = 1U,
      .material = 1U,
      .event = 2U,
      .faces = 1U,
    },
    Crossing{
      .parameter_mm = 5,
      .owner = 0U,
      .material = 0U,
      .event = 3U,
      .faces = 2U,
    },
  };
  Check(world, {-3, -0.5, -0.5}, {1, 0, 0}, crossings);
  auto const plain =
    Trace(world, {.start = {-3, -0.5, -0.5}, .direction = {1, 0, 0}}, false);
  EXPECT_EQ(plain.counts.escaped_world_count, 1U);
  EXPECT_EQ(plain.counts.unresolved_geometry_count, 0U);
}

TEST_F(GGEMSVoxelizedStream,
       MaterialRunsAccumulateDistanceUntilDifferentIdentity) {
  struct Case {
    std::vector<std::uint16_t> labels;
    std::vector<Crossing> crossings;
  };
  // Birth is at the center of the first cell. References are cumulative
  // physical distances, not the number of internal cell planes examined.
  std::array const cases{
    Case{
      .labels = {10, 10, 10, 10, 10},
      .crossings =
        {
          {
            .parameter_mm = 4.5,
            .owner = 0U,
            .material = 0U,
            .event = 3U,
            .faces = 2U,
          },
        },
    },
    Case{
      .labels = {10, 10, 10, 20},
      .crossings =
        {
          {
            .parameter_mm = 2.5,
            .owner = 1U,
            .material = 2U,
            .event = 4U,
            .faces = 2U,
          },
          {
            .parameter_mm = 3.5,
            .owner = 0U,
            .material = 0U,
            .event = 3U,
            .faces = 2U,
          },
        },
    },
    Case{
      .labels = {10, 20, 10, 20},
      .crossings =
        {
          {
            .parameter_mm = 0.5,
            .owner = 1U,
            .material = 2U,
            .event = 4U,
            .faces = 2U,
          },
          {
            .parameter_mm = 1.5,
            .owner = 1U,
            .material = 1U,
            .event = 4U,
            .faces = 2U,
          },
          {
            .parameter_mm = 2.5,
            .owner = 1U,
            .material = 2U,
            .event = 4U,
            .faces = 2U,
          },
          {
            .parameter_mm = 3.5,
            .owner = 0U,
            .material = 0U,
            .event = 3U,
            .faces = 2U,
          },
        },
    },
    Case{
      .labels = {10, 20},
      .crossings =
        {
          {
            .parameter_mm = 0.5,
            .owner = 1U,
            .material = 2U,
            .event = 4U,
            .faces = 2U,
          },
          {
            .parameter_mm = 1.5,
            .owner = 0U,
            .material = 0U,
            .event = 3U,
            .faces = 2U,
          },
        },
    },
  };
  for (auto const &item : cases) {
    SCOPED_TRACE(item.labels.size());
    GGEMSVoxelizedTestFixture const files{
      {item.labels.size(), 1U, 1U},
      "1 2 2",
      item.labels,
      "10 10 Water\n20 20 Air\n",
    };
    auto world = World();
    world.AddVolume(files.Import());
    double const start = 0.5 - (0.5 * static_cast<double>(item.labels.size()));
    Check(world, {start, -0.5, -0.5}, {1, 0, 0}, item.crossings, 1U, 1U);
  }
}

TEST_F(GGEMSVoxelizedStream,
       DifferentCompactLabelsCanResolveToOneDenseMaterial) {
  std::array<std::uint16_t, 3> const labels{1, 2, 7};
  GGEMSVoxelizedTestFixture const files{
    {3U, 1U, 1U},
    "1 2 2",
    labels,
    "1 1 Water\n2 2 Water\n7 7 Water\n",
  };
  auto world = World();
  world.AddVolume(files.Import());
  // The importer interns Water and packs the grid. Supply a dense segment
  // with three distinct local indices that all resolve to Water.
  auto voxel = world.BuildVoxelizedDeviceData(std::array{1U});
  ASSERT_EQ(voxel.records.size(), 1U);
  ASSERT_EQ(voxel.records.front().material_label_offset, 1ULL << 63U);
  voxel.records.front().material_label_offset = 0U;
  voxel.material_labels.assign(labels.begin(), labels.end());
  voxel.material_ids.assign(8U, 1U);
  std::array const crossings{
    Crossing{
      .parameter_mm = 2.5,
      .owner = 0U,
      .material = 0U,
      .event = 3U,
      .faces = 2U,
    },
  };
  Check(world, {-1, -0.5, -0.5}, {1, 0, 0}, crossings, 1U, 1U, &voxel);
}

TEST_F(GGEMSVoxelizedStream,
       EqualAirIdentityPreservesWorldAndTouchingGridBoundaries) {
  std::array<std::uint16_t, 4> const labels{10, 10, 10, 10};
  GGEMSVoxelizedTestFixture const files{
    {4U, 1U, 1U},
    "1 2 2",
    labels,
    "10 10 Air\n",
  };
  auto world = World();
  world.SetMaterial(materials::builtins::BuildBuiltInMaterial("Air"));
  auto grid = files.Import();
  grid.SetPosition(geometry::MakePositionPM(-2'000'000'000LL, 0, 0));
  world.AddVolume(grid);
  grid.SetPosition(geometry::MakePositionPM(2'000'000'000LL, 0, 0));
  world.AddVolume(grid);
  std::array const crossings{
    Crossing{
      .parameter_mm = 1,
      .owner = 1U,
      .material = 0U,
      .event = 2U,
      .faces = 1U,
    },
    Crossing{
      .parameter_mm = 5,
      .owner = 2U,
      .material = 0U,
      .event = 3U,
      .faces = 2U,
    },
    Crossing{
      .parameter_mm = 9,
      .owner = 0U,
      .material = 0U,
      .event = 3U,
      .faces = 2U,
    },
  };
  Check(world, {-5, -0.5, -0.5}, {1, 0, 0}, crossings);
}

TEST_F(GGEMSVoxelizedStream, CoincidentAxesInspectOnlyTheReachedCell) {
  for (std::size_t axes : {2U, 3U}) {
    std::array<std::uint16_t, 64> labels{};
    labels.fill(20);
    for (std::size_t step = 0U; step < 3U; ++step) {
      labels[(5U * step) + (axes == 3U ? 16U * step : 0U)] = 10;
    }
    GGEMSVoxelizedTestFixture const files{
      {4U, 4U, 4U},
      "2 2 2",
      labels,
      "10 10 Water\n20 20 Air\n",
    };
    auto world = World();
    world.AddVolume(files.Import());
    for (double const sign : {-1.0, 1.0}) {
      SCOPED_TRACE(std::format("axes {}, sign {}", axes, sign));
      Vector start{-3, -3, -3};
      Vector direction{};
      std::uint32_t faces{};
      for (std::size_t axis = 0; axis < axes; ++axis) {
        start[axis] = -3.0 * sign;
        direction[axis] = sign;
        faces |= 1U << ((2U * axis) + (sign > 0 ? 1U : 0U));
      }
      std::array const crossings{
        Crossing{
          .parameter_mm = sign > 0 ? 5.0 : 1.0,
          .owner = 1U,
          .material = sign > 0 ? 2U : 1U,
          .event = 4U,
          .faces = faces,
        },
        Crossing{
          .parameter_mm = 7,
          .owner = 0U,
          .material = 0U,
          .event = 3U,
          .faces = faces,
        },
      };
      Check(world, start, direction, crossings, 1U, sign > 0 ? 1U : 2U);
    }
  }
}

TEST_F(GGEMSVoxelizedStream, HomogeneousRunBeyondTenThousandCellsReachesExit) {
  std::vector<std::uint16_t> const labels(10001U, 10U);
  GGEMSVoxelizedTestFixture const files{
    {labels.size(), 1U, 1U},
    "0.001 2 2",
    labels,
    "10 10 Water\n",
  };
  auto world = World();
  world.AddVolume(files.Import());
  std::array const crossings{
    Crossing{
      .parameter_mm = 10.0005,
      .owner = 0U,
      .material = 0U,
      .event = 3U,
      .faces = 2U,
    },
  };
  Check(world, {-5, -0.5, -0.5}, {1, 0, 0}, crossings, 1U, 1U);
}

TEST_F(GGEMSVoxelizedStream, QuarterTurnAndAnisotropicSpacingUseLocalPlanes) {
  GGEMSVoxelizedTestFixture const files;
  auto unposed = World();
  unposed.AddVolume(files.Import());
  for (std::size_t axis = 0; axis < 3U; ++axis) {
    SCOPED_TRACE(axis);
    auto const half = static_cast<double>(axis + 1U);
    Vector direction{};
    direction[axis] = 1;
    auto const faces = 1U << ((2U * axis) + 1U);
    std::array const crossings{
      Crossing{
        .parameter_mm = 0.5 * half,
        .owner = 1U,
        .material = axis == 0U ? 2U : 1U,
        .event = 4U,
        .faces = faces,
      },
      Crossing{
        .parameter_mm = 1.5 * half,
        .owner = 0U,
        .material = 0U,
        .event = 3U,
        .faces = faces,
      },
    };
    Check(unposed, {-0.5, -1, -1.5}, direction,
          std::span{crossings}.subspan(axis == 0U ? 0U : 1U), 1U, 1U);
  }
  auto grid = files.Import();
  grid.SetPosition(geometry::MakePositionPM(5'000'000'000LL, 3'000'000'000LL,
                                            -2'000'000'000LL));
  grid.SetRotation(0_deg, 0_deg, 90_deg);
  auto world = World();
  world.AddVolume(grid);
  std::array const crossings{
    Crossing{
      .parameter_mm = 1,
      .owner = 1U,
      .material = 1U,
      .event = 2U,
      .faces = 1U,
    },
    Crossing{
      .parameter_mm = 2,
      .owner = 1U,
      .material = 2U,
      .event = 4U,
      .faces = 2U,
    },
    Crossing{
      .parameter_mm = 3,
      .owner = 0U,
      .material = 0U,
      .event = 3U,
      .faces = 2U,
    },
  };
  Check(world, {6, 1, -3.5}, {0, 1, 0}, crossings);
}

TEST_F(GGEMSVoxelizedStream, MultipleGridsCompeteByDistanceNotRegistration) {
  std::array<std::uint16_t, 2> const labels{10, 20};
  GGEMSVoxelizedTestFixture const files{
    {2U, 1U, 1U},
    "1 2 2",
    labels,
    "10 10 Water\n20 20 Air\n",
  };
  auto grid = files.Import();
  auto world = World();
  grid.SetPosition(geometry::MakePositionPM(5'000'000'000LL, 0, 0));
  world.AddVolume(grid);
  grid.SetPosition(geometry::MakePositionPM(-5'000'000'000LL, 0, 0));
  world.AddVolume(grid);
  std::array const crossings{
    Crossing{
      .parameter_mm = 4,
      .owner = 2U,
      .material = 1U,
      .event = 2U,
      .faces = 1U,
    },
    Crossing{
      .parameter_mm = 5,
      .owner = 2U,
      .material = 2U,
      .event = 4U,
      .faces = 2U,
    },
    Crossing{
      .parameter_mm = 6,
      .owner = 0U,
      .material = 0U,
      .event = 3U,
      .faces = 2U,
    },
    Crossing{
      .parameter_mm = 14,
      .owner = 1U,
      .material = 1U,
      .event = 2U,
      .faces = 1U,
    },
    Crossing{
      .parameter_mm = 15,
      .owner = 1U,
      .material = 2U,
      .event = 4U,
      .faces = 2U,
    },
    Crossing{
      .parameter_mm = 16,
      .owner = 0U,
      .material = 0U,
      .event = 3U,
      .faces = 2U,
    },
  };
  Check(world, {-10, -0.5, -0.5}, {1, 0, 0}, crossings);
}

TEST_F(GGEMSVoxelizedStream, TouchingAnalyticAndVoxelFamiliesContinueBothWays) {
  std::array<std::uint16_t, 2> const labels{10, 20};
  GGEMSVoxelizedTestFixture const files{
    {2U, 1U, 1U},
    "1 2 2",
    labels,
    "10 10 Water\n20 20 Air\n",
  };
  auto world = World();
  world.AddVolume(files.Import());
  geometry::GGEMSBox box;
  box.SetSize(2_mm, 2_mm, 2_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"))
    .SetPosition(geometry::MakePositionPM(2'000'000'000LL, 0, 0));
  world.AddVolume(box);
  box.SetPosition(geometry::MakePositionPM(-2'000'000'000LL, 0, 0));
  world.AddVolume(box);
  std::array const forward{
    Crossing{
      .parameter_mm = 2,
      .owner = 3U,
      .material = 1U,
      .event = 2U,
      .faces = 1U,
    },
    Crossing{
      .parameter_mm = 4,
      .owner = 1U,
      .material = 1U,
      .event = 3U,
      .faces = 2U,
    },
    Crossing{
      .parameter_mm = 5,
      .owner = 1U,
      .material = 2U,
      .event = 4U,
      .faces = 2U,
    },
    Crossing{
      .parameter_mm = 6,
      .owner = 2U,
      .material = 1U,
      .event = 3U,
      .faces = 2U,
    },
    Crossing{
      .parameter_mm = 8,
      .owner = 0U,
      .material = 0U,
      .event = 3U,
      .faces = 2U,
    },
  };
  Check(world, {-5, -0.5, -0.5}, {1, 0, 0}, forward);
  std::array const backward{
    Crossing{
      .parameter_mm = 2,
      .owner = 2U,
      .material = 1U,
      .event = 2U,
      .faces = 2U,
    },
    Crossing{
      .parameter_mm = 4,
      .owner = 1U,
      .material = 2U,
      .event = 3U,
      .faces = 1U,
    },
    Crossing{
      .parameter_mm = 5,
      .owner = 1U,
      .material = 1U,
      .event = 4U,
      .faces = 1U,
    },
    Crossing{
      .parameter_mm = 6,
      .owner = 3U,
      .material = 1U,
      .event = 3U,
      .faces = 1U,
    },
    Crossing{
      .parameter_mm = 8,
      .owner = 0U,
      .material = 0U,
      .event = 3U,
      .faces = 1U,
    },
  };
  Check(world, {5, -0.5, -0.5}, {-1, 0, 0}, backward);
}

TEST_F(GGEMSVoxelizedStream, ExhaustedBoundaryBudgetRemainsUnresolved) {
  std::array<std::uint16_t, 4> const labels{10, 10, 10, 10};
  GGEMSVoxelizedTestFixture const files{
    {4U, 1U, 1U},
    "1 2 2",
    labels,
    "10 10 Water\n",
  };
  auto world = World();
  world.AddVolume(files.Import());
  auto const result =
    Trace(world, {.start = {-3, -0.5, -0.5}, .direction = {1, 0, 0}}, true, 2U);
  EXPECT_EQ(result.trace[0], 2U);
  EXPECT_EQ(result.counts.unresolved_geometry_count, 1U);
  EXPECT_EQ(result.counts.escaped_world_count, 0U);
  EXPECT_EQ(result.counts.completed_history_count, 0U);
}

TEST_F(GGEMSVoxelizedStream, ShallowRotatedEntriesMakeFiniteForwardProgress) {
  std::array<std::uint16_t, 2> const labels{10, 10};
  GGEMSVoxelizedTestFixture const files{
    {2U, 1U, 1U},
    "1 20 2",
    labels,
    "10 10 Water\n",
  };
  std::string evidence{"degrees,incidence,event,parameter_pm,x_pm,y_pm,z_pm\n"};
  for (double const degrees : {15.0, 30.0, 45.0}) {
    double const radians = degrees * std::numbers::pi / 180.0;
    double const cosine = std::cos(radians);
    double const sine = std::sin(radians);
    auto grid = files.Import();
    grid.SetRotation(0_deg, 0_deg, MakeDegrees(degrees));
    auto world = World();
    world.AddVolume(grid);
    ASSERT_NO_THROW(world.Validate());
    for (double const incidence : {0.001, 0.01, 0.05}) {
      SCOPED_TRACE(
        std::format("{} degrees, normal component {}", degrees, incidence));
      double const local_x = -1.0 - (20.0 * incidence);
      Ray const ray{
        .start =
          {
            (cosine * local_x) + (20.0 * sine),
            (sine * local_x) - (20.0 * cosine),
            0.25,
          },
        .direction =
          {
            (cosine * incidence) - sine,
            (sine * incidence) + cosine,
            0,
          },
      };
      auto const result = Trace(world, ray);
      CheckCompletion(result);
      ASSERT_EQ(result.trace[0], 3U);
      std::array<float, 3> previous{
        static_cast<float>(ray.start[0] * k_mm),
        static_cast<float>(ray.start[1] * k_mm),
        static_cast<float>(ray.start[2] * k_mm),
      };
      for (std::size_t index = 0; index < 3U; ++index) {
        auto const offset = 1U + (test::k_trace_stride * index);
        auto const parameter = std::bit_cast<float>(
          static_cast<std::uint32_t>(result.trace[offset + 8U]));
        EXPECT_GT(parameter, 0.0F);
        auto const point = Point(result, offset);
        for (std::size_t axis = 0; axis < 3U; ++axis) {
          EXPECT_TRUE(std::isfinite(point[axis]));
          EXPECT_LE(std::abs(point[axis] -
                             std::fma(parameter,
                                      static_cast<float>(ray.direction[axis]),
                                      previous[axis])),
                    world.GetNavigationTolerancePM());
        }
        evidence += std::format("{},{},{},{},{},{},{}\n", degrees, incidence,
                                index, parameter, point[0], point[1], point[2]);
        previous = point;
      }
    }
  }
  RecordProperty("entry_progress_csv", evidence);
}

namespace {
using GGEMSHybridStream = GGEMSNavigationDeviceTest;

// Each three-family scene has one unique Material per family. Their dense
// identities follow the package order after World, independent of priority.
enum class Family : std::uint8_t { Box = 1U, Mesh, Grid };
/*! \brief Independently authored placements with a prescribed X chord. */
using Slab = std::variant<geometry::GGEMSBox, geometry::GGEMSSphere,
                          geometry::GGEMSTubs, geometry::GGEMSCons,
                          geometry::GGEMSPolyhedra, geometry::GGEMSEllipsoid,
                          geometry::GGEMSTrd, geometry::GGEMSTrap,
                          geometry::GGEMSMesh, geometry::GGEMSVoxelizedVolume>;

auto HybridWorld() -> geometry::GGEMSWorld {
  geometry::GGEMSWorld world;
  world.SetSize(32_mm, 32_mm, 32_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Air"));
  return world;
}

/*! \brief Gives all three families the same prescribed X interval in mm. */
auto MakeSlab(Family family, int left, int right, std::string_view material,
              int y = 0) -> Slab {
  auto const width = right - left;
  auto const position = geometry::MakePositionPM((left + right) * 500'000'000LL,
                                                 y * 1'000'000'000LL, 0);
  if (family == Family::Box) {
    geometry::GGEMSBox box;
    box.SetSize(MakeQuantity<Length>(width, "mm").value(), 4_mm, 4_mm)
      .SetPosition(position)
      .SetMaterial(materials::builtins::BuildBuiltInMaterial(material));
    return box;
  }
  if (family == Family::Grid) {
    std::vector<std::uint16_t> const labels(static_cast<std::size_t>(width),
                                            10U);
    GGEMSVoxelizedTestFixture const files{{labels.size(), 1U, 1U},
                                          "1 4 4",
                                          labels,
                                          std::format("10 10 {}\n", material)};
    auto grid = files.Import();
    grid.SetPosition(position);
    return grid;
  }

  auto const path = std::filesystem::temp_directory_path() /
                    std::format("ggems_hybrid_{}.obj", std::random_device{}());
  std::ofstream output;
  output.exceptions(std::ios::failbit | std::ios::badbit);
  output.open(path, std::ios::out | std::ios::noreplace | std::ios::binary);
  auto const half = width * 0.5;
  for (int z : {-2, 2}) {
    output << std::format("v {} -2 {}\nv {} -2 {}\nv {} 2 {}\nv {} 2 {}\n",
                          -half, z, half, z, half, z, -half, z);
  }
  output << "f 1 3 2\nf 1 4 3\nf 5 6 7\nf 5 7 8\n"
            "f 1 2 6\nf 1 6 5\nf 4 8 7\nf 4 7 3\n"
            "f 1 5 8\nf 1 8 4\nf 2 3 7\nf 2 7 6\n";
  output.close();
  geometry::GGEMSMesh mesh{path};
  std::filesystem::remove(path);
  mesh.SetPosition(position).SetMaterial(
    materials::builtins::BuildBuiltInMaterial(material));
  return mesh;
}

/*!
 * \brief Captures one placement after declaring any relative priority.
 * \param[in,out] world Scene receiving the placement.
 * \param[in,out] source Detached volume to capture.
 * \param[in] lower Previously captured priority target, if any.
 */
auto AddSlab(geometry::GGEMSWorld &world, Slab &source,
             Slab const *lower = nullptr) -> void {
  auto const *target =
    lower == nullptr
      ? nullptr
      : std::visit(
          [](auto const &volume) -> geometry::GGEMSRigidPose const * {
            return &volume;
          },
          *lower);
  std::visit(
    [&](auto &volume) -> void {
      if (target != nullptr) {
        volume.SetPriorityOver(*target);
      }
      world.AddVolume(volume);
    },
    source);
}

struct Medium {
  std::uint32_t volume;
  std::uint32_t material;
};

constexpr Medium k_world{0U, 0U};
constexpr std::uint32_t k_entry{2U};
constexpr std::uint32_t k_exit{3U};
constexpr std::uint32_t k_change{4U};

/*!
 * \brief Creates a central 2 mm Air gap between Water layers.
 * \param[in] air_tail Changes the final block to Air at X = 2 mm.
 * \return One uniform, one mixed and one uniform block in X order.
 */
auto LayeredGrid(bool air_tail = false) -> geometry::GGEMSVoxelizedVolume {
  std::array<std::uint16_t, 12UZ * 4U * 4U> labels{};
  for (std::size_t index = 0U; index < labels.size(); ++index) {
    auto const x = index % 12U;
    labels.at(index) =
      (x == 5U || x == 6U || (air_tail && x >= 8U)) ? 20U : 10U;
  }
  GGEMSVoxelizedTestFixture const files{
    {12U, 4U, 4U}, "1 1 1", labels, "10 10 Water\n20 20 Air\n"};
  return files.Import();
}

/*! \brief Visible interface and medium immediately to its right along X. */
struct Interface {
  double x;
  Medium right;
  std::uint32_t forward;
  std::uint32_t reverse;
};

/*! \brief Reads a hand-authored sequence from any interior start in either
 * direction. */
auto CheckRay(geometry::GGEMSWorld const &world,
              std::span<Interface const> interfaces, double start,
              double direction) -> void {
  Medium initial = k_world;
  Medium left = k_world;
  std::vector<Crossing> crossings;
  for (auto const &plane : interfaces) {
    if (plane.x < start) {
      initial = plane.right;
    }
    auto const distance = (plane.x - start) * direction;
    if (distance > 0) {
      auto const arrival = direction > 0 ? plane.right : left;
      crossings.push_back({
        .parameter_mm = distance,
        .owner = arrival.volume,
        .material = arrival.material,
        .event = direction > 0 ? plane.forward : plane.reverse,
        .faces = std::nullopt,
      });
    }
    left = plane.right;
  }
  if (direction < 0) {
    std::ranges::reverse(crossings);
  }
  Check(world, {start, 0, 0}, {direction, 0, 0}, crossings, initial.volume,
        initial.material);
}

constexpr std::array k_families{Family::Box, Family::Mesh, Family::Grid};

/*! \brief One prototype for either fixed role in the pair matrix. */
struct NamedSlab {
  /*! \brief Shape name for the failure trace. */
  std::string_view name;
  /*! \brief Detached prototype copied for each priority order. */
  Slab shape;
};

/*!
 * \brief Creates ten solids with the same 8 mm central X chord.
 * \param[in] center X coordinate of the chord midpoint in millimeters.
 * \param[in] material Distinct material for this side of the overlap.
 * \return One independent prototype per type in material package order.
 */
auto PairSlabs(int center, std::string_view material)
  -> std::array<NamedSlab, 10> {
  auto const position =
    geometry::MakePositionPM(center * 1'000'000'000LL, 0, 0);
  auto const medium = materials::builtins::BuildBuiltInMaterial(material);
  auto const place = [&](auto &shape) -> Slab {
    return shape.SetPosition(position).SetMaterial(medium);
  };

  // At z = 0 the Cons radius is 4 and the Trd width is 8. At y = 0
  // the Trap width is also 8. The square has a pair of faces at x = ±4.
  std::array const planes{PositionCoordinate{-3'000'000'000LL},
                          PositionCoordinate{3'000'000'000LL}};
  return {{
    {.name = "Box",
     .shape = MakeSlab(Family::Box, center - 4, center + 4, material)},
    {.name = "Sphere", .shape = place(geometry::GGEMSSphere{}.SetRadius(4_mm))},
    {.name = "Tubs",
     .shape = place(geometry::GGEMSTubs{}.SetRadii(4_mm).SetLength(6_mm))},
    {.name = "Cons",
     .shape = place(geometry::GGEMSCons{}
                      .SetNegativeZRadii(0_mm, 3_mm)
                      .SetPositiveZRadii(0_mm, 5_mm)
                      .SetLength(6_mm))},
    {.name = "Polyhedra",
     .shape = place(
       geometry::GGEMSPolyhedra{}
         .SetSideCount(4U)
         .SetStartAngle(45_deg)
         .SetZProfile(planes, std::array{0_mm, 0_mm}, std::array{4_mm, 4_mm}))},
    {.name = "Ellipsoid",
     .shape = place(geometry::GGEMSEllipsoid{}.SetSemiAxes(4_mm, 3_mm, 2_mm))},
    {.name = "Trd",
     .shape = place(geometry::GGEMSTrd{}
                      .SetNegativeZFace(6_mm, 4_mm)
                      .SetPositiveZFace(10_mm, 4_mm)
                      .SetLength(6_mm))},
    {.name = "Trap",
     .shape = place(geometry::GGEMSTrap{}
                      .SetNegativeZFace(4_mm, 6_mm, 10_mm)
                      .SetPositiveZFace(4_mm, 6_mm, 10_mm)
                      .SetLength(6_mm))},
    {.name = "Mesh",
     .shape = MakeSlab(Family::Mesh, center - 4, center + 4, material)},
    {.name = "Voxelized",
     .shape = MakeSlab(Family::Grid, center - 4, center + 4, material)},
  }};
}

/*!
 * \brief Classifies authored placements before packing any device records.
 * \param[in] shape One of the ten pair prototypes.
 * \return Dense material group in package order after World.
 */
auto MaterialGroup(Slab const &shape) -> unsigned {
  if (std::holds_alternative<geometry::GGEMSMesh>(shape)) {
    return 1U;
  }
  if (std::holds_alternative<geometry::GGEMSVoxelizedVolume>(shape)) {
    return 2U;
  }
  return 0U;
}
} // namespace

TEST_F(GGEMSVoxelizedStream, PackedMaterialRunsInBothDirections) {
  for (bool air_tail : {false, true}) {
    SCOPED_TRACE(air_tail);
    auto world = World();
    world.AddVolume(LayeredGrid(air_tail));
    auto voxel = world.BuildVoxelizedDeviceData(std::array{1U, 2U});
    ASSERT_EQ(voxel.records.size(), 1U);
    ASSERT_EQ(voxel.records.front().material_label_offset, 1ULL << 63U);
    ASSERT_EQ(voxel.material_labels.size(), 70U);

    // The seams at ±2 mm are invisible except where the Air tail starts.
    for (double sign : {-1.0, 1.0}) {
      auto const faces = sign > 0 ? 2U : 1U;
      std::vector<Crossing> crossings;
      if (air_tail && sign < 0) {
        crossings.push_back({.parameter_mm = 3.5,
                             .owner = 1U,
                             .material = 1U,
                             .event = k_change,
                             .faces = faces});
      }
      crossings.push_back({.parameter_mm = 4.5,
                           .owner = 1U,
                           .material = 2U,
                           .event = k_change,
                           .faces = faces});
      crossings.push_back({.parameter_mm = 6.5,
                           .owner = 1U,
                           .material = 1U,
                           .event = k_change,
                           .faces = faces});
      if (air_tail && sign > 0) {
        crossings.push_back({.parameter_mm = 7.5,
                             .owner = 1U,
                             .material = 2U,
                             .event = k_change,
                             .faces = faces});
      }
      crossings.push_back({.parameter_mm = 11.5,
                           .owner = 0U,
                           .material = 0U,
                           .event = k_exit,
                           .faces = faces});
      Check(world, {-5.5 * sign, 0.5, 0.5}, {sign, 0, 0}, crossings, 1U,
            air_tail && sign < 0 ? 2U : 1U, &voxel);

      if (!air_tail && sign > 0) {
        // A distinct index in the last uniform block still resolves to Water.
        voxel.material_ids.push_back(1U);
        voxel.material_labels.at(4) = 2U;
        Check(world, {-5.5, 0.5, 0.5}, {1, 0, 0}, crossings, 1U, 1U, &voxel);
      }
    }
  }
}

TEST_F(GGEMSVoxelizedStream, PackedCornerReachesOnlyFinalBlock) {
  // The six side blocks are Air. Crossing all three block planes at zero
  // reaches Water in the mixed block and only the next cell changes to Air.
  std::array<std::uint16_t, 8UZ * 8U * 8U> labels{};
  labels.fill(20U);
  for (std::size_t z = 0U; z < 4U; ++z) {
    for (std::size_t y = 0U; y < 4U; ++y) {
      for (std::size_t x = 0U; x < 4U; ++x) {
        labels.at(x + (8U * y) + (64U * z)) = 10U;
      }
    }
  }
  labels.at(4U + (8U * 4U) + (64U * 4U)) = 10U;
  GGEMSVoxelizedTestFixture const files{
    {8U, 8U, 8U}, "1 1 1", labels, "10 10 Water\n20 20 Air\n"};
  auto world = World();
  world.AddVolume(files.Import());
  auto const voxel = world.BuildVoxelizedDeviceData(std::array{1U, 2U});
  ASSERT_EQ(voxel.records.size(), 1U);
  ASSERT_EQ(voxel.records.front().material_label_offset, 1ULL << 63U);
  ASSERT_EQ(voxel.material_labels.size(), 80U);
  for (double sign : {-1.0, 1.0}) {
    auto const faces = sign > 0 ? 42U : 21U;
    auto const start = -3.5 * sign;
    std::array const crossings{
      Crossing{3.5 + sign, 1U, sign > 0 ? 2U : 1U, k_change, faces},
      Crossing{7.5, 0U, 0U, k_exit, faces},
    };
    Check(world, {start, start, start}, {sign, sign, sign}, crossings, 1U,
          sign > 0 ? 1U : 2U, &voxel);
  }
}

TEST_F(GGEMSHybridStream, PackedUniformBlockInterruptedByBox) {
  auto world = World();
  auto const grid = LayeredGrid();
  world.AddVolume(grid);
  geometry::GGEMSBox box;
  box.SetSize(1_mm, 2_mm, 2_mm)
    .SetPosition(geometry::MakePositionPM(-4'000'000'000LL, 0, 0))
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"))
    .SetPriorityOver(grid);
  world.AddVolume(box);
  auto const voxel = world.BuildVoxelizedDeviceData(std::array{2U, 3U});
  ASSERT_EQ(voxel.records.size(), 1U);
  ASSERT_EQ(voxel.records.front().material_label_offset, 1ULL << 63U);

  // Aluminum precedes Water and Air in the package. The box hides the
  // X = -4 mm cell plane, then yields to Water in cell (2, 2, 2).
  constexpr std::array crossings{
    Crossing{1, 2U, 1U, k_entry, 1U},    Crossing{2, 1U, 2U, k_exit, 2U},
    Crossing{4.5, 1U, 3U, k_change, 2U}, Crossing{6.5, 1U, 2U, k_change, 2U},
    Crossing{11.5, 0U, 0U, k_exit, 2U},
  };
  Check(world, {-5.5, 0.5, 0.5}, {1, 0, 0}, crossings, 1U, 2U, &voxel);
}

TEST_F(GGEMSVoxelizedStream, PackedPoseRefreshKeepsSecondGrid) {
  test::SingleWorker const worker;
  constexpr std::int64_t mm = (1_mm).value;
  auto first = LayeredGrid();
  constexpr std::array<std::uint16_t, 2> labels{10U, 20U};
  GGEMSVoxelizedTestFixture const files{
    {2U, 1U, 1U}, "1 2 2", labels, "10 10 Aluminum\n20 20 Water\n"};
  auto second = files.Import();
  auto const place = [&](std::int64_t y) -> void {
    first.SetPosition(geometry::MakePositionPM(-8 * mm, y, 0));
    second.SetPosition(geometry::MakePositionPM(4 * mm, y, 0));
  };
  place(4 * mm);
  auto world = std::make_shared<geometry::GGEMSWorld>(World());
  world->AttachLiveVolume(first).AttachLiveVolume(second);
  auto voxel = world->BuildVoxelizedDeviceData(std::array{1U, 2U, 3U, 1U});
  ASSERT_EQ(voxel.material_labels.size(), 72U);

  auto source = std::make_shared<sources::GGEMSSource>();
  source->SetAnalytic()
    .SetPrimaryCount(1U)
    .SetEmittedParticleType(particles::GGEMSParticleType::Aionino)
    .SetPositionPicoMeter(-16 * mm, mm / 2, mm / 2)
    .SetDirection(1, 0, 0);
  auto random = std::make_shared<random::GGEMSRandom>();
  random->SetEngine("philox").SetSeed(31U);
  GGEMSRun run;
  run.SetRandom(random);
  run.AddSource(source);
  run.SetWorld(world);
  ASSERT_NO_THROW(run.Initialize());
  ASSERT_NO_THROW(run.Run());
  place(0);
  ASSERT_NO_THROW(run.UpdateGeometry());
  ASSERT_NO_THROW(run.Run());

  // Replay the refreshed poses with the original immutable label payload.
  voxel.records = world->BuildVoxelizedVolumeRecords();
  ASSERT_EQ(voxel.records.size(), 2U);
  ASSERT_EQ(voxel.records.at(0).material_label_offset, 1ULL << 63U);
  ASSERT_EQ(voxel.records.at(1).material_label_offset, 70U);
  ASSERT_EQ(voxel.records.at(1).palette_offset, 2U);
  constexpr std::array crossings{
    Crossing{2, 1U, 1U, k_entry, 1U},  Crossing{7, 1U, 2U, k_change, 2U},
    Crossing{9, 1U, 1U, k_change, 2U}, Crossing{14, 0U, 0U, k_exit, 2U},
    Crossing{19, 2U, 3U, k_entry, 1U}, Crossing{20, 2U, 1U, k_change, 2U},
    Crossing{21, 0U, 0U, k_exit, 2U},
  };
  Check(*world, {-16, 0.5, 0.5}, {1, 0, 0}, crossings, 0U, 0U, &voxel);
}

/*! \brief Checks visible ownership in both orders of every unordered pair. */
TEST_F(GGEMSHybridStream, PairOrders) {
  auto const lefts = PairSlabs(-2, "Water");
  auto const rights = PairSlabs(2, "Aluminum");
  std::set<std::pair<std::size_t, std::size_t>> pairs;
  unsigned scenes{};
  unsigned rays{};
  std::span<NamedSlab const> remaining{rights};
  for (auto const &left : lefts) {
    for (auto const &right : remaining) {
      SCOPED_TRACE(
        std::format("L={} (Water), R={} (Aluminum)", left.name, right.name));
      ASSERT_TRUE(
        pairs.emplace(std::minmax(left.shape.index(), right.shape.index()))
          .second);
      auto const left_group = MaterialGroup(left.shape);
      auto const right_group = MaterialGroup(right.shape);
      ASSERT_LE(left_group, right_group);
      for (bool left_wins : {true, false}) {
        SCOPED_TRACE(left_wins ? "L > R" : "R > L");
        auto world = HybridWorld();
        auto first = left.shape;
        auto second = right.shape;
        // Preserve the original mesh rays on the face diagonal. Only
        // the seven new analytical/mesh pairs use the offset chord.
        if (auto *mesh = std::get_if<geometry::GGEMSMesh>(&second);
            mesh != nullptr && left_group == 0U &&
            !std::holds_alternative<geometry::GGEMSBox>(first)) {
          mesh->SetPosition(
            geometry::MakePositionPM(2'000'000'000LL, 1'000'000'000LL, 0));
        }
        auto &lower = left_wins ? second : first;
        auto &higher = left_wins ? first : second;
        AddSlab(world, lower);
        AddSlab(world, higher, &lower);
        ++scenes;

        // Physical IDs follow capture. All eight analytical types share
        // one group, so even unlike shapes within it use capture order.
        auto const left_id = left_wins ? 2U : 1U;
        auto const right_id = left_wins ? 1U : 2U;
        auto const same_group = left_group == right_group;
        Medium const l{.volume = left_id,
                       .material = same_group ? left_id : 1U};
        Medium const r{.volume = right_id,
                       .material = same_group ? right_id : 2U};
        std::array const sequence{
          Interface{-6, l, k_entry, k_exit},
          left_wins ? Interface{2, r, k_exit, k_entry}
                    : Interface{-2, r, k_entry, k_exit},
          Interface{6, k_world, k_exit, k_entry},
        };
        for (auto const &[start, direction] :
             {std::pair{-10.0, 1.0}, std::pair{10.0, -1.0},
              std::pair{0.25, 1.0}}) {
          CheckRay(world, sequence, start, direction);
          if (HasFatalFailure()) {
            return;
          }
          ++rays;
        }
      }
    }
    remaining = remaining.subspan(1U);
  }
  RecordProperty("unique_pairs", pairs.size());
  RecordProperty("ordered_scenes", scenes);
  RecordProperty("matrix_rays", rays);
  EXPECT_EQ(pairs.size(), 55U);
  EXPECT_EQ(scenes, 110U);
  EXPECT_EQ(rays, 330U);
}

namespace {
/*!
 * \brief Builds a centered Water/Aluminum grid with an internal face at zero.
 * \return Eight 2 mm cells along X, with a 16 mm transverse span.
 */
auto SplitGrid() -> geometry::GGEMSVoxelizedVolume {
  std::array<std::uint16_t, 8> const labels{10, 10, 10, 10, 20, 20, 20, 20};
  GGEMSVoxelizedTestFixture const files{
    {8U, 1U, 1U}, "2 16 16", labels, "10 10 Water\n20 20 Aluminum\n"};
  return files.Import();
}
} // namespace

/*! \brief Recovers the far grid material behind a mesh in both directions. */
TEST_F(GGEMSHybridStream, MeshInsideSplitGrid) {
  SCOPED_TRACE("Tungsten mesh > Water/Aluminum grid");
  auto world = HybridWorld();
  Slab grid = SplitGrid();
  auto mesh = MakeSlab(Family::Mesh, -3, 3, "Tungsten", 1);
  AddSlab(world, grid);
  AddSlab(world, mesh, &grid);

  // The grid owns volume 1. Tungsten precedes its two palette entries.
  constexpr Medium water{.volume = 1U, .material = 2U};
  constexpr Medium tungsten{.volume = 2U, .material = 1U};
  constexpr Medium aluminum{.volume = 1U, .material = 3U};
  constexpr std::array sequence{
    Interface{.x = -8, .right = water, .forward = k_entry, .reverse = k_exit},
    Interface{
      .x = -3, .right = tungsten, .forward = k_entry, .reverse = k_exit},
    Interface{.x = 3, .right = aluminum, .forward = k_exit, .reverse = k_entry},
    Interface{.x = 8, .right = k_world, .forward = k_exit, .reverse = k_entry},
  };
  CheckRay(world, sequence, -10, 1);
  CheckRay(world, sequence, 10, -1);
}

/*! \brief Crosses the Y faces of a rotated insert on an oblique ray. */
TEST_F(GGEMSHybridStream, ObliqueRotatedBoxInsideSplitGrid) {
  SCOPED_TRACE("Tungsten box rotated 90 degrees about Z > Water/Aluminum grid");
  auto world = HybridWorld();
  auto const grid = SplitGrid();
  world.AddVolume(grid);
  geometry::GGEMSBox box;
  box.SetSize(4_mm, 6_mm, 4_mm)
    .SetRotation(0_deg, 0_deg, 90_deg)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Tungsten"))
    .SetPriorityOver(grid);
  world.AddVolume(box);

  // y = 3x/4 reaches y = ±2 at x = ±8/3, before the x = ±3 limits.
  // Cumulative parameters are (x + 10) / 0.8. Check appends World exit.
  constexpr std::array crossings{
    Crossing{.parameter_mm = 5.0 / 2.0,
             .owner = 1U,
             .material = 2U,
             .event = k_entry,
             .faces = std::nullopt},
    Crossing{.parameter_mm = 55.0 / 6.0,
             .owner = 2U,
             .material = 1U,
             .event = k_entry,
             .faces = std::nullopt},
    Crossing{.parameter_mm = 95.0 / 6.0,
             .owner = 1U,
             .material = 3U,
             .event = k_exit,
             .faces = std::nullopt},
    Crossing{.parameter_mm = 45.0 / 2.0,
             .owner = 0U,
             .material = 0U,
             .event = k_exit,
             .faces = std::nullopt},
  };
  Check(world, {-10, -7.5, 0}, {0.8, 0.6, 0}, crossings);
}

TEST_F(GGEMSHybridStream, TransitiveOrders) {
  auto const check = [](std::array<Family, 3> order, bool separated) -> void {
    auto const [low, middle, high] = order;
    Medium const b{1U, static_cast<std::uint32_t>(low)};
    Medium const m{2U, static_cast<std::uint32_t>(middle)};
    Medium const h{3U, static_cast<std::uint32_t>(high)};
    SCOPED_TRACE(std::format("B={}, M={}, H={}, separated={}", b.material,
                             m.material, h.material, separated));
    auto world = HybridWorld();
    auto base = MakeSlab(low, -8, 8, "Water");
    auto insert = MakeSlab(middle, -4, 1, "Aluminum", separated ? 10 : 0);
    auto top = MakeSlab(high, -2, 5, "Tungsten");
    AddSlab(world, base);
    AddSlab(world, insert, &base);
    AddSlab(world, top, &insert);

    std::vector<Interface> sequence{{-8, b, k_entry, k_exit}};
    if (!separated) {
      sequence.push_back({-4, m, k_entry, k_exit});
    }
    // M ends at +1 in H. Its right face never generates an event.
    sequence.push_back({-2, h, k_entry, k_exit});
    sequence.push_back({5, b, k_exit, k_entry});
    sequence.push_back({8, k_world, k_exit, k_entry});
    CheckRay(world, sequence, -10, 1);
    CheckRay(world, sequence, 10, -1);
  };
  auto order = k_families;
  check(order, false);
  while (std::ranges::next_permutation(order).found) {
    check(order, false);
  }
  check({Family::Grid, Family::Mesh, Family::Box}, true);
}

namespace {
auto CheckGantry(double start, double direction) -> void {
  std::array<std::uint16_t, 24UZ * 3U * 3U> labels{};
  for (std::size_t index = 0; index < labels.size(); ++index) {
    labels[index] = (index % 12U) < 6U ? 10U : 20U;
  }
  GGEMSVoxelizedTestFixture const files{
    {24U, 3U, 3U}, "1 1 1", labels, "10 10 Air\n20 20 Water\n"};
  auto world = HybridWorld();
  auto grid = files.Import();
  world.AddVolume(grid);
  geometry::GGEMSBox crystal;
  crystal.SetSize(2_mm, 1_mm, 1_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"));
  geometry::GGEMSTubs gantry;
  gantry.SetRadii(8.5_mm, 4.5_mm)
    .SetLength(6_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Air"))
    .LinearRepeater(crystal, 2U, 12_mm, geometry::GGEMSRepeatAxis::X)
    .SetPriorityOver(grid);
  world.AddVolume(gantry);

  // The gantry and both daughters share one packed target list.
  auto const data = world.BuildAnalyticAuxiliaryBuffer();
  constexpr auto offset = 4U * sizeof(geometry::GGEMSAnalyticOccurrenceRecord);
  std::array<geometry::GGEMSPriorityRecord, 4> records{};
  constexpr auto target_offset =
    offset + sizeof(records) + (3U * sizeof(geometry::GGEMSBoxPoseRecord));
  EXPECT_EQ(target_offset, 416U);
  ASSERT_EQ(data.size(), target_offset + sizeof(std::uint32_t));
  std::memcpy(records.data(), std::span{data}.subspan(offset).data(),
              sizeof(records));
  EXPECT_EQ(records.front().target_id, 1U);
  EXPECT_EQ(records.front().active_count, 0U);
  EXPECT_EQ(records.front().ancestor_scan_mask, 1U);
  // The wall masks the grid and the two crystals are disjoint.
  for (auto const &record : std::span{records}.subspan(1U)) {
    EXPECT_EQ(record.active_count, 1U);
    EXPECT_EQ(record.list_offset, target_offset);
    EXPECT_EQ(record.ancestor_scan_mask, 0U);
  }
  std::uint32_t target{};
  std::memcpy(&target, std::span{data}.last(sizeof(target)).data(),
              sizeof(target));
  EXPECT_EQ(target, 1U);
  ::testing::Test::RecordProperty("auxiliary_bytes", data.size());

  // The grid's changes at -6 and +6 are hidden by different daughters.
  constexpr Medium air{1U, 0U};
  constexpr Medium water{1U, 2U};
  constexpr Medium wall{2U, 0U};
  constexpr Medium left{3U, 1U};
  constexpr Medium right{4U, 1U};
  constexpr std::array sequence{
    Interface{-12, air, k_entry, k_exit},
    Interface{-8.5, wall, k_entry, k_exit},
    Interface{-7, left, k_entry, k_exit},
    Interface{-5, wall, k_exit, k_entry},
    Interface{-4.5, water, k_exit, k_entry},
    Interface{0, air, k_change, k_change},
    Interface{4.5, wall, k_entry, k_exit},
    Interface{5, right, k_entry, k_exit},
    Interface{7, wall, k_exit, k_entry},
    Interface{8.5, water, k_exit, k_entry},
    Interface{12, k_world, k_exit, k_entry},
  };
  CheckRay(world, sequence, start, direction);
}
} // namespace

TEST_F(GGEMSHybridStream, SingleGantryCrossing) { CheckGantry(-11.5, 1); }

TEST_F(GGEMSHybridStream, HollowGantry) {
  CheckGantry(11.5, -1);
  CheckGantry(-6, 1);
}

namespace {
enum class GridOrder : std::uint8_t { AboveRoot, BelowLeaf };

// The Water grid spans [1, 2] mm along X inside four aluminum boxes.
auto NestedBoxes(GridOrder order) -> geometry::GGEMSWorld {
  auto world = HybridWorld();
  auto grid = std::get<geometry::GGEMSVoxelizedVolume>(
    MakeSlab(Family::Grid, 1, 2, "Water"));
  auto const cube = [](Length width) -> geometry::GGEMSBox {
    geometry::GGEMSBox box;
    box.SetSize(width, width, width)
      .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"));
    return box;
  };
  auto a = cube(16_mm);
  auto b = cube(12_mm);
  auto c = cube(8_mm);
  auto d = cube(6_mm);
  if (order == GridOrder::BelowLeaf) {
    world.AddVolume(grid);
    d.SetPriorityOver(grid);
  }
  a.AddVolume(b.AddVolume(c.AddVolume(d)));
  world.AddVolume(a);
  if (order == GridOrder::AboveRoot) {
    world.AddVolume(grid.SetPriorityOver(a));
  }
  return world;
}

auto CheckNestedMasks(geometry::GGEMSWorld const &world,
                      std::array<std::uint32_t, 5> const &expected) -> void {
  auto const data = world.BuildAnalyticAuxiliaryBuffer();
  std::array<geometry::GGEMSPriorityRecord, 5> records{};
  constexpr auto offset =
    records.size() * sizeof(geometry::GGEMSAnalyticOccurrenceRecord);
  ASSERT_GE(data.size(), offset + sizeof(records));
  std::memcpy(records.data(), std::span{data}.subspan(offset).data(),
              sizeof(records));
  std::array<std::uint32_t, 5> masks{};
  std::ranges::transform(records, masks.begin(),
                         &geometry::GGEMSPriorityRecord::ancestor_scan_mask);
  EXPECT_EQ(masks, expected);
}
} // namespace

// A, B, C and D each retain only the World collection. G wins over A.
TEST_F(GGEMSHybridStream, WorldGridBeyondThreeEmptyLevels) {
  auto const world = NestedBoxes(GridOrder::AboveRoot);
  CheckNestedMasks(world, {1U, 2U, 4U, 8U, 0U});

  // D -> G -> D -> C -> B -> A -> World. Check appends the 16 mm exit.
  constexpr auto crossing = [](double x, Medium arrival,
                               std::uint32_t event) -> Crossing {
    return {.parameter_mm = x,
            .owner = arrival.volume,
            .material = arrival.material,
            .event = event,
            .faces = std::nullopt};
  };
  constexpr std::array crossings{
    crossing(1, {.volume = 5U, .material = 2U}, k_entry),
    crossing(2, {.volume = 4U, .material = 1U}, k_exit),
    crossing(3, {.volume = 3U, .material = 1U}, k_exit),
    crossing(4, {.volume = 2U, .material = 1U}, k_exit),
    crossing(6, {.volume = 1U, .material = 1U}, k_exit),
    crossing(8, k_world, k_exit),
  };
  Check(world, {0, 0, 0}, {1, 0, 0}, crossings, 4U, 1U);
}

// G was captured first. D > G leaves A and G incomparable at World.
TEST_F(GGEMSHybridStream, ChildPriorityCannotHideWorldConflict) {
  auto const world = NestedBoxes(GridOrder::BelowLeaf);
  ASSERT_NO_THROW(world.Validate());
  CheckNestedMasks(world, {1U, 1U, 2U, 4U, 8U});
  auto const result =
    Trace(world, {.start = {0, 0, 0}, .direction = {1, 0, 0}});
  EXPECT_EQ(result.trace.at(test::k_initial_owner_index), 5U);
  EXPECT_EQ(result.trace.at(test::k_initial_owner_index + 1U), 1U);
  EXPECT_EQ(result.trace.at(test::k_initial_owner_index + 2U), 0U);
  // The rejected proposal reached the first grid face at X = 1 mm.
  CheckParameter(result,
                 {.expected = k_mm,
                  .norm = 1.0,
                  .budget = world.GetVolumeNavigationTolerancePM(0U)},
                 1U);
  EXPECT_EQ(result.trace.front(), 0);
  EXPECT_EQ(result.counts.completed_history_count, 0U);
  EXPECT_EQ(result.counts.escaped_world_count, 0U);
  EXPECT_EQ(result.counts.unresolved_geometry_count, 1U);
  EXPECT_EQ(result.counts.outside_world_count, 0U);
  EXPECT_EQ(result.counts.overflow_count, 0U);
  EXPECT_EQ(result.observer_counts.record_count, 1U);
  EXPECT_TRUE(result.unchanged_rng);
}

TEST_F(GGEMSHybridStream, ContactAndIncomparableBirth) {
  for (bool overlap : {false, true}) {
    auto world = HybridWorld();
    auto grid = MakeSlab(Family::Grid, -8, 8, "Water");
    auto box = MakeSlab(Family::Box, -6, 0, "Aluminum");
    auto mesh = MakeSlab(Family::Mesh, overlap ? -1 : 0, 6, "Tungsten");
    AddSlab(world, grid);
    AddSlab(world, box, &grid);
    AddSlab(world, mesh, &grid);
    if (!overlap) {
      constexpr std::array sequence{
        Interface{-8, {1, 3}, k_entry, k_exit},
        Interface{-6, {2, 1}, k_entry, k_exit},
        Interface{0, {3, 2}, k_exit, k_exit},
        Interface{6, {1, 3}, k_exit, k_entry},
        Interface{8, k_world, k_exit, k_entry},
      };
      CheckRay(world, sequence, -10, 1);
      CheckRay(world, sequence, 10, -1);
    } else {
      // The mesh penetration is detected at birth on the device.
      ASSERT_NO_THROW(world.Validate());
      auto const result =
        Trace(world, {.start = {-0.5, 0, 0}, .direction = {1, 0, 0}});
      EXPECT_EQ(result.trace[test::k_initial_owner_index + 2U], 2U);
      EXPECT_EQ(result.trace[0], 0);
      EXPECT_EQ(result.counts.completed_history_count, 0U);
      EXPECT_EQ(result.counts.escaped_world_count, 0U);
      EXPECT_EQ(result.counts.unresolved_geometry_count, 1U);
      EXPECT_EQ(result.counts.outside_world_count, 0U);
      EXPECT_EQ(result.counts.overflow_count, 0U);
      EXPECT_EQ(result.observer_counts.record_count, 1U);
    }
  }
}

// Both supports start and end on the same faces. The grid scan follows the
// analytical scan in both scenes, independently of the declared winner.
TEST_F(GGEMSHybridStream, CoincidentEntries) {
  for (bool grid_wins : {false, true}) {
    auto world = HybridWorld();
    auto grid = MakeSlab(Family::Grid, -4, 4, "Water");
    auto box = MakeSlab(Family::Box, -4, 4, "Aluminum");
    auto &lower = grid_wins ? box : grid;
    AddSlab(world, lower);
    AddSlab(world, grid_wins ? grid : box, &lower);
    std::array const sequence{
      Interface{-4, {2U, grid_wins ? 2U : 1U}, k_entry, k_exit},
      Interface{4, k_world, k_exit, k_entry},
    };
    CheckRay(world, sequence, -10, 1);
  }

  auto world = HybridWorld();
  auto base = MakeSlab(Family::Grid, -8, 8, "Water");
  auto box = MakeSlab(Family::Box, -4, 4, "Aluminum");
  auto overlay = MakeSlab(Family::Grid, -4, 4, "Tungsten");
  AddSlab(world, base);
  AddSlab(world, box, &base);
  AddSlab(world, overlay, &base);
  // Only the entry into the lower grid can be committed.
  auto const result =
    Trace(world, {.start = {-10, 0, 0}, .direction = {1, 0, 0}});
  EXPECT_EQ(result.trace[test::k_initial_owner_index + 2U], 0U);
  ASSERT_EQ(result.trace[0], 1);
  EXPECT_EQ(result.trace[2], 1);
  EXPECT_EQ(result.counts.completed_history_count, 0U);
  EXPECT_EQ(result.counts.escaped_world_count, 0U);
  EXPECT_EQ(result.counts.unresolved_geometry_count, 1U);
  EXPECT_EQ(result.counts.outside_world_count, 0U);
  EXPECT_EQ(result.counts.overflow_count, 0U);
}

// A common winner may appear between the two lower supports or after
// both of them. Neither ordering authorizes their overlap.
TEST_F(GGEMSHybridStream, CommonWinnerCannotAuthorizeLowerConflict) {
  for (auto winner : {Family::Box, Family::Grid}) {
    auto world = HybridWorld();
    auto first = MakeSlab(Family::Mesh, -3, 5, "Water");
    auto second = MakeSlab(Family::Grid, -5, 3, "Aluminum");
    AddSlab(world, first);
    AddSlab(world, second);
    auto top = MakeSlab(winner, -4, 4, "Tungsten");
    std::visit(
      [&](auto &volume) -> void {
        volume.SetPriorityOver(std::get<geometry::GGEMSMesh>(first));
      },
      top);
    AddSlab(world, top, &second);
    auto const result =
      Trace(world, {.start = {0.25, 0, 0}, .direction = {1, 0, 0}});
    EXPECT_EQ(result.trace[test::k_initial_owner_index + 2U], 2U);
    EXPECT_EQ(result.trace[0], 0);
    EXPECT_EQ(result.counts.completed_history_count, 0U);
    EXPECT_EQ(result.counts.escaped_world_count, 0U);
    EXPECT_EQ(result.counts.unresolved_geometry_count, 1U);
    EXPECT_EQ(result.counts.outside_world_count, 0U);
    EXPECT_EQ(result.counts.overflow_count, 0U);
  }
}
