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
 * \brief Verifies long local voxel continuation and failed transaction
 * rollback.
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
#include <filesystem>
#include <format>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "GGEMSAnalyticStreamFixture.hh"
#include "GGEMSNavigationTestDevices.hh"
#include "GGEMSOpenCLDeviceInventory.hh"
#include "GGEMSVoxelizedTestFixture.hh"
#include "GGEMS/geometry/GGEMSAnalyticOccurrenceRecord.hh"
#include "GGEMS/geometry/GGEMSBox.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/geometry/GGEMSWorldRecord.hh"
#include "GGEMS/materials/GGEMSEMMaterialPackage.hh"
#include "GGEMS/materials/GGEMSMaterial.hh"
#include "GGEMS/materials/builtins/GGEMSBuiltInMaterials.hh"
#include "GGEMS/opencl/GGEMSOpenCLContext.hh"
#include "GGEMS/opencl/GGEMSOpenCLExternal.hh"
#include "GGEMS/opencl/GGEMSOpenCLKernel.hh"
#include "GGEMS/opencl/GGEMSOpenCLSVMBuffer.hh"
#include "GGEMS/opencl/GGEMSOpenCLSVMHostAccess.hh"
#include "GGEMS/particles/GGEMSParticleState.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/units/GGEMSBytesUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"

namespace {
using namespace ggems;
using namespace ggems::core;
using namespace ggems::units;
using Vec = std::array<double, 3>;

/*! \brief Builds a probe of the common accepted Transport transaction. */
auto ProbeSource() -> std::string_view {
  return R"cl(
#include "transport/GGEMSTransport.clh"
__kernel void local_cursor_probe(
  __global GGEMSWorldRecord const *world,
  __global GGEMSAnalyticVolumeRecord const *analytic,
  __global void const *auxiliary,
  __global GGEMSVoxelizedVolumeRecord const *voxel,
  __global ushort const *labels, __global uint const *palette,
  __global float const *ray, __global uint *output, uint reject_move) {
  GGEMSParticleState particle = {0};
  particle.position_x_pm = ray[0];
  particle.position_y_pm = ray[1];
  particle.position_z_pm = ray[2];
  particle.direction_x = ray[3];
  particle.direction_y = ray[4];
  particle.direction_z = ray[5];
  particle.status = GGEMS_PARTICLE_STATUS_ALIVE;
  GGEMSVoxelCursor cursor = {0};
  ulong owner;
  uint status = GGEMS_SceneLocate(world, analytic, auxiliary, voxel, labels,
    palette, vload3(0, ray), vload3(1, ray), &owner, &cursor);
  output[0] = 0U;
  output[1] = status;
  output[2U + 9U * world->max_boundary_events] = sizeof(GGEMSVoxelCursor);
#ifdef GGEMS_HAS_PRIORITIES
  uint layout = 3U + 9U * world->max_boundary_events;
  output[layout] = sizeof(GGEMSAnalyticOccurrenceRecord);
  output[layout + 1U] = sizeof(GGEMSPriorityRecord);
  output[layout + 2U] = sizeof(GGEMSParticleState);
  __global GGEMSAnalyticOccurrenceRecord const *records = auxiliary;
  output[layout + 3U] = records[0].sibling_bvh_offset;
  __global GGEMSPriorityRecord const *priorities =
    (__global GGEMSPriorityRecord const *)(records + world->occurrence_count);
  for (uint index = 0U; index < world->occurrence_count; ++index) {
    output[layout + 6U + index] = priorities[index].ancestor_scan_mask;
  }
#endif
  if (status != GGEMS_NAVIGATION_RESOLVED) { return; }
  particle.current_volume_id = (uint)(owner >> 32U);
  particle.material_id = (uint)owner;
  uint event = GGEMS_NAVIGATION_EVENT_NONE;
  uint faces = 0U;
  uint previous = GGEMS_VOLUME_ID_WORLD;
  if (reject_move != 0U) {
    particle.position_x_pm = INFINITY;
    GGEMSVoxelCursor proposal = cursor;
    GGEMSBoundaryWitness witness;
    output[2] = GGEMS_SceneFindBoundary(world, analytic, auxiliary, voxel,
      labels, palette, (float3)(INFINITY, ray[1], ray[2]), vload3(1, ray),
      particle.current_volume_id, event, previous, &witness, &proposal);
    output[3] = as_uint(witness.parameter);
    uchar cursor_before[sizeof(GGEMSVoxelCursor)];
    uchar particle_before[sizeof(GGEMSParticleState)];
    for (uint index = 0U; index < sizeof(cursor); ++index) {
      cursor_before[index] = ((uchar *)&cursor)[index];
    }
    for (uint index = 0U; index < sizeof(particle); ++index) {
      particle_before[index] = ((uchar *)&particle)[index];
    }
    output[4] = GGEMS_TransportToNextBoundary(world, analytic, auxiliary, voxel,
      labels, palette, &particle, &event, &faces, &previous, &cursor);
    uint changed = 0U;
    for (uint index = 0U; index < sizeof(cursor); ++index) {
      changed |= cursor_before[index] != ((uchar *)&cursor)[index];
    }
    output[5] = changed;
    changed = 0U;
    for (uint index = 0U; index < sizeof(particle); ++index) {
      changed |= particle_before[index] != ((uchar *)&particle)[index];
    }
    output[6] = changed;
    output[7] = event;
    output[8] = faces;
    output[9] = previous;
    return;
  }
  for (uint index = 0U; index < world->max_boundary_events; ++index) {
#ifdef GGEMS_HAS_PRIORITIES
    if (index == 1U) {
      // Reconcile after turning on the material plane, before the next query.
      output[layout + 4U] = cursor.entry_id;
      particle.direction_x = -1.0F;
      event = GGEMS_NAVIGATION_EVENT_NONE;
      status = GGEMS_SceneLocate(world, analytic, auxiliary, voxel, labels,
        palette, (float3)(particle.position_x_pm, 0.0F, 0.0F),
        (float3)(-1.0F, 0.0F, 0.0F), &owner, &cursor);
      if (status != GGEMS_NAVIGATION_RESOLVED) { return; }
      particle.current_volume_id = (uint)(owner >> 32U);
      particle.material_id = (uint)owner;
      output[layout + 5U] = particle.material_id;
    }
#endif
    uint offset = 2U + 9U * index;
    status = GGEMS_TransportToNextBoundary(world, analytic, auxiliary, voxel,
      labels, palette, &particle, &event, &faces, &previous, &cursor);
    output[0] = index + 1U;
    output[offset] = status;
    output[offset + 1U] = event;
    output[offset + 2U] = faces;
    output[offset + 3U] = particle.current_volume_id;
    output[offset + 4U] = particle.material_id;
    output[offset + 5U] = as_uint(particle.position_x_pm);
    output[offset + 6U] = as_uint(particle.position_y_pm);
    output[offset + 7U] = as_uint(particle.position_z_pm);
    output[offset + 8U] = particle.status;
    if (status != GGEMS_NAVIGATION_RESOLVED ||
        event == GGEMS_NAVIGATION_EVENT_WORLD_EXIT) { break; }
  }
}
)cl";
}

/*! \brief Uploads a nonempty asset, or one valid unused record. */
template <typename Value>
auto Upload(ocl::GGEMSOpenCLContext &context, std::span<Value const> values)
  -> ocl::GGEMSOpenCLSVMBuffer {
  auto result = context.CreateSVMBuffer(
    Bytes{std::max(values.size_bytes(), sizeof(Value))});
  if (values.empty()) {
    ocl::WriteSVMFromHost(result, Value{});
  } else {
    ocl::WriteSVMFromHost(result, values);
  }
  return result;
}

/*! \brief Executes the actual transaction with one tiny host-published grid. */
auto RunCursorProbe(geometry::GGEMSWorld const &world,
                    std::array<float, 6> const &ray, bool reject_move = false)
  -> std::vector<std::uint32_t> {
  auto &context = test::GetSelectedOpenCLContext();
  auto const *grid = world.GetVoxelizedVolume(0U);
  std::vector<materials::GGEMSMaterial> media{world.GetMaterial()};
  for (std::size_t index = 1U; index < world.GetVolumeCount(); ++index) {
    media.push_back(*world.GetVolumeMaterial(index));
  }
  auto const palette_begin = media.size();
  auto const palette = grid->GetMaterials();
  media.insert(media.end(), palette.begin(), palette.end());
  materials::GGEMSEMMaterialPackage const package{media};
  auto const ids = package.GetMaterialIds();
  auto const voxel = world.BuildVoxelizedDeviceData(ids.subspan(palette_begin));
  auto const analytic =
    world.BuildAnalyticDeviceRecords(ids.subspan(1U, palette_begin - 1U));
  auto const record = world.BuildRecord();
  auto const auxiliary = world.BuildAnalyticAuxiliaryBuffer();
  auto world_buffer = Upload(context, std::span{&record, 1U});
  auto voxel_buffer = Upload(context, std::span{voxel.records});
  auto analytic_buffer = Upload(context, std::span{analytic});
  auto auxiliary_buffer = Upload(context, std::span{auxiliary});
  auto labels_buffer = Upload(context, std::span{voxel.material_labels});
  auto palette_buffer = Upload(context, std::span{voxel.material_ids});
  auto ray_buffer = Upload(context, std::span<float const>{ray});
  std::vector<std::uint32_t> result(
    3U + (9U * static_cast<std::size_t>(record.max_boundary_events)) +
      (world.HasPriorities() ? 6U + world.GetVolumeCount() : 0U),
    0U);
  auto result_buffer = Upload(context, std::span<std::uint32_t const>{result});
  std::string const probe_source{ProbeSource()};
  auto const probe_options = std::format(
    "-I{}{}", std::filesystem::path{GGEMS_TEST_KERNEL_ROOT}.generic_string(),
    world.HasPriorities() ? " -DGGEMS_HAS_PRIORITIES=1" : "");
  auto const &program =
    test::GetAnalyticTraceProgram(probe_source, probe_options);
  ocl::GGEMSOpenCLKernel kernel{
    context, cl::Kernel(program, "local_cursor_probe"), "local_cursor_probe"};
  kernel.SetArgSVMPointer(0U, world_buffer.GetData());
  kernel.SetArgSVMPointer(1U, analytic_buffer.GetData());
  kernel.SetArgSVMPointer(2U, auxiliary_buffer.GetData());
  kernel.SetArgSVMPointer(3U, voxel_buffer.GetData());
  kernel.SetArgSVMPointer(4U, labels_buffer.GetData());
  kernel.SetArgSVMPointer(5U, palette_buffer.GetData());
  kernel.SetArgSVMPointer(6U, ray_buffer.GetData());
  kernel.SetArgSVMPointer(7U, result_buffer.GetData());
  kernel.SetArg(8U, static_cast<cl_uint>(reject_move));
  kernel.Run({1U}, {1U});
  ocl::ReadSVMToHost(result_buffer, std::span{result});
  return result;
}

/*! \brief Returns a 100 mm cubic Vacuum World. */
auto World() -> geometry::GGEMSWorld {
  geometry::GGEMSWorld world;
  world.SetSize(100_mm, 100_mm, 100_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Vacuum"));
  return world;
}

/*! \brief Independent 30 degree Y rotation followed by fixed translation. */
auto Transform(Vec const &local, bool position) -> Vec {
  double const cosine = std::numbers::sqrt3 / 2;
  return {
    (cosine * local[0]) + (0.5 * local[2]) + (position ? 5.0 : 0.0),
    local[1] + (position ? -3.0 : 0.0),
    (-0.5 * local[0]) + (cosine * local[2]) + (position ? 4.0 : 0.0),
  };
}

/*! \brief Creates alternating material cells in X-fastest order. */
auto Labels(std::array<std::size_t, 3> const &dimensions)
  -> std::vector<std::uint16_t> {
  std::vector<std::uint16_t> labels;
  for (std::size_t z = 0; z < dimensions[2]; ++z) {
    for (std::size_t y = 0; y < dimensions[1]; ++y) {
      for (std::size_t x = 0; x < dimensions[0]; ++x) {
        labels.push_back(((x + y + z) % 2U) == 0U ? 10U : 20U);
      }
    }
  }
  return labels;
}

using GGEMSVoxelizedLocalCursor = GGEMSNavigationDeviceTest;
} // namespace

TEST_F(GGEMSVoxelizedLocalCursor,
       ThousandsOfPosedMaterialChangesPreserveOwnership) {
  for (std::size_t axis = 0; axis < 3U; ++axis) {
    std::array<std::size_t, 3> dimensions{2U, 3U, 2U};
    dimensions[axis] = 4096U;
    Vec spacing{1.0, 2.0, 1.0};
    spacing[axis] = 0.01;
    auto const labels = Labels(dimensions);
    test::GGEMSVoxelizedTestFixture const files{
      dimensions,
      std::format("{} {} {}", spacing[0], spacing[1], spacing[2]),
      labels,
      "10 10 Water\n20 20 Air\n",
    };
    auto grid = files.Import();
    grid.SetRotation(0_deg, 30_deg, 0_deg);
    grid.SetPosition(geometry::MakePositionPM(5'000'000'000LL, -3'000'000'000LL,
                                              4'000'000'000LL));
    auto world = World();
    world.AddVolume(grid);
    ASSERT_NO_THROW(world.Validate());
    auto const packed =
      world.BuildVoxelizedDeviceData(std::array{1U, 2U}).records.front();
    auto const &pose = packed.pose;
    std::array<Vec, 3> const axes{
      Vec{pose.axis_x_x, pose.axis_x_y, pose.axis_x_z},
      Vec{pose.axis_y_x, pose.axis_y_y, pose.axis_y_z},
      Vec{pose.axis_z_x, pose.axis_z_y, pose.axis_z_z},
    };
    Vec const center{pose.center_x_pm, pose.center_y_pm, pose.center_z_pm};
    Vec const half_extent{
      packed.half_extent_x_pm,
      packed.half_extent_y_pm,
      packed.half_extent_z_pm,
    };
    for (double const sign : {-1.0, 1.0}) {
      SCOPED_TRACE(std::format("axis {}, sign {}", axis, sign));
      Vec local{};
      std::array<std::size_t, 3> cell{};
      for (std::size_t component = 0; component < 3U; ++component) {
        cell[component] = dimensions[component] / 2U;
        local[component] =
          (static_cast<double>(cell[component]) + 0.5 -
           (0.5 * static_cast<double>(dimensions[component]))) *
          spacing[component];
      }
      cell[axis] = sign > 0 ? 0U : dimensions[axis] - 1U;
      local[axis] = -sign * 20.475;
      auto const start = Transform(local, true);
      Vec local_direction{};
      local_direction[axis] = sign;
      auto const direction = Transform(local_direction, false);
      std::array<float, 6> const ray{
        static_cast<float>(start[0] * 1.0e9),
        static_cast<float>(start[1] * 1.0e9),
        static_cast<float>(start[2] * 1.0e9),
        static_cast<float>(direction[0]),
        static_cast<float>(direction[1]),
        static_cast<float>(direction[2]),
      };
      auto const result = RunCursorProbe(world, ray);
      RecordProperty("private_cursor_bytes", result.back());
      ASSERT_EQ(result[1], 0U);
      ASSERT_EQ(result[0], 4097U);
      auto const faces = 1U << ((2U * axis) + (sign > 0 ? 1U : 0U));
      Vec previous{ray[0], ray[1], ray[2]};
      for (std::size_t event = 0; event < 4096U; ++event) {
        auto const offset = 2U + (9U * event);
        bool const internal = event < 4095U;
        if (internal) {
          if (sign > 0) {
            ++cell[axis];
          } else {
            --cell[axis];
          }
        }
        auto const material =
          static_cast<std::uint32_t>(1U + ((cell[0] + cell[1] + cell[2]) % 2U));
        std::array const actual{
          result[offset],      result[offset + 1U], result[offset + 2U],
          result[offset + 3U], result[offset + 4U],
        };
        std::array const expected{
          0U,
          internal ? 4U : 3U,
          faces,
          internal ? 1U : 0U,
          internal ? material : 0U,
        };
        ASSERT_EQ(actual, expected) << "event " << event;
        double progress{};
        for (std::size_t component = 0; component < 3U; ++component) {
          auto const point =
            std::bit_cast<float>(result[offset + 5U + component]);
          ASSERT_TRUE(std::isfinite(point));
          progress += (point - previous[component]) * direction[component];
          previous[component] = point;
        }
        EXPECT_GT(progress, 0.0) << "event " << event;
      }
      double outer_residual = -half_extent[axis];
      for (std::size_t component = 0; component < 3U; ++component) {
        outer_residual += (sign * axes[axis][component]) *
                          (previous[component] - center[component]);
      }
      RecordProperty(std::format("axis{}_{}_outer_residual_pm", axis,
                                 sign > 0 ? "positive" : "negative"),
                     outer_residual);
      RecordProperty("outer_surface_half_band_pm", packed.tolerance_pm);
      EXPECT_LE(std::abs(outer_residual), packed.tolerance_pm)
        << "Accepted grid exit must lie in its actual uploaded surface band";
      auto const terminal = 2U + (9U * 4096U);
      EXPECT_EQ(result[terminal], 0U);
      EXPECT_EQ(result[terminal + 1U], 1U);
      EXPECT_EQ(result[terminal + 3U], 0xFFFF'FFFFU);
      double world_plane{};
      for (std::size_t component = 0; component < 3U; ++component) {
        auto const point =
          std::bit_cast<float>(result[terminal + 5U + component]);
        ASSERT_TRUE(std::isfinite(point));
        world_plane =
          std::max(world_plane, std::abs(static_cast<double>(point)));
      }
      EXPECT_LE(std::abs(world_plane - 50.0e9),
                world.GetNavigationTolerancePM());
      EXPECT_EQ(sizeof(particles::GGEMSParticleState), 80U);
    }
  }
}

namespace {
/*! \brief Requires byte-for-byte rollback after a valid boundary proposal. */
auto CheckRejectedMove(geometry::GGEMSWorld const &world,
                       std::array<float, 6> const &ray) -> void {
  auto const result = RunCursorProbe(world, ray, true);
  ASSERT_EQ(result[1], 0U);
  EXPECT_EQ(result[2], 0U);
  EXPECT_GT(std::bit_cast<float>(result[3]), 0.0F);
  EXPECT_EQ(result[4], 2U);
  std::array const untouched{
    result[5], result[6], result[7], result[8], result[9],
  };
  EXPECT_EQ(untouched, (std::array{0U, 0U, 0U, 0U, 0U}));
}
} // namespace

TEST_F(GGEMSVoxelizedLocalCursor,
       RejectedGlobalMovePreservesParticleAndCursor) {
  test::GGEMSVoxelizedTestFixture const files;
  auto world = World();
  world.AddVolume(files.Import());
  std::array<float, 6> const ray{-0.5e9F, -1.0e9F, -1.5e9F, 1, 0, 0};
  CheckRejectedMove(world, ray);
}

TEST_F(GGEMSVoxelizedLocalCursor,
       NearDiagonalRetainsAccumulatedPlaneSeparation) {
  std::array<std::size_t, 3> const dimensions{64U, 64U, 1U};
  auto const labels = Labels(dimensions);
  test::GGEMSVoxelizedTestFixture const files{
    dimensions,
    "1 1 1",
    labels,
    "10 10 Water\n20 20 Air\n",
  };
  auto world = World();
  world.AddVolume(files.Import());
  ASSERT_NO_THROW(world.Validate());
  float const tolerance = world.GetVolumeNavigationTolerancePM(0U);
  float const slope = 1.0F + (0.5F * tolerance / 1.0e9F);
  std::array<float, 6> const ray{-31.5e9F, -31.5e9F, 0.0F, 1.0F, slope, 0.0F};
  auto const result = RunCursorProbe(world, ray);
  ASSERT_EQ(result[1], 0U);
  std::uint32_t single_x{};
  std::uint32_t single_y{};
  std::uint32_t air_intervals{};
  for (std::size_t index = 0; index < result[0]; ++index) {
    auto const offset = 2U + (9U * index);
    ASSERT_EQ(result[offset], 0U);
    if (result[offset + 1U] != 4U) {
      continue;
    }
    // At these central planes, the two ray parameters differ by many surface
    // bands. They must no longer be merged as simultaneous corner events.
    auto const x = std::bit_cast<float>(result[offset + 5U]);
    if (std::abs(x) < 10.0e9F) {
      single_x += result[offset + 2U] == 2U ? 1U : 0U;
      single_y += result[offset + 2U] == 8U ? 1U : 0U;
      air_intervals += result[offset + 4U] == 2U ? 1U : 0U;
    }
  }
  EXPECT_GT(single_x, 0U);
  EXPECT_GT(single_y, 0U);
  EXPECT_GT(air_intervals, 0U);
  auto const terminal = 2U + (9U * (static_cast<std::size_t>(result[0]) - 1U));
  EXPECT_EQ(result[terminal + 1U], 1U);
  RecordProperty("single_x_events", single_x);
  RecordProperty("single_y_events", single_y);
  RecordProperty("air_intervals", air_intervals);
}

namespace {
/*!
 * \brief Checks relocation after a turn at the X = -2 mm material plane.
 *
 * The straight visit caches box 2 ahead. Reversing at the plane must enter
 * box 3 behind the starting point.
 * \param[in] files Grid with the material plane and the same outer support.
 */
auto CheckHybridTurn(test::GGEMSVoxelizedTestFixture const &files) -> void {
  auto grid = files.Import();
  auto world = World();
  world.AddVolume(grid);
  auto add = [&](std::int64_t x, std::int64_t y) -> void {
    geometry::GGEMSBox box;
    box.SetSize(0.5_mm, 1_mm, 1_mm)
      .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"))
      .SetPosition(geometry::MakePositionPM(x, y, 0))
      .SetPriorityOver(grid);
    world.AddVolume(box);
  };
  add(1'250'000'000LL, 0);
  add(-3'250'000'000LL, 0);
  // Five analytical siblings force the mixed BVH2 path with a leading grid.
  for (auto y : {5LL, 10LL, 15LL}) {
    add(0, y * 1'000'000'000LL);
  }
  auto const result = RunCursorProbe(world, {-2.5e9F, 0, 0, 1, 0, 0});
  ASSERT_EQ(result[1], 0U);
  ASSERT_EQ(result[0], 5U);
  auto const layout = std::span{result}.last(7U + world.GetVolumeCount());
  EXPECT_EQ(layout[0], 88U);
  EXPECT_EQ(layout[1], sizeof(geometry::GGEMSAnalyticOccurrenceRecord));
  EXPECT_EQ(layout[2], sizeof(geometry::GGEMSPriorityRecord));
  EXPECT_EQ(layout[3], sizeof(particles::GGEMSParticleState));
  EXPECT_NE(layout[4], 0U);
  EXPECT_EQ(layout[5], 2U);
  EXPECT_EQ(layout[6], 2U);
  // The grid needs the indexed World search. Each box either wins against
  // the grid or misses it, and all five boxes are mutually disjoint.
  auto const masks = layout.subspan(7U);
  EXPECT_EQ(masks.front(), 1U);
  for (auto const mask : masks.subspan(1U)) {
    EXPECT_EQ(mask, 0U);
  }
  constexpr std::array expected_x{-2.0, -3.0, -3.5, -4.0, -50.0};
  constexpr std::array events{4U, 2U, 3U, 3U, 1U};
  constexpr std::array owners{1U, 3U, 1U, 0U, 0xFFFFFFFFU};
  constexpr std::array materials{3U, 1U, 2U, 0U, 0xFFFFFFFFU};
  for (std::size_t index = 0; index < expected_x.size(); ++index) {
    SCOPED_TRACE(index);
    auto const offset = 2U + (9U * index);
    EXPECT_EQ(result[offset], 0U);
    EXPECT_EQ(result[offset + 1U], events[index]);
    EXPECT_EQ(result[offset + 3U], owners[index]);
    EXPECT_EQ(result[offset + 4U], materials[index]);
    EXPECT_NEAR(std::bit_cast<float>(result[offset + 5U]),
                expected_x[index] * 1.0e9, world.GetNavigationTolerancePM());
  }
}
} // namespace

TEST_F(GGEMSVoxelizedLocalCursor, HybridTurnReplacesCachedEntry) {
  std::array<std::uint16_t, 8> const labels{10, 10, 20, 20, 20, 20, 20, 20};
  test::GGEMSVoxelizedTestFixture const files{
    {8U, 1U, 1U}, "1 4 4", labels, "10 10 Water\n20 20 Air\n"};
  CheckHybridTurn(files);
}

TEST_F(GGEMSVoxelizedLocalCursor, PackedTurnAndRejectedMoveAtBlockSeam) {
  // Same support and material plane at X = -2 mm, now between uniform blocks.
  std::array<std::uint16_t, 16> const labels{10, 10, 10, 10, 20, 20, 20, 20,
                                             20, 20, 20, 20, 20, 20, 20, 20};
  test::GGEMSVoxelizedTestFixture const files{
    {16U, 1U, 1U}, "0.5 4 4", labels, "10 10 Water\n20 20 Air\n"};
  auto world = World();
  world.AddVolume(files.Import());
  auto const data = world.BuildVoxelizedDeviceData(std::array{1U, 2U});
  ASSERT_EQ(data.records.size(), 1U);
  ASSERT_EQ(data.records.front().material_label_offset, 1ULL << 63U);
  ASSERT_EQ(data.material_labels.size(), 8U);
  CheckRejectedMove(world, {-2.5e9F, 0, 0, 1, 0, 0});
  CheckHybridTurn(files);
}
