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
 * \brief Checks real OpenCL dispatch results and event metadata.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>
#include <string>

#include <gtest/gtest.h>

#include "GGEMS/opencl/GGEMSOpenCL.hh"
#include "GGEMS/opencl/GGEMSOpenCLContext.hh"
#include "GGEMS/opencl/GGEMSOpenCLExternal.hh"
#include "GGEMS/opencl/GGEMSOpenCLKernel.hh"
#include "GGEMS/opencl/GGEMSOpenCLProgram.hh"
#include "GGEMS/opencl/GGEMSOpenCLUtils.hh"
#include "GGEMSOpenCLDeviceInventory.hh"
#include "GGEMSOpenCLFrameworkProbe.hh"

namespace {

constexpr std::size_t k_value_count{4U};

using ggems::test::GetOpenCLFrameworkProbeRoot;
using ggems::test::k_opencl_framework_probe_name;

// =============================================================================
// =============================================================================

[[nodiscard]] auto
CreateProbeBuffer(ggems::ocl::GGEMSOpenCLContext const &context,
                  std::array<cl_uint, k_value_count> &values) -> cl::Buffer {
  cl_int error{CL_SUCCESS};
  cl::Buffer buffer(context.GetContextNative(),
                    CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR, sizeof(values),
                    values.data(), &error);
  ggems::ocl::CheckCLError(error, "Failed to create OpenCL probe buffer.");
  return buffer;
}

// =============================================================================
// =============================================================================

[[nodiscard]] auto
ReadProbeBuffer(ggems::ocl::GGEMSOpenCLContext const &context,
                cl::Buffer const &buffer)
  -> std::array<cl_uint, k_value_count> {
  std::array<cl_uint, k_value_count> values{};
  auto const error = context.GetCommandQueueNative().enqueueReadBuffer(
    buffer, CL_TRUE, 0U, sizeof(values), values.data());
  ggems::ocl::CheckCLError(error, "Failed to read OpenCL probe buffer.");
  return values;
}

} // namespace

// =============================================================================
// =============================================================================

// Two real dispatches update buffer values and return a completed kernel event.
TEST(GGEMSOpenCLKernelTest,
     ExecutesAndReportsCoherentMetadataOnSelectedDevice) {
  auto const probe_root = GetOpenCLFrameworkProbeRoot();
  std::string const probe_name{k_opencl_framework_probe_name};

  auto const &context = ggems::test::GetSelectedOpenCLContext();

  auto const &program =
    ggems::ocl::GGEMSOpenCL::GetInstance().GetOrCreateProgram(
      context, probe_root, probe_name);

  ggems::ocl::GGEMSOpenCLKernel kernel{
    context, program.CreateKernel(probe_name), probe_name};

  std::array<cl_uint, k_value_count> initial_values{1U, 2U, 3U, 4U};
  auto buffer = CreateProbeBuffer(context, initial_values);

  kernel.SetArg(0U, buffer);
  kernel.SetArg(1U, cl_uint{3U});
  kernel.Run({k_value_count}, {1U});

  EXPECT_EQ(ReadProbeBuffer(context, buffer),
            (std::array<cl_uint, k_value_count>{4U, 5U, 6U, 7U}));

  kernel.SetArg(1U, cl_uint{2U});
  auto const event = kernel.RunAndGetEvent({k_value_count}, {1U});

  cl_int error{CL_SUCCESS};
  auto const execution_status =
    event.getInfo<CL_EVENT_COMMAND_EXECUTION_STATUS>(&error);
  ggems::ocl::CheckCLError(error,
                           "Failed to query probe event execution status.");
  EXPECT_EQ(execution_status, CL_COMPLETE);

  auto const command_type = event.getInfo<CL_EVENT_COMMAND_TYPE>(&error);
  ggems::ocl::CheckCLError(error, "Failed to query probe event command type.");
  EXPECT_EQ(command_type, CL_COMMAND_NDRANGE_KERNEL);

  EXPECT_EQ(ReadProbeBuffer(context, buffer),
            (std::array<cl_uint, k_value_count>{6U, 7U, 8U, 9U}));

  EXPECT_EQ(kernel.GetKernelName(), probe_name);
  EXPECT_EQ(kernel.GetFunctionName(), probe_name);
  EXPECT_EQ(kernel.GetNumArgs(), 2U);
  EXPECT_EQ(kernel.GetContextNative()(), context.GetContextNative()());
  EXPECT_EQ(kernel.GetProgramNative()(), program.GetProgramNative()());
  EXPECT_GE(kernel.GetWorkGroupSize(), 1U);
  EXPECT_LE(kernel.GetWorkGroupSize(),
            context.GetDevice().GetMaxWorkGroupSize());
  EXPECT_GE(kernel.GetPreferredWorkGroupSizeMultiple(), 1U);
}

// A header-only layout change must reach the device even when the top-level
// source, include paths and build options are unchanged.
TEST(GGEMSOpenCLKernelTest, RebuildsAfterTransitiveLayoutChange) {
  auto const root = std::filesystem::path{::testing::TempDir()} /
                    std::format("ggems_layout_{}", std::random_device{}());
  ASSERT_TRUE(std::filesystem::create_directory(root));
  std::ofstream{root / "layout_probe.cl"}
    << "#include \"" << (root / "layout.clh").generic_string() << "\"\n"
    << "__kernel void layout_probe(__global uint *out) {\n"
       "  out[0] = sizeof(Record);\n"
       "}\n";
  std::ofstream{root / "layout.clh"} << "#include \"record.clh\"\n";

  auto const &context = ggems::test::GetSelectedOpenCLContext();
  std::array<cl_uint, k_value_count> values{};
  auto buffer = CreateProbeBuffer(context, values);
  for (auto const words : {6U, 12U}) {
    std::ofstream{root / "record.clh"} << "typedef struct { uint words["
                                       << words << "]; } Record;\n";

    // Request a new build, bypassing process-local program reuse.
    ggems::ocl::GGEMSOpenCLProgram const program{context, root, "layout_probe"};
    ggems::ocl::GGEMSOpenCLKernel kernel{
      context, program.CreateKernel("layout_probe"), "layout_probe"};
    kernel.SetArg(0U, buffer);
    kernel.Run({1U}, {1U});
    EXPECT_EQ(ReadProbeBuffer(context, buffer).front(),
              words * sizeof(cl_uint));
  }
  std::filesystem::remove_all(root);
}
