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
 * \brief Implements host and OpenCL kernel profiling utilities.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <limits>
#include <cstdint>
#include <chrono>
#include <array>
#include <optional>

#include "GGEMS/opencl/GGEMSOpenCLUtils.hh"
#include "GGEMS/opencl/GGEMSOpenCLProfiler.hh"
#include "GGEMS/opencl/detail/GGEMSOpenCLProfiling.hh"
#include "GGEMS/opencl/GGEMSOpenCLExternal.hh"
#include "GGEMS/GGEMSException.hh"
#include "GGEMS/units/GGEMSTimeUnits.hh"
#include "GGEMS/units/GGEMSUnitConversion.hh"

namespace ggems::ocl {

namespace {

// =============================================================================
// =============================================================================

/*!
 * \brief Converts a nonnegative duration in seconds to GGEMS picoseconds.
 *
 * \param[in] seconds Duration in seconds.
 * \return Zero for negative seconds, nearest picoseconds with ties away from
 * zero for valid inputs, or uint64_t maximum on any conversion failure,
 * including a nonfinite input.
 */
auto MakeDurationFromSeconds(long double seconds) noexcept
  -> ggems::units::Duration {
  if (seconds < 0.0L) {
    return ggems::units::Duration{0U};
  }

  auto const duration =
    ggems::units::MakeQuantity<ggems::units::Duration>(seconds, "s");

  return duration.value_or(
    ggems::units::Duration{std::numeric_limits<std::uint64_t>::max()});
}

// =============================================================================
// =============================================================================

/*!
 * \brief Converts a raw timestamp or difference directly to picoseconds.
 *
 * \param[in] value Device clock count.
 * \param[in] base Positive nanoseconds per count.
 * \return Nearest picoseconds with ties rounded up, saturated at uint64_t max.
 */
[[nodiscard]] auto ProfilingTime(std::uint64_t value,
                                 detail::ProfilingTimebase base) noexcept
  -> ggems::units::Time {
  constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();

  if (base.numer == base.denom) {
    return ggems::units::MakeQuantity<ggems::units::Time>(value, "ns")
      .value_or(ggems::units::Time{maximum});
  }

  // Divide before multiplying. The remainder and numerator each fit in
  // 32 bits. Split their product again before scaling to picoseconds.
  constexpr std::uint64_t ps_per_ns{1'000U};
  auto const whole = value / base.denom;
  auto const remainder = (value % base.denom) * base.numer;
  auto const scale = ps_per_ns * base.numer;
  auto const fraction = (remainder % base.denom) * ps_per_ns;
  auto const rounded = (fraction + (base.denom / 2U)) / base.denom;
  auto const tail = ((remainder / base.denom) * ps_per_ns) + rounded;

  if (whole > (maximum - tail) / scale) {
    return ggems::units::Time{maximum};
  }

  return ggems::units::Time{(whole * scale) + tail};
}

} // namespace

// =============================================================================
// =============================================================================

auto detail::SelectProfilingTimebase(
  ProfilingTimebase mach, std::array<ProfilingSample, 3U> const &samples,
  std::uint64_t resolution_ns) noexcept -> std::optional<ProfilingTimebase> {
  if (mach.numer == 0U || mach.denom == 0U) {
    return std::nullopt;
  }

  if (mach.numer == mach.denom) {
    return ProfilingTimebase{};
  }

  constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();

  if (resolution_ns == 0U || resolution_ns > maximum / 2U) {
    return std::nullopt;
  }

  // Allow one timer quantum at each endpoint. Each pair must distinguish
  // the same period without assuming a shared host and device epoch.
  auto const margin = 2U * resolution_ns;
  for (auto const &sample : samples) {
    if (sample.before_ns >= sample.finished_ns || sample.queued > sample.end) {
      return std::nullopt;
    }
  }

  auto const uses_ticks =
    [mach, margin](ProfilingSample const &earlier,
                   ProfilingSample const &later) -> std::optional<bool> {
    if (later.before_ns <= earlier.finished_ns || later.queued <= earlier.end) {
      return std::nullopt;
    }

    auto const gap = later.before_ns - earlier.finished_ns;
    auto const span = later.finished_ns - earlier.before_ns;
    auto const inner = later.queued - earlier.end;
    auto const outer = later.end - earlier.queued;

    if (span > maximum - margin || span + margin > maximum / mach.denom ||
        outer > maximum / mach.numer) {
      return std::nullopt;
    }

    auto const lower = gap > margin ? gap - margin : 0U;
    auto const upper = span + margin;
    bool const fits_ns = lower <= inner && outer <= upper;
    bool const fits_mach = lower * mach.denom <= inner * mach.numer &&
                           outer * mach.numer <= upper * mach.denom;

    if (fits_ns == fits_mach) {
      return std::nullopt;
    }

    return fits_mach;
  };

  auto const &[first, middle, last] = samples;
  auto const ticks = uses_ticks(first, middle);

  if (!ticks.has_value() || ticks != uses_ticks(middle, last) ||
      ticks != uses_ticks(first, last)) {
    return std::nullopt;
  }

  return *ticks ? mach : ProfilingTimebase{};
}

// =============================================================================
// =============================================================================

auto detail::MakeKernelTiming(std::array<std::uint64_t, 4U> const &raw,
                              ProfilingTimebase timebase)
  -> GGEMSOpenCLKernelTiming {
  auto const &[queued, submit, start, end] = raw;

  if (queued > submit || submit > start || start > end) {
    throw ggems::core::GGEMSRecoverable(
      "Invalid OpenCL profiling timestamps ordering.");
  }

  return {
    .time_queued = ProfilingTime(queued, timebase),
    .time_submit = ProfilingTime(submit, timebase),
    .time_start = ProfilingTime(start, timebase),
    .time_end = ProfilingTime(end, timebase),
    .command_time = ProfilingTime(end - queued, timebase),
    .kernel_time = ProfilingTime(end - start, timebase),
    .valid = true,
  };
}

// =============================================================================
// =============================================================================

auto GGEMSOpenCLProfiler::Reset() noexcept -> void {
  start_ = std::chrono::steady_clock::time_point{};
  stop_ = std::chrono::steady_clock::time_point{};
  running_ = false;
  has_measurement_ = false;
  kernel_timing_ = GGEMSOpenCLKernelTiming{};
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::Start() noexcept -> void {
  start_ = std::chrono::steady_clock::now();
  stop_ = std::chrono::steady_clock::time_point{};
  running_ = true;
  has_measurement_ = false;
  kernel_timing_ = GGEMSOpenCLKernelTiming{};
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::Stop() noexcept -> void {
  if (!running_) {
    return;
  }

  stop_ = std::chrono::steady_clock::now();
  running_ = false;
  has_measurement_ = true;
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::RecordKernelEvent(cl::Event const &event) -> void {
  cl_int error{0};

  cl_ulong queued = event.getProfilingInfo<CL_PROFILING_COMMAND_QUEUED>(&error);
  CheckCLError(error, "Failed to get OpenCL command queue timestamp.");

  cl_ulong submit = event.getProfilingInfo<CL_PROFILING_COMMAND_SUBMIT>(&error);
  CheckCLError(error, "Failed to get OpenCL command submit timestamp.");

  cl_ulong start = event.getProfilingInfo<CL_PROFILING_COMMAND_START>(&error);
  CheckCLError(error, "Failed to get OpenCL command start timestamp.");

  cl_ulong end = event.getProfilingInfo<CL_PROFILING_COMMAND_END>(&error);
  CheckCLError(error, "Failed to get OpenCL command end timestamp.");

#ifdef __APPLE__
  cl_command_queue queue{};
  CheckCLError(clGetEventInfo(event(), CL_EVENT_COMMAND_QUEUE,
                              sizeof(cl_command_queue),
                              static_cast<void *>(&queue), nullptr),
               "Failed to get the profiling event queue.");
  cl_device_id device{};
  CheckCLError(clGetCommandQueueInfo(queue, CL_QUEUE_DEVICE,
                                     sizeof(cl_device_id),
                                     static_cast<void *>(&device), nullptr),
               "Failed to get the profiling device.");
  auto const timebase = detail::DeviceTimebase(device);
#else
  constexpr detail::ProfilingTimebase timebase{};
#endif
  kernel_timing_ =
    detail::MakeKernelTiming({queued, submit, start, end}, timebase);
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::GetElapsedSecondsRaw() const noexcept -> long double {
  if (!has_measurement_) {
    return 0.0L;
  }

  auto elapsed = std::chrono::duration<long double>(stop_ - start_);

  return elapsed.count();
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::GetElapsedTime() const noexcept
  -> ggems::units::Duration {
  return MakeDurationFromSeconds(GetElapsedSecondsRaw());
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::GetKernelTime() const noexcept
  -> ggems::units::Duration {
  return kernel_timing_.kernel_time;
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::GetCommandTime() const noexcept
  -> ggems::units::Duration {
  return kernel_timing_.command_time;
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::GetElapsedSeconds() const noexcept -> double {
  return static_cast<double>(GetElapsedSecondsRaw());
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::GetKernelSeconds() const noexcept -> double {
  if (!kernel_timing_.valid) {
    return 0.0;
  }

  auto const seconds = ggems::units::ConvertTo(kernel_timing_.kernel_time, "s");

  return seconds.has_value() ? static_cast<double>(*seconds) : 0.0;
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::ComputeRatePerSecond(
  std::uint64_t item_count) const noexcept -> double {
  double elapsed_seconds = GetElapsedSeconds();

  if (elapsed_seconds <= 0.0) {
    return 0.0;
  }

  return static_cast<double>(item_count) / elapsed_seconds;
}

// -----------------------------------------------------------------------------

auto GGEMSOpenCLProfiler::ComputeKernelRatePerSecond(
  std::uint64_t item_count) const noexcept -> double {
  double const kernel_seconds = GetKernelSeconds();

  if (kernel_seconds <= 0.0) {
    return 0.0;
  }

  return static_cast<double>(item_count) / kernel_seconds;
}
} // namespace ggems::ocl
