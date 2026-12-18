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
 * \brief Owns the parent-local rigid pose of an authored volume.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <memory>
#include <utility>
#include <variant>
#include <vector>

#include "GGEMS/GGEMSException.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/GGEMSRotation3D.hh"

namespace ggems::geometry {

namespace detail {

/*! \brief Captures a placement source and its priority targets. */
struct GGEMSVolumePriority {
  /*! \brief Lifetime token independent of pose, asset and Material. */
  struct Origin {};

  /*! \brief Shared identity with no reference to the authored object. */
  using Source = std::shared_ptr<Origin const>;

  /*! \brief Authoring value from which the placement was captured. */
  Source source;

  /*! \brief Immutable lower-priority sources, absent for ordinary captures. */
  std::shared_ptr<std::vector<Source> const> targets;
};

} // namespace detail

/*! \brief Owns pose and priority authoring for all physical volume families. */
class GGEMSRigidPose {
protected:
  /*! \brief Integer parent-local position and proper local-to-parent basis. */
  struct Coordinates {
    /*! \brief Parent-frame location of the local origin in picometers. */
    Position3PM position_pm{};

    /*! \brief Active orientation about the local origin. */
    GGEMSRotation3D rotation{};
  };

  /*! \brief Initializes a detached identity pose. */
  GGEMSRigidPose() noexcept = default;

  /*!
   * \brief Copies the effective pose as an independent value.
   * \param[in] other Source of the parent-local position and rotation.
   */
  GGEMSRigidPose(GGEMSRigidPose const &other) noexcept
      : pose_(other.LocalPose()), targets_(other.targets_) {}

  /*!
   * \brief Replaces this pose with an independent copy.
   * \param[in] other Source of the parent-local position and rotation.
   * \return This pose.
   */
  auto operator=(GGEMSRigidPose const &other) noexcept -> GGEMSRigidPose & {
    if (this != &other) {
      pose_ = Coordinates{other.LocalPose()};
      source_.reset();
      targets_ = other.targets_;
    }

    return *this;
  }

  /*!
   * \brief Transfers the pose and its live attachment, if present.
   * \param[in,out] other Source reset to the identity pose.
   */
  GGEMSRigidPose(GGEMSRigidPose &&other) noexcept
      : pose_(std::exchange(other.pose_, Coordinates{})),
        source_(std::move(other.source_)), targets_(std::move(other.targets_)) {
  }

  /*!
   * \brief Takes ownership of another pose and its live attachment, if present.
   * \param[in,out] other Source reset to the identity pose on transfer.
   * \return This pose.
   */
  auto operator=(GGEMSRigidPose &&other) noexcept -> GGEMSRigidPose & {
    if (this != &other) {
      pose_ = std::exchange(other.pose_, Coordinates{});
      source_ = std::move(other.source_);
      targets_ = std::move(other.targets_);
    }

    return *this;
  }

  /*!
   * \brief Accesses the volume's current parent-local pose.
   * \tparam Self Concrete pose owner with its original const qualification.
   * \param[in] self Volume owning or sharing the pose.
   * \return Borrowed position and rotation with the owner's const
   * qualification.
   */
  template <class Self>
  [[nodiscard]] auto LocalPose(this Self &self) noexcept
    -> decltype(std::get<Coordinates>(self.pose_)) {

    if (auto const *shared = std::get_if<Shared>(&self.pose_)) {
      return (*shared)->coordinates;
    }

    return std::get<Coordinates>(self.pose_);
  }

public:
  /*!
   * \brief Gives this entire physical subtree priority over another subtree.
   *
   * Declare each edge before the first capture of the higher volume, even
   * when adding it to a detached mother. Later source edits leave earlier
   * captures unchanged. Each repeated copy carries the same declaration.
   * Daughters keep their own IDs, parents and materials. A child declaration
   * never promotes its mother. Sharing a lower target does not order peers.
   * A live target identifies that exact attachment. A detached target must
   * resolve to one placement, or one sibling per copy of the same captured
   * recipe. World admission rejects ambiguous targets and cycles.
   *
   * Finish authoring before initialization. Navigation resolves competing
   * physical owners in their common support and skips hidden boundaries.
   * \tparam Self Concrete analytical volume, mesh or voxelized grid.
   * \param[in,out] self Detached source whose priority is being configured.
   * \param[in] lower Source identifying the lower placement at admission.
   * \return This concrete volume for chaining.
   * \throws core::GGEMSRecoverable On self-reference or a live receiver.
   */
  template <class Self>
  auto SetPriorityOver(this Self &self, GGEMSRigidPose const &lower) -> Self & {
    self.DeclarePriority(lower);
    return self;
  }

  /*!
   * \brief Captures priority provenance before copying a volume by value.
   * \return Stable source identity and the current immutable declarations.
   */
  [[nodiscard]] auto CapturePriority() const -> detail::GGEMSVolumePriority;

  /*! \brief Captures static authoring data and shares the source's rigid pose.
   * \tparam Shape Concrete native volume type.
   * \param[in,out] source Explicit volume being attached.
   * \return An occurrence with an independently captured shape and Material.
   * \throws core::GGEMSRecoverable If the source already has a live occurrence.
   */
  template <class Shape>
  [[nodiscard]] auto CaptureForAttachment(this Shape &source) -> Shape {
    if (source.HasLiveAttachment()) {
      throw core::GGEMSRecoverable("Volume already has a live attachment.");
    }

    auto capture = source;
    auto shared = std::make_shared<LivePose>(source.LocalPose(),
                                             capture.CapturePriority().source);
    source.pose_ = shared;
    capture.pose_ = std::move(shared);

    return capture;
  }

private:
  /*! \brief Links an explicit attachment without retaining its owner. */
  struct LivePose {
    /*! \brief Editable parent-local pose. */
    Coordinates coordinates;

    /*! \brief Identifies this attachment independently of later reuse. */
    detail::GGEMSVolumePriority::Source target;
  };

  /*!
   * \brief Shared only by the authoring source and its explicit placement.
   */
  using Shared = std::shared_ptr<LivePose>;

  /*!
   * \brief Detached poses stay inline; only explicit attachments allocate.
   */
  std::variant<Coordinates, Shared> pose_{Coordinates{}};

  /*! \brief Allocated on first capture or reference, fresh on value copy. */
  mutable detail::GGEMSVolumePriority::Source source_;

  /*! \brief Shared until a new declaration replaces the immutable list. */
  std::shared_ptr<std::vector<detail::GGEMSVolumePriority::Source> const>
    targets_;

  /*!
   * \brief Tests whether a live placement still shares this source pose.
   * \return True while the explicit attachment exists.
   */
  [[nodiscard]] auto HasLiveAttachment() const noexcept -> bool {
    auto const *shared = std::get_if<Shared>(&pose_);
    return shared != nullptr && shared->use_count() > 1;
  }

  /*!
   * \brief Appends a previously undeclared target to the next capture.
   * \param[in] lower Target source, resolved when placed in a World.
   * \throws core::GGEMSRecoverable On self-reference or a live receiver.
   */
  auto DeclarePriority(GGEMSRigidPose const &lower) -> void;
};

} // namespace ggems::geometry
