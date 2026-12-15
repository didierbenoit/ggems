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
 * \brief Checks profiler lifecycle and native event time conversion.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

#ifdef __APPLE__
#include <mach/kern_return.h>
#include <mach/mach_time.h>
#endif

#include <gtest/gtest.h>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/opencl/GGEMSOpenCL.hh"
#include "GGEMS/opencl/GGEMSOpenCLContext.hh"
#include "GGEMS/opencl/GGEMSOpenCLExternal.hh"
#include "GGEMS/opencl/GGEMSOpenCLKernel.hh"
#include "GGEMS/opencl/GGEMSOpenCLProfiler.hh"
#include "GGEMS/opencl/GGEMSOpenCLUtils.hh"
#include "GGEMS/opencl/detail/GGEMSOpenCLProfiling.hh"
#include "GGEMSOpenCLDeviceInventory.hh"
#include "GGEMSOpenCLFrameworkProbe.hh"

namespace {

constexpr std::size_t k_value_count{4U};

using ggems::ocl::detail::MakeKernelTiming;
using ggems::ocl::detail::ProfilingSample;
using ggems::ocl::detail::ProfilingTimebase;
using ggems::ocl::detail::SelectProfilingTimebase;
using ggems::test::GetOpenCLFrameworkProbeRoot;
using ggems::test::k_opencl_framework_probe_name;

constexpr ProfilingTimebase k_mach{.numer = 5U, .denom = 2U};

// Unrelated host and device epochs, with two 2,000 ns separations.
constexpr std::array<ProfilingSample, 3U> k_markers{
  {
    {.before_ns = 100U, .finished_ns = 110U, .queued = 90'000U, .end = 90'002U},
    {
      .before_ns = 2'100U,
      .finished_ns = 2'110U,
      .queued = 90'800U,
      .end = 90'802U,
    },
    {
      .before_ns = 4'100U,
      .finished_ns = 4'110U,
      .queued = 91'600U,
      .end = 91'602U,
    },
  },
};

} // namespace

// Start, stop, and reset expose coherent measurements without requiring clock
// delays.
TEST(GGEMSOpenCLProfilerTest,
     MaintainsHostMeasurementStateWithoutTimingAssumptions) {
  ggems::ocl::GGEMSOpenCLProfiler profiler;

  EXPECT_FALSE(profiler.IsRunning());
  EXPECT_FALSE(profiler.HasMeasurement());
  EXPECT_FALSE(profiler.HasKernelTiming());
  EXPECT_EQ(profiler.GetElapsedTime().value, 0U);
  EXPECT_EQ(profiler.GetKernelTime().value, 0U);
  EXPECT_EQ(profiler.GetCommandTime().value, 0U);
  EXPECT_DOUBLE_EQ(profiler.ComputeRatePerSecond(1U), 0.0);
  EXPECT_DOUBLE_EQ(profiler.ComputeKernelRatePerSecond(1U), 0.0);

  profiler.Stop();
  EXPECT_FALSE(profiler.HasMeasurement());

  profiler.Start();
  EXPECT_TRUE(profiler.IsRunning());
  EXPECT_FALSE(profiler.HasMeasurement());
  EXPECT_THROW(profiler.RecordKernelEvent(cl::Event{}),
               ggems::core::GGEMSFatal);

  profiler.Stop();
  EXPECT_FALSE(profiler.IsRunning());
  EXPECT_TRUE(profiler.HasMeasurement());

  auto const elapsed_after_stop = profiler.GetElapsedTime();
  profiler.Stop();
  EXPECT_EQ(profiler.GetElapsedTime().value, elapsed_after_stop.value);
  EXPECT_DOUBLE_EQ(profiler.ComputeRatePerSecond(0U), 0.0);

  profiler.Start();
  EXPECT_TRUE(profiler.IsRunning());
  EXPECT_FALSE(profiler.HasMeasurement());
  EXPECT_FALSE(profiler.HasKernelTiming());

  profiler.Reset();
  EXPECT_FALSE(profiler.IsRunning());
  EXPECT_FALSE(profiler.HasMeasurement());
  EXPECT_FALSE(profiler.HasKernelTiming());
  EXPECT_EQ(profiler.GetElapsedTime().value, 0U);
}

// =============================================================================
// =============================================================================

TEST(GGEMSOpenCLProfilerTest, SelectsIndependentDevicePeriodsFromMarkerBounds) {
  auto standard = k_markers;
  standard.at(1U).queued = 92'000U;
  standard.at(1U).end = 92'002U;
  standard.at(2U).queued = 94'000U;
  standard.at(2U).end = 94'002U;

  auto const ticks = SelectProfilingTimebase(k_mach, k_markers, 1U);
  auto const nanoseconds = SelectProfilingTimebase(k_mach, standard, 1U);
  ASSERT_TRUE(ticks);
  ASSERT_TRUE(nanoseconds);
  EXPECT_EQ(ticks->numer, 5U);
  EXPECT_EQ(ticks->denom, 2U);
  EXPECT_EQ(nanoseconds->numer, 1U);
  EXPECT_EQ(nanoseconds->denom, 1U);

  auto const equivalent =
    SelectProfilingTimebase({.numer = 7U, .denom = 7U}, {}, 0U);
  ASSERT_TRUE(equivalent);
  EXPECT_EQ(equivalent->numer, 1U);
  EXPECT_EQ(equivalent->denom, 1U);
}

TEST(GGEMSOpenCLProfilerTest, RejectsAmbiguousAndConflictingClocks) {
  // Coarse granularity admits both periods.
  EXPECT_FALSE(SelectProfilingTimebase(k_mach, k_markers, 2'000U));

  auto conflicting = k_markers;
  conflicting.at(2U).queued = 92'800U;
  conflicting.at(2U).end = 92'802U;
  EXPECT_FALSE(SelectProfilingTimebase(k_mach, conflicting, 1U));

  // Neither candidate explains the separated readings.
  EXPECT_FALSE(SelectProfilingTimebase({.numer = 3U}, k_markers, 1U));
}

TEST(GGEMSOpenCLProfilerTest, RejectsInvalidOrOverflowingClockBounds) {
  EXPECT_FALSE(SelectProfilingTimebase({.numer = 0U}, k_markers, 1U));
  EXPECT_FALSE(SelectProfilingTimebase({.denom = 0U}, k_markers, 1U));
  EXPECT_FALSE(SelectProfilingTimebase(k_mach, k_markers, 0U));

  auto samples = k_markers;
  samples.at(1U).finished_ns = samples.at(1U).before_ns - 1U;
  EXPECT_FALSE(SelectProfilingTimebase(k_mach, samples, 1U));
  samples = k_markers;
  samples.at(1U).end = samples.at(1U).queued - 1U;
  EXPECT_FALSE(SelectProfilingTimebase(k_mach, samples, 1U));
  samples = k_markers;
  samples.at(1U).queued = samples.at(0U).end;
  EXPECT_FALSE(SelectProfilingTimebase(k_mach, samples, 1U));

  constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
  samples = k_markers;
  samples.at(2U).end = maximum;
  EXPECT_FALSE(SelectProfilingTimebase(k_mach, samples, 1U));
  samples = k_markers;
  samples.at(2U).finished_ns = maximum;
  EXPECT_FALSE(SelectProfilingTimebase(k_mach, samples, 100U));
  EXPECT_FALSE(SelectProfilingTimebase(k_mach, k_markers, maximum));
}

TEST(GGEMSOpenCLProfilerTest, PreservesNanosecondsAndZeroDurations) {
  auto const timing = MakeKernelTiming({7U, 9U, 11U, 11U}, {});
  ASSERT_TRUE(timing.valid);
  EXPECT_EQ(timing.time_queued.value, 7'000U);
  EXPECT_EQ(timing.time_submit.value, 9'000U);
  EXPECT_EQ(timing.time_start.value, 11'000U);
  EXPECT_EQ(timing.time_end.value, 11'000U);
  EXPECT_EQ(timing.command_time.value, 4'000U);
  EXPECT_EQ(timing.kernel_time.value, 0U);
}

TEST(GGEMSOpenCLProfilerTest, RoundsRawDifferencesOnlyOnce) {
  auto const timing =
    MakeKernelTiming({0U, 1U, 1U, 2U}, {.numer = 7U, .denom = 3U});
  EXPECT_EQ(timing.time_submit.value, 2'333U);
  EXPECT_EQ(timing.time_start.value, 2'333U);
  EXPECT_EQ(timing.time_end.value, 4'667U);
  EXPECT_EQ(timing.command_time.value, 4'667U);
  EXPECT_EQ(timing.kernel_time.value, 2'333U);
}

TEST(GGEMSOpenCLProfilerTest, SaturatesIndependentlyAndPreservesSmallDeltas) {
  constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
  auto const timing = MakeKernelTiming(
    {maximum - 3U, maximum - 2U, maximum - 1U, maximum}, {.denom = 16U});
  ASSERT_TRUE(timing.valid);
  EXPECT_EQ(timing.time_queued.value, maximum);
  EXPECT_EQ(timing.time_submit.value, maximum);
  EXPECT_EQ(timing.time_start.value, maximum);
  EXPECT_EQ(timing.time_end.value, maximum);
  EXPECT_EQ(timing.command_time.value, 188U);
  EXPECT_EQ(timing.kernel_time.value, 63U);

  auto const large = MakeKernelTiming({0U, 0U, maximum - 1U, maximum},
                                      {.numer = 7U, .denom = 3U});
  EXPECT_EQ(large.command_time.value, maximum);
  EXPECT_EQ(large.kernel_time.value, 2'333U);

  // The product with 1,000 would overflow before division.
  auto const wide =
    MakeKernelTiming({0U, 0U, 0U, maximum},
                     {.denom = std::numeric_limits<std::uint32_t>::max()});
  EXPECT_EQ(wide.kernel_time.value, 4'294'967'297'000ULL);
}

TEST(GGEMSOpenCLProfilerTest, RejectsDecreasingRawTimestampsBeforeSaturation) {
  constexpr auto last = std::numeric_limits<std::uint64_t>::max();
  using ggems::core::GGEMSRecoverable;
  EXPECT_THROW((void)MakeKernelTiming({last, last - 1U, last, last}, {}),
               GGEMSRecoverable);
  EXPECT_THROW((void)MakeKernelTiming({last, last, last - 1U, last}, {}),
               GGEMSRecoverable);
  EXPECT_THROW((void)MakeKernelTiming({last, last, last, last - 1U}, {}),
               GGEMSRecoverable);
}

// Check the selected device independently of host measurements.
TEST(GGEMSOpenCLProfilerTest, RecordsOrderedKernelTimestampsOnSelectedDevice) {
  auto const probe_root = GetOpenCLFrameworkProbeRoot();
  std::string const probe_name{k_opencl_framework_probe_name};

  auto const &context = ggems::test::GetSelectedOpenCLContext();
  auto const &program =
    ggems::ocl::GGEMSOpenCL::GetInstance().GetOrCreateProgram(
      context, probe_root, probe_name);

  ggems::ocl::GGEMSOpenCLKernel kernel{
    context, program.CreateKernel(probe_name), probe_name};

  std::array<cl_uint, k_value_count> values{1U, 2U, 3U, 4U};
  cl_int error{CL_SUCCESS};
  cl::Buffer buffer(context.GetContextNative(),
                    CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, sizeof(values),
                    values.data(), &error);
  ggems::ocl::CheckCLError(error, "Failed to create profiler probe buffer.");

  kernel.SetArg(0U, buffer);
  kernel.SetArg(1U, cl_uint{1U});

  ggems::ocl::GGEMSOpenCLProfiler profiler;
  auto const event = kernel.RunAndGetEvent({k_value_count}, {1U});
  profiler.RecordKernelEvent(event);

  EXPECT_FALSE(profiler.HasMeasurement());
  ASSERT_TRUE(profiler.HasKernelTiming());

  auto const timing = profiler.GetKernelTiming();
  EXPECT_LE(timing.time_queued.value, timing.time_submit.value);
  EXPECT_LE(timing.time_submit.value, timing.time_start.value);
  EXPECT_LE(timing.time_start.value, timing.time_end.value);
  EXPECT_GE(timing.command_time.value, timing.kernel_time.value);
  auto const queued =
    event.getProfilingInfo<CL_PROFILING_COMMAND_QUEUED>(&error);
  ASSERT_EQ(error, CL_SUCCESS);
  auto const submitted =
    event.getProfilingInfo<CL_PROFILING_COMMAND_SUBMIT>(&error);
  ASSERT_EQ(error, CL_SUCCESS);
  auto const started =
    event.getProfilingInfo<CL_PROFILING_COMMAND_START>(&error);
  ASSERT_EQ(error, CL_SUCCESS);
  auto const ended = event.getProfilingInfo<CL_PROFILING_COMMAND_END>(&error);
  ASSERT_EQ(error, CL_SUCCESS);

  ASSERT_LE(queued, submitted);
  ASSERT_LE(submitted, started);
  ASSERT_LE(started, ended);

  // Every reading and raw difference must use the same admissible clock.
  // Independent separated launches verify which period applies on hardware.
  auto const matches = [&](auto const &expected_ps) -> bool {
    return timing.time_queued.value == expected_ps(queued) &&
           timing.time_submit.value == expected_ps(submitted) &&
           timing.time_start.value == expected_ps(started) &&
           timing.time_end.value == expected_ps(ended) &&
           profiler.GetCommandTime().value == expected_ps(ended - queued) &&
           profiler.GetKernelTime().value == expected_ps(ended - started);
  };
  auto const matches_ns = matches([](cl_ulong raw) -> std::uint64_t {
    constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
    return raw > maximum / 1'000U ? maximum : raw * 1'000U;
  });
#ifdef __APPLE__
  if (!matches_ns) {
    mach_timebase_info_data_t base{};
    ASSERT_EQ(mach_timebase_info(&base), KERN_SUCCESS);
    ASSERT_NE(base.numer, 0U);
    ASSERT_NE(base.denom, 0U);
    EXPECT_TRUE(matches([base](cl_ulong raw) -> std::uint64_t {
      constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
      auto const product = static_cast<__uint128_t>(raw) * base.numer * 1'000U;
      auto const rounded = (product + (base.denom / 2U)) / base.denom;
      return rounded > maximum ? maximum : static_cast<std::uint64_t>(rounded);
    }));
  }
#else
  EXPECT_TRUE(matches_ns);
#endif
  auto const kernel_ps = profiler.GetKernelTime().value;
  auto const seconds = static_cast<double>(kernel_ps) / 1.0e12;
  EXPECT_DOUBLE_EQ(profiler.GetKernelSeconds(), seconds);
  EXPECT_DOUBLE_EQ(profiler.ComputeKernelRatePerSecond(k_value_count),
                   kernel_ps == 0U ? 0.0 : k_value_count / seconds);

  EXPECT_THROW(profiler.RecordKernelEvent(cl::Event{}),
               ggems::core::GGEMSFatal);
  EXPECT_TRUE(profiler.HasKernelTiming());
  EXPECT_EQ(profiler.GetKernelTiming().time_queued, timing.time_queued);
  EXPECT_EQ(profiler.GetKernelTiming().time_submit, timing.time_submit);
  EXPECT_EQ(profiler.GetKernelTiming().time_start, timing.time_start);
  EXPECT_EQ(profiler.GetKernelTiming().time_end, timing.time_end);
  EXPECT_EQ(profiler.GetCommandTime(), timing.command_time);
  EXPECT_EQ(profiler.GetKernelTime(), timing.kernel_time);
  EXPECT_DOUBLE_EQ(profiler.GetElapsedSeconds(), 0.0);
  EXPECT_DOUBLE_EQ(profiler.ComputeKernelRatePerSecond(0U), 0.0);
}
