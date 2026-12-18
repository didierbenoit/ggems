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
 * \brief Declares the finite World authoring root that owns the scene volumes.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#pragma once

#include <array>
#include <cstdint>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <variant>
#include <string>
#include <unordered_map>
#include <utility>
#include <type_traits>

#include "GGEMS/geometry/GGEMSSphere.hh"
#include "GGEMS/geometry/GGEMSTubs.hh"
#include "GGEMS/geometry/GGEMSCons.hh"
#include "GGEMS/geometry/GGEMSPolyhedra.hh"
#include "GGEMS/geometry/GGEMSEllipsoid.hh"
#include "GGEMS/geometry/GGEMSTrd.hh"
#include "GGEMS/geometry/GGEMSTrap.hh"
#include "GGEMS/geometry/GGEMSAnalyticVolumeRecord.hh"
#include "GGEMS/geometry/GGEMSAnalyticOccurrenceRecord.hh"
#include "GGEMS/geometry/GGEMSBox.hh"
#include "GGEMS/geometry/GGEMSBoxRecord.hh"
#include "GGEMS/geometry/GGEMSBoxPoseRecord.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/GGEMSRotation3D.hh"
#include "GGEMS/geometry/GGEMSWorldRecord.hh"
#include "GGEMS/geometry/GGEMSVolumeAuthoring.hh"
#include "GGEMS/geometry/GGEMSRigidPose.hh"
#include "GGEMS/geometry/GGEMSMesh.hh"
#include "GGEMS/geometry/GGEMSVoxelizedVolume.hh"
#include "GGEMS/geometry/GGEMSVoxelizedVolumeRecord.hh"
#include "GGEMS/materials/GGEMSMaterial.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"

namespace ggems::geometry {

struct GGEMSMeshBVH;

/*!
 * \brief Largest admitted World full size along one axis, in picometers.
 *
 * The value is the largest even integer below the signed 64-bit maximum. It
 * keeps every World half extent at or below 2^62 - 1 pm, so every World point
 * fits CoordinatePM and the displacement between any two World points fits
 * CoordinatePM without further overflow checks. The cap applies to the World
 * only; direct children are bounded by containment in the World.
 */
inline constexpr DistancePM k_max_world_size_pm{0x7FFF'FFFF'FFFF'FFFEULL};

/*! \brief Immutable voxel assets prepared for the common device scene. */
struct GGEMSVoxelizedSceneData {
  /*! \brief Dense voxel records in physical occurrence insertion order. */
  std::vector<GGEMSVoxelizedVolumeRecord> records;

  /*! \brief Concatenated X-fastest local palette indices, two bytes per cell.
   */
  std::vector<std::uint16_t> material_labels;

  /*! \brief Concatenated local palettes mapped to dense scene MaterialIDs. */
  std::vector<std::uint32_t> material_ids;
};

/*!
 * \brief Owns a finite World, analytical hierarchies, and direct voxel or mesh
 * imports.
 *
 * The World frame is the canonical global frame of Position3PM and Direction3:
 * right-handed with X x Y = Z and default direction +Z. Faces lie at exactly
 * +/- half extent on the host integer picometer lattice. Device records convert
 * these spatial values once to FP32 pm for Navigation. The World medium is an
 * explicit owned Material value; exact Vacuum is admissible.
 *
 * The object is a host authoring value. A default-constructed World has no
 * size, no Material and no volume; SetSize(), SetMaterial() and AddVolume()
 * may be called in any order. Validate() checks the completed scene and is
 * called by GGEMSRun::SetWorld. Run initialization fixes the scene structure
 * and prepares its current placements. Physical identities follow insertion
 * order, starting at one after World identity zero. Each added shape supplies
 * a pose relative to its already added parent; World is parent zero. The
 * maximum physical depth is four below World. Detached solid values may own
 * immutable child/repeater descriptions; attaching such a subtree requires a
 * configured World and atomically admits its preorder physical expansion.
 * Ordinary analytical leaf AddVolume retains its deferred Validate() behavior.
 * A mesh occupies one direct World child with one Material. Copies of the
 * same import attached to this World share immutable acceleration.
 * Voxelized imports are direct World children with one physical identity and
 * no single Material. Their posed outer boxes must fit the closed World bounds.
 * Compact labels and poses compile into immutable device location assets.
 * Descendants must fit in their immediate parent's physical support and
 * replace its medium there. Detected sibling penetrations require explicit
 * or transitive priority. Contact needs no declaration. SetPriorityOver()
 * must precede capture of the higher volume. The lower source must identify
 * one placement per applicable recipe copy at admission. Copies preserve
 * compiled relations independently of the original authoring handles.
 * OpenCL resolves whole-subtree priority at birth and visible boundaries.
 * BuildAnalyticDeviceRecords() compiles the occurrences into tagged device
 * records with shared variable profile data. The World packs the device-visible
 * GGEMSWorldRecord and offers Contains() for static validation of authored
 * positions only. Per-particle location, intersection and World exit are
 * computed by OpenCL Navigation/Transport.
 */
class GGEMSWorld {
public:
  /*! \brief Read-only shape alternatives captured for one occurrence. */
  using Volume = std::variant<GGEMSBox, GGEMSSphere, GGEMSTubs, GGEMSEllipsoid,
                              GGEMSTrd, GGEMSTrap, GGEMSCons, GGEMSPolyhedra>;

  /*! \brief Composed host pose before conversion to device FP32 parameters. */
  struct Pose {
    /*! \brief Local origin in World coordinates, in picometers. */
    std::array<double, 3> position_pm;

    /*! \brief Local-to-World orthonormal basis. */
    GGEMSRotation3D rotation;
  };

  /*!
   * \brief Composed occurrence pose and absolute OBJ offsets for one upload.
   */
  struct PublishedPlacement {
    /*!
     * \brief Local origin and axes in World coordinates before FP32 packing.
     */
    Pose pose;

    /*!
     * \brief Mesh-local picometer offsets in original OBJ declaration order.
     */
    std::vector<Position3PM> component_translations;

    /*!
     * \brief Compares all stored placement values exactly across uploads.
     * \param[in] other Placement of the same physical occurrence.
     * \return True for identical translations and composed axes.
     */
    [[nodiscard]] auto operator==(PublishedPlacement const &other) const
      -> bool;
  };

  /*! \brief Physical occurrence placements in insertion order, excluding World.
   */
  using PublishedGeometry = std::vector<PublishedPlacement>;

  /*! \brief Creates a World with no size, no Material and no volume. */
  GGEMSWorld() = default;

  /*!
   * \brief Copies the source geometry into an independently editable World.
   * \param[in] other World supplying the captured geometry.
   */
  GGEMSWorld(GGEMSWorld const &other);

  /*!
   * \brief Transfers an editable World and its attached poses.
   * \param[in,out] other World supplying its geometry.
   * \throws core::GGEMSRecoverable If the source structure is frozen.
   */
  GGEMSWorld(GGEMSWorld &&other);

  /*!
   * \brief Replaces an editable World with an independent copy.
   * \param[in] other World supplying the captured geometry.
   * \return This World.
   * \throws core::GGEMSRecoverable If the destination structure is frozen.
   */
  auto operator=(GGEMSWorld const &other) -> GGEMSWorld &;

  /*!
   * \brief Transfers an editable World into an editable destination.
   * \param[in,out] other World supplying its geometry.
   * \return This World.
   * \throws core::GGEMSRecoverable If either structure is frozen.
   */
  auto operator=(GGEMSWorld &&other) -> GGEMSWorld &;

  /*! \brief Fixes size, Material and hierarchy for initialized Runs. */
  auto FreezeStructure() noexcept -> void { structure_frozen_ = true; }

  /*!
   * \brief Creates an unconfigured World with an owned display name.
   * \param[in] name World label; empty selects the generic display fallback.
   */
  explicit GGEMSWorld(std::string name);

  /*!
   * \brief Returns the authored World name independently of physical records.
   * \return Owned name; empty denotes an unnamed World.
   */
  [[nodiscard]] auto GetName() const noexcept -> std::string const & {
    return name_;
  }

  /*!
   * \brief Sets the full sizes along the global axes.
   *
   * \param[in] size_x Full extent along X.
   * \param[in] size_y Full extent along Y.
   * \param[in] size_z Full extent along Z.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If a size is zero, is an odd number of
   * picometers, or exceeds k_max_world_size_pm; the previous size is kept.
   */
  auto SetSize(units::Length size_x, units::Length size_y, units::Length size_z)
    -> GGEMSWorld &;

  /*!
   * \brief Sets the owned World medium.
   *
   * \param[in] material Owned World medium; no default medium exists.
   * \return This World for chained configuration.
   */
  auto SetMaterial(core::materials::GGEMSMaterial material) -> GGEMSWorld &;

  /*!
   * \brief Returns the automatically derived World surface half-band.
   *
   * The value is eight upward FP32 spacings at the largest uploaded World
   * half extent. It is half the full closed surface-band width, with no fixed
   * physical-distance floor or public tolerance setter.
   * \return Effective half-band in pm, or zero before the World size is set.
   */
  [[nodiscard]] auto GetNavigationTolerancePM() const noexcept -> float;

  /*!
   * \brief Returns the automatically derived analytic surface half-band.
   *
   * The value is the larger of eight World spacings and sixteen spacings at
   * the solid's uploaded local/global surface envelope. Validate() checks
   * that nominal features accommodate the bands; sub-band gaps may act as
   * contact.
   * \param[in] index Zero-based physical occurrence index.
   * \return Effective half-band in FP32 pm, or zero when index is absent.
   * \throws GGEMSRecoverable If a voxel grid exceeds the admitted device
   * dimension domain or its cells are unresolved under the FP32 profile.
   */
  [[nodiscard]] auto
  GetVolumeNavigationTolerancePM(std::size_t index = 0U) const -> float;

  /*!
   * \brief Adds one complete physical volume owned by this World.
   *
   * Box, Sphere, Tubs, Ellipsoid, Trd, Trap, Cons and Polyhedra can be mixed;
   * a World without volumes remains valid. Direct-child World containment is
   * checked by Validate() for a leaf, so World size may be set afterwards.
   * A captured subtree requires configured World size and Material and passes
   * complete scene admission atomically. Later source edits do not reach it.
   *
   * \param[in] box Complete Box authoring value copied into the World.
   * \param[in] parent_volume_id Existing parent VolumeID, or zero for World.
   * The copied pose is relative to that parent. The root VolumeID is the
   * previous GetVolumeCount() + 1; descendants follow in preorder. A subtree
   * requires a configured World and complete atomic scene admission.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If the Box is incomplete.
   * Also rejects an absent parent, physical depth above four, or exhausted
   * IDs. Priority targets must resolve unambiguously without cycles.
   */
  auto AddVolume(GGEMSBox const &box, std::uint32_t parent_volume_id = 0U)
    -> GGEMSWorld &;

  /*!
   * \brief Copies one complete Sphere into the World.
   * \param[in] sphere Complete Sphere, independent of the caller after copying.
   * \param[in] parent_volume_id Existing parent VolumeID, or zero for World.
   * The copied pose is relative to that parent. The root VolumeID is the
   * previous GetVolumeCount() + 1; descendants follow in preorder. A subtree
   * requires a configured World and complete atomic scene admission.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If Sphere is incomplete.
   * Also rejects an absent parent, physical depth above four, or exhausted
   * IDs. Priority targets must resolve unambiguously without cycles.
   */
  auto AddVolume(GGEMSSphere const &sphere, std::uint32_t parent_volume_id = 0U)
    -> GGEMSWorld &;

  /*!
   * \brief Copies one complete Tubs into the World.
   * \param[in] tubs Complete tube, independent of the caller after copying.
   * \param[in] parent_volume_id Existing parent VolumeID, or zero for World.
   * The copied pose is relative to that parent. The root VolumeID is the
   * previous GetVolumeCount() + 1; descendants follow in preorder. A subtree
   * requires a configured World and complete atomic scene admission.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If the tube is incomplete.
   * Also rejects an absent parent, physical depth above four, or exhausted
   * IDs. Priority targets must resolve unambiguously without cycles.
   */
  auto AddVolume(GGEMSTubs const &tubs, std::uint32_t parent_volume_id = 0U)
    -> GGEMSWorld &;

  /*!
   * \brief Copies one complete Ellipsoid into the World.
   * \param[in] ellipsoid Complete ellipsoid, copied into the World.
   * \param[in] parent_volume_id Existing parent VolumeID, or zero for World.
   * The copied pose is relative to that parent. The root VolumeID is the
   * previous GetVolumeCount() + 1; descendants follow in preorder. A subtree
   * requires a configured World and complete atomic scene admission.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If the ellipsoid is incomplete.
   * Also rejects an absent parent, physical depth above four, or exhausted
   * IDs. Priority targets must resolve unambiguously without cycles.
   */
  auto AddVolume(GGEMSEllipsoid const &ellipsoid,
                 std::uint32_t parent_volume_id = 0U) -> GGEMSWorld &;

  /*!
   * \brief Copies one complete Trd into the World.
   * \param[in] trd Complete solid, copied independently of the caller.
   * \param[in] parent_volume_id Existing parent VolumeID, or zero for World.
   * The copied pose is relative to that parent. The root VolumeID is the
   * previous GetVolumeCount() + 1; descendants follow in preorder. A subtree
   * requires a configured World and complete atomic scene admission.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If the solid is incomplete.
   * Also rejects an absent parent, physical depth above four, or exhausted
   * IDs. Priority targets must resolve unambiguously without cycles.
   */
  auto AddVolume(GGEMSTrd const &trd, std::uint32_t parent_volume_id = 0U)
    -> GGEMSWorld &;

  /*!
   * \brief Copies one complete planar Trap into the World.
   * \param[in] trap Complete solid, copied independently of the caller.
   * \param[in] parent_volume_id Existing parent VolumeID, or zero for World.
   * The copied pose is relative to that parent. The root VolumeID is the
   * previous GetVolumeCount() + 1; descendants follow in preorder. A subtree
   * requires a configured World and complete atomic scene admission.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If Trap admission fails.
   * Also rejects an absent parent, physical depth above four, or exhausted
   * IDs. Priority targets must resolve unambiguously without cycles.
   */
  auto AddVolume(GGEMSTrap const &trap, std::uint32_t parent_volume_id = 0U)
    -> GGEMSWorld &;

  /*!
   * \brief Copies one complete full-azimuth Cons into this World.
   * \param[in] cons Complete frustum, independent of the caller after copying.
   * \param[in] parent_volume_id Existing parent VolumeID, or zero for World.
   * The copied pose is relative to that parent. The root VolumeID is the
   * previous GetVolumeCount() + 1; descendants follow in preorder. A subtree
   * requires a configured World and complete atomic scene admission.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If Cons admission fails.
   * Also rejects an absent parent, physical depth above four, or exhausted
   * IDs. Priority targets must resolve unambiguously without cycles.
   */
  auto AddVolume(GGEMSCons const &cons, std::uint32_t parent_volume_id = 0U)
    -> GGEMSWorld &;

  /*!
   * \brief Copies one complete continuous-profile Polyhedra into this World.
   * \param[in] polyhedra Complete polygonal profile, copied into the World.
   * \param[in] parent_volume_id Existing parent VolumeID, or zero for World.
   * The copied pose is relative to that parent. The root VolumeID is the
   * previous GetVolumeCount() + 1; descendants follow in preorder. A subtree
   * requires a configured World and complete atomic scene admission.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If profile admission fails.
   * Also rejects an absent parent, physical depth above four, or exhausted
   * IDs. Priority targets must resolve unambiguously without cycles.
   */
  auto AddVolume(GGEMSPolyhedra const &polyhedra,
                 std::uint32_t parent_volume_id = 0U) -> GGEMSWorld &;

  /*!
   * \brief Captures one immutable voxelized import directly under World.
   * \param[in] volume Imported labels, shared immutable materials, and pose.
   * \return This World after appending one physical VolumeID.
   * \throws GGEMSRecoverable If World configuration or physical ID capacity
   * is invalid, or the posed outer box extends outside World. No occurrence
   * is published on failure.
   */
  auto AddVolume(GGEMSVoxelizedVolume const &volume) -> GGEMSWorld &;

  /*!
   * \brief Captures a homogeneous mesh as one direct World child.
   * \param[in] volume Imported geometry, material and pose to capture.
   * \return This World after successful physical admission.
   * \throws GGEMSRecoverable If configuration or mesh admission fails.
   */
  auto AddVolume(GGEMSMesh const &volume) -> GGEMSWorld &;

  /*!
   * \brief Captures a mesh through the ordinary physical attachment path.
   * \param[in] volume Imported geometry, material and pose.
   * \param[in] parent_volume_id Must be zero for a direct World child.
   * \return This World after successful physical admission.
   * \throws GGEMSRecoverable If configuration, parent or geometry is invalid.
   */
  auto AttachVolume(GGEMSMesh const &volume,
                    std::uint32_t parent_volume_id = 0U) -> GGEMSWorld &;

  /*!
   * \brief Captures a voxelized import through the ordinary attachment path.
   * \param[in] volume Imported value copied independently of later pose edits.
   * \param[in] parent_volume_id Must be zero; voxelized children are
   * unsupported.
   * \return This World after successful host attachment.
   * \throws GGEMSRecoverable If the parent is not World or admission fails.
   * \note Existing analytical admission remains active. The posed voxel outer
   * box must fit the closed World bounds. The host does not certify grid
   * overlaps. Competing grid owners need explicit or transitive priority.
   */
  auto AttachVolume(GGEMSVoxelizedVolume const &volume,
                    std::uint32_t parent_volume_id = 0U) -> GGEMSWorld &;

  /*!
   * \brief Attaches one live source pose and captures its static geometry.
   * \tparam Child An analytical, voxelized, or mesh source volume type.
   * \param[in] source Source whose pose remains editable between Runs.
   * \param[in] parent_volume_id Existing parent, or zero for World.
   * \return This World after successful admission.
   * \throws core::GGEMSRecoverable If the source is already attached or fails
   * geometry admission.
   */
  template <class Child>
  auto AttachLiveVolume(Child &source, std::uint32_t parent_volume_id = 0U)
    -> GGEMSWorld & {
    auto const root = volumes_.size();
    auto capture = source.CaptureForAttachment();
    auto live_source = capture.CapturePriority().source;

    if constexpr (std::is_base_of_v<GGEMSVolumeAuthoring, Child>) {
      AttachVolume(source, parent_volume_id);
      capture.ClearChildRecipes();
      std::get<Child>(std::get<Volume>(volumes_[root].volume)) =
        std::move(capture);
    } else {
      AttachImport({.volume = std::move(capture),
                    .parent_volume_id = parent_volume_id,
                    .priority = source.CapturePriority()});
    }
    volumes_[root].live_source = std::move(live_source);
    return *this;
  }

  /*!
   * \brief Atomically attaches a complete independently captured subtree.
   *
   * The World size and Material must already be configured. The complete
   * staged scene passes existing CPU admission before any occurrence changes.
   * Children were captured when authored; this call captures the root's final
   * pose. Later edits of any source value cannot change this World.
   * \tparam Child One of the eight analytical authoring types.
   * \param[in] volume Root value and its immutable child descriptions.
   * \param[in] parent_volume_id Existing physical parent, or zero for World.
   * \return This World for chained configuration.
   * \throws core::GGEMSRecoverable If configuration, depth, capacity, or
   * complete scene admission fails. The original World is retained.
   */
  template <class Child>
  auto AttachVolume(Child const &volume, std::uint32_t parent_volume_id = 0U)
    -> GGEMSWorld & {
    return AttachBatch(Volume{volume}, volume.CapturePriority(), 1U,
                       units::Length{0}, GGEMSRepeatAxis::X,
                       detail::GGEMSRepeatKind::Single, parent_volume_id);
  }

  /*!
   * \brief Atomically expands a mother-local linear subtree repeater.
   * \tparam Child One of the eight analytical authoring types.
   * \param[in] volume Captured root; its position is the arrangement center
   * and its orientation is retained by every copy.
   * \param[in] count Total positive number of copies.
   * \param[in] pitch Center-to-center length, positive when count exceeds one.
   * \param[in] axis Positive X, Y, or Z in the selected parent's local frame.
   * \param[in] parent_volume_id Existing physical parent, or zero for World.
   * \return This World for chained configuration.
   * \throws core::GGEMSRecoverable If inputs, placements, capacity, or staged
   * geometry admission fail. A configured World is required; no partial batch
   * is retained. Runtime Navigation uses ordinary physical occurrences.
   * \note Copy i is centered at p + (i - (count - 1)/2) * pitch along axis.
   * Fractional-picometer offsets use ordinary signed integer division.
   */
  template <class Child>
  auto LinearRepeater(Child const &volume, std::uint32_t count,
                      units::Length pitch, GGEMSRepeatAxis axis,
                      std::uint32_t parent_volume_id = 0U) -> GGEMSWorld & {
    return AttachBatch(Volume{volume}, volume.CapturePriority(), count, pitch,
                       axis, detail::GGEMSRepeatKind::Linear, parent_volume_id);
  }

  /*!
   * \brief Atomically attaches a centered Cartesian arrangement of subtrees.
   *
   * All roots are direct siblings under the selected parent, without added
   * Row or Plane volumes. X varies fastest, then Y, then Z; each root's
   * descendants follow that root before the next copy. Each axis applies the
   * same centering arithmetic as the scalar overload.
   * \tparam Child One of the eight analytical authoring types.
   * \param[in] volume Reference center, orientation and captured descendants.
   * \param[in] count Positive X/Y/Z copy counts; their product counts roots.
   * \param[in] pitch X/Y/Z center spacings in canonical pm. A singleton axis
   * ignores its spacing; every other axis requires positive spacing.
   * \param[in] parent_volume_id Existing physical parent, or zero for World.
   * \return This World for chained configuration.
   * \throws core::GGEMSRecoverable If inputs, depth, capacity or
   * complete scene admission fail; no partial batch is retained.
   */
  template <class Child>
  auto LinearRepeater(Child const &volume, std::array<std::uint32_t, 3> count,
                      std::array<units::Length, 3> pitch,
                      std::uint32_t parent_volume_id = 0U) -> GGEMSWorld & {
    return AttachBatch(Volume{volume}, volume.CapturePriority(), count, pitch,
                       parent_volume_id);
  }

  /*!
   * \brief Atomically expands a full-turn mother-local circular repeater.
   * \tparam Child One of the eight analytical authoring types.
   * \param[in] volume Reference pose and independently captured descendants.
   * \param[in] count Total positive number of copies, without a final
   * duplicate.
   * \param[in] axis Positive axis through the parent's local origin.
   * \param[in] parent_volume_id Existing physical parent, or zero for World.
   * \return This World for chained configuration.
   * \throws core::GGEMSRecoverable If inputs, zero-radius multi-copy placement,
   * depth, capacity, or staged admission fail. A configured World is required.
   * \note Position and orientation both rotate by 2*pi*i/count. Expansion is
   * host preparation. Each copy retains its captured declarations.
   */
  template <class Child>
  auto CircularRepeater(Child const &volume, std::uint32_t count,
                        GGEMSRepeatAxis axis,
                        std::uint32_t parent_volume_id = 0U) -> GGEMSWorld & {
    return AttachBatch(Volume{volume}, volume.CapturePriority(), count,
                       units::Length{0}, axis,
                       detail::GGEMSRepeatKind::Circular, parent_volume_id);
  }

  /*!
   * \brief Packs one occurrence pose and its immutable shape data.
   * \param[in] index Zero-based physical occurrence index.
   * \return Empty for an absent index or Sphere, pose bytes for simple solids,
   * or the pose followed by Polyhedra side normals and axial sections.
   * \throws GGEMSRecoverable If the occurrence is an imported volume.
   * \pre Validate() has succeeded since the last scene edit.
   */
  [[nodiscard]] auto BuildAnalyticAuxiliaryData(std::size_t index = 0U) const
    -> std::vector<std::byte>;

  /*!
   * \brief Packs one occurrence, or a None tag when index is absent.
   * \param[in] material_id Dense Material identity from the scene compiler.
   * \param[in] index Zero-based physical occurrence index.
   * \return Tagged scalar record with physical VolumeID index + 1 when present.
   * \throws GGEMSRecoverable If the occurrence is an imported volume.
   * \pre Validate() has succeeded since the last edit.
   */
  [[nodiscard]] auto BuildAnalyticVolumeRecord(std::uint32_t material_id,
                                               std::size_t index = 0U) const
    -> GGEMSAnalyticVolumeRecord;

  /*!
   * \brief Borrows one occurrence's Material, independent of shape.
   * \param[in] index Zero-based physical occurrence index.
   * \return Null when index is absent; otherwise a pointer valid until World
   * mutation.
   * \throws GGEMSRecoverable If the occurrence has voxel-local Materials.
   */
  [[nodiscard]] auto GetVolumeMaterial(std::size_t index = 0U) const
    -> core::materials::GGEMSMaterial const *;

  /*!
   * \brief Counts all owned physical occurrences at every hierarchy depth.
   * \return Number of expanded physical occurrences, excluding World; zero
   * before any volume is added. Valid occurrence indices are smaller than this
   * count, and their physical VolumeIDs are index + 1.
   */
  [[nodiscard]] auto GetVolumeCount() const noexcept -> std::size_t;

  /*!
   * \brief Reports whether this World requires hybrid owner resolution.
   * \return True when any priority has been admitted, even across a gap.
   */
  [[nodiscard]] auto HasPriorities() const noexcept -> bool {
    return !priorities_.empty();
  }

  /*!
   * \brief Queries declared, inherited and transitive physical precedence.
   *
   * This host relation is independent of current poses and active materials.
   * A shared parent or lower target alone confers no priority between peers.
   * \param[in] higher One-based physical ID of the proposed higher volume.
   * \param[in] lower One-based physical ID of the proposed lower volume.
   * \return True for an ordered pair, false for World or absent IDs.
   */
  [[nodiscard]] auto HasPriorityOver(std::uint32_t higher,
                                     std::uint32_t lower) const -> bool;

  /*!
   * \brief Returns the frozen hierarchy link of a physical occurrence.
   * \param[in] index Physical occurrence index below GetVolumeCount().
   * \return Parent VolumeID, or zero for a direct World child.
   */
  [[nodiscard]] auto GetParentVolumeId(std::size_t index) const noexcept
    -> std::uint32_t {
    return volumes_[index].parent_volume_id;
  }

  /*!
   * \brief Returns the host-only authored repeater instance of an occurrence.
   *
   * Only roots from one physical expansion of an authored repeater share an ID.
   * Nested repeaters have distinct IDs under each physical mother; ordinary
   * descendants do not inherit their mother's group. This provenance is not
   * packed into OpenCL records and does not change physical identity.
   * \param[in] index Physical occurrence index, smaller than GetVolumeCount().
   * \return Snapshot-local group ID, or zero for an ordinary attachment.
   */
  [[nodiscard]] auto GetRepeaterGroupId(std::size_t index) const noexcept
    -> std::uint32_t;

  /*!
   * \brief Returns the World-local authored repeater identity of an occurrence.
   *
   * Roots from the same captured recipe share an ID across repeated mothers
   * and subsequent attachments of that snapshot. Distinct authoring operations
   * remain distinct, including otherwise identical recipes. Copies of World
   * retain these IDs; new IDs follow deterministic first-encounter order.
   * Descendants do not inherit this host-only provenance, which is never packed
   * into OpenCL records.
   * \param[in] index Physical occurrence index, smaller than GetVolumeCount().
   * \return Authored recipe ID, or zero for an ordinary attachment.
   */
  [[nodiscard]] auto GetRepeaterRecipeId(std::size_t index) const noexcept
    -> std::uint32_t;

  /*!
   * \brief Identifies occurrences derived from one captured authoring recipe.
   *
   * Single and repeated recipes retain their identity across copied mothers.
   * Independent captures never merge, even when their names are identical.
   * The stored ID is the first physical root produced by that recipe in this
   * World; direct ordinary attachments each have their own ID. This metadata
   * never enters scientific device records.
   * \param[in] index Zero-based physical occurrence index.
   * \return Nonzero World-local authored group identity.
   */
  [[nodiscard]] auto GetAuthoredGroupId(std::size_t index) const noexcept
    -> std::uint32_t;

  /*!
   * \brief Borrows the exact captured placement recipe for presentation.
   *
   * Linear recipes retain canonical XYZ counts and pitches; their axis field
   * is not a record of scalar authoring syntax. Circular recipes retain their
   * rotation axis and total root count. No values are inferred from positions.
   * \param[in] index Zero-based physical occurrence index.
   * \return Immutable recipe owned by this World, or nullptr for a direct
   * ordinary leaf or voxel attachment without a captured placement recipe.
   * The borrowed pointer must not outlive this World's retained snapshot.
   */
  [[nodiscard]] auto GetAuthoredRecipe(std::size_t index) const noexcept
    -> detail::GGEMSVolumeRecipe const *;

  /*!
   * \brief Borrows the canonical authored shape and parent-local pose.
   * \param[in] index Physical occurrence index, smaller than GetVolumeCount().
   * \return Owned analytical value; World mutation or destruction
   * invalidates it.
   * \throws GGEMSRecoverable If the occurrence is an imported volume.
   */
  [[nodiscard]] auto GetVolume(std::size_t index) const -> Volume const &;

  /*!
   * \brief Borrows one captured voxelized import and its immutable payload.
   * \param[in] index Zero-based physical occurrence index.
   * \return Null for an analytical or absent occurrence; otherwise a pointer
   * valid until World mutation or destruction.
   */
  [[nodiscard]] auto GetVoxelizedVolume(std::size_t index) const noexcept
    -> GGEMSVoxelizedVolume const *;

  /*!
   * \brief Borrows the mesh captured at one physical occurrence.
   * \param[in] index Zero-based physical occurrence index.
   * \return Pointer valid until World mutation or destruction, or null for
   * another family or an absent index.
   */
  [[nodiscard]] auto GetMeshVolume(std::size_t index) const noexcept
    -> GGEMSMesh const *;

  /*!
   * \brief Composes the host local-to-World pose without FP32 packing.
   * \param[in] index Physical occurrence index, smaller than GetVolumeCount().
   * \return Global translation and rotation, including Sphere daughter frames.
   */
  [[nodiscard]] auto BuildVolumePose(std::size_t index) const noexcept -> Pose;

  /*!
   * \brief Copies the placements used to prepare a geometry upload.
   * \return Composed occurrence poses and mesh offsets in physical order.
   */
  [[nodiscard]] auto BuildPublishedGeometry() const -> PublishedGeometry;

  /*!
   * \brief Packs geometry references and parent/child/sibling physical links.
   * \return Insertion-ordered descriptors; empty for World-only.
   * \pre Validate() has succeeded since the last scene edit.
   */
  [[nodiscard]] auto BuildOccurrenceRecords() const
    -> std::vector<GGEMSAnalyticOccurrenceRecord>;

  /*!
   * \brief Packs analytical records with exact snapshot-local Materials.
   * \param[in] material_ids One dense Material identity per analytical
   * occurrence in insertion order; imported volumes are excluded.
   * \return Dense analytical records retaining global VolumeIDs, one None
   * record for World-only, or no records for an import-only scene.
   * \pre Validate() has succeeded since the last scene edit.
   * \throws GGEMSRecoverable If the analytical Material count is inconsistent.
   */
  [[nodiscard]] auto
  BuildAnalyticDeviceRecords(std::span<std::uint32_t const> material_ids) const
    -> std::vector<GGEMSAnalyticVolumeRecord>;

  /*!
   * \brief Packs all voxel grids and their compact material fields.
   * \param[in] palette_material_ids Dense scene identities in voxel occurrence
   * and local-palette order, resolved by the normal Materials authority.
   * \return Records, compact labels, and dense MaterialID palettes.
   * \throws GGEMSRecoverable If the palette count or device index domain is
   * inconsistent, or a cell is unresolved under the existing FP32 profile.
   */
  [[nodiscard]] auto BuildVoxelizedDeviceData(
    std::span<std::uint32_t const> palette_material_ids) const
    -> GGEMSVoxelizedSceneData;

  /*!
   * \brief Packs grid poses with their existing label and palette offsets.
   * \return Grid descriptors in voxel occurrence order.
   */
  [[nodiscard]] auto BuildVoxelizedVolumeRecords() const
    -> std::vector<GGEMSVoxelizedVolumeRecord>;

  /*!
   * \brief Packs poses, shared profiles, mesh assets and hybrid priority lists.
   * \param[in] mesh_material_ids Dense MaterialIDs in mesh occurrence order.
   * \return Descriptor-prefixed bytes for multiple or imported occurrences.
   * A single analytical shape uses its pose-then-profile format. World-only
   * scenes and single Spheres produce an empty buffer.
   * \pre Validate() has succeeded since the last scene edit.
   * \throws GGEMSRecoverable If the mesh Material count is inconsistent.
   */
  [[nodiscard]] auto BuildAnalyticAuxiliaryBuffer(
    std::span<std::uint32_t const> mesh_material_ids = {}) const
    -> std::vector<std::byte>;

  /*!
   * \brief Checks World configuration and physical hierarchy admission.
   *
   * Each daughter must fit within its mother's physical support, including
   * hollow walls. Detected sibling penetrations require comparable priorities.
   * Coincident surfaces and positive gaps are allowed. Exact simple checks
   * and bounded samples reject detected violations. Sampling is incomplete.
   * Users remain responsible for verifying the complete scene. All nominal
   * features must pass existing FP32 admission using the uploaded global pose.
   * Gaps within adjacent surface bands may behave as contact; admission does
   * not guarantee a distinct material interval for an unresolved gap.
   * Voxelized imports retain their constructor-validated payload and rigid
   * pose. Their outer boxes must fit the closed World bounds, and their cells
   * must remain resolved under the shared FP32 profile. The analytical pair
   * tests do not certify voxel or mesh intersections.
   *
   * \throws GGEMSRecoverable If World size or Material is absent, detected
   * containment or automatic feature/band admission fails, or a checked
   * unordered overlap or device count/offset limit is encountered.
   */
  auto Validate() const -> void;

  /*!
   * \brief Packs the owned Box into device records; empty for other shapes.
   *
   * Admission belongs to Validate(); this method only packs. Volume
   * identity is index + 1 after the World (identity 0). Every Box stores local
   * half extents in FP32 pm and uses the separate FP32 center and pose record.
   *
   * \param[in] material_ids Dense snapshot-local Material identity of each
   * Box, supplied by the scene compiler in GetBoxes(index) order.
   * \param[in] index Zero-based physical occurrence index.
   * \return One record for Box; empty for other shapes or World-only.
   * \pre Validate() has succeeded and the World has not been modified since.
   * \throws GGEMSRecoverable If material_ids does not have one entry per
   * selected Box or the occurrence is voxelized.
   */
  [[nodiscard]] auto
  BuildBoxRecords(std::span<std::uint32_t const> material_ids,
                  std::size_t index = 0U) const -> std::vector<GGEMSBoxRecord>;

  /*!
   * \brief Packs the composed global FP32 pose for every shape except Sphere.
   *
   * \param[in] index Zero-based physical occurrence index.
   * \return The composed local-to-global record, including identity; none for
   * Sphere or an absent index. The established Box record and upload argument
   * are reused.
   * \throws GGEMSRecoverable If the occurrence is an imported volume.
   * \pre Validate() has succeeded since the last scene edit.
   */
  [[nodiscard]] auto BuildBoxPoseRecord(std::size_t index = 0U) const
    -> std::optional<GGEMSBoxPoseRecord>;

  /*!
   * \brief Returns the distances from the origin to the World faces.
   *
   * \return Half extents in picometers along X, Y, and Z; zero before
   * SetSize().
   */
  [[nodiscard]] auto GetHalfExtentPM() const noexcept -> HalfExtent3PM;

  /*!
   * \brief Returns the World corner with the smallest coordinates.
   *
   * \return Position equal to the negated half extents; the origin before
   * SetSize().
   */
  [[nodiscard]] auto GetLowerCornerPM() const noexcept -> Position3PM;

  /*!
   * \brief Returns the World corner with the largest coordinates.
   *
   * \return Position equal to the half extents; the origin before SetSize().
   */
  [[nodiscard]] auto GetUpperCornerPM() const noexcept -> Position3PM;

  /*!
   * \brief Packs immutable geometry parameters for the device.
   *
   * \return FP32 half extents and surface half-band in pm; these geometric
   * fields are zero before SetSize(), denoting an unconfigured World.
   * Physical occurrence/family counts and depth accompany the box. The
   * crossing bound includes analytic crossings and Nx + Ny + Nz - 1 events
   * per voxel grid, plus the final World exit.
   * \pre Validate() has succeeded before a configured scene is uploaded.
   */
  [[nodiscard]] auto BuildRecord() const -> GGEMSWorldRecord;

  /*!
   * \brief Checks closed-box membership of a configured position.
   *
   * This is static host input validation for authored positions such as
   * source origins; it is not a per-particle Navigation query, which OpenCL
   * performs on the device.
   *
   * \param[in] position Global position in picometers.
   * \return True when every coordinate magnitude is at most its half extent;
   * only the origin before SetSize().
   */
  [[nodiscard]] auto Contains(Position3PM position) const noexcept -> bool;

  /*!
   * \brief Returns the World medium.
   *
   * \return A borrowed reference to the owned Material; it must not outlive
   * this World.
   * \throws GGEMSRecoverable If no Material has been set.
   */
  [[nodiscard]] auto GetMaterial() const
    -> core::materials::GGEMSMaterial const &;

  /*!
   * \brief Returns the owned Box view; empty for other shapes or World-only.
   *
   * \param[in] index Zero-based physical occurrence index.
   * \return A borrowed view, empty for an absent index; AddVolume() invalidates
   * it. Its position and rotation remain authored relative to its parent.
   */
  [[nodiscard]] auto GetBoxes(std::size_t index = 0U) const noexcept
    -> std::span<GGEMSBox const>;

private:
  /*! \brief Rejects structural edits after a Run initializes this World. */
  auto RequireEditableStructure() const -> void;

  /*! \brief Whether this World has been prepared by an initialized Run. */
  bool structure_frozen_{false};

  /*! \brief Owned presentation label; empty selects the generic World name. */
  std::string name_;

  /*! \brief Validated half extents in picometers; zero until SetSize(). */
  HalfExtent3PM half_extent_pm_{};

  /*! \brief Owned World medium, absent until SetMaterial(). */
  std::optional<core::materials::GGEMSMaterial> material_;

  /*!
   * \brief One owned local authoring value and its existing physical parent.
   */
  struct Occurrence {
    /*! \brief Captured analytical or imported volume with its own pose. */
    std::variant<Volume, GGEMSVoxelizedVolume, GGEMSMesh> volume;

    /*! \brief Existing physical parent VolumeID, or zero for World. */
    std::uint32_t parent_volume_id;

    /*! \brief Captured source for resolving subsequent priority targets. */
    detail::GGEMSVolumePriority priority;

    /*! \brief Unique target for declarations made after live attachment. */
    detail::GGEMSVolumePriority::Source live_source{nullptr};

    /*! \brief Host-only repeater instance ID, or zero for an ordinary root. */
    std::uint32_t repeater_group_id{0U};

    /*! \brief Host-only authored recipe ID, or zero for an ordinary root. */
    std::uint32_t repeater_recipe_id{0U};

    /*! \brief Host-only identity of the captured single or repeated recipe. */
    std::uint32_t authored_group_id{0U};

    /*! \brief Immutable acceleration shared by occurrences of one mesh. */
    std::shared_ptr<GGEMSMeshBVH const> mesh_bvh{nullptr};
  };

  /*! \brief Owned occurrences in stable insertion/identity order. */
  std::vector<Occurrence> volumes_;

  /*! \brief Sparse host adjacency for subtree entry and exit vertices. */
  std::vector<std::vector<std::size_t>> priorities_;

  /*! \brief Adds physical descent and ascent arcs for newly covered placements.
   */
  auto ExtendPriorityHierarchy() -> void;

  /*!
   * \brief Resolves new declarations before publishing a candidate.
   * \param[in] existing Original prefix retaining this World's source tokens.
   * \throws core::GGEMSRecoverable On missing, ambiguous or cyclic priority.
   */
  auto CompilePriorities(std::span<Occurrence const> existing) -> void;

  /*!
   * \brief Appends one placement with atomic priority admission.
   * \param[in] occurrence Imported volume or simple analytical leaf.
   * \param[in] validate_scene Check the whole scene for imported volumes.
   * \throws core::GGEMSRecoverable On invalid priority or failed admission.
   */
  auto AppendOccurrence(Occurrence occurrence, bool validate_scene) -> void;

  /*!
   * \brief Tests both directions for a detected sibling penetration.
   * \param[in] first Zero-based index of one sibling.
   * \param[in] second Zero-based index of the other sibling.
   * \return True if the pair has an unambiguous priority.
   */
  [[nodiscard]] auto OrderedPair(std::size_t first, std::size_t second) const
    -> bool;

  /*!
   * \brief Owns immutable recipe tokens in World-local ID order, starting at
   * one.
   *
   * Each authoring operation captures a fresh child snapshot; copies of an
   * existing recipe retain that same shared snapshot through copy-on-write
   * child lists. Ownership prevents address reuse across later attachments.
   */
  std::vector<std::shared_ptr<detail::GGEMSAuthoredVolume const>>
    repeater_recipes_;

  /*! \brief Retains a captured recipe and its first physical root identity. */
  struct AuthoredGroup {
    /*! \brief Exact placement whose child token preserves authored identity. */
    std::shared_ptr<detail::GGEMSVolumeRecipe const> recipe;

    /*! \brief First root VolumeID assigned when this recipe was expanded. */
    std::uint32_t first_root_id;
  };

  /*! \brief Stable host provenance for single and repeated captured recipes. */
  std::vector<AuthoredGroup> authored_groups_;

  /*!
   * \brief Validates and appends one occurrence without modifying existing
   * ones.
   * \param[in] volume Complete local authoring value transferred into World.
   * \param[in] priority Source and declarations at capture.
   * \param[in] parent_volume_id Existing parent identity, or zero for World.
   * \return This World for chained configuration.
   * \throws GGEMSRecoverable If shape admission, parent, depth or IDs are
   * invalid.
   */
  auto AddOccurrence(Volume volume, detail::GGEMSVolumePriority priority,
                     std::uint32_t parent_volume_id) -> GGEMSWorld &;

  /*!
   * \brief Plans and admits an entire finite subtree batch before committing
   * it.
   * \param[in] volume Captured local root with immutable child descriptions.
   * \param[in] priority Source and declarations at capture.
   * \param[in] count Number of repeated roots.
   * \param[in] pitch Linear center spacing in canonical pm; ignored for
   * circular.
   * \param[in] axis Positive parent-local repeat axis.
   * \param[in] kind Ordinary attachment, linear repetition, or circular
   * repetition.
   * \param[in] parent_volume_id Existing physical parent identity.
   * \return This World after successful atomic attachment.
   * \throws core::GGEMSRecoverable If preparation or complete admission fails.
   */
  auto AttachBatch(Volume volume, detail::GGEMSVolumePriority priority,
                   std::uint32_t count, units::Length pitch,
                   GGEMSRepeatAxis axis, detail::GGEMSRepeatKind kind,
                   std::uint32_t parent_volume_id) -> GGEMSWorld &;

  /*!
   * \brief Captures a Cartesian recipe for atomic World attachment.
   * \param[in] volume Local reference center, orientation and descendants.
   * \param[in] priority Source and declarations at capture.
   * \param[in] count Positive X/Y/Z root counts.
   * \param[in] pitch Canonical X/Y/Z center spacings.
   * \param[in] parent_volume_id Existing physical parent identity.
   * \return This World after successful atomic attachment.
   * \throws core::GGEMSRecoverable If recipe or complete admission fails.
   */
  auto AttachBatch(Volume volume, detail::GGEMSVolumePriority priority,
                   std::array<std::uint32_t, 3> count,
                   std::array<units::Length, 3> pitch,
                   std::uint32_t parent_volume_id) -> GGEMSWorld &;

  /*!
   * \brief Plans, expands and admits one complete recipe before publication.
   * \param[in] recipe Immutable captured placement and subtree description.
   * \param[in] parent_volume_id Existing physical parent identity.
   * \return This World after successful atomic attachment.
   * \throws core::GGEMSRecoverable If World, recipe, depth, capacity or
   * complete geometry admission fails.
   */
  auto AttachRecipe(detail::GGEMSVolumeRecipe const &recipe,
                    std::uint32_t parent_volume_id) -> GGEMSWorld &;

  /*!
   * \brief Checks expanded device byte and crossing bounds before allocation.
   * \param[in] parent_volume_id Parent receiving the new root siblings.
   * \param[in] recipe Admitted finite recipe appended to existing occurrences.
   * \param[in] total Checked combined physical occurrence count.
   * \throws core::GGEMSRecoverable If device offsets or crossing bounds exceed
   * their existing 32-bit domains.
   */
  auto ValidateBatchCapacity(std::uint32_t parent_volume_id,
                             detail::GGEMSVolumeRecipe const &recipe,
                             std::size_t total) const -> void;

  /*!
   * \brief Counts the parent chain from an occurrence to World.
   * \param[in] volume_id Existing physical VolumeID, or zero for World.
   * \return Zero for World; one through four for an admitted occurrence.
   * \pre volume_id is no larger than GetVolumeCount().
   */
  [[nodiscard]] auto GetOccurrenceDepth(std::uint32_t volume_id) const noexcept
    -> std::uint32_t;

  /*!
   * \brief Composes canonical local poses and packs one global FP32 pose.
   * \param[in] index Existing zero-based occurrence index.
   * \return Global center and local-to-global axes, with Sphere's inherited
   * frame and the same pose convention for voxelized grids.
   * \pre index is smaller than GetVolumeCount().
   * \note The complete chain uses FP64 working arithmetic; only the final pose
   * is converted to FP32. Authored integer positions are never rewritten.
   */
  [[nodiscard]] auto BuildOccurrencePose(std::size_t index) const
    -> GGEMSBoxPoseRecord;

  /*!
   * \brief Applies feature-band and exact simple World containment checks.
   * \param[in] index Zero-based index of the owned occurrence to validate.
   * \param[in] pose Already composed global occurrence pose.
   * \param[in] world_spacing Upward FP32 spacing at the World extent in pm.
   * \return The admitted automatic surface half-band in pm.
   * \pre World size is configured and index is smaller than GetVolumeCount().
   * \throws GGEMSRecoverable If containment or automatic band admission fails.
   */
  [[nodiscard]] auto ValidateVolume(std::size_t index,
                                    GGEMSBoxPoseRecord const &pose,
                                    float world_spacing) const -> float;

  /*!
   * \brief Checks exact nominal penetration for simple World siblings.
   * \param[in] first Zero-based index of the first physical occurrence.
   * \param[in] second Zero-based index of the second physical occurrence.
   * \pre Both indices are distinct and each occurrence passed ValidateVolume().
   * \throws GGEMSRecoverable On unordered identity-axis Box or coaxial
   * Sphere penetration.
   */
  auto ValidateSimplePair(std::size_t first, std::size_t second) const -> void;

  /*!
   * \brief Rejects detected containment and sibling overlap violations.
   * \throws GGEMSRecoverable If exact checks or bounded samples find a defect.
   * \note This initialization diagnostic cannot certify arbitrary geometry.
   */
  auto ValidateHierarchy() const -> void;

  /*! \brief Shared plan for occurrence, pose, asset, profile and BVH bytes. */
  struct AuxiliaryLayout {
    /*! \brief One record and pose reference per occurrence. */
    std::vector<GGEMSAnalyticOccurrenceRecord> occurrences;

    /*! \brief Absolute profile byte offset, zero for non-Polyhedra shapes. */
    std::vector<std::uint32_t> profile_offsets;

    /*! \brief First occurrence providing each distinct profile. */
    std::vector<std::size_t> profile_sources;

    /*!
     * \brief First occurrence and byte offset per static or independently posed
     * asset. Keys identify World-owned meshes or their shared immutable
     * imports.
     */
    std::unordered_map<void const *, std::pair<std::size_t, std::size_t>>
      mesh_assets;

    /*! \brief Reuses posed mesh data from bound preparation during packing. */
    struct MeshPlacement {
      /*! \brief Local vertices in pm, empty without component motion. */
      std::vector<std::array<float, 3>> translated;

      /*! \brief Physical surface half-band before acceleration padding. */
      float tolerance_pm{};
    };

    /*! \brief Prepared mesh placements in family order. */
    std::vector<MeshPlacement> mesh_placements;

    /*! \brief One placement reference per occurrence in a hybrid scene. */
    std::vector<GGEMSPriorityRecord> priority_records;

    /*! \brief Shared target lists appended after all fixed geometry assets. */
    std::vector<std::uint32_t> priority_targets;

    /*! \brief Total auxiliary allocation size in bytes. */
    std::size_t byte_count{0};
  };

  /*!
   * \brief Admits a captured import as a direct World child.
   * \param[in] occurrence Imported value and requested physical parent.
   * \return This World after the scene passes admission.
   * \throws core::GGEMSRecoverable If configuration, allocation limits or
   * physical admission prevent attachment.
   */
  auto AttachImport(Occurrence occurrence) -> GGEMSWorld &;

  /*!
   * \brief Validates one voxelized outer box and its FP32 cell scale.
   * \param[in] index Existing voxelized physical occurrence index.
   * \throws GGEMSRecoverable If containment or cell representability fails.
   */
  auto ValidateVoxelizedVolume(std::size_t index) const -> void;

  /*!
   * \brief Packs one posed grid using the shared automatic surface band.
   * \param[in] index Existing voxelized physical occurrence index.
   * \param[in] label_offset Element offset in the compact label field.
   * \param[in] palette_offset Element offset in the scene MaterialID palettes.
   * \param[out] bounds Optional occurrence receiving padded global grid bounds.
   * \return Scalar grid record retaining its global physical VolumeID.
   * \throws GGEMSRecoverable If a dimension exceeds its device domain or a
   * cell is unresolved under the existing FP32 profile.
   */
  [[nodiscard]] auto BuildVoxelizedVolumeRecord(
    std::size_t index, std::uint64_t label_offset, std::uint32_t palette_offset,
    GGEMSAnalyticOccurrenceRecord *bounds = nullptr) const
    -> GGEMSVoxelizedVolumeRecord;

  /*!
   * \brief Plans auxiliary offsets and sibling trees before packing payloads.
   * \param[in] prepare_bounds Prepare posed support for descriptor output.
   * \return Checked layout with poses, shared assets and sibling BVH roots.
   * \throws GGEMSRecoverable If a byte offset exceeds the 32-bit device domain.
   */
  [[nodiscard]] auto BuildAuxiliaryLayout(bool prepare_bounds) const
    -> AuxiliaryLayout;

  /*!
   * \brief Appends shared analytical profile placements after occurrence poses.
   * \param[in,out] layout Existing global occurrence references and byte count.
   */
  auto AppendPolyhedraProfiles(AuxiliaryLayout &layout) const -> void;

  /*!
   * \brief Compiles the admitted graph into shared target lists.
   * \param[in,out] layout Planned physical records and packed byte count.
   * \param[in] prepare_bounds Prune disjoint placements for publication.
   * \throws core::GGEMSRecoverable If packed offsets exceed the device domain.
   */
  auto AppendPriorityProfiles(AuxiliaryLayout &layout,
                              bool prepare_bounds) const -> void;

  /*!
   * \brief Counts a conservative straight-ray boundary-event bound.
   * \return One World exit plus the crossing bounds of all occurrences.
   * Validate() rejects a bound that cannot fit the uint32 device field before
   * any scene upload.
   */
  [[nodiscard]] auto CountBoundaryEvents() const noexcept -> std::uint64_t;

  /*!
   * \brief Packs one occurrence using its already prepared pose and half-band.
   * \param[in] material_id Dense snapshot-local Material identity.
   * \param[in] index Existing zero-based physical occurrence index.
   * \param[in] pose Composed global occurrence pose.
   * \param[in] tolerance Automatic surface half-band in pm.
   * \return Tagged scalar shape record with the unchanged device layout.
   */
  [[nodiscard]] auto BuildAnalyticVolumeRecord(std::uint32_t material_id,
                                               std::size_t index,
                                               GGEMSBoxPoseRecord const &pose,
                                               float tolerance) const
    -> GGEMSAnalyticVolumeRecord;
};

} // namespace ggems::geometry
