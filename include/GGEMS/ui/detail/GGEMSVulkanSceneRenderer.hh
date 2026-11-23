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
 * \brief Renders geometry, reference axes, and traces to an offscreen image.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <optional>

#include <vulkan/vulkan_raii.hpp>

#include "GGEMS/render/GGEMSParticleTrace.hh"
#include "GGEMS/render/GGEMSGeometryScene.hh"
#include "GGEMS/render/GGEMSGeometryAppearance.hh"
#include "GGEMS/ui/detail/GGEMSVulkanWorldAxes.hh"
#include "GGEMS/ui/detail/GGEMSVulkanGeometry.hh"
#include "GGEMS/ui/detail/GGEMSVulkanParticleTraces.hh"
#include "GGEMS/ui/detail/GGEMSCartesianGrid.hh"
#include "GGEMS/ui/detail/GGEMSVulkanCartesianGrid.hh"

namespace ggems::ui {

/*!
 * \brief Owns offscreen targets and coordinates the grid, geometry, and traces.
 *
 * Physical and logical devices are borrowed. The application completes GPU use
 * before replacing targets or scene data and before shutdown; scene texture
 * descriptors must be released before their image views.
 */
class GGEMSVulkanSceneRenderer {
public:
  /*! \brief Borrows presentation inputs for one scene recording. */
  struct RenderParameters {
    /*! \brief Rows mapping world positions in meters to clip coordinates. */
    std::array<std::array<float, 4U>, 4U> world_to_clip{};

    /*! \brief Linear RGBA clear color of the scene target. */
    std::array<float, 4U> clear_color{};

    /*! \brief Whether reference axes are included in this frame. */
    bool show_axes{true};

    /*! \brief Borrowed global and per-source trace visibility. */
    ggems::render::GGEMSParticleTraceVisibility const &trace_visibility;

    /*! \brief Optional Cartesian reference-plane grid; null draws none. */
    detail::GGEMSCartesianGrid const *cartesian_grid{};

    /*!
     * \brief Physical occurrence drawn with its authored color at half opacity.
     */
    std::optional<std::uint32_t> selected_volume_id;

    /*! \brief Optional drawable OBJ range index in the selected mesh. */
    std::optional<std::uint32_t> selected_mesh_component;

    /*!
     * \brief Viewer-owned occurrence, voxel mapping and OBJ range modes.
     */
    render::GGEMSGeometryAppearanceState const &geometry_appearance;
  };

  /*! \brief Creates an inactive UI component. */
  GGEMSVulkanSceneRenderer() = default;

  /*! \brief Releases the owned resources. */
  ~GGEMSVulkanSceneRenderer() = default;

  /*! \brief Disallows copying the owned UI state. */
  GGEMSVulkanSceneRenderer(GGEMSVulkanSceneRenderer const &) = delete;

  /*! \brief Disallows moving the owned UI state. */
  GGEMSVulkanSceneRenderer(GGEMSVulkanSceneRenderer &&) = delete;

  /*! \brief Disallows copy assignment of the owned UI state. */
  auto operator=(GGEMSVulkanSceneRenderer const &)
    -> GGEMSVulkanSceneRenderer & = delete;

  /*! \brief Disallows move assignment of the owned UI state. */
  auto operator=(GGEMSVulkanSceneRenderer &&)
    -> GGEMSVulkanSceneRenderer & = delete;

  /*!
   * \brief Creates scene shaders and pipelines for the borrowed device.
   *
   * Render targets are created separately after a nonzero viewport extent is
   *   set.
   *
   * \param[in] physical_device Physical-device wrapper that must outlive this
   *   renderer.
   * \param[in] device Logical-device wrapper that must outlive owned GPU
   *   resources.
   * \param[in] color_format Offscreen color format used by the scene pipelines.
   * \throws core::GGEMSRecoverable If FP32 depth/stencil is unsupported.
   */
  auto Initialize(vk::raii::PhysicalDevice const &physical_device,
                  vk::raii::Device const &device, vk::Format color_format)
    -> void;

  /*!
   * \brief Releases initialized scene resources and clears the device bindings.
   *
   * Outstanding GPU use must already be complete; an uninitialized renderer is
   *   unchanged.
   */
  auto Shutdown() -> void;

  /*!
   * \brief Requests a new nonzero physical scene extent.
   *
   * A changed extent marks the targets for recreation; zero dimensions are
   *   ignored.
   *
   * \param[in] extent Requested color and depth target dimensions in pixels.
   */
  auto SetViewportExtent(vk::Extent2D const &extent) -> void;

  /*!
   * \brief Replaces color and depth targets for the requested extent.
   *
   * The caller must finish GPU use and unregister the old scene texture first.
   *
   * \throws core::GGEMSInternal If the device or nonzero extent is missing.
   */
  auto RecreateRenderTargets() -> void;

  /*!
   * \brief Reports completion of scene renderer initialization.
   *
   * \return True after shader and pipeline setup completes.
   */
  [[nodiscard]] auto IsInitialized() const noexcept -> bool;

  /*!
   * \brief Reports whether target creation or resizing is pending.
   *
   * \return True until targets matching the requested extent are created.
   */
  [[nodiscard]] auto RequiresResize() const noexcept -> bool;

  /*!
   * \brief Returns the configured offscreen color format.
   *
   * \return Scene color format, or undefined before initialization.
   */
  [[nodiscard]] auto GetColorFormat() const noexcept -> vk::Format;

  /*!
   * \brief Returns the sampled view of the current scene image.
   *
   * \return Borrowed view valid until render targets are replaced or released.
   */
  [[nodiscard]] auto GetColorImageView() const noexcept -> vk::ImageView;

  /*!
   * \brief Records scene rendering and prepares its image for sampling.
   *
   * No commands are recorded before color targets exist. A completed scene pass
   * leaves its color image in shader-read-only layout.
   *
   * \param[in] command_buffer Recording graphics command buffer outside an
   * active rendering pass.
   * \param[in] parameters Transform, clear color, and visibility controls.
   */
  auto RecordSceneCommands(vk::raii::CommandBuffer const &command_buffer,
                           RenderParameters const &parameters) -> void;

  /*!
   * \brief Retains immutable geometry and uploads procedural parameters and
   * central-slice indices. The caller must finish GPU use of the previous
   * geometry buffer first.
   * \param[in] scene Prepared scene, or null to clear the displayed geometry.
   * \param[in] same_topology True for another state of the displayed frozen
   * World.
   */
  auto SetGeometryScene(
    std::shared_ptr<ggems::render::GGEMSGeometryScene const> scene,
    bool same_topology = false) -> void;

  /*!
   * \brief Replaces and uploads source-grouped diagnostic trace geometry.
   *
   * The caller must finish GPU use of the previous trace buffer first.
   *
   * \param[in] segments Captured line segments converted to owned draw data.
   * \throws core::GGEMSInternal If no device is bound or the vertex count
   *   exceeds the draw range.
   */
  auto SetParticleTraceSegments(
    std::span<ggems::render::GGEMSParticleTraceSegment const> segments) -> void;

  /*! \brief Clears host trace data and releases the idle vertex buffer. */
  auto ClearParticleTraces() -> void;

  /*!
   * \brief Returns the number of retained diagnostic vertices.
   *
   * \return Current vertex count, with two vertices per retained segment.
   */
  [[nodiscard]] auto GetParticleTraceVertexCount() const noexcept
    -> std::uint32_t;

private:
  /*! \brief Allocates the sampled color attachment for the requested extent. */
  auto CreateColorTarget() -> void;

  /*! \brief Releases color and depth targets and resets layout tracking. */
  auto CleanupRenderTargets() noexcept -> void;

  /*!
   * \brief Finds a memory type satisfying an allocation request.
   *
   * \param[in] type_filter Bit mask of compatible Vulkan memory types.
   * \param[in] properties Required memory-property flags.
   * \return Index of the first matching memory type.
   * \throws core::GGEMSInternal If no physical device or matching memory type
   *   is available.
   */
  [[nodiscard]] auto FindMemoryType(std::uint32_t type_filter,
                                    vk::MemoryPropertyFlags properties) const
    -> std::uint32_t;

  /*!
   * \brief Allocates the combined depth/stencil scene attachment.
   *
   * \throws core::GGEMSInternal If no device is bound.
   */
  auto CreateDepthTarget() -> void;

  /*!
   * \brief Checks optimal-tiling support for a depth attachment format.
   *
   * \param[in] format Candidate depth format.
   * \return True when the physical device supports depth-stencil attachment
   *   use.
   */
  [[nodiscard]] auto IsDepthFormatSupported(vk::Format format) const -> bool;

  /*! \brief Borrowed physical-device wrapper used for memory capabilities. */
  vk::raii::PhysicalDevice const *physical_device_{nullptr};

  /*! \brief Borrowed logical-device wrapper used by owned resources. */
  vk::raii::Device const *device_{nullptr};

  /*! \brief Requested scene target extent in physical pixels. */
  vk::Extent2D viewport_extent_{};

  /*! \brief Format used for the offscreen color attachment. */
  vk::Format color_format_{vk::Format::eUndefined};

  /*! \brief Owned sampled color attachment. */
  vk::raii::Image color_image_{nullptr};

  /*! \brief Device-local allocation bound to the color image. */
  vk::raii::DeviceMemory color_memory_{nullptr};

  /*! \brief Color view borrowed by the ImGui texture registration. */
  vk::raii::ImageView color_image_view_{nullptr};

  /*! \brief Tracked layout of the offscreen color image. */
  vk::ImageLayout color_image_layout_{vk::ImageLayout::eUndefined};

  /*! \brief FP32 depth and stencil coverage for selected-volume blending. */
  vk::Format depth_format_{vk::Format::eD32SfloatS8Uint};

  /*! \brief Owned combined depth/stencil attachment. */
  vk::raii::Image depth_image_{nullptr};

  /*! \brief Device-local allocation bound to the depth image. */
  vk::raii::DeviceMemory depth_memory_{nullptr};

  /*! \brief Owned combined depth/stencil attachment view. */
  vk::raii::ImageView depth_image_view_{nullptr};

  /*! \brief Tracked layout of the depth image. */
  vk::ImageLayout depth_image_layout_{vk::ImageLayout::eUndefined};

  /*! \brief Whether scene shader and pipeline initialization completed. */
  bool initialized_{false};

  /*! \brief Whether render targets must be created or resized. */
  bool requires_resize_{false};

  /*! \brief Procedural World-reference pipeline and recording component. */
  detail::GGEMSVulkanWorldAxes world_axes_;

  /*! \brief Bounded procedural Cartesian grid pipeline and recording. */
  detail::GGEMSVulkanCartesianGrid cartesian_grid_;

  /*! \brief Trace pipeline, uploaded vertices, and source-filtered drawing. */
  detail::GGEMSVulkanParticleTraces particle_traces_;

  /*! \brief Geometry pipeline, immutable scene, and shared edge buffer. */
  detail::GGEMSVulkanGeometry geometry_;
};

} // namespace ggems::ui
