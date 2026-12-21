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
 * \brief Checks detached recipes, repeaters, and copied geometry attachments.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "GGEMSVoxelizedTestFixture.hh"

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/GGEMSRun.hh"
#include "GGEMS/geometry/GGEMSAnalyticOccurrenceRecord.hh"
#include "GGEMS/geometry/GGEMSAnalyticVolumeRecord.hh"
#include "GGEMS/geometry/GGEMSBox.hh"
#include "GGEMS/geometry/GGEMSBoxRecord.hh"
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
#include "GGEMS/geometry/GGEMSVoxelizedVolume.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/geometry/GGEMSWorldRecord.hh"
#include "GGEMS/geometry/detail/GGEMSVolumeRecipe.hh"
#include "GGEMS/materials/GGEMSMaterial.hh"
#include "GGEMS/materials/builtins/GGEMSBuiltInMaterials.hh"
#include "GGEMS/render/GGEMSColorNames.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"
#include "detail/GGEMSGeometryAttachments.hh"

namespace {
using namespace ggems::geometry;
using namespace ggems::units;
using ggems::core::GGEMSRecoverable;
using ggems::core::materials::builtins::BuildBuiltInMaterial;
using ggems::python::detail::GGEMSGeometryAttachments;

auto MakeWorld(std::string name = {}) -> std::shared_ptr<GGEMSWorld> {
  auto world = std::make_shared<GGEMSWorld>(std::move(name));
  world->SetSize(200_mm, 200_mm, 200_mm)
    .SetMaterial(BuildBuiltInMaterial("Vacuum"));
  return world;
}

template <typename Shape>
auto MakeShape(Length half, std::string name = {}) -> std::shared_ptr<Shape> {
  auto shape = std::make_shared<Shape>(std::move(name));
  Length const full{2U * half.value};
  if constexpr (std::is_same_v<Shape, GGEMSBox>) {
    shape->SetSize(full, full, full);
  } else if constexpr (std::is_same_v<Shape, GGEMSSphere>) {
    shape->SetRadius(half);
  } else if constexpr (std::is_same_v<Shape, GGEMSTubs>) {
    shape->SetRadii(half).SetLength(full);
  } else if constexpr (std::is_same_v<Shape, GGEMSEllipsoid>) {
    shape->SetSemiAxes(half, half, half);
  } else if constexpr (std::is_same_v<Shape, GGEMSTrd>) {
    shape->SetNegativeZFace(full, full)
      .SetPositiveZFace(full, full)
      .SetLength(full);
  } else if constexpr (std::is_same_v<Shape, GGEMSTrap>) {
    shape->SetNegativeZFace(full, full, full, 0_deg)
      .SetPositiveZFace(full, full, full, 0_deg)
      .SetLength(full);
  } else if constexpr (std::is_same_v<Shape, GGEMSCons>) {
    shape->SetNegativeZRadii(0_pm, half)
      .SetPositiveZRadii(0_pm, half)
      .SetLength(full);
  } else if constexpr (std::is_same_v<Shape, GGEMSPolyhedra>) {
    auto const extent = static_cast<std::int64_t>(half.value);
    std::array const z{
      PositionCoordinate{-extent},
      PositionCoordinate{0},
      PositionCoordinate{extent},
    };
    std::array const inner{0_pm, 0_pm, 0_pm};
    std::array const outer{half, half, half};
    shape->SetSideCount(6U).SetStartAngle(15_deg).SetZProfile(z, inner, outer);
  }
  shape->SetMaterial(BuildBuiltInMaterial("Water"));
  return shape;
}

auto ExpectSameCompilation(GGEMSWorld const &actual, GGEMSWorld const &expected)
  -> void {
  ASSERT_NO_THROW(actual.Validate());
  ASSERT_NO_THROW(expected.Validate());
  ASSERT_EQ(actual.GetVolumeCount(), expected.GetVolumeCount());
  auto const actual_world = actual.BuildRecord();
  auto const expected_world = expected.BuildRecord();
  EXPECT_EQ(actual_world.half_extent_x_pm, expected_world.half_extent_x_pm);
  EXPECT_EQ(actual_world.half_extent_y_pm, expected_world.half_extent_y_pm);
  EXPECT_EQ(actual_world.half_extent_z_pm, expected_world.half_extent_z_pm);
  EXPECT_EQ(actual_world.tolerance_pm, expected_world.tolerance_pm);
  EXPECT_EQ(actual_world.occurrence_count, expected_world.occurrence_count);
  EXPECT_EQ(actual_world.max_boundary_events,
            expected_world.max_boundary_events);
  EXPECT_EQ(actual_world.hierarchy_depth, expected_world.hierarchy_depth);
  EXPECT_EQ(actual.BuildAnalyticAuxiliaryBuffer(),
            expected.BuildAnalyticAuxiliaryBuffer());

  std::vector<std::uint32_t> material_ids(actual.GetVolumeCount());
  for (std::size_t index = 0U; index < material_ids.size(); ++index) {
    material_ids[index] = static_cast<std::uint32_t>(index) + 5U;
    EXPECT_EQ(actual.GetVolumeMaterial(index)->GetName(),
              expected.GetVolumeMaterial(index)->GetName());
  }
  auto const actual_records = actual.BuildAnalyticDeviceRecords(material_ids);
  auto const expected_records =
    expected.BuildAnalyticDeviceRecords(material_ids);
  ASSERT_EQ(actual_records.size(), expected_records.size());
  // Compare initialized active payloads, excluding unused union storage.
  std::array const payload_sizes{
    sizeof(GGEMSBoxRecord),       sizeof(GGEMSBoxRecord),
    sizeof(GGEMSTubsRecord),      sizeof(GGEMSSphereRecord),
    sizeof(GGEMSEllipsoidRecord), sizeof(GGEMSPlanarRecord),
    sizeof(GGEMSPlanarRecord),    sizeof(GGEMSConsRecord),
    sizeof(GGEMSPolyhedraRecord),
  };
  for (std::size_t index = 0U; index < actual_records.size(); ++index) {
    SCOPED_TRACE(index);
    auto const &record = actual_records[index];
    auto const &reference = expected_records[index];
    ASSERT_EQ(record.kind, reference.kind);
    EXPECT_EQ(std::memcmp(&record.parameters, &reference.parameters,
                          payload_sizes[static_cast<std::size_t>(record.kind)]),
              0);
  }
}

template <typename Mother, typename Child> auto CheckFamilyPair() -> void {
  GGEMSGeometryAttachments attachments;
  auto world = MakeWorld();
  auto mother = MakeShape<Mother>(20_mm);
  auto child = MakeShape<Child>(4_mm);
  mother
    ->SetPosition(
      MakePositionPM(10'000'000'000LL, -5'000'000'000LL, 3'000'000'000LL))
    .SetRotation(0_deg, 0_deg, 30_deg);
  child->SetPosition(MakePositionPM(2'000'000'000LL, 1'000'000'000LL, 0))
    .SetRotation(15_deg, 0_deg, -20_deg)
    .SetMaterial(BuildBuiltInMaterial("Aluminum"));
  auto expected = *world;
  expected.AddVolume(*mother).AddVolume(*child, 1U);
  attachments.AddVolume(world, mother);
  attachments.AddVolume(mother, child);
  ExpectSameCompilation(*world, expected);
}
} // namespace

// Checks shape dispatch and occurrence indexing for all supported solid
// families.
TEST(GGEMSGeometryAttachments, AllFamiliesPreserveIndexedCompilation) {
  CheckFamilyPair<GGEMSBox, GGEMSSphere>();
  CheckFamilyPair<GGEMSSphere, GGEMSTubs>();
  CheckFamilyPair<GGEMSTubs, GGEMSEllipsoid>();
  CheckFamilyPair<GGEMSEllipsoid, GGEMSTrd>();
  CheckFamilyPair<GGEMSTrd, GGEMSTrap>();
  CheckFamilyPair<GGEMSTrap, GGEMSCons>();
  CheckFamilyPair<GGEMSCons, GGEMSPolyhedra>();
  CheckFamilyPair<GGEMSPolyhedra, GGEMSBox>();
}

TEST(GGEMSGeometryAttachments,
     NamedConstructionPreservesAllAnalyticalCompilations) {
  auto const check = []<class Shape> -> void {
    Shape unnamed = {};
    EXPECT_TRUE(unnamed.GetName().empty());
    std::string name{"Same display label"};
    auto source = MakeShape<Shape>(1_mm, name);
    // Keep an independent value before replacing the authoring source.
    auto const copy = *source;
    name = "Caller changed its string";
    *source = Shape{"Replacement authoring value"};
    EXPECT_EQ(copy.GetName(), "Same display label");

    auto named_world = MakeWorld("PET / XCAT");
    auto plain_world = MakeWorld();
    named_world->AddVolume(copy);
    plain_world->AddVolume(*MakeShape<Shape>(1_mm));
    ExpectSameCompilation(*named_world, *plain_world);
    EXPECT_EQ(named_world->GetName(), "PET / XCAT");
    EXPECT_TRUE(plain_world->GetName().empty());
    EXPECT_EQ(std::get<Shape>(named_world->GetVolume(0U)).GetName(),
              "Same display label");
    EXPECT_EQ(named_world->GetAuthoredGroupId(0U), 1U);
  };
  check.operator()<GGEMSBox>();
  check.operator()<GGEMSSphere>();
  check.operator()<GGEMSTubs>();
  check.operator()<GGEMSCons>();
  check.operator()<GGEMSPolyhedra>();
  check.operator()<GGEMSEllipsoid>();
  check.operator()<GGEMSTrd>();
  check.operator()<GGEMSTrap>();
  GGEMSWorld unnamed = {};
  EXPECT_TRUE(unnamed.GetName().empty());
}

// Single captured children retain exact authored membership through repeated
// mothers; matching labels never join independently captured definitions.
TEST(GGEMSGeometryAttachments,
     NamedRecipesKeepIndependentGroupsAcrossRepeatedMothers) {
  auto first = MakeShape<GGEMSBox>(500_um, "Crystal");
  first->SetPosition(MakePositionPM(-2'000'000'000LL, 0, 0));
  auto second = MakeShape<GGEMSBox>(500_um, "Crystal");
  second->SetPosition(MakePositionPM(2'000'000'000LL, 0, 0));
  auto block = MakeShape<GGEMSBox>(4_mm, "Block");
  block->AddVolume(*first).AddVolume(*second);
  auto module = MakeShape<GGEMSBox>(12_mm, "Module");
  module->LinearRepeater(*block, 2U, 12_mm, GGEMSRepeatAxis::X);
  auto gantry = MakeShape<GGEMSBox>(40_mm, "PET");
  gantry->LinearRepeater(*module, 2U, 30_mm, GGEMSRepeatAxis::X);
  auto world = MakeWorld("PET / XCAT");
  world->AddVolume(*gantry);
  auto unrelated = MakeShape<GGEMSBox>(1_mm, "Block");
  unrelated->SetPosition(MakePositionPM(80'000'000'000LL, 0, 0));
  world->AddVolume(*unrelated);

  *first = GGEMSBox{"Edited Crystal"};
  *block = GGEMSBox{"Edited Block"};
  *gantry = GGEMSBox{"Edited PET"};
  auto const snapshot = *world;
  world.reset();
  EXPECT_EQ(snapshot.GetName(), "PET / XCAT");
  std::array<std::uint32_t, 16> const groups{
    1U, 2U, 3U, 4U, 5U, 3U, 4U, 5U, 2U, 3U, 4U, 5U, 3U, 4U, 5U, 16U,
  };
  std::array<std::string_view, 16> const names{
    "PET",     "Module",  "Block",   "Crystal", "Crystal", "Block",
    "Crystal", "Crystal", "Module",  "Block",   "Crystal", "Crystal",
    "Block",   "Crystal", "Crystal", "Block",
  };
  ASSERT_EQ(snapshot.GetVolumeCount(), groups.size());
  for (std::size_t index = 0U; index < groups.size(); ++index) {
    EXPECT_EQ(snapshot.GetAuthoredGroupId(index), groups[index]);
    EXPECT_EQ(snapshot.GetBoxes(index).front().GetName(), names[index]);
  }
  EXPECT_EQ(snapshot.GetRepeaterRecipeId(3U), 0U);
  EXPECT_EQ(snapshot.GetRepeaterRecipeId(4U), 0U);
  EXPECT_NE(snapshot.GetAuthoredGroupId(3U), snapshot.GetAuthoredGroupId(4U));
  EXPECT_NE(snapshot.GetAuthoredGroupId(2U), snapshot.GetAuthoredGroupId(15U));
}

// Preserves nested snapshots when the caller later mutates an attached solid.
TEST(GGEMSGeometryAttachments,
     FourLevelsRetainCapturedShapesAndShareExplicitPoses) {
  GGEMSGeometryAttachments attachments;
  auto world = MakeWorld();
  auto mother = MakeShape<GGEMSBox>(20_mm);
  auto daughter = MakeShape<GGEMSSphere>(8_mm);
  auto grandchild = MakeShape<GGEMSBox>(2_mm);
  auto leaf = MakeShape<GGEMSBox>(1_mm);
  leaf->SetPosition(MakePositionPM(500'000'000LL, 0, 0))
    .SetMaterial(BuildBuiltInMaterial("Aluminum"))
    .SetColor(ggems::render::BLUE_Pure);
  attachments.AddVolume(world, mother);
  GGEMSWorld const before_daughters = *world;
  attachments.AddVolume(mother, daughter);
  attachments.AddVolume(daughter, grandchild);
  attachments.AddVolume(grandchild, leaf);
  GGEMSWorld const copied_world = *world;
  ggems::core::GGEMSRun run;
  ASSERT_NO_THROW(run.SetWorld(world));

  mother->SetSize(2_mm, 2_mm, 2_mm)
    .SetPosition(MakePositionPM(10'000'000'000LL, 0, 0))
    .SetRotation(0_deg, 0_deg, 45_deg)
    .SetMaterial(BuildBuiltInMaterial("Aluminum"));
  daughter->SetRadius(1_mm).SetMaterial(BuildBuiltInMaterial("Vacuum"));
  grandchild->SetSize(2_mm, 2_mm, 2_mm);
  leaf->SetSize(4_mm, 4_mm, 4_mm)
    .SetPosition(MakePositionPM(250'000'000LL, 0, 0))
    .SetMaterial(BuildBuiltInMaterial("Vacuum"))
    .SetColor(ggems::render::RED_Pure);
  EXPECT_EQ(world->GetBoxes(3U).front().GetPositionPM().x, 250'000'000LL);
  EXPECT_EQ(before_daughters.GetVolumeCount(), 1U);
  EXPECT_EQ(copied_world.BuildRecord().hierarchy_depth, 4U);
  auto const links = copied_world.BuildOccurrenceRecords();
  ASSERT_EQ(links.size(), 4U);
  EXPECT_EQ(links[0].parent_volume_id, 0U);
  EXPECT_EQ(links[1].parent_volume_id, 1U);
  EXPECT_EQ(links[2].parent_volume_id, 2U);
  EXPECT_EQ(links[3].parent_volume_id, 3U);
  EXPECT_EQ(world->GetVolumeMaterial(3U)->GetName(), "Aluminum");
  EXPECT_EQ(world->GetBoxes(3U).front().GetColor(), ggems::render::BLUE_Pure);
  EXPECT_FLOAT_EQ(copied_world.BuildBoxPoseRecord(3U)->center_x_pm, 0.5e9F);
  EXPECT_EQ(copied_world.GetBoxes().front().GetHalfExtentPM().x,
            20'000'000'000ULL);
  EXPECT_FLOAT_EQ(
    copied_world.BuildAnalyticVolumeRecord(6U, 1U).parameters.sphere.radius_pm,
    8.0e9F);

  auto sibling = MakeShape<GGEMSBox>(2_mm);
  sibling->SetPosition(MakePositionPM(50'000'000'000LL, 0, 0));
  attachments.AddVolume(world, sibling);
  world->SetSize(300_mm, 300_mm, 300_mm);
  ASSERT_NO_THROW(world->Validate());
  EXPECT_EQ(world->GetVolumeCount(), 5U);
  EXPECT_EQ(copied_world.GetVolumeCount(), 4U);
  EXPECT_EQ(copied_world.GetHalfExtentPM().x, 100'000'000'000ULL);
  ASSERT_NE(run.GetWorld(), nullptr);
  EXPECT_EQ(run.GetWorld(), world.get());
}

// Keeps the child reusable after a rejected hierarchy attachment.
TEST(GGEMSGeometryAttachments, RejectsInvalidAttachmentsWithoutConsumingChild) {
  GGEMSGeometryAttachments attachments;
  auto world = MakeWorld();
  auto other_world = MakeWorld();
  auto mother = MakeShape<GGEMSBox>(20_mm);
  auto child = MakeShape<GGEMSBox>(8_mm);
  auto grandchild = MakeShape<GGEMSBox>(2_mm);
  auto leaf = MakeShape<GGEMSBox>(1_mm);
  std::shared_ptr<GGEMSWorld> const null_world;
  std::shared_ptr<GGEMSBox> const null_shape;

  EXPECT_THROW(attachments.AddVolume(null_world, mother), GGEMSRecoverable);
  EXPECT_THROW(attachments.AddVolume(world, null_shape), GGEMSRecoverable);
  EXPECT_THROW(attachments.AddVolume(null_shape, child), GGEMSRecoverable);
  EXPECT_EQ(world->GetVolumeCount(), 0U);
  attachments.AddVolume(world, mother);
  EXPECT_THROW(attachments.AddVolume(mother, null_shape), GGEMSRecoverable);
  EXPECT_THROW(attachments.AddVolume(mother, mother), GGEMSRecoverable);
  EXPECT_THROW(attachments.AddVolume(world, mother), GGEMSRecoverable);
  attachments.AddVolume(mother, child);
  EXPECT_THROW(attachments.AddVolume(mother, child), GGEMSRecoverable);
  EXPECT_THROW(attachments.AddVolume(other_world, child), GGEMSRecoverable);
  EXPECT_THROW(other_world->AttachLiveVolume(*child), GGEMSRecoverable);
  EXPECT_THROW(attachments.AddVolume(child, mother), GGEMSRecoverable);
  EXPECT_EQ(other_world->GetVolumeCount(), 0U);
  EXPECT_EQ(world->GetVolumeCount(), 2U);
  attachments.AddVolume(child, grandchild);
  attachments.AddVolume(grandchild, leaf);
  auto rejected = MakeShape<GGEMSBox>(500_um);
  auto const before_rejection = *world;
  EXPECT_THROW(attachments.AddVolume(leaf, rejected), GGEMSRecoverable);
  ExpectSameCompilation(*world, before_rejection);
  rejected->SetPosition(MakePositionPM(50'000'000'000LL, 0, 0));
  EXPECT_NO_THROW(attachments.AddVolume(world, rejected));

  auto incomplete = std::make_shared<GGEMSBox>();
  EXPECT_THROW(attachments.AddVolume(mother, incomplete), GGEMSRecoverable);
  EXPECT_EQ(world->GetVolumeCount(), 5U);
  incomplete->SetSize(2_mm, 2_mm, 2_mm)
    .SetPosition(MakePositionPM(60'000'000'000LL, 0, 0))
    .SetMaterial(BuildBuiltInMaterial("Water"));
  EXPECT_NO_THROW(attachments.AddVolume(world, incomplete));
  EXPECT_EQ(world->GetVolumeCount(), 6U);
  EXPECT_NO_THROW(world->Validate());
}

TEST(GGEMSGeometryAttachments, PriorityIsLocalToEachRepeatedSubtree) {
  GGEMSGeometryAttachments attachments;
  auto world = MakeWorld();
  ggems::test::GGEMSVoxelizedTestFixture const files{{2U, 2U, 2U}, "10 10 10"};
  auto grid = std::make_shared<GGEMSVoxelizedVolume>(files.Import());
  attachments.AddVolume(world, grid);
  auto block = MakeShape<GGEMSBox>(2_mm);
  block->SetPosition(MakePositionPM(5'000'000'000LL, 0, 0));
  auto first = MakeShape<GGEMSBox>(1_mm, "Crystal");
  auto second = MakeShape<GGEMSBox>(1_mm, "Crystal");
  second->SetMaterial(BuildBuiltInMaterial("Aluminum"));
  attachments.AddVolume(block, first);

  // Later priority edits must leave the detached children unordered.
  auto unordered = MakeWorld();
  auto const lower = files.Import();
  unordered->AddVolume(lower);
  auto conflicting = *block;
  conflicting.SetPriorityOver(lower).AddVolume(*second);
  second->SetPriorityOver(*first);
  ASSERT_NO_THROW(
    unordered->CircularRepeater(conflicting, 2U, GGEMSRepeatAxis::Z));
  ASSERT_EQ(unordered->GetVolumeCount(), 7U);
  for (auto root : {2U, 5U}) {
    EXPECT_TRUE(unordered->HasPriorityOver(root, 1U));
    EXPECT_FALSE(unordered->HasPriorityOver(root + 2U, root + 1U));
    EXPECT_FALSE(unordered->HasPriorityOver(root + 1U, root + 2U));
  }

  block->SetPriorityOver(*grid);
  attachments.AddVolume(block, second);
  EXPECT_THROW(
    attachments.LinearRepeater(world, block, 2U, 2_mm, GGEMSRepeatAxis::X),
    GGEMSRecoverable);
  ASSERT_EQ(world->GetVolumeCount(), 1U);
  EXPECT_FALSE(world->HasPriorities());
  attachments.CircularRepeater(world, block, 2U, GGEMSRepeatAxis::Z);
  ASSERT_EQ(world->GetVolumeCount(), 7U);
  for (auto root : {2U, 5U}) {
    EXPECT_EQ(world->GetParentVolumeId(root - 1U), 0U);
    EXPECT_EQ(world->GetParentVolumeId(root), root);
    EXPECT_EQ(world->GetParentVolumeId(root + 1U), root);
    EXPECT_EQ(world->GetVolumeMaterial(root)->GetName(), "Water");
    EXPECT_EQ(world->GetVolumeMaterial(root + 1U)->GetName(), "Aluminum");
    EXPECT_TRUE(world->HasPriorityOver(root, 1U));
    EXPECT_TRUE(world->HasPriorityOver(root + 1U, 1U));
    EXPECT_TRUE(world->HasPriorityOver(root + 2U, 1U));
    EXPECT_TRUE(world->HasPriorityOver(root + 2U, root + 1U));
  }
  EXPECT_FALSE(world->HasPriorityOver(2U, 5U));
  EXPECT_FALSE(world->HasPriorityOver(5U, 2U));
  EXPECT_FALSE(world->HasPriorityOver(4U, 6U));
  EXPECT_FALSE(world->HasPriorityOver(7U, 3U));
  auto ambiguous = MakeShape<GGEMSBox>(1_mm);
  ambiguous->SetPosition(MakePositionPM(50'000'000'000LL, 0, 0))
    .SetPriorityOver(*block);
  EXPECT_THROW(attachments.AddVolume(world, ambiguous), GGEMSRecoverable);
  EXPECT_EQ(world->GetVolumeCount(), 7U);
}

TEST(GGEMSGeometryAttachments, PriorityRejectsForeignTargetsAndAllowsRetry) {
  GGEMSGeometryAttachments attachments;
  auto world = MakeWorld();
  auto other = MakeWorld();
  auto target = MakeShape<GGEMSBox>(4_mm, "Patient");
  auto mother = MakeShape<GGEMSBox>(3_mm);
  mother->SetPriorityOver(*target);
  EXPECT_THROW(attachments.AddVolume(world, mother), GGEMSRecoverable);
  attachments.AddVolume(world, target);
  attachments.AddVolume(other, MakeShape<GGEMSBox>(4_mm, "Patient"));
  EXPECT_THROW(attachments.AddVolume(other, mother), GGEMSRecoverable);
  auto copy = std::make_shared<GGEMSWorld>(*world);
  EXPECT_THROW(attachments.AddVolume(copy, mother), GGEMSRecoverable);
  EXPECT_FALSE(copy->HasPriorities());
  ASSERT_NO_THROW(attachments.AddVolume(world, mother));
  auto daughter = MakeShape<GGEMSBox>(2_mm);
  daughter->SetPosition(MakePositionPM(2'000'000'000LL, 0, 0));
  EXPECT_THROW(attachments.AddVolume(mother, daughter), GGEMSRecoverable);
  daughter->SetPosition({});
  attachments.AddVolume(mother, daughter);
  attachments.AddVolume(daughter, MakeShape<GGEMSBox>(1_mm));
  ASSERT_EQ(world->GetVolumeCount(), 4U);
  EXPECT_TRUE(world->HasPriorityOver(3U, 1U));
  EXPECT_TRUE(world->HasPriorityOver(4U, 1U));
}

TEST(GGEMSGeometryAttachments, PriorityRejectsUnrelatedCapturesOfOneTarget) {
  auto target = MakeShape<GGEMSBox>(1_mm);
  auto higher = MakeShape<GGEMSBox>(1_mm);
  auto mother = MakeShape<GGEMSBox>(4_mm);
  mother->SetPosition(MakePositionPM(20'000'000'000LL, 0, 0));
  higher->SetPriorityOver(*target);
  mother->AddVolume(*target).AddVolume(*higher);
  auto world = MakeWorld();
  world->AddVolume(*target);
  EXPECT_THROW(world->AttachVolume(*mother), GGEMSRecoverable);
  EXPECT_EQ(world->GetVolumeCount(), 1U);
  EXPECT_FALSE(world->HasPriorities());
}

TEST(GGEMSGeometryAttachments, PriorityTracksOneLiveTargetAcrossReuse) {
  auto target = MakeShape<GGEMSBox>(1_mm);
  auto higher = MakeShape<GGEMSBox>(2_mm);
  auto original = MakeWorld();
  auto previous = MakeWorld();
  previous->AddVolume(*target);
  original->AttachLiveVolume(*target);
  higher->SetPriorityOver(*target);
  EXPECT_THROW(previous->AttachVolume(*higher), GGEMSRecoverable);
  original->AttachVolume(*higher);
  EXPECT_TRUE(original->HasPriorityOver(2U, 1U));

  original.reset();
  auto next = MakeWorld();
  next->AttachLiveVolume(*target);
  EXPECT_THROW(next->AttachVolume(*higher), GGEMSRecoverable);
  EXPECT_EQ(next->GetVolumeCount(), 1U);
  EXPECT_FALSE(next->HasPriorities());
}

TEST(GGEMSGeometryAttachments, PriorityRejectsDirectAndInheritedCycles) {
  auto first = MakeShape<GGEMSBox>(2_mm);
  auto second = MakeShape<GGEMSBox>(2_mm);
  second->SetPosition(MakePositionPM(6'000'000'000LL, 0, 0));
  auto child = MakeShape<GGEMSBox>(1_mm);
  child->SetPriorityOver(*second);
  first->AddVolume(*child);
  auto top = MakeShape<GGEMSBox>(12_mm);
  top->AddVolume(*second).AddVolume(*first);
  auto world = MakeWorld();
  world->AttachVolume(*top);
  EXPECT_TRUE(world->HasPriorityOver(4U, 2U));
  EXPECT_FALSE(world->HasPriorityOver(3U, 2U));

  second->SetPriorityOver(*first);
  for (bool direct : {false, true}) {
    if (direct) {
      first->ClearChildRecipes();
      first->SetPriorityOver(*second);
    }
    auto invalid = MakeShape<GGEMSBox>(12_mm);
    invalid->AddVolume(*first).AddVolume(*second);
    auto rejected = MakeWorld();
    EXPECT_THROW(rejected->AttachVolume(*invalid), GGEMSRecoverable);
    EXPECT_EQ(rejected->GetVolumeCount(), 0U);
    EXPECT_FALSE(rejected->HasPriorities());
  }
}

// Allows a surviving solid to be reused after its former parent expires.
TEST(GGEMSGeometryAttachments, WeakRegistrationsPermitExpirationAndRootReuse) {
  GGEMSGeometryAttachments attachments;
  auto world = MakeWorld();
  auto mother = MakeShape<GGEMSBox>(20_mm);
  auto child = MakeShape<GGEMSSphere>(4_mm);
  std::weak_ptr const weak_world = world;
  std::weak_ptr const weak_mother = mother;
  std::weak_ptr const weak_child = child;
  attachments.AddVolume(world, mother);
  attachments.AddVolume(mother, child);
  child.reset();
  mother.reset();
  EXPECT_TRUE(weak_child.expired());
  EXPECT_TRUE(weak_mother.expired());
  EXPECT_EQ(world->GetVolumeCount(), 2U);
  EXPECT_NO_THROW(world->Validate());

  auto surviving_mother = MakeShape<GGEMSBox>(4_mm);
  surviving_mother->SetPosition(MakePositionPM(50'000'000'000LL, 0, 0));
  attachments.AddVolume(world, surviving_mother);
  world.reset();
  EXPECT_TRUE(weak_world.expired());
  auto late_child = MakeShape<GGEMSBox>(1_mm);
  EXPECT_THROW(attachments.AddVolume(surviving_mother, late_child),
               GGEMSRecoverable);
  auto new_world = MakeWorld();
  EXPECT_NO_THROW(attachments.AddVolume(new_world, surviving_mother));
  EXPECT_NO_THROW(attachments.AddVolume(surviving_mother, late_child));
  EXPECT_EQ(new_world->GetVolumeCount(), 2U);
  EXPECT_NO_THROW(new_world->Validate());
  std::weak_ptr const weak_new_world = new_world;
  std::weak_ptr const weak_survivor = surviving_mother;
  std::weak_ptr const weak_late_child = late_child;
  new_world.reset();
  surviving_mother.reset();
  late_child.reset();
  EXPECT_TRUE(weak_new_world.expired());
  EXPECT_TRUE(weak_survivor.expired());
  EXPECT_TRUE(weak_late_child.expired());
}

// Capturing each child freezes its value while a detached mother's pose remains
// editable; both authoring orders produce the same independent World snapshot.
TEST(GGEMSGeometryAttachments, DetachedSubtreePreservesCaptureAndPoseOrder) {
  auto mother = *MakeShape<GGEMSBox>(20_mm);
  auto daughter = *MakeShape<GGEMSSphere>(8_mm);
  auto leaf = *MakeShape<GGEMSBox>(2_mm);
  daughter.SetPosition(MakePositionPM(6'000'000'000LL, 3'000'000'000LL, 0))
    .SetRotation(0_deg, 0_deg, 90_deg);
  leaf.SetPosition(MakePositionPM(2'000'000'000LL, 1'000'000'000LL, 0))
    .SetMaterial(BuildBuiltInMaterial("Aluminum"));
  auto const captured_daughter = daughter;
  auto const captured_leaf = leaf;
  daughter.AddVolume(leaf);
  leaf.SetSize(20_mm, 20_mm, 20_mm)
    .SetPosition(MakePositionPM(90'000'000'000LL, 0, 0));

  auto posed_first = mother;
  posed_first
    .SetPosition(
      MakePositionPM(10'000'000'000LL, -5'000'000'000LL, 3'000'000'000LL))
    .SetRotation(0_deg, 0_deg, 90_deg);
  auto const captured_mother = posed_first;
  posed_first.AddVolume(daughter);
  mother.AddVolume(daughter)
    .SetPosition(
      MakePositionPM(10'000'000'000LL, -5'000'000'000LL, 3'000'000'000LL))
    .SetRotation(0_deg, 0_deg, 90_deg);
  daughter.SetRadius(1_mm).SetPosition(MakePositionPM(80'000'000'000LL, 0, 0));

  auto before = *MakeWorld();
  auto after = *MakeWorld();
  before.AddVolume(posed_first);
  after.AddVolume(mother);
  auto expected = *MakeWorld();
  expected.AddVolume(captured_mother)
    .AddVolume(captured_daughter, 1U)
    .AddVolume(captured_leaf, 2U);
  mother.SetSize(2_mm, 2_mm, 2_mm)
    .SetPosition(MakePositionPM(70'000'000'000LL, 0, 0));
  ExpectSameCompilation(before, expected);
  ExpectSameCompilation(after, expected);
  EXPECT_EQ(after.BuildRecord().hierarchy_depth, 3U);
}

// Detached source handles do not silently become live handles to captured
// descendants; an explicitly registered mother still supports top-down adds.
TEST(GGEMSGeometryAttachments, DetachedBindingKeepsCapturedSourcesIndependent) {
  GGEMSGeometryAttachments attachments;
  auto world = MakeWorld();
  auto mother = MakeShape<GGEMSBox>(20_mm);
  auto child = MakeShape<GGEMSBox>(4_mm);
  auto leaf = MakeShape<GGEMSBox>(1_mm);
  attachments.AddVolume(mother, child);
  attachments.AddVolume(world, mother);
  auto const captured = *world;
  attachments.AddVolume(child, leaf);
  ExpectSameCompilation(*world, captured);

  auto sibling = MakeShape<GGEMSBox>(1_mm);
  sibling->SetPosition(MakePositionPM(10'000'000'000LL, 0, 0));
  mother->SetPosition(MakePositionPM(80'000'000'000LL, 0, 0));
  attachments.AddVolume(mother, sibling);
  ASSERT_NO_THROW(world->Validate());
  ASSERT_EQ(world->GetVolumeCount(), 3U);
  EXPECT_EQ(world->BuildOccurrenceRecords()[2].parent_volume_id, 1U);
  EXPECT_FLOAT_EQ(world->BuildBoxPoseRecord(2U)->center_x_pm, 90.0e9F);

  auto before_rejection = *world;
  auto rejected_child = MakeShape<GGEMSBox>(1_mm);
  rejected_child->SetPosition(MakePositionPM(-21'000'000'000LL, 0, 0));
  EXPECT_THROW(attachments.AddVolume(mother, rejected_child), GGEMSRecoverable);
  ExpectSameCompilation(*world, before_rejection);
  rejected_child->SetPosition(MakePositionPM(-10'000'000'000LL, 0, 0));
  attachments.AddVolume(mother, rejected_child);
  ASSERT_EQ(world->GetVolumeCount(), 4U);
  EXPECT_EQ(world->BuildOccurrenceRecords()[3].parent_volume_id, 1U);

  before_rejection = *world;
  auto rejected_root = MakeShape<GGEMSBox>(1_mm);
  rejected_root->SetPosition(MakePositionPM(100'000'000'000LL, 0, 0));
  EXPECT_THROW(attachments.AddVolume(world, rejected_root), GGEMSRecoverable);
  ExpectSameCompilation(*world, before_rejection);
  rejected_root->SetPosition(MakePositionPM(-60'000'000'000LL, 0, 0));
  attachments.AddVolume(world, rejected_root);
  ASSERT_EQ(world->GetVolumeCount(), 5U);
  EXPECT_EQ(world->BuildOccurrenceRecords()[4].parent_volume_id, 0U);

  auto unconfigured_world = std::make_shared<GGEMSWorld>();
  auto unregistered_leaf = MakeShape<GGEMSBox>(1_mm);
  EXPECT_THROW(attachments.AddVolume(unconfigured_world, unregistered_leaf),
               GGEMSRecoverable);
  EXPECT_EQ(unconfigured_world->GetVolumeCount(), 0U);
  unconfigured_world->SetSize(200_mm, 200_mm, 200_mm)
    .SetMaterial(BuildBuiltInMaterial("Vacuum"));
  attachments.AddVolume(unconfigured_world, unregistered_leaf);
  EXPECT_EQ(unconfigured_world->GetVolumeCount(), 1U);
}

// Odd and even arrays are centered on the reference pose. Identical materials
// retain distinct physical identities, including at face contact.
TEST(GGEMSGeometryAttachments, LinearRepeatersPreserveGapsContactAndCountOne) {
  std::array const pitches{0_mm, 2_mm, 4_mm, 4_mm};
  for (auto const count : {1U, 2U, 3U, 4U}) {
    SCOPED_TRACE(count);
    auto const pitch = pitches[count - 1U];
    auto mother = *MakeShape<GGEMSBox>(20_mm);
    auto child = *MakeShape<GGEMSBox>(1_mm);
    child.SetPosition(MakePositionPM(-4'000'000'000LL, 0, 0))
      .SetRotation(0_deg, 0_deg, 90_deg);
    auto expected = *MakeWorld();
    expected.AddVolume(mother);
    EXPECT_EQ(expected.GetAuthoredRecipe(0U), nullptr);
    for (std::uint32_t index = 0U; index < count; ++index) {
      auto copy = child;
      auto const offset = (2 * static_cast<std::int64_t>(index)) - count + 1;
      copy.SetPosition(
        MakePositionPM(-4'000'000'000LL +
                         (offset * static_cast<std::int64_t>(pitch.value) / 2),
                       0, 0));
      expected.AddVolume(copy, 1U);
    }
    mother.LinearRepeater(child, count, pitch, GGEMSRepeatAxis::X);
    auto world = *MakeWorld();
    world.AddVolume(mother);
    ExpectSameCompilation(world, expected);
    EXPECT_EQ(world.GetRepeaterGroupId(0U), 0U);
    auto const group = world.GetRepeaterGroupId(1U);
    EXPECT_NE(group, 0U);
    std::vector<std::uint32_t> const material_ids(world.GetVolumeCount(), 7U);
    auto const records = world.BuildAnalyticDeviceRecords(material_ids);
    for (std::size_t index = 0U; index < records.size(); ++index) {
      EXPECT_EQ(records[index].parameters.box.volume_id, index + 1U);
      EXPECT_EQ(records[index].parameters.box.material_id, 7U);
      EXPECT_EQ(world.GetRepeaterGroupId(index), index == 0U ? 0U : group);
      EXPECT_EQ(expected.GetRepeaterGroupId(index), 0U);
    }
  }
  auto mother = *MakeShape<GGEMSBox>(20_mm);
  mother.CircularRepeater(*MakeShape<GGEMSBox>(1_mm), 1U, GGEMSRepeatAxis::Z);
  auto world = *MakeWorld();
  world.AddVolume(mother);
  EXPECT_EQ(world.GetVolumeCount(), 2U);
  EXPECT_EQ(world.GetRepeaterGroupId(0U), 0U);
  EXPECT_NE(world.GetRepeaterGroupId(1U), 0U);

  auto direct = *MakeWorld();
  auto child = *MakeShape<GGEMSBox>(1_mm);
  direct.AttachVolume(child);
  child.SetPosition(MakePositionPM(10'000'000'000LL, 0, 0));
  direct.LinearRepeater(child, 1U, 0_mm, GGEMSRepeatAxis::X);
  child.SetPosition(MakePositionPM(20'000'000'000LL, 0, 0));
  direct.CircularRepeater(child, 1U, GGEMSRepeatAxis::Z);
  EXPECT_EQ(direct.GetRepeaterGroupId(0U), 0U);
  EXPECT_NE(direct.GetRepeaterGroupId(1U), 0U);
  EXPECT_NE(direct.GetRepeaterGroupId(2U), 0U);
  EXPECT_NE(direct.GetRepeaterGroupId(1U), direct.GetRepeaterGroupId(2U));
  EXPECT_EQ(direct.GetRepeaterRecipeId(0U), 0U);
  auto const *single = direct.GetAuthoredRecipe(0U);
  ASSERT_NE(single, nullptr);
  EXPECT_EQ(single->kind, ggems::geometry::detail::GGEMSRepeatKind::Single);
  EXPECT_EQ(single->count, 1U);
  EXPECT_NE(direct.GetRepeaterRecipeId(1U), 0U);
  EXPECT_NE(direct.GetRepeaterRecipeId(2U), 0U);
  EXPECT_NE(direct.GetRepeaterRecipeId(1U), direct.GetRepeaterRecipeId(2U));
}

// One authored inner recipe spans all repeated mothers while local groups and
// ordinary descendants retain their independent physical provenance.
TEST(GGEMSGeometryAttachments,
     AuthoredRepeaterIdsSpanRepeatedMothersWithoutChangingCompilation) {
  auto leaf = *MakeShape<GGEMSBox>(250_um);
  auto crystal = *MakeShape<GGEMSBox>(1_mm);
  crystal.AddVolume(leaf);
  auto module = *MakeShape<GGEMSBox>(10_mm);
  module.LinearRepeater(crystal, 3U, 4_mm, GGEMSRepeatAxis::X);
  auto world = *MakeWorld();
  world.LinearRepeater(module, 4U, 30_mm, GGEMSRepeatAxis::X);
  ASSERT_EQ(world.GetVolumeCount(), 28U);
  auto const outer_recipe = world.GetRepeaterRecipeId(0U);
  auto const inner_recipe = world.GetRepeaterRecipeId(1U);
  EXPECT_EQ(outer_recipe, 1U);
  EXPECT_EQ(inner_recipe, 2U);

  auto expected = *MakeWorld();
  for (std::uint32_t copy = 0U; copy < 4U; ++copy) {
    auto const root = copy * 7U;
    EXPECT_EQ(world.GetRepeaterRecipeId(root), outer_recipe);
    EXPECT_EQ(world.GetRepeaterGroupId(root), world.GetRepeaterGroupId(0U));
    auto const local_group = world.GetRepeaterGroupId(root + 1U);
    EXPECT_NE(local_group, 0U);
    EXPECT_NE(local_group, world.GetRepeaterGroupId(root));
    for (std::uint32_t previous = 0U; previous < copy; ++previous) {
      EXPECT_NE(local_group, world.GetRepeaterGroupId((previous * 7U) + 1U));
    }

    auto placed_module = *MakeShape<GGEMSBox>(10_mm);
    placed_module.SetPosition(MakePositionPM(
      -45'000'000'000LL + (static_cast<std::int64_t>(copy) * 30'000'000'000LL),
      0, 0));
    expected.AddVolume(placed_module);
    for (std::uint32_t child = 0U; child < 3U; ++child) {
      auto const index = root + 1U + (child * 2U);
      EXPECT_EQ(world.GetRepeaterRecipeId(index), inner_recipe);
      EXPECT_EQ(world.GetRepeaterGroupId(index), local_group);
      EXPECT_EQ(world.GetRepeaterRecipeId(index + 1U), 0U);
      EXPECT_EQ(world.GetRepeaterGroupId(index + 1U), 0U);
      auto placed_crystal = crystal;
      placed_crystal.SetPosition(MakePositionPM(
        -4'000'000'000LL + (static_cast<std::int64_t>(child) * 4'000'000'000LL),
        0, 0));
      expected.AddVolume(placed_crystal, root + 1U);
    }
  }
  ExpectSameCompilation(world, expected);
}

// Existing recipes keep their identity through captured copies and COW child
// additions; fresh authoring calls and separate Worlds get their own
// identities.
TEST(GGEMSGeometryAttachments,
     AuthoredRepeaterIdsPreserveSnapshotsAndAtomicAttachment) {
  auto child = *MakeShape<GGEMSBox>(1_mm);
  auto mother = *MakeShape<GGEMSBox>(10_mm);
  mother.LinearRepeater(child, 2U, 4_mm, GGEMSRepeatAxis::X);
  mother.SetPosition(MakePositionPM(-60'000'000'000LL, 0, 0));
  auto captured = mother;
  auto world = *MakeWorld();
  world.AddVolume(mother);
  ASSERT_EQ(world.GetVolumeCount(), 3U);
  EXPECT_EQ(world.GetRepeaterRecipeId(0U), 0U);
  auto const original_recipe = world.GetRepeaterRecipeId(1U);
  EXPECT_EQ(original_recipe, 1U);
  EXPECT_EQ(world.GetRepeaterRecipeId(2U), original_recipe);
  auto const *placement = world.GetAuthoredRecipe(1U);
  ASSERT_NE(placement, nullptr);
  EXPECT_EQ(placement->kind, ggems::geometry::detail::GGEMSRepeatKind::Linear);
  EXPECT_EQ(placement->count, 2U);
  EXPECT_EQ(placement->linear_count, (std::array{2U, 1U, 1U}));
  EXPECT_EQ(placement->linear_pitch, (std::array{4_mm, 0_mm, 0_mm}));
  ASSERT_NE(world.GetAuthoredRecipe(0U), nullptr);
  EXPECT_EQ(world.GetAuthoredRecipe(0U)->kind,
            ggems::geometry::detail::GGEMSRepeatKind::Single);
  auto copied_world = world;

  child.SetPosition(MakePositionPM(0, 5'000'000'000LL, 0));
  mother.LinearRepeater(child, 2U, 4_mm, GGEMSRepeatAxis::X);
  mother.SetPosition(MakePositionPM(-20'000'000'000LL, 0, 0));
  world.AddVolume(mother);
  ASSERT_EQ(world.GetVolumeCount(), 8U);
  EXPECT_EQ(world.GetRepeaterRecipeId(3U), 0U);
  EXPECT_EQ(world.GetRepeaterRecipeId(4U), original_recipe);
  EXPECT_EQ(world.GetRepeaterRecipeId(5U), original_recipe);
  EXPECT_NE(world.GetRepeaterGroupId(4U), world.GetRepeaterGroupId(1U));
  auto const added_recipe = world.GetRepeaterRecipeId(6U);
  EXPECT_EQ(added_recipe, 2U);
  EXPECT_EQ(world.GetRepeaterRecipeId(7U), added_recipe);
  EXPECT_EQ(world.GetAuthoredGroupId(1U), 2U);
  EXPECT_EQ(world.GetAuthoredGroupId(4U), 2U);
  EXPECT_EQ(world.GetAuthoredGroupId(5U), 2U);
  EXPECT_EQ(world.GetAuthoredGroupId(6U), 7U);
  EXPECT_NE(world.GetAuthoredGroupId(0U), world.GetAuthoredGroupId(3U));

  EXPECT_EQ(captured.GetDescendantCount(), 2U);
  EXPECT_EQ(copied_world.GetVolumeCount(), 3U);
  captured.SetPosition(MakePositionPM(20'000'000'000LL, 0, 0));
  copied_world.AddVolume(captured);
  ASSERT_EQ(copied_world.GetVolumeCount(), 6U);
  EXPECT_EQ(copied_world.GetRepeaterRecipeId(1U), original_recipe);
  EXPECT_EQ(copied_world.GetRepeaterRecipeId(4U), original_recipe);
  EXPECT_EQ(copied_world.GetRepeaterRecipeId(5U), original_recipe);
  EXPECT_EQ(copied_world.GetAuthoredGroupId(4U), 2U);
  EXPECT_EQ(copied_world.GetAuthoredGroupId(5U), 2U);
  EXPECT_NE(copied_world.GetRepeaterGroupId(4U),
            copied_world.GetRepeaterGroupId(1U));

  auto independent = *MakeShape<GGEMSBox>(10_mm);
  child.SetPosition(MakePositionPM(0, 0, 0));
  independent.LinearRepeater(child, 2U, 4_mm, GGEMSRepeatAxis::X);
  independent.SetPosition(MakePositionPM(-95'000'000'000LL, 0, 0));
  auto const before_rejection = world;
  EXPECT_THROW(world.AddVolume(independent), GGEMSRecoverable);
  ExpectSameCompilation(world, before_rejection);
  for (std::size_t index = 0U; index < world.GetVolumeCount(); ++index) {
    EXPECT_EQ(world.GetRepeaterRecipeId(index),
              before_rejection.GetRepeaterRecipeId(index));
    EXPECT_EQ(world.GetRepeaterGroupId(index),
              before_rejection.GetRepeaterGroupId(index));
    EXPECT_EQ(world.GetAuthoredGroupId(index),
              before_rejection.GetAuthoredGroupId(index));
  }
  // The corrected root coincides with the first independent placement.
  independent.SetPosition(MakePositionPM(-60'000'000'000LL, 0, 0));
  world.AddVolume(independent);
  ASSERT_EQ(world.GetVolumeCount(), 11U);
  EXPECT_EQ(world.GetRepeaterRecipeId(8U), 0U);
  EXPECT_EQ(world.GetRepeaterRecipeId(9U), 3U);
  EXPECT_EQ(world.GetRepeaterRecipeId(10U), 3U);
  EXPECT_EQ(world.GetAuthoredGroupId(8U), 9U);
  EXPECT_EQ(world.GetAuthoredGroupId(9U), 10U);
  EXPECT_EQ(world.GetAuthoredGroupId(10U), 10U);

  auto fresh_world = *MakeWorld();
  fresh_world.AddVolume(independent);
  EXPECT_EQ(fresh_world.GetRepeaterRecipeId(1U), 1U);
  EXPECT_EQ(fresh_world.GetRepeaterRecipeId(2U), 1U);
  auto const retained_world = copied_world;
  copied_world = GGEMSWorld{};
  auto const *retained = retained_world.GetAuthoredRecipe(4U);
  ASSERT_NE(retained, nullptr);
  EXPECT_EQ(retained->kind, ggems::geometry::detail::GGEMSRepeatKind::Linear);
  EXPECT_EQ(retained->count, 2U);
  EXPECT_EQ(retained->linear_pitch, (std::array{4_mm, 0_mm, 0_mm}));
}

// Cartesian roots are direct siblings in X-fast order, with the same captured
// local geometry whether the mother is posed before or after authoring.
TEST(GGEMSGeometryAttachments, CartesianRepeatersPreserveCenteredPosesAndIds) {
  for (std::array<std::uint32_t, 3> const counts : {
         std::array{1U, 1U, 1U},
         std::array{3U, 1U, 1U},
         std::array{2U, 3U, 1U},
         std::array{2U, 3U, 2U},
       }) {
    SCOPED_TRACE(counts[0]);
    SCOPED_TRACE(counts[1]);
    SCOPED_TRACE(counts[2]);
    auto child = *MakeShape<GGEMSBox>(1_mm);
    child.SetSize(2_mm, 4_mm, 6_mm)
      .SetPosition(
        MakePositionPM(3'000'000'000LL, 4'000'000'000LL, 5'000'000'000LL))
      .SetRotation(0_deg, 0_deg, 90_deg);
    auto reference = child;
    auto before = *MakeShape<GGEMSBox>(40_mm);
    auto after = before;
    before
      .SetPosition(
        MakePositionPM(10'000'000'000LL, -5'000'000'000LL, 3'000'000'000LL))
      .SetRotation(0_deg, 0_deg, 90_deg);
    auto expected_mother = before;
    before.LinearRepeater(child, counts, {8_mm, 10_mm, 12_mm});
    after.LinearRepeater(child, counts, {8_mm, 10_mm, 12_mm})
      .SetPosition(expected_mother.GetPositionPM())
      .SetRotation(0_deg, 0_deg, 90_deg);
    child.SetSize(1_mm, 1_mm, 1_mm)
      .SetPosition(MakePositionPM(80'000'000'000LL, 0, 0));
    auto world_before = *MakeWorld();
    auto world_after = *MakeWorld();
    world_before.AddVolume(before);
    world_after.AddVolume(after);
    auto expected = *MakeWorld();
    expected.AddVolume(expected_mother);
    for (std::uint32_t z = 0U; z < counts[2]; ++z) {
      for (std::uint32_t y = 0U; y < counts[1]; ++y) {
        for (std::uint32_t x = 0U; x < counts[0]; ++x) {
          reference.SetPosition(MakePositionPM(
            3'000'000'000LL +
              (((2 * static_cast<std::int64_t>(x)) - counts[0] + 1) *
               4'000'000'000LL),
            4'000'000'000LL +
              (((2 * static_cast<std::int64_t>(y)) - counts[1] + 1) *
               5'000'000'000LL),
            5'000'000'000LL +
              (((2 * static_cast<std::int64_t>(z)) - counts[2] + 1) *
               6'000'000'000LL)));
          expected.AddVolume(reference, 1U);
        }
      }
    }
    ExpectSameCompilation(world_before, expected);
    ExpectSameCompilation(world_after, expected);
    auto const total = counts[0] * counts[1] * counts[2];
    auto const *placement = world_after.GetAuthoredRecipe(1U);
    ASSERT_NE(placement, nullptr);
    EXPECT_EQ(placement->kind,
              ggems::geometry::detail::GGEMSRepeatKind::Linear);
    EXPECT_EQ(placement->count, total);
    EXPECT_EQ(placement->linear_count, counts);
    EXPECT_EQ(placement->linear_pitch, (std::array{8_mm, 10_mm, 12_mm}));
    ASSERT_EQ(world_after.GetVolumeCount(), total + 1U);
    EXPECT_EQ(world_after.BuildRecord().hierarchy_depth, 2U);
    auto const links = world_after.BuildOccurrenceRecords();
    for (std::uint32_t index = 1U; index <= total; ++index) {
      EXPECT_EQ(links[index].parent_volume_id, 1U);
      EXPECT_EQ(links[index].first_child_id, 0U);
      EXPECT_EQ(world_after.BuildAnalyticVolumeRecord(7U, index)
                  .parameters.box.volume_id,
                index + 1U);
    }
  }
}

// The user-facing 10-by-10-by-10 example is bounded host admission only;
// it performs no particle transport or device initialization.
TEST(GGEMSGeometryAttachments, ThousandCenteredBoxesHaveTwelveMillimeterPitch) {
  auto world = *MakeWorld();
  auto child = *MakeShape<GGEMSBox>(5_mm);
  world.LinearRepeater(child, {10U, 10U, 10U}, {12_mm, 12_mm, 12_mm});
  ASSERT_EQ(world.GetVolumeCount(), 1000U);
  auto const *placement = world.GetAuthoredRecipe(0U);
  ASSERT_NE(placement, nullptr);
  EXPECT_EQ(placement->kind, ggems::geometry::detail::GGEMSRepeatKind::Linear);
  EXPECT_EQ(placement->count, 1000U);
  EXPECT_EQ(placement->linear_count, (std::array{10U, 10U, 10U}));
  EXPECT_EQ(placement->linear_pitch, (std::array{12_mm, 12_mm, 12_mm}));
  EXPECT_EQ(world.BuildRecord().hierarchy_depth, 1U);
  auto const links = world.BuildOccurrenceRecords();
  for (std::uint32_t index = 0U; index < 1000U; ++index) {
    auto const center = world.GetBoxes(index).front().GetPositionPM();
    EXPECT_EQ(center.x, -54'000'000'000LL + ((index % 10U) * 12'000'000'000LL));
    EXPECT_EQ(center.y,
              -54'000'000'000LL + (((index / 10U) % 10U) * 12'000'000'000LL));
    EXPECT_EQ(center.z,
              -54'000'000'000LL + ((index / 100U) * 12'000'000'000LL));
    EXPECT_EQ(links[index].parent_volume_id, 0U);
    EXPECT_EQ(links[index].first_child_id, 0U);
    auto const record = world.BuildAnalyticVolumeRecord(7U, index);
    EXPECT_EQ(record.parameters.box.volume_id, index + 1U);
    EXPECT_EQ(record.parameters.box.material_id, 7U);
  }
  auto const &first = world.GetBoxes(0U).front();
  auto const &last = world.GetBoxes(999U).front();
  auto const diameter =
    static_cast<std::int64_t>(2U * first.GetHalfExtentPM().x);
  EXPECT_EQ(last.GetPositionPM().x - first.GetPositionPM().x + diameter,
            (118_mm).value);
  EXPECT_EQ(world.GetBoxes(1U).front().GetPositionPM().x -
              first.GetPositionPM().x - diameter,
            (2_mm).value);
}

// Invalid recipes leave no retained child; invalid expanded scenes leave the
// previously attached World unchanged and can be corrected before retrying.
TEST(GGEMSGeometryAttachments, InvalidRecipesAndBatchesRejectAtomically) {
  auto mother = *MakeShape<GGEMSBox>(20_mm);
  auto child = *MakeShape<GGEMSBox>(1_mm);
  GGEMSWorld unconfigured;
  EXPECT_THROW(unconfigured.AttachVolume(child), GGEMSRecoverable);
  EXPECT_EQ(unconfigured.GetVolumeCount(), 0U);
  EXPECT_NO_THROW(unconfigured.AddVolume(child));
  EXPECT_EQ(unconfigured.GetVolumeCount(), 1U);
  EXPECT_THROW(mother.LinearRepeater(child, 0U, 4_mm, GGEMSRepeatAxis::X),
               GGEMSRecoverable);
  EXPECT_THROW(mother.LinearRepeater(child, 2U, 0_mm, GGEMSRepeatAxis::X),
               GGEMSRecoverable);
  EXPECT_THROW(
    mother.LinearRepeater(child, 2U, 4_mm, static_cast<GGEMSRepeatAxis>(3U)),
    GGEMSRecoverable);
  EXPECT_THROW(mother.CircularRepeater(child, 0U, GGEMSRepeatAxis::Z),
               GGEMSRecoverable);
  EXPECT_THROW(mother.CircularRepeater(child, 2U, GGEMSRepeatAxis::Z),
               GGEMSRecoverable);
  EXPECT_THROW(mother.LinearRepeater(child,
                                     std::numeric_limits<std::uint32_t>::max(),
                                     4_mm, GGEMSRepeatAxis::X),
               GGEMSRecoverable);
  EXPECT_THROW(mother.LinearRepeater(child, {2U, 0U, 1U}, {4_mm, 4_mm, 0_mm}),
               GGEMSRecoverable);
  EXPECT_THROW(mother.LinearRepeater(child, {2U, 1U, 1U}, {0_mm, 0_mm, 0_mm}),
               GGEMSRecoverable);
  EXPECT_THROW(
    mother.LinearRepeater(child, {65536U, 65536U, 1U}, {4_mm, 4_mm, 0_mm}),
    GGEMSRecoverable);
  EXPECT_THROW(mother.AddVolume(mother), GGEMSRecoverable);
  auto empty = *MakeWorld();
  empty.AddVolume(mother);
  EXPECT_EQ(empty.GetVolumeCount(), 1U);

  auto world = *MakeWorld();
  auto existing = *MakeShape<GGEMSBox>(1_mm);
  existing.SetPosition(MakePositionPM(60'000'000'000LL, 0, 0));
  world.AddVolume(existing);
  auto const before = world;
  auto const excessive_descriptors =
    static_cast<std::uint32_t>((std::numeric_limits<std::uint32_t>::max() /
                                sizeof(GGEMSAnalyticOccurrenceRecord)) +
                               1U);
  EXPECT_THROW(
    world.CircularRepeater(existing, excessive_descriptors, GGEMSRepeatAxis::Z),
    GGEMSRecoverable);
  ExpectSameCompilation(world, before);
  EXPECT_THROW(world.LinearRepeater(existing, {excessive_descriptors, 1U, 1U},
                                    {4_mm, 0_mm, 0_mm}),
               GGEMSRecoverable);
  ExpectSameCompilation(world, before);
  auto overlapping = *MakeShape<GGEMSBox>(10_mm);
  overlapping.LinearRepeater(child, {2U, 2U, 1U}, {1_mm, 4_mm, 0_mm});
  EXPECT_THROW(world.AddVolume(overlapping), GGEMSRecoverable);
  ExpectSameCompilation(world, before);

  auto protruding = *MakeShape<GGEMSBox>(5_mm);
  child.SetPosition(MakePositionPM(4'000'000'000LL, 0, 0));
  protruding.LinearRepeater(child, 2U, 4_mm, GGEMSRepeatAxis::X);
  EXPECT_THROW(world.AddVolume(protruding), GGEMSRecoverable);
  ExpectSameCompilation(world, before);

  child.SetPosition(MakePositionPM(0, 0, 0));
  mother.AddVolume(child);
  EXPECT_THROW(unconfigured.AddVolume(mother), GGEMSRecoverable);
  EXPECT_EQ(unconfigured.GetVolumeCount(), 1U);
  mother.SetPosition(MakePositionPM(90'000'000'000LL, 0, 0));
  EXPECT_THROW(world.AddVolume(mother), GGEMSRecoverable);
  ExpectSameCompilation(world, before);
  mother.SetPosition(MakePositionPM(0, 0, 0));
  EXPECT_NO_THROW(world.AddVolume(mother));
  EXPECT_EQ(world.GetVolumeCount(), 3U);
}

// A single placement can coincide with a copy, as can distinct expansions.
TEST(GGEMSGeometryAttachments, LimitsCopyConflictsToOnePhysicalExpansion) {
  auto world = MakeWorld();
  auto child = MakeShape<GGEMSBox>(1_mm);
  auto mixed = MakeShape<GGEMSBox>(10_mm);
  child->SetPosition(MakePositionPM(4'000'000'000LL, 0, 0));
  mixed->AddVolume(*child).LinearRepeater(*child, 3U, 4_mm, GGEMSRepeatAxis::X);
  ASSERT_NO_THROW(world->AddVolume(*mixed));
  ASSERT_EQ(world->GetVolumeCount(), 5U);
  EXPECT_EQ(world->GetRepeaterGroupId(1U), 0U);
  EXPECT_NE(world->GetRepeaterGroupId(3U), 0U);

  child->SetPosition(MakePositionPM(60'000'000'000LL, 0, 0));
  world->AddVolume(*child);
  for (auto copy = 0U; copy < 2U; ++copy) {
    ASSERT_NO_THROW(
      world->LinearRepeater(*child, 3U, 4_mm, GGEMSRepeatAxis::X));
  }
  ASSERT_EQ(world->GetVolumeCount(), 12U);
  EXPECT_NE(world->GetRepeaterGroupId(7U), world->GetRepeaterGroupId(10U));
  EXPECT_FALSE(world->HasPriorities());
}

TEST(GGEMSGeometryAttachments, CartesianCopiesAllowContactAndGaps) {
  auto world = MakeWorld();
  auto crystal = MakeShape<GGEMSBox>(1_mm);
  EXPECT_THROW(
    world->LinearRepeater(*crystal, {2U, 2U, 1U}, {2_mm, 1_mm, 0_mm}),
    GGEMSRecoverable);
  EXPECT_EQ(world->GetVolumeCount(), 0U);
  ASSERT_NO_THROW(
    world->LinearRepeater(*crystal, {2U, 2U, 1U}, {2_mm, 3_mm, 0_mm}));
  ASSERT_EQ(world->GetVolumeCount(), 4U);
  EXPECT_EQ(world->GetRepeaterRecipeId(0U), 1U);
}

// Two opposite copies meet at the origin along a 3:4:5 face normal.
TEST(GGEMSGeometryAttachments, AdmitsRotatedCircularFaceContact) {
  auto world = MakeWorld();
  auto block = MakeShape<GGEMSBox>(1_mm);
  block->SetSize(10_mm, 4_mm, 2_mm)
    .SetPosition(MakePositionPM(3'000'000'000LL, 4'000'000'000LL, 0))
    .SetRotation(0_deg, 0_deg, MakeRadians(std::atan2(4.0, 3.0)));
  ASSERT_NO_THROW(world->CircularRepeater(*block, 2U, GGEMSRepeatAxis::Z));
  EXPECT_EQ(world->GetVolumeCount(), 2U);
}

// The 30 and 60 degree copies have intersecting AABBs in both rings.
// Only the wider tangential face causes physical interpenetration.
TEST(GGEMSGeometryAttachments, RejectsNestedRingPenetrationBeforePublication) {
  auto world = MakeWorld();
  auto patient = MakeShape<GGEMSBox>(40_mm);
  world->AddVolume(*patient);
  auto module = MakeShape<GGEMSBox>(15_mm);
  module->SetPriorityOver(*patient);
  auto crystal = MakeShape<GGEMSBox>(1_mm);
  crystal->SetPosition(MakePositionPM(10'000'000'000LL, 0, 0))
    .SetSize(2_mm, 6_mm, 2_mm);
  auto invalid = *module;
  invalid.CircularRepeater(*crystal, 12U, GGEMSRepeatAxis::Z);
  auto const before = *world;
  EXPECT_THROW(world->LinearRepeater(invalid, 2U, 32_mm, GGEMSRepeatAxis::X),
               GGEMSRecoverable);
  ExpectSameCompilation(*world, before);
  EXPECT_FALSE(world->HasPriorities());

  crystal->SetSize(2_mm, 4_mm, 2_mm);
  module->CircularRepeater(*crystal, 12U, GGEMSRepeatAxis::Z);
  ASSERT_NO_THROW(
    world->LinearRepeater(*module, 2U, 32_mm, GGEMSRepeatAxis::X));
  ASSERT_EQ(world->GetVolumeCount(), 27U);
  for (auto root : {2U, 15U}) {
    EXPECT_EQ(world->GetRepeaterRecipeId(root - 1U), 1U);
    EXPECT_EQ(world->GetRepeaterRecipeId(root), 2U);
    EXPECT_EQ(world->GetAuthoredGroupId(root), 3U);
    EXPECT_EQ(world->GetParentVolumeId(root), root);
    EXPECT_TRUE(world->HasPriorityOver(root + 1U, 1U));
  }
  EXPECT_NE(world->GetRepeaterGroupId(2U), world->GetRepeaterGroupId(15U));
}

// Independent axis-rotation formulas check position and a nonidentity reference
// orientation for two nontrivial counts, without a duplicate full-turn copy.
TEST(GGEMSGeometryAttachments,
     CircularRepeatersRotateReferencePoseOnEveryAxis) {
  for (auto const count : {7U, 11U}) {
    for (std::size_t axis = 0U; axis < 3U; ++axis) {
      SCOPED_TRACE(count);
      SCOPED_TRACE(axis);
      auto mother = *MakeShape<GGEMSBox>(40_mm);
      auto child = *MakeShape<GGEMSBox>(1_mm);
      child.SetSize(2_mm, 4_mm, 6_mm).SetRotation(0_deg, 0_deg, 90_deg);
      std::array<double, 3> position{};
      position[axis] = 1.0e9;
      position[(axis + 1U) % 3U] = 20.0e9;
      child.SetPosition(MakePositionPM(static_cast<std::int64_t>(position[0]),
                                       static_cast<std::int64_t>(position[1]),
                                       static_cast<std::int64_t>(position[2])));
      mother.CircularRepeater(child, count, static_cast<GGEMSRepeatAxis>(axis));
      auto world = *MakeWorld();
      ASSERT_NO_THROW(world.AddVolume(mother));
      ASSERT_EQ(world.GetVolumeCount(), count + 1U);
      auto const *placement = world.GetAuthoredRecipe(1U);
      ASSERT_NE(placement, nullptr);
      EXPECT_EQ(placement->kind,
                ggems::geometry::detail::GGEMSRepeatKind::Circular);
      EXPECT_EQ(placement->count, count);
      EXPECT_EQ(placement->axis, static_cast<GGEMSRepeatAxis>(axis));
      for (std::uint32_t index = 0U; index < count; ++index) {
        SCOPED_TRACE(index);
        auto const angle = 2.0 * std::numbers::pi * index / count;
        auto const cosine = std::cos(angle);
        auto const sine = std::sin(angle);
        auto const rotate =
          [&](std::array<double, 3> value) -> std::array<double, 3> {
          auto result = value;
          auto const first = (axis + 1U) % 3U;
          auto const second = (axis + 2U) % 3U;
          result[first] = (cosine * value[first]) - (sine * value[second]);
          result[second] = (sine * value[first]) + (cosine * value[second]);
          return result;
        };
        auto const center = rotate(position);
        auto const axis_x = rotate({0.0, 1.0, 0.0});
        auto const axis_y = rotate({-1.0, 0.0, 0.0});
        auto const axis_z = rotate({0.0, 0.0, 1.0});
        auto const pose = world.BuildBoxPoseRecord(index + 1U);
        ASSERT_TRUE(pose.has_value());
        // Four FP32 relative roundoff units at the largest center component;
        // sixteen for products of the two independently authored rotations.
        constexpr double coordinate_budget =
          4.0 * std::numeric_limits<float>::epsilon() * 20.0e9;
        constexpr double rotation_budget =
          16.0 * std::numeric_limits<float>::epsilon();
        EXPECT_NEAR(pose->center_x_pm, center[0], coordinate_budget);
        EXPECT_NEAR(pose->center_y_pm, center[1], coordinate_budget);
        EXPECT_NEAR(pose->center_z_pm, center[2], coordinate_budget);
        EXPECT_NEAR(pose->axis_x_x, axis_x[0], rotation_budget);
        EXPECT_NEAR(pose->axis_x_y, axis_x[1], rotation_budget);
        EXPECT_NEAR(pose->axis_x_z, axis_x[2], rotation_budget);
        EXPECT_NEAR(pose->axis_y_x, axis_y[0], rotation_budget);
        EXPECT_NEAR(pose->axis_y_y, axis_y[1], rotation_budget);
        EXPECT_NEAR(pose->axis_y_z, axis_y[2], rotation_budget);
        EXPECT_NEAR(pose->axis_z_x, axis_z[0], rotation_budget);
        EXPECT_NEAR(pose->axis_z_y, axis_z[1], rotation_budget);
        EXPECT_NEAR(pose->axis_z_z, axis_z[2], rotation_budget);
      }
    }
  }
}

// Repetition clones a complete subtree with unique physical IDs, retaining the
// existing maximum depth and leaving a failed depth extension unrecorded.
TEST(GGEMSGeometryAttachments, RepeatedSubtreesPreserveParentageAndDepth) {
  auto scanner = *MakeShape<GGEMSBox>(50_mm);
  auto module = *MakeShape<GGEMSBox>(10_mm);
  auto crystal = *MakeShape<GGEMSBox>(2_mm);
  crystal.SetPosition(MakePositionPM(2'000'000'000LL, 0, 0));
  module.AddVolume(crystal);
  scanner.LinearRepeater(module, {2U, 1U, 1U}, {40_mm, 0_mm, 0_mm});
  auto world = *MakeWorld();
  world.AddVolume(scanner);
  ASSERT_EQ(world.GetVolumeCount(), 5U);
  auto const links = world.BuildOccurrenceRecords();
  std::array<std::uint32_t, 5> const parents{0U, 1U, 2U, 1U, 4U};
  for (std::size_t index = 0U; index < links.size(); ++index) {
    EXPECT_EQ(links[index].parent_volume_id, parents[index]);
    EXPECT_EQ(
      world.BuildAnalyticVolumeRecord(9U, index).parameters.box.volume_id,
      index + 1U);
  }
  EXPECT_FLOAT_EQ(world.BuildBoxPoseRecord(2U)->center_x_pm, -18.0e9F);
  EXPECT_FLOAT_EQ(world.BuildBoxPoseRecord(4U)->center_x_pm, 22.0e9F);
  EXPECT_EQ(world.BuildRecord().hierarchy_depth, 3U);
  auto outer = *MakeShape<GGEMSBox>(60_mm);
  outer.AddVolume(scanner);
  auto four_levels = *MakeWorld();
  four_levels.AddVolume(outer);
  ASSERT_EQ(four_levels.GetVolumeCount(), 6U);
  EXPECT_EQ(four_levels.BuildRecord().hierarchy_depth, 4U);
  auto const captured = four_levels;
  auto depth_extension = *MakeShape<GGEMSBox>(1_mm);
  depth_extension.SetPosition(MakePositionPM(-5'000'000'000LL, 0, 0))
    .AddVolume(*MakeShape<GGEMSBox>(500_um));
  // The same subtree fits beside the existing crystal at the admitted depth.
  auto valid_depth = world;
  ASSERT_NO_THROW(valid_depth.AddVolume(depth_extension, 2U));
  EXPECT_EQ(valid_depth.BuildRecord().hierarchy_depth, 4U);
  EXPECT_THROW(four_levels.AddVolume(depth_extension, 3U), GGEMSRecoverable);
  ExpectSameCompilation(four_levels, captured);
  auto excessive = *MakeShape<GGEMSBox>(70_mm);
  EXPECT_THROW(excessive.AddVolume(outer), GGEMSRecoverable);
  auto unchanged = *MakeWorld();
  unchanged.AddVolume(excessive);
  EXPECT_EQ(unchanged.GetVolumeCount(), 1U);

  auto repeated_module = *MakeShape<GGEMSBox>(5_mm);
  auto repeated_crystal = *MakeShape<GGEMSBox>(1_mm);
  auto deep_leaf = *MakeShape<GGEMSBox>(500_um);
  deep_leaf.SetMaterial(BuildBuiltInMaterial("Aluminum"));
  repeated_crystal.AddVolume(deep_leaf);
  repeated_module
    .LinearRepeater(repeated_crystal, {2U, 1U, 1U}, {4_mm, 0_mm, 0_mm})
    .SetPosition(MakePositionPM(30'000'000'000LL, 0, 0));
  auto ring_before = *MakeShape<GGEMSBox>(50_mm);
  auto ring_after = ring_before;
  ring_before.SetPosition(MakePositionPM(1'000'000'000LL, 0, 0))
    .SetRotation(0_deg, 0_deg, 90_deg)
    .CircularRepeater(repeated_module, 7U, GGEMSRepeatAxis::Z);
  ring_after.CircularRepeater(repeated_module, 7U, GGEMSRepeatAxis::Z)
    .SetPosition(MakePositionPM(1'000'000'000LL, 0, 0))
    .SetRotation(0_deg, 0_deg, 90_deg);
  auto before_pose = *MakeWorld();
  auto after_pose = *MakeWorld();
  before_pose.AddVolume(ring_before);
  after_pose.AddVolume(ring_after);
  ExpectSameCompilation(after_pose, before_pose);
  ASSERT_EQ(after_pose.GetVolumeCount(), 36U);
  EXPECT_EQ(after_pose.BuildRecord().hierarchy_depth, 4U);
  auto const ring_links = after_pose.BuildOccurrenceRecords();
  for (std::uint32_t index = 0U; index < 7U; ++index) {
    auto const module_id = 2U + (5U * index);
    EXPECT_EQ(ring_links[module_id - 1U].parent_volume_id, 1U);
    EXPECT_EQ(ring_links[module_id].parent_volume_id, module_id);
    EXPECT_EQ(ring_links[module_id + 1U].parent_volume_id, module_id + 1U);
    EXPECT_EQ(ring_links[module_id + 2U].parent_volume_id, module_id);
    EXPECT_EQ(ring_links[module_id + 3U].parent_volume_id, module_id + 3U);
    EXPECT_EQ(after_pose.GetVolumeMaterial(module_id + 1U)->GetName(),
              "Aluminum");
    EXPECT_EQ(after_pose.GetVolumeMaterial(module_id + 3U)->GetName(),
              "Aluminum");
  }
}

// The same two operations dispatch every admitted analytical family without
// introducing a shape-specific authoring path.
TEST(GGEMSGeometryAttachments, BothRepeatersAcceptAllEightAnalyticalFamilies) {
  auto const check = []<typename Shape> -> void {
    for (bool circular : {false, true}) {
      SCOPED_TRACE(circular);
      auto mother = *MakeShape<GGEMSBox>(40_mm);
      auto child = *MakeShape<Shape>(1_mm);
      child.SetPosition(MakePositionPM(20'000'000'000LL, 0, 0));
      if (circular) {
        mother.CircularRepeater(child, 7U, GGEMSRepeatAxis::Z);
      } else {
        mother.LinearRepeater(child, {2U, 1U, 1U}, {4_mm, 0_mm, 0_mm});
      }
      auto world = *MakeWorld();
      world.AddVolume(mother);
      EXPECT_EQ(world.GetVolumeCount(), circular ? 8U : 3U);
      auto const kind = world.BuildAnalyticVolumeRecord(0U, 1U).kind;
      for (std::size_t index = 2U; index < world.GetVolumeCount(); ++index) {
        EXPECT_EQ(world.BuildAnalyticVolumeRecord(0U, index).kind, kind);
      }
    }
  };
  check.template operator()<GGEMSBox>();
  check.template operator()<GGEMSSphere>();
  check.template operator()<GGEMSTubs>();
  check.template operator()<GGEMSCons>();
  check.template operator()<GGEMSPolyhedra>();
  check.template operator()<GGEMSEllipsoid>();
  check.template operator()<GGEMSTrd>();
  check.template operator()<GGEMSTrap>();
}
