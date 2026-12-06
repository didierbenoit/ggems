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
 * \brief Resolves independent physical hierarchy display modes.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <optional>
#include <span>

#include "GGEMS/render/GGEMSGeometryAppearance.hh"
#include "GGEMS/render/GGEMSGeometryScene.hh"

namespace ggems::render {

// =============================================================================
// =============================================================================

auto ResolveGeometryDisplayMode(
  GGEMSGeometryOccurrence const &occurrence,
  GGEMSGeometryAppearance const &appearance) noexcept
  -> GGEMSGeometryDisplayMode {
  if (occurrence.volume_id == 0U) {
    return appearance.mode_override == GGEMSGeometryDisplayMode::None
             ? GGEMSGeometryDisplayMode::None
             : GGEMSGeometryDisplayMode::Wireframe;
  }

  return appearance.mode_override.value_or(
    occurrence.children.empty() ? GGEMSGeometryDisplayMode::Solid
                                : GGEMSGeometryDisplayMode::Wireframe);
}

// =============================================================================
// =============================================================================

namespace {

/*! \brief Returns a uniform drawable mode, or nullopt for mixed or empty
 * counts.
 * \param[in] counts Drawable counts in display-mode order.
 * \return The sole represented mode, if any.
 */
auto UniformMode(std::array<std::size_t, 3> const &counts) noexcept
  -> std::optional<GGEMSGeometryDisplayMode> {
  std::optional<GGEMSGeometryDisplayMode> result;
  for (std::size_t index = 0U; index < counts.size(); ++index) {
    if (counts[index] != 0U) {
      if (result) {
        return std::nullopt;
      }
      result = static_cast<GGEMSGeometryDisplayMode>(index);
    }
  }
  return result;
}

} // namespace

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::Reset(GGEMSGeometryScene const &scene)
  -> void {
  occurrences_.assign(scene.occurrences.size(), {});
  occurrence_counts_.assign(scene.occurrences.size(), {});
  group_counts_.assign(scene.groups.size(), {});
  object_ranges_.clear();
  object_offsets_.resize(scene.occurrences.size() + 1U);

  child_modes_.assign(scene.occurrences.size(), {});
  for (auto const &occurrence : scene.occurrences) {
    auto const mode = GetOccurrenceMode(scene, occurrence.volume_id);
    object_offsets_[occurrence.volume_id] = object_ranges_.size();

    ModeCounts counts{};
    auto &modes = child_modes_[occurrence.volume_id];
    if (occurrence.voxel_slices) {
      modes.reserve(occurrence.voxel_slices->mappings.size());
      for (auto const &mapping : occurrence.voxel_slices->mappings) {
        modes.push_back({.mode = mapping.mode, .drawable = false});
      }
      for (auto const &batch : occurrence.voxel_slices->batches) {
        auto &mapping = modes[batch.mapping_index];
        if (!mapping.drawable) {
          mapping.drawable = true;
          ++counts[static_cast<std::size_t>(mapping.mode)];
        }
      }
    } else if (occurrence.indexed_mesh) {
      auto const &ranges = occurrence.indexed_mesh->ranges;
      modes.assign(ranges.size(), {.mode = mode, .drawable = true});
      counts[static_cast<std::size_t>(mode)] = modes.size();
      for (std::uint32_t index = 0U; index < ranges.size(); ++index) {
        if (ranges[index].object_index) {
          object_ranges_.push_back(index);
        }
      }
    } else {
      counts[static_cast<std::size_t>(mode)] = 1U;
    }
    SetCounts(occurrence, counts);
  }
  object_offsets_.back() = object_ranges_.size();
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::Clear() noexcept -> void {
  occurrences_.clear();
  occurrence_counts_.clear();
  group_counts_.clear();
  child_modes_.clear();
  object_ranges_.clear();
  object_offsets_.clear();
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::GetOccurrences() const noexcept
  -> std::span<GGEMSGeometryAppearance const> {
  return occurrences_;
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::GetOccurrenceMode(
  GGEMSGeometryScene const &scene, std::uint32_t volume_id) const noexcept
  -> GGEMSGeometryDisplayMode {
  return ResolveGeometryDisplayMode(scene.occurrences[volume_id],
                                    occurrences_[volume_id]);
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::GetOccurrenceSummary(std::uint32_t volume_id)
  const noexcept -> std::optional<GGEMSGeometryDisplayMode> {
  return UniformMode(occurrence_counts_[volume_id]);
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::SetOccurrenceMode(
  GGEMSGeometryScene const &scene, std::uint32_t volume_id,
  GGEMSGeometryDisplayMode mode) noexcept -> void {
  occurrences_[volume_id].mode_override = mode;
  for (auto &child : child_modes_[volume_id]) {
    child.mode = mode;
  }
  ModeCounts counts{};
  auto const &previous = occurrence_counts_[volume_id];
  counts[static_cast<std::size_t>(GetOccurrenceMode(scene, volume_id))] =
    std::reduce(previous.begin(), previous.end());
  SetCounts(scene.occurrences[volume_id], counts);
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::GetGroupMode(std::uint32_t group_index)
  const noexcept -> std::optional<GGEMSGeometryDisplayMode> {
  return UniformMode(group_counts_[group_index]);
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::SetGroupMode(
  GGEMSGeometryScene const &scene, std::uint32_t group_index,
  GGEMSGeometryDisplayMode mode) noexcept -> void {
  for (auto const member : scene.groups[group_index].members) {
    SetOccurrenceMode(scene, member, mode);
  }
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::GetObjectRanges(
  std::uint32_t volume_id) const noexcept -> std::span<std::uint32_t const> {
  auto const first = object_offsets_[volume_id];
  return std::span{object_ranges_}.subspan(
    first, object_offsets_[volume_id + 1U] - first);
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::GetChildMode(
  std::uint32_t volume_id, std::uint32_t index) const noexcept
  -> GGEMSGeometryDisplayMode {
  return child_modes_[volume_id][index].mode;
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::SetChildMode(
  GGEMSGeometryScene const &scene, std::uint32_t volume_id, std::uint32_t index,
  GGEMSGeometryDisplayMode mode) noexcept -> void {
  auto &child = child_modes_[volume_id][index];
  if (child.drawable && child.mode != mode) {
    auto counts = occurrence_counts_[volume_id];
    --counts[static_cast<std::size_t>(child.mode)];
    ++counts[static_cast<std::size_t>(mode)];
    SetCounts(scene.occurrences[volume_id], counts);
  }
  child.mode = mode;
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::GetVoxelMappingMode(
  std::uint32_t volume_id, std::uint32_t mapping_index) const noexcept
  -> GGEMSGeometryDisplayMode {
  return GetChildMode(volume_id, mapping_index);
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::SetVoxelMappingMode(
  GGEMSGeometryScene const &scene, std::uint32_t volume_id,
  std::uint32_t mapping_index, GGEMSGeometryDisplayMode mode) noexcept -> void {
  SetChildMode(scene, volume_id, mapping_index, mode);
}

// -----------------------------------------------------------------------------

auto GGEMSGeometryAppearanceState::SetCounts(
  GGEMSGeometryOccurrence const &occurrence, ModeCounts const &counts) noexcept
  -> void {
  auto &previous = occurrence_counts_[occurrence.volume_id];
  for (auto const group : occurrence.controlling_groups) {
    for (std::size_t i = 0U; i < counts.size(); ++i) {
      group_counts_[group][i] -= previous[i];
      group_counts_[group][i] += counts[i];
    }
  }
  previous = counts;
}

} // namespace ggems::render
