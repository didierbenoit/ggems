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
 * \brief Defines the internal OpenCL event clock conversion contract.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <array>
#include <cstdint>
#include <optional>

#ifdef __APPLE__
#include "GGEMS/opencl/GGEMSOpenCLExternal.hh"
#endif
#include "GGEMS/opencl/GGEMSOpenCLProfiler.hh"

namespace ggems::ocl::detail {

/*! \brief Positive nanoseconds per device unit, normally one. */
struct ProfilingTimebase {
  /*! \brief Numerator of the clock period. */
  std::uint32_t numer{1U};

  /*! \brief Denominator of the clock period. */
  std::uint32_t denom{1U};
};

/*! \brief Host bounds and device readings for one completed marker. */
struct ProfilingSample {
  /*! \brief Steady time before enqueue in nanoseconds. */
  std::uint64_t before_ns;

  /*! \brief Steady time after completion in nanoseconds. */
  std::uint64_t finished_ns;

  /*! \brief Raw device count at enqueue. */
  std::uint64_t queued;

  /*! \brief Raw device count at completion. */
  std::uint64_t end;
};

/*!
 * \brief Selects a clock period from separated marker observations.
 *
 * \param[in] mach System nanoseconds per Mach tick.
 * \param[in] samples Three completed markers in enqueue order.
 * \param[in] resolution_ns Device profiling timer granularity in nanoseconds.
 * \return One nanosecond for equivalent periods, the unique period supported
 * by all pairs, or no value if the clock cannot be verified.
 */
[[nodiscard]] auto SelectProfilingTimebase(
  ProfilingTimebase mach, std::array<ProfilingSample, 3U> const &samples,
  std::uint64_t resolution_ns) noexcept -> std::optional<ProfilingTimebase>;

#ifdef __APPLE__
/*! \brief Associates a selected native device with its event clock. */
struct DeviceClock {
  /*! \brief Native device retained by the active OpenCL context. */
  cl_device_id device{};

  /*! \brief Nanoseconds per profiling count. */
  ProfilingTimebase period;
};

/*!
 * \brief Returns the published period for an event's native device.
 *
 * \param[in] device Native device that owns the command queue.
 * \return Matching period, or one nanosecond before publication or when
 * the device is absent.
 */
[[nodiscard]] auto DeviceTimebase(cl_device_id device) noexcept
  -> ProfilingTimebase;
#endif

/*!
 * \brief Validates and converts one set of event readings to picoseconds.
 *
 * \param[in] raw Queued, submit, start and end readings in device clock units.
 * \param[in] timebase Positive clock period in nanoseconds.
 * \return Independently rounded and saturated timestamps and raw differences.
 * \throws ggems::core::GGEMSRecoverable If the raw readings decrease.
 */
[[nodiscard]] auto MakeKernelTiming(std::array<std::uint64_t, 4U> const &raw,
                                    ProfilingTimebase timebase)
  -> GGEMSOpenCLKernelTiming;

} // namespace ggems::ocl::detail
