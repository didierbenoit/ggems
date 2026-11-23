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
 * \brief Builds device status, Source, Inspector, and camera panels.
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <cstdint>

#include "GGEMSDeviceStatus.hh"
#include "GGEMSCartesianGrid.hh"
#include "GGEMSImGuiViewportPanel.hh"
#include "GGEMSSceneCamera.hh"
#include "GGEMSWorkbenchState.hh"
#include "GGEMS/sources/GGEMSSourceRunSnapshot.hh"
#include "GGEMS/render/GGEMSGeometryScene.hh"

namespace ggems::ui::detail {

/*!
 * \brief Displays renderer, compute, and presentation status.
 * \param[in,out] show_window Panel visibility, updated when the window closes.
 * \param[in] device_status Captured renderer and compute device descriptions.
 * \param[in] swapchain_width Presentation image width in physical pixels.
 * \param[in] swapchain_height Presentation image height in physical pixels.
 * \param[in] show_axes Whether reference axes are visible.
 * \param[in] particle_traces_visible Global diagnostic trace visibility.
 * \param[in] geometry_scene Borrowed geometry presentation, or null if absent.
 */
auto BuildStatusPanel(bool &show_window,
                      GGEMSDeviceStatusSnapshot const &device_status,
                      std::uint32_t swapchain_width,
                      std::uint32_t swapchain_height, bool show_axes,
                      bool particle_traces_visible,
                      render::GGEMSGeometryScene const *geometry_scene) -> void;

/*!
 * \brief Displays the real completed source snapshot in its own panel.
 * \param[in,out] show_window Panel visibility, updated when the window closes.
 * \param[in,out] workbench Shared per-source trace visibility.
 * \param[in] source_run_snapshot Borrowed completed snapshot, or null if
 * absent.
 */
auto BuildSourcePanel(
  bool &show_window, GGEMSWorkbenchState &workbench,
  core::sources::GGEMSSourceRunSnapshot const *source_run_snapshot) -> void;

/*!
 * \brief Displays the selected geometry group, volume, or OBJ object.
 * \param[in,out] workbench Selected row and Inspector window visibility.
 * \param[in] scene Displayed geometry, or null when absent.
 */
auto BuildInspectorPanel(GGEMSWorkbenchState &workbench,
                         render::GGEMSGeometryScene const *scene) -> void;

/*!
 * \brief Displays properties of the selected physical group, volume or object.
 * \param[in] workbench Physical row selected in the Volumes tree.
 * \param[in] scene Displayed geometry, or null when absent.
 * \return Whether a physical selection was displayed.
 */
[[nodiscard]] auto
BuildSelectedGeometryMetadata(GGEMSWorkbenchState const &workbench,
                              render::GGEMSGeometryScene const *scene) -> bool;

/*!
 * \brief Displays current camera state and input without navigation controls.
 * \param[in,out] show_window Panel visibility, updated when the window closes.
 * \param[in] camera Camera read without changing navigation or projection.
 * \param[in] camera_input Deltas passed to the camera this frame, or zero
 * when the viewport is hidden.
 * \param[in] grid Current grid scale and selected cursor reference plane.
 * \param[in] world_loaded Whether physical World bounds are available.
 */
auto BuildCameraPanel(bool &show_window, GGEMSSceneCamera const &camera,
                      GGEMSImGuiViewportPanel::Result const &camera_input,
                      GGEMSCartesianGrid const &grid, bool world_loaded)
  -> void;

} // namespace ggems::ui::detail
