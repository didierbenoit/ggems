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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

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

// Distinguishes forbidden interior overlap from exact contact and positive
// gaps.
TEST(GGEMSAnalyticOccurrences,
     RejectsOverlappingInteriorsAndAdmitsFaceContact) {
  auto overlap = World();
  overlap.AddVolume(Box(0)).AddVolume(Box(7'000'000'000LL));
  EXPECT_THROW(overlap.Validate(), GGEMSRecoverable);
  auto touching = World();
  touching.AddVolume(Box(0)).AddVolume(Box(8'000'000'000LL));
  EXPECT_NO_THROW(touching.Validate());
  auto separated = World();
  separated.AddVolume(Box(0)).AddVolume(Box(9'000'000'000LL));
  EXPECT_NO_THROW(separated.Validate());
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
  EXPECT_EQ(children[0].sibling_bvh_offset, 0U);
  EXPECT_EQ(children[1].sibling_bvh_offset, 0U);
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
  EXPECT_TRUE(
    (std::is_same_v<decltype(GGEMSAnalyticBVHNode::count), std::int32_t>));
  EXPECT_EQ(sizeof(GGEMSPolyhedraRecord), 24U);
  EXPECT_EQ(offsetof(GGEMSPolyhedraRecord, profile_offset_bytes), 20U);
  EXPECT_EQ(sizeof(GGEMSAnalyticVolumeRecord), 84U);
}

/*!
 * \brief Checks packed median groups and leaf references for spheres ordered
 * along X, which require no auxiliary pose data.
 */
TEST(GGEMSAnalyticOccurrences, WideSiblingTreesPackTheExpectedMedianLeaves) {
  struct TreeCase {
    int spheres;
    std::vector<std::int32_t> counts;
  };
  std::vector<std::int32_t> four_by_four(21, 4);
  std::fill_n(four_by_four.begin(), 5, -4);
  std::array const cases{
    TreeCase{.spheres = 4, .counts = {}},
    TreeCase{.spheres = 5, .counts = {-2, 2, 3}},
    TreeCase{.spheres = 9, .counts = {-3, 4, 2, 3}},
    TreeCase{.spheres = 16, .counts = {-4, 4, 4, 4, 4}},
    TreeCase{.spheres = 17, .counts = {-4, 4, 4, 4, -2, 2, 3}},
    TreeCase{.spheres = 64, .counts = four_by_four},
  };
  for (auto const &[spheres, counts] : cases) {
    SCOPED_TRACE(spheres);
    auto world = World();
    GGEMSSphere sphere;
    sphere.SetRadius(250_um).SetMaterial(BuildBuiltInMaterial("Water"));
    for (int i = 0; i < spheres; ++i) {
      world.AddVolume(
        sphere.SetPosition(MakePositionPM((i - 32) * 2'000'000'000LL, 0, 0)));
    }
    ASSERT_NO_THROW(world.Validate());
    auto const descriptors = world.BuildOccurrenceRecords();
    auto const auxiliary = world.BuildAnalyticAuxiliaryBuffer();
    auto const root =
      descriptors.size() * sizeof(GGEMSAnalyticOccurrenceRecord);
    if (counts.empty()) {
      EXPECT_EQ(descriptors.front().sibling_bvh_offset, 0U);
      EXPECT_EQ(auxiliary.size(), root);
      continue;
    }
    EXPECT_EQ(descriptors.front().sibling_bvh_offset, root);
    auto const references =
      root + (counts.size() * sizeof(GGEMSAnalyticBVHNode));
    ASSERT_EQ(auxiliary.size(),
              references + (descriptors.size() * sizeof(std::uint32_t)));
    std::span const packed{auxiliary};
    std::size_t next_child = 1U;
    std::size_t next_id = 0U;
    for (std::size_t i = 0; i < counts.size(); ++i) {
      GGEMSAnalyticBVHNode node{};
      std::memcpy(&node, packed.subspan(root + (i * sizeof(node))).data(),
                  sizeof(node));
      ASSERT_EQ(node.count, counts.at(i));
      if (node.count < 0) {
        EXPECT_EQ(node.first_offset, root + (next_child * sizeof(node)));
        next_child += static_cast<std::size_t>(-node.count);
      } else {
        EXPECT_EQ(node.first_offset,
                  references + (next_id * sizeof(std::uint32_t)));
        EXPECT_EQ(node.minimum_pm.front(),
                  descriptors.at(next_id).minimum_pm.front());
        for (int j = 0; j < node.count; ++j) {
          std::uint32_t id{0U};
          std::memcpy(
            &id, packed.subspan(references + (next_id * sizeof(id))).data(),
            sizeof(id));
          ++next_id;
          EXPECT_EQ(id, next_id);
        }
        EXPECT_EQ(node.maximum_pm.front(),
                  descriptors.at(next_id - 1U).maximum_pm.front());
      }
    }
  }
}
