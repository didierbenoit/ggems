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
 * \brief Maps imported voxel labels to a local material palette.
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/GGEMSRotation3D.hh"
#include "GGEMS/geometry/GGEMSVoxelizedVolume.hh"
#include "GGEMS/io/detail/GGEMSMetaImage.hh"
#include "GGEMS/logging/GGEMSLogMacros.hh"
#include "GGEMS/materials/GGEMSMaterial.hh"
#include "GGEMS/materials/GGEMSMaterialManager.hh"
#include "GGEMS/render/GGEMSColorNames.hh"
#include "GGEMS/render/GGEMSColorTypes.hh"
#include "GGEMS/render/GGEMSGeometryAppearance.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"
#include "GGEMS/units/GGEMSUnitFormatting.hh"

namespace ggems::geometry {

namespace {

/*!
 * \brief Reads the absent or complete two-column presentation suffix.
 * \param[in,out] row Mapping row positioned after MIN MAX MATERIAL.
 * \param[in] default_color Exact named Material's presentation color.
 * \param[in] material_file Mapping path for input diagnostics.
 * \param[in] line_number One-based mapping line.
 * \return Solid with the Material color, or the explicit mode and color.
 * \throws core::GGEMSRecoverable If suffix arity, mode, or color is invalid.
 */
auto ReadDisplayStyle(std::istringstream &row, render::ColorKey default_color,
                      std::filesystem::path const &material_file,
                      std::size_t line_number) -> GGEMSVoxelDisplayStyle {
  GGEMSVoxelDisplayStyle style{
    .mode = render::GGEMSGeometryDisplayMode::Solid,
    .color = default_color,
  };

  std::string mode;
  if (!(row >> mode)) {
    return style;
  }

  std::string color;
  std::string extra;

  if (!(row >> color) || (row >> extra)) {
    throw core::GGEMSRecoverable(std::format(
      "{}: line {}: expected MIN MAX MATERIAL or MIN MAX MATERIAL MODE COLOR.",
      material_file.string(), line_number));
  }

  if (mode == "None") {
    style.mode = render::GGEMSGeometryDisplayMode::None;
  } else if (mode == "Wireframe") {
    style.mode = render::GGEMSGeometryDisplayMode::Wireframe;
  } else if (mode != "Solid") {
    throw core::GGEMSRecoverable(
      std::format("{}: line {}: unknown display mode '{}'; expected None, "
                  "Wireframe, or Solid.",
                  material_file.string(), line_number, mode));
  }

  auto const resolved_color = render::ParseColorName(color);

  if (!resolved_color) {
    throw core::GGEMSRecoverable(
      std::format("{}: line {}: unknown GGEMS color '{}'.",
                  material_file.string(), line_number, color));
  }

  style.color = *resolved_color;

  return style;
}

} // namespace

/*! \brief Shared immutable import data, separate from the authored pose. */
struct GGEMSVoxelizedVolume::Data {
  /*!
   * \brief Builds physical palette labels and separate mapping presentation.
   * \param[in] material_file Three- or five-column label mapping path.
   * \throws core::GGEMSRecoverable If ranges, materials, display styles, or
   * label coverage fail.
   */
  auto BuildMaterialLabels(std::filesystem::path const &material_file) -> void;

  /*! \brief Imported grid geometry. */
  io::detail::GGEMSMetaImage grid;

  /*! \brief Original labels with X varying fastest. */
  std::vector<std::uint16_t> labels;

  /*! \brief Owned values deduplicated by exact scientific identity. */
  std::vector<core::materials::GGEMSMaterial> materials;

  /*! \brief One compact local material-palette index per voxel. */
  std::vector<std::uint16_t> material_labels;

  /*! \brief One style per mapping row, sorted by exclusive label endpoint. */
  std::vector<GGEMSVoxelDisplayMapping> display_styles;
};

// =============================================================================
// =============================================================================

auto GGEMSVoxelizedVolume::Data::BuildMaterialLabels(
  std::filesystem::path const &material_file) -> void {
  std::ifstream mapping{material_file};

  if (!mapping) {
    throw core::GGEMSRecoverable(
      std::format("Cannot read material file '{}'.", material_file.string()));
  }

  auto constexpr label_count =
    static_cast<std::uint32_t>(std::numeric_limits<std::uint16_t>::max()) + 1U;

  auto constexpr unmapped = std::numeric_limits<std::uint32_t>::max();

  std::vector<std::uint32_t> material_indices(label_count, unmapped);

  auto &manager = core::materials::GGEMSMaterialManager::GetInstance();

  std::size_t line_number{};
  std::string line;
  while (std::getline(mapping, line)) {
    ++line_number;
    auto const text = io::detail::Trim(line);

    if (text.empty() || text.starts_with('#')) {
      continue;
    }

    std::istringstream row{std::string{text}};
    std::string minimum;
    std::string maximum;
    std::string name;

    if (!(row >> minimum >> maximum >> name)) {
      throw core::GGEMSRecoverable(
        std::format("{}: line {}: expected MIN MAX MATERIAL or "
                    "MIN MAX MATERIAL MODE COLOR.",
                    material_file.string(), line_number));
    }

    auto const first = io::detail::ParseValues<std::uint32_t, 1>(
      minimum, material_file, "MIN")[0];

    auto const last = io::detail::ParseValues<std::uint32_t, 1>(
      maximum, material_file, "MAX")[0];

    if (first >= label_count || last > label_count || last < first) {
      throw core::GGEMSRecoverable(
        std::format("{}: line {}: invalid uint16 label range.",
                    material_file.string(), line_number));
    }

    auto const end = first == last ? first + 1U : last;
    for (auto label = first; label < end; ++label) {
      if (material_indices[label] != unmapped) {
        throw core::GGEMSRecoverable(
          std::format("{}: line {}: overlapping label {}.",
                      material_file.string(), line_number, label));
      }
    }

    auto const &material = manager.Require(manager.GetOrAdd(name));
    auto const style =
      ReadDisplayStyle(row, material.GetColor(), material_file, line_number);

    auto const existing =
      std::ranges::find_if(materials, [&](auto const &candidate) -> bool {
        return core::materials::HasSameScientificIdentity(candidate, material);
      });

    auto const local_index =
      static_cast<std::uint32_t>(existing - materials.begin());

    if (existing == materials.end()) {
      materials.push_back(material);
    }

    for (auto label = first; label < end; ++label) {
      material_indices[label] = local_index;
    }

    display_styles.push_back({
      .first_label = first,
      .end_label = end,
      .material_name = std::move(name),
      .style = style,
    });
  }

  if (mapping.bad()) {
    throw core::GGEMSRecoverable(std::format(
      "Failed reading material file '{}'.", material_file.string()));
  }

  std::ranges::sort(display_styles, {}, &GGEMSVoxelDisplayMapping::end_label);
  material_labels.reserve(labels.size());

  for (auto const label : labels) {
    auto const material_index = material_indices[label];
    if (material_index == unmapped) {
      throw core::GGEMSRecoverable(
        std::format("{}: RAW label {} has no material mapping.",
                    material_file.string(), label));
    }
    material_labels.push_back(static_cast<std::uint16_t>(material_index));
  }
}

// -----------------------------------------------------------------------------

GGEMSVoxelizedVolume::GGEMSVoxelizedVolume(
  std::filesystem::path const &image_file,
  std::filesystem::path const &material_file)
    : GGEMSVoxelizedVolume(std::string{}, image_file, material_file) {}

// -----------------------------------------------------------------------------

GGEMSVoxelizedVolume::GGEMSVoxelizedVolume(
  std::string name, std::filesystem::path const &image_file,
  std::filesystem::path const &material_file)
    : name_(std::move(name)) {
  auto data = std::make_shared<Data>();
  data->grid = io::detail::ReadMetaImage(image_file, data->labels);
  data->BuildMaterialLabels(material_file);

  data_ = std::move(data);
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::SetPosition(Position3PM center) noexcept
  -> GGEMSVoxelizedVolume & {
  LocalPose().position_pm = center;
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::SetRotation(units::Angle angle_x,
                                       units::Angle angle_y,
                                       units::Angle angle_z)
  -> GGEMSVoxelizedVolume & {
  LocalPose().rotation = BuildRotationXYZ(angle_x, angle_y, angle_z);
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::Verbose() -> GGEMSVoxelizedVolume & {
  auto const &pose = LocalPose();
  auto report = std::format(
    "Voxelized volume: {}\n"
    "  Dimensions (X, Y, Z): {} x {} x {}\n"
    "  Spacing (X, Y, Z): {}, {}, {}\n"
    "  Full size (X, Y, Z): {}, {}, {}\n"
    "  Voxel count: {}\n"
    "  World center (X, Y, Z): {}, {}, {}\n"
    "  Local axes in World coordinates:\n"
    "    X: ({:.6g}, {:.6g}, {:.6g})\n"
    "    Y: ({:.6g}, {:.6g}, {:.6g})\n"
    "    Z: ({:.6g}, {:.6g}, {:.6g})\n"
    "  Original label mappings (half-open ranges):\n",
    name_.empty() ? "(unnamed)" : name_, data_->grid.dimensions[0],
    data_->grid.dimensions[1], data_->grid.dimensions[2],
    units::HumanReadable(data_->grid.spacing[0], 3),
    units::HumanReadable(data_->grid.spacing[1], 3),
    units::HumanReadable(data_->grid.spacing[2], 3),
    units::HumanReadable(data_->grid.size[0], 3),
    units::HumanReadable(data_->grid.size[1], 3),
    units::HumanReadable(data_->grid.size[2], 3), data_->labels.size(),
    units::HumanReadableSignedLength(pose.position_pm.x, 3),
    units::HumanReadableSignedLength(pose.position_pm.y, 3),
    units::HumanReadableSignedLength(pose.position_pm.z, 3),
    pose.rotation.axis_x.x, pose.rotation.axis_x.y, pose.rotation.axis_x.z,
    pose.rotation.axis_y.x, pose.rotation.axis_y.y, pose.rotation.axis_y.z,
    pose.rotation.axis_z.x, pose.rotation.axis_z.y, pose.rotation.axis_z.z);

  constexpr std::array mode_names{"None", "Wireframe", "Solid"};
  for (auto const &mapping : data_->display_styles) {
    report +=
      std::format("    [{}, {}): {}; mode={}; color={}\n", mapping.first_label,
                  mapping.end_label, mapping.material_name,
                  mode_names[static_cast<std::size_t>(mapping.style.mode)],
                  render::GetColorName(mapping.style.color));
  }

  report += "  Local Material palette:\n";

  for (std::size_t index = 0U; index < data_->materials.size(); ++index) {
    auto const &material = data_->materials[index];
    report +=
      std::format("    [{}] {}; density={}\n", index, material.GetName(),
                  units::HumanReadable(material.GetDensity(), 6));
  }

  GGEMS_INFO("Geometry", "{}", report);

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetPositionPM() const noexcept -> Position3PM {
  return LocalPose().position_pm;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetRotation() const noexcept
  -> GGEMSRotation3D const & {
  return LocalPose().rotation;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetColor() const noexcept -> render::ColorKey {
  return render::WHITE_White;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetDimensions() const noexcept
  -> std::array<std::size_t, 3> const & {
  return data_->grid.dimensions;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetSpacing() const noexcept
  -> std::array<units::Length, 3> const & {
  return data_->grid.spacing;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetSize() const noexcept
  -> std::array<units::Length, 3> const & {
  return data_->grid.size;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetLabels() const noexcept
  -> std::span<std::uint16_t const> {
  return data_->labels;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetMaterials() const noexcept
  -> std::span<core::materials::GGEMSMaterial const> {
  return data_->materials;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetMaterialLabels() const noexcept
  -> std::span<std::uint16_t const> {
  return data_->material_labels;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetDisplayStyle(std::uint16_t original_label)
  const noexcept -> GGEMSVoxelDisplayStyle const & {
  return data_->display_styles[GetDisplayMappingIndex(original_label)].style;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetDisplayMappings() const noexcept
  -> std::span<GGEMSVoxelDisplayMapping const> {
  return data_->display_styles;
}

// -----------------------------------------------------------------------------

auto GGEMSVoxelizedVolume::GetDisplayMappingIndex(
  std::uint16_t original_label) const noexcept -> std::uint32_t {
  auto const range =
    std::ranges::upper_bound(data_->display_styles, original_label, {},
                             &GGEMSVoxelDisplayMapping::end_label);

  return static_cast<std::uint32_t>(range - data_->display_styles.begin());
}

} // namespace ggems::geometry
