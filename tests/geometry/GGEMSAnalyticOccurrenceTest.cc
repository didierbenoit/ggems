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
 * \brief Checks occurrence identity, admission, and shared polygon profile
 * packing.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include <gtest/gtest.h>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/geometry/GGEMSAnalyticOccurrenceRecord.hh"
#include "GGEMS/geometry/GGEMSAnalyticVolumeRecord.hh"
#include "GGEMS/geometry/GGEMSBox.hh"
#include "GGEMS/geometry/GGEMSBoxPoseRecord.hh"
#include "GGEMS/geometry/GGEMSCons.hh"
#include "GGEMS/geometry/GGEMSEllipsoid.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/GGEMSPolyhedra.hh"
#include "GGEMS/geometry/GGEMSPolyhedraRecord.hh"
#include "GGEMS/geometry/GGEMSSphere.hh"
#include "GGEMS/geometry/GGEMSTrap.hh"
#include "GGEMS/geometry/GGEMSTrd.hh"
#include "GGEMS/geometry/GGEMSTubs.hh"
#include "GGEMS/geometry/GGEMSVolumeAuthoring.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/materials/builtins/GGEMSBuiltInMaterials.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"

namespace {
using namespace ggems::geometry;
using namespace ggems::units;
using ggems::core::GGEMSRecoverable;
using ggems::core::materials::builtins::BuildBuiltInMaterial;

auto World() -> GGEMSWorld {
  GGEMSWorld world;
  world.SetSize(200_mm, 200_mm, 200_mm)
    .SetMaterial(BuildBuiltInMaterial("Vacuum"));
  return world;
}

auto Box(std::int64_t x) -> GGEMSBox {
  GGEMSBox box;
  box.SetSize(8_mm, 10_mm, 12_mm)
    .SetPosition(MakePositionPM(x, 0, 0))
    .SetMaterial(BuildBuiltInMaterial("Water"));
  return box;
}

auto Polygon() -> GGEMSPolyhedra {
  GGEMSPolyhedra polygon;
  std::array const z{PositionCoordinate{-6'000'000'000LL},
                     PositionCoordinate{0},
                     PositionCoordinate{6'000'000'000LL}};
  std::array const inner{1_mm, 2_mm, 1_mm};
  std::array const outer{6_mm, 4_mm, 6_mm};
  polygon.SetSideCount(6)
    .SetStartAngle(0_deg)
    .SetZProfile(z, inner, outer)
    .SetMaterial(BuildBuiltInMaterial("Water"));
  return polygon;
}
} // namespace

TEST(GGEMSAnalyticOccurrences, WorldChecksSquareVerticesAndFaceContact) {
  GGEMSPolyhedra prism;
  std::array const z{PositionCoordinate{-1'000'000'000LL},
                     PositionCoordinate{1'000'000'000LL}};
  std::array const inner{0_mm, 0_mm};
  std::array const outer{4_mm, 4_mm};
  prism.SetSideCount(4U)
    .SetZProfile(z, inner, outer)
    .SetMaterial(BuildBuiltInMaterial("Water"));

  // The leading vertex adds 4 sqrt(2) cos(start) mm for these two angles.
  // At 45 degrees the entire leading face is exactly 4 mm from the center.
  prism.SetStartAngle(11.25_deg);
  prism.SetPosition(MakePositionPM(94'000'000'000LL, 0, 0));
  EXPECT_NO_THROW(World().AddVolume(prism).Validate());
  prism.SetPosition(MakePositionPM(95'000'000'000LL, 0, 0));
  EXPECT_THROW(World().AddVolume(prism).Validate(), GGEMSRecoverable);

  prism.SetStartAngle(45_deg);
  prism.SetPosition(MakePositionPM(96'000'000'000LL, 0, 0));
  EXPECT_NO_THROW(World().AddVolume(prism).Validate());
  prism.SetPosition(MakePositionPM(97'000'000'000LL, 0, 0));
  EXPECT_THROW(World().AddVolume(prism).Validate(), GGEMSRecoverable);
}

TEST(GGEMSAnalyticOccurrences, WorldChecksBothSignedConeCaps) {
  GGEMSCons cone;
  cone.SetLength(8_mm)
    .SetRotation(0_deg, 30_deg, 10_deg)
    .SetMaterial(BuildBuiltInMaterial("Water"));

  // With u = sin(30 deg) cos(10 deg), each rim spans
  // z*u +/- r*sqrt(1-u*u) along X. Only the wider rim can escape.
  for (auto const sign : {-1, 1}) {
    SCOPED_TRACE(sign);
    auto const near = sign > 0 ? 8_mm : 2_mm;
    auto const far = sign > 0 ? 2_mm : 8_mm;
    cone.SetPosition(MakePositionPM(sign * 91'150'000'000LL, 0, 0))
      .SetNegativeZRadii(0_mm, far)
      .SetPositiveZRadii(0_mm, near);
    EXPECT_THROW(World().AddVolume(cone).Validate(), GGEMSRecoverable);
    cone.SetNegativeZRadii(0_mm, near).SetPositiveZRadii(0_mm, far);
    EXPECT_NO_THROW(World().AddVolume(cone).Validate());
  }
}

TEST(GGEMSAnalyticOccurrences,
     WorldChecksInteriorTriangleOnBothTransverseAxes) {
  // At plane 11 the triangle has local X coordinates 8, -4 and -4 mm.
  // All other planes reach only +4 mm. Rotate local X onto World Y or Z.
  std::array<PositionCoordinate, 24U> z{};
  std::array<Length, 24U> inner{};
  std::array<Length, 24U> outer{};
  for (std::size_t plane = 0U; plane < z.size(); ++plane) {
    z[plane] =
      PositionCoordinate{static_cast<std::int64_t>(plane) * 1'000'000'000LL};
    outer[plane] = plane == 11U ? 4_mm : 2_mm;
  }
  GGEMSPolyhedra prism;
  prism.SetSideCount(3U)
    .SetStartAngle(0_deg)
    .SetZProfile(z, inner, outer)
    .SetMaterial(BuildBuiltInMaterial("Water"));

  for (bool const along_y : {true, false}) {
    SCOPED_TRACE(along_y);
    prism.SetRotation(0_deg, along_y ? 0_deg : -90_deg,
                      along_y ? 90_deg : 0_deg);
    auto const place = [&](std::int64_t offset) -> void {
      prism.SetPosition(
        MakePositionPM(0, along_y ? offset : 0, along_y ? 0 : offset));
    };
    place(-95'000'000'000LL);
    EXPECT_NO_THROW(World().AddVolume(prism).Validate());
    place(-97'000'000'000LL);
    EXPECT_THROW(World().AddVolume(prism).Validate(), GGEMSRecoverable);
    place(95'000'000'000LL);
    EXPECT_THROW(World().AddVolume(prism).Validate(), GGEMSRecoverable);
  }
}

// Independent placements remain distinct even at contact or penetration.
TEST(GGEMSAnalyticOccurrences, AdmitsIndependentOverlapContactAndGap) {
  for (auto const x : {7'000'000'000LL, 8'000'000'000LL, 9'000'000'000LL}) {
    SCOPED_TRACE(x);
    auto world = World();
    auto cube = Box(0);
    cube.SetSize(8_mm, 8_mm, 8_mm);
    world.AddVolume(cube);
    cube.SetPosition(MakePositionPM(x, 0, 0));
    world.AddVolume(cube);
    ASSERT_NO_THROW(world.Validate());
    EXPECT_EQ(world.GetVolumeCount(), 2U);
    EXPECT_FALSE(world.HasPriorities());
  }
}

TEST(GGEMSAnalyticOccurrences, OnlyRepeatedSpherePenetrationBlocksAdmission) {
  GGEMSSphere sphere;
  sphere.SetRadius(4_mm).SetMaterial(BuildBuiltInMaterial("Water"));
  auto independent = World();
  independent.AddVolume(sphere);
  sphere.SetPosition(MakePositionPM(7'000'000'000LL, 0, 0));
  independent.AddVolume(sphere);
  EXPECT_NO_THROW(independent.Validate());

  auto repeated = World();
  EXPECT_THROW(repeated.LinearRepeater(sphere, 2U, 7_mm, GGEMSRepeatAxis::X),
               GGEMSRecoverable);
  EXPECT_EQ(repeated.GetVolumeCount(), 0U);
  EXPECT_NO_THROW(
    repeated.LinearRepeater(sphere, 2U, 8_mm, GGEMSRepeatAxis::X));
}

TEST(GGEMSAnalyticOccurrences, PriorityOrdersOnlyComparableOverlaps) {
  auto patient = Box(0);
  auto tumor = Box(30'000'000'000LL);
  auto implant = Box(7'000'000'000LL);
  EXPECT_THROW(patient.SetPriorityOver(patient), GGEMSRecoverable);
  auto world = World();
  world.AddVolume(patient);
  EXPECT_EQ(&tumor.SetPriorityOver(patient), &tumor);
  world.AddVolume(tumor);
  // Only the two endpoints of the chain intersect.
  implant.SetPriorityOver(tumor).SetPriorityOver(tumor);
  world.AddVolume(implant);
  ASSERT_NO_THROW(world.Validate());
  EXPECT_TRUE(world.HasPriorityOver(3U, 1U));
  EXPECT_FALSE(world.HasPriorityOver(1U, 3U));

  auto peer = Box(6'000'000'000LL);
  peer.SetPriorityOver(patient);
  ASSERT_NO_THROW(world.AttachVolume(peer));
  ASSERT_EQ(world.GetVolumeCount(), 4U);
  EXPECT_TRUE(world.HasPriorityOver(4U, 1U));
  EXPECT_FALSE(world.HasPriorityOver(4U, 3U));
  EXPECT_FALSE(world.HasPriorityOver(3U, 4U));

  auto ordered = World();
  ordered.AddVolume(patient).AddVolume(tumor).AddVolume(implant);
  peer.SetPriorityOver(implant);
  ASSERT_NO_THROW(ordered.AttachVolume(peer));
  EXPECT_TRUE(ordered.HasPriorityOver(4U, 2U));
  EXPECT_FALSE(world.HasPriorityOver(4U, 2U));
}

TEST(GGEMSAnalyticOccurrences, PrioritySurvivesMotionAndWorldCopies) {
  auto patient = Box(0);
  auto implant = Box(20'000'000'000LL);
  auto world = World();
  world.AttachLiveVolume(patient);
  implant.SetPriorityOver(patient);
  world.AttachLiveVolume(implant);
  world.FreezeStructure();
  EXPECT_TRUE(world.HasPriorityOver(2U, 1U));
  EXPECT_THROW(implant.SetPriorityOver(patient), GGEMSRecoverable);
  EXPECT_THROW(world.AddVolume(Box(60'000'000'000LL)), GGEMSRecoverable);
  implant.SetPosition(MakePositionPM(7'000'000'000LL, 0, 0));
  ASSERT_NO_THROW(world.Validate());
  auto const snapshot = world;
  implant.SetPosition(MakePositionPM(99'000'000'000LL, 0, 0));
  EXPECT_THROW(world.Validate(), GGEMSRecoverable);
  ASSERT_NO_THROW(snapshot.Validate());
  EXPECT_TRUE(snapshot.HasPriorityOver(2U, 1U));
}

// Preserves each occurrence's authored pose and material after caller mutation.
TEST(GGEMSAnalyticOccurrences, CopiesOccurrencePoseAndMaterialIndependently) {
  auto world = World();
  auto shape = Box(-20'000'000'000LL);
  world.AddVolume(shape);
  shape.SetPosition(MakePositionPM(20'000'000'000LL, 0, 0))
    .SetRotation(0_deg, 0_deg, 30_deg)
    .SetMaterial(BuildBuiltInMaterial("Aluminum"));
  world.AddVolume(shape);
  shape.SetSize(2_mm, 2_mm, 2_mm).SetMaterial(BuildBuiltInMaterial("Vacuum"));
  auto const copy = world;
  ASSERT_NO_THROW(copy.Validate());
  ASSERT_EQ(copy.GetVolumeCount(), 2U);
  EXPECT_EQ(copy.GetVolumeMaterial(0)->GetName(), "Water");
  EXPECT_EQ(copy.GetVolumeMaterial(1)->GetName(), "Aluminum");
  std::array<std::uint32_t, 2> const ids{7U, 11U};
  auto const records = copy.BuildAnalyticDeviceRecords(ids);
  ASSERT_EQ(records.size(), 2U);
  EXPECT_EQ(records[0].parameters.box.volume_id, 1U);
  EXPECT_EQ(records[1].parameters.box.volume_id, 2U);
  EXPECT_EQ(records[0].parameters.box.material_id, 7U);
  EXPECT_EQ(records[1].parameters.box.material_id, 11U);
  EXPECT_FLOAT_EQ(records[0].parameters.box.half_extent_x_pm, 4e9F);
  EXPECT_FLOAT_EQ(records[1].parameters.box.half_extent_x_pm, 4e9F);
  EXPECT_FLOAT_EQ(copy.BuildBoxPoseRecord(0)->center_x_pm, -20e9F);
  EXPECT_FLOAT_EQ(copy.BuildBoxPoseRecord(1)->center_x_pm, 20e9F);
  EXPECT_EQ(copy.BuildRecord().occurrence_count, 2U);
  EXPECT_GE(copy.BuildRecord().max_boundary_events, 5U);
}

// Checks uploaded profile coefficients without requiring a particular
// deduplication layout.
TEST(GGEMSAnalyticOccurrences,
     SharedPolygonProfileRetainsIndependentPosesAndMaterials) {
  auto world = World();
  auto polygon = Polygon();
  polygon.SetPosition(MakePositionPM(-20'000'000'000LL, 0, 0));
  world.AddVolume(polygon);
  polygon.SetPosition(MakePositionPM(20'000'000'000LL, 0, 0))
    .SetRotation(0_deg, 0_deg, 30_deg)
    .SetMaterial(BuildBuiltInMaterial("Aluminum"));
  world.AddVolume(polygon);
  ASSERT_NO_THROW(world.Validate());
  std::array<std::uint32_t, 2> const ids{7U, 11U};
  auto const records = world.BuildAnalyticDeviceRecords(ids);
  auto const occurrences = world.BuildOccurrenceRecords();
  auto const auxiliary = world.BuildAnalyticAuxiliaryBuffer();
  ASSERT_EQ(records.size(), 2U);
  ASSERT_EQ(occurrences.size(), 2U);
  EXPECT_EQ(occurrences[0].record_index, 0U);
  EXPECT_EQ(occurrences[1].record_index, 1U);
  EXPECT_NE(occurrences[0].auxiliary_offset, occurrences[1].auxiliary_offset);
  for (std::size_t index = 0; index < occurrences.size(); ++index) {
    auto const &profile = records[index].parameters.polyhedra;
    auto const profile_offset =
      occurrences[index].auxiliary_offset + profile.profile_offset_bytes;
    EXPECT_EQ(profile.side_count, 6U);
    EXPECT_EQ(profile.section_count, 2U);
    ASSERT_LE(profile_offset + (6U * sizeof(GGEMSPolyhedraSideRecord)) +
                (2U * sizeof(GGEMSPolyhedraSectionRecord)),
              auxiliary.size());

    std::array<GGEMSPolyhedraSectionRecord, 2> sections;
    std::memcpy(sections.data(),
                auxiliary.data() + profile_offset +
                  (6U * sizeof(GGEMSPolyhedraSideRecord)),
                sizeof(sections));
    EXPECT_FLOAT_EQ(sections[0].z_lower_pm, -6e9F);
    EXPECT_FLOAT_EQ(sections[0].z_upper_pm, 0.0F);
    EXPECT_FLOAT_EQ(sections[1].z_lower_pm, 0.0F);
    EXPECT_FLOAT_EQ(sections[1].z_upper_pm, 6e9F);
    EXPECT_FLOAT_EQ(sections[0].outer_radius_pm, 6e9F);
    EXPECT_FLOAT_EQ(sections[1].outer_radius_pm, 4e9F);
    EXPECT_FLOAT_EQ(sections[0].inner_radius_pm, 1e9F);
    EXPECT_FLOAT_EQ(sections[1].inner_radius_pm, 2e9F);

    GGEMSAnalyticOccurrenceRecord uploaded;
    std::memcpy(&uploaded, auxiliary.data() + (index * sizeof(uploaded)),
                sizeof(uploaded));
    EXPECT_EQ(uploaded.record_index, occurrences[index].record_index);
    EXPECT_EQ(uploaded.auxiliary_offset, occurrences[index].auxiliary_offset);
    ASSERT_LE(occurrences[index].auxiliary_offset + sizeof(GGEMSBoxPoseRecord),
              auxiliary.size());
    GGEMSBoxPoseRecord pose;
    std::memcpy(&pose, auxiliary.data() + occurrences[index].auxiliary_offset,
                sizeof(pose));
    EXPECT_FLOAT_EQ(pose.center_x_pm, index == 0 ? -20e9F : 20e9F);
    EXPECT_EQ(records[index].parameters.polyhedra.volume_id, index + 1U);
    EXPECT_EQ(records[index].parameters.polyhedra.material_id, ids[index]);
  }
}

// A quarter turn maps local X to World Y and local Y to negative World X.
TEST(GGEMSAnalyticOccurrences,
     UploadedBoundsEnclosePosedOuterSurfacesAndBands) {
  using Point = std::array<double, 3>;
  auto const check = [](auto shape, Point local_low, Point local_high) -> void {
    auto world = World();
    shape.SetMaterial(BuildBuiltInMaterial("Water"))
      .SetPosition(
        MakePositionPM(17'000'000'000LL, -23'000'000'000LL, 31'000'000'000LL))
      .SetRotation(0_deg, 0_deg, 90_deg);
    world.AddVolume(shape).AddVolume(Box(-60'000'000'000LL));
    ASSERT_NO_THROW(world.Validate());
    auto const auxiliary = world.BuildAnalyticAuxiliaryBuffer();
    GGEMSAnalyticOccurrenceRecord packed;
    std::memcpy(&packed, auxiliary.data(), sizeof(packed));
    auto const band = world.GetVolumeNavigationTolerancePM(0);
    Point const low{
      17.0 - local_high[1],
      -23.0 + local_low[0],
      31.0 + local_low[2],
    };
    Point const high{
      17.0 - local_low[1],
      -23.0 + local_high[0],
      31.0 + local_high[2],
    };
    for (std::size_t axis = 0; axis < 3; ++axis) {
      EXPECT_TRUE(std::isfinite(packed.minimum_pm[axis]));
      EXPECT_TRUE(std::isfinite(packed.maximum_pm[axis]));
      EXPECT_LE(packed.minimum_pm[axis], (low[axis] * 1.0e9) - band);
      EXPECT_GE(packed.maximum_pm[axis], (high[axis] * 1.0e9) + band);
    }
    // A one-sided taper makes the World Y midrange differ from the pose.
    if (local_low[0] != -local_high[0]) {
      EXPECT_GT(packed.maximum_pm[1] + packed.minimum_pm[1], -45.0e9F);
    }
  };

  check(Box(0), {-4, -5, -6}, {4, 5, 6});
  check(GGEMSSphere{}.SetRadius(5_mm), {-5, -5, -5}, {5, 5, 5});
  check(GGEMSTubs{}.SetRadii(5_mm, 2_mm).SetLength(8_mm), {-5, -5, -4},
        {5, 5, 4});
  check(GGEMSCons{}
          .SetNegativeZRadii(1_mm, 3_mm)
          .SetPositiveZRadii(2_mm, 6_mm)
          .SetLength(8_mm),
        {-6, -6, -4}, {6, 6, 4});
  check(Polygon(), {-6, -6, -6}, {6, 6, 6});
  check(GGEMSEllipsoid{}.SetSemiAxes(3_mm, 5_mm, 7_mm), {-3, -5, -7},
        {3, 5, 7});
  check(GGEMSTrd{}
          .SetNegativeZFace(2_mm, 8_mm)
          .SetPositiveZFace(8_mm, 4_mm)
          .SetLength(6_mm),
        {-4, -4, -3}, {4, 4, 3});
  check(GGEMSTrap{}
          .SetNegativeZFace(4_mm, 2_mm, 2_mm)
          .SetPositiveZFace(4_mm, 8_mm, 8_mm)
          .SetLength(8_mm)
          .SetInclination(MakeRadians(std::atan(0.5)), 0_deg),
        {-3, -2, -4}, {6, 2, 4});
}

TEST(GGEMSAnalyticOccurrences, RepeatedChildBoundsUseTheComposedParentPose) {
  auto world = World();
  auto mother = Box(20'000'000'000LL);
  mother.SetSize(48_mm, 48_mm, 48_mm).SetRotation(0_deg, 0_deg, 90_deg);
  mother.LinearRepeater(Box(0), 2U, 16_mm, GGEMSRepeatAxis::X);
  world.AttachVolume(mother);
  auto const children = world.BuildOccurrenceRecords();
  ASSERT_EQ(children.size(), 3U);
  EXPECT_EQ(
    world.BuildAnalyticAuxiliaryBuffer().size(),
    3U * (sizeof(GGEMSAnalyticOccurrenceRecord) + sizeof(GGEMSBoxPoseRecord)));
  for (std::size_t i = 1; i < children.size(); ++i) {
    auto const center_y = i == 1U ? -8e9F : 8e9F;
    EXPECT_LT(children[i].minimum_pm[0], 15e9F);
    EXPECT_GT(children[i].maximum_pm[0], 25e9F);
    EXPECT_LT(children[i].minimum_pm[1], center_y - 4e9F);
    EXPECT_GT(children[i].maximum_pm[1], center_y + 4e9F);
  }
  EXPECT_LT(children[1].maximum_pm[1], children[2].minimum_pm[1]);
}

// Protects the scalar record strides and offsets consumed by OpenCL kernels.
TEST(GGEMSAnalyticOccurrences, SharedRecordsRetainCompactScalarLayout) {
  EXPECT_TRUE(std::is_standard_layout_v<GGEMSAnalyticOccurrenceRecord>);
  EXPECT_TRUE(std::is_trivially_copyable_v<GGEMSAnalyticOccurrenceRecord>);
  EXPECT_EQ(sizeof(GGEMSAnalyticOccurrenceRecord), 52U);
  EXPECT_EQ(alignof(GGEMSAnalyticOccurrenceRecord), 4U);
  EXPECT_EQ(offsetof(GGEMSAnalyticOccurrenceRecord, record_index), 0U);
  EXPECT_EQ(offsetof(GGEMSAnalyticOccurrenceRecord, auxiliary_offset), 4U);
  EXPECT_EQ(offsetof(GGEMSAnalyticOccurrenceRecord, family), 20U);
  EXPECT_EQ(offsetof(GGEMSAnalyticOccurrenceRecord, minimum_pm), 24U);
  EXPECT_EQ(offsetof(GGEMSAnalyticOccurrenceRecord, maximum_pm), 36U);
  EXPECT_EQ(offsetof(GGEMSAnalyticOccurrenceRecord, sibling_bvh_offset), 48U);

  EXPECT_TRUE(std::is_standard_layout_v<GGEMSAnalyticBVHNode>);
  EXPECT_TRUE(std::is_trivially_copyable_v<GGEMSAnalyticBVHNode>);
  EXPECT_EQ(sizeof(GGEMSAnalyticBVHNode), 32U);
  EXPECT_EQ(alignof(GGEMSAnalyticBVHNode), 4U);
  EXPECT_EQ(offsetof(GGEMSAnalyticBVHNode, minimum_pm), 0U);
  EXPECT_EQ(offsetof(GGEMSAnalyticBVHNode, first_offset), 12U);
  EXPECT_EQ(offsetof(GGEMSAnalyticBVHNode, maximum_pm), 16U);
  EXPECT_EQ(offsetof(GGEMSAnalyticBVHNode, count), 28U);

  EXPECT_EQ(sizeof(GGEMSPolyhedraRecord), 24U);
  EXPECT_EQ(offsetof(GGEMSPolyhedraRecord, profile_offset_bytes), 20U);
  EXPECT_EQ(sizeof(GGEMSAnalyticVolumeRecord), 84U);
}
