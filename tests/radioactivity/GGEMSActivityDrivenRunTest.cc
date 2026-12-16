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
 * \brief Checks activity driven run behavior and observable contracts.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "GGEMSOpenCLDeviceInventory.hh"

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/GGEMSRun.hh"
#include "GGEMS/geometry/GGEMSBox.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/materials/builtins/GGEMSBuiltInMaterials.hh"
#include "GGEMS/observer/GGEMSObserverRecord.hh"
#include "GGEMS/observer/GGEMSObserverTypes.hh"
#include "GGEMS/observer/GGEMSTransportObserver.hh"
#include "GGEMS/particles/GGEMSParticleTypes.hh"
#include "GGEMS/radioactivity/GGEMSRadionuclideDefinition.hh"
#include "GGEMS/radioactivity/GGEMSRadionuclideEmission.hh"
#include "GGEMS/radioactivity/builtins/GGEMSBuiltInRadionuclides.hh"
#include "GGEMS/random/GGEMSRandom.hh"
#include "GGEMS/sources/GGEMSEnergyDistribution.hh"
#include "GGEMS/sources/GGEMSSourcePopulationPlan.hh"
#include "GGEMS/sources/GGEMSSource.hh"
#include "GGEMS/sources/GGEMSSourceRunSnapshot.hh"
#include "GGEMS/units/GGEMSActivityUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"
#include "GGEMS/units/GGEMSUnitConversion.hh"
#include "GGEMS/opencl/GGEMSOpenCL.hh"

namespace {

constexpr std::uint64_t k_second_ps{1'000'000'000'000ULL};
constexpr std::uint64_t k_mono_energy_micro_eV{123'456'789'000ULL};
constexpr long double k_activity_bq{512.0L};

constexpr std::uint32_t k_source_record_kind =
  ggems::core::observer::ToKernelObserverRecordKind(
    ggems::core::observer::GGEMSObserverRecordKind::Source);

// =============================================================================
// =============================================================================

[[nodiscard]] auto MakeRandom()
  -> std::shared_ptr<ggems::core::random::GGEMSRandom> {
  auto random = std::make_shared<ggems::core::random::GGEMSRandom>();
  random->SetEngine("philox");
  random->SetSeed(0x1259'7A31'B460'D8EFULL);
  return random;
}

// =============================================================================
// =============================================================================

[[nodiscard]] auto MakeMonoRadionuclide() -> std::shared_ptr<
  ggems::core::radioactivity::GGEMSRadionuclideDefinition const> {
  using ggems::core::particles::GGEMSParticleType;
  using ggems::core::radioactivity::GGEMSRadionuclideDefinition;
  using ggems::core::radioactivity::GGEMSRadionuclideEmission;
  using ggems::core::sources::GGEMSEnergyDistribution;

  std::vector<GGEMSRadionuclideEmission> emissions;
  emissions.emplace_back(
    GGEMSParticleType::Gamma, 1.0L,
    GGEMSEnergyDistribution::BuildMono(k_mono_energy_micro_eV));

  return std::make_shared<GGEMSRadionuclideDefinition const>(
    "ActivityDrivenRunTest", 1.0e9L, std::move(emissions));
}

// =============================================================================
// =============================================================================

[[nodiscard]] auto MakeActivitySource(
  std::shared_ptr<ggems::core::radioactivity::GGEMSRadionuclideDefinition const>
    radionuclide,
  long double activity_bq = k_activity_bq)
  -> std::shared_ptr<ggems::core::sources::GGEMSSource> {
  auto source = std::make_shared<ggems::core::sources::GGEMSSource>();
  source->SetRadionuclide(
    std::move(radionuclide),
    ggems::units::MakeQuantity<ggems::units::Activity>(activity_bq, "Bq")
      .value(),
    0ULL);
  return source;
}

// =============================================================================
// =============================================================================

[[nodiscard]] auto MakeObserver()
  -> std::shared_ptr<ggems::core::observer::GGEMSTransportObserver> {
  auto observer =
    std::make_shared<ggems::core::observer::GGEMSTransportObserver>();
  observer->CaptureFirstPrimaries(std::numeric_limits<std::uint32_t>::max());
  return observer;
}

// =============================================================================
// =============================================================================

[[nodiscard]] auto GetSortedSourceRecords(
  ggems::core::observer::GGEMSTransportObserver const &observer)
  -> std::vector<ggems::core::observer::GGEMSObserverRecord> {
  std::vector<ggems::core::observer::GGEMSObserverRecord> source_records;

  for (auto const &record : observer.GetRecords()) {
    if (record.record_kind == k_source_record_kind) {
      source_records.push_back(record);
    }
  }

  std::ranges::sort(source_records,
                    [](auto const &lhs, auto const &rhs) -> bool {
                      return lhs.global_primary_id < rhs.global_primary_id;
                    });
  return source_records;
}

// =============================================================================
// =============================================================================

class GGEMSActivityDrivenRunTest : public ::testing::Test {
protected:
  auto SetUp() -> void override {
    auto &opencl = ggems::ocl::GGEMSOpenCL::GetInstance();
    saved_worker_count_ = opencl.GetWorkerCount();
    opencl.SetWorkerCount(64U);
  }

  auto TearDown() -> void override {
    ggems::ocl::GGEMSOpenCL::GetInstance().SetWorkerCount(saved_worker_count_);
  }

  std::uint32_t saved_worker_count_{0U};

  static auto SetUpTestSuite() -> void {
    static_cast<void>(ggems::test::GetSelectedOpenCLContext());
  }
};

} // namespace

// =============================================================================
// =============================================================================

// Packed source ranges must retain every slot and preserve exact counts and
// ownership.
TEST_F(GGEMSActivityDrivenRunTest,
       RetriesDuplicateActivitySourceSlotsAfterInvalidReferenceTime) {
  auto radionuclide = MakeMonoRadionuclide();
  auto source = MakeActivitySource(radionuclide);
  source->SetRadionuclide(
    radionuclide,
    ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
      .value(),
    3ULL * k_second_ps);

  ggems::core::GGEMSRun run{};
  run.SetRandom(MakeRandom());
  run.AddSource(source);
  run.AddSource(source);
  run.SetTimePicoSecond(2ULL * k_second_ps, 3ULL * k_second_ps, k_second_ps);

  EXPECT_THROW(run.Initialize(), ggems::core::GGEMSExceptionBase);

  EXPECT_NO_THROW(source->SetRadionuclide(
    radionuclide,
    ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
      .value(),
    k_second_ps));

  ASSERT_NO_THROW(run.Initialize());

  auto const &configuration =
    source->BuildActivityDrivenPopulationConfiguration();
  EXPECT_EQ(configuration.radionuclide, radionuclide);
  EXPECT_EQ(
    configuration.activity_at_reference_time,
    ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
      .value());
  EXPECT_EQ(configuration.reference_time_ps, k_second_ps);
}

// =============================================================================
// =============================================================================

// Canonical energy quanta and table-free monochromatic sampling must remain
// exact.
TEST_F(GGEMSActivityDrivenRunTest,
       InitializesFinalizesAndKeepsIdsMonotoneAcrossResetTime) {
  auto radionuclide = MakeMonoRadionuclide();
  auto source = MakeActivitySource(radionuclide);
  auto observer = MakeObserver();
  auto random = MakeRandom();

  std::vector<std::shared_ptr<ggems::core::sources::GGEMSSource>>
    reference_sources{MakeActivitySource(radionuclide)};
  auto reference_random = MakeRandom();
  ggems::core::sources::GGEMSSourcePopulationPlanner reference_planner{
    reference_sources, *reference_random};
  auto reference_first = reference_planner.BuildCandidate(
    {.start_ps = 0ULL, .stop_ps = k_second_ps});
  std::uint64_t const expected_first_count =
    reference_first.GetPlan().GetTotalPrimaryCount();
  reference_planner.CommitCandidate(reference_first);
  auto reference_second = reference_planner.BuildCandidate(
    {.start_ps = k_second_ps, .stop_ps = 2ULL * k_second_ps});
  std::uint64_t const expected_second_count =
    reference_second.GetPlan().GetTotalPrimaryCount();
  reference_planner.CommitCandidate(reference_second);
  auto reference_after_reset = reference_planner.BuildCandidate(
    {.start_ps = 0ULL, .stop_ps = k_second_ps});
  std::uint64_t const expected_after_reset_count =
    reference_after_reset.GetPlan().GetTotalPrimaryCount();

  ggems::core::GGEMSRun run{};
  run.SetRandom(random);
  run.AddSource(source);
  run.SetObserver(observer);
  run.SetTimePicoSecond(0ULL, 3ULL * k_second_ps, k_second_ps);

  ASSERT_NO_THROW(run.Initialize());

  EXPECT_THROW(
    source->SetRadionuclide(
      radionuclide,
      ggems::units::MakeQuantity<ggems::units::Activity>(k_activity_bq, "Bq")
        .value(),
      0ULL),
    ggems::core::GGEMSExceptionBase);
  EXPECT_THROW(source->SetCountDrivenPopulation(1ULL),
               ggems::core::GGEMSExceptionBase);

  ASSERT_NO_THROW(run.Run());
  auto const first_snapshot = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(first_snapshot.has_value());
  ASSERT_GT(first_snapshot->GetTotalPrimaryCount(), 0ULL);
  EXPECT_EQ(first_snapshot->GetTotalPrimaryCount(), expected_first_count);
  ASSERT_EQ(first_snapshot->GetRecords().size(), 1U);
  ASSERT_EQ(first_snapshot->GetRanges().size(), 1U);
  EXPECT_EQ(first_snapshot->GetRecords()[0U].time_start_ps, 0ULL);
  EXPECT_EQ(first_snapshot->GetRecords()[0U].time_stop_ps, k_second_ps);

  auto const first_source_records = GetSortedSourceRecords(*observer);
  ASSERT_EQ(first_source_records.size(),
            static_cast<std::size_t>(first_snapshot->GetTotalPrimaryCount()));
  EXPECT_EQ(first_source_records.front().run_id, 0ULL);
  EXPECT_EQ(first_source_records.front().global_primary_id, 0ULL);
  EXPECT_EQ(observer->GetOverflowCount(), 0U);

  ASSERT_NO_THROW(run.Run());
  auto const second_snapshot = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(second_snapshot.has_value());
  ASSERT_GT(second_snapshot->GetTotalPrimaryCount(), 0ULL);
  EXPECT_EQ(second_snapshot->GetTotalPrimaryCount(), expected_second_count);
  ASSERT_EQ(second_snapshot->GetRecords().size(), 1U);
  EXPECT_EQ(second_snapshot->GetRecords()[0U].time_start_ps, k_second_ps);
  EXPECT_EQ(second_snapshot->GetRecords()[0U].time_stop_ps, 2ULL * k_second_ps);

  auto const second_source_records = GetSortedSourceRecords(*observer);
  ASSERT_EQ(second_source_records.size(),
            static_cast<std::size_t>(second_snapshot->GetTotalPrimaryCount()));
  EXPECT_EQ(second_source_records.front().run_id, 1ULL);
  EXPECT_EQ(second_source_records.front().global_primary_id,
            first_snapshot->GetTotalPrimaryCount());
  EXPECT_EQ(run.GetCurrentTimePicoSecond(), 2ULL * k_second_ps);

  ASSERT_NO_THROW(run.ResetTime());
  EXPECT_EQ(run.GetCurrentTimePicoSecond(), 0ULL);

  auto const snapshot_after_reset = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(snapshot_after_reset.has_value());
  ASSERT_EQ(snapshot_after_reset->GetRecords().size(), 1U);
  EXPECT_EQ(snapshot_after_reset->GetRecords()[0U].time_start_ps, k_second_ps);
  EXPECT_EQ(snapshot_after_reset->GetRecords()[0U].time_stop_ps,
            2ULL * k_second_ps);

  ASSERT_NO_THROW(run.Run());
  auto const reset_snapshot = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(reset_snapshot.has_value());
  ASSERT_GT(reset_snapshot->GetTotalPrimaryCount(), 0ULL);
  EXPECT_EQ(reset_snapshot->GetTotalPrimaryCount(), expected_after_reset_count);
  ASSERT_EQ(reset_snapshot->GetRecords().size(), 1U);
  EXPECT_EQ(reset_snapshot->GetRecords()[0U].time_start_ps, 0ULL);
  EXPECT_EQ(reset_snapshot->GetRecords()[0U].time_stop_ps, k_second_ps);

  auto const reset_source_records = GetSortedSourceRecords(*observer);
  ASSERT_EQ(reset_source_records.size(),
            static_cast<std::size_t>(reset_snapshot->GetTotalPrimaryCount()));
  EXPECT_EQ(reset_source_records.front().run_id, 2ULL);
  EXPECT_EQ(reset_source_records.front().global_primary_id,
            first_snapshot->GetTotalPrimaryCount() +
              second_snapshot->GetTotalPrimaryCount());
}

// =============================================================================
// =============================================================================

// A valid empty or zero-valued configuration must retain its explicit state
// and boundaries.
TEST_F(GGEMSActivityDrivenRunTest,
       EmptyWindowCommitsPlannerAndAdvancesWithoutConsumingPrimaryIds) {
  constexpr std::uint64_t k_empty_then_non_empty_seed{2ULL};
  constexpr long double k_empty_then_non_empty_activity_bq{1.0L};

  auto radionuclide = MakeMonoRadionuclide();
  auto activity_source =
    MakeActivitySource(radionuclide, k_empty_then_non_empty_activity_bq);
  auto count_source = std::make_shared<ggems::core::sources::GGEMSSource>();
  count_source->SetPrimaryCount(0ULL).SetEnergyMicroElectronVolt(
    k_mono_energy_micro_eV);
  auto observer = MakeObserver();
  auto random = MakeRandom();
  random->SetSeed(k_empty_then_non_empty_seed);

  std::vector<std::shared_ptr<ggems::core::sources::GGEMSSource>>
    reference_sources{
      MakeActivitySource(radionuclide, k_empty_then_non_empty_activity_bq),
    };
  auto reference_random = MakeRandom();
  reference_random->SetSeed(k_empty_then_non_empty_seed);
  ggems::core::sources::GGEMSSourcePopulationPlanner reference_planner{
    reference_sources, *reference_random};

  auto reference_first = reference_planner.BuildCandidate(
    {.start_ps = 0ULL, .stop_ps = k_second_ps});
  auto reference_second_without_commit = reference_planner.BuildCandidate(
    {.start_ps = k_second_ps, .stop_ps = 2ULL * k_second_ps});
  ASSERT_EQ(reference_first.GetPlan().GetTotalPrimaryCount(), 0ULL);
  ASSERT_EQ(reference_second_without_commit.GetPlan().GetTotalPrimaryCount(),
            0ULL);

  reference_planner.CommitCandidate(reference_first);
  auto reference_second_after_commit = reference_planner.BuildCandidate(
    {.start_ps = k_second_ps, .stop_ps = 2ULL * k_second_ps});
  std::uint64_t const expected_activity_primary_count =
    reference_second_after_commit.GetPlan().GetTotalPrimaryCount();
  ASSERT_EQ(expected_activity_primary_count, 2ULL);

  ggems::core::GGEMSRun run{};
  run.SetRandom(random);
  run.AddSource(activity_source);
  run.AddSource(count_source);
  run.SetObserver(observer);
  run.SetTimePicoSecond(0ULL, 2ULL * k_second_ps, k_second_ps);

  ASSERT_NO_THROW(run.Initialize());
  ASSERT_NO_THROW(run.Run());

  EXPECT_EQ(run.GetCurrentTimePicoSecond(), k_second_ps);
  EXPECT_TRUE(observer->GetRecords().empty());
  EXPECT_EQ(observer->GetCapturedPrimaryCount(), 0U);

  auto const empty_snapshot = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(empty_snapshot.has_value());
  ASSERT_EQ(empty_snapshot->GetRecords().size(), 2U);
  ASSERT_EQ(empty_snapshot->GetRanges().size(), 2U);
  EXPECT_EQ(empty_snapshot->GetTotalPrimaryCount(), 0ULL);
  EXPECT_EQ(empty_snapshot->GetRanges()[0U].primary_count, 0ULL);
  EXPECT_EQ(empty_snapshot->GetRanges()[1U].primary_count, 0ULL);
  EXPECT_EQ(empty_snapshot->GetRecords()[0U].time_start_ps, 0ULL);
  EXPECT_EQ(empty_snapshot->GetRecords()[0U].time_stop_ps, k_second_ps);
  auto const empty_capture = run.CaptureLastRun();

  ASSERT_NO_THROW(count_source->SetPrimaryCount(1ULL));
  ASSERT_NO_THROW(run.Run());

  auto const second_snapshot = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(second_snapshot.has_value());
  ASSERT_EQ(second_snapshot->GetRanges().size(), 2U);
  EXPECT_EQ(second_snapshot->GetRanges()[0U].primary_count,
            expected_activity_primary_count);
  EXPECT_EQ(second_snapshot->GetRanges()[1U].primary_count, 1ULL);
  EXPECT_EQ(second_snapshot->GetTotalPrimaryCount(),
            expected_activity_primary_count + 1ULL);

  auto const source_records = GetSortedSourceRecords(*observer);
  ASSERT_EQ(source_records.size(),
            static_cast<std::size_t>(expected_activity_primary_count + 1ULL));
  EXPECT_EQ(source_records.front().run_id, 1ULL);
  EXPECT_EQ(source_records.front().global_primary_id, 0ULL);
  EXPECT_EQ(source_records.front().source_index, 0U);
  EXPECT_EQ(source_records.back().run_id, 1ULL);
  EXPECT_EQ(source_records.back().global_primary_id,
            expected_activity_primary_count);
  EXPECT_EQ(source_records.back().source_index, 1U);
  EXPECT_EQ(run.GetCurrentTimePicoSecond(), 2ULL * k_second_ps);
  EXPECT_EQ(empty_capture.run_id, 0U);
  EXPECT_TRUE(empty_capture.scheduled);
  EXPECT_TRUE(empty_capture.observer_records.empty());
  EXPECT_EQ(empty_capture.sources.GetTotalPrimaryCount(), 0U);
  EXPECT_EQ(empty_capture.sources.GetTimeWindow(),
            (ggems::core::GGEMSTimeWindow{0U, k_second_ps}));
  EXPECT_EQ(empty_capture.sources.GetRadionuclideDefinitions().at(0),
            radionuclide);
}

// =============================================================================
// =============================================================================

// Preflight rejection must leave the last committed run state intact.
TEST_F(GGEMSActivityDrivenRunTest,
       PreflightFailurePreservesPlannerSnapshotObserverClockAndIds) {
  auto radionuclide = MakeMonoRadionuclide();
  auto source = MakeActivitySource(radionuclide);
  auto observer = MakeObserver();

  ggems::core::GGEMSRun run{};
  run.SetRandom(MakeRandom());
  run.AddSource(source);
  run.SetObserver(observer);
  run.SetTimePicoSecond(0ULL, 3ULL * k_second_ps, k_second_ps);

  ASSERT_NO_THROW(run.Initialize());
  ASSERT_NO_THROW(run.Run());

  auto const first_snapshot = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(first_snapshot.has_value());
  ASSERT_GT(first_snapshot->GetTotalPrimaryCount(), 0ULL);
  ASSERT_EQ(first_snapshot->GetRecords().size(), 1U);
  std::string const first_observer_dump = observer->BuildDump();

  observer->CaptureFirstPrimaries(0U).CapturePrimary(
    0U, std::numeric_limits<std::uint64_t>::max());

  EXPECT_THROW(run.Run(), ggems::core::GGEMSExceptionBase);
  EXPECT_EQ(run.GetCurrentTimePicoSecond(), k_second_ps);
  EXPECT_EQ(observer->BuildDump(), first_observer_dump);

  auto const snapshot_after_failure = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(snapshot_after_failure.has_value());
  ASSERT_EQ(snapshot_after_failure->GetRecords().size(), 1U);
  EXPECT_EQ(snapshot_after_failure->GetTotalPrimaryCount(),
            first_snapshot->GetTotalPrimaryCount());
  EXPECT_EQ(snapshot_after_failure->GetRecords()[0U].time_start_ps, 0ULL);
  EXPECT_EQ(snapshot_after_failure->GetRecords()[0U].time_stop_ps, k_second_ps);

  observer->ClearCapturedPrimary().CaptureFirstPrimaries(
    std::numeric_limits<std::uint32_t>::max());
  ASSERT_NO_THROW(run.Run());

  auto const retry_snapshot = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(retry_snapshot.has_value());
  ASSERT_GT(retry_snapshot->GetTotalPrimaryCount(), 0ULL);
  ASSERT_EQ(retry_snapshot->GetRecords().size(), 1U);
  auto const retry_source_records = GetSortedSourceRecords(*observer);
  ASSERT_EQ(retry_source_records.size(),
            static_cast<std::size_t>(retry_snapshot->GetTotalPrimaryCount()));
  EXPECT_EQ(retry_source_records.front().run_id, 1ULL);
  EXPECT_EQ(retry_source_records.front().global_primary_id,
            first_snapshot->GetTotalPrimaryCount());
  EXPECT_EQ(run.GetCurrentTimePicoSecond(), 2ULL * k_second_ps);

  auto reference_source = MakeActivitySource(radionuclide);
  ggems::core::GGEMSRun reference_run{};
  reference_run.SetRandom(MakeRandom());
  reference_run.AddSource(reference_source);
  reference_run.SetTimePicoSecond(0ULL, 3ULL * k_second_ps, k_second_ps);

  ASSERT_NO_THROW(reference_run.Initialize());
  ASSERT_NO_THROW(reference_run.Run());
  ASSERT_NO_THROW(reference_run.Run());

  auto const reference_second_snapshot =
    reference_run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(reference_second_snapshot.has_value());
  ASSERT_EQ(reference_second_snapshot->GetRecords().size(), 1U);
  EXPECT_EQ(retry_snapshot->GetTotalPrimaryCount(),
            reference_second_snapshot->GetTotalPrimaryCount());
  EXPECT_EQ(reference_second_snapshot->GetRecords()[0U].time_start_ps,
            k_second_ps);
  EXPECT_EQ(reference_second_snapshot->GetRecords()[0U].time_stop_ps,
            2ULL * k_second_ps);
}

// At this Y, a continuous 30 mm flight rounds up one FP32 spacing. The three
// 10 mm segments through the Box each round back to the original Y.
TEST_F(GGEMSActivityDrivenRunTest, OverriddenF18NavigatesBoxAndRequiresWorld) {
  using namespace ggems;
  using namespace ggems::core;
  using namespace ggems::units;
  constexpr std::int64_t birth_y = 1ULL << 35U;
  auto const f18 =
    std::make_shared<radioactivity::GGEMSRadionuclideDefinition const>(
      radioactivity::builtins::BuildF18Radionuclide());
  for (bool attach_world : {false, true}) {
    auto source = MakeActivitySource(f18, 16.0L);
    source->SetPointEmission()
      .SetFixedAngularDistribution()
      .SetPositionPicoMeter(-14'000'000'000LL, birth_y, 0)
      .SetDirection(1, 0x1p-23, 0)
      .SetParticleOverride(particles::GGEMSParticleType::Aionino);
    auto observer = MakeObserver();
    GGEMSRun run;
    run.SetRandom(MakeRandom());
    run.AddSource(source);
    run.SetObserver(observer);
    run.SetTimePicoSecond(0, 2 * k_second_ps, k_second_ps);
    if (attach_world) {
      auto world = std::make_shared<geometry::GGEMSWorld>();
      world->SetSize(32_mm, 160_mm, 100_mm)
        .SetMaterial(materials::builtins::BuildBuiltInMaterial("Vacuum"));
      geometry::GGEMSBox box;
      box.SetSize(10_mm, 4_mm, 12_mm)
        .SetPosition(geometry::MakePositionPM(1'000'000'000LL, birth_y, 0))
        .SetMaterial(materials::builtins::BuildBuiltInMaterial("Water"));
      world->AddVolume(box);
      run.SetWorld(world);
    }
    ASSERT_NO_THROW(run.Initialize());
    auto const expect_preflight_failure =
      [&](std::string_view diagnostic) -> void {
      try {
        run.Run();
        FAIL() << "Expected Run preflight failure: " << diagnostic;
      } catch (GGEMSRecoverable const &error) {
        EXPECT_TRUE(std::string_view{error.what()}.contains(diagnostic))
          << error.what();
      }
    };
    if (!attach_world) {
      expect_preflight_failure("requires an explicit finite World");
      continue;
    }
    ASSERT_NO_THROW(run.Run());
    auto const snapshot = run.GetLastSourceRunSnapshot();
    ASSERT_TRUE(snapshot);
    auto const primary_count = snapshot->GetTotalPrimaryCount();
    ASSERT_GT(primary_count, 0U);
    auto const records = observer->GetRecords();
    ASSERT_EQ(records.size(), 2 * primary_count);
    std::size_t exits{};
    for (auto const &record : records) {
      EXPECT_EQ(record.particle_type, particles::ToKernelParticleType(
                                        particles::GGEMSParticleType::Aionino));
      EXPECT_EQ(record.position_valid, 1U);
      EXPECT_EQ(record.position_y_pm, birth_y);
      if (record.record_kind == k_source_record_kind) {
        EXPECT_EQ(record.position_x_pm, -14'000'000'000LL);
      } else {
        EXPECT_EQ(record.record_kind,
                  observer::ToKernelObserverRecordKind(
                    observer::GGEMSObserverRecordKind::Terminal));
        EXPECT_EQ(record.status,
                  particles::ToKernelParticleStatus(
                    particles::GGEMSParticleStatus::EscapedWorld));
        EXPECT_EQ(record.position_x_pm, 16'000'000'000LL);
        ++exits;
      }
    }
    EXPECT_EQ(exits, primary_count);
    source->SetPositionPicoMeter(17'000'000'000LL, birth_y, 0);
    expect_preflight_failure("origin lies outside the World");
    EXPECT_EQ(run.GetCurrentTimePicoSecond(), k_second_ps);
  }
}

// Only populated Aionino slots require geometry in a mixed-source Run.
TEST_F(GGEMSActivityDrivenRunTest, ZeroActivityAioninoDoesNotRequireWorld) {
  using namespace ggems::core;
  auto empty = MakeActivitySource(MakeMonoRadionuclide(), 0.0L);
  empty->SetParticleOverride(particles::GGEMSParticleType::Aionino);
  auto gamma = std::make_shared<sources::GGEMSSource>();
  gamma->SetPrimaryCount(1U).SetEmittedParticleType(
    particles::GGEMSParticleType::Gamma);

  GGEMSRun run;
  run.SetRandom(MakeRandom());
  run.AddSource(empty);
  run.AddSource(gamma);
  run.SetTimePicoSecond(0, k_second_ps, k_second_ps);
  ASSERT_NO_THROW(run.Initialize());
  ASSERT_NO_THROW(run.Run());

  auto const snapshot = run.GetLastSourceRunSnapshot();
  ASSERT_TRUE(snapshot);
  ASSERT_EQ(snapshot->GetRanges().size(), 2U);
  EXPECT_EQ(snapshot->GetRanges()[0].primary_count, 0U);
  EXPECT_EQ(snapshot->GetRanges()[1].primary_count, 1U);
  EXPECT_EQ(snapshot->GetTotalPrimaryCount(), 1U);
}
