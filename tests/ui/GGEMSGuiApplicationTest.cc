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
 * \brief Checks explicit Run capture before GUI initialization.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <memory>

#include <gtest/gtest.h>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/GGEMSRun.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/materials/builtins/GGEMSBuiltInMaterials.hh"
#include "GGEMS/opencl/GGEMSOpenCL.hh"
#include "GGEMS/random/GGEMSRandom.hh"
#include "GGEMS/sources/GGEMSSource.hh"
#include "GGEMS/ui/GGEMSGuiApplication.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"
#include "GGEMSOpenCLDeviceInventory.hh"

namespace {

// Explicit capture accepts a completed headless Run once, without an Observer.
TEST(GGEMSGuiApplication, CapturesBeforeInitializationAndRejectsDuplicates) {
  using namespace ggems::units;
  static_cast<void>(ggems::test::GetSelectedOpenCLContext());
  ggems::ui::GGEMSGuiApplication gui;
  ggems::core::GGEMSRun run;
  EXPECT_THROW(gui.CaptureRun(run), ggems::core::GGEMSRecoverable);
  auto world = std::make_shared<ggems::geometry::GGEMSWorld>();
  world->SetSize(10_mm, 10_mm, 10_mm)
    .SetMaterial(
      ggems::core::materials::builtins::BuildBuiltInMaterial("Vacuum"));
  auto source = std::make_shared<ggems::core::sources::GGEMSSource>();
  source->SetPrimaryCount(1U);
  run.SetWorld(world);
  run.SetRandom(std::make_shared<ggems::core::random::GGEMSRandom>());
  run.AddSource(source);
  auto &opencl = ggems::ocl::GGEMSOpenCL::GetInstance();
  auto const workers = opencl.GetWorkerCount();
  opencl.SetWorkerCount(2U);
  EXPECT_NO_THROW(run.Initialize());
  opencl.SetWorkerCount(workers);
  run.Run();
  gui.CaptureRun(run);
  EXPECT_THROW(gui.CaptureRun(run), ggems::core::GGEMSRecoverable);
  auto const first = run.CaptureLastRun();
  EXPECT_TRUE(first.observer_records.empty());
  source->SetPrimaryCount(2U);
  run.Run();
  gui.CaptureRun(run);
  auto const second = run.CaptureLastRun();
  EXPECT_EQ(first.geometry, second.geometry);
  EXPECT_EQ(&first.sources.GetSourceConfiguration(),
            &second.sources.GetSourceConfiguration());
  EXPECT_EQ(second.sources.GetTotalPrimaryCount(), 2U);
}

} // namespace
