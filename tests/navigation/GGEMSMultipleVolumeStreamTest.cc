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
 * \brief Checks physical owner transitions and overlap warnings at publication.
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
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "GGEMSOpenCLDeviceInventory.hh"
#include "GGEMSSiblingBVHAssertions.hh"
#include "GGEMSVoxelizedTestFixture.hh"

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/GGEMSRun.hh"
#include "GGEMS/geometry/GGEMSAnalyticOccurrenceRecord.hh"
#include "GGEMS/geometry/GGEMSAnalyticVolumeRecord.hh"
#include "GGEMS/geometry/GGEMSBox.hh"
#include "GGEMS/geometry/GGEMSTubs.hh"
#include "GGEMS/geometry/GGEMSTrd.hh"
#include "GGEMS/geometry/GGEMSTrap.hh"
#include "GGEMS/geometry/GGEMSEllipsoid.hh"
#include "GGEMS/geometry/GGEMSCons.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/GGEMSMesh.hh"
#include "GGEMS/geometry/GGEMSPolyhedra.hh"
#include "GGEMS/geometry/GGEMSSphere.hh"
#include "GGEMS/geometry/GGEMSVolumeAuthoring.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/logging/GGEMSLogger.hh"
#include "GGEMS/materials/GGEMSEMMaterialPackage.hh"
#include "GGEMS/materials/GGEMSMaterial.hh"
#include "GGEMS/materials/builtins/GGEMSBuiltInMaterials.hh"
#include "GGEMS/observer/GGEMSTransportObserver.hh"
#include "GGEMS/opencl/GGEMSOpenCL.hh"
#include "GGEMS/opencl/GGEMSOpenCLExternal.hh"
#include "GGEMS/opencl/GGEMSOpenCLProgram.hh"
#include "GGEMS/particles/GGEMSParticleTypes.hh"
#include "GGEMS/random/GGEMSRandom.hh"
#include "GGEMS/render/GGEMSGeometryScene.hh"
#include "GGEMS/render/GGEMSParticleTrace.hh"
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
};

struct Fixture {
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

auto Box(Vec const &center, char const *material = "Water")
  -> geometry::GGEMSBox {
  geometry::GGEMSBox box;
  box.SetSize(8_mm, 10_mm, 12_mm)
    .SetPosition(Position(center))
    .SetMaterial(materials::builtins::BuildBuiltInMaterial(material));
  return box;
}

auto Boxes(double left, double right, bool reverse = false,
           char const *second_material = "Aluminum") -> geometry::GGEMSWorld {
  auto world = World();
  auto const first = Box({left, 0, 0});
  auto const second = Box({right, 0, 0}, second_material);
  if (reverse) {
    world.AddVolume(second).AddVolume(first);
  } else {
    world.AddVolume(first).AddVolume(second);
  }
  return world;
}

/*!
 * \brief Imports named slab shells with oppositely triangulated contact faces.
 *
 * \param[in] left_edges Local x coordinates in mm of the left slab faces.
 * \param[in] width_mm Width of every slab in mm along the x axis.
 * \param[in] y_step_mm Translation along y between successive slabs in mm.
 * \return One homogeneous mesh containing the independently named slabs.
 */
auto SlabMesh(std::span<double const> left_edges, double width_mm,
              double y_step_mm) -> geometry::GGEMSMesh {
  constexpr std::array<std::array<unsigned, 3>, 12> faces{{
    {1, 3, 2},
    {1, 4, 3},
    {5, 6, 7},
    {5, 7, 8},
    {1, 2, 6},
    {1, 6, 5},
    {2, 3, 7},
    {2, 7, 6},
    {3, 4, 8},
    {3, 8, 7},
    {4, 1, 5},
    {4, 5, 8},
  }};
  auto const path = std::filesystem::temp_directory_path() /
                    std::format("ggems_contact_{}.obj", std::random_device{}());
  std::ofstream output;
  output.exceptions(std::ios::failbit | std::ios::badbit);
  output.open(path);
  output.precision(std::numeric_limits<double>::max_digits10);
  for (std::size_t index = 0; index < left_edges.size(); ++index) {
    double const left = left_edges[index];
    double const right = left + width_mm;
    output << "o leaf_" << index << '\n';
    for (auto const &vertex : std::array<Vec, 8>{{
           {left, -5, -6},
           {right, -5, -6},
           {right, 5, -6},
           {left, 5, -6},
           {left, -5, 6},
           {right, -5, 6},
           {right, 5, 6},
           {left, 5, 6},
         }}) {
      output << "v " << vertex[0] << ' '
             << (vertex[1] + (static_cast<double>(index) * y_step_mm)) << ' '
             << vertex[2] << '\n';
    }
    auto const offset = 8U * index;
    for (auto const &face : faces) {
      output << "f " << offset + face[0] << ' ' << offset + face[1] << ' '
             << offset + face[2] << '\n';
    }
  }
  output.close();
  geometry::GGEMSMesh mesh{path};
  std::filesystem::remove(path);
  mesh.SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
  return mesh;
}

auto SlabWorld(std::span<double const> left_edges, double width_mm,
               double y_step_mm = 0) -> geometry::GGEMSWorld {
  auto world = World();
  world.AddVolume(SlabMesh(left_edges, width_mm, y_step_mm));
  return world;
}

// All expected distances are hand-derived slabs or circle chords in mm.
// Neither the production transforms nor intersection helpers generate goldens.
auto Cases() -> std::vector<Fixture> {
  std::vector<Fixture> cases;
  auto three = Boxes(-30, 0);
  three.AddVolume(Box({30, 0, 0}, "Vacuum"));
  cases.push_back(
    {.name = "three shared Boxes keep exact Material and Volume identities",
     .world = three,
     .crossings = {{26, 1}, {34, 0}, {56, 2}, {64, 0}, {86, 3}, {94, 0}}});
  cases.push_back({.name = "reversed registration retains physical ordering",
                   .world = Boxes(-20, 20, true),
                   .crossings = {{36, 2}, {44, 0}, {76, 1}, {84, 0}}});
  auto const touching = Boxes(-4, 4, false, "Water");
  cases.push_back({.name = "same Material contact keeps distinct VolumeIDs",
                   .world = touching,
                   .crossings = {{52, 1}, {60, 2}, {68, 0}}});
  cases.push_back({.name = "contact birth follows positive direction",
                   .world = touching,
                   .start = {0, 0, 0},
                   .crossings = {{8, 0}},
                   .initial_owner = 2});
  cases.push_back({.name = "contact birth follows negative direction",
                   .world = touching,
                   .start = {0, 0, 0},
                   .direction = {-1, 0, 0},
                   .crossings = {{8, 0}},
                   .initial_owner = 1});
  auto mixed = World();
  mixed.AddVolume(Box({-20, 0, 0}));
  geometry::GGEMSSphere sphere;
  sphere.SetRadius(6_mm)
    .SetPosition(Position({20, 0, 0}))
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"));
  mixed.AddVolume(sphere);
  cases.push_back({.name = "mixed Box Sphere has a true curved chord",
                   .world = mixed,
                   .start = {-60, 3, 0},
                   .crossings = {{36, 1},
                                 {44, 0},
                                 {80 - std::sqrt(27.0), 2},
                                 {80 + std::sqrt(27.0), 0}}});
  auto posed = World();
  for (double center : {-20.0, 20.0}) {
    auto shape = Box({center, 3, -4});
    shape.SetRotation(0_deg, 0_deg, 30_deg);
    posed.AddVolume(shape);
  }
  double const chord = 8 / std::numbers::sqrt3;
  cases.push_back({.name = "posed shared Boxes with nonunit stored direction",
                   .world = posed,
                   .start = {-60, 3, -4},
                   .direction = {2, 0, 0},
                   .crossings = {{(40 - chord) / 2, 1},
                                 {(40 + chord) / 2, 0},
                                 {(80 - chord) / 2, 2},
                                 {(80 + chord) / 2, 0}}});
  auto polygons = World();
  geometry::GGEMSPolyhedra polygon;
  std::array const z{PositionCoordinate{-6'000'000'000LL},
                     PositionCoordinate{0},
                     PositionCoordinate{6'000'000'000LL}};
  std::array const inner{2_mm, 2_mm, 2_mm};
  std::array const outer{4_mm, 4_mm, 4_mm};
  polygon.SetSideCount(4)
    .SetStartAngle(45_deg)
    .SetZProfile(z, inner, outer)
    .SetPosition(Position({-20, 0, 0}))
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
  polygons.AddVolume(polygon);
  polygon.SetPosition(Position({20, 0, 0}))
    .SetRotation(0_deg, 0_deg, 90_deg)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"));
  polygons.AddVolume(polygon);
  cases.push_back(
    {.name = "shared hollow Polyhedra payload preserves both walls",
     .world = polygons,
     .crossings = {{36, 1},
                   {38, 0},
                   {42, 1},
                   {44, 0},
                   {76, 2},
                   {78, 0},
                   {82, 2},
                   {84, 0}}});
  auto bore_scene = World();
  polygon.SetPosition(Position({0, 0, 0}))
    .SetRotation(0_deg, 0_deg, 0_deg)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
  bore_scene.AddVolume(polygon);
  auto bore_box = Box({0, 0, 0}, "Aluminum");
  bore_box.SetSize(2_mm, 2_mm, 2_mm);
  bore_scene.AddVolume(bore_box);
  cases.push_back(
    {.name = "Box in polygon bore preserves later parent wall reentry",
     .world = bore_scene,
     .crossings = {{56, 1}, {58, 0}, {59, 2}, {61, 0}, {62, 1}, {64, 0}}});
  auto const separated = Boxes(-20, 20);
  double const half_band = separated.GetVolumeNavigationTolerancePM(0) / k_mm;
  double const start = -24 - (0.5 * half_band);
  cases.push_back(
    {.name = "surface band birth owns forward first occurrence",
     .world = separated,
     .start = {start, 0, 0},
     .crossings = {{-16 - start, 0}, {16 - start, 2}, {24 - start, 0}},
     .initial_owner = 1});
  auto rounding = World();
  auto small = Box({0, 0, 0});
  small.SetSize(200_um, 10_mm, 12_mm);
  rounding.AddVolume(small);
  small.SetPosition(geometry::MakePositionPM(200'000'000LL, 0, 0));
  rounding.AddVolume(small);
  // From this anchor, independently rounded exit and entry parameters differ
  // by 8 pm, but both physical surfaces lie at the same packed endpoint.
  cases.push_back(
    {.name = "contact resolves unequal rounded ray parameters",
     .world = rounding,
     .start = {0.033333334, 0, 0},
     .crossings = {{0.1 - 0.033333334, 2}, {0.3 - 0.033333334, 0}},
     .initial_owner = 1});
  auto rotated_contact = World();
  double const cosine = std::numbers::sqrt3 / 2;
  for (double center : {-4.0, 4.0}) {
    auto shape = Box({center * cosine, center * 0.5, 0});
    shape.SetRotation(0_deg, 0_deg, 30_deg);
    rotated_contact.AddVolume(shape);
  }
  cases.push_back({.name = "rotated contact has one physical owner transition",
                   .world = rotated_contact,
                   .start = {-40 * cosine, -20, 0},
                   .direction = {cosine, 0.5, 0},
                   .crossings = {{32, 1}, {40, 2}, {48, 0}}});
  double const gap = 32 * touching.GetVolumeNavigationTolerancePM(0) / k_mm;
  cases.push_back(
    {.name = "resolved narrow gap retains World material interval",
     .world = Boxes(-4, 4 + gap),
     .crossings = {{52, 1}, {60, 0}, {60 + gap, 2}, {68 + gap, 0}}});
  auto all_families = World();
  auto const water = materials::builtins::BuildBuiltInMaterial("Water");
  all_families.AddVolume(Box({-70, 0, 0}));
  sphere.SetRadius(4_mm).SetPosition(Position({-50, 0, 0})).SetMaterial(water);
  all_families.AddVolume(sphere);
  geometry::GGEMSTubs tubs;
  tubs.SetRadii(4_mm)
    .SetLength(8_mm)
    .SetPosition(Position({-30, 0, 0}))
    .SetMaterial(water);
  all_families.AddVolume(tubs);
  geometry::GGEMSEllipsoid ellipsoid;
  ellipsoid.SetSemiAxes(4_mm, 4_mm, 4_mm)
    .SetPosition(Position({-10, 0, 0}))
    .SetMaterial(water);
  all_families.AddVolume(ellipsoid);
  geometry::GGEMSTrd trd;
  trd.SetNegativeZFace(8_mm, 8_mm)
    .SetPositiveZFace(8_mm, 8_mm)
    .SetLength(8_mm)
    .SetPosition(Position({10, 0, 0}))
    .SetMaterial(water);
  all_families.AddVolume(trd);
  geometry::GGEMSTrap trap;
  trap.SetNegativeZFace(8_mm, 8_mm, 8_mm, 0_deg)
    .SetPositiveZFace(8_mm, 8_mm, 8_mm, 0_deg)
    .SetLength(8_mm)
    .SetPosition(Position({30, 0, 0}))
    .SetMaterial(water);
  all_families.AddVolume(trap);
  geometry::GGEMSCons cons;
  cons.SetNegativeZRadii(0_mm, 4_mm)
    .SetPositiveZRadii(0_mm, 4_mm)
    .SetLength(8_mm)
    .SetPosition(Position({50, 0, 0}))
    .SetMaterial(water);
  all_families.AddVolume(cons);
  std::array const solid_inner{0_mm, 0_mm, 0_mm};
  polygon.SetZProfile(z, solid_inner, outer).SetPosition(Position({70, 0, 0}));
  all_families.AddVolume(polygon);
  // All eight registered families have the same independent 8 mm central chord.
  std::vector<Crossing> family_crossings;
  for (std::uint32_t index = 0U; index < 8U; ++index) {
    double const center = -70.0 + (20.0 * index);
    family_crossings.push_back(
      {.parameter_mm = center + 86.0, .arrival = index + 1U});
    family_crossings.push_back({.parameter_mm = center + 94.0, .arrival = 0U});
  }
  cases.push_back({.name = "all eight families retain occurrence-specific IDs",
                   .world = all_families,
                   .start = {-90, 0, 0},
                   .crossings = family_crossings});
  return cases;
}

/*!
 * \brief Loads the production mesh-enabled Transport kernel.
 *
 * \param[in] context Selected device and program cache.
 * \param[in] random Random engine supplying the production build definition.
 * \return Cached production program for this device and build definition.
 */
auto MeshProgram(ocl::GGEMSOpenCLContext &context,
                 random::GGEMSRandom const &random)
  -> ocl::GGEMSOpenCLProgram const & {
  std::filesystem::path const root{GGEMS_TEST_KERNEL_ROOT};
  return ocl::GGEMSOpenCL::GetInstance().GetOrCreateProgram(
    context, root / "transport", "particle_stream_transport",
    std::format(
      "-I{} {} -DGGEMS_HAS_MESH=1 -DGGEMS_ENABLE_TRANSPORT_OBSERVER=1",
      root.generic_string(), random.GetKernelBuildDefinition()));
}

/*!
 * \brief Instruments the common mesh-enabled Transport kernel.
 *
 * \param[in] context Selected device and program cache.
 * \param[in] random Random engine supplying the production build definition.
 * \return Cached trace program for this device and build definition.
 */
auto MeshTrace(ocl::GGEMSOpenCLContext &context,
               random::GGEMSRandom const &random) -> cl::Program const & {
  std::filesystem::path const root{GGEMS_TEST_KERNEL_ROOT};
  auto const &production = MeshProgram(context, random);
  return test::GetAnalyticTraceProgram(test::InstrumentStream(root),
                                       production.GetBuildOptions());
}

/*!
 * \brief Loads the production analytical Transport kernel with tracing.
 * \param[in] context Selected OpenCL device context.
 * \param[in] random Engine supplying the kernel build definition.
 * \return Instrumented program with the ordinary analytical build options.
 */
auto AnalyticTrace(ocl::GGEMSOpenCLContext &context,
                   random::GGEMSRandom const &random) -> cl::Program const & {
  std::filesystem::path const root{GGEMS_TEST_KERNEL_ROOT};
  auto const &production = ocl::GGEMSOpenCL::GetInstance().GetOrCreateProgram(
    context, root / "transport", "particle_stream_transport",
    std::format("-I{} {} -DGGEMS_ENABLE_TRANSPORT_OBSERVER=1",
                root.generic_string(), random.GetKernelBuildDefinition()));
  return test::GetAnalyticTraceProgram(test::InstrumentStream(root),
                                       production.GetBuildOptions());
}

/*!
 * \brief Compares a device Transport trace with independent crossing data.
 *
 * \param[in] context Selected OpenCL device context.
 * \param[in] program Instrumented common Transport program for the context.
 * \param[in,out] random Configured engine used for the native source history.
 * \param[in] fixture Authored World, initial ray and expected transitions.
 * \param[in] budget_half_bands Distance and endpoint budget in half-bands.
 */
auto CheckFixture(ocl::GGEMSOpenCLContext &context, cl::Program const &program,
                  random::GGEMSRandom &random, Fixture const &fixture,
                  double budget_half_bands = 8) -> void {
  SCOPED_TRACE(fixture.name);
  auto const &world = fixture.world;
  ASSERT_NO_THROW(world.Validate());
  std::vector<materials::GGEMSMaterial> media{world.GetMaterial()};
  double band = world.GetNavigationTolerancePM();
  for (std::size_t index = 0; index < world.GetVolumeCount(); ++index) {
    media.push_back(*world.GetVolumeMaterial(index));
    band = std::max(
      band, static_cast<double>(world.GetVolumeNavigationTolerancePM(index)));
  }
  materials::GGEMSEMMaterialPackage const package{media};
  auto const ids = package.GetMaterialIds().subspan(1);
  std::vector<std::uint32_t> analytic_ids;
  std::vector<std::uint32_t> mesh_ids;
  for (std::size_t index = 0; index < ids.size(); ++index) {
    (world.GetMeshVolume(index) != nullptr ? mesh_ids : analytic_ids)
      .push_back(ids[index]);
  }
  auto const records = world.BuildAnalyticDeviceRecords(analytic_ids);
  auto const auxiliary = world.BuildAnalyticAuxiliaryBuffer(mesh_ids);
  sources::GGEMSSourceRecord source{};
  source.emitted_particle_type =
    particles::ToKernelParticleType(particles::GGEMSParticleType::Aionino);
  source.position_x_pm = std::llround(fixture.start[0] * k_mm);
  source.position_y_pm = std::llround(fixture.start[1] * k_mm);
  source.position_z_pm = std::llround(fixture.start[2] * k_mm);
  source.axis_z_x = static_cast<float>(fixture.direction[0]);
  source.axis_z_y = static_cast<float>(fixture.direction[1]);
  source.axis_z_z = static_cast<float>(fixture.direction[2]);
  source.energy_micro_eV = 123456789U;
  source.time_start_ps = 17U;
  source.time_stop_ps = 17U;
  auto const result =
    test::RunStream(context, program, random, world.BuildRecord(),
                    std::span{records}, source, nullptr, true, auxiliary);
  EXPECT_TRUE(result.unchanged_rng);
  EXPECT_EQ(result.counts.completed_history_count, 1U);
  EXPECT_EQ(result.counts.escaped_world_count, 1U);
  EXPECT_EQ(result.counts.unresolved_geometry_count, 0U);
  EXPECT_EQ(result.counts.outside_world_count, 0U);
  EXPECT_EQ(result.counts.overflow_count, 0U);
  auto material = [&](std::uint32_t owner) -> std::uint32_t {
    if (owner == k_exterior || owner == 0U) {
      return owner;
    }
    return ids[owner - 1U];
  };
  EXPECT_EQ(result.trace[test::k_initial_owner_index], fixture.initial_owner);
  EXPECT_EQ(result.trace[test::k_initial_owner_index + 1U],
            material(fixture.initial_owner));
  EXPECT_EQ(result.trace[test::k_initial_owner_index + 2U], 0U);
  auto expected = fixture.crossings;
  auto const half = world.GetHalfExtentPM();
  Vec const half_mm{static_cast<double>(half.x) / k_mm,
                    static_cast<double>(half.y) / k_mm,
                    static_cast<double>(half.z) / k_mm};
  double exit = std::numeric_limits<double>::infinity();
  for (std::size_t axis = 0; axis < 3; ++axis) {
    if (fixture.direction[axis] != 0) {
      exit =
        std::min(exit, (std::copysign(half_mm[axis], fixture.direction[axis]) -
                        fixture.start[axis]) /
                         fixture.direction[axis]);
    }
  }
  expected.push_back({exit, k_exterior});
  ASSERT_EQ(result.trace[0], expected.size());
  double const norm = std::hypot(fixture.direction[0], fixture.direction[1],
                                 fixture.direction[2]);
  double const budget = budget_half_bands * band;
  double previous{};
  double accumulated{};
  auto departure = fixture.initial_owner;
  for (std::size_t index = 0; index < expected.size(); ++index) {
    SCOPED_TRACE(index);
    auto const offset = 1U + (test::k_trace_stride * index);
    auto const &crossing = expected[index];
    EXPECT_EQ(result.trace[offset], departure);
    EXPECT_EQ(result.trace[offset + 1U], crossing.arrival);
    EXPECT_EQ(result.trace[offset + 7U], material(crossing.arrival));
    EXPECT_EQ(result.trace[offset + 6U],
              crossing.arrival == k_exterior ? 1U : (departure == 0 ? 2U : 3U));
    double const parameter = std::bit_cast<float>(
      static_cast<std::uint32_t>(result.trace[offset + 8U]));
    ASSERT_TRUE(std::isfinite(parameter));
    EXPECT_GT(parameter, 0);
    accumulated += parameter;
    double const expected_parameter = crossing.parameter_mm * k_mm;
    EXPECT_LE(std::abs((parameter - (expected_parameter - previous)) * norm),
              budget);
    EXPECT_LE(std::abs((accumulated - expected_parameter) * norm), budget);
    for (std::size_t axis = 0; axis < 3; ++axis) {
      double const endpoint = std::bit_cast<float>(
        static_cast<std::uint32_t>(result.trace[offset + 3U + axis]));
      double const ideal = (fixture.start[axis] +
                            (crossing.parameter_mm * fixture.direction[axis])) *
                           k_mm;
      EXPECT_LE(std::abs(endpoint - ideal), budget);
    }
    previous = expected_parameter;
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

using ggems::test::SingleWorker;

class GeometryWarningSink final : public LogSink {
public:
  explicit GeometryWarningSink(std::vector<std::string> &messages)
      : messages_{messages} {}

  auto Write(RenderedLogLine &&line) -> void override {
    if (line.level == LogLevel::Warn && line.module == "Geometry") {
      messages_.push_back(std::move(line.msg));
    }
  }

private:
  std::vector<std::string> &messages_;
};

class GGEMSOverlapWarnings : public GGEMSNavigationDeviceTest {
protected:
  auto SetUp() -> void override {
    GGEMSLogger::GetInstance().AddSink(
      std::make_unique<GeometryWarningSink>(warnings));
  }

  auto TearDown() -> void override { GGEMSLogger::GetInstance().ClearSinks(); }

  auto Initialize(GGEMSRun &run,
                  std::shared_ptr<geometry::GGEMSWorld> const &world) -> void {
    auto random = std::make_shared<random::GGEMSRandom>();
    random->SetEngine("philox").SetSeed(31U);
    run.SetRandom(random);
    // Any executed history stays clear of the diagnostic fixtures.
    auto source = std::make_shared<sources::GGEMSSource>();
    source->SetAnalytic()
      .SetPrimaryCount(1U)
      .SetEmittedParticleType(particles::GGEMSParticleType::Aionino)
      .SetPositionPicoMeter(0, (75_mm).value, 0)
      .SetDirection(1, 0, 0);
    run.AddSource(source);
    world->Validate();
    run.SetWorld(world);
    EXPECT_TRUE(warnings.empty());
    run.Initialize();
  }

  auto ExpectWarning(std::initializer_list<std::string_view> fields) const
    -> void {
    auto const matches = [&](std::string const &message) -> bool {
      return std::ranges::all_of(
        fields, [&](auto field) -> bool { return message.contains(field); });
    };
    EXPECT_EQ(std::ranges::count_if(warnings, matches), 1)
      << ::testing::PrintToString(fields) << " in "
      << ::testing::PrintToString(warnings);
  }

  std::vector<std::string> warnings;

private:
  SingleWorker const worker;
};
} // namespace

// Each pair is isolated from the others. All cells contain the same Air.
TEST_F(GGEMSOverlapWarnings, OrdersEachFamilyPairIndependently) {
  std::array<std::uint16_t, 1> const labels{10U};
  test::GGEMSVoxelizedTestFixture const files{
    {1U, 1U, 1U}, "2 8 4", labels, "10 10 Air\n"};
  for (bool ordered : {false, true}) {
    SCOPED_TRACE(ordered);
    warnings.clear();
    auto world = std::make_shared<geometry::GGEMSWorld>(World());
    // Give each pair its own priority sources, even when reusing one grid.
    auto const pair = [&](auto lower, auto higher) -> void {
      world->AddVolume(lower);
      if (ordered) {
        higher.SetPriorityOver(lower);
      }
      world->AddVolume(higher);
    };
    pair(Box({-60, 0, 0}), Box({-53, 0, 0}));
    pair(Box({-20, 0, 0}), SlabMesh(std::array{-18.0}, 2, 0));
    auto grid = files.Import("Patient");
    geometry::GGEMSTubs gantry{"Gantry"};
    gantry.SetRadii(10_mm, 6_mm)
      .SetLength(12_mm)
      .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"));
    // The grid's largest radius is sqrt(17) mm, entirely in the bore.
    pair(grid.SetPosition(Position({20, 0, 0})),
         gantry.SetPosition(Position({20, 0, 0})));
    pair(SlabMesh(std::array{60.0}, 3, 0), SlabMesh(std::array{62.0}, 3, 0));
    // Only the rotated long axis reaches the slab.
    grid.SetPosition(Position({-60, 30, 0})).SetRotation(0_deg, 0_deg, 90_deg);
    auto slab = SlabMesh(std::array{-57.0}, 2, 0);
    pair(slab.SetPosition(Position({0, 30, 0})), grid);
    grid.SetPosition(Position({-20, 30, 0})).SetRotation(0_deg, 0_deg, 0_deg);
    pair(grid, grid);
    // Same names as the bore case, but now the grid cuts the tube wall.
    pair(grid.SetPosition(Position({27, 30, 0})),
         gantry.SetPosition(Position({20, 30, 0})));

    GGEMSRun run;
    Initialize(run, world);
    if (ordered) {
      EXPECT_TRUE(warnings.empty());
      continue;
    }
    ASSERT_EQ(warnings.size(), 7U);
    for (auto const &message : warnings) {
      EXPECT_TRUE(message.contains("Bounding boxes overlap"));
      EXPECT_TRUE(message.contains("set_priority_over"));
      EXPECT_TRUE(message.contains("ambiguous"));
    }
    ExpectWarning({"ID 1", "ID 2", "Box", "penetration"});
    ExpectWarning({"ID 3", "ID 4", "Box", "mesh"});
    ExpectWarning({"ID 5", "ID 6", "Patient", "Gantry", "grid", "Tubs",
                   "Possible overlap"});
    ExpectWarning({"ID 7", "ID 8", "mesh"});
    ExpectWarning({"ID 9", "ID 10", "mesh", "grid"});
    ExpectWarning({"ID 11", "ID 12", "grid"});
    ExpectWarning({"ID 13", "ID 14", "Patient", "Gantry"});
  }
}

TEST_F(GGEMSOverlapWarnings, RejectsProfileEscapeBeforePublishingRefresh) {
  auto world = std::make_shared<geometry::GGEMSWorld>(World());
  geometry::GGEMSPolyhedra prism;
  std::array const z{PositionCoordinate{-1'000'000'000LL},
                     PositionCoordinate{1'000'000'000LL}};
  std::array const inner{0_mm, 0_mm};
  std::array const outer{4_mm, 4_mm};
  prism.SetSideCount(4U)
    .SetStartAngle(11.25_deg)
    .SetZProfile(z, inner, outer)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
  // Both edits intersect the small box. Only a published edit may warn.
  auto marker = Box({98, 0, 0});
  marker.SetSize(2_mm, 2_mm, 2_mm);
  world->AddVolume(marker).AttachLiveVolume(prism);
  GGEMSRun run;
  Initialize(run, world);
  ASSERT_TRUE(warnings.empty());
  run.Run();
  auto const original = run.CaptureLastRun().geometry;
  ASSERT_TRUE(original);
  ASSERT_EQ(original->size(), 2U);

  prism.SetPosition(Position({95, 0, 0}));
  EXPECT_THROW(run.UpdateGeometry(), GGEMSRecoverable);
  EXPECT_TRUE(warnings.empty());
  ASSERT_NO_THROW(run.Run());
  EXPECT_EQ(run.CaptureLastRun().geometry, original);

  prism.SetPosition(Position({94, 0, 0}));
  ASSERT_NO_THROW(run.UpdateGeometry());
  ASSERT_EQ(warnings.size(), 1U);
  ExpectWarning({"ID 1", "ID 2"});
  ASSERT_NO_THROW(run.Run());
  auto const recovered = run.CaptureLastRun().geometry;
  ASSERT_TRUE(recovered);
  ASSERT_EQ(recovered->size(), 2U);
  EXPECT_DOUBLE_EQ(recovered->back().pose.position_pm[0], 94 * k_mm);
  EXPECT_DOUBLE_EQ(original->back().pose.position_pm[0], 0.0);
}

TEST_F(GGEMSOverlapWarnings, FollowsPublishedRigidAndComponentEdits) {
  auto world = std::make_shared<geometry::GGEMSWorld>(World());
  auto cube = Box({});
  cube.SetSize(8_mm, 8_mm, 8_mm);
  world->AddVolume(cube);
  cube.SetPosition(Position({9, 0, 0}));
  auto slab = SlabMesh(std::array{-22.0}, 2, 0);
  world->AttachLiveVolume(cube).AttachLiveVolume(slab);
  // This ordered pair remains superimposed throughout every refresh.
  auto const lower = Box({0, 30, 0});
  auto higher = lower;
  world->AddVolume(lower).AddVolume(higher.SetPriorityOver(lower));
  GGEMSRun run;
  Initialize(run, world);
  EXPECT_TRUE(warnings.empty());
  cube.SetPosition(Position({8, 0, 0}));
  run.UpdateGeometry();
  EXPECT_TRUE(warnings.empty());
  cube.SetPosition(Position({7, 0, 0}));
  run.UpdateGeometry();
  ASSERT_EQ(warnings.size(), 1U);
  ExpectWarning({"ID 1", "ID 2", "penetration"});
  warnings.clear();
  run.UpdateGeometry();
  run.Run();
  cube.SetPosition(Position({99, 0, 0}));
  EXPECT_THROW(run.UpdateGeometry(), GGEMSRecoverable);
  run.Run();
  cube.SetPosition(Position({9, 0, 0}));
  run.UpdateGeometry();
  EXPECT_TRUE(warnings.empty());
  cube.SetPosition(Position({7, 0, 0}));
  run.UpdateGeometry();
  ASSERT_EQ(warnings.size(), 1U);
  ExpectWarning({"ID 1", "ID 2"});
  warnings.clear();
  cube.SetPosition(Position({9, 0, 0}));
  run.UpdateGeometry();
  EXPECT_TRUE(warnings.empty());
  slab.SetComponentTranslation("leaf_0", Position({17, 0, 0}));
  run.UpdateGeometry();
  run.UpdateGeometry();
  ASSERT_EQ(warnings.size(), 1U);
  ExpectWarning({"ID 1", "ID 3", "mesh", "Possible overlap"});
  warnings.clear();
  slab.SetComponentTranslation("leaf_0", {});
  run.UpdateGeometry();
  EXPECT_TRUE(warnings.empty());
}

TEST_F(GGEMSOverlapWarnings, KeepsUnorderedBranchesVisible) {
  auto world = std::make_shared<geometry::GGEMSWorld>(World());
  auto const lower = Box({0, -30, 0});
  world->AddVolume(lower);
  geometry::GGEMSSphere sphere;
  sphere.SetRadius(4_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"))
    .SetPosition(Position({-40, 0, 0}));
  world->AddVolume(sphere);
  world->AddVolume(sphere.SetPosition(Position({-33, 0, 0})));
  // Two peers outranking a common lower volume still compete.
  sphere.SetPosition(Position({40, 0, 0})).SetPriorityOver(lower);
  auto peer = Box({46, 0, 0});
  world->AddVolume(sphere).AddVolume(peer.SetPriorityOver(lower));
  // The child's declaration cannot promote its mother.
  auto child = Box({});
  child.SetSize(2_mm, 2_mm, 2_mm).SetPriorityOver(lower);
  auto mother = Box({0, -30, 0});
  world->AddVolume(mother.AddVolume(child));
  GGEMSRun run;
  Initialize(run, world);
  ASSERT_EQ(warnings.size(), 3U);
  ExpectWarning({"ID 2", "ID 3", "Sphere", "penetration"});
  ExpectWarning({"ID 4", "ID 5", "Sphere", "Box", "penetration"});
  ExpectWarning({"ID 1", "ID 6", "Box"});
}

TEST_F(GGEMSOverlapWarnings, InheritsOrderAndGroupsRepeatedDefects) {
  std::array<std::uint16_t, 1> const labels{10U};
  test::GGEMSVoxelizedTestFixture const files{
    {1U, 1U, 1U}, "32 32 8", labels, "10 10 Air\n"};
  auto grid = files.Import("Patient");
  auto world = std::make_shared<geometry::GGEMSWorld>(World());
  auto bridge = Box({0, 40, 0});
  world->AddVolume(grid).AddVolume(bridge.SetPriorityOver(grid));
  geometry::GGEMSTubs gantry{"Gantry"};
  gantry.SetRadii(14_mm, 7_mm)
    .SetLength(8_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"))
    .SetPriorityOver(bridge);
  auto crystal = Box({10, 0, 0});
  crystal.SetSize(2_mm, 6_mm, 2_mm);
  auto invalid = gantry;
  invalid.CircularRepeater(crystal, 12U, geometry::GGEMSRepeatAxis::Z);
  EXPECT_THROW(world->AddVolume(invalid), GGEMSRecoverable);
  ASSERT_EQ(world->GetVolumeCount(), 2U);
  crystal.SetSize(2_mm, 4_mm, 2_mm);
  gantry.CircularRepeater(crystal, 12U, geometry::GGEMSRepeatAxis::Z);
  world->AddVolume(gantry);
  EXPECT_TRUE(world->HasPriorityOver(4U, 1U));

  // Two different child pairs have identical labels. Each is repeated
  // in both blocks, so four physical overlaps produce just two messages.
  auto block = Box({0, -40, 0});
  block.SetSize(20_mm, 12_mm, 14_mm);
  for (double x : {-5.0, 0.0, 5.0}) {
    geometry::GGEMSBox sensor{"Sensor"};
    sensor.SetSize(8_mm, 8_mm, 8_mm)
      .SetPosition(Position({x, 0, 0}))
      .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
    block.AddVolume(sensor);
  }
  world->LinearRepeater(block, 2U, 22_mm, geometry::GGEMSRepeatAxis::X);
  GGEMSRun run;
  Initialize(run, world);
  ASSERT_EQ(warnings.size(), 2U);
  for (auto const &message : warnings) {
    EXPECT_TRUE(message.contains("Sensor"));
    EXPECT_TRUE(message.contains("2 pair"));
  }
}

TEST_F(GGEMSOverlapWarnings, UsesSignedFacesBeforePaddingAndRejectsEscapes) {
  std::array<std::uint16_t, 1> const labels{10U};
  test::GGEMSVoxelizedTestFixture const files{
    {1U, 1U, 1U}, "2 4 4", labels, "10 10 Air\n"};
  auto world = std::make_shared<geometry::GGEMSWorld>(World());
  // Both the 80 mm mesh translation and the 96 mm World face are
  // representable in the existing FP32 mesh containment check.
  world->SetSize(192_mm, 200_mm, 200_mm);
  // The unrounded face is exactly at 34 mm. FP32 rounds the Box center up.
  auto grid = files.Import();
  grid.SetPosition(Position({35, 0, 0}));
  world->AddVolume(Box({30, 0, 0})).AttachLiveVolume(grid);
  // A positive-only profile leaves a gap to the box at its local origin.
  geometry::GGEMSPolyhedra polygon;
  std::array const z{PositionCoordinate{10'000'000'000LL},
                     PositionCoordinate{12'000'000'000LL}};
  std::array const inner{0_mm, 0_mm};
  std::array const outer{4_mm, 4_mm};
  polygon.SetSideCount(4)
    .SetStartAngle(45_deg)
    .SetZProfile(z, inner, outer)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
  world->AddVolume(Box({})).AddVolume(polygon);
  auto slab = SlabMesh(std::array{0.0}, 16, 0);
  slab.SetPosition(Position({81, 0, 0}));
  EXPECT_THROW(world->AddVolume(slab), GGEMSRecoverable);
  ASSERT_EQ(world->GetVolumeCount(), 4U);
  slab.SetPosition(Position({80, 0, 0}));
  world->AddVolume(slab);
  GGEMSRun run;
  Initialize(run, world);
  EXPECT_TRUE(warnings.empty());
  grid.SetPosition(Position({34, 0, 0}));
  run.UpdateGeometry();
  ASSERT_EQ(warnings.size(), 1U);
  ExpectWarning({"ID 1", "ID 2", "grid", "Possible overlap"});
}

TEST_F(GGEMSOverlapWarnings, DistinguishesUncertainCopiesAndIndependentArrays) {
  auto world = std::make_shared<geometry::GGEMSWorld>(World());
  // Negative samples alone cannot prove these diagonal cylinders disjoint.
  geometry::GGEMSTubs tube{"Tube"};
  tube.SetRadii(4500_um)
    .SetLength(4_mm)
    .SetPosition(Position({3, 4, 0}))
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
  world->CircularRepeater(tube, 2U, geometry::GGEMSRepeatAxis::Z);
  auto const box = Box({0, 40, 0});
  world->AddVolume(box);
  for (auto index = 0U; index < 2U; ++index) {
    world->LinearRepeater(box, 3U, 8_mm, geometry::GGEMSRepeatAxis::X);
  }
  GGEMSRun run;
  Initialize(run, world);
  ASSERT_EQ(warnings.size(), 4U);
  ExpectWarning({"Tube", "Possible overlap", "repeater"});
  ExpectWarning({"ID 3", "ID 5", "1 pair"});
  ExpectWarning({"ID 3", "ID 8", "1 pair"});
  ExpectWarning({"Box", "3 pairs"});
}

// Five independent placements yield ten distinct authored pairs.
TEST_F(GGEMSOverlapWarnings, SummarizesGroupsBeyondTheDetailLimit) {
  auto world = std::make_shared<geometry::GGEMSWorld>(World());
  for (std::size_t index = 0U; index < 5U; ++index) {
    world->AddVolume(Box({}));
  }
  GGEMSRun run;
  Initialize(run, world);
  ASSERT_EQ(warnings.size(), 9U);
  EXPECT_EQ(std::ranges::count_if(warnings,
                                  [](auto const &message) -> bool {
                                    return message.contains(
                                      "Bounding boxes overlap");
                                  }),
            8);
  ExpectWarning({"2 additional", "groups"});
}

// Checks owner transitions across distinct occurrences and shared profiles.
TEST_F(GGEMSNavigationDeviceTest,
       MultipleOccurrencesPreservePhysicalIntervals) {
  auto &context = test::GetSelectedOpenCLContext();
  SCOPED_TRACE(context.GetDevice().GetName());
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  auto const &program = AnalyticTrace(context, random);
  for (auto const &fixture : Cases()) {
    CheckFixture(context, program, random, fixture);
  }
}

// The +X ray passes 100 um from the cylinder axis. A rotation about that
// axis preserves the 10 um outer radius.
TEST_F(GGEMSNavigationDeviceTest,
       RemoteRayMissesRotatedConsInFlatAndNestedScenes) {
  auto &context = test::GetSelectedOpenCLContext();
  SCOPED_TRACE(context.GetDevice().GetName());
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  auto const &program = AnalyticTrace(context, random);
  geometry::GGEMSCons cylinder;
  cylinder.SetNegativeZRadii(0_um, 10_um)
    .SetPositiveZRadii(0_um, 10_um)
    .SetLength(20_um)
    .SetRotation(0_deg, 0_deg, 72_deg)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Aluminum"));
  for (bool const nested : {false, true}) {
    Fixture fixture{.name = nested ? "nested" : "flat",
                    .world = World(),
                    .start = {-330, 0.1, 0},
                    .crossings = {}};
    fixture.world.SetSize(1000_mm, 1000_mm, 1000_mm);
    if (nested) {
      auto mother = Box({0, 0, 0});
      mother.SetSize(800_mm, 40_mm, 40_mm);
      fixture.world.AddVolume(mother).AddVolume(cylinder, 1U);
      fixture.initial_owner = 1U;
      fixture.crossings.push_back({730, 0U});
    } else {
      fixture.world.AddVolume(cylinder).AddVolume(Box({0, 20, 0}));
    }
    CheckFixture(context, program, random, fixture);
  }
}

/*!
 * \brief Checks the forward exit after a rounded mesh entry.
 *
 * The -Y entry precedes the +X exit by more than one half-band. Rounding
 * the entry X to the mesh translation puts the exit at the band or one
 * FP32 spacing to either side.
 */
TEST_F(GGEMSNavigationDeviceTest, MeshRetainsExitAtCommittedEntryBand) {
  auto &context = test::GetSelectedOpenCLContext();
  SCOPED_TRACE(context.GetDevice().GetName());
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  auto const &production = MeshProgram(context, random).GetProgramNative();
  auto const &trace = MeshTrace(context, random);

  constexpr std::int64_t start_pm = 1LL << 35;
  constexpr std::int64_t offset_pm = 1LL << 20;
  constexpr auto center_pm = start_pm + offset_pm;
  constexpr auto entry_pm = offset_pm - 1024;
  constexpr float band_pm = 65536.0F;
  for (float const end_pm : {std::nextafter(band_pm, 0.0F), band_pm,
                             std::nextafter(band_pm, 2 * band_pm)}) {
    SCOPED_TRACE(std::bit_cast<std::uint32_t>(end_pm));
    auto mesh = SlabMesh(std::array{-8.0}, 8.0 + (end_pm / k_mm), 0);
    mesh.SetPosition(geometry::MakePositionPM(center_pm, 0, 0));
    auto world = World();
    world.AddVolume(mesh);
    world.Validate();
    ASSERT_EQ(world.GetVolumeNavigationTolerancePM(0), band_pm);
    ASSERT_EQ(mesh.GetData().bounds_pm.maximum.front(), end_pm);

    // A fresh start in the closed outgoing band has no committed interval.
    if (end_pm <= band_pm) {
      CheckFixture(context, trace, random,
                   {.name = "outward start in the exit band",
                    .world = world,
                    .start = {center_pm / k_mm, 0, 0},
                    .crossings = {}});
    }

    // At dy = 1/2, y = -5 mm is reached at offset - 1024 pm. The
    // global X spacing is 4096 pm, so the committed local X is zero.
    sources::GGEMSSourceRecord source{};
    source.emitted_particle_type =
      particles::ToKernelParticleType(particles::GGEMSParticleType::Aionino);
    source.position_x_pm = start_pm;
    source.position_y_pm = -5'000'000'000LL - (entry_pm / 2);
    source.axis_z_x = 1.0F;
    source.axis_z_y = 0.5F;
    source.axis_z_z = 0.0F;
    std::array const media{world.GetMaterial(), mesh.GetMaterial()};
    materials::GGEMSEMMaterialPackage const package{media};
    auto const ids = package.GetMaterialIds();
    auto const auxiliary = world.BuildAnalyticAuxiliaryBuffer(ids.subspan(1));
    auto const run = [&](cl::Program const &program,
                         bool capture) -> test::StreamResult {
      return test::RunStream(
        context, program, random, world.BuildRecord(),
        std::span<geometry::GGEMSAnalyticVolumeRecord const>{}, source, nullptr,
        capture, auxiliary);
    };
    auto const result = run(production, false);
    ASSERT_GE(result.observer_counts.record_count, 1U);
    auto const &birth = result.records.front();
    EXPECT_EQ(birth.position_x_pm, start_pm);
    EXPECT_EQ(birth.position_y_pm, source.position_y_pm);
    EXPECT_EQ(birth.direction_x, 1.0F);
    EXPECT_EQ(birth.direction_y, 0.5F);
    EXPECT_EQ(result.counts.outside_world_count, 0U);
    EXPECT_EQ(result.counts.overflow_count, 0U);
    EXPECT_EQ(result.counts.created_secondary_count, 0U);
    // Below the band the only remaining face is still excluded. Preserve
    // the unresolved outcome for this isolated slab.
    if (end_pm < band_pm) {
      EXPECT_EQ(result.counts.unresolved_geometry_count, 1U);
      EXPECT_EQ(result.counts.completed_history_count, 0U);
      EXPECT_EQ(result.counts.escaped_world_count, 0U);
      continue;
    }
    EXPECT_EQ(result.counts.unresolved_geometry_count, 0U);
    EXPECT_EQ(result.counts.escaped_world_count, 1U);
    ASSERT_EQ(result.counts.completed_history_count, 1U);

    auto const steps = run(trace, true).trace;
    ASSERT_EQ(steps.front(), 3);
    EXPECT_EQ(steps.at(test::k_initial_owner_index), 0U);
    EXPECT_EQ(steps.at(test::k_initial_owner_index + 1U), ids.front());
    auto const value = [&](std::size_t index) -> float {
      return std::bit_cast<float>(static_cast<std::uint32_t>(steps.at(index)));
    };
    constexpr auto stride = test::k_trace_stride;
    EXPECT_EQ(value(9), entry_pm);
    EXPECT_EQ(value(4), static_cast<float>(center_pm));
    EXPECT_EQ(value(9 + stride), end_pm);
    EXPECT_EQ(value(4 + stride), static_cast<float>(center_pm) + band_pm);
    std::array const events{2U, 3U, 1U};
    std::array const owners{0U, 1U, 0U, k_exterior};
    std::array const materials{ids.front(), ids.back(), ids.front(),
                               k_exterior};
    for (std::size_t i = 0; i < events.size(); ++i) {
      auto const row = 1U + (i * stride);
      EXPECT_EQ(steps.at(row), owners.at(i));
      EXPECT_EQ(steps.at(row + 1), owners.at(i + 1));
      EXPECT_EQ(steps.at(row + 6), events.at(i));
      EXPECT_EQ(steps.at(row + 7), materials.at(i + 1));
      EXPECT_TRUE(std::isfinite(value(row + 8)));
      EXPECT_GT(value(row + 8), 0.0F);
    }
  }
}

// Compare the committed stream to independent slab intervals, including two
// named solids in face contact, a separate anonymous solid, and a closed void.
TEST_F(GGEMSNavigationDeviceTest, MeshPreservesDisconnectedIntervalsAndVoids) {
  auto &context = test::GetSelectedOpenCLContext();
  SCOPED_TRACE(context.GetDevice().GetName());
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  auto const &trace = MeshTrace(context, random);
  auto const folder =
    std::filesystem::path{GGEMS_TEST_PROBE_ROOT}.parent_path() / "navigation" /
    "meshes";
  geometry::GGEMSMesh mesh{folder / "three_slabs.obj"};
  mesh.SetMaterial(materials::builtins::BuildBuiltInMaterial("Tungsten"));
  auto world = World();
  world.SetMaterial(materials::builtins::BuildBuiltInMaterial("Air"));
  world.AddVolume(mesh);
  ASSERT_EQ(world.GetVolumeCount(), 1U);
  EXPECT_THROW(world.AttachVolume(mesh, 1U), GGEMSRecoverable);
  EXPECT_THROW(world.AddVolume(Box({0, 0, 0}), 1U), GGEMSRecoverable);
  world.AddVolume(Box({30, 0, 0}));
  mesh.SetRotation(0_deg, 0_deg, 90_deg).SetPosition(Position({1, 5, 0}));
  auto posed = World();
  posed.AddVolume(mesh);
  mesh.SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
  EXPECT_EQ(world.GetVolumeMaterial(0)->GetName(), "Tungsten");
  auto const check = [&](Fixture const &fixture) -> void {
    CheckFixture(context, trace, random, fixture);
  };
  std::vector<Crossing> const crossings{{52, 1}, {56, 0}, {64, 1},
                                        {72, 0}, {86, 2}, {94, 0}};
  check({.name =
           "composite mesh, gap, shared triangle diagonal and analytic sibling",
         .world = world,
         .crossings = crossings});
  world.AddVolume(Box({-30, 25, 0})).AddVolume(Box({45, 25, 0}));
  test::ExpectSiblingIDs(world, 1U, {});
  check(
    {.name = "four mixed siblings", .world = world, .crossings = crossings});
  world.AddVolume(Box({70, 25, 0}));
  test::ExpectSiblingIDs(world, 1U, {1, 2, 3, 4, 5});
  check(
    {.name = "five mixed siblings", .world = world, .crossings = crossings});
  check({.name = "nearer box wins after the farther mesh",
         .world = world,
         .start = {60, 0, 0},
         .direction = {-1, 0, 0},
         .crossings = {{26, 2}, {34, 0}, {48, 1}, {56, 0}, {64, 1}, {68, 0}}});
  check({.name = "inside first leaf then later same-owner reentry",
         .world = world,
         .start = {-6, 0, 0},
         .crossings = {{2, 0}, {10, 1}, {18, 0}, {32, 2}, {40, 0}},
         .initial_owner = 1U});
  check({.name = "nonunit ray born on the front face",
         .world = world,
         .start = {-8, 0, 0},
         .direction = {2, 0, 0},
         .crossings = {{2, 0}, {6, 1}, {10, 0}, {17, 2}, {21, 0}},
         .initial_owner = 1U});
  check({.name = "parallel ray misses the mesh and all boxes",
         .world = world,
         .start = {-60, 8, 0},
         .crossings = {}});
  check({.name = "glide along mesh faces",
         .world = world,
         .start = {-60, 2, 0},
         .crossings = {{86, 2}, {94, 0}}});
  posed.LinearRepeater(Box({30, 0, 0}), 4U, 20_mm,
                       geometry::GGEMSRepeatAxis::Y);
  test::ExpectSiblingIDs(posed, 1U, {1, 2, 3, 4, 5});
  check({.name = "rigid rotation and translation",
         .world = posed,
         .start = {1, -60, 0},
         .direction = {0, 1, 0},
         .crossings = {{57, 1}, {61, 0}, {69, 1}, {77, 0}}});
  auto copies = World();
  for (auto x : {-40.0, -20.0, 1.0, 20.0, 40.0}) {
    mesh.SetPosition(Position({x, 5, 0}));
    copies.AddVolume(mesh);
  }
  check({.name = "middle placement in a mesh-only tree",
         .world = copies,
         .start = {1, -60, 0},
         .direction = {0, 1, 0},
         .crossings = {{57, 3}, {61, 0}, {69, 3}, {77, 0}}});
  auto hierarchy = world;
  auto daughter = Box({-3, 0, 0}, "Aluminum");
  daughter.SetSize(2_mm, 2_mm, 2_mm);
  hierarchy.LinearRepeater(daughter, 5U, 2_mm, geometry::GGEMSRepeatAxis::Z,
                           2U);
  test::ExpectSiblingIDs(hierarchy, 1U, {1, 2, 3, 4, 5});
  test::ExpectSiblingIDs(hierarchy, 6U, {6, 7, 8, 9, 10});
  // The middle daughter shares the mother's entry face at x = 26 mm.
  check({.name = "mesh beside indexed daughters in face contact",
         .world = hierarchy,
         .crossings = {
           {52, 1}, {56, 0}, {64, 1}, {72, 0}, {86, 8}, {88, 2}, {94, 0}}});
  // The off-axis ray misses all five daughters.
  check({.name = "disconnected mesh beside a physical hierarchy",
         .world = hierarchy,
         .start = {-60, 1.5, 0},
         .crossings = crossings});
  auto hollow = World();
  geometry::GGEMSMesh shell{folder / "hollow_box.obj"};
  shell.SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
  hollow.AddVolume(shell);
  check({.name = "anonymous BLAS enclosing a void",
         .world = hollow,
         .crossings = {{52, 1}, {56, 0}, {64, 1}, {68, 0}}});
}

// Compare one box with eight named, closed boxes that tile its exact volume.
// Opposite contact faces use different diagonals, as in the original fixture.
TEST_F(GGEMSNavigationDeviceTest,
       MeshContactFacetsPreserveResolvedHomogeneousUnion) {
  auto &context = test::GetSelectedOpenCLContext();
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  auto const &program = MeshTrace(context, random);
  auto const band_pm =
    SlabWorld(std::array{0.0}, 8.0).GetVolumeNavigationTolerancePM(0);
  for (double const factor : {1.0, 1.5}) {
    SCOPED_TRACE(factor);
    double const tile_width = factor * band_pm / k_mm;
    double const union_width = 8 * tile_width;
    auto const control = SlabWorld(std::array{0.0}, union_width);
    std::array<double, 8> left_edges{};
    for (std::size_t index = 0; index < left_edges.size(); ++index) {
      left_edges[index] = static_cast<double>(index) * tile_width;
    }
    auto const composite = SlabWorld(left_edges, tile_width);
    ASSERT_EQ(control.GetVolumeNavigationTolerancePM(0), band_pm);
    ASSERT_EQ(composite.GetVolumeNavigationTolerancePM(0), band_pm);
    std::vector<Crossing> const outer{{60, 1}, {60 + union_width, 0}};
    // A transition on the neighboring internal face is at least one T away.
    auto const check = [&](Fixture const &fixture) -> void {
      CheckFixture(context, program, random, fixture, 0.5);
    };
    check(
      {.name = "exterior-only control", .world = control, .crossings = outer});
    check({.name = "entry to eight contacting tiles",
           .world = composite,
           .crossings = outer});
    check({.name = "birth inside eight contacting tiles",
           .world = composite,
           .start = {union_width / 2, 0, 0},
           .crossings = {{union_width / 2, 0}},
           .initial_owner = 1});
  }
}

// Historical expectations for near-tangent chords and sub-band separations.
// Exact edge and vertex band coverage is outside the FP32 mesh contract.
TEST_F(GGEMSNavigationDeviceTest,
       DISABLED_MeshObliqueIntervalsRespectFiniteSurfaceBands) {
  auto &context = test::GetSelectedOpenCLContext();
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  auto const &program = MeshTrace(context, random);
  auto const check = [&](Fixture const &fixture) -> void {
    CheckFixture(context, program, random, fixture);
  };
  auto const single = SlabWorld(std::array{-24.0}, 8.0);
  double const band = single.GetVolumeNavigationTolerancePM(0) / k_mm;
  check({.name = "oblique shallow chord has no strict interior",
         .world = single,
         .start = {-24 - (0.5 * band), 5 - (100 * band), 0},
         .direction = {0.01, 1, 0},
         .crossings = {}});
  check({.name = "reverse traversal of the same shallow corner chord",
         .world = single,
         .start = {-24 + (0.75 * band), 5 + (25 * band), 0},
         .direction = {-0.01, -1, 0},
         .crossings = {}});
  // From the x crossing, its band covers [0, 4T] and the y face covers
  // [3.75T, 4.75T]. Their common interval lies beyond the chord midpoint.
  check({.name = "oblique face bands overlap away from the midpoint",
         .world = single,
         .start = {-24 - (0.25 * band), 5 - (5.75 * band), 0},
         .direction = {0.25, 1, 0},
         .crossings = {}});
  check({.name = "reverse traversal of the asymmetric corner chord",
         .world = single,
         .start = {-24 + (1.6875 * band), 5 + (2 * band), 0},
         .direction = {-0.25, -1, 0},
         .crossings = {}});
  // The upstream x face still bounds the entire chord when birth occurs on
  // that face or a quarter half-band inside it.
  for (auto const &start : {Vec{-24, 5 - (50 * band), 0},
                            Vec{-24 + (0.25 * band), 5 - (25 * band), 0}}) {
    SCOPED_TRACE(start[0]);
    check({.name = "surface-band birth with no forward strict interior",
           .world = single,
           .start = start,
           .direction = {0.01, 1, 0},
           .crossings = {}});
  }
  double const close_gap = 0.5 * band;
  check({.name = "oblique unresolved same-mesh gap has no Air step",
         .world = SlabWorld(std::array{-8.0, close_gap}, 8.0),
         .start = {-0.01, 0, 0},
         .direction = {0.01, 1, 0},
         .crossings = {{5, 0}},
         .initial_owner = 1});
}

TEST_F(GGEMSNavigationDeviceTest,
       MeshObliqueCrossingsRetainResolvedAirIntervals) {
  auto &context = test::GetSelectedOpenCLContext();
  random::GGEMSRandom random;
  random.SetEngine("philox").SetSeed(91231U);
  auto const &program = MeshTrace(context, random);
  auto const check = [&](Fixture const &fixture) -> void {
    CheckFixture(context, program, random, fixture);
  };
  double const band =
    SlabWorld(std::array{-8.0}, 8.0).GetVolumeNavigationTolerancePM(0) / k_mm;
  double const resolved_gap = 8 * band;
  check({.name = "oblique resolved same-mesh gap retains the Air interval",
         .world = SlabWorld(std::array{-8.0, resolved_gap}, 8.0),
         .start = {-0.01, 0, 0},
         .direction = {0.01, 1, 0},
         .crossings = {{1, 0}, {1 + (resolved_gap / 0.01), 1}, {5, 0}},
         .initial_owner = 1});

  // The x planes are only 0.5T apart, but the first slab ends at y = 5
  // and the next starts at y = 5 + 20T. Strict air separates their edges.
  double const close_gap = 0.5 * band;
  double const y_step = 10 + (20 * band);
  double const start_y = 4 - (2 * band);
  check({.name = "finite lateral separation preserves the oblique Air path",
         .world = SlabWorld(std::array{-8.0, close_gap}, 8.0, y_step),
         .start = {-0.01, start_y, 0},
         .direction = {0.01, 1, 0},
         .crossings = {{1, 0},
                       {1 + (close_gap / 0.01), 1},
                       {y_step + 5 - start_y, 0}},
         .initial_owner = 1});
}

// Independent FP64 intersections of the corrected source OBJ, in millimeters.
// Supply the exact file identified in the N4.2 qualification report.
TEST_F(GGEMSNavigationDeviceTest,
       CorrectedMlcPreservesPhysicalAirAndLeafIntervals) {
  auto const *path = std::getenv("GGEMS_TEST_MLC_OBJ");
  if (path == nullptr) {
    GTEST_SKIP() << "Set GGEMS_TEST_MLC_OBJ to the corrected MyMlc.obj.";
  }
  geometry::GGEMSMesh mesh{std::filesystem::path{path}};
  ASSERT_EQ(mesh.GetData().vertices_pm.size(), 14082U);
  ASSERT_EQ(mesh.GetData().triangles.size(), 27684U);
  ASSERT_EQ(mesh.GetData().components.size(), 120U);
  mesh.SetMaterial(materials::builtins::BuildBuiltInMaterial("Tungsten"));
  auto world = World();
  world.SetSize(400_mm, 400_mm, 400_mm)
    .SetMaterial(materials::builtins::BuildBuiltInMaterial("Air"))
    .AddVolume(mesh);
  auto &context = test::GetSelectedOpenCLContext();
  auto random = std::make_shared<random::GGEMSRandom>();
  random->SetEngine("philox").SetSeed(91231U);
  auto const &trace = MeshTrace(context, *random);
  auto const check = [&](Fixture const &fixture) -> void {
    CheckFixture(context, trace, *random, fixture);
  };
  std::vector<Crossing> const pair{{25.000026287475, 1},
                                   {184.55593182319, 0},
                                   {185.44406817681, 1},
                                   {344.99997371253, 0}};
  check({.name = "A30 then B30",
         .world = world,
         .start = {-185, 0.78, 12},
         .crossings = pair});
  check({.name = "B30 then A30",
         .world = world,
         .start = {185, 0.78, 12},
         .direction = {-1, 0, 0},
         .crossings = pair});
  check({.name = "oblique A30 then B30 across the physical air gap",
         .world = world,
         .start = {-185, 0.78, 8},
         .direction = {1, 0, 0.03125},
         .crossings = {{25.000009454099, 1},
                       {184.41498557607, 0},
                       {185.58794492877, 1},
                       {344.99993657047, 0}}});
  check({.name = "birth inside A30",
         .world = world,
         .start = {-52, 0.78, 12},
         .crossings = {{51.555931823186, 0},
                       {52.444068176814, 1},
                       {211.99997371253, 0}},
         .initial_owner = 1});
  check({.name = "birth in opposed-leaf gap",
         .world = world,
         .start = {0, 0.78, 12},
         .crossings = {{0.4440681768144, 1}, {159.99997371253, 0}}});
  check({.name = "axial B30 chord",
         .world = world,
         .start = {110, 0.78, -80},
         .direction = {0, 0, 1},
         .crossings = {{45.197051703643, 1}, {111.49732107834, 0}}});
  check({.name = "A08 then B08",
         .world = world,
         .start = {-185, 35.25, 15},
         .crossings = {{24.999816871446, 1},
                       {184.2834280635, 0},
                       {185.7165719365, 1},
                       {345.00018312855, 0}}});
  check({.name = "open aperture",
         .world = world,
         .start = {0, -90, 12},
         .direction = {0, 1, 0},
         .crossings = {}});

  // Each FP64 oracle row identifies one leaf, its axial ray (x, y), and
  // all intersected boundary z coordinates in increasing order, in mm.
  auto const table_path =
    std::filesystem::path{GGEMS_TEST_PROBE_ROOT}.parent_path() / "navigation" /
    "meshes" / "mlc_crossings_mm.tsv";
  std::ifstream table{table_path};
  ASSERT_TRUE(table.is_open()) << table_path;
  std::size_t rays{};
  std::size_t crossings{};
  for (std::string line; std::getline(table, line);) {
    std::istringstream row{line};
    Fixture ray{.name = {},
                .world = world,
                .start = {0, 0, -80},
                .direction = {0, 0, 1},
                .crossings = {}};
    ASSERT_TRUE(row >> ray.name >> ray.start[0] >> ray.start[1]) << line;
    for (double z; row >> z;) {
      auto const arrival = ray.crossings.size() % 2 == 0 ? 1U : 0U;
      ray.crossings.push_back({z - ray.start[2], arrival});
    }
    ASSERT_TRUE(row.eof()) << line;
    ASSERT_FALSE(ray.crossings.empty()) << ray.name;
    ASSERT_EQ(ray.crossings.back().arrival, 0U) << ray.name;
    check(ray);
    ++rays;
    crossings += ray.crossings.size();
  }
  EXPECT_EQ(rays, 120U);
  EXPECT_EQ(crossings, 660U);

  auto source = std::make_shared<sources::GGEMSSource>();
  source->SetAnalytic()
    .SetPrimaryCount(1U)
    .SetEmittedParticleType(particles::GGEMSParticleType::Aionino)
    .SetPositionPicoMeter(-185'000'000'000LL, 780'000'000LL, 12'000'000'000LL)
    .SetDirection(1, 0, 0);
  auto observer = std::make_shared<observer::GGEMSTransportObserver>();
  observer->Enable().SetRecordCapacity(2U).CaptureFirstPrimaries(1U);
  GGEMSRun run;
  run.SetRandom(random);
  run.AddSource(source);
  run.SetObserver(observer);
  auto run_world = std::make_shared<geometry::GGEMSWorld>(std::move(world));
  run.SetWorld(run_world);
  run.Initialize();
  run.Run();
  auto const records = observer->GetRecords();
  ASSERT_EQ(records.size(), 2U);
  EXPECT_EQ(records[1].status, particles::ToKernelParticleStatus(
                                 particles::GGEMSParticleStatus::EscapedWorld));
  EXPECT_LE(
    std::abs(static_cast<double>(records[1].position_x_pm) - (200 * k_mm)),
    8 * run_world->GetNavigationTolerancePM());
}

// Preserves a multi-volume Run snapshot independently of observer capture.
TEST_F(GGEMSNavigationDeviceTest,
       MultipleOccurrenceRunRetainsWorldInBothObserverModes) {
  for (auto const &[observed, with_mesh] :
       {std::pair{false, false}, std::pair{true, false},
        std::pair{true, true}}) {
    SCOPED_TRACE(with_mesh);
    SCOPED_TRACE(observed);
    auto world = std::make_shared<geometry::GGEMSWorld>(Boxes(-20, 20));
    if (with_mesh) {
      auto const path =
        std::filesystem::path{GGEMS_TEST_PROBE_ROOT}.parent_path() /
        "navigation" / "meshes" / "three_slabs.obj";
      geometry::GGEMSMesh mesh{path};
      mesh.SetMaterial(materials::builtins::BuildBuiltInMaterial("Tungsten"));
      world->AddVolume(mesh);
    }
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
        8 * world->GetNavigationTolerancePM());
      EXPECT_EQ(records[0].global_primary_id, records[1].global_primary_id);
    }
  }
}

// Published poses, Sources and traces remain usable after the authoring
// objects are destroyed. A birth outside the World consumes an execution ID.
TEST_F(GGEMSNavigationDeviceTest, CapturesOnlySuccessfulPublishedGeometry) {
  constexpr std::int64_t mm = (1_mm).value;
  std::vector<GGEMSRun::CompletedRun> captures;
  std::vector<render::GGEMSGeometryScene> scenes;
  {
    auto world = std::make_shared<geometry::GGEMSWorld>(World());
    auto leaf = SlabMesh(std::array{-4.0}, 2.0, 0.0);
    test::GGEMSVoxelizedTestFixture const grid;
    auto voxels = grid.Import();
    voxels.SetPosition({.y = -30 * mm});
    world->AttachLiveVolume(leaf).AddVolume(voxels);
    auto source = std::make_shared<sources::GGEMSSource>();
    source->SetAnalytic()
      .SetPrimaryCount(1U)
      .SetEmittedParticleType(particles::GGEMSParticleType::Aionino)
      .SetPositionPicoMeter(-60 * mm, (20_mm).value, 0)
      .SetDirection(1, 0, 0);
    auto observer = std::make_shared<observer::GGEMSTransportObserver>();
    observer->Enable().SetRecordCapacity(2U).CaptureFirstPrimaries(1U);
    GGEMSRun run;
    auto random = std::make_shared<random::GGEMSRandom>();
    random->SetSeed(41U);
    run.SetRandom(random);
    run.AddSource(source);
    run.SetWorld(world);
    run.SetObserver(observer);
    auto &opencl = ocl::GGEMSOpenCL::GetInstance();
    auto const workers = opencl.GetWorkerCount();
    opencl.SetWorkerCount(1U);
    EXPECT_NO_THROW(run.Initialize());
    opencl.SetWorkerCount(workers);
    auto const capture = [&] {
      auto const &completed = captures.emplace_back(run.CaptureLastRun());
      ASSERT_TRUE(completed.geometry);
      auto scene = render::BuildGeometryScene(
        *world, *completed.geometry, scenes.empty() ? nullptr : &scenes.back());
      ASSERT_EQ(scene.mesh_assets.size(), 1U);
      EXPECT_EQ(scene.mesh_assets.front().get(), &leaf.GetData());
      scenes.push_back(std::move(scene));
    };
    leaf.SetComponentTranslation(
      "leaf_0",
      {.x = static_cast<ggems::geometry::CoordinatePM>((5_mm).value)});
    leaf.SetPosition(
      {.y = static_cast<ggems::geometry::CoordinatePM>((1_mm).value)});
    run.Run(); // Still executes the initial upload.
    run.UpdateGeometry();
    // The origin passes preflight, but the sampled rectangle extends outside.
    source->SetRectangleEmissionPicoMeter((20_m).value, (20_m).value);
    EXPECT_THROW(run.Run(), GGEMSRecoverable);
    // The first Run remains available despite the upload and failed execution.
    capture();

    source->SetPointEmission().SetPositionPicoMeter(-30 * mm, (20_mm).value, 0);
    run.Run();
    leaf.SetComponentTranslation(
      "leaf_0",
      {.x = static_cast<ggems::geometry::CoordinatePM>((300_mm).value)});
    EXPECT_THROW(run.UpdateGeometry(), GGEMSRecoverable);
    capture();
    observer->Clear();
    EXPECT_THROW(static_cast<void>(run.CaptureLastRun()), GGEMSRecoverable);

    leaf.SetComponentTranslation("leaf_0", {});
    leaf.SetPosition({});
    run.UpdateGeometry();
    source->SetPositionPicoMeter(-20 * mm, (20_mm).value, 0);
    observer->Disable();
    run.Run();
    capture();
  }

  ASSERT_EQ(scenes.size(), 3U);
  ASSERT_TRUE(scenes.front().voxel_cells);
  EXPECT_FALSE(scenes.front().voxel_cells->empty());
  std::array const ids{0U, 2U, 3U};
  std::array const positions{-60 * mm, -30 * mm, -20 * mm};
  for (std::size_t i = 0; i < scenes.size(); ++i) {
    SCOPED_TRACE(i);
    auto const &completed = captures[i];
    EXPECT_EQ(completed.run_id, ids[i]);
    EXPECT_FALSE(completed.scheduled);
    ASSERT_EQ(completed.sources.GetRecords().size(), 1U);
    EXPECT_EQ(completed.sources.GetRecords().front().position_x_pm,
              positions[i]);
    auto const traces =
      render::BuildParticleTraceSegments(completed.observer_records);
    if (i < 2U) {
      ASSERT_EQ(traces.size(), 1U);
      EXPECT_EQ(traces.front().run_id, ids[i]);
      EXPECT_FLOAT_EQ(traces.front().begin.x_m, i == 0U ? -0.060F : -0.030F);
    } else {
      EXPECT_TRUE(traces.empty());
    }
    auto const &scene = scenes[i];
    EXPECT_EQ(scene.voxel_cells, scenes.front().voxel_cells);
    ASSERT_EQ(scene.mesh_assets.front()->components.size(), 1U);
    EXPECT_EQ(scene.mesh_assets.front()->components.front().name, "leaf_0");
    auto const &volume = scene.occurrences.at(1U);
    EXPECT_EQ(volume.volume_id, 1U);
    EXPECT_EQ(volume.parent_volume_id, 0U);
    ASSERT_TRUE(volume.indexed_mesh);
    ASSERT_EQ(volume.indexed_mesh->ranges.size(), 1U);
    auto const &object = volume.indexed_mesh->ranges.front();
    EXPECT_EQ(object.object_index, 0U);
    EXPECT_DOUBLE_EQ(object.translation_m[0], i == 1U ? 0.005 : 0.0);
    EXPECT_DOUBLE_EQ(object.minimum_m[0], i == 1U ? 0.001 : -0.004);
    EXPECT_DOUBLE_EQ(volume.maximum_m[0], i == 1U ? 0.003 : -0.002);
    EXPECT_DOUBLE_EQ(volume.position_m[1], i == 1U ? 0.001 : 0.0);
  }
}

// The terminal observer can distinguish an uninterrupted flight from three
// accepted moves. At these Y coordinates one FP32 spacing is 4096 pm.
// A 30 mm flight adds 3576 pm, while each 10 mm segment adds only 1192 pm.
// Each committed endpoint therefore rounds to a different known Y for a miss
// and a crossing. The second parallel ray always crosses the other slab.
TEST_F(GGEMSNavigationDeviceTest, ExplicitRefreshPublishesBetweenRuns) {
  SingleWorker const worker;
  constexpr std::int64_t first_y = 1LL << 35;
  constexpr std::int64_t spacing_y = 1LL << 34;
  for (auto const &[with_mesh, indexed] :
       {std::pair{false, false}, std::pair{true, false},
        std::pair{true, true}}) {
    SCOPED_TRACE(with_mesh);
    SCOPED_TRACE(indexed);
    auto world = std::make_shared<geometry::GGEMSWorld>(World());
    world->SetSize(32_mm, 160_mm, 100_mm);
    auto box = Box({1, 0, 0});
    box.SetSize(10_mm, 4_mm, 12_mm)
      .SetPosition(geometry::MakePositionPM(1'000'000'000LL, first_y, 0));
    std::optional<geometry::GGEMSMesh> mesh;
    if (with_mesh) {
      mesh.emplace(SlabMesh(std::array{-4.0, -4.0}, 10, spacing_y / k_mm));
      mesh->SetPosition(geometry::MakePositionPM(0, first_y, 0));
      world->AttachLiveVolume(*mesh);
      world->AddVolume(Box({0, -25, 0}));
      if (indexed) {
        for (double y : {-65.0, -45.0, -5.0}) {
          world->AddVolume(Box({0, y, 0}));
        }
      }
    } else {
      world->AttachLiveVolume(box);
      auto fixed = box;
      fixed.SetPosition(
        geometry::MakePositionPM(1'000'000'000LL, first_y + spacing_y, 0));
      world->AddVolume(fixed);
    }

    GGEMSRun run;
    auto random = std::make_shared<random::GGEMSRandom>();
    random->SetEngine("philox").SetSeed(31U);
    run.SetRandom(random);
    for (auto y : {first_y, first_y + spacing_y}) {
      auto source = std::make_shared<sources::GGEMSSource>();
      source->SetAnalytic()
        .SetPrimaryCount(1U)
        .SetEmittedParticleType(particles::GGEMSParticleType::Aionino)
        .SetPositionPicoMeter(-14'000'000'000LL, y,
                              with_mesh && y == first_y ? 20'000'000'000LL
                                                        : 0LL)
        .SetDirection(1, 0x1p-23, 0);
      run.AddSource(source);
    }
    auto observer = std::make_shared<observer::GGEMSTransportObserver>();
    observer->Enable().SetRecordCapacity(4U).CaptureFirstPrimaries(1U);
    run.SetObserver(observer);
    run.SetWorld(world);
    run.SetTimePicoSecond(0U, 6U, 1U);
    ASSERT_EQ(run.GetWorld(), world.get());
    ASSERT_NO_THROW(run.Initialize());
    auto const mesh_scene_bytes = [&]() -> std::size_t {
      return world->BuildAnalyticAuxiliaryBuffer(std::array{1U}).size();
    };
    auto const initialized_bytes = indexed ? mesh_scene_bytes() : 0U;
    auto const check_tree = [&](bool moved) -> void {
      if (!indexed) {
        return;
      }
      test::ExpectSiblingIDs(*world, 1U, {1U, 2U, 3U, 4U, 5U});
      EXPECT_EQ(mesh_scene_bytes(), initialized_bytes);
      auto const links = world->BuildOccurrenceRecords();
      ASSERT_EQ(links.size(), 5U);
      EXPECT_EQ(links.front().family, geometry::GGEMSOccurrenceFamily::Mesh);
      // The moved slab spans [14, 26] mm along Z, entirely above the old tree.
      if (moved) {
        EXPECT_GE(links.front().maximum_pm[2], 26 * k_mm);
      } else {
        EXPECT_LT(links.front().maximum_pm[2], 14 * k_mm);
      }
    };
    auto const observe = [&](std::uint32_t run_id, bool moved) {
      ASSERT_NO_THROW(run.Run());
      EXPECT_EQ(run.GetCurrentTimePicoSecond(), run_id + 1U);
      auto const records = observer->GetRecords();
      ASSERT_EQ(records.size(), 4U);
      unsigned terminal_count{};
      for (auto const &record : records) {
        EXPECT_EQ(record.run_id, run_id);
        if (record.status == particles::ToKernelParticleStatus(
                               particles::GGEMSParticleStatus::EscapedWorld)) {
          ASSERT_LT(record.source_index, 2U);
          auto const y = first_y + record.source_index * spacing_y;
          bool const misses = record.source_index == 0U && (with_mesh != moved);
          EXPECT_EQ(record.position_y_pm, y + (misses ? 4096 : 0));
          ++terminal_count;
        }
      }
      EXPECT_EQ(terminal_count, 2U);
    };
    auto const place = [&](std::int64_t z) {
      if (with_mesh) {
        mesh->SetComponentTranslation("leaf_0",
                                      geometry::MakePositionPM(0, 0, z));
      } else {
        box.SetPosition(geometry::MakePositionPM(1'000'000'000LL, first_y, z));
      }
    };
    // The moved mesh leaf enters a ray outside the imported BVH bounds.
    check_tree(false);
    observe(0U, false);
    place(20'000'000'000LL);
    observe(1U, false);
    ASSERT_NO_THROW(run.UpdateGeometry());
    check_tree(true);
    observe(2U, true);
    place(100'000'000'000LL);
    EXPECT_THROW(run.UpdateGeometry(), GGEMSRecoverable);
    observe(3U, true);
    place(0);
    ASSERT_NO_THROW(run.UpdateGeometry());
    check_tree(false);
    observe(4U, false);
    if (!with_mesh) {
      // The off-center ray lies inside the 6 mm Z half-size before rotation.
      // A quarter turn about X places the 2 mm Y half-size along Z.
      place(5'000'000'000LL);
      box.SetRotation(90_deg, 0_deg, 0_deg);
      ASSERT_NO_THROW(run.UpdateGeometry());
      observe(5U, true);
    }
    EXPECT_THROW(world->SetSize(64_mm, 160_mm, 100_mm), GGEMSRecoverable);
    EXPECT_EQ(world->GetVolumeCount(), indexed ? 5U : 2U);
  }
}

// At Y = 2^35 pm a 24 mm flight through a uniform grid advances Y by
// one FP32 spacing (4096 pm). The higher box splits that flight into
// three 8 mm moves, each rounding to zero Y displacement.
TEST_F(GGEMSNavigationDeviceTest, HybridRefreshPublishesBetweenRuns) {
  using geometry::GGEMSPriorityRecord;
  EXPECT_TRUE(std::is_standard_layout_v<GGEMSPriorityRecord>);
  EXPECT_TRUE(std::is_trivially_copyable_v<GGEMSPriorityRecord>);
  EXPECT_EQ(sizeof(GGEMSPriorityRecord), 16U);
  EXPECT_EQ(alignof(GGEMSPriorityRecord), 4U);
  EXPECT_EQ(offsetof(GGEMSPriorityRecord, target_id), 0U);
  EXPECT_EQ(offsetof(GGEMSPriorityRecord, list_offset), 4U);
  EXPECT_EQ(offsetof(GGEMSPriorityRecord, active_count), 8U);
  EXPECT_EQ(offsetof(GGEMSPriorityRecord, ancestor_scan_mask), 12U);

  SingleWorker const worker;
  constexpr std::int64_t y = 1LL << 35;
  constexpr std::int64_t mm = (1_mm).value;
  std::array<std::uint16_t, 4> const labels{10U, 10U, 10U, 10U};
  test::GGEMSVoxelizedTestFixture const files{
    {4U, 1U, 1U}, "6 12 12", labels, "10 10 Water\n"};

  for (bool retained : {false, true}) {
    SCOPED_TRACE(retained);
    auto world = std::make_shared<geometry::GGEMSWorld>(World());
    world->SetSize(32_mm, 160_mm, 100_mm);
    auto grid = files.Import();
    grid.SetPosition(geometry::MakePositionPM(0, y, 0));
    world->AttachLiveVolume(grid);
    GGEMSRun run;
    if (retained) {
      run.SetWorld(world);
    }
    auto box = Box({}, "Aluminum");
    auto const place = [&](std::int64_t z) -> void {
      box.SetPosition(geometry::MakePositionPM(0, y, z));
    };
    place(retained ? 20 * mm : 0);
    box.SetPriorityOver(grid);
    world->AttachLiveVolume(box);
    if (!retained) {
      run.SetWorld(world);
    }

    auto source = std::make_shared<sources::GGEMSSource>();
    source->SetAnalytic()
      .SetPrimaryCount(1U)
      .SetEmittedParticleType(particles::GGEMSParticleType::Aionino)
      .SetPositionPicoMeter(-14 * mm, y, 0)
      .SetDirection(1, 0x1p-23, 0);
    auto random = std::make_shared<random::GGEMSRandom>();
    random->SetEngine("philox").SetSeed(31U);
    run.SetRandom(random);
    run.AddSource(source);
    if (!retained) {
      ASSERT_NO_THROW(run.Initialize());
      ASSERT_NO_THROW(run.Run());
      EXPECT_TRUE(run.CaptureLastRun().observer_records.empty());
      continue;
    }

    auto observer = std::make_shared<observer::GGEMSTransportObserver>();
    observer->Enable().SetRecordCapacity(2U).CaptureFirstPrimaries(1U);
    run.SetObserver(observer);
    ASSERT_NO_THROW(run.Initialize());
    auto const bytes = world->BuildAnalyticAuxiliaryBuffer().size();
    // Two occurrences, two priority records, one box pose and one target.
    ASSERT_EQ(bytes, 188U);
    auto const check_layout = [&](bool overlap) -> void {
      auto const voxels = world->BuildVoxelizedVolumeRecords();
      ASSERT_EQ(voxels.size(), 1U);
      EXPECT_EQ(voxels.front().material_label_offset, 1ULL << 63U);
      auto const data = world->BuildAnalyticAuxiliaryBuffer();
      ASSERT_EQ(data.size(), bytes);
      constexpr auto offset =
        2U * sizeof(geometry::GGEMSAnalyticOccurrenceRecord);
      std::array<GGEMSPriorityRecord, 2> records{};
      ASSERT_GE(data.size(), offset + sizeof(records));
      std::memcpy(records.data(), std::span{data}.subspan(offset).data(),
                  sizeof(records));
      auto const &[grid_priority, box_priority] = records;
      EXPECT_EQ(grid_priority.target_id, 1U);
      EXPECT_EQ(grid_priority.active_count, 0U);
      EXPECT_EQ(grid_priority.ancestor_scan_mask, overlap ? 1U : 0U);
      ASSERT_EQ(box_priority.list_offset, bytes - sizeof(std::uint32_t));
      EXPECT_EQ(box_priority.active_count, overlap ? 1U : 0U);
      EXPECT_EQ(box_priority.ancestor_scan_mask, 0U);
      std::uint32_t target{};
      std::memcpy(&target, std::span{data}.last(sizeof(target)).data(),
                  sizeof(target));
      EXPECT_EQ(target, 1U);
    };
    auto const observe = [&](std::uint32_t id, bool overlap) -> void {
      ASSERT_NO_THROW(run.Run());
      auto const &records = observer->GetRecords();
      ASSERT_EQ(records.size(), 2U);
      auto const &terminal = records.back();
      EXPECT_EQ(terminal.run_id, id);
      EXPECT_EQ(terminal.status,
                particles::ToKernelParticleStatus(
                  particles::GGEMSParticleStatus::EscapedWorld));
      EXPECT_EQ(terminal.position_y_pm, y + (overlap ? 0 : 4096));
      EXPECT_LE(
        std::abs(static_cast<double>(terminal.position_x_pm) - (16 * k_mm)),
        8 * world->GetNavigationTolerancePM());
    };

    check_layout(false);
    observe(0U, false);
    auto const original = run.CaptureLastRun();
    place(0);
    observe(1U, false);
    ASSERT_NO_THROW(run.UpdateGeometry());
    check_layout(true);
    observe(2U, true);
    auto const overlapping = run.CaptureLastRun().geometry;
    ASSERT_TRUE(overlapping);
    ASSERT_EQ(overlapping->size(), 2U);
    EXPECT_DOUBLE_EQ(overlapping->back().pose.position_pm.back(), 0.0);
    ASSERT_TRUE(original.geometry);
    ASSERT_EQ(original.geometry->size(), 2U);
    EXPECT_DOUBLE_EQ(original.geometry->back().pose.position_pm[2], 20 * k_mm);
    place(60 * mm);
    EXPECT_THROW(run.UpdateGeometry(), GGEMSRecoverable);
    observe(3U, true);
    EXPECT_EQ(run.CaptureLastRun().geometry, overlapping);
    place(20 * mm);
    ASSERT_NO_THROW(run.UpdateGeometry());
    check_layout(false);
    observe(4U, false);
    EXPECT_THROW(world->AddVolume(Box({})), GGEMSRecoverable);
  }
}
