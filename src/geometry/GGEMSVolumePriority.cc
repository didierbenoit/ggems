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
#include "GGEMS/geometry/detail/GGEMSOverlap.hh"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <ranges>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/geometry/GGEMSAnalyticOccurrenceRecord.hh"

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
 * \brief Orders the graph by topological elimination.
 * \param[in] graph Directed adjacency over subtree entry and exit vertices.
 * \return Vertices with each source before all its destinations.
 * \throws ggems::core::GGEMSRecoverable If any cycle survives.
 */
auto PriorityOrder(std::vector<std::vector<std::size_t>> const &graph)
  -> std::vector<std::size_t> {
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

  return ready;
}

// =============================================================================
// =============================================================================

/*!
 * \brief Gives each target subtree a key, refined at nested declarations.
 * \param[in] graph Directed graph of the admitted physical placements.
 * \param[in] occurrences Parent links in parent-before-child order.
 * \param[out] records Keys for the nearest targeted ancestor, including self.
 */
auto AssignTargetGroups(
  std::vector<std::vector<std::size_t>> const &graph,
  std::span<ggems::geometry::GGEMSAnalyticOccurrenceRecord const> occurrences,
  std::span<ggems::geometry::GGEMSPriorityRecord> records) -> void {
  // Only an explicit declaration goes from an odd exit to an even entry.
  for (std::size_t exit = 1U; exit < graph.size(); exit += 2U) {
    for (auto target : graph[exit]) {
      if (target % 2U == 0U) {
        records[target / 2U].target_id =
          static_cast<std::uint32_t>((target / 2U) + 1U);
      }
    }
  }

  for (std::size_t index = 0U; index < records.size(); ++index) {
    auto const parent = occurrences[index].parent_volume_id;

    if (parent != 0U && records[index].target_id == 0U) {
      records[index].target_id = records[parent - 1U].target_id;
    }
  }
}

/*! \brief Interned target sets with their shared absolute byte offsets. */
using Profiles = std::map<std::vector<std::uint32_t>, std::uint32_t>;

/*!
 * \brief Combines reachable target keys in reverse topological order.
 * \param[in,out] profiles Canonical lists, keyed independently of pose.
 * \param[in] reachable Previously computed successor profiles.
 * \param[in] edges All outgoing arcs of this vertex.
 * \param[in] key Nonzero only at the entry of a declared target.
 * \return Shared canonical list, or null when no target is reachable.
 */
auto ReachableTargets(Profiles &profiles,
                      std::span<Profiles::value_type *const> reachable,
                      std::span<std::size_t const> edges, std::uint32_t key)
  -> Profiles::value_type * {
  Profiles::value_type *first = nullptr;
  std::vector<std::uint32_t> targets;

  if (key != 0U) {
    targets.push_back(key);
  }

  for (auto next : edges) {
    auto *profile = reachable[next];
    if (profile == nullptr || profile == first) {
      continue;
    }

    if (first == nullptr) {
      first = profile;
    } else {
      targets.append_range(profile->first);
    }
  }

  // Entire repeated assemblies usually reuse one list without a merge.
  if (targets.empty()) {
    return first;
  }

  if (first != nullptr) {
    targets.append_range(first->first);
  }

  std::ranges::sort(targets);
  auto const duplicates = std::ranges::unique(targets);
  targets.erase(duplicates.begin(), duplicates.end());

  return &*profiles.try_emplace(std::move(targets), 0U).first;
}

/*!
 * \brief Tests the same inclusive padded bounds as the device entry filter.
 * \param[in] left First physical support in World-space FP32 pm.
 * \param[in] right Second physical support in World-space FP32 pm.
 * \return True unless a separating axis excludes common support.
 */
auto BoundsOverlap(ggems::geometry::GGEMSAnalyticOccurrenceRecord const &left,
                   ggems::geometry::GGEMSAnalyticOccurrenceRecord const &right)
  -> bool {
  for (std::size_t axis = 0U; axis < 3U; ++axis) {
    if (left.minimum_pm[axis] > right.maximum_pm[axis] ||
        right.minimum_pm[axis] > left.maximum_pm[axis]) {
      return false;
    }
  }

  return true;
}

/*!
 * \brief Retains a published list unless every lower support is disjoint.
 * \param[in] occurrences Padded global support bounds, in FP32 pm.
 * \param[in] index Physical index of the potential winner.
 * \param[in] targets Complete transitive list of lower subtree keys.
 * \return True when some lower branch can compete at this pose.
 */
auto MayMaskTarget(
  std::span<ggems::geometry::GGEMSAnalyticOccurrenceRecord const> occurrences,
  std::size_t index, std::span<std::uint32_t const> targets) -> bool {
  auto const &higher = occurrences[index];

  return std::ranges::any_of(targets, [&](auto id) -> bool {
    return BoundsOverlap(higher, occurrences[id - 1U]);
  });
}

/*!
 * \brief Retains sibling collections that may interrupt a physical owner.
 *
 * The owner's bounds stay fixed. Only the occupied branch changes as the
 * search climbs. The linked lists include World grids omitted from the BVH.
 * \param[in] occurrences Posed physical descriptors in VolumeID order.
 * \param[in] records Published target groups and active list lengths.
 * \param[in] reachable Interned target sets in priority graph order.
 * \param[in] owner Zero-based physical index.
 * \return One bit per level, starting with the owner's own siblings.
 */
auto AncestorScanMask(
  std::span<ggems::geometry::GGEMSAnalyticOccurrenceRecord const> occurrences,
  std::span<ggems::geometry::GGEMSPriorityRecord const> records,
  std::span<Profiles::value_type *const> reachable, std::size_t owner)
  -> std::uint32_t {
  // Bound publication work even for a very wide collection. An unfinished
  // proof leaves the entire level searchable.
  constexpr std::size_t k_scan_budget = 64U;
  std::uint32_t mask = 0U;
  auto branch = static_cast<std::uint32_t>(owner + 1U);

  for (std::uint32_t bit = 1U; branch != 0U; bit <<= 1U) {
    auto const index = branch - 1U;
    auto const parent = occurrences[index].parent_volume_id;
    auto sibling = parent == 0U ? 1U : occurrences[parent - 1U].first_child_id;
    std::span<std::uint32_t const> targets;

    if (auto const count = records[index].active_count; count != 0U) {
      targets = std::span{reachable[(2U * index) + 1U]->first}.first(count);
    }

    for (std::size_t visited = 0U; sibling != 0U; ++visited) {
      if (visited == k_scan_budget) {
        mask |= bit;
        break;
      }

      auto const &other = occurrences[sibling - 1U];

      if (sibling != branch && BoundsOverlap(occurrences[owner], other)) {
        auto const target = records[sibling - 1U].target_id;

        if (target == 0U || !std::ranges::binary_search(targets, target)) {
          mask |= bit;
          break;
        }
      }
      sibling = other.next_sibling_id;
    }
    branch = parent;
  }

  return mask;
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

  static_cast<void>(PriorityOrder(priorities_));
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AppendPriorityProfiles(AuxiliaryLayout &layout,
                                        bool prepare_bounds) const -> void {
  auto &records = layout.priority_records;
  records.resize(volumes_.size());
  AssignTargetGroups(priorities_, layout.occurrences, records);

  // The key of every targeted entry propagates to all preceding vertices.
  // This includes nested targets whose key differs from that of the mother.
  // A placement wins over exactly the groups reachable from its exit.
  Profiles profiles;
  std::vector<Profiles::value_type *> reachable(priorities_.size());
  auto const order = PriorityOrder(priorities_);

  for (auto vertex : std::views::reverse(order)) {
    auto const index = vertex / 2U;
    auto const group = records[index].target_id;
    auto const key = vertex % 2U == 0U && group == index + 1U ? group : 0U;
    reachable[vertex] =
      ReachableTargets(profiles, reachable, priorities_[vertex], key);
  }

  for (std::size_t index = 0U; index < records.size(); ++index) {
    auto *profile = reachable[(2U * index) + 1U];

    if (profile == nullptr) {
      continue;
    }

    auto &[targets, offset] = *profile;

    if (offset == 0U) {
      auto constexpr limit = std::numeric_limits<std::uint32_t>::max();
      auto const bytes = std::span{targets}.size_bytes();

      if (bytes > limit - layout.byte_count) {
        throw core::GGEMSRecoverable(
          "Priority lists exceed the 32-bit auxiliary byte-offset domain.");
      }

      offset = static_cast<std::uint32_t>(layout.byte_count);
      layout.priority_targets.append_range(targets);
      layout.byte_count += bytes;
    }

    auto &record = records[index];
    record.list_offset = offset;

    if (prepare_bounds && MayMaskTarget(layout.occurrences, index, targets)) {
      record.active_count = static_cast<std::uint32_t>(targets.size());
    }
  }

  if (prepare_bounds) {
    // Every placement needs a mask, even without an outgoing priority.
    for (std::size_t index = 0U; index < records.size(); ++index) {
      records[index].ancestor_scan_mask =
        AncestorScanMask(layout.occurrences, records, reachable, index);
    }
  }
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

auto detail::OrderedPair(GGEMSWorld const &world, std::size_t first,
                         std::size_t second) -> bool {
  auto const left = static_cast<std::uint32_t>(first + 1U);
  auto const right = static_cast<std::uint32_t>(second + 1U);

  return world.HasPriorityOver(left, right) ||
         world.HasPriorityOver(right, left);
}

} // namespace ggems::geometry
