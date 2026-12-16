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
 * \brief Resolves host priority declarations over physical volume subtrees.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include "GGEMS/geometry/GGEMSRigidPose.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "GGEMS/GGEMSException.hh"

namespace {

/*! \brief Identity of a volume source or a single live attachment. */
using Source = ggems::geometry::detail::GGEMSVolumePriority::Source;

/*! \brief Records a unique placement or an ambiguous repeated source. */
struct Placements {
  /*! \brief Unique ID across the entire World, zero if ambiguous. */
  std::uint32_t unique{};

  /*! \brief Common captured recipe, zero for unrelated captures. */
  std::uint32_t group{};

  /*! \brief Unique sibling ID under each physical parent, zero if ambiguous. */
  std::unordered_map<std::uint32_t, std::uint32_t> by_parent;

  /*!
   * \brief Registers a value capture without choosing among unrelated copies.
   * \param[in] id Physical ID of this placement.
   * \param[in] parent Physical parent ID or zero for World.
   * \param[in] recipe Captured group shared by copies of one recipe.
   */
  auto Add(std::uint32_t id, std::uint32_t parent, std::uint32_t recipe)
    -> void {
    if (by_parent.empty()) {
      unique = id;
      group = recipe;
    } else {
      unique = 0U;
      if (group != recipe) {
        group = 0U;
      }
    }

    auto [local, inserted] = by_parent.try_emplace(parent, id);

    if (!inserted) {
      local->second = 0U;
    }
  }
};

/*!
 * \brief Resolves a lower source in the physical copy that declared the edge.
 * \param[in] matches Captured placements of the requested lower source.
 * \param[in] parent Physical parent of the higher occurrence.
 * \return One lower physical ID.
 * \throws ggems::core::GGEMSRecoverable On missing or ambiguous identity.
 */
auto ResolveTarget(Placements const &matches, std::uint32_t parent)
  -> std::uint32_t {
  if (matches.unique != 0U) {
    return matches.unique;
  }

  if (matches.by_parent.empty()) {
    throw ggems::core::GGEMSRecoverable(
      "Priority target is missing or belongs to a different World.");
  }

  // An edge between two daughters of a repeated block stays in that copy.
  auto const sibling = matches.by_parent.find(parent);

  if (matches.group != 0U && parent != 0U &&
      sibling != matches.by_parent.end() && sibling->second != 0U) {
    return sibling->second;
  }

  throw ggems::core::GGEMSRecoverable(
    "Priority target identifies multiple placements in this World.");
}

// =============================================================================
// =============================================================================

/*!
 * \brief Rejects direct and inherited cycles by topological elimination.
 * \param[in] graph Directed adjacency over subtree entry and exit vertices.
 * \throws ggems::core::GGEMSRecoverable If any cycle survives.
 */
auto RequireAcyclic(std::vector<std::vector<std::size_t>> const &graph)
  -> void {
  std::vector<std::size_t> incoming(graph.size());

  for (auto const &edges : graph) {
    for (auto target : edges) {
      ++incoming[target];
    }
  }

  std::vector<std::size_t> ready;

  for (std::size_t vertex = 0; vertex < graph.size(); ++vertex) {
    if (incoming[vertex] == 0U) {
      ready.push_back(vertex);
    }
  }

  for (std::size_t index = 0; index < ready.size(); ++index) {
    for (auto target : graph[ready[index]]) {
      if (--incoming[target] == 0U) {
        ready.push_back(target);
      }
    }
  }

  if (ready.size() != graph.size()) {
    throw ggems::core::GGEMSRecoverable(
      "Geometry priorities contain a cycle, possibly through a descendant.");
  }
}

} // namespace

// =============================================================================
// =============================================================================

namespace ggems::geometry {

auto GGEMSRigidPose::CapturePriority() const -> detail::GGEMSVolumePriority {
  if (!source_) {
    source_ = std::make_shared<detail::GGEMSVolumePriority::Origin>();
  }

  return {.source = source_, .targets = targets_};
}

// -----------------------------------------------------------------------------

auto GGEMSRigidPose::DeclarePriority(GGEMSRigidPose const &lower) -> void {
  if (this == &lower) {
    throw core::GGEMSRecoverable("A volume cannot have priority over itself.");
  }

  if (HasLiveAttachment()) {
    throw core::GGEMSRecoverable(
      "Declare priorities before attaching the higher volume.");
  }

  auto target = lower.HasLiveAttachment()
                  ? std::get<Shared>(lower.pose_)->target
                  : lower.CapturePriority().source;

  if (targets_ && std::ranges::contains(*targets_, target)) {
    return;
  }

  auto updated = std::make_shared<std::vector<Source>>();

  if (targets_) {
    *updated = *targets_;
  }

  updated->push_back(std::move(target));
  targets_ = std::move(updated);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::ExtendPriorityHierarchy() -> void {
  // Each placement has an entry (even) and an exit (odd). Entries descend,
  // exits ascend. Only explicit edges cross from an exit to an entry, so
  // siblings and ordinary containment alone never imply precedence.
  auto const first = priorities_.size() / 2U;
  priorities_.resize(2U * volumes_.size());
  for (auto index = first; index < volumes_.size(); ++index) {
    auto const entry = 2U * index;
    priorities_[entry].push_back(entry + 1U);
    auto const parent = volumes_[index].parent_volume_id;

    if (parent != 0U) {
      auto const mother = 2U * static_cast<std::size_t>(parent - 1U);
      priorities_[mother].push_back(entry);
      priorities_[entry + 1U].push_back(mother + 1U);
    }
  }
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::CompilePriorities(std::span<Occurrence const> existing)
  -> void {
  auto const added = std::span{volumes_}.subspan(existing.size());

  std::unordered_map<Source, Placements> placements;

  for (auto const &volume : added) {
    if (volume.priority.targets) {
      for (auto const &target : *volume.priority.targets) {
        placements.try_emplace(target);
      }
    }
  }

  if (placements.empty() && !HasPriorities()) {
    return;
  }

  ExtendPriorityHierarchy();

  if (placements.empty()) {
    return;
  }

  for (std::size_t index = 0; index < volumes_.size(); ++index) {
    auto const &volume =
      index < existing.size() ? existing[index] : volumes_[index];
    auto const id = static_cast<std::uint32_t>(index + 1U);

    if (auto live = placements.find(volume.live_source);
        live != placements.end()) {
      live->second.unique = id;
    }

    auto const found = placements.find(volume.priority.source);

    if (found != placements.end()) {
      found->second.Add(id, volume.parent_volume_id, volume.authored_group_id);
    }
  }

  for (auto index = existing.size(); index < volumes_.size(); ++index) {
    auto const &volume = volumes_[index];

    if (!volume.priority.targets) {
      continue;
    }

    auto &edges = priorities_[(2U * index) + 1U];

    for (auto const &target : *volume.priority.targets) {
      auto const lower =
        ResolveTarget(placements.at(target), volume.parent_volume_id);
      auto const entry = 2U * static_cast<std::size_t>(lower - 1U);
      if (!std::ranges::contains(edges, entry)) {
        edges.push_back(entry);
      }
    }
  }

  RequireAcyclic(priorities_);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::HasPriorityOver(std::uint32_t higher,
                                 std::uint32_t lower) const -> bool {
  if (!HasPriorities() || higher == 0U || lower == 0U ||
      higher > volumes_.size() || lower > volumes_.size()) {
    return false;
  }

  auto const goal = 2U * static_cast<std::size_t>(lower - 1U);
  auto const start = (2U * static_cast<std::size_t>(higher - 1U)) + 1U;
  std::vector<std::size_t> pending{start};
  std::vector<bool> visited(priorities_.size());

  while (!pending.empty()) {
    auto const vertex = pending.back();
    pending.pop_back();
    if (vertex == goal) {
      return true;
    }

    if (!visited[vertex]) {
      visited[vertex] = true;
      pending.append_range(priorities_[vertex]);
    }
  }

  return false;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::OrderedPair(std::size_t first, std::size_t second) const
  -> bool {
  auto const left = static_cast<std::uint32_t>(first + 1U);
  auto const right = static_cast<std::uint32_t>(second + 1U);

  return HasPriorityOver(left, right) || HasPriorityOver(right, left);
}

} // namespace ggems::geometry
