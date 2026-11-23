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
 * \brief Uploads scene geometry and draws physical occurrences and OBJ ranges.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <utility>
#include <optional>
#include <span>

#include <vulkan/vulkan_raii.hpp>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/geometry/GGEMSMesh.hh"
#include "GGEMS/render/GGEMSGeometryScene.hh"
#include "GGEMS/render/GGEMSGeometryAppearance.hh"
#include "GGEMS/ui/detail/GGEMSVulkanColorConversion.hh"
#include "GGEMS/ui/detail/GGEMSVulkanShaderFile.hh"
#include "GGEMS/ui/detail/GGEMSVulkanGeometry.hh"

namespace ggems::ui::detail {

namespace {
/*!
 * \brief Stores mesh range translations in physical occurrence order.
 * \param[in] scene Geometry supplying local OBJ offsets in meters.
 * \param[out] cursor Start of the mapped mesh descriptor range.
 * \return First byte following the translation table.
 */
auto WriteMeshTranslations(render::GGEMSGeometryScene const &scene,
                           std::byte *cursor) -> std::byte * {
  for (auto const &occurrence : scene.occurrences) {
    if (occurrence.indexed_mesh) {
      for (auto const &range : occurrence.indexed_mesh->ranges) {
        std::array<float, 3> const translation{
          static_cast<float>(range.translation_m[0]),
          static_cast<float>(range.translation_m[1]),
          static_cast<float>(range.translation_m[2]),
        };

        std::memcpy(cursor, translation.data(), sizeof(translation));

        cursor += sizeof(translation);
      }
    }
  }

  return cursor;
}
} // namespace

auto GGEMSVulkanGeometry::Initialize(
  vk::raii::PhysicalDevice const &physical_device,
  vk::raii::Device const &device, vk::Format color_format,
  vk::Format depth_format) -> void {
  physical_device_ = &physical_device;
  device_ = &device;

  auto const shader_directory =
    std::filesystem::path{GGEMS_UI_SHADER_DIRECTORY};

  auto const vertex_code =
    ReadSPIRVFile(shader_directory / "GGEMSGeometry.vert.spv");

  auto const fragment_code =
    ReadSPIRVFile(shader_directory / "GGEMSGeometry.frag.spv");

  vk::raii::ShaderModule const vertex_module{
    device, vk::ShaderModuleCreateInfo{
              .codeSize = vertex_code.size() * sizeof(std::uint32_t),
              .pCode = vertex_code.data(),
            }};

  vk::raii::ShaderModule const fragment_module{
    device, vk::ShaderModuleCreateInfo{
              .codeSize = fragment_code.size() * sizeof(std::uint32_t),
              .pCode = fragment_code.data(),
            }};

  std::array<vk::PipelineShaderStageCreateInfo, 2U> const shader_stages{
    vk::PipelineShaderStageCreateInfo{
      .stage = vk::ShaderStageFlagBits::eVertex,
      .module = *vertex_module,
      .pName = "VertexMain",
    },
    vk::PipelineShaderStageCreateInfo{
      .stage = vk::ShaderStageFlagBits::eFragment,
      .module = *fragment_module,
      .pName = "FragmentMain",
    },
  };

  vk::PipelineVertexInputStateCreateInfo const vertex_input{};

  vk::PipelineInputAssemblyStateCreateInfo const assembly{
    .topology = vk::PrimitiveTopology::eTriangleList,
  };

  vk::PipelineViewportStateCreateInfo const viewport{
    .viewportCount = 1U,
    .scissorCount = 1U,
  };

  vk::PipelineRasterizationStateCreateInfo rasterization{
    .polygonMode = vk::PolygonMode::eLine,
    .cullMode = vk::CullModeFlagBits::eNone,
    .frontFace = vk::FrontFace::eCounterClockwise,
    .lineWidth = 1.0F,
  };

  vk::PipelineMultisampleStateCreateInfo const multisample{
    .rasterizationSamples = vk::SampleCountFlagBits::e1,
  };

  vk::StencilOpState const stencil{
    .compareMask = 1U,
    .writeMask = 1U,
    .reference = 1U,
  };

  vk::PipelineDepthStencilStateCreateInfo const depth{
    .depthTestEnable = vk::True,
    .depthWriteEnable = vk::True,
    .depthCompareOp = vk::CompareOp::eLessOrEqual,
    .stencilTestEnable = vk::True,
    .front = stencil,
    .back = stencil,
  };

  vk::PipelineColorBlendAttachmentState const attachment{
    .blendEnable = vk::True,
    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
    .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .colorBlendOp = vk::BlendOp::eAdd,
    .srcAlphaBlendFactor = vk::BlendFactor::eOne,
    .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
    .alphaBlendOp = vk::BlendOp::eAdd,
    .colorWriteMask =
      vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
  };

  vk::PipelineColorBlendStateCreateInfo const blend{
    .attachmentCount = 1U,
    .pAttachments = &attachment,
  };

  std::array<vk::DynamicState, 3U> const dynamic_states{
    vk::DynamicState::eViewport,
    vk::DynamicState::eScissor,
    vk::DynamicState::eStencilOp,
  };

  vk::PipelineDynamicStateCreateInfo const dynamic{
    .dynamicStateCount = static_cast<std::uint32_t>(dynamic_states.size()),
    .pDynamicStates = dynamic_states.data(),
  };

  vk::PushConstantRange const push_range{
    .stageFlags = vk::ShaderStageFlagBits::eVertex,
    .offset = 0U,
    .size = sizeof(GeometryPushConstants),
  };

  std::array<vk::DescriptorSetLayoutBinding, 4U> bindings{};
  for (std::uint32_t binding = 0; binding < bindings.size(); ++binding) {
    bindings[binding] = vk::DescriptorSetLayoutBinding{
      .binding = binding,
      .descriptorType = vk::DescriptorType::eStorageBuffer,
      .descriptorCount = 1U,
      .stageFlags = vk::ShaderStageFlagBits::eVertex,
    };
  }

  descriptor_layout_ = vk::raii::DescriptorSetLayout{
    device, vk::DescriptorSetLayoutCreateInfo{
              .bindingCount = static_cast<std::uint32_t>(bindings.size()),
              .pBindings = bindings.data(),
            }};
  auto const layout = *descriptor_layout_;

  pipeline_layout_ =
    vk::raii::PipelineLayout{device, vk::PipelineLayoutCreateInfo{
                                       .setLayoutCount = 1U,
                                       .pSetLayouts = &layout,
                                       .pushConstantRangeCount = 1U,
                                       .pPushConstantRanges = &push_range,
                                     }};

  vk::DescriptorPoolSize const pool_size{
    .type = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = static_cast<std::uint32_t>(bindings.size()),
  };

  descriptor_pool_ = vk::raii::DescriptorPool{
    device, vk::DescriptorPoolCreateInfo{
              .flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
              .maxSets = 1U,
              .poolSizeCount = 1U,
              .pPoolSizes = &pool_size,
            }};

  descriptor_set_ = std::move(vk::raii::DescriptorSets{
    *device_, vk::DescriptorSetAllocateInfo{
                .descriptorPool = *descriptor_pool_,
                .descriptorSetCount = 1U,
                .pSetLayouts = &layout,
              }}.front());

  vk::PipelineRenderingCreateInfo const rendering{
    .colorAttachmentCount = 1U,
    .pColorAttachmentFormats = &color_format,
    .depthAttachmentFormat = depth_format,
    .stencilAttachmentFormat = depth_format,
  };

  vk::GraphicsPipelineCreateInfo const pipeline{
    .pNext = &rendering,
    .stageCount = static_cast<std::uint32_t>(shader_stages.size()),
    .pStages = shader_stages.data(),
    .pVertexInputState = &vertex_input,
    .pInputAssemblyState = &assembly,
    .pViewportState = &viewport,
    .pRasterizationState = &rasterization,
    .pMultisampleState = &multisample,
    .pDepthStencilState = &depth,
    .pColorBlendState = &blend,
    .pDynamicState = &dynamic,
    .layout = *pipeline_layout_,
  };

  wire_pipeline_ = vk::raii::Pipeline{device, nullptr, pipeline};
  rasterization.polygonMode = vk::PolygonMode::eFill;
  solid_pipeline_ = vk::raii::Pipeline{device, nullptr, pipeline};
}

// -----------------------------------------------------------------------------

auto GGEMSVulkanGeometry::Shutdown() noexcept -> void {
  descriptor_set_ = nullptr;
  descriptor_buffer_ = nullptr;
  descriptor_memory_ = nullptr;
  scene_.reset();
  solid_pipeline_ = nullptr;
  wire_pipeline_ = nullptr;
  pipeline_layout_ = nullptr;
  descriptor_pool_ = nullptr;
  descriptor_layout_ = nullptr;
  physical_device_ = nullptr;
  device_ = nullptr;
}

// -----------------------------------------------------------------------------

auto GGEMSVulkanGeometry::SetScene(
  std::shared_ptr<render::GGEMSGeometryScene const> scene, bool same_topology)
  -> void {

  if (!scene) {
    descriptor_buffer_ = nullptr;
    descriptor_memory_ = nullptr;
    scene_.reset();
    return;
  }

  auto const shape_bytes = static_cast<vk::DeviceSize>(
    scene->meshes.size() * sizeof(render::GGEMSGeometryShape));

  auto const limits = physical_device_->getProperties().limits;

  auto const alignment = limits.minStorageBufferOffsetAlignment;

  auto const profile_offset =
    ((shape_bytes + alignment - 1U) / alignment) * alignment;

  auto const cells = scene->voxel_cells
                       ? std::span<std::uint32_t const>{*scene->voxel_cells}
                       : std::span<std::uint32_t const>{};

  // Vulkan requires a nonempty descriptor range even when no Polyhedra uses it.
  auto const profile_bytes = static_cast<vk::DeviceSize>(
    std::max(scene->profiles.size(), std::size_t{1U}) *
    sizeof(render::GGEMSGeometryProfile));

  auto const cell_offset =
    ((profile_offset + profile_bytes + alignment - 1U) / alignment) * alignment;

  auto const cell_bytes = static_cast<vk::DeviceSize>(
    std::max(cells.size(), std::size_t{1U}) * sizeof(std::uint32_t));

  auto const mesh_offset =
    ((cell_offset + cell_bytes + alignment - 1U) / alignment) * alignment;

  if (same_topology) {
    if (!scene->mesh_assets.empty()) {
      auto *bytes = static_cast<std::byte *>(
        descriptor_memory_.mapMemory(0U, vk::WholeSize));

      WriteMeshTranslations(*scene, bytes + mesh_offset);

      descriptor_memory_.unmapMemory();
    }

    scene_ = std::move(scene);
    return;
  }

  // Relative byte offsets in binding 3 address packed XYZ triples.
  vk::DeviceSize mesh_bytes{};

  for (auto const &occurrence : scene->occurrences) {
    if (occurrence.indexed_mesh) {
      mesh_bytes +=
        occurrence.indexed_mesh->ranges.size() * sizeof(std::array<float, 3>);
    }
  }

  for (auto const &asset : scene->mesh_assets) {
    mesh_bytes += std::span{asset->vertices_pm}.size_bytes() +
                  std::span{asset->triangles}.size_bytes();
  }

  mesh_bytes = std::max(mesh_bytes, vk::DeviceSize{sizeof(std::uint32_t)});

  if (shape_bytes > limits.maxStorageBufferRange ||
      profile_bytes > limits.maxStorageBufferRange ||
      cell_bytes > limits.maxStorageBufferRange ||
      mesh_bytes > limits.maxStorageBufferRange) {
    throw ggems::core::GGEMSInternal("Geometry scene buffers exceed the "
                                     "device's maxStorageBufferRange.");
  }

  auto const buffer_size = mesh_offset + mesh_bytes;
  vk::raii::DeviceMemory memory{nullptr};
  vk::raii::Buffer buffer{*device_,
                          vk::BufferCreateInfo{
                            .size = buffer_size,
                            .usage = vk::BufferUsageFlagBits::eStorageBuffer,
                            .sharingMode = vk::SharingMode::eExclusive,
                          }};

  auto const requirements = buffer.getMemoryRequirements();

  vk::PhysicalDeviceMemoryProperties const memory_properties =
    physical_device_->getMemoryProperties();

  vk::MemoryPropertyFlags const required_properties =
    vk::MemoryPropertyFlagBits::eHostVisible |
    vk::MemoryPropertyFlagBits::eHostCoherent;

  std::uint32_t memory_type_index = 0U;
  for (; memory_type_index < memory_properties.memoryTypeCount;
       ++memory_type_index) {
    bool const type_supported =
      (requirements.memoryTypeBits & (1U << memory_type_index)) != 0U;

    bool const properties_supported =
      (memory_properties.memoryTypes[memory_type_index].propertyFlags &
       required_properties) == required_properties;

    if (type_supported && properties_supported) {
      break;
    }
  }

  if (memory_type_index == memory_properties.memoryTypeCount) {
    throw ggems::core::GGEMSInternal(
      "No suitable Vulkan memory type was found for the geometry buffer.");
  }

  memory =
    vk::raii::DeviceMemory{*device_, vk::MemoryAllocateInfo{
                                       .allocationSize = requirements.size,
                                       .memoryTypeIndex = memory_type_index,
                                     }};

  buffer.bindMemory(*memory, 0U);

  void *mapped = memory.mapMemory(0U, buffer_size);
  auto *bytes = static_cast<std::byte *>(mapped);

  auto *const mesh_begin = bytes + mesh_offset;

  auto *cursor = WriteMeshTranslations(*scene, mesh_begin);

  for (std::size_t index = 0U; index < scene->meshes.size(); ++index) {
    auto shape = scene->meshes[index].shape;

    if (shape.header[0] ==
        static_cast<std::uint32_t>(render::GGEMSGeometryKind::Mesh)) {
      auto const &asset = *scene->mesh_assets[shape.header[1]];
      auto const positions = std::as_bytes(std::span{asset.vertices_pm});
      auto const triangles = std::as_bytes(std::span{asset.triangles});

      shape.header[1] = static_cast<std::uint32_t>(cursor - mesh_begin);

      std::memcpy(cursor, positions.data(), positions.size());
      cursor += positions.size();
      shape.header[2] = static_cast<std::uint32_t>(cursor - mesh_begin);

      std::memcpy(cursor, triangles.data(), triangles.size());
      cursor += triangles.size();
    }
    std::memcpy(bytes + (index * sizeof(shape)), &shape, sizeof(shape));
  }

  std::memset(bytes + profile_offset, 0,
              static_cast<std::size_t>(profile_bytes));

  if (!scene->profiles.empty()) {
    std::memcpy(bytes + profile_offset, scene->profiles.data(),
                scene->profiles.size() * sizeof(render::GGEMSGeometryProfile));
  }

  std::memset(bytes + cell_offset, 0, static_cast<std::size_t>(cell_bytes));

  if (!cells.empty()) {
    std::memcpy(bytes + cell_offset, cells.data(), cells.size_bytes());
  }

  memory.unmapMemory();

  std::array<vk::DescriptorBufferInfo, 4U> const buffers{
    vk::DescriptorBufferInfo{
      .buffer = *buffer,
      .offset = 0U,
      .range = shape_bytes,
    },
    vk::DescriptorBufferInfo{
      .buffer = *buffer,
      .offset = profile_offset,
      .range = profile_bytes,
    },
    vk::DescriptorBufferInfo{
      .buffer = *buffer,
      .offset = cell_offset,
      .range = cell_bytes,
    },
    vk::DescriptorBufferInfo{
      .buffer = *buffer,
      .offset = mesh_offset,
      .range = mesh_bytes,
    },
  };

  std::array<vk::WriteDescriptorSet, buffers.size()> writes{};

  for (std::uint32_t binding = 0U; binding < writes.size(); ++binding) {
    writes[binding] = vk::WriteDescriptorSet{
      .dstSet = *descriptor_set_,
      .dstBinding = binding,
      .descriptorCount = 1U,
      .descriptorType = vk::DescriptorType::eStorageBuffer,
      .pBufferInfo = &buffers[binding],
    };
  }

  device_->updateDescriptorSets(writes, {});
  descriptor_buffer_ = std::move(buffer);
  descriptor_memory_ = std::move(memory);
  scene_ = std::move(scene);
}

// -----------------------------------------------------------------------------

auto GGEMSVulkanGeometry::GetScene() const noexcept
  -> render::GGEMSGeometryScene const * {
  return scene_.get();
}

// -----------------------------------------------------------------------------

auto GGEMSVulkanGeometry::Record(
  vk::raii::CommandBuffer const &command_buffer,
  std::array<std::array<float, 4U>, 4U> const &world_to_clip,
  std::optional<std::uint32_t> selected_volume_id,
  std::optional<std::uint32_t> selected_mesh_component,
  render::GGEMSGeometryAppearanceState const &appearance,
  bool selected_only) const -> void {
  if (!scene_ || (selected_only && !selected_volume_id)) {
    return;
  }

  command_buffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
                                    *pipeline_layout_, 0U, {*descriptor_set_},
                                    {});

  command_buffer.setStencilOp(
    vk::StencilFaceFlagBits::eFrontAndBack, vk::StencilOp::eKeep,
    selected_only ? vk::StencilOp::eReplace : vk::StencilOp::eKeep,
    vk::StencilOp::eKeep, vk::CompareOp::eAlways);

  std::optional<render::GGEMSGeometryDisplayMode> bound_mode;

  GeometryPushConstants constants;

  std::uint32_t next_range = 0U;
  for (auto const &occurrence : scene_->occurrences) {
    auto const first_range = next_range;

    if (occurrence.indexed_mesh) {
      next_range +=
        static_cast<std::uint32_t>(occurrence.indexed_mesh->ranges.size());
    }

    bool const selected = selected_volume_id == occurrence.volume_id;
    auto const component = selected ? selected_mesh_component : std::nullopt;

    if (selected != selected_only && !component) {
      continue;
    }

    auto const mode =
      appearance.GetOccurrenceMode(*scene_, occurrence.volume_id);

    if (mode == render::GGEMSGeometryDisplayMode::None) {
      continue;
    }

    constants.color = ToVulkanClearColor(occurrence.color);
    constants.shape_index = occurrence.mesh_index;

    std::copy_n(occurrence.local_to_world.data(), 3U,
                constants.normal_row_0.begin());
    std::copy_n(occurrence.local_to_world.data() + 4U, 3U,
                constants.normal_row_1.begin());
    std::copy_n(occurrence.local_to_world.data() + 8U, 3U,
                constants.normal_row_2.begin());

    for (std::size_t row = 0U; row < 4U; ++row) {
      for (std::size_t column = 0U; column < 4U; ++column) {
        float value = 0.0F;
        for (std::size_t inner = 0U; inner < 4U; ++inner) {
          value += world_to_clip[row][inner] *
                   occurrence.local_to_world[(inner * 4U) + column];
        }

        constants.local_to_clip[row][column] = value;
      }
    }

    if (selected_only) {
      // Preserve scene color while marking the nearest selected surface.
      // Consume its stencil bit once, including coincident Wireframe edges.
      constants.color[3U] = 0.0F;

      DrawOccurrence(command_buffer, occurrence, mode, first_range, component,
                     selected_only, appearance, bound_mode, constants);

      command_buffer.setStencilOp(vk::StencilFaceFlagBits::eFrontAndBack,
                                  vk::StencilOp::eKeep, vk::StencilOp::eZero,
                                  vk::StencilOp::eKeep, vk::CompareOp::eEqual);
      constants.color[3U] = 0.5F;
    }

    DrawOccurrence(command_buffer, occurrence, mode, first_range, component,
                   selected_only, appearance, bound_mode, constants);
  }
}

// -----------------------------------------------------------------------------

auto GGEMSVulkanGeometry::DrawOccurrence(
  vk::raii::CommandBuffer const &command_buffer,
  render::GGEMSGeometryOccurrence const &occurrence,
  render::GGEMSGeometryDisplayMode mode, std::uint32_t first_range,
  std::optional<std::uint32_t> component, bool selected_only,
  render::GGEMSGeometryAppearanceState const &appearance,
  std::optional<render::GGEMSGeometryDisplayMode> &bound_mode,
  GeometryPushConstants &constants) const -> void {
  auto const &mesh = scene_->meshes[occurrence.mesh_index];
  auto const alpha = constants.color[3U];

  auto const draw = [&](render::GGEMSGeometryDisplayMode draw_mode,
                        std::uint32_t vertices, std::uint32_t instances,
                        std::uint32_t first_instance) -> void {
    bool const solid = draw_mode == render::GGEMSGeometryDisplayMode::Solid;

    if (bound_mode != draw_mode) {
      command_buffer.bindPipeline(vk::PipelineBindPoint::eGraphics,
                                  solid ? *solid_pipeline_ : *wire_pipeline_);
      bound_mode = draw_mode;
    }

    constants.shaded = solid ? 1U : 0U;

    command_buffer.pushConstants(
      *pipeline_layout_, vk::ShaderStageFlagBits::eVertex, 0U,
      vk::ArrayProxy<GeometryPushConstants const>{1U, &constants});

    command_buffer.draw(vertices, instances, 0U, first_instance);
  };

  if (occurrence.indexed_mesh) {
    auto const &ranges = occurrence.indexed_mesh->ranges;

    for (std::uint32_t i = 0U; i < ranges.size(); ++i) {
      if (component && (i == *component) != selected_only) {
        continue;
      }

      auto const &range = ranges[i];
      auto const draw_mode =
        range.object_index
          ? render::ResolveChildDisplayMode(
              mode, appearance.GetChildMode(occurrence.volume_id, i))
          : mode;

      if (draw_mode != render::GGEMSGeometryDisplayMode::None) {
        constants.draw_offset = range.first_triangle;
        draw(draw_mode, 3U * range.triangle_count, 1U, first_range + i);
      }
    }

    return;
  }

  if (!occurrence.voxel_slices) {
    constants.draw_offset = 0U;
    draw(mode, mesh.vertex_count, 1U, 0U);
    return;
  }

  for (auto const &batch : occurrence.voxel_slices->batches) {
    auto const draw_mode = render::ResolveVoxelDisplayMode(
      mode, appearance.GetVoxelMappingMode(occurrence.volume_id,
                                           batch.mapping_index));

    if (draw_mode == render::GGEMSGeometryDisplayMode::None) {
      continue;
    }

    constants.color = ToVulkanClearColor(batch.color);
    constants.color[3U] = alpha;
    constants.draw_offset = batch.plane;

    draw(draw_mode, mesh.vertex_count, batch.instance_count,
         batch.first_instance);
  }
}

} // namespace ggems::ui::detail
