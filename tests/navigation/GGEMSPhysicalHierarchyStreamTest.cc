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
 * \brief Verifies nested physical ownership through the common OpenCL worker.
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
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "GGEMSOpenCLDeviceInventory.hh"

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/GGEMSRun.hh"
#include "GGEMS/geometry/GGEMSBox.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/GGEMSPolyhedra.hh"
#include "GGEMS/geometry/GGEMSSphere.hh"
#include "GGEMS/geometry/GGEMSVolumeAuthoring.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/materials/GGEMSEMMaterialPackage.hh"
#include "GGEMS/materials/GGEMSMaterial.hh"
#include "GGEMS/materials/builtins/GGEMSBuiltInMaterials.hh"
#include "GGEMS/observer/GGEMSTransportObserver.hh"
#include "GGEMS/opencl/GGEMSOpenCL.hh"
#include "GGEMS/opencl/GGEMSOpenCLContext.hh"
#include "GGEMS/opencl/GGEMSOpenCLExternal.hh"
#include "GGEMS/opencl/GGEMSOpenCLProgram.hh"
#include "GGEMS/particles/GGEMSParticleTypes.hh"
#include "GGEMS/random/GGEMSRandom.hh"
#include "GGEMS/sources/GGEMSSource.hh"
#include "GGEMS/sources/GGEMSSourceRecord.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"

#include "GGEMSAnalyticStreamFixture.hh"
#include "GGEMSNavigationTestDevices.hh"

namespace {
using namespace ggems;
using namespace ggems::core;
using namespace ggems::units;
using Vec = std::array<double, 3>;
constexpr double k_mm{1.0e9};
constexpr std::uint32_t k_exterior{0xFFFF'FFFFU};

struct Crossing {
  double parameter_mm;
  std::uint32_t arrival;
  std::uint32_t event;
  std::uint32_t face_mask{0U};
};

struct Scene {
  std::string name;
  geometry::GGEMSWorld world;
  Vec start{-60, 0, 0};
  Vec direction{1, 0, 0};
  std::vector<Crossing> crossings;
  std::uint32_t initial_owner{0U};
};

auto Position(Vec const &value) -> geometry::Position3PM {
  return geometry::MakePositionPM(std::llround(value[0] * k_mm),
                                  std::llround(value[1] * k_mm),
                                  std::llround(value[2] * k_mm));
}

auto World() -> geometry::GGEMSWorld {
  geometry::GGEMSWorld world;
  world.SetSize(200_mm, 200_mm, 200_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Vacuum"));
  return world;
}

auto Box(Length x, Length y, Length z, Vec center = {0, 0, 0},
         char const *material = "Water") -> geometry::GGEMSBox {
  geometry::GGEMSBox box;
  box.SetSize(x, y, z)
    .SetPosition(Position(center))
    .SetMaterial(materials::builtins::BuildBuiltInMaterial(material));
  return box;
}

auto Sphere(Length radius, Vec center = {0, 0, 0}) -> geometry::GGEMSSphere {
  geometry::GGEMSSphere sphere;
  sphere.SetRadius(radius)
    .SetPosition(Position(center))
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"));
  return sphere;
}

auto NestedWorld() -> geometry::GGEMSWorld {
  auto world = World();
  world.AddVolume(Box(60_mm, 40_mm, 40_mm));
  world.AddVolume(Sphere(10_mm), 1U);
  return world;
}

// Goldens use independent central chords, slab intervals, and quarter turns.
// Events are explicit: descendant entry2, ancestor/sibling departure3, World1.
auto Scenes() -> std::vector<Scene> {
  std::vector<Scene> scenes;
  auto const nested = NestedWorld();
  scenes.push_back(
    {.name = "H1 World Box Sphere Box World",
     .world = nested,
     .crossings = {{30, 1, 2}, {50, 2, 2}, {70, 1, 3}, {90, 0, 3}}});
  scenes.push_back({.name = "H1 birth in mother material",
                    .world = nested,
                    .start = {-20, 0, 0},
                    .crossings = {{10, 2, 2}, {30, 1, 3}, {50, 0, 3}},
                    .initial_owner = 1U});
  scenes.push_back({.name = "H1 birth in nested daughter",
                    .world = nested,
                    .start = {0, 0, 0},
                    .crossings = {{10, 1, 3}, {30, 0, 3}},
                    .initial_owner = 2U});
  scenes.push_back({.name = "H1 daughter boundary birth outward",
                    .world = nested,
                    .start = {10, 0, 0},
                    .crossings = {{20, 0, 3}},
                    .initial_owner = 1U});
  scenes.push_back({.name = "H1 daughter boundary birth inward",
                    .world = nested,
                    .start = {10, 0, 0},
                    .direction = {-1, 0, 0},
                    .crossings = {{20, 1, 3}, {40, 0, 3}},
                    .initial_owner = 2U});

  auto depth_three = World();
  depth_three.AddVolume(Box(80_mm, 60_mm, 60_mm));
  depth_three.AddVolume(Sphere(20_mm), 1U);
  depth_three.AddVolume(Box(12_mm, 6_mm, 8_mm, {4, 0, 0}, "Air"), 2U);
  scenes.push_back({.name = "H2 three physical levels forward",
                    .world = depth_three,
                    .crossings = {{20, 1, 2},
                                  {40, 2, 2},
                                  {58, 3, 2},
                                  {70, 2, 3},
                                  {80, 1, 3},
                                  {100, 0, 3}}});
  scenes.push_back({.name = "H2 three physical levels reverse",
                    .world = depth_three,
                    .start = {60, 0, 0},
                    .direction = {-1, 0, 0},
                    .crossings = {{20, 1, 2},
                                  {40, 2, 2},
                                  {50, 3, 2},
                                  {62, 2, 3},
                                  {80, 1, 3},
                                  {100, 0, 3}}});
  scenes.push_back({.name = "H2 birth at deepest owner",
                    .world = depth_three,
                    .start = {4, 0, 0},
                    .crossings = {{6, 2, 3}, {16, 1, 3}, {36, 0, 3}},
                    .initial_owner = 3U});

  for (bool reversed : {false, true}) {
    auto siblings = World();
    siblings.AddVolume(Box(80_mm, 60_mm, 60_mm));
    auto const sphere = Sphere(5_mm, {-15, 0, 0});
    auto const box = Box(8_mm, 10_mm, 12_mm, {15, 0, 0}, "Air");
    if (reversed) {
      siblings.AddVolume(box, 1U).AddVolume(sphere, 1U);
    } else {
      siblings.AddVolume(sphere, 1U).AddVolume(box, 1U);
    }
    for (double x : {-24.0, 0.0, 24.0}) {
      siblings.AddVolume(Box(4_mm, 4_mm, 4_mm, {x, 20, 0}), 1U);
    }
    std::uint32_t const left = reversed ? 3U : 2U;
    std::uint32_t const right = reversed ? 2U : 3U;
    // Both independent rays begin in the mother with no preceding boundary.
    scenes.push_back({.name = "H3 interior ray toward the box",
                      .world = siblings,
                      .start = {0, 0, 0},
                      .direction = {1, 0, 0},
                      .crossings = {{11, right, 2}, {19, 1, 3}, {40, 0, 3}},
                      .initial_owner = 1U});
    scenes.push_back({.name = "H3 reversed interior ray toward the sphere",
                      .world = siblings,
                      .start = {0, 0, 0},
                      .direction = {-1, 0, 0},
                      .crossings = {{10, left, 2}, {20, 1, 3}, {40, 0, 3}},
                      .initial_owner = 1U});
    scenes.push_back({.name = reversed ? "H3 reversed daughter registration"
                                       : "H3 ordered daughters",
                      .world = siblings,
                      .crossings = {{20, 1, 2},
                                    {40, left, 2},
                                    {50, 1, 3},
                                    {71, right, 2},
                                    {79, 1, 3},
                                    {100, 0, 3}}});
  }

  auto posed = World();
  auto mother = Box(80_mm, 40_mm, 30_mm, {10, -5, 3});
  mother.SetRotation(0_deg, 0_deg, 90_deg);
  auto daughter = Box(12_mm, 8_mm, 10_mm, {6, 3, -1}, "Aluminum");
  daughter.SetRotation(0_deg, 0_deg, 90_deg);
  posed.AddVolume(mother).AddVolume(daughter, 1U);
  scenes.push_back(
    {.name = "H4 composed local poses forward",
     .world = posed,
     .start = {7, -55, 2},
     .direction = {0, 1, 0},
     .crossings = {{10, 1, 2}, {52, 2, 2}, {60, 1, 3}, {90, 0, 3}}});
  scenes.push_back(
    {.name = "H4 composed local poses reverse",
     .world = posed,
     .start = {7, 45, 2},
     .direction = {0, -1, 0},
     .crossings = {{10, 1, 2}, {40, 2, 2}, {48, 1, 3}, {90, 0, 3}}});

  auto sphere_frame = World();
  auto sphere_parent = Sphere(30_mm);
  sphere_parent.SetRotation(0_deg, 0_deg, 90_deg);
  sphere_frame.AddVolume(sphere_parent);
  sphere_frame.AddVolume(Box(8_mm, 4_mm, 6_mm, {10, 0, 0}), 1U);
  scenes.push_back(
    {.name = "H4 rotated Sphere carries its daughter frame",
     .world = sphere_frame,
     .start = {0, -60, 0},
     .direction = {0, 1, 0},
     .crossings = {{30, 1, 2}, {66, 2, 2}, {74, 1, 3}, {90, 0, 3}}});

  auto touching = World();
  touching.AddVolume(Box(60_mm, 40_mm, 40_mm));
  touching.AddVolume(Box(30_mm, 16_mm, 16_mm, {-15, 0, 0}, "Aluminum"), 1U);
  touching.AddVolume(Box(10_mm, 16_mm, 16_mm, {5, 0, 0}, "Aluminum"), 1U);
  scenes.push_back(
    {.name = "H5 coincident ancestor entry and sibling contact",
     .world = touching,
     .crossings = {{30, 2, 2}, {60, 3, 3}, {70, 1, 3}, {90, 0, 3}}});
  scenes.push_back(
    {.name = "H5 coincident ancestor exit in reverse",
     .world = touching,
     .start = {60, 0, 0},
     .direction = {-1, 0, 0},
     .crossings = {{30, 1, 2}, {50, 3, 2}, {60, 2, 3}, {90, 0, 3}}});
  scenes.push_back({.name = "H5 birth at sibling contact",
                    .world = touching,
                    .start = {0, 0, 0},
                    .crossings = {{10, 1, 3}, {30, 0, 3}},
                    .initial_owner = 3U});

  auto coincident = World();
  coincident.AddVolume(Box(60_mm, 40_mm, 40_mm));
  coincident.AddVolume(Box(40_mm, 20_mm, 20_mm, {10, 0, 0}, "Aluminum"), 1U);
  coincident.AddVolume(Box(20_mm, 10_mm, 10_mm, {10, 0, 0}, "Air"), 2U);
  scenes.push_back({
    .name = "H6 three coincident positive X faces exit in one step",
    .world = coincident,
    .crossings =
      {
        {.parameter_mm = 30, .arrival = 1, .event = 2},
        {.parameter_mm = 50, .arrival = 2, .event = 2},
        {.parameter_mm = 70, .arrival = 3, .event = 2},
        {.parameter_mm = 90, .arrival = 0, .event = 3},
      },
  });
  scenes.push_back({
    .name = "H6 three coincident faces enter the deepest owner in reverse",
    .world = coincident,
    .start = {60, 0, 0},
    .direction = {-1, 0, 0},
    .crossings =
      {
        {.parameter_mm = 30, .arrival = 3, .event = 2},
        {.parameter_mm = 50, .arrival = 2, .event = 3},
        {.parameter_mm = 70, .arrival = 1, .event = 3},
        {.parameter_mm = 90, .arrival = 0, .event = 3},
      },
  });

  for (bool contact : {false, true}) {
    for (bool reversed : {false, true}) {
      auto siblings = World();
      auto const near_surface = Box(8_mm, 100_mm, 20_mm, {-20, 45, 0});
      auto const near_center =
        Box(8_mm, 10_mm, 12_mm, {contact ? -12.0 : -10.0, 0, 0}, "Air");
      if (reversed) {
        siblings.AddVolume(near_center).AddVolume(near_surface);
      } else {
        siblings.AddVolume(near_surface).AddVolume(near_center);
      }
      std::uint32_t const first = reversed ? 2U : 1U;
      std::uint32_t const second = reversed ? 1U : 2U;
      siblings.AddVolume(Box(4_mm, 4_mm, 4_mm, {0, -45, 0}, "Aluminum"), first);
      // The first surface is closer although its center is farther away.
      std::vector<Crossing> crossings{
        {.parameter_mm = 36, .arrival = first, .event = 2},
        {.parameter_mm = 38, .arrival = 3, .event = 2},
        {.parameter_mm = 42, .arrival = first, .event = 3},
        {.parameter_mm = 44, .arrival = contact ? second : 0U, .event = 3},
      };
      if (!contact) {
        crossings.push_back(
          {.parameter_mm = 46, .arrival = second, .event = 2});
      }
      crossings.push_back(
        {.parameter_mm = contact ? 52.0 : 54.0, .arrival = 0, .event = 3});
      scenes.push_back({
        .name = std::format("H6 World siblings contact={} reversed={}", contact,
                            reversed),
        .world = siblings,
        .crossings = crossings,
      });
    }
  }

  auto hollow = World();
  geometry::GGEMSPolyhedra polygon;
  std::array const z{units::PositionCoordinate{-15'000'000'000LL},
                     units::PositionCoordinate{15'000'000'000LL}};
  std::array const inner{6_mm, 6_mm};
  std::array const outer{12_mm, 12_mm};
  polygon.SetSideCount(4U)
    .SetStartAngle(45_deg)
    .SetZProfile(z, inner, outer)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
  hollow.AddVolume(polygon);
  std::array const child_z{
    units::PositionCoordinate{-10'000'000'000LL},
    units::PositionCoordinate{10'000'000'000LL},
  };
  std::array const child_inner{8_mm, 8_mm};
  std::array const child_outer{10_mm, 10_mm};
  polygon.SetZProfile(child_z, child_inner, child_outer)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"));
  hollow.AddVolume(polygon, 1U);
  // Both the World and the hollow mother index their immediate children.
  // The on-axis ray leaves each bore and must find the opposite wall.
  for (double y : {-5.0, -2.0, 2.0, 5.0}) {
    hollow.AddVolume(Box(1_mm, 1_mm, 1_mm, {45, y, 0}));
    hollow.AddVolume(Box(1_mm, 1_mm, 1_mm, {11, y, 5}), 1U);
  }
  scenes.push_back({
    .name =
      "H6 contained hollow daughter preserves mother walls and World bore",
    .world = hollow,
    .crossings =
      {
        {.parameter_mm = 48, .arrival = 1, .event = 2},
        {.parameter_mm = 50, .arrival = 2, .event = 2},
        {.parameter_mm = 52, .arrival = 1, .event = 3},
        {.parameter_mm = 54, .arrival = 0, .event = 3},
        {.parameter_mm = 66, .arrival = 1, .event = 2},
        {.parameter_mm = 68, .arrival = 2, .event = 2},
        {.parameter_mm = 70, .arrival = 1, .event = 3},
        {.parameter_mm = 72, .arrival = 0, .event = 3},
      },
  });

  scenes.push_back({.name = "axial ray stays in the World through both bores",
                    .world = hollow,
                    .start = {0, 0, 0},
                    .direction = {-0.0, 0, 1},
                    .crossings = {}});

  for (double gap : {0.0, 10.0}) {
    for (auto const path : {0U, 1U, 2U}) {
      auto world_contact = World();
      world_contact.AddVolume(Box(40_mm, 20_mm, 20_mm, {80 - gap, 0, 0}));
      std::vector<Crossing> crossings;
      if (path == 1U) {
        world_contact.AddVolume(Box(4_mm, 6_mm, 6_mm, {-20, 0, 0}, "Air"));
        crossings.push_back({.parameter_mm = 38, .arrival = 2, .event = 2});
        crossings.push_back({.parameter_mm = 42, .arrival = 0, .event = 3});
      }
      crossings.push_back(
        {.parameter_mm = 120 - gap, .arrival = 1, .event = 2});
      if (path == 2U) {
        world_contact.AddVolume(
          Box(20_mm, 10_mm, 10_mm, {10, 0, 0}, "Aluminum"), 1U);
        crossings.push_back(
          {.parameter_mm = 140 - gap, .arrival = 2, .event = 2});
      }
      if (gap != 0) {
        crossings.push_back(
          {.parameter_mm = 160 - gap, .arrival = 0, .event = 3});
      }
      scenes.push_back({
        .name =
          std::format("H6 World contact/gap={} mm, scene kind={}", gap, path),
        .world = world_contact,
        .crossings = crossings,
      });
    }
  }

  double const contact_norm = std::hypot(1.0, 0.375);
  Vec const contact_direction{
    static_cast<double>(static_cast<float>(1.0 / contact_norm)),
    static_cast<double>(static_cast<float>(-0.375 / contact_norm)),
    0,
  };
  for (bool siblings : {false, true}) {
    auto curved_contact = World();
    curved_contact.AddVolume(Sphere(100_mm));
    if (siblings) {
      curved_contact.AddVolume(Sphere(5_mm, {80, 80, 0}));
    }
    scenes.push_back({
      .name = siblings ? "H6 flat siblings preserve curved World contact"
                       : "H6 single Sphere preserves curved World contact",
      .world = curved_contact,
      .start = {0, 37.5, 0},
      .direction = contact_direction,
      .crossings = {},
      .initial_owner = 1U,
    });
  }
  return scenes;
}

auto CheckScene(ocl::GGEMSOpenCLContext &context, cl::Program const &program,
                random::GGEMSRandom &random, Scene const &scene,
                std::span<std::uint32_t const> expected_materials = {})
  -> void {
  SCOPED_TRACE(scene.name);
  auto const &world = scene.world;
  ASSERT_NO_THROW(world.Validate());
  std::vector<materials::GGEMSMaterial> media{world.GetMaterial()};
  double band = world.GetNavigationTolerancePM();
  for (std::size_t index = 0; index < world.GetVolumeCount(); ++index) {
    media.push_back(*world.GetVolumeMaterial(index));
    band = std::max(
      band, static_cast<double>(world.GetVolumeNavigationTolerancePM(index)));
  }
  materials::GGEMSEMMaterialPackage const package{media};
  auto const ids = package.GetMaterialIds();
  auto const volumes = world.BuildAnalyticDeviceRecords(ids.subspan(1U));
  auto const auxiliary = world.BuildAnalyticAuxiliaryBuffer();
  sources::GGEMSSourceRecord source{};
  source.emitted_particle_type =
    particles::ToKernelParticleType(particles::GGEMSParticleType::Aionino);
  source.position_x_pm = std::llround(scene.start[0] * k_mm);
  source.position_y_pm = std::llround(scene.start[1] * k_mm);
  source.position_z_pm = std::llround(scene.start[2] * k_mm);
  source.axis_z_x = static_cast<float>(scene.direction[0]);
  source.axis_z_y = static_cast<float>(scene.direction[1]);
  source.axis_z_z = static_cast<float>(scene.direction[2]);
  source.energy_micro_eV = 123456789U;
  source.time_start_ps = 17U;
  source.time_stop_ps = 17U;
  auto const result =
    test::RunStream(context, program, random, world.BuildRecord(),
                    std::span{volumes}, source, nullptr, true, auxiliary);
  EXPECT_TRUE(result.unchanged_rng);
  EXPECT_EQ(result.counts.completed_history_count, 1U);
  EXPECT_EQ(result.counts.escaped_world_count, 1U);
  EXPECT_EQ(result.counts.unresolved_geometry_count, 0U);
  EXPECT_EQ(result.counts.outside_world_count, 0U);
  EXPECT_EQ(result.counts.overflow_count, 0U);
  EXPECT_EQ(result.counts.total_fake_step_count, 0U);
  EXPECT_EQ(result.counts.created_secondary_count, 0U);
  auto material = [&](std::uint32_t owner) -> std::uint32_t {
    if (owner == k_exterior) {
      return k_exterior;
    }
    return expected_materials.empty() ? ids[owner] : expected_materials[owner];
  };
  EXPECT_EQ(result.trace[test::k_initial_owner_index], scene.initial_owner);
  EXPECT_EQ(result.trace[test::k_initial_owner_index + 1U],
            material(scene.initial_owner));
  EXPECT_EQ(result.trace[test::k_initial_owner_index + 2U], 0U);
  auto expected = scene.crossings;
  double exit = std::numeric_limits<double>::infinity();
  for (std::size_t axis = 0; axis < 3; ++axis) {
    if (scene.direction[axis] != 0) {
      exit = std::min(exit, (std::copysign(100.0, scene.direction[axis]) -
                             scene.start[axis]) /
                              scene.direction[axis]);
    }
  }
  expected.push_back(
    {.parameter_mm = exit, .arrival = k_exterior, .event = 1U});
  ASSERT_EQ(result.trace[0], expected.size());
  double const norm =
    std::hypot(scene.direction[0], scene.direction[1], scene.direction[2]);
  // Predeclared budget matches the existing N2.1 physical-flight oracle.
  double const budget = 8 * band;
  double previous{};
  double accumulated{};
  auto departure = scene.initial_owner;
  for (std::size_t index = 0; index < expected.size(); ++index) {
    SCOPED_TRACE(index);
    auto const offset = 1U + (test::k_trace_stride * index);
    auto const &crossing = expected[index];
    EXPECT_EQ(result.trace[offset], departure);
    EXPECT_EQ(result.trace[offset + 1U], crossing.arrival);
    EXPECT_EQ(result.trace[offset + 6U], crossing.event);
    if (crossing.face_mask != 0U) {
      EXPECT_EQ(result.trace[offset + 2U], crossing.face_mask);
    }
    EXPECT_EQ(result.trace[offset + 7U], material(crossing.arrival));
    double const parameter = std::bit_cast<float>(
      static_cast<std::uint32_t>(result.trace[offset + 8U]));
    ASSERT_TRUE(std::isfinite(parameter));
    EXPECT_GT(parameter, 0);
    accumulated += parameter;
    double const ideal_parameter = crossing.parameter_mm * k_mm;
    EXPECT_LE(std::abs((parameter - (ideal_parameter - previous)) * norm),
              budget);
    EXPECT_LE(std::abs((accumulated - ideal_parameter) * norm), budget);
    for (std::size_t axis = 0; axis < 3; ++axis) {
      double const endpoint = std::bit_cast<float>(
        static_cast<std::uint32_t>(result.trace[offset + 3U + axis]));
      double const ideal =
        (scene.start[axis] + (crossing.parameter_mm * scene.direction[axis])) *
        k_mm;
      EXPECT_LE(std::abs(endpoint - ideal), budget);
    }
    previous = ideal_parameter;
    departure = crossing.arrival;
  }
  ASSERT_EQ(result.observer_counts.record_count, 2U);
  EXPECT_EQ(result.observer_counts.overflow_count, 0U);
  auto const &terminal = result.records[1];
  EXPECT_EQ(terminal.status, particles::ToKernelParticleStatus(
                               particles::GGEMSParticleStatus::EscapedWorld));
  EXPECT_EQ(terminal.energy_micro_eV, source.energy_micro_eV);
  EXPECT_EQ(terminal.time_ps, source.time_start_ps);
  EXPECT_EQ(terminal.deposited_energy_micro_eV, 0U);
  EXPECT_FLOAT_EQ(terminal.direction_x, source.axis_z_x);
  EXPECT_FLOAT_EQ(terminal.direction_y, source.axis_z_y);
  EXPECT_FLOAT_EQ(terminal.direction_z, source.axis_z_z);
}
} // namespace

// Checks ordered parent-child transitions through nested physical volumes.
TEST_F(GGEMSNavigationDeviceTest,
       PhysicalHierarchyPreservesContainedIntervals) {
  std::filesystem::path const root{GGEMS_TEST_KERNEL_ROOT};
  auto const instrumented = test::InstrumentStream(root);
  auto const scenes = Scenes();
  {
    auto &context = ggems::test::GetSelectedOpenCLContext();
    SCOPED_TRACE(context.GetDevice().GetName());
    random::GGEMSRandom random;
    random.SetEngine("philox").SetSeed(91231U);
    auto const &production = ocl::GGEMSOpenCL::GetInstance().GetOrCreateProgram(
      context, root / "transport", "particle_stream_transport",
      std::format("-I{} {} -DGGEMS_ENABLE_TRANSPORT_OBSERVER=1",
                  root.generic_string(), random.GetKernelBuildDefinition()));
    auto const &program =
      test::GetAnalyticTraceProgram(instrumented, production.GetBuildOptions());
    for (auto const &scene : scenes) {
      CheckScene(context, program, random, scene);
    }
  }
}

// Explicit four-level owner and Material IDs protect the production traversal.
TEST_F(GGEMSNavigationDeviceTest,
       FourPhysicalLevelsPreserveOwnerAndMaterialTransitions) {
  auto world = World();
  world.AddVolume(Box(80_mm, 60_mm, 60_mm, {0, 0, 0}, "Air"));
  world.AddVolume(Box(40_mm, 30_mm, 30_mm, {0, 0, 0}, "Water"), 1U);
  world.AddVolume(Box(12_mm, 10_mm, 10_mm, {4, 0, 0}, "Aluminum"), 2U);
  world.AddVolume(Box(4_mm, 4_mm, 4_mm, {1, 0, 0}, "LSO"), 3U);

  // Distinct media are interned in physical order: Vacuum, Air, Water,
  // Aluminum, LSO. Expected IDs do not come from the uploaded records.
  std::array<std::uint32_t, 5U> const material_ids{0U, 1U, 2U, 3U, 4U};
  std::array const scenes{
    Scene{
      .name = "Depth four forward: World, Gantry, Block, Module, Crystal",
      .world = world,
      .crossings =
        {
          {.parameter_mm = 20, .arrival = 1, .event = 2},
          {.parameter_mm = 40, .arrival = 2, .event = 2},
          {.parameter_mm = 58, .arrival = 3, .event = 2},
          {.parameter_mm = 63, .arrival = 4, .event = 2},
          {.parameter_mm = 67, .arrival = 3, .event = 3},
          {.parameter_mm = 70, .arrival = 2, .event = 3},
          {.parameter_mm = 80, .arrival = 1, .event = 3},
          {.parameter_mm = 100, .arrival = 0, .event = 3},
        },
    },
    Scene{
      .name = "Depth four reverse entries and successive parent exits",
      .world = world,
      .start = {60, 0, 0},
      .direction = {-1, 0, 0},
      .crossings =
        {
          {.parameter_mm = 20, .arrival = 1, .event = 2},
          {.parameter_mm = 40, .arrival = 2, .event = 2},
          {.parameter_mm = 50, .arrival = 3, .event = 2},
          {.parameter_mm = 53, .arrival = 4, .event = 2},
          {.parameter_mm = 57, .arrival = 3, .event = 3},
          {.parameter_mm = 62, .arrival = 2, .event = 3},
          {.parameter_mm = 80, .arrival = 1, .event = 3},
          {.parameter_mm = 100, .arrival = 0, .event = 3},
        },
    },
    Scene{
      .name = "Depth four birth locates Crystal and restores each parent",
      .world = world,
      .start = {5, 0, 0},
      .crossings =
        {
          {.parameter_mm = 2, .arrival = 3, .event = 3},
          {.parameter_mm = 5, .arrival = 2, .event = 3},
          {.parameter_mm = 15, .arrival = 1, .event = 3},
          {.parameter_mm = 35, .arrival = 0, .event = 3},
        },
      .initial_owner = 4U,
    },
  };

  std::filesystem::path const root{GGEMS_TEST_KERNEL_ROOT};
  auto const instrumented = test::InstrumentStream(root);
  auto &context = ggems::test::GetSelectedOpenCLContext();
  SCOPED_TRACE(context.GetDevice().GetName());
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  auto const &production = ocl::GGEMSOpenCL::GetInstance().GetOrCreateProgram(
    context, root / "transport", "particle_stream_transport",
    std::format("-I{} {} -DGGEMS_ENABLE_TRANSPORT_OBSERVER=1",
                root.generic_string(), random.GetKernelBuildDefinition()));
  auto const &program =
    test::GetAnalyticTraceProgram(instrumented, production.GetBuildOptions());
  for (auto const &scene : scenes) {
    CheckScene(context, program, random, scene, material_ids);
  }
}

// The daughter splits a 30 mm flight into segments that each round Y back
// to its original value. Crossing only the mother leaves a 29 mm segment
// that rounds Y up by 4096 pm, as does missing the whole branch. On a miss
// the single 30 mm parameter rounds to 30,000,001,024 pm, so the final X
// is 16,000,001,024 pm. The daughter path reaches X = 16,000,000,000 pm.
TEST_F(GGEMSNavigationDeviceTest, MovingParentPublishesItsDaughterBetweenRuns) {
  constexpr std::array<std::int64_t, 2> ray_y{1ULL << 35U, 3ULL << 34U};
  auto world = std::make_shared<geometry::GGEMSWorld>(World());
  world->SetSize(32_mm, 160_mm, 100_mm);
  auto mother = Box(30_mm, 12_mm, 20_mm);
  mother.SetPosition(geometry::MakePositionPM(0, ray_y[0], 0));
  world->AttachLiveVolume(mother).AddVolume(
    Box(10_mm, 4_mm, 12_mm, {1, 0, 0}, "Aluminum"), 1U);
  // As the mother moves from 34 to 52 mm, it switches Y partitions.
  for (int row = 0; row < 16; ++row) {
    world->AddVolume(Box(2_mm, 2_mm, 2_mm, {0, (8.0 * row) - 44.0, 20}));
  }
  std::shared_ptr<geometry::GGEMSWorld::PublishedGeometry const>
    initial_geometry;

  GGEMSRun run;
  auto random = std::make_shared<random::GGEMSRandom>();
  random->SetSeed(31U);
  run.SetRandom(random);
  for (auto origin_y : ray_y) {
    auto source = std::make_shared<sources::GGEMSSource>();
    source->SetAnalytic()
      .SetPrimaryCount(1U)
      .SetEmittedParticleType(particles::GGEMSParticleType::Aionino)
      .SetPositionPicoMeter(-14'000'000'000LL, origin_y, 0)
      .SetDirection(1, 0x1p-23, 0);
    run.AddSource(source);
  }
  auto observer = std::make_shared<observer::GGEMSTransportObserver>();
  observer->Enable().SetRecordCapacity(4U).CaptureFirstPrimaries(1U);
  run.SetObserver(observer);
  run.SetWorld(world);
  ASSERT_NO_THROW(run.Initialize());
  auto const initial_bytes = world->BuildAnalyticAuxiliaryBuffer().size();
  for (unsigned run_id = 0U; run_id < 3U; ++run_id) {
    SCOPED_TRACE(run_id);
    if (run_id == 1U) {
      mother.SetPosition(geometry::MakePositionPM(0, (100_mm).value, 0));
      EXPECT_THROW(run.UpdateGeometry(), GGEMSRecoverable);
      mother.SetPosition(geometry::MakePositionPM(0, ray_y[1], 0));
    } else if (run_id == 2U) {
      ASSERT_NO_THROW(run.UpdateGeometry());
      EXPECT_EQ(world->BuildAnalyticAuxiliaryBuffer().size(), initial_bytes);
    }
    ASSERT_NO_THROW(run.Run());
    auto const completed = run.CaptureLastRun();
    ASSERT_EQ(completed.run_id, run_id);
    EXPECT_EQ(completed.sources.GetTotalPrimaryCount(), 2U);
    ASSERT_TRUE(completed.geometry);
    ASSERT_EQ(completed.geometry->size(), 18U);
    if (run_id == 0U) {
      initial_geometry = completed.geometry;
    }
    EXPECT_EQ(world->GetParentVolumeId(0U), 0U);
    EXPECT_EQ(world->GetParentVolumeId(1U), 1U);
    unsigned const published = run_id == 2U ? 1U : 0U;
    for (auto index : {0U, 1U}) {
      EXPECT_DOUBLE_EQ((*initial_geometry)[index].pose.position_pm[1],
                       static_cast<double>(ray_y[0]));
      EXPECT_DOUBLE_EQ((*completed.geometry)[index].pose.position_pm[1],
                       static_cast<double>(ray_y[published]));
    }
    ASSERT_EQ(completed.observer_records.size(), 4U);
    std::array<unsigned, 2> escaped{};
    for (auto const &record : completed.observer_records) {
      if (record.status == particles::ToKernelParticleStatus(
                             particles::GGEMSParticleStatus::EscapedWorld)) {
        ASSERT_LT(record.source_index, ray_y.size());
        auto const index = record.source_index;
        bool const crosses_daughter = index == published;
        EXPECT_EQ(record.position_x_pm,
                  crosses_daughter ? 16'000'000'000LL : 16'000'001'024LL);
        EXPECT_EQ(record.position_y_pm,
                  ray_y[index] + (crosses_daughter ? 0 : 4096));
        ++escaped[index];
      }
    }
    EXPECT_EQ(escaped, (std::array{1U, 1U}));
  }
}

// Preserves nested Run geometry with observer capture enabled and disabled.
TEST_F(GGEMSNavigationDeviceTest,
       PhysicalHierarchyRunRetainsWorldInBothObserverModes) {
  for (bool observed : {false, true}) {
    SCOPED_TRACE(observed);
    auto world = std::make_shared<geometry::GGEMSWorld>(NestedWorld());
    auto const band = world->GetNavigationTolerancePM();
    auto source = std::make_shared<sources::GGEMSSource>();
    source->SetAnalytic()
      .SetPrimaryCount(8U)
      .SetEmittedParticleType(particles::GGEMSParticleType::Aionino)
      .SetPositionPicoMeter(-60'000'000'000LL, 0, 0)
      .SetDirection(1, 0, 0);
    auto random = std::make_shared<random::GGEMSRandom>();
    random->SetSeed(3U);
    auto observer = std::make_shared<observer::GGEMSTransportObserver>();
    observer->Enable().SetRecordCapacity(2U).CaptureFirstPrimaries(1U);
    GGEMSRun run;
    run.SetRandom(random);
    run.AddSource(source);
    if (observed) {
      run.SetObserver(observer);
    }
    run.SetWorld(world);
    ASSERT_NO_THROW(run.Initialize());
    ASSERT_NO_THROW(run.Run());
    ASSERT_NO_THROW(run.Run());
    if (observed) {
      auto const records = observer->GetRecords();
      ASSERT_EQ(records.size(), 2U);
      EXPECT_EQ(records[1].status,
                particles::ToKernelParticleStatus(
                  particles::GGEMSParticleStatus::EscapedWorld));
      EXPECT_LE(
        std::abs(static_cast<double>(records[1].position_x_pm) - (100 * k_mm)),
        8 * band);
      EXPECT_EQ(records[0].global_primary_id, records[1].global_primary_id);
    }
  }
}

// Expanded authored recipes traverse the production physical-boundary path;
// the independent intervals retain every owner, even across equal materials.
TEST_F(GGEMSNavigationDeviceTest,
       DetachedRepeatersPreserveEveryFirstPhysicalBoundary) {
  std::vector<Scene> scenes;
  auto gap_world = World();
  auto gap_mother = Box(60_mm, 40_mm, 40_mm);
  gap_mother.LinearRepeater(Box(2_mm, 6_mm, 8_mm, {-6, 0, 0}), 3U, 4_mm,
                            geometry::GGEMSRepeatAxis::X);
  gap_world.AddVolume(gap_mother);
  scenes.push_back({
    .name = "N2.3 linear gaps retain the mother between equal-material copies",
    .world = gap_world,
    .crossings =
      {
        {.parameter_mm = 30, .arrival = 1, .event = 2},
        {.parameter_mm = 49, .arrival = 2, .event = 2},
        {.parameter_mm = 51, .arrival = 1, .event = 3},
        {.parameter_mm = 53, .arrival = 3, .event = 2},
        {.parameter_mm = 55, .arrival = 1, .event = 3},
        {.parameter_mm = 57, .arrival = 4, .event = 2},
        {.parameter_mm = 59, .arrival = 1, .event = 3},
        {.parameter_mm = 90, .arrival = 0, .event = 3},
      },
  });

  auto contact_world = World();
  auto contact_mother = Box(60_mm, 40_mm, 40_mm);
  contact_mother.LinearRepeater(Box(2_mm, 6_mm, 8_mm, {-2, 0, 0}), 3U, 2_mm,
                                geometry::GGEMSRepeatAxis::X);
  contact_world.AddVolume(contact_mother);
  scenes.push_back({
    .name = "N2.3 face contact preserves three distinct equal-material IDs",
    .world = contact_world,
    .crossings =
      {
        {.parameter_mm = 30, .arrival = 1, .event = 2},
        {.parameter_mm = 55, .arrival = 2, .event = 2},
        {.parameter_mm = 57, .arrival = 3, .event = 3},
        {.parameter_mm = 59, .arrival = 4, .event = 3},
        {.parameter_mm = 61, .arrival = 1, .event = 3},
        {.parameter_mm = 90, .arrival = 0, .event = 3},
      },
  });

  auto nested_world = World();
  auto scanner = Box(100_mm, 60_mm, 40_mm);
  auto module = Box(12_mm, 14_mm, 16_mm, {0, 0, 0}, "Aluminum");
  module.AddVolume(Box(4_mm, 6_mm, 8_mm, {2, 0, 0}, "Air"));
  scanner.LinearRepeater(module, 2U, 40_mm, geometry::GGEMSRepeatAxis::X);
  nested_world.AddVolume(scanner);
  scenes.push_back({
    .name = "N2.3 repeated descendants restore their own physical parents",
    .world = nested_world,
    .crossings =
      {
        {.parameter_mm = 10, .arrival = 1, .event = 2},
        {.parameter_mm = 34, .arrival = 2, .event = 2},
        {.parameter_mm = 40, .arrival = 3, .event = 2},
        {.parameter_mm = 44, .arrival = 2, .event = 3},
        {.parameter_mm = 46, .arrival = 1, .event = 3},
        {.parameter_mm = 74, .arrival = 4, .event = 2},
        {.parameter_mm = 80, .arrival = 5, .event = 2},
        {.parameter_mm = 84, .arrival = 4, .event = 3},
        {.parameter_mm = 86, .arrival = 1, .event = 3},
        {.parameter_mm = 110, .arrival = 0, .event = 3},
      },
  });

  auto mixed_world = World();
  auto mixed_mother = Box(80_mm, 60_mm, 60_mm);
  mixed_mother
    .LinearRepeater(Box(4_mm, 6_mm, 8_mm, {14, 0, 0}), 2U, 8_mm,
                    geometry::GGEMSRepeatAxis::X)
    .AddVolume(Box(4_mm, 6_mm, 8_mm, {-20, 0, 0}, "Aluminum"));
  mixed_world.AddVolume(mixed_mother);
  scenes.push_back({
    .name = "N2.3 later ordinary sibling wins the actual nearest boundary",
    .world = mixed_world,
    .crossings =
      {
        {.parameter_mm = 20, .arrival = 1, .event = 2},
        {.parameter_mm = 38, .arrival = 4, .event = 2},
        {.parameter_mm = 42, .arrival = 1, .event = 3},
        {.parameter_mm = 68, .arrival = 2, .event = 2},
        {.parameter_mm = 72, .arrival = 1, .event = 3},
        {.parameter_mm = 76, .arrival = 3, .event = 2},
        {.parameter_mm = 80, .arrival = 1, .event = 3},
        {.parameter_mm = 100, .arrival = 0, .event = 3},
      },
  });

  auto cartesian_world = World();
  auto cartesian_mother = Box(60_mm, 40_mm, 40_mm);
  cartesian_mother.LinearRepeater(Box(2_mm, 2_mm, 2_mm), {2U, 5U, 2U},
                                  {8_mm, 6_mm, 10_mm});
  cartesian_world.AddVolume(cartesian_mother);
  scenes.push_back({
    .name = "Centered Cartesian siblings retain X-fast physical IDs off axis",
    .world = cartesian_world,
    .start = {-60, 0, 5},
    .crossings =
      {
        {.parameter_mm = 30, .arrival = 1, .event = 2},
        {.parameter_mm = 55, .arrival = 16, .event = 2},
        {.parameter_mm = 57, .arrival = 1, .event = 3},
        {.parameter_mm = 63, .arrival = 17, .event = 2},
        {.parameter_mm = 65, .arrival = 1, .event = 3},
        {.parameter_mm = 90, .arrival = 0, .event = 3},
      },
  });

  auto circular_world = World();
  auto circular_mother = Box(100_mm, 100_mm, 100_mm);
  circular_mother.CircularRepeater(Box(4_mm, 8_mm, 6_mm, {20, 0, 0}), 7U,
                                   geometry::GGEMSRepeatAxis::Z);
  circular_world.AddVolume(circular_mother);
  auto const angle = 4.0 * std::numbers::pi / 7.0;
  Vec const radial{
    static_cast<float>(std::cos(angle)),
    static_cast<float>(std::sin(angle)),
    0.0,
  };
  auto const mother_exit =
    50.0 / std::max(std::abs(radial[0]), std::abs(radial[1]));
  scenes.push_back({
    .name = "N2.3 seven-copy ring rotates the off-axis radial Box chord",
    .world = circular_world,
    .start = {0, 0, 0},
    .direction = radial,
    .crossings =
      {
        {.parameter_mm = 18, .arrival = 4, .event = 2},
        {.parameter_mm = 22, .arrival = 1, .event = 3},
        {.parameter_mm = mother_exit, .arrival = 0, .event = 3},
      },
    .initial_owner = 1U,
  });

  std::filesystem::path const root{GGEMS_TEST_KERNEL_ROOT};
  auto const instrumented = test::InstrumentStream(root);
  auto &context = ggems::test::GetSelectedOpenCLContext();
  SCOPED_TRACE(context.GetDevice().GetName());
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  auto const &production = ocl::GGEMSOpenCL::GetInstance().GetOrCreateProgram(
    context, root / "transport", "particle_stream_transport",
    std::format("-I{} {} -DGGEMS_ENABLE_TRANSPORT_OBSERVER=1",
                root.generic_string(), random.GetKernelBuildDefinition()));
  auto const &program =
    test::GetAnalyticTraceProgram(instrumented, production.GetBuildOptions());
  for (auto const &scene : scenes) {
    CheckScene(context, program, random, scene);
  }
}
