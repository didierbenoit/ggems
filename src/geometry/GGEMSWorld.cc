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
 * \brief Validates the authored World scene and compiles its device records.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <array>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <limits>
#include <memory>
#include <optional>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <type_traits>
#include <unordered_set>
#include <unordered_map>
#include <map>
#include <string>

#include "GGEMS/geometry/GGEMSSphere.hh"
#include "GGEMS/geometry/GGEMSTubs.hh"
#include "GGEMS/geometry/GGEMSCons.hh"
#include "GGEMS/geometry/GGEMSPolyhedra.hh"
#include "GGEMS/geometry/detail/GGEMSPolyhedraGeometry.hh"
#include "GGEMS/geometry/detail/GGEMSConsGeometry.hh"
#include "GGEMS/geometry/GGEMSEllipsoid.hh"
#include "GGEMS/geometry/GGEMSTrd.hh"
#include "GGEMS/geometry/GGEMSTrap.hh"
#include "GGEMS/geometry/GGEMSRotation3D.hh"
#include "GGEMS/geometry/GGEMSVolumeAuthoring.hh"
#include "GGEMS/geometry/GGEMSRigidPose.hh"
#include "GGEMS/geometry/GGEMSVoxelizedVolume.hh"
#include "GGEMS/geometry/GGEMSVoxelizedVolumeRecord.hh"
#include "GGEMS/geometry/detail/GGEMSVolumeRecipe.hh"
#include "GGEMS/geometry/GGEMSAnalyticVolumeRecord.hh"
#include "GGEMS/geometry/GGEMSAnalyticOccurrenceRecord.hh"
#include "GGEMS/geometry/GGEMSPolyhedraRecord.hh"
#include "GGEMS/geometry/GGEMSMesh.hh"
#include "GGEMS/geometry/GGEMSMeshBVH.hh"
#include "GGEMS/geometry/GGEMSMeshOccurrenceRecord.hh"
#include "GGEMS/GGEMSException.hh"
#include "GGEMS/geometry/GGEMSBox.hh"
#include "GGEMS/geometry/GGEMSBoxRecord.hh"
#include "GGEMS/geometry/GGEMSWorld.hh"
#include "GGEMS/geometry/detail/GGEMSOverlap.hh"
#include "GGEMS/geometry/GGEMSGeometryTypes.hh"
#include "GGEMS/geometry/detail/GGEMSPlanarGeometry.hh"
#include "GGEMS/geometry/GGEMSWorldRecord.hh"
#include "GGEMS/geometry/GGEMSBoxPoseRecord.hh"
#include "GGEMS/geometry/detail/GGEMSGeometrySize.hh"
#include "GGEMS/materials/GGEMSMaterial.hh"
#include "GGEMS/units/GGEMSLengthUnits.hh"
#include "GGEMS/units/GGEMSAngularUnits.hh"
#include "GGEMS/units/GGEMSUnitConversion.hh"

namespace {

using ggems::geometry::CoordinatePM;
using ggems::geometry::DistancePM;

/*!
 * \brief Compares immutable polygon coefficients used for shared packing.
 * \param[in] left First polygon definition.
 * \param[in] right Second polygon definition.
 * \return True when the existing side/section packing can be shared.
 */
auto SamePolyhedraProfile(ggems::geometry::GGEMSPolyhedra const &left,
                          ggems::geometry::GGEMSPolyhedra const &right)
  -> bool {
  return left.GetSideCount() == right.GetSideCount() &&
         left.GetStartAngle().value == right.GetStartAngle().value &&
         std::ranges::equal(
           left.GetZProfilePM(), right.GetZProfilePM(),
           [](auto const &left_section, auto const &right_section) -> bool {
             return left_section.z_pm == right_section.z_pm &&
                    left_section.inner_radius_pm ==
                      right_section.inner_radius_pm &&
                    left_section.outer_radius_pm ==
                      right_section.outer_radius_pm;
           });
}

/*!
 * \brief Returns the existing conservative crossing bound of one solid.
 * \tparam Shape One of the eight analytical solid types.
 * \param[in] shape Complete solid definition.
 * \return Maximum material crossings of a straight ray through the solid.
 */
template <class Shape>
auto ShapeBoundaryEvents(Shape const &shape) -> std::uint64_t {
  using namespace ggems::geometry;

  if constexpr (std::is_same_v<Shape, GGEMSPolyhedra>) {
    return 4ULL * static_cast<std::uint64_t>(shape.GetZProfilePM().size() - 1U);
  } else if constexpr (std::is_same_v<Shape, GGEMSCons>) {
    return 4ULL;
  } else if constexpr (std::is_same_v<Shape, GGEMSTubs>) {
    return shape.GetInnerRadiusPM() > 0ULL ? 4ULL : 2ULL;
  } else {
    return 2ULL;
  }
}

/*!
 * \brief Prepares one canonical parent-local repeater placement on the host.
 * \param[in] recipe Captured immutable subtree and admitted placement inputs.
 * \param[in] index Zero-based copy index, smaller than recipe.count.
 * \return A value with translated or rigidly rotated reference pose.
 * \throws ggems::core::GGEMSRecoverable If a generated position is not
 * representable in canonical signed picometers or its rotation is invalid.
 */
auto PlaceRecipeVolume(ggems::geometry::detail::GGEMSVolumeRecipe const &recipe,
                       std::uint32_t index)
  -> ggems::geometry::detail::GGEMSAuthoredVolume::Volume {
  using namespace ggems::geometry;
  auto placed = recipe.child->volume;

  if (recipe.kind != detail::GGEMSRepeatKind::Linear && index == 0U) {
    return placed;
  }

  std::visit(
    [&](auto &shape) -> void {
      auto const position = shape.GetPositionPM();

      if (recipe.kind == detail::GGEMSRepeatKind::Linear) {
        shape.SetPosition(detail::LinearPosition(position, index, recipe));
        return;
      }

      auto const angle = ggems::units::MakeRadians(
        2.0L * std::numbers::pi_v<long double> * index / recipe.count);
      ggems::units::Angle const zero{0};

      auto const turn =
        BuildRotationXYZ(recipe.axis == GGEMSRepeatAxis::X ? angle : zero,
                         recipe.axis == GGEMSRepeatAxis::Y ? angle : zero,
                         recipe.axis == GGEMSRepeatAxis::Z ? angle : zero);

      auto const rotate =
        [&turn](
          detail::NormalizedVector3D vector) -> detail::NormalizedVector3D {
        return {
          .x = (turn.axis_x.x * vector.x) + (turn.axis_y.x * vector.y) +
               (turn.axis_z.x * vector.z),
          .y = (turn.axis_x.y * vector.x) + (turn.axis_y.y * vector.y) +
               (turn.axis_z.y * vector.z),
          .z = (turn.axis_x.z * vector.x) + (turn.axis_y.z * vector.y) +
               (turn.axis_z.z * vector.z),
        };
      };

      auto const center = rotate({
        .x = static_cast<double>(position.x),
        .y = static_cast<double>(position.y),
        .z = static_cast<double>(position.z),
      });

      auto const coordinate = [](double value) -> CoordinatePM {
        auto const converted =
          ggems::units::MakeQuantity<ggems::units::PositionCoordinate>(value,
                                                                       "pm");
        if (!converted) {
          throw ggems::core::GGEMSRecoverable(
            "Circular repeater position exceeds the signed picometer domain.");
        }

        return converted->value;
      };

      auto const &reference = shape.GetRotation();

      GGEMSRotation3D const rotation{
        .axis_x = rotate(reference.axis_x),
        .axis_y = rotate(reference.axis_y),
        .axis_z = rotate(reference.axis_z),
      };

      shape.SetPosition(MakePositionPM(
        recipe.axis == GGEMSRepeatAxis::X ? position.x : coordinate(center.x),
        recipe.axis == GGEMSRepeatAxis::Y ? position.y : coordinate(center.y),
        recipe.axis == GGEMSRepeatAxis::Z ? position.z : coordinate(center.z)));
      shape.SetRotation(rotation);
    },
    placed);

  return placed;
}

/*! \brief Stores posed support for admission and occurrence bounds. */
struct SurfaceScale {
  /*! \brief Absolute posed surface envelope along World X/Y/Z, in pm. */
  std::array<double, 3U> envelope_pm{};

  /*! \brief Signed support before surface and arithmetic padding. */
  std::array<double, 3U> minimum_pm{};

  /*! \brief Opposite signed corner, in the same global frame. */
  std::array<double, 3U> maximum_pm{};

  /*! \brief Upper bound on XYZ amplification of independent plane errors. */
  std::array<double, 3U> plane_projection{};

  /*! \brief World-axis envelope expansion per unit local surface half-band. */
  std::array<double, 3U> band_projection{1.0, 1.0, 1.0};

  /*! \brief Smallest required interior, bore, or wall half-width in pm. */
  double minimum_half_extent_pm{0.0};

  /*! \brief Largest local coordinate scale used for FP32 spacing, in pm. */
  float local_scale_pm{0.0F};
};

/*!
 * \brief Returns the upward binary32 spacing at a nonnegative scene scale.
 * \param[in] magnitude Represented coordinate or extent magnitude in pm.
 * \return Spacing in pm; zero for an unconfigured zero scale.
 */
[[nodiscard]] auto SpacingPM(float magnitude) noexcept -> float {
  return magnitude == 0.0F
           ? 0.0F
           : std::nextafter(magnitude, std::numeric_limits<float>::infinity()) -
               magnitude;
}

/*!
 * \brief Returns the largest represented World coordinate spacing in pm.
 * \param[in] half World half extents in canonical pm.
 * \return Binary32 spacing at the largest uploaded half extent.
 */
[[nodiscard]] auto WorldSpacingPM(ggems::geometry::HalfExtent3PM half) noexcept
  -> float {
  return SpacingPM(static_cast<float>(std::max({half.x, half.y, half.z})));
}

/*!
 * \brief Bounds a Box using its actual uploaded center, dimensions and axes.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] box Complete authored Box.
 * \return Global surface envelope and local feature scale in pm.
 */
[[nodiscard]] auto
BuildSurfaceScale(ggems::geometry::GGEMSBox const &box,
                  ggems::geometry::GGEMSBoxPoseRecord const &pose) noexcept
  -> SurfaceScale {
  auto const half = box.GetHalfExtentPM();

  std::array<double, 3U> const extent{
    static_cast<float>(half.x),
    static_cast<float>(half.y),
    static_cast<float>(half.z),
  };

  std::array<double, 3U> const position{
    pose.center_x_pm,
    pose.center_y_pm,
    pose.center_z_pm,
  };

  std::array const rows{
    std::array{
      pose.axis_x_x,
      pose.axis_y_x,
      pose.axis_z_x,
    },
    std::array{
      pose.axis_x_y,
      pose.axis_y_y,
      pose.axis_z_y,
    },
    std::array{
      pose.axis_x_z,
      pose.axis_y_z,
      pose.axis_z_z,
    },
  };

  SurfaceScale scale{
    .minimum_half_extent_pm = std::min({extent[0], extent[1], extent[2]}),
    .local_scale_pm =
      static_cast<float>(std::max({extent[0], extent[1], extent[2]})),
  };

  for (std::size_t axis = 0U; axis < 3U; ++axis) {
    scale.envelope_pm[axis] = std::abs(position[axis]);
    scale.band_projection[axis] = 0.0;

    for (std::size_t column = 0U; column < 3U; ++column) {
      scale.envelope_pm[axis] += std::abs(rows[axis][column]) * extent[column];
      scale.band_projection[axis] += std::abs(rows[axis][column]);
    }

    auto const radius = scale.envelope_pm[axis] - std::abs(position[axis]);
    scale.minimum_pm[axis] = position[axis] - radius;
    scale.maximum_pm[axis] = position[axis] + radius;
  }

  return scale;
}

/*!
 * \brief Bounds a Sphere using its actual uploaded center and radius.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] sphere Complete authored Sphere.
 * \return Global surface envelope and local radius in pm.
 */
[[nodiscard]] auto
BuildSurfaceScale(ggems::geometry::GGEMSSphere const &sphere,
                  ggems::geometry::GGEMSBoxPoseRecord const &pose) noexcept
  -> SurfaceScale {
  auto const radius = static_cast<float>(sphere.GetRadiusPM());

  return {
    .envelope_pm =
      {
        std::abs(static_cast<double>(pose.center_x_pm)) + radius,
        std::abs(static_cast<double>(pose.center_y_pm)) + radius,
        std::abs(static_cast<double>(pose.center_z_pm)) + radius,
      },
    .minimum_pm =
      {
        static_cast<double>(pose.center_x_pm) - radius,
        static_cast<double>(pose.center_y_pm) - radius,
        static_cast<double>(pose.center_z_pm) - radius,
      },
    .maximum_pm =
      {
        static_cast<double>(pose.center_x_pm) + radius,
        static_cast<double>(pose.center_y_pm) + radius,
        static_cast<double>(pose.center_z_pm) + radius,
      },
    .minimum_half_extent_pm = radius,
    .local_scale_pm = radius,
  };
}

/*!
 * \brief Bounds a posed cylinder or ellipsoid from uploaded dimensions.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] extent Uploaded local enclosing radii/half-length or semi-axes in
 * pm.
 * \param[in] cylinder True for a cylindrical bound; false for an ellipsoid.
 * \return Surface envelope and projected band expansion for host admission.
 */
[[nodiscard]] auto
BuildCurvedSurfaceScale(ggems::geometry::GGEMSBoxPoseRecord const &pose,
                        std::array<double, 3U> extent, bool cylinder) noexcept
  -> SurfaceScale {
  std::array<double, 3U> const position{
    pose.center_x_pm,
    pose.center_y_pm,
    pose.center_z_pm,
  };

  std::array const rows{
    std::array{
      pose.axis_x_x,
      pose.axis_y_x,
      pose.axis_z_x,
    },
    std::array{
      pose.axis_x_y,
      pose.axis_y_y,
      pose.axis_z_y,
    },
    std::array{
      pose.axis_x_z,
      pose.axis_y_z,
      pose.axis_z_z,
    },
  };

  SurfaceScale scale{
    .minimum_half_extent_pm = std::min({extent[0], extent[1], extent[2]}),
    .local_scale_pm =
      static_cast<float>(std::max({extent[0], extent[1], extent[2]})),
  };

  for (std::size_t axis = 0U; axis < 3U; ++axis) {
    auto const x = static_cast<double>(rows[axis][0]);
    auto const y = static_cast<double>(rows[axis][1]);
    auto const z = static_cast<double>(rows[axis][2]);
    auto const radius =
      cylinder
        ? (extent[0] * std::sqrt((x * x) + (y * y))) + (extent[2] * std::abs(z))
        : std::sqrt(((x * extent[0]) * (x * extent[0])) +
                    ((y * extent[1]) * (y * extent[1])) +
                    ((z * extent[2]) * (z * extent[2])));
    scale.envelope_pm[axis] = std::abs(position[axis]) + radius;
    scale.minimum_pm[axis] = position[axis] - radius;
    scale.maximum_pm[axis] = position[axis] + radius;
    scale.band_projection[axis] = cylinder
                                    ? std::sqrt((x * x) + (y * y)) + std::abs(z)
                                    : std::abs(x) + std::abs(y) + std::abs(z);
  }

  return scale;
}

/*!
 * \brief Bounds a Tubs and its bore/material feature widths after FP32 packing.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] tubs Complete authored tube.
 * \return Global surface envelope and narrowest resolvable half-width.
 */
[[nodiscard]] auto
BuildSurfaceScale(ggems::geometry::GGEMSTubs const &tubs,
                  ggems::geometry::GGEMSBoxPoseRecord const &pose) noexcept
  -> SurfaceScale {
  auto const outer = static_cast<float>(tubs.GetOuterRadiusPM());
  auto const inner = static_cast<float>(tubs.GetInnerRadiusPM());
  auto scale = BuildCurvedSurfaceScale(
    pose, {outer, outer, static_cast<float>(tubs.GetHalfLengthPM())}, true);

  if (inner > 0.0F) {
    scale.minimum_half_extent_pm = std::min({
      scale.minimum_half_extent_pm,
      static_cast<double>(inner),
      (static_cast<double>(outer) - inner) * 0.5,
    });
  }

  return scale;
}

/*!
 * \brief Bounds a frustum and its nonzero normal feature widths.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] cons Complete authored solid or hollow frustum.
 * \return Posed envelope, band projection, and required feature half-width.
 */
[[nodiscard]] auto
BuildSurfaceScale(ggems::geometry::GGEMSCons const &cons,
                  ggems::geometry::GGEMSBoxPoseRecord const &pose) noexcept
  -> SurfaceScale {
  auto const record = ggems::geometry::detail::BuildConsRecord(cons);
  auto const outer = static_cast<float>(std::max(
    cons.GetNegativeZOuterRadiusPM(), cons.GetPositiveZOuterRadiusPM()));
  auto scale =
    BuildCurvedSurfaceScale(pose, {outer, outer, record.half_length_pm}, true);
  scale.minimum_half_extent_pm = std::min(
    scale.minimum_half_extent_pm,
    static_cast<double>(record.outer_radius_pm / record.outer_normal_scale));
  // A true tip has no finite-width feature at the cap. Its surface band is
  // resolved directionally; every nonzero end feature must remain separated.
  for (auto const radii : {
         std::array{
           cons.GetNegativeZInnerRadiusPM(),
           cons.GetNegativeZOuterRadiusPM(),
         },
         std::array{
           cons.GetPositiveZInnerRadiusPM(),
           cons.GetPositiveZOuterRadiusPM(),
         },
       }) {

    auto const inner = static_cast<float>(radii[0]);
    auto const radius = static_cast<float>(radii[1]);

    if (radius > 0.0F) {
      scale.minimum_half_extent_pm =
        std::min(scale.minimum_half_extent_pm,
                 static_cast<double>(radius / record.outer_normal_scale));
    }

    if (inner > 0.0F) {
      scale.minimum_half_extent_pm = std::min({
        scale.minimum_half_extent_pm,
        static_cast<double>(inner / record.inner_normal_scale),
        static_cast<double>((radius - inner) / (record.outer_normal_scale +
                                                record.inner_normal_scale)),
      });
    }
  }

  for (auto &projection : scale.band_projection) {
    projection *= record.outer_normal_scale + std::abs(record.outer_slope);
  }

  return scale;
}

/*!
 * \brief Bounds a continuous polygonal profile and its required features.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] solid Complete profile with noncollapsed FP32 sections.
 * \return Posed envelope and section, side, bore, and wall feature margins.
 */
[[nodiscard]] auto
BuildSurfaceScale(ggems::geometry::GGEMSPolyhedra const &solid,
                  ggems::geometry::GGEMSBoxPoseRecord const &pose) noexcept
  -> SurfaceScale {
  auto const profile = solid.GetZProfilePM();
  auto const cosine = std::cos(std::numbers::pi / solid.GetSideCount());

  double outer = 0.0;
  double axial = 0.0;

  for (auto const &plane : profile) {
    outer = std::max(
      outer,
      static_cast<double>(static_cast<float>(plane.outer_radius_pm)) / cosine);
    axial = std::max(
      axial, std::abs(static_cast<double>(static_cast<float>(plane.z_pm))));
  }

  auto scale = BuildCurvedSurfaceScale(pose, {outer, outer, axial}, true);
  double expansion = 1.0;

  for (std::size_t index = 0; index + 1U < profile.size(); ++index) {
    auto const section = ggems::geometry::detail::BuildPolyhedraSection(
      profile[index], profile[index + 1U]);

    scale.minimum_half_extent_pm = std::min(
      scale.minimum_half_extent_pm,
      0.5 * (static_cast<double>(section.z_upper_pm) - section.z_lower_pm));

    for (auto const endpoint : {index, index + 1U}) {
      auto const radius = static_cast<float>(profile[endpoint].outer_radius_pm);
      auto const inner = static_cast<float>(profile[endpoint].inner_radius_pm);
      scale.minimum_half_extent_pm = std::min({
        scale.minimum_half_extent_pm,
        static_cast<double>(radius / section.outer_normal_length),
        static_cast<double>((radius - inner) / (section.outer_normal_length +
                                                section.inner_normal_length)),
        radius * std::tan(std::numbers::pi / solid.GetSideCount()),
      });

      if (inner > 0.0F) {
        scale.minimum_half_extent_pm =
          std::min(scale.minimum_half_extent_pm,
                   static_cast<double>(inner / section.inner_normal_length));
      }
    }

    expansion = std::max(
      expansion,
      (section.outer_normal_length + std::abs(section.outer_slope)) / cosine);
  }

  for (auto &projection : scale.band_projection) {
    projection *= expansion;
  }

  return scale;
}

/*!
 * \brief Bounds an Ellipsoid using its uploaded semi-axes and rigid pose.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] ellipsoid Complete authored ellipsoid.
 * \return Global surface envelope and smallest semi-axis in pm.
 */
[[nodiscard]] auto
BuildSurfaceScale(ggems::geometry::GGEMSEllipsoid const &ellipsoid,
                  ggems::geometry::GGEMSBoxPoseRecord const &pose) noexcept
  -> SurfaceScale {
  auto const axes = ellipsoid.GetSemiAxesPM();
  return BuildCurvedSurfaceScale(pose,
                                 {
                                   static_cast<float>(axes.x),
                                   static_cast<float>(axes.y),
                                   static_cast<float>(axes.z),
                                 },
                                 false);
}

/*!
 * \brief Bounds the actual packed trapezoid and its normal-band expansion.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] record Four admitted side planes and implicit Z caps.
 * \return Posed corner envelope, band projection and narrowest normal feature.
 */
[[nodiscard]] auto BuildPlanarSurfaceScale(
  ggems::geometry::GGEMSBoxPoseRecord const &pose,
  ggems::geometry::GGEMSPlanarRecord const &record) noexcept -> SurfaceScale {
  std::array const position{
    pose.center_x_pm,
    pose.center_y_pm,
    pose.center_z_pm,
  };

  std::array const rows{
    std::array{
      pose.axis_x_x,
      pose.axis_y_x,
      pose.axis_z_x,
    },
    std::array{
      pose.axis_x_y,
      pose.axis_y_y,
      pose.axis_z_y,
    },
    std::array{
      pose.axis_x_z,
      pose.axis_y_z,
      pose.axis_z_z,
    },
  };

  SurfaceScale scale{
    .band_projection = {},
    .minimum_half_extent_pm = record.half_length_pm,
    .local_scale_pm = record.half_length_pm,
  };

  scale.minimum_pm.fill(std::numeric_limits<double>::infinity());
  scale.maximum_pm.fill(-std::numeric_limits<double>::infinity());

  for (auto const sign_z : {-1.0F, 1.0F}) {
    auto const z = sign_z * record.half_length_pm;
    auto const &lower_y = record.sides[0];
    auto const &upper_y = record.sides[1];
    auto const center_y =
      (((lower_y.offset_pm - (lower_y.normal_z * z)) / lower_y.normal_y) +
       ((upper_y.offset_pm - (upper_y.normal_z * z)) / upper_y.normal_y)) *
      0.5F;

    auto const &lower_x = record.sides[2];
    auto const &upper_x = record.sides[3];
    auto const center_x = (((lower_x.offset_pm - (lower_x.normal_y * center_y) -
                             (lower_x.normal_z * z)) /
                            lower_x.normal_x) +
                           ((upper_x.offset_pm - (upper_x.normal_y * center_y) -
                             (upper_x.normal_z * z)) /
                            upper_x.normal_x)) *
                          0.5F;

    for (auto const &plane : record.sides) {
      auto const margin = plane.offset_pm - (plane.normal_x * center_x) -
                          (plane.normal_y * center_y) - (plane.normal_z * z);
      scale.minimum_half_extent_pm =
        std::min(scale.minimum_half_extent_pm, static_cast<double>(margin));
    }

    for (std::size_t side_y = 0U; side_y < 2U; ++side_y) {
      auto const &plane_y = record.sides[side_y];

      auto const y =
        (plane_y.offset_pm - (plane_y.normal_z * z)) / plane_y.normal_y;

      auto const band_y =
        (1.0F - (plane_y.normal_z * sign_z)) / plane_y.normal_y;

      auto const edge_left =
        (lower_x.offset_pm - (lower_x.normal_y * y) - (lower_x.normal_z * z)) /
        lower_x.normal_x;

      auto const edge_right =
        (upper_x.offset_pm - (upper_x.normal_y * y) - (upper_x.normal_z * z)) /
        upper_x.normal_x;

      auto const edge_margin =
        (edge_right - edge_left) * 0.5F *
        std::min(std::abs(lower_x.normal_x), std::abs(upper_x.normal_x));

      scale.minimum_half_extent_pm = std::min(scale.minimum_half_extent_pm,
                                              static_cast<double>(edge_margin));

      for (std::size_t side_x = 2U; side_x < 4U; ++side_x) {
        auto const &plane_x = record.sides[side_x];

        auto const x = (plane_x.offset_pm - (plane_x.normal_y * y) -
                        (plane_x.normal_z * z)) /
                       plane_x.normal_x;

        auto const band_x =
          (1.0F - (plane_x.normal_y * band_y) - (plane_x.normal_z * sign_z)) /
          plane_x.normal_x;

        // Backward error in the packed plane equations can move each face
        // independently. Bound the triangular corner solve in Z, Y, X order.
        auto const error_y =
          (1.0 + std::abs(plane_y.normal_z)) / std::abs(plane_y.normal_y);

        auto const error_x = (1.0 + (std::abs(plane_x.normal_y) * error_y) +
                              std::abs(plane_x.normal_z)) /
                             std::abs(plane_x.normal_x);

        scale.local_scale_pm =
          std::max({scale.local_scale_pm, std::abs(x), std::abs(y)});

        for (std::size_t axis = 0U; axis < 3U; ++axis) {
          auto const &row = rows[axis];

          auto const coordinate =
            position[axis] + (row[0] * x) + (row[1] * y) + (row[2] * z);

          scale.minimum_pm[axis] =
            std::min(scale.minimum_pm[axis], static_cast<double>(coordinate));

          scale.maximum_pm[axis] =
            std::max(scale.maximum_pm[axis], static_cast<double>(coordinate));

          scale.plane_projection[axis] =
            std::max(scale.plane_projection[axis],
                     (std::abs(row[0]) * error_x) +
                       (std::abs(row[1]) * error_y) + std::abs(row[2]));

          auto const expansion =
            (row[0] * band_x) + (row[1] * band_y) + (row[2] * sign_z);

          scale.envelope_pm[axis] = std::max(
            scale.envelope_pm[axis], static_cast<double>(std::abs(coordinate)));

          scale.band_projection[axis] =
            std::max(scale.band_projection[axis],
                     static_cast<double>(std::abs(expansion)));
        }
      }
    }
  }
  return scale;
}

/*!
 * \brief Bounds an authored Trd through its packed planar half-spaces.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] trd Complete positive-size solid.
 * \return FP32 surface envelope and normal-band feature margins.
 */
[[nodiscard]] auto
BuildSurfaceScale(ggems::geometry::GGEMSTrd const &trd,
                  ggems::geometry::GGEMSBoxPoseRecord const &pose) noexcept
  -> SurfaceScale {
  return BuildPlanarSurfaceScale(
    pose, ggems::geometry::detail::BuildPlanarRecord(trd));
}

/*!
 * \brief Bounds an authored Trap through its admitted packed half-spaces.
 * \param[in] pose Final uploaded global center and local-to-global axes.
 * \param[in] trap Complete planar solid.
 * \return FP32 surface envelope and normal-band feature margins.
 */
[[nodiscard]] auto
BuildSurfaceScale(ggems::geometry::GGEMSTrap const &trap,
                  ggems::geometry::GGEMSBoxPoseRecord const &pose) noexcept
  -> SurfaceScale {
  return BuildPlanarSurfaceScale(
    pose, ggems::geometry::detail::BuildPlanarRecord(trap));
}

/*!
 * \brief Computes local and posed scales of the referenced FP32 triangle
 * vertices.
 * \param[in] mesh Captured direct World child.
 * \param[in] pose Final uploaded placement.
 * \param[in] translated Posed vertices in FP32 pm, empty for the source pose.
 * \return Signed World bounds, absolute envelope and local feature scale.
 */
[[nodiscard]] auto
BuildMeshSurfaceScale(ggems::geometry::GGEMSMesh const &mesh,
                      ggems::geometry::GGEMSBoxPoseRecord const &pose,
                      std::span<std::array<float, 3> const> translated)
  -> SurfaceScale {
  auto const &data = mesh.GetData();
  std::span<std::array<float, 3> const> vertices = data.vertices_pm;
  auto bounds = data.bounds_pm;
  if (!translated.empty()) {
    vertices = translated;
    auto const &origin = vertices[data.triangles.front()[0]];
    bounds = {.minimum = origin, .maximum = origin};
    for (auto const &triangle : data.triangles) {
      for (auto corner : triangle) {
        for (std::size_t axis = 0; axis < origin.size(); ++axis) {
          bounds.minimum[axis] =
            std::min(bounds.minimum[axis], vertices[corner][axis]);
          bounds.maximum[axis] =
            std::max(bounds.maximum[axis], vertices[corner][axis]);
        }
      }
    }
  }

  SurfaceScale scale{
    .minimum_half_extent_pm = std::numeric_limits<double>::max(),
  };

  for (std::size_t axis = 0; axis < 3; ++axis) {
    scale.local_scale_pm = std::max({
      scale.local_scale_pm,
      std::abs(bounds.minimum[axis]),
      std::abs(bounds.maximum[axis]),
    });
    scale.minimum_half_extent_pm = std::min(
      scale.minimum_half_extent_pm,
      (static_cast<double>(bounds.maximum[axis]) - bounds.minimum[axis]) * 0.5);
  }

  std::array const center{pose.center_x_pm, pose.center_y_pm, pose.center_z_pm};

  if (mesh.GetRotation().IsIdentity()) {
    for (std::size_t axis = 0; axis < center.size(); ++axis) {
      auto const origin = static_cast<double>(center[axis]);
      scale.minimum_pm[axis] = origin + bounds.minimum[axis];
      scale.maximum_pm[axis] = origin + bounds.maximum[axis];
      scale.envelope_pm[axis] = std::max(std::abs(scale.minimum_pm[axis]),
                                         std::abs(scale.maximum_pm[axis]));
    }

    return scale;
  }

  std::array const rows{
    std::array<double, 3>{pose.axis_x_x, pose.axis_y_x, pose.axis_z_x},
    std::array<double, 3>{pose.axis_x_y, pose.axis_y_y, pose.axis_z_y},
    std::array<double, 3>{pose.axis_x_z, pose.axis_y_z, pose.axis_z_z},
  };

  auto const project = [&](std::array<float, 3> const &vertex,
                           std::size_t axis) -> double {
    auto const &row = rows[axis];
    return center[axis] + (row[0] * vertex[0]) + (row[1] * vertex[1]) +
           (row[2] * vertex[2]);
  };

  auto const &first = vertices[data.triangles.front()[0]];
  for (std::size_t axis = 0; axis < rows.size(); ++axis) {
    auto const &row = rows[axis];
    scale.band_projection[axis] =
      std::abs(row[0]) + std::abs(row[1]) + std::abs(row[2]);
    scale.minimum_pm[axis] = project(first, axis);
    scale.maximum_pm[axis] = scale.minimum_pm[axis];
  }

  // Only referenced corners contribute to World admission and signed support.
  for (auto const &triangle : data.triangles) {
    for (auto vertex_index : triangle) {
      auto const &vertex = vertices[vertex_index];
      for (std::size_t axis = 0; axis < rows.size(); ++axis) {
        auto const coordinate = project(vertex, axis);
        scale.minimum_pm[axis] = std::min(scale.minimum_pm[axis], coordinate);
        scale.maximum_pm[axis] = std::max(scale.maximum_pm[axis], coordinate);
      }
    }
  }

  for (std::size_t axis = 0; axis < rows.size(); ++axis) {
    scale.envelope_pm[axis] = std::max(std::abs(scale.minimum_pm[axis]),
                                       std::abs(scale.maximum_pm[axis]));
  }

  return scale;
}

/*!
 * \brief Returns the representability scale of the solid's surface operations.
 * \param[in] scale Uploaded geometry's static envelope.
 * \return Largest local or global surface spacing in pm.
 */
[[nodiscard]] auto SurfaceSpacingPM(SurfaceScale const &scale) noexcept
  -> float {
  return SpacingPM(std::max(
    scale.local_scale_pm,
    static_cast<float>(std::max(
      {scale.envelope_pm[0], scale.envelope_pm[1], scale.envelope_pm[2]}))));
}

/*!
 * \brief Derives a dimensionless-margin FP32 surface half-band on the host.
 * \param[in] scale Uploaded geometry's static envelope.
 * \param[in] world_spacing Largest World coordinate spacing in pm.
 * \return Half-band in pm, without a fixed physical-distance floor.
 */
[[nodiscard]] auto RequiredTolerancePM(SurfaceScale const &scale,
                                       float world_spacing) noexcept -> float {
  // Sixteen surface spacings cover upload, subtraction and local predicate
  // arithmetic. Every query additionally reserves eight World spacings for
  // remote ray parameters and movement. These engineering margins are qualified
  // by the device matrix; they are not exact-sign or continuum error proofs.
  return std::max(16.0F * SurfaceSpacingPM(scale), 8.0F * world_spacing);
}

/*!
 * \brief Requires the existing automatic band to leave a resolved feature.
 * \param[in] scale Uploaded solid envelope and minimum feature half-width.
 * \param[in] tolerance Effective solid half-band in pm.
 * \throws ggems::core::GGEMSRecoverable If a nominal feature is unresolved.
 */
auto RequireFeatureBands(SurfaceScale const &scale, float tolerance) -> void {
  auto const spacing = SurfaceSpacingPM(scale);
  if (!(scale.minimum_half_extent_pm >
        static_cast<double>(tolerance) + spacing)) {
    throw ggems::core::GGEMSRecoverable(std::format(
      "The smallest solid half-width/radius {} pm cannot separate navigation "
      "half-band {} pm and FP32 spacing {} pm; enlarge the feature or reduce "
      "the coordinate envelope.",
      scale.minimum_half_extent_pm, tolerance, spacing));
  }
}

/*!
 * \brief Converts one World full size into its half extent.
 *
 * \param[in] size Full extent along the axis.
 * \param[in] axis Axis label used in diagnostics.
 * \return Half extent in picometers, at most 2^62 - 1.
 * \throws ggems::core::GGEMSRecoverable If the size is zero, odd, or larger
 * than ggems::geometry::k_max_world_size_pm.
 */
[[nodiscard]] auto RequireWorldHalfExtentPM(ggems::units::Length size,
                                            std::string_view axis)
  -> DistancePM {
  if (size.value > ggems::geometry::k_max_world_size_pm) {
    throw ggems::core::GGEMSRecoverable(std::format(
      "World {} size {} pm exceeds the largest admitted size {} pm.", axis,
      size.value, ggems::geometry::k_max_world_size_pm));
  }

  return ggems::geometry::detail::RequireEvenHalfExtentPM(size, "World", axis);
}

// =============================================================================
// =============================================================================

/*!
 * \brief Checks exact identity-axis Box containment, allowing contact.
 * \param[in] parent_half Canonical parent Box or World half extents.
 * \param[in] box Child Box in the parent frame with identity rotation.
 * \return True when all faces are within the closed parent bounds.
 */
[[nodiscard]] auto
IsAxisAlignedBoxInside(ggems::geometry::HalfExtent3PM parent_half,
                       ggems::geometry::GGEMSBox const &box) noexcept -> bool {
  auto const half = box.GetHalfExtentPM();
  if (half.x > parent_half.x || half.y > parent_half.y ||
      half.z > parent_half.z) {
    return false;
  }
  auto const margin_x = static_cast<CoordinatePM>(parent_half.x - half.x);
  auto const margin_y = static_cast<CoordinatePM>(parent_half.y - half.y);
  auto const margin_z = static_cast<CoordinatePM>(parent_half.z - half.z);
  auto const center = box.GetPositionPM();
  return center.x >= -margin_x && center.x <= margin_x &&
         center.y >= -margin_y && center.y <= margin_y &&
         center.z >= -margin_z && center.z <= margin_z;
}

/*! \brief Global or local diagnostic coordinates in pm, never track state. */
using AdmissionPoint = std::array<double, 3U>;

/*! \brief One bounded diagnostic point on or inside physical material. */
struct AdmissionSample {
  /*! \brief Global position in pm. */
  AdmissionPoint position;

  /*! \brief True only on an actual outer or bore boundary. */
  bool surface;
};

/*! \brief Temporary preparation data, never uploaded to a device. */
struct AdmissionSolid {
  /*! \brief Existing packed analytical coefficients. */
  ggems::geometry::GGEMSAnalyticVolumeRecord record;

  /*! \brief Existing composed local-to-World pose. */
  ggems::geometry::GGEMSBoxPoseRecord pose;

  /*! \brief Existing automatic surface half-band in pm. */
  double tolerance{};

  /*! \brief Polygon side normals, empty for other families. */
  std::vector<ggems::geometry::GGEMSPolyhedraSideRecord> sides;

  /*! \brief Polygon axial sections, empty for other families. */
  std::vector<ggems::geometry::GGEMSPolyhedraSectionRecord> sections;

  /*! \brief Deterministic surface and interior diagnostic samples. */
  std::vector<AdmissionSample> samples;
};

/*!
 * \brief Classifies a diagnostic point against expanded physical support.
 * \param[in] solid Packed static geometry with its composed pose.
 * \param[in] point Global diagnostic position in pm.
 * \param[in] band Signed existing half-band: negative contracts the support.
 * \return True in expanded closed or contracted strict support, excluding
 * bores.
 */
auto AdmissionContains(AdmissionSolid const &solid, AdmissionPoint point,
                       double band) -> bool {
  using ggems::geometry::GGEMSAnalyticKind;
  auto const &pose = solid.pose;
  auto const dx = point[0] - pose.center_x_pm;
  auto const dy = point[1] - pose.center_y_pm;
  auto const dz = point[2] - pose.center_z_pm;
  auto const x =
    (dx * pose.axis_x_x) + (dy * pose.axis_x_y) + (dz * pose.axis_x_z);
  auto const y =
    (dx * pose.axis_y_x) + (dy * pose.axis_y_y) + (dz * pose.axis_y_z);
  auto const z =
    (dx * pose.axis_z_x) + (dy * pose.axis_z_y) + (dz * pose.axis_z_z);
  auto const &parameters = solid.record.parameters;
  auto const within = [band](double value, double limit) -> bool {
    return band < 0.0 ? value < limit : value <= limit;
  };
  switch (solid.record.kind) {
  case GGEMSAnalyticKind::Box:
    return within(std::abs(x), parameters.box.half_extent_x_pm + band) &&
           within(std::abs(y), parameters.box.half_extent_y_pm + band) &&
           within(std::abs(z), parameters.box.half_extent_z_pm + band);
  case GGEMSAnalyticKind::Sphere:
    return within(std::hypot(dx, dy, dz), parameters.sphere.radius_pm + band);
  case GGEMSAnalyticKind::Ellipsoid: {
    auto const &axes = parameters.ellipsoid;
    if (std::min(
          {axes.semi_axis_x_pm, axes.semi_axis_y_pm, axes.semi_axis_z_pm}) +
          band <=
        0.0) {
      return false;
    }
    return within(std::hypot(x / (axes.semi_axis_x_pm + band),
                             y / (axes.semi_axis_y_pm + band),
                             z / (axes.semi_axis_z_pm + band)),
                  1.0);
  }
  case GGEMSAnalyticKind::Trd:
  case GGEMSAnalyticKind::Trap:
    if (!within(std::abs(z), parameters.planar.half_length_pm + band)) {
      return false;
    }
    return std::ranges::all_of(
      parameters.planar.sides, [&](auto const &side) -> bool {
        return within((side.normal_x * x) + (side.normal_y * y) +
                        (side.normal_z * z),
                      side.offset_pm + band);
      });
  case GGEMSAnalyticKind::Tubs: {
    auto const &tube = parameters.tubs;
    auto const radius = std::hypot(x, y);
    return within(std::abs(z), tube.half_length_pm + band) &&
           within(radius, tube.outer_radius_pm + band) &&
           (tube.inner_radius_pm == 0.0F ||
            within(-radius, -tube.inner_radius_pm + band));
  }
  case GGEMSAnalyticKind::Cons: {
    auto const &cone = parameters.cons;
    auto const radius = std::hypot(x, y);
    return within(std::abs(z), cone.half_length_pm + band) &&
           within(radius, cone.outer_radius_pm + (cone.outer_slope * z) +
                            (band * cone.outer_normal_scale)) &&
           (cone.inner_radius_pm == 0.0F ||
            within(-radius, -cone.inner_radius_pm - (cone.inner_slope * z) +
                              (band * cone.inner_normal_scale)));
  }
  case GGEMSAnalyticKind::Polyhedra: {
    if (!within(-z, -solid.sections.front().z_lower_pm + band) ||
        !within(z, solid.sections.back().z_upper_pm + band)) {
      return false;
    }
    double projection = -std::numeric_limits<double>::infinity();
    for (auto const &side : solid.sides) {
      projection =
        std::max(projection, (side.normal_x * x) + (side.normal_y * y));
    }
    auto section =
      std::ranges::find_if(solid.sections, [&](auto const &part) -> bool {
        return z <= part.z_upper_pm;
      });
    if (section == solid.sections.end()) {
      section = solid.sections.end() - 1;
    }
    auto const offset = z - section->z_lower_pm;
    return within(projection, section->outer_radius_pm +
                                (section->outer_slope * offset) +
                                (band * section->outer_normal_length)) &&
           ((section->inner_radius_pm == 0.0F &&
             section->inner_slope == 0.0F) ||
            within(-projection, -section->inner_radius_pm -
                                  (section->inner_slope * offset) +
                                  (band * section->inner_normal_length)));
  }
  case GGEMSAnalyticKind::None:
    return false;
  }
  return false;
}

/*!
 * \brief Samples physical surfaces and interior points without a proof claim.
 * \param[in,out] solid Packed geometry receiving at most 1152 static samples.
 *
 * Curves use 16 azimuths; polygon profiles use at most eight sections.
 * Internal profile joins are not physical surfaces. Narrow defects between
 * samples can be missed, including unsampled profile sections.
 */
auto SampleAdmissionSolid(AdmissionSolid &solid) -> void {
  using ggems::geometry::GGEMSAnalyticKind;
  auto const &pose = solid.pose;
  auto const add = [&](double x, double y, double z, bool surface) -> void {
    solid.samples.push_back({
      .position =
        {
          pose.center_x_pm + (x * pose.axis_x_x) + (y * pose.axis_y_x) +
            (z * pose.axis_z_x),
          pose.center_y_pm + (x * pose.axis_x_y) + (y * pose.axis_y_y) +
            (z * pose.axis_z_y),
          pose.center_z_pm + (x * pose.axis_x_z) + (y * pose.axis_y_z) +
            (z * pose.axis_z_z),
        },
      .surface = surface,
    });
  };
  auto const &parameters = solid.record.parameters;
  auto const kind = solid.record.kind;
  if (kind == GGEMSAnalyticKind::Box || kind == GGEMSAnalyticKind::Sphere ||
      kind == GGEMSAnalyticKind::Ellipsoid) {
    AdmissionPoint extent{};
    if (kind == GGEMSAnalyticKind::Box) {
      extent = {
        parameters.box.half_extent_x_pm,
        parameters.box.half_extent_y_pm,
        parameters.box.half_extent_z_pm,
      };
    } else if (kind == GGEMSAnalyticKind::Sphere) {
      extent.fill(parameters.sphere.radius_pm);
    } else {
      extent = {
        parameters.ellipsoid.semi_axis_x_pm,
        parameters.ellipsoid.semi_axis_y_pm,
        parameters.ellipsoid.semi_axis_z_pm,
      };
    }
    for (auto x : {-1.0, 0.0, 1.0}) {
      for (auto y : {-1.0, 0.0, 1.0}) {
        for (auto z : {-1.0, 0.0, 1.0}) {
          auto const norm = std::hypot(x, y, z);
          auto const divisor =
            kind == GGEMSAnalyticKind::Box || norm == 0.0 ? 1.0 : norm;
          add(x * extent[0] / divisor, y * extent[1] / divisor,
              z * extent[2] / divisor, norm != 0.0);
        }
      }
    }
    return;
  }
  if (kind == GGEMSAnalyticKind::Trd || kind == GGEMSAnalyticKind::Trap) {
    auto const &planar = parameters.planar;
    for (auto axial : {-1.0, 0.0, 1.0}) {
      auto const z = axial * planar.half_length_pm;
      auto const lower_y =
        (planar.sides[0].offset_pm - (planar.sides[0].normal_z * z)) /
        planar.sides[0].normal_y;
      auto const upper_y =
        (planar.sides[1].offset_pm - (planar.sides[1].normal_z * z)) /
        planar.sides[1].normal_y;
      for (auto across_y : {0.0, 0.5, 1.0}) {
        auto const y = std::lerp(lower_y, upper_y, across_y);
        auto const lower_x =
          (planar.sides[2].offset_pm - (planar.sides[2].normal_y * y) -
           (planar.sides[2].normal_z * z)) /
          planar.sides[2].normal_x;
        auto const upper_x =
          (planar.sides[3].offset_pm - (planar.sides[3].normal_y * y) -
           (planar.sides[3].normal_z * z)) /
          planar.sides[3].normal_x;
        for (auto across_x : {0.0, 0.5, 1.0}) {
          add(std::lerp(lower_x, upper_x, across_x), y, z,
              axial != 0.0 || across_x != 0.5 || across_y != 0.5);
        }
      }
    }
    return;
  }
  auto const sections = kind == GGEMSAnalyticKind::Polyhedra
                          ? std::min(solid.sections.size(), std::size_t{8U})
                          : 1U;
  for (std::size_t sample = 0U; sample < sections; ++sample) {
    auto const index =
      sections <= 1U ? 0U
                     : sample * (solid.sections.size() - 1U) / (sections - 1U);
    for (auto axial : {0.0, 0.5, 1.0}) {
      double z;
      double inner;
      double outer;
      bool cap = axial != 0.5;

      if (kind == GGEMSAnalyticKind::Polyhedra) {
        auto const &section = solid.sections[index];
        z = std::lerp(static_cast<double>(section.z_lower_pm),
                      static_cast<double>(section.z_upper_pm), axial);
        inner = section.inner_radius_pm +
                (section.inner_slope * (z - section.z_lower_pm));
        outer = section.outer_radius_pm +
                (section.outer_slope * (z - section.z_lower_pm));
        cap = (axial == 0.0 && index == 0U) ||
              (axial == 1.0 && index + 1U == solid.sections.size());
      } else if (kind == GGEMSAnalyticKind::Cons) {
        auto const &cone = parameters.cons;
        z = ((2.0 * axial) - 1.0) * cone.half_length_pm;
        inner = cone.inner_radius_pm + (cone.inner_slope * z);
        outer = cone.outer_radius_pm + (cone.outer_slope * z);
      } else {
        auto const &tube = parameters.tubs;
        z = ((2.0 * axial) - 1.0) * tube.half_length_pm;
        inner = tube.inner_radius_pm;
        outer = tube.outer_radius_pm;
      }

      for (unsigned azimuth = 0U; azimuth < 16U; ++azimuth) {
        auto const angle = 2.0 * std::numbers::pi * azimuth / 16.0;
        auto const x = std::cos(angle);
        auto const y = std::sin(angle);
        double projection = 1.0;
        if (kind == GGEMSAnalyticKind::Polyhedra) {
          projection = 0.0;
          for (auto const &side : solid.sides) {
            projection =
              std::max(projection, (side.normal_x * x) + (side.normal_y * y));
          }
        }
        for (auto radial : {0.0, 0.5, 1.0}) {
          auto const radius = std::lerp(inner, outer, radial) / projection;
          add(radius * x, radius * y, z,
              cap || radial == 1.0 || (radial == 0.0 && inner > 0.0));
        }
      }
    }
  }
}

} // namespace

// =============================================================================
// =============================================================================

namespace ggems::geometry {

namespace {
/*!
 * \brief Composes canonical local poses and packs one global FP32 pose.
 * \param[in] world Source of composed poses and authored translations.
 * \param[in] index Existing zero-based occurrence index.
 * \return Global center and local-to-global axes, with Sphere's inherited
 * frame and the same pose convention for voxelized grids.
 * \pre index is smaller than world.GetVolumeCount().
 * \note The complete chain uses FP64 working arithmetic; only the final pose
 * is converted to FP32. Authored integer positions are never rewritten.
 */
auto PackOccurrencePose(GGEMSWorld const &world, std::size_t index)
  -> GGEMSBoxPoseRecord {
  auto const [center, rotation] = world.BuildVolumePose(index);

  Position3PM authored_center{};

  if (auto const *mesh = world.GetMeshVolume(index)) {
    authored_center = mesh->GetPositionPM();
  } else if (auto const *voxelized = world.GetVoxelizedVolume(index)) {
    authored_center = voxelized->GetPositionPM();
  } else {
    authored_center = std::visit(
      [](auto const &shape) -> Position3PM { return shape.GetPositionPM(); },
      world.GetVolume(index));
  }

  auto const direct_child = world.GetParentVolumeId(index) == 0U;

  return {
    .center_x_pm = direct_child ? static_cast<float>(authored_center.x)
                                : static_cast<float>(center[0]),
    .center_y_pm = direct_child ? static_cast<float>(authored_center.y)
                                : static_cast<float>(center[1]),
    .center_z_pm = direct_child ? static_cast<float>(authored_center.z)
                                : static_cast<float>(center[2]),
    .axis_x_x = static_cast<float>(rotation.axis_x.x),
    .axis_x_y = static_cast<float>(rotation.axis_x.y),
    .axis_x_z = static_cast<float>(rotation.axis_x.z),
    .axis_y_x = static_cast<float>(rotation.axis_y.x),
    .axis_y_y = static_cast<float>(rotation.axis_y.y),
    .axis_y_z = static_cast<float>(rotation.axis_y.z),
    .axis_z_x = static_cast<float>(rotation.axis_z.x),
    .axis_z_y = static_cast<float>(rotation.axis_z.y),
    .axis_z_z = static_cast<float>(rotation.axis_z.z),
  };
}

/*!
 * \brief Expands posed support for the closed band and FP32 transforms.
 * \param[out] occurrence Descriptor receiving signed World corners in pm.
 * \param[in] scale Posed support and local surface projections.
 * \param[in] world_spacing Largest World coordinate spacing in pm.
 * \return Physical half-band in pm, independent of the acceleration margin.
 */
auto SetOccurrenceBounds(GGEMSAnalyticOccurrenceRecord &occurrence,
                         SurfaceScale const &scale,
                         float world_spacing) noexcept -> float {
  auto const tolerance = RequiredTolerancePM(scale, world_spacing);

  // Budget four FP32 roundings along each origin-subtraction/dot path
  // and the loss of orthogonality when packing a rigid basis. Apply a
  // second budget through the geometry's local-to-global band expansion.
  // These are static geometry margins; ray root errors depend on the ray.
  double const roundoff =
    64.0 * std::max(world_spacing, SurfaceSpacingPM(scale));

  for (std::size_t axis = 0U; axis < 3U; ++axis) {
    auto const projection =
      std::max(scale.band_projection[axis], scale.plane_projection[axis]);

    auto const margin = ((tolerance + roundoff) * projection) + roundoff;

    occurrence.minimum_pm[axis] =
      std::nextafter(static_cast<float>(scale.minimum_pm[axis] - margin),
                     -std::numeric_limits<float>::infinity());

    occurrence.maximum_pm[axis] =
      std::nextafter(static_cast<float>(scale.maximum_pm[axis] + margin),
                     std::numeric_limits<float>::infinity());
  }

  return tolerance;
}

/*! \brief Maximum physical occurrences in one scene BVH leaf. */
constexpr std::uint64_t k_occurrences_per_leaf = 4U;

/*!
 * \brief Sizes a complete sibling index before partitioning its physical IDs.
 * \param[in] count Number of analytical and mesh siblings.
 * \return Node and ID bytes, or zero for a direct scan.
 */
auto SiblingBVHBytes(std::uint64_t count) -> std::uint64_t {
  if (count <= k_occurrences_per_leaf) {
    return 0U;
  }

  // At this complete level, each median partition contains at least four
  // IDs. Each group receiving a fifth ID splits exactly once more.
  auto const groups = std::bit_floor(count / k_occurrences_per_leaf);
  auto const splits =
    std::min(groups, count - (groups * k_occurrences_per_leaf));
  auto const nodes = (2U * (groups + splits)) - 1U;

  return (nodes * sizeof(GGEMSAnalyticBVHNode)) +
         (count * sizeof(std::uint32_t));
}

/*!
 * \brief Reserves one sibling collection's immutable nodes and VolumeIDs.
 * \param[in,out] occurrences Linked physical descriptors in insertion order.
 * \param[in] first_child First physical child, or zero for an empty collection.
 * \param[in,out] byte_count Next available byte in the auxiliary buffer.
 * \throws core::GGEMSRecoverable If the tree exceeds the device offset domain.
 */
auto ReserveSiblingBVH(std::span<GGEMSAnalyticOccurrenceRecord> occurrences,
                       std::uint32_t first_child, std::size_t &byte_count)
  -> void {
  std::size_t count = 0U;

  for (auto id = first_child; id != 0U;) {
    auto const &child = occurrences[id - 1U];
    count += child.family != GGEMSOccurrenceFamily::Voxelized ? 1U : 0U;
    id = child.next_sibling_id;
  }

  auto const bytes = SiblingBVHBytes(count);
  if (bytes != 0U) {
    if (byte_count + bytes > std::numeric_limits<std::uint32_t>::max()) {
      throw core::GGEMSRecoverable(
        "Analytical auxiliary data exceeds the 32-bit byte-offset domain.");
    }

    occurrences[first_child - 1U].sibling_bvh_offset =
      static_cast<std::uint32_t>(byte_count);

    byte_count += static_cast<std::size_t>(bytes);
  }
}

/*!
 * \brief Packs a median BVH over the prepared outer bounds of one collection.
 * \param[in] occurrences Linked physical descriptors with final global bounds.
 * \param[in] first_child First sibling with a reserved tree.
 * \param[out] data Size-checked auxiliary buffer receiving nodes and IDs.
 */
auto PackSiblingBVH(std::span<GGEMSAnalyticOccurrenceRecord const> occurrences,
                    std::uint32_t first_child, std::span<std::byte> data)
  -> void {
  std::vector<std::uint32_t> ids;

  for (auto id = first_child; id != 0U;) {
    auto const &child = occurrences[id - 1U];

    if (child.family != GGEMSOccurrenceFamily::Voxelized) {
      ids.push_back(id);
    }

    id = child.next_sibling_id;
  }

  auto const root = occurrences[first_child - 1U].sibling_bvh_offset;
  auto next_pair = root + sizeof(GGEMSAnalyticBVHNode);
  auto const id_bytes = ids.size() * sizeof(ids.front());
  auto const id_offset = root + SiblingBVHBytes(ids.size()) - id_bytes;

  auto const center_sum = [&](std::uint32_t id, std::size_t axis) -> double {
    auto const &bounds = occurrences[id - 1U];
    return static_cast<double>(bounds.minimum_pm[axis]) +
           bounds.maximum_pm[axis];
  };

  auto const partition = [&](auto const &self, std::span<std::uint32_t> group,
                             std::size_t offset) -> void {
    auto const &first = occurrences[group.front() - 1U];
    GGEMSAnalyticBVHNode node{
      .minimum_pm = first.minimum_pm,
      .first_offset = 0U,
      .maximum_pm = first.maximum_pm,
      .count = 0U,
    };

    std::size_t axis = 0U;
    double widest = -1.0;

    for (std::size_t dim = 0U; dim < node.minimum_pm.size(); ++dim) {
      double low = center_sum(group.front(), dim);
      double high = low;

      for (auto const id : group.subspan(1U)) {
        auto const &bounds = occurrences[id - 1U];

        node.minimum_pm[dim] =
          std::min(node.minimum_pm[dim], bounds.minimum_pm[dim]);
        node.maximum_pm[dim] =
          std::max(node.maximum_pm[dim], bounds.maximum_pm[dim]);

        auto const center = center_sum(id, dim);

        low = std::min(low, center);
        high = std::max(high, center);
      }

      if (high - low > widest) {
        widest = high - low;
        axis = dim;
      }
    }

    if (group.size() <= k_occurrences_per_leaf) {
      std::ranges::sort(group);

      auto const first_id = static_cast<std::size_t>(group.data() - ids.data());

      node.first_offset = static_cast<std::uint32_t>(
        id_offset + (first_id * sizeof(ids.front())));
      node.count = static_cast<std::uint32_t>(group.size());
    } else {
      auto const middle = group.size() / 2U;

      std::ranges::nth_element(
        group, group.begin() + static_cast<std::ptrdiff_t>(middle), {},
        [&](std::uint32_t id) -> std::pair<double, std::uint32_t> {
          return {center_sum(id, axis), id};
        });

      auto const left = next_pair;

      next_pair += 2U * sizeof(node);
      node.first_offset = static_cast<std::uint32_t>(left);

      self(self, group.first(middle), left);
      self(self, group.subspan(middle), left + sizeof(node));
    }

    std::memcpy(data.data() + offset, &node, sizeof(node));
  };

  partition(partition, ids, root);
  std::memcpy(data.data() + id_offset, ids.data(), id_bytes);
}

/*! \brief Marks a block directory in a 64-bit label word offset. */
constexpr std::uint64_t k_packed_grid{1ULL << 63U};

/*! \brief Marks a mixed tile ordinal in a 32-bit block entry. */
constexpr std::uint32_t k_mixed_block{1U << 31U};

/*!
 * \brief Classifies one clipped block by exact local material identity.
 * \param[in] dimensions Grid dimensions in cells.
 * \param[in] labels Dense X-fastest palette indices.
 * \param[in] origin First cell of this block.
 * \param[out] tile Zero-initialized tile receiving only in-grid labels.
 * \return True when all real cells share one canonical palette index.
 */
auto ReadVoxelBlock(std::array<std::size_t, 3> const &dimensions,
                    std::span<std::uint16_t const> labels,
                    std::array<std::size_t, 3> const &origin,
                    std::array<std::uint16_t, 64> &tile) -> bool {
  auto const [nx, ny, nz] = dimensions;
  auto const [x, y, z] = origin;
  bool uniform = true;

  for (std::size_t dz = 0U; dz < 4U && z + dz < nz; ++dz) {
    for (std::size_t dy = 0U; dy < 4U && y + dy < ny; ++dy) {
      auto const row = x + (nx * ((y + dy) + (ny * (z + dz))));
      for (std::size_t dx = 0U; dx < 4U && x + dx < nx; ++dx) {
        auto const label = labels[row + dx];
        tile.at(dx + (4U * dy) + (16U * dz)) = label;
        uniform = uniform && label == tile.front();
      }
    }
  }

  return uniform;
}

/*!
 * \brief Sizes a grid at admission or writes its selected block layout.
 * \param[in] volume Grid with immutable compact material labels.
 * \param[out] output Empty for sizing, otherwise the planned packed segment.
 * \return Stored word count, including dense fallback on ties or overflow.
 * \throws core::GGEMSRecoverable If the grid exceeds its label storage.
 */
auto PackVoxelLabels(GGEMSVoxelizedVolume const &volume,
                     std::span<std::uint16_t> output = {}) -> std::size_t {
  auto const labels = volume.GetMaterialLabels();
  auto const &dimensions = volume.GetDimensions();
  auto const [nx, ny, nz] = dimensions;

  // Positive dimensions come from import. Bound the full cell product before
  // indexing. The block product is no larger, and each label occupies two
  // bytes.
  if (nx > labels.size() / ny || nx * ny > labels.size() / nz) {
    throw core::GGEMSRecoverable("Voxel dimensions exceed the label payload.");
  }

  auto const bx = ((nx - 1U) >> 2U) + 1U;
  auto const by = ((ny - 1U) >> 2U) + 1U;
  auto const bz = ((nz - 1U) >> 2U) + 1U;
  auto const blocks = bx * by * bz;
  auto words = 2U * blocks;

  if (words >= labels.size()) {
    return labels.size();
  }

  std::uint32_t mixed = 0U;
  for (std::size_t block = 0U; block < blocks; ++block) {
    std::array const origin{4U * (block % bx), 4U * ((block / bx) % by),
                            4U * (block / (bx * by))};
    std::array<std::uint16_t, 64> tile{};
    auto const uniform = ReadVoxelBlock(dimensions, labels, origin, tile);
    std::uint32_t entry = tile.front();

    if (!uniform) {
      if (output.empty()) {
        if (mixed == k_mixed_block || labels.size() - words <= tile.size()) {
          return labels.size();
        }
      } else {
        std::ranges::copy(tile, output.subspan(words).begin());
      }

      entry = k_mixed_block | mixed;
      ++mixed;
      words += tile.size();
    }

    if (!output.empty()) {
      output[2U * block] = static_cast<std::uint16_t>(entry & 0xFFFFU);
      output[(2U * block) + 1U] = static_cast<std::uint16_t>(entry >> 16U);
    }
  }

  return words;
}

} // namespace

GGEMSWorld::GGEMSWorld(std::string name) : name_(std::move(name)) {}

// -----------------------------------------------------------------------------

GGEMSWorld::GGEMSWorld(GGEMSWorld const &other)
    : name_(other.name_), half_extent_pm_(other.half_extent_pm_),
      material_(other.material_), volumes_(other.volumes_),
      voxel_layout_(other.voxel_layout_), priorities_(other.priorities_),
      repeater_recipes_(other.repeater_recipes_),
      authored_groups_(other.authored_groups_) {
  // A copy owns the resolved graph, never the original's attachment handles.
  for (auto &occurrence : volumes_) {
    occurrence.priority = {};
    occurrence.live_source.reset();
  }
}

// -----------------------------------------------------------------------------

GGEMSWorld::GGEMSWorld(GGEMSWorld &&other) { *this = std::move(other); }

// -----------------------------------------------------------------------------

auto GGEMSWorld::operator=(GGEMSWorld const &other) -> GGEMSWorld & {
  RequireEditableStructure();
  if (this != &other) {
    *this = GGEMSWorld{other};
  }
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::operator=(GGEMSWorld &&other) -> GGEMSWorld & {
  RequireEditableStructure();
  if (this != &other) {
    other.RequireEditableStructure();
    name_ = std::move(other.name_);
    half_extent_pm_ = other.half_extent_pm_;
    material_ = std::move(other.material_);
    volumes_ = std::move(other.volumes_);
    voxel_layout_ = std::move(other.voxel_layout_);
    priorities_ = std::move(other.priorities_);
    repeater_recipes_ = std::move(other.repeater_recipes_);
    authored_groups_ = std::move(other.authored_groups_);
  }

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::RequireEditableStructure() const -> void {
  if (structure_frozen_) {
    throw core::GGEMSRecoverable(
      "World size, Material and topology are fixed after Run initialization.");
  }
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::SetSize(units::Length size_x, units::Length size_y,
                         units::Length size_z) -> GGEMSWorld & {
  RequireEditableStructure();
  HalfExtent3PM const half_extent{
    .x = RequireWorldHalfExtentPM(size_x, "X"),
    .y = RequireWorldHalfExtentPM(size_y, "Y"),
    .z = RequireWorldHalfExtentPM(size_z, "Z"),
  };

  half_extent_pm_ = half_extent;
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetNavigationTolerancePM() const noexcept -> float {
  return 8.0F * WorldSpacingPM(half_extent_pm_);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetVolumeNavigationTolerancePM(std::size_t index) const
  -> float {
  if (index >= volumes_.size()) {
    return 0.0F;
  }

  if (GetVoxelizedVolume(index) != nullptr) {
    return BuildVoxelizedVolumeRecord(index, 0U, 0U).tolerance_pm;
  }

  auto const pose = PackOccurrencePose(*this, index);

  if (auto const *mesh = GetMeshVolume(index)) {
    return RequiredTolerancePM(
      BuildMeshSurfaceScale(*mesh, pose, mesh->BuildTranslatedVertices()),
      WorldSpacingPM(half_extent_pm_));
  }

  return std::visit(
    [&](auto const &shape) -> float {
      return RequiredTolerancePM(BuildSurfaceScale(shape, pose),
                                 WorldSpacingPM(half_extent_pm_));
    },
    GetVolume(index));
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::SetMaterial(core::materials::GGEMSMaterial material)
  -> GGEMSWorld & {
  RequireEditableStructure();
  material_ = std::move(material);
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSBox const &box, std::uint32_t parent_volume_id)
  -> GGEMSWorld & {
  return AddOccurrence(box, box.CapturePriority(), parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSSphere const &sphere,
                           std::uint32_t parent_volume_id) -> GGEMSWorld & {
  return AddOccurrence(sphere, sphere.CapturePriority(), parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSTubs const &tubs,
                           std::uint32_t parent_volume_id) -> GGEMSWorld & {
  return AddOccurrence(tubs, tubs.CapturePriority(), parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSEllipsoid const &ellipsoid,
                           std::uint32_t parent_volume_id) -> GGEMSWorld & {
  return AddOccurrence(ellipsoid, ellipsoid.CapturePriority(),
                       parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSTrd const &trd, std::uint32_t parent_volume_id)
  -> GGEMSWorld & {
  return AddOccurrence(trd, trd.CapturePriority(), parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSTrap const &trap,
                           std::uint32_t parent_volume_id) -> GGEMSWorld & {
  return AddOccurrence(trap, trap.CapturePriority(), parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSCons const &cons,
                           std::uint32_t parent_volume_id) -> GGEMSWorld & {
  return AddOccurrence(cons, cons.CapturePriority(), parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSPolyhedra const &polyhedra,
                           std::uint32_t parent_volume_id) -> GGEMSWorld & {
  return AddOccurrence(polyhedra, polyhedra.CapturePriority(),
                       parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSMesh const &volume) -> GGEMSWorld & {
  return AttachVolume(volume);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AttachVolume(GGEMSMesh const &volume,
                              std::uint32_t parent_volume_id) -> GGEMSWorld & {
  return AttachImport({.volume = volume,
                       .parent_volume_id = parent_volume_id,
                       .priority = volume.CapturePriority()});
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddVolume(GGEMSVoxelizedVolume const &volume) -> GGEMSWorld & {
  return AttachVolume(volume);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AttachVolume(GGEMSVoxelizedVolume const &volume,
                              std::uint32_t parent_volume_id) -> GGEMSWorld & {
  return AttachImport({.volume = volume,
                       .parent_volume_id = parent_volume_id,
                       .priority = volume.CapturePriority()});
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AttachImport(Occurrence occurrence) -> GGEMSWorld & {
  RequireEditableStructure();
  if (occurrence.parent_volume_id != 0U) {
    throw core::GGEMSRecoverable(
      "Imported volumes may attach directly to World only.");
  }

  if (half_extent_pm_.x == 0ULL || !material_) {
    throw core::GGEMSRecoverable(
      "Configure World size and material before attaching an imported volume.");
  }

  if (volumes_.size() >= std::numeric_limits<std::uint32_t>::max() - 1U) {
    throw core::GGEMSRecoverable("Physical VolumeID domain is exhausted.");
  }

  if (auto const *mesh = std::get_if<GGEMSMesh>(&occurrence.volume)) {
    auto const &data = mesh->GetData();
    auto const existing =
      std::ranges::find_if(volumes_, [&](Occurrence const &entry) -> bool {
        auto const *other = std::get_if<GGEMSMesh>(&entry.volume);
        return other != nullptr && &other->GetData() == &data;
      });
    occurrence.mesh_bvh =
      existing != volumes_.end()
        ? existing->mesh_bvh
        : std::make_shared<GGEMSMeshBVH const>(BuildMeshBVH(data));
  }

  occurrence.authored_group_id =
    static_cast<std::uint32_t>(volumes_.size() + 1U);

  AppendOccurrence(std::move(occurrence), true);
  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AppendOccurrence(Occurrence occurrence, bool validate_scene)
  -> void {
  if (!validate_scene && !HasPriorities() && !occurrence.priority.targets) {
    volumes_.push_back(std::move(occurrence));
    return;
  }

  auto candidate = *this;
  candidate.volumes_.push_back(std::move(occurrence));
  candidate.CompilePriorities(volumes_);

  if (validate_scene) {
    candidate.Validate();
  }

  if (auto const *grid = candidate.GetVoxelizedVolume(volumes_.size())) {
    auto const prefix =
      voxel_layout_.empty() ? VoxelLayout{} : voxel_layout_.back();
    auto const words = PackVoxelLabels(*grid);
    auto const palette = grid->GetMaterials().size();
    auto const word_limit = std::min<std::uint64_t>(
      k_packed_grid - 1U, std::vector<std::uint16_t>{}.max_size());
    auto const palette_limit =
      std::min<std::size_t>(std::numeric_limits<std::uint32_t>::max(),
                            std::vector<std::uint32_t>{}.max_size());

    if (words > word_limit - prefix.label_end ||
        palette > palette_limit - prefix.palette_end) {
      throw core::GGEMSRecoverable(
        "Voxel labels or palettes exceed the device domain.");
    }

    candidate.voxel_layout_.push_back({
      .index = volumes_.size(),
      .label_end = prefix.label_end + words,
      .palette_end = prefix.palette_end + static_cast<std::uint32_t>(palette),
      .packed = words < grid->GetMaterialLabels().size(),
    });
  }

  volumes_.push_back(std::move(candidate.volumes_.back()));
  voxel_layout_.swap(candidate.voxel_layout_);
  priorities_.swap(candidate.priorities_);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AddOccurrence(Volume volume,
                               detail::GGEMSVolumePriority priority,
                               std::uint32_t parent_volume_id) -> GGEMSWorld & {
  RequireEditableStructure();
  if (std::visit([](auto const &shape)
                   -> bool { return shape.GetDescendantCount() != 0U; },
                 volume)) {
    return AttachBatch(std::move(volume), std::move(priority), 1U,
                       units::Length{0}, GGEMSRepeatAxis::X,
                       detail::GGEMSRepeatKind::Single, parent_volume_id);
  }

  if (parent_volume_id > volumes_.size()) {
    throw core::GGEMSRecoverable(
      "Physical parent must already exist in this World.");
  }

  if (parent_volume_id != 0U &&
      !std::holds_alternative<Volume>(volumes_[parent_volume_id - 1U].volume)) {
    throw core::GGEMSRecoverable(
      "Imported volumes cannot contain authored child volumes.");
  }

  if (GetOccurrenceDepth(parent_volume_id) >= 4U) {
    throw core::GGEMSRecoverable(
      "Physical hierarchy depth cannot exceed four below World.");
  }

  if (volumes_.size() >= std::numeric_limits<std::uint32_t>::max() - 1U) {
    throw core::GGEMSRecoverable("Physical VolumeID domain is exhausted.");
  }

  std::visit([](auto const &shape) -> void { shape.Validate(); }, volume);

  AppendOccurrence(
    {
      .volume = std::move(volume),
      .parent_volume_id = parent_volume_id,
      .priority = std::move(priority),
      .authored_group_id = static_cast<std::uint32_t>(volumes_.size() + 1U),
    },
    false);

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::ValidateBatchCapacity(std::uint32_t parent_volume_id,
                                       detail::GGEMSVolumeRecipe const &recipe,
                                       std::size_t total) const -> void {
  auto constexpr limit = std::numeric_limits<std::uint32_t>::max();

  // Count descriptors, poses, profiles, sibling trees and crossings before
  // materializing repeated occurrences.
  std::uint64_t bytes =
    total > 1U ? total * sizeof(GGEMSAnalyticOccurrenceRecord) : 0U;

  std::uint64_t crossings = 1U;

  std::vector<GGEMSPolyhedra const *> profiles;

  auto const account = [&](auto const &shape,
                           std::uint64_t multiplicity) -> void {
    using Shape = std::decay_t<decltype(shape)>;

    if constexpr (!std::is_same_v<Shape, GGEMSSphere>) {
      bytes += multiplicity * sizeof(GGEMSBoxPoseRecord);
    }

    auto const boundary_count = ShapeBoundaryEvents(shape);

    if (boundary_count > (limit - crossings) / multiplicity) {
      throw core::GGEMSRecoverable(
        "Expanded crossing bound exceeds the device domain.");
    }

    crossings += multiplicity * boundary_count;

    if constexpr (std::is_same_v<Shape, GGEMSPolyhedra>) {
      if (std::ranges::none_of(profiles, [&](auto const *known) -> bool {
            return SamePolyhedraProfile(shape, *known);
          })) {
        bytes += static_cast<std::uint64_t>(shape.GetSideCount()) *
                   sizeof(GGEMSPolyhedraSideRecord) +
                 (shape.GetZProfilePM().size() - 1U) *
                   sizeof(GGEMSPolyhedraSectionRecord);
        profiles.push_back(&shape);
      }
    }

    if (bytes > limit) {
      throw core::GGEMSRecoverable(
        "Expanded auxiliary data exceeds the 32-bit byte-offset domain.");
    }
  };

  std::unordered_set<void const *> mesh_assets;
  std::vector<std::uint32_t> child_counts(volumes_.size() + 1U);
  child_counts[parent_volume_id] = recipe.count;

  for (auto const &existing : volumes_) {
    if (auto const *volume = std::get_if<Volume>(&existing.volume)) {
      ++child_counts[existing.parent_volume_id];
      std::visit([&](auto const &shape) -> void { account(shape, 1U); },
                 *volume);
    } else if (auto const *mesh = std::get_if<GGEMSMesh>(&existing.volume)) {
      ++child_counts[existing.parent_volume_id];
      bytes += sizeof(GGEMSMeshOccurrenceRecord);
      if (mesh_assets.insert(mesh->GetAssetIdentity()).second) {
        bytes += MeshBVHPackedSize(mesh->GetData(), *existing.mesh_bvh);
      }
    }
  }

  for (auto const count : child_counts) {
    bytes += SiblingBVHBytes(count);
  }

  bool hybrid = HasPriorities();

  auto const plan = [&](auto const &self, detail::GGEMSVolumeRecipe const &item,
                        std::uint64_t multiplicity) -> void {
    if (!hybrid && item.child->priority.targets) {
      hybrid = true;
    }

    multiplicity *= item.count;
    std::visit(
      [&](auto const &shape) -> void {
        std::size_t children = 0U;

        for (auto const &child : shape.GetChildRecipes()) {
          children += child.count;
        }

        bytes += multiplicity * SiblingBVHBytes(children);
        account(shape, multiplicity);

        for (auto const &child : shape.GetChildRecipes()) {
          self(self, child, multiplicity);
        }
      },
      item.child->volume);
  };

  plan(plan, recipe, 1U);

  if (hybrid && bytes + (total * sizeof(GGEMSPriorityRecord)) > limit) {
    throw core::GGEMSRecoverable(
      "Expanded priority descriptors exceed the 32-bit byte-offset domain.");
  }
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AttachBatch(Volume volume,
                             detail::GGEMSVolumePriority priority,
                             std::uint32_t count, units::Length pitch,
                             GGEMSRepeatAxis axis, detail::GGEMSRepeatKind kind,
                             std::uint32_t parent_volume_id) -> GGEMSWorld & {
  auto child = std::make_shared<detail::GGEMSAuthoredVolume const>(
    detail::GGEMSAuthoredVolume{.volume = std::move(volume),
                                .priority = std::move(priority)});

  if (kind == detail::GGEMSRepeatKind::Linear) {
    return AttachRecipe(
      detail::MakeLinearRecipe(std::move(child), count, pitch, axis),
      parent_volume_id);
  }

  detail::GGEMSVolumeRecipe const recipe{
    .child = std::move(child),
    .kind = kind,
    .count = count,
    .axis = axis,
  };

  return AttachRecipe(recipe, parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AttachBatch(Volume volume,
                             detail::GGEMSVolumePriority priority,
                             std::array<std::uint32_t, 3> count,
                             std::array<units::Length, 3> pitch,
                             std::uint32_t parent_volume_id) -> GGEMSWorld & {
  return AttachRecipe(
    detail::MakeLinearRecipe(
      std::make_shared<detail::GGEMSAuthoredVolume const>(
        detail::GGEMSAuthoredVolume{.volume = std::move(volume),
                                    .priority = std::move(priority)}),
      count, pitch),
    parent_volume_id);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AttachRecipe(detail::GGEMSVolumeRecipe const &recipe,
                              std::uint32_t parent_volume_id) -> GGEMSWorld & {
  RequireEditableStructure();

  if (half_extent_pm_.x == 0ULL || !material_) {
    throw core::GGEMSRecoverable("Configure World size and material before "
                                 "attaching a subtree or repeater.");
  }

  if (parent_volume_id > volumes_.size()) {
    throw core::GGEMSRecoverable(
      "Physical parent must already exist in this World.");
  }

  if (parent_volume_id != 0U &&
      !std::holds_alternative<Volume>(volumes_[parent_volume_id - 1U].volume)) {
    throw core::GGEMSRecoverable(
      "Imported volumes cannot contain authored child volumes.");
  }

  detail::ValidateRecipe(recipe);

  auto const depth = std::visit(
    [](auto const &shape) -> std::uint32_t {
      return 1U + shape.GetDescendantDepth();
    },
    recipe.child->volume);

  if (GetOccurrenceDepth(parent_volume_id) + depth > 4U) {
    throw core::GGEMSRecoverable(
      "Physical hierarchy depth cannot exceed four below World.");
  }

  auto const additional = detail::RecipeOccurrenceCount(recipe);

  auto constexpr limit = std::numeric_limits<std::uint32_t>::max();

  if (additional > limit - 1U - volumes_.size()) {
    throw core::GGEMSRecoverable("Physical VolumeID domain is exhausted.");
  }

  auto const total = volumes_.size() + additional;

  if (total > volumes_.max_size()) {
    throw core::GGEMSRecoverable(
      "Expanded occurrences exceed host address capacity.");
  }

  ValidateBatchCapacity(parent_volume_id, recipe, total);

  auto candidate = *this;
  candidate.volumes_.reserve(total);
  auto const expand = [&](auto const &self,
                          detail::GGEMSVolumeRecipe const &item,
                          std::uint32_t parent) -> void {
    auto const children = std::visit(
      [](auto const &shape) -> std::span<detail::GGEMSVolumeRecipe const> {
        return shape.GetChildRecipes();
      },
      item.child->volume);

    // The first root provides a unique stored token for this expansion only.
    // Descendants are expanded separately and never inherit this membership.
    auto const repeater_group_id =
      item.kind == detail::GGEMSRepeatKind::Single
        ? 0U
        : static_cast<std::uint32_t>(candidate.volumes_.size() + 1U);

    std::uint32_t repeater_recipe_id{0U};
    if (item.kind != detail::GGEMSRepeatKind::Single) {
      auto &recipes = candidate.repeater_recipes_;
      auto const found = std::ranges::find(recipes, item.child);
      repeater_recipe_id =
        static_cast<std::uint32_t>(found - recipes.begin()) + 1U;
      if (found == recipes.end()) {
        recipes.push_back(item.child);
      }
    }

    auto &groups = candidate.authored_groups_;

    auto const existing =
      std::ranges::find_if(groups, [&](auto const &group) -> bool {
        return group.recipe->child == item.child;
      });

    auto const authored_group_id =
      existing != groups.end()
        ? existing->first_root_id
        : static_cast<std::uint32_t>(candidate.volumes_.size() + 1U);

    if (existing == groups.end()) {
      groups.push_back({
        .recipe = std::make_shared<detail::GGEMSVolumeRecipe const>(item),
        .first_root_id = authored_group_id,
      });
    }

    for (std::uint32_t index = 0U; index < item.count; ++index) {
      auto placed = PlaceRecipeVolume(item, index);

      std::visit([](auto &shape) -> void { shape.ClearChildRecipes(); },
                 placed);

      candidate.volumes_.push_back({
        .volume = std::move(placed),
        .parent_volume_id = parent,
        .priority = item.child->priority,
        .repeater_group_id = repeater_group_id,
        .repeater_recipe_id = repeater_recipe_id,
        .authored_group_id = authored_group_id,
      });

      auto const root_id =
        static_cast<std::uint32_t>(candidate.volumes_.size());

      for (auto const &child : children) {
        self(self, child, root_id);
      }
    }
  };

  expand(expand, recipe, parent_volume_id);
  candidate.CompilePriorities(volumes_);
  candidate.Validate();

  // Preserve live pose ownership in the existing prefix.
  volumes_.reserve(total);

  for (auto index = volumes_.size(); index < total; ++index) {
    volumes_.push_back(std::move(candidate.volumes_[index]));
  }

  repeater_recipes_.swap(candidate.repeater_recipes_);
  authored_groups_.swap(candidate.authored_groups_);
  priorities_.swap(candidate.priorities_);

  return *this;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetOccurrenceDepth(std::uint32_t volume_id) const noexcept
  -> std::uint32_t {
  std::uint32_t depth = 0U;
  while (volume_id != 0U) {
    ++depth;
    volume_id = volumes_[volume_id - 1U].parent_volume_id;
  }
  return depth;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::Validate() const -> void {
  if (half_extent_pm_.x == 0ULL) {
    throw core::GGEMSRecoverable("World size is not set.");
  }

  if (!material_) {
    throw core::GGEMSRecoverable("World material is not set.");
  }

  auto const world_spacing = WorldSpacingPM(half_extent_pm_);
  auto const world_tolerance = GetNavigationTolerancePM();

  if (!(static_cast<float>(
          std::min({half_extent_pm_.x, half_extent_pm_.y, half_extent_pm_.z})) >
        world_tolerance + world_spacing)) {
    throw core::GGEMSRecoverable(
      "World half extents must separate both navigation surface bands.");
  }

  if (CountBoundaryEvents() > std::numeric_limits<std::uint32_t>::max()) {
    throw core::GGEMSRecoverable("Physical occurrence count or crossing "
                                 "bound exceeds the device domain.");
  }

  static_cast<void>(BuildAuxiliaryLayout(false));
  ValidateHierarchy();
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::ValidateWorldContainment(std::size_t index) const -> void {
  auto const &volume = GetVolume(index);

  if (volumes_[index].parent_volume_id == 0U) {
    if (auto const *box = std::get_if<GGEMSBox>(&volume);
        box != nullptr && box->GetRotation().IsIdentity() &&
        !IsAxisAlignedBoxInside(half_extent_pm_, *box)) {
      throw core::GGEMSRecoverable(
        std::format("Box ID {} must fit inside the World.", index + 1U));
    }

    if (auto const *sphere = std::get_if<GGEMSSphere>(&volume)) {
      auto const radius = sphere->GetRadiusPM();
      auto const center = sphere->GetPositionPM();

      if (radius > half_extent_pm_.x || radius > half_extent_pm_.y ||
          radius > half_extent_pm_.z) {
        throw core::GGEMSRecoverable(
          std::format("Sphere ID {} must fit inside the World.", index + 1U));
      }

      auto const margin_x =
        static_cast<CoordinatePM>(half_extent_pm_.x - radius);
      auto const margin_y =
        static_cast<CoordinatePM>(half_extent_pm_.y - radius);
      auto const margin_z =
        static_cast<CoordinatePM>(half_extent_pm_.z - radius);

      if (center.x < -margin_x || center.x > margin_x || center.y < -margin_y ||
          center.y > margin_y || center.z < -margin_z || center.z > margin_z) {
        throw core::GGEMSRecoverable(
          std::format("Sphere ID {} must fit inside the World.", index + 1U));
      }
    }
  }
}

// -----------------------------------------------------------------------------

namespace {

/*!
 * \brief Selects occurrences that have analytical admission predicates.
 * \param[in] world Source of the placement.
 * \param[in] index Physical index in the scene.
 * \return True for an analytical solid.
 */
auto IsAnalytical(GGEMSWorld const &world, std::size_t index) noexcept -> bool {
  return world.GetMeshVolume(index) == nullptr &&
         world.GetVoxelizedVolume(index) == nullptr;
}

/*!
 * \brief Tests unpadded global support, retaining exact nominal root checks.
 * \param[in] world Source of the sibling placements.
 * \param[in] first Zero-based index of the first sibling.
 * \param[in] second Zero-based index of the second sibling.
 * \param[in] bounds Posed signed support in physical order.
 * \return True only for positive intersection on all three axes.
 */
auto IntersectingBounds(GGEMSWorld const &world, std::size_t first,
                        std::size_t second,
                        std::span<SurfaceScale const> bounds) -> bool {
  if (world.GetParentVolumeId(first) == 0U && IsAnalytical(world, first) &&
      IsAnalytical(world, second)) {
    auto const &left = world.GetVolume(first);
    auto const &right = world.GetVolume(second);
    auto const *box = std::get_if<GGEMSBox>(&left);
    auto const *other = std::get_if<GGEMSBox>(&right);

    if (box != nullptr && other != nullptr && box->GetRotation().IsIdentity() &&
        other->GetRotation().IsIdentity()) {
      auto const a = box->GetPositionPM();
      auto const b = other->GetPositionPM();
      auto const h = box->GetHalfExtentPM();
      auto const k = other->GetHalfExtentPM();

      return std::cmp_less(std::abs(a.x - b.x), h.x + k.x) &&
             std::cmp_less(std::abs(a.y - b.y), h.y + k.y) &&
             std::cmp_less(std::abs(a.z - b.z), h.z + k.z);
    }

    auto const *sphere = std::get_if<GGEMSSphere>(&left);
    auto const *ball = std::get_if<GGEMSSphere>(&right);

    if (sphere != nullptr && ball != nullptr) {
      auto const a = sphere->GetPositionPM();
      auto const b = ball->GetPositionPM();
      auto const radius = sphere->GetRadiusPM() + ball->GetRadiusPM();

      return std::cmp_less(std::abs(a.x - b.x), radius) &&
             std::cmp_less(std::abs(a.y - b.y), radius) &&
             std::cmp_less(std::abs(a.z - b.z), radius);
    }
  }

  auto const &a = bounds[first];
  auto const &b = bounds[second];
  for (std::size_t axis = 0U; axis < a.minimum_pm.size(); ++axis) {
    if (a.maximum_pm[axis] <= b.minimum_pm[axis] ||
        b.maximum_pm[axis] <= a.minimum_pm[axis]) {
      return false;
    }
  }

  return true;
}

/*!
 * \brief Tests two oriented boxes on face normals and edge cross products.
 * \param[in] left First posed Box.
 * \param[in] right Second posed Box.
 * \return True if the overlap depth exceeds the joint band on every axis.
 */
auto BoxesPenetrate(AdmissionSolid const &left, AdmissionSolid const &right)
  -> bool {
  auto const axes =
    [](GGEMSBoxPoseRecord const &pose) -> std::array<AdmissionPoint, 3U> {
    return std::array{
      AdmissionPoint{pose.axis_x_x, pose.axis_x_y, pose.axis_x_z},
      AdmissionPoint{pose.axis_y_x, pose.axis_y_y, pose.axis_y_z},
      AdmissionPoint{pose.axis_z_x, pose.axis_z_y, pose.axis_z_z},
    };
  };

  auto const a = axes(left.pose);
  auto const b = axes(right.pose);

  AdmissionPoint const delta{
    static_cast<double>(left.pose.center_x_pm) - right.pose.center_x_pm,
    static_cast<double>(left.pose.center_y_pm) - right.pose.center_y_pm,
    static_cast<double>(left.pose.center_z_pm) - right.pose.center_z_pm,
  };

  auto const separated = [&](AdmissionPoint const &axis) -> bool {
    auto const length = std::hypot(axis[0], axis[1], axis[2]);
    if (length == 0.0) {
      return false;
    }

    auto const project = [&](AdmissionPoint const &v) -> double {
      return std::abs((axis[0] * v[0]) + (axis[1] * v[1]) + (axis[2] * v[2]));
    };

    auto const radius = [&](auto const &basis,
                            GGEMSBoxRecord const &box) -> double {
      return (project(basis[0]) * box.half_extent_x_pm) +
             (project(basis[1]) * box.half_extent_y_pm) +
             (project(basis[2]) * box.half_extent_z_pm);
    };

    return project(delta) + ((left.tolerance + right.tolerance) * length) >=
           radius(a, left.record.parameters.box) +
             radius(b, right.record.parameters.box);
  };

  if (std::ranges::any_of(a, separated) || std::ranges::any_of(b, separated)) {
    return false;
  }

  for (auto const &u : a) {
    for (auto const &v : b) {
      if (separated({(u[1] * v[2]) - (u[2] * v[1]),
                     (u[2] * v[0]) - (u[0] * v[2]),
                     (u[0] * v[1]) - (u[1] * v[0])})) {
        return false;
      }
    }
  }
  return true;
}

/*!
 * \brief Looks for physical evidence after the sibling bounds test.
 * \param[in] world Owner of both siblings.
 * \param[in] first Zero-based index of the first sibling.
 * \param[in] second Zero-based index of the second sibling.
 * \param[in] left First analytical support.
 * \param[in] right Second analytical support.
 * \return True for witnessed penetration. Negative samples are inconclusive.
 */
auto WitnessedPenetration(GGEMSWorld const &world, std::size_t first,
                          std::size_t second, AdmissionSolid const &left,
                          AdmissionSolid const &right) -> bool {
  auto const band = left.tolerance + right.tolerance;
  auto const kind = left.record.kind;

  if (kind == right.record.kind && kind == GGEMSAnalyticKind::Box) {
    if (world.GetParentVolumeId(first) == 0U &&
        std::get<GGEMSBox>(world.GetVolume(first)).GetRotation().IsIdentity() &&
        std::get<GGEMSBox>(world.GetVolume(second))
          .GetRotation()
          .IsIdentity()) {
      return true;
    }
    return BoxesPenetrate(left, right);
  }

  if (kind == right.record.kind && kind == GGEMSAnalyticKind::Sphere) {
    auto const a =
      std::get<GGEMSSphere>(world.GetVolume(first)).GetPositionPM();
    auto const b =
      std::get<GGEMSSphere>(world.GetVolume(second)).GetPositionPM();

    if (world.GetParentVolumeId(first) == 0U &&
        ((a.x == b.x && a.y == b.y) || (a.y == b.y && a.z == b.z) ||
         (a.x == b.x && a.z == b.z))) {
      return true;
    }

    return std::hypot(static_cast<double>(left.pose.center_x_pm) -
                        right.pose.center_x_pm,
                      static_cast<double>(left.pose.center_y_pm) -
                        right.pose.center_y_pm,
                      static_cast<double>(left.pose.center_z_pm) -
                        right.pose.center_z_pm) +
             band <
           static_cast<double>(left.record.parameters.sphere.radius_pm) +
             right.record.parameters.sphere.radius_pm;
  }

  auto const inside = [band](AdmissionSolid const &source,
                             AdmissionSolid const &target) -> bool {
    return std::ranges::any_of(source.samples, [&](auto const &sample) -> bool {
      return AdmissionContains(target, sample.position, -band);
    });
  };

  return inside(left, right) || inside(right, left);
}

/*!
 * \brief Prepares the bounded samples used by both admission and reporting.
 * \param[in] volume Captured analytical volume with its original profile.
 * \param[in,out] solid Posed analytical geometry receiving samples.
 */
auto PrepareSamples(GGEMSWorld::Volume const &volume, AdmissionSolid &solid)
  -> void {
  if (auto const *polygon = std::get_if<GGEMSPolyhedra>(&volume)) {
    solid.sides = detail::BuildPolyhedraSides(*polygon);
    solid.sections = detail::BuildPolyhedraSections(*polygon);
  }
  SampleAdmissionSolid(solid);
}

/*!
 * \brief Identifies solids whose enclosing cylinder can overstate support.
 * \param[in] volume Analytical occurrence to classify.
 * \return True for Cons and Polyhedra.
 */
auto HasProfile(GGEMSWorld::Volume const &volume) noexcept -> bool {
  return std::holds_alternative<GGEMSCons>(volume) ||
         std::holds_alternative<GGEMSPolyhedra>(volume);
}

/*!
 * \brief Projects the signed support of a complete axial profile.
 * \param[in] volume Cons or Polyhedra selected by HasProfile().
 * \param[in] pose Composed FP32 pose of this occurrence.
 * \param[in,out] scale Only the signed minima and maxima change.
 */
auto ProjectProfileBounds(GGEMSWorld::Volume const &volume,
                          GGEMSBoxPoseRecord const &pose, SurfaceScale &scale)
  -> void {
  auto const *polygon = std::get_if<GGEMSPolyhedra>(&volume);
  auto const *cone = std::get_if<GGEMSCons>(&volume);

  // The navigation cylinder can include empty space behind an off-center
  // profile. Linear sections attain their support at a profile plane.
  std::array const rows{
    AdmissionPoint{pose.axis_x_x, pose.axis_y_x, pose.axis_z_x},
    AdmissionPoint{pose.axis_x_y, pose.axis_y_y, pose.axis_z_y},
    AdmissionPoint{pose.axis_x_z, pose.axis_y_z, pose.axis_z_z},
  };

  AdmissionPoint const center{pose.center_x_pm, pose.center_y_pm,
                              pose.center_z_pm};
  scale.minimum_pm.fill(std::numeric_limits<double>::infinity());
  scale.maximum_pm.fill(-std::numeric_limits<double>::infinity());

  for (std::size_t axis = 0U; axis < rows.size(); ++axis) {
    auto const [x, y, z] = rows[axis];
    auto const radial = std::hypot(x, y);
    auto const add = [&](float height, float radius,
                         std::pair<double, double> projection) -> void {
      auto const [low, high] = projection;
      auto const origin = center[axis] + (z * height);
      scale.minimum_pm[axis] =
        std::min(scale.minimum_pm[axis], origin - (radius * low));
      scale.maximum_pm[axis] =
        std::max(scale.maximum_pm[axis], origin + (radius * high));
    };

    if (cone != nullptr) {
      auto const half = static_cast<float>(cone->GetHalfLengthPM());
      add(-half, static_cast<float>(cone->GetNegativeZOuterRadiusPM()),
          {radial, radial});
      add(half, static_cast<float>(cone->GetPositiveZOuterRadiusPM()),
          {radial, radial});
    } else {
      auto const pitch = 2.0 * std::numbers::pi / polygon->GetSideCount();
      auto const angle =
        std::atan2(y, x) -
        static_cast<double>(units::ToRadians(polygon->GetStartAngle()));

      // Radii are apothems. Project the closest vertex in either direction.
      auto const factor = radial / std::cos(pitch * 0.5);
      auto const high = factor * std::cos(std::remainder(angle, pitch));
      auto const low =
        factor * std::cos(std::remainder(angle + std::numbers::pi, pitch));

      for (auto const &plane : polygon->GetZProfilePM()) {
        add(static_cast<float>(plane.z_pm),
            static_cast<float>(plane.outer_radius_pm), {low, high});
      }
    }
  }
}

/*!
 * \brief Tests direct analytical children against all six World faces.
 * \param[in] volume Authored analytical shape.
 * \param[in] child Posed record with any required diagnostic samples.
 * \param[in] bounds Existing navigation scale for this occurrence.
 * \param[in] limit World half extents including the joint surface band.
 * \return True if the support or a bounded sample exceeds a face.
 */
auto OutsideWorld(GGEMSWorld::Volume const &volume, AdmissionSolid const &child,
                  SurfaceScale const &bounds, AdmissionPoint const &limit)
  -> bool {
  auto const exceeds = [&](AdmissionPoint const &point) -> bool {
    return std::abs(point[0]) > limit[0] || std::abs(point[1]) > limit[1] ||
           std::abs(point[2]) > limit[2];
  };

  if (HasProfile(volume)) {
    // A fitting cylinder proves containment. Only an uncertain root
    // needs the signed support, independent of its sibling count.
    if (!exceeds(bounds.envelope_pm)) {
      return false;
    }

    auto support = bounds;
    ProjectProfileBounds(volume, child.pose, support);

    for (std::size_t axis = 0U; axis < limit.size(); ++axis) {
      if (support.minimum_pm[axis] < -limit[axis] ||
          support.maximum_pm[axis] > limit[axis]) {
        return true;
      }
    }

    return false;
  }

  if ((child.record.kind == GGEMSAnalyticKind::Tubs ||
       child.record.kind == GGEMSAnalyticKind::Ellipsoid) &&
      exceeds(bounds.envelope_pm)) {
    return true;
  }

  return std::ranges::any_of(child.samples, [&](auto const &sample) -> bool {
    return exceeds(sample.position);
  });
}

/*!
 * \brief Projects the authored grid box before packing or navigation padding.
 * \param[in] world Source of the current rigid placement.
 * \param[in] index Physical index of a grid.
 * \return Signed bounds and absolute World envelope in picometers.
 */
auto GridSupport(GGEMSWorld const &world, std::size_t index) -> SurfaceScale {
  auto const *volume = world.GetVoxelizedVolume(index);
  auto const [center, rotation] = world.BuildVolumePose(index);
  auto const &size = volume->GetSize();

  // Keep fractional-picometer half extents for odd full sizes.
  std::array const half{
    0.5 * static_cast<double>(size[0].value),
    0.5 * static_cast<double>(size[1].value),
    0.5 * static_cast<double>(size[2].value),
  };

  std::array const rows{
    std::array{rotation.axis_x.x, rotation.axis_y.x, rotation.axis_z.x},
    std::array{rotation.axis_x.y, rotation.axis_y.y, rotation.axis_z.y},
    std::array{rotation.axis_x.z, rotation.axis_y.z, rotation.axis_z.z},
  };

  SurfaceScale scale;

  // Use the existing Box support envelope without FP32 packing or a band.
  for (std::size_t axis = 0U; axis < half.size(); ++axis) {
    auto envelope = std::abs(center[axis]);

    for (std::size_t column = 0U; column < half.size(); ++column) {
      envelope += std::abs(rows[axis][column]) * half[column];
    }

    auto const radius = envelope - std::abs(center[axis]);
    scale.envelope_pm[axis] = envelope;
    scale.minimum_pm[axis] = center[axis] - radius;
    scale.maximum_pm[axis] = center[axis] + radius;
  }
  return scale;
}

} // namespace

auto GGEMSWorld::ValidateVoxelizedVolume(std::size_t index) const -> void {
  auto const scale = GridSupport(*this, index);
  std::array const world_half{
    static_cast<double>(half_extent_pm_.x),
    static_cast<double>(half_extent_pm_.y),
    static_cast<double>(half_extent_pm_.z),
  };

  for (std::size_t axis = 0U; axis < world_half.size(); ++axis) {
    if (scale.envelope_pm[axis] > world_half[axis]) {
      throw core::GGEMSRecoverable(
        std::format("Grid ID {} outer box extends outside World.", index + 1U));
    }
  }

  static_cast<void>(BuildVoxelizedVolumeRecord(index, 0U, 0U));
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::ValidateHierarchy() const -> void {
  std::vector<std::optional<AdmissionSolid>> solids(volumes_.size());
  std::vector<SurfaceScale> bounds(volumes_.size());
  auto const world_spacing = WorldSpacingPM(half_extent_pm_);
  auto const world_tolerance = GetNavigationTolerancePM();

  for (std::size_t index = 0U; index < volumes_.size(); ++index) {
    if (auto const *mesh = GetMeshVolume(index)) {
      static_cast<void>(mesh->GetMaterial());
      auto const translated = mesh->BuildTranslatedVertices();
      if (!translated.empty()) {
        ValidateMeshShells(mesh->GetData(),
                           volumes_[index].mesh_bvh->shell_roots, translated);
      }

      auto const scale = BuildMeshSurfaceScale(
        *mesh, PackOccurrencePose(*this, index), translated);

      if (scale.envelope_pm[0] > static_cast<double>(half_extent_pm_.x) ||
          scale.envelope_pm[1] > static_cast<double>(half_extent_pm_.y) ||
          scale.envelope_pm[2] > static_cast<double>(half_extent_pm_.z)) {
        throw core::GGEMSRecoverable(
          std::format("Mesh ID {} extends outside World.", index + 1U));
      }

      RequireFeatureBands(scale, RequiredTolerancePM(scale, world_spacing));
      continue;
    }

    if (GetVoxelizedVolume(index) != nullptr) {
      ValidateVoxelizedVolume(index);
      continue;
    }

    auto const pose = PackOccurrencePose(*this, index);
    ValidateWorldContainment(index);
    auto const &volume = GetVolume(index);
    bounds[index] = std::visit(
      [&](auto const &shape) -> SurfaceScale {
        return BuildSurfaceScale(shape, pose);
      },
      volume);

    auto const tolerance = RequiredTolerancePM(bounds[index], world_spacing);
    RequireFeatureBands(bounds[index], tolerance);

    AdmissionSolid solid{
      .record = BuildAnalyticVolumeRecord(0U, index, pose, tolerance),
      .pose = pose,
      .tolerance = tolerance,
      .sides = {},
      .sections = {},
      .samples = {},
    };

    // An independent World profile needs samples only as a physical mother.
    if (!HasProfile(volume) || volumes_[index].parent_volume_id != 0U ||
        GetRepeaterGroupId(index) != 0U) {
      PrepareSamples(volume, solid);
    }

    solids[index] = std::move(solid);
  }

  AdmissionPoint const world_half{
    static_cast<float>(half_extent_pm_.x),
    static_cast<float>(half_extent_pm_.y),
    static_cast<float>(half_extent_pm_.z),
  };

  for (std::size_t index = 0U; index < solids.size(); ++index) {
    if (!solids[index]) {
      continue;
    }

    auto const &child = *solids[index];
    auto const parent_id = volumes_[index].parent_volume_id;
    bool outside = false;

    if (parent_id == 0U) {
      auto const band = child.tolerance + world_tolerance;
      outside = OutsideWorld(
        GetVolume(index), child, bounds[index],
        {world_half[0] + band, world_half[1] + band, world_half[2] + band});
    } else {
      auto &parent = *solids[parent_id - 1U];

      if (parent.samples.empty()) {
        PrepareSamples(GetVolume(parent_id - 1U), parent);
      }

      auto const band = parent.tolerance + child.tolerance;

      auto const *parent_box =
        std::get_if<GGEMSBox>(&GetVolume(parent_id - 1U));

      auto const *child_box = std::get_if<GGEMSBox>(&GetVolume(index));

      if (parent_box != nullptr && child_box != nullptr &&
          child_box->GetRotation().IsIdentity()) {
        outside =
          !IsAxisAlignedBoxInside(parent_box->GetHalfExtentPM(), *child_box);
      }

      outside =
        outside ||
        std::ranges::any_of(child.samples,
                            [&](auto const &sample) -> bool {
                              return !AdmissionContains(parent, sample.position,
                                                        band);
                            }) ||
        std::ranges::any_of(parent.samples, [&](auto const &sample) -> bool {
          // A bore boundary strictly inside the child detects filled
          // cavities that the child's own outer surface can miss.
          return sample.surface &&
                 AdmissionContains(child, sample.position, -band);
        });
    }

    if (outside) {
      throw core::GGEMSRecoverable(std::format(
        "Analytical occurrence {} protrudes outside the physical support of "
        "parent {} (containment diagnostic).",
        index + 1U, parent_id));
    }
  }

  // Admission compares only roots of the same physical expansion. Each
  // nested expansion receives its own nonzero group under a single parent.
  std::unordered_map<std::uint32_t, std::vector<std::size_t>> expansions;
  for (std::size_t second = 0U; second < solids.size(); ++second) {
    auto const group = GetRepeaterGroupId(second);
    if (group == 0U) {
      continue;
    }

    auto const &right = *solids[second];
    auto &copies = expansions[group];
    for (auto first : copies) {
      if (IntersectingBounds(*this, first, second, bounds) &&
          WitnessedPenetration(*this, first, second, *solids[first], right)) {
        throw core::GGEMSRecoverable(std::format(
          "Repeater group {} under parent {} has overlapping interiors "
          "in copies {} and {}. Check spacing and orientation.",
          group, GetParentVolumeId(second), first + 1U, second + 1U));
      }
    }
    copies.push_back(second);
  }
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildBoxRecords(std::span<std::uint32_t const> material_ids,
                                 std::size_t index) const
  -> std::vector<GGEMSBoxRecord> {
  if (index < volumes_.size()) {
    static_cast<void>(GetVolume(index));
  }

  auto const boxes = GetBoxes(index);

  if (material_ids.size() != boxes.size()) {
    throw core::GGEMSRecoverable(
      "Box Material identity count is inconsistent.");
  }

  if (boxes.empty()) {
    return {};
  }

  return {
    BuildAnalyticVolumeRecord(material_ids.front(), index).parameters.box,
  };
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildVolumePose(std::size_t index) const noexcept -> Pose {
  auto const local_pose = [this](std::size_t local_index)
    -> std::pair<std::array<double, 3U>, GGEMSRotation3D> {
    auto const read_pose = [](auto const &shape)
      -> std::pair<std::array<double, 3U>, GGEMSRotation3D> {
      auto const center = shape.GetPositionPM();
      return std::pair{
        std::array{
          static_cast<double>(center.x),
          static_cast<double>(center.y),
          static_cast<double>(center.z),
        },
        shape.GetRotation(),
      };
    };

    return std::visit(
      [&read_pose](auto const &volume)
        -> std::pair<std::array<double, 3U>, GGEMSRotation3D> {
        if constexpr (std::is_same_v<std::decay_t<decltype(volume)>, Volume>) {
          return std::visit(read_pose, volume);
        } else {
          return read_pose(volume);
        }
      },
      volumes_[local_index].volume);
  };

  auto [center, rotation] = local_pose(index);

  auto parent = volumes_[index].parent_volume_id;

  while (parent != 0U) {
    auto const [parent_center, parent_rotation] = local_pose(parent - 1U);
    auto const rotate =
      [&parent_rotation](
        std::array<double, 3U> vector) -> std::array<double, 3U> {
      return std::array{
        (parent_rotation.axis_x.x * vector[0]) +
          (parent_rotation.axis_y.x * vector[1]) +
          (parent_rotation.axis_z.x * vector[2]),
        (parent_rotation.axis_x.y * vector[0]) +
          (parent_rotation.axis_y.y * vector[1]) +
          (parent_rotation.axis_z.y * vector[2]),
        (parent_rotation.axis_x.z * vector[0]) +
          (parent_rotation.axis_y.z * vector[1]) +
          (parent_rotation.axis_z.z * vector[2]),
      };
    };

    center = rotate(center);

    for (std::size_t axis = 0U; axis < 3U; ++axis) {
      center[axis] += parent_center[axis];
    }

    auto const axis_x =
      rotate({rotation.axis_x.x, rotation.axis_x.y, rotation.axis_x.z});

    auto const axis_y =
      rotate({rotation.axis_y.x, rotation.axis_y.y, rotation.axis_y.z});

    auto const axis_z =
      rotate({rotation.axis_z.x, rotation.axis_z.y, rotation.axis_z.z});

    rotation.axis_x = {.x = axis_x[0], .y = axis_x[1], .z = axis_x[2]};
    rotation.axis_y = {.x = axis_y[0], .y = axis_y[1], .z = axis_y[2]};
    rotation.axis_z = {.x = axis_z[0], .y = axis_z[1], .z = axis_z[2]};

    parent = volumes_[parent - 1U].parent_volume_id;
  }

  return {.position_pm = center, .rotation = rotation};
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::PublishedPlacement::operator==(
  PublishedPlacement const &other) const -> bool {
  auto const equal_axis = [](auto const &left, auto const &right) -> bool {
    return left.x == right.x && left.y == right.y && left.z == right.z;
  };

  auto const &left = pose.rotation;
  auto const &right = other.pose.rotation;

  return pose.position_pm == other.pose.position_pm &&
         equal_axis(left.axis_x, right.axis_x) &&
         equal_axis(left.axis_y, right.axis_y) &&
         equal_axis(left.axis_z, right.axis_z) &&
         component_translations == other.component_translations;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildPublishedGeometry() const -> PublishedGeometry {
  PublishedGeometry placements;
  placements.reserve(volumes_.size());

  for (std::size_t index = 0U; index < volumes_.size(); ++index) {
    auto &placement = placements.emplace_back(BuildVolumePose(index));

    if (auto const *mesh = GetMeshVolume(index)) {
      auto const offsets = mesh->GetComponentTranslations();
      placement.component_translations.assign(offsets.begin(), offsets.end());
    }
  }

  return placements;
}

// -----------------------------------------------------------------------------
namespace {

/*!
 * \brief Refines nominal bounds where the navigation scale is conservative.
 * \param[in] world Source of the current analytical placement.
 * \param[in] index Physical index of the volume.
 * \param[in] pose Composed FP32 pose used for support projection.
 * \param[in,out] scale Only the diagnostic copy of the signed bounds changes.
 */
auto RefineSiblingBounds(GGEMSWorld const &world, std::size_t index,
                         GGEMSBoxPoseRecord const &pose, SurfaceScale &scale)
  -> void {
  auto const &volume = world.GetVolume(index);
  // Match authored grid faces at contact, including centers rounded by FP32.

  if (world.GetParentVolumeId(index) == 0U) {
    auto const set = [&](Position3PM center, HalfExtent3PM half) -> void {
      std::array const coordinates{center.x, center.y, center.z};
      std::array const extent{half.x, half.y, half.z};

      for (std::size_t axis = 0U; axis < coordinates.size(); ++axis) {
        auto const radius = static_cast<CoordinatePM>(extent[axis]);
        scale.minimum_pm[axis] =
          static_cast<double>(coordinates[axis] - radius);
        scale.maximum_pm[axis] =
          static_cast<double>(coordinates[axis] + radius);
      }
    };

    if (auto const *box = std::get_if<GGEMSBox>(&volume);
        box != nullptr && box->GetRotation().IsIdentity()) {
      set(box->GetPositionPM(), box->GetHalfExtentPM());
      return;
    }

    if (auto const *sphere = std::get_if<GGEMSSphere>(&volume)) {
      auto const radius = sphere->GetRadiusPM();
      set(sphere->GetPositionPM(), {.x = radius, .y = radius, .z = radius});
      return;
    }
  }

  if (HasProfile(volume)) {
    ProjectProfileBounds(volume, pose, scale);
  }
}

/*!
 * \brief Identifies one physical sibling independently of label uniqueness.
 * \param[in] world Validated source scene.
 * \param[in] index Physical index in the scene.
 * \return Optional display name, volume family and one-based ID.
 */
auto DescribeSibling(GGEMSWorld const &world, std::size_t index)
  -> std::string {
  auto const describe = [index](auto const &shape,
                                std::string_view family) -> std::string {
    auto const &name = shape.GetName();
    return std::format("{} ({}, ID {})", name.empty() ? "Unnamed" : name,
                       family, index + 1U);
  };

  if (auto const *mesh = world.GetMeshVolume(index)) {
    return describe(*mesh, "mesh");
  }

  if (auto const *grid = world.GetVoxelizedVolume(index)) {
    return describe(*grid, "grid");
  }

  auto const &volume = world.GetVolume(index);
  return std::visit(
    [&](auto const &shape) -> std::string {
      using Shape = std::remove_cvref_t<decltype(shape)>;
      if constexpr (std::is_same_v<Shape, GGEMSBox>) {
        return describe(shape, "Box");
      } else if constexpr (std::is_same_v<Shape, GGEMSSphere>) {
        return describe(shape, "Sphere");
      } else if constexpr (std::is_same_v<Shape, GGEMSTubs>) {
        return describe(shape, "Tubs");
      } else if constexpr (std::is_same_v<Shape, GGEMSEllipsoid>) {
        return describe(shape, "Ellipsoid");
      } else if constexpr (std::is_same_v<Shape, GGEMSTrd>) {
        return describe(shape, "Trd");
      } else if constexpr (std::is_same_v<Shape, GGEMSTrap>) {
        return describe(shape, "Trap");
      } else if constexpr (std::is_same_v<Shape, GGEMSCons>) {
        return describe(shape, "Cons");
      } else {
        return describe(shape, "Polyhedra");
      }
    },
    volume);
}

/*! \brief Counts competing instances of one authored pair. */
struct OverlapGroup {
  /*! \brief Representative first physical index. */
  std::size_t first{};

  /*! \brief Its competing sibling's physical index. */
  std::size_t second{};

  /*! \brief Number of affected physical pairs. */
  std::size_t count{};

  /*! \brief True if the representative pair has a physical witness. */
  bool penetration{};
};

/*!
 * \brief Identifies copies sharing outgoing declarations and one parent.
 * \param[in] world Validated source of physical placements.
 * \param[in] index Zero-based placement index.
 * \return First physical ID of the expansion or the singleton's own ID.
 */
auto ExpansionRoot(GGEMSWorld const &world, std::size_t index)
  -> std::uint32_t {
  auto const group = world.GetRepeaterGroupId(index);

  return group != 0U ? group : static_cast<std::uint32_t>(index + 1U);
}

/*! \brief Current sibling collections and on-demand analytical evidence. */
struct OverlapScan {
  /*! \brief Physical indices or expansion root IDs in insertion order. */
  using Indices = std::vector<std::size_t>;

  /*! \brief Physical indices keyed by first root ID, including singletons. */
  std::vector<Indices> expansions;

  /*! \brief Expansion roots keyed by physical parent ID. */
  std::vector<Indices> siblings;

  /*! \brief Expansion roots keyed by the captured authoring identity. */
  std::vector<Indices> authored;

  /*! \brief Unpadded support in physical order. */
  std::vector<SurfaceScale> bounds;

  /*! \brief Samples only for analytical candidates with no ordering. */
  std::unordered_map<std::size_t, AdmissionSolid> solids;
};

/*!
 * \brief Skips intra-group comparisons already settled during validation.
 * \param[in] world Validated source scene.
 * \param[in] scan Current physical expansions.
 * \param[in] root First VolumeID of a group.
 * \return True for singletons and groups checked by box or ball separation.
 */
auto ResolvedExpansion(GGEMSWorld const &world, OverlapScan const &scan,
                       std::size_t root) -> bool {
  if (scan.expansions[root].size() == 1U) {
    return true;
  }

  auto const &volume = world.GetVolume(root - 1U);

  return std::holds_alternative<GGEMSBox>(volume) ||
         std::holds_alternative<GGEMSSphere>(volume);
}

/*!
 * \brief Gathers only direct competitors and their signed support.
 * \param[in] world Source of the current rigid poses and OBJ offsets.
 * \return Host-only collections keyed by physical and authored IDs.
 */
auto BuildOverlapScan(GGEMSWorld const &world) -> OverlapScan {
  auto const count = world.GetVolumeCount();
  OverlapScan scan;
  scan.expansions.resize(count + 1U);
  scan.siblings.resize(count + 1U);
  scan.authored.resize(count + 1U);
  scan.bounds.resize(count);

  for (std::size_t index = 0U; index < count; ++index) {
    auto const root = ExpansionRoot(world, index);

    if (scan.expansions[root].empty()) {
      scan.siblings[world.GetParentVolumeId(index)].push_back(root);
      scan.authored[world.GetAuthoredGroupId(index)].push_back(root);
    }

    scan.expansions[root].push_back(index);
  }

  for (std::size_t index = 0U; index < count; ++index) {
    if (scan.siblings[world.GetParentVolumeId(index)].size() == 1U &&
        ResolvedExpansion(world, scan, ExpansionRoot(world, index))) {
      continue;
    }

    auto &scale = scan.bounds[index];

    if (world.GetVoxelizedVolume(index) != nullptr) {
      scale = GridSupport(world, index);
      continue;
    }

    auto const pose = PackOccurrencePose(world, index);

    if (auto const *mesh = world.GetMeshVolume(index)) {
      scale =
        BuildMeshSurfaceScale(*mesh, pose, mesh->BuildTranslatedVertices());
      continue;
    }

    scale = std::visit(
      [&](auto const &shape) -> SurfaceScale {
        return BuildSurfaceScale(shape, pose);
      },
      world.GetVolume(index));
    RefineSiblingBounds(world, index, pose, scale);
  }

  return scan;
}

/*!
 * \brief Reuses samples when several conflicts involve the same solid.
 * \param[in] world Source of analytical predicates.
 * \param[in,out] scan Current support and cached samples.
 * \param[in] index Zero-based physical index of an analytical occurrence.
 * \return Analytical evidence for the current placement.
 */
auto DiagnosticSolid(GGEMSWorld const &world, OverlapScan &scan,
                     std::size_t index) -> AdmissionSolid const & {
  auto [it, inserted] = scan.solids.try_emplace(index);

  if (inserted) {
    auto &value = it->second;
    value.record = world.BuildAnalyticVolumeRecord(0U, index);
    value.pose = PackOccurrencePose(world, index);
    value.tolerance = RequiredTolerancePM(
      scan.bounds[index], WorldSpacingPM(world.GetHalfExtentPM()));
    PrepareSamples(world.GetVolume(index), value);
  }

  return it->second;
}

/*!
 * \brief Accumulates one sibling comparison per unordered physical pair.
 * \param[in] world Validated scene with its compiled priority graph.
 * \param[in,out] scan Current placement collections and samples.
 * \param[in] left First physical expansion root ID.
 * \param[in] right Second root ID, possibly the same for uncertain copies.
 * \param[in,out] groups Conflicts for the current authored identity.
 */
auto CompareExpansions(GGEMSWorld const &world, OverlapScan &scan,
                       std::size_t left, std::size_t right,
                       std::map<std::uint32_t, OverlapGroup> &groups) -> void {
  bool checked = !world.HasPriorities() || left == right;

  for (auto first : scan.expansions[left]) {
    for (auto second : scan.expansions[right]) {
      if ((left == right && first >= second) ||
          !IntersectingBounds(world, first, second, scan.bounds)) {
        continue;
      }

      // All copies in this physical expansion share declarations and a
      // parent. An individual copy cannot be a distinct priority target.
      if (!checked) {
        if (detail::OrderedPair(world, first, second)) {
          return;
        }

        checked = true;
      }

      auto &group = groups[world.GetAuthoredGroupId(second)];
      ++group.count;

      if (group.penetration) {
        continue;
      }

      group.first = first;
      group.second = second;

      if (left != right && IsAnalytical(world, first) &&
          IsAnalytical(world, second)) {
        group.penetration = WitnessedPenetration(
          world, first, second, DiagnosticSolid(world, scan, first),
          DiagnosticSolid(world, scan, second));
      }
    }
  }
}

/*!
 * \brief Describes the evidence and remedy for one affected authored pair.
 * \param[in] world Source of presentation labels and physical IDs.
 * \param[in] group Nonempty set of unordered bounds intersections.
 * \return One warning with a representative physical pair.
 */
auto OverlapMessage(GGEMSWorld const &world, OverlapGroup const &group)
  -> std::string {
  auto const copies_of_one =
    ExpansionRoot(world, group.first) == ExpansionRoot(world, group.second);

  return std::format(
    "Bounding boxes overlap for {} and {}. {} {} affected. {} "
    "{} Navigation may miss a boundary or report an ambiguous owner.",
    DescribeSibling(world, group.first), DescribeSibling(world, group.second),
    group.count, group.count == 1U ? "pair" : "pairs",
    group.penetration ? "Physical penetration detected." : "Possible overlap.",
    copies_of_one
      ? "Check repeater spacing and orientation. Priority cannot repair a "
        "repeater."
      : "No priority orders this pair. Check placement. For intentional "
        "overlap, declare higher.set_priority_over(lower) before attaching "
        "the higher volume.");
}

} // namespace

auto detail::BuildOverlapWarnings(GGEMSWorld const &world)
  -> std::vector<std::string> {
  auto scan = BuildOverlapScan(world);
  constexpr std::size_t k_detail_limit = 8U;
  std::vector<std::string> messages;
  std::size_t omitted{};

  for (auto const &roots : scan.authored) {
    // Finish one authored identity at a time, keeping at most one row.
    std::map<std::uint32_t, OverlapGroup> groups;

    for (auto left : roots) {
      auto const parent = world.GetParentVolumeId(left - 1U);
      auto const id = world.GetAuthoredGroupId(left - 1U);
      for (auto right : scan.siblings[parent]) {
        auto const key = world.GetAuthoredGroupId(right - 1U);

        if (key < id || (key == id && left > right) ||
            (left == right && ResolvedExpansion(world, scan, left))) {
          continue;
        }

        CompareExpansions(world, scan, left, right, groups);
      }
    }

    for (auto const &[key, group] : groups) {
      if (messages.size() == k_detail_limit) {
        ++omitted;
        continue;
      }

      messages.push_back(OverlapMessage(world, group));
    }
  }

  if (omitted != 0U) {
    messages.push_back(std::format("{} additional overlap groups omitted. "
                                   "Check sibling placements and priorities.",
                                   omitted));
  }

  return messages;
} // namespace

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildBoxPoseRecord(std::size_t index) const
  -> std::optional<GGEMSBoxPoseRecord> {
  if (index >= volumes_.size() ||
      std::holds_alternative<GGEMSSphere>(GetVolume(index))) {
    return std::nullopt;
  }

  return PackOccurrencePose(*this, index);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildAnalyticAuxiliaryData(std::size_t index) const
  -> std::vector<std::byte> {
  if (index >= volumes_.size()) {
    return {};
  }

  if (auto const *solid = std::get_if<GGEMSPolyhedra>(&GetVolume(index))) {
    auto data = detail::BuildPolyhedraData(*solid);
    auto const pose = PackOccurrencePose(*this, index);
    std::memcpy(data.data(), &pose, sizeof(pose));

    return data;
  }

  auto const pose = BuildBoxPoseRecord(index);

  if (!pose) {
    return {};
  }

  std::vector<std::byte> data(sizeof(GGEMSBoxPoseRecord));
  std::memcpy(data.data(), &*pose, sizeof(GGEMSBoxPoseRecord));

  return data;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetVolumeCount() const noexcept -> std::size_t {
  return volumes_.size();
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetRepeaterGroupId(std::size_t index) const noexcept
  -> std::uint32_t {
  return volumes_[index].repeater_group_id;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetRepeaterRecipeId(std::size_t index) const noexcept
  -> std::uint32_t {
  return volumes_[index].repeater_recipe_id;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetAuthoredGroupId(std::size_t index) const noexcept
  -> std::uint32_t {
  return volumes_[index].authored_group_id;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetAuthoredRecipe(std::size_t index) const noexcept
  -> detail::GGEMSVolumeRecipe const * {
  auto const group = std::ranges::find(
    authored_groups_, GetAuthoredGroupId(index), &AuthoredGroup::first_root_id);
  return group != authored_groups_.end() ? group->recipe.get() : nullptr;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetVolume(std::size_t index) const -> Volume const & {
  auto const *volume = std::get_if<Volume>(&volumes_[index].volume);

  if (volume == nullptr) {
    throw core::GGEMSRecoverable(
      "Imported volumes have no analytical shape record.");
  }

  return *volume;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::CountBoundaryEvents() const noexcept -> std::uint64_t {
  std::uint64_t count = 1ULL;

  for (auto const &occurrence : volumes_) {
    if (auto const *volume = std::get_if<Volume>(&occurrence.volume)) {
      count += std::visit(
        [](auto const &shape) -> std::uint64_t {
          return ShapeBoundaryEvents(shape);
        },
        *volume);
    } else if (auto const *mesh = std::get_if<GGEMSMesh>(&occurrence.volume)) {
      // Each transverse triangle contributes at most one crossing of a straight
      // ray.
      count += mesh->GetData().triangles.size();
    } else {
      auto const &dimensions =
        std::get<GGEMSVoxelizedVolume>(occurrence.volume).GetDimensions();

      for (auto const dimension : dimensions) {
        if (dimension > std::numeric_limits<std::uint32_t>::max()) {
          return static_cast<std::uint64_t>(
                   std::numeric_limits<std::uint32_t>::max()) +
                 1ULL;
        }
      }

      count += static_cast<std::uint64_t>(dimensions[0]) +
               static_cast<std::uint64_t>(dimensions[1]) +
               static_cast<std::uint64_t>(dimensions[2]) - 1ULL;
    }

    if (count > std::numeric_limits<std::uint32_t>::max()) {
      return count;
    }
  }

  return count;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildAuxiliaryLayout(bool prepare_bounds) const
  -> AuxiliaryLayout {
  AuxiliaryLayout layout;
  auto const world_spacing = WorldSpacingPM(half_extent_pm_);

  if (volumes_.size() > 1U || GetVoxelizedVolume(0U) != nullptr ||
      GetMeshVolume(0U) != nullptr) {
    layout.byte_count = volumes_.size() * sizeof(GGEMSAnalyticOccurrenceRecord);
  }

  if (HasPriorities()) {
    layout.byte_count += volumes_.size() * sizeof(GGEMSPriorityRecord);
  }

  layout.occurrences.reserve(volumes_.size());
  layout.profile_offsets.resize(volumes_.size());
  std::uint32_t analytic_index = 0U;
  std::uint32_t voxelized_index = 0U;
  std::uint32_t mesh_index = 0U;

  for (std::size_t index = 0U; index < volumes_.size(); ++index) {
    GGEMSAnalyticOccurrenceRecord occurrence{
      .parent_volume_id = volumes_[index].parent_volume_id,
    };

    if (auto const *mesh = GetMeshVolume(index)) {
      occurrence.family = GGEMSOccurrenceFamily::Mesh;
      occurrence.record_index = mesh_index++;
      occurrence.auxiliary_offset =
        static_cast<std::uint32_t>(layout.byte_count);
      layout.byte_count += sizeof(GGEMSMeshOccurrenceRecord);

      if (layout.mesh_assets
            .try_emplace(mesh->GetAssetIdentity(), index, layout.byte_count)
            .second) {
        layout.byte_count +=
          MeshBVHPackedSize(mesh->GetData(), *volumes_[index].mesh_bvh);
      }

      if (prepare_bounds) {
        auto &placement = layout.mesh_placements.emplace_back();
        placement.translated = mesh->BuildTranslatedVertices();

        auto const scale = BuildMeshSurfaceScale(
          *mesh, PackOccurrencePose(*this, index), placement.translated);
        placement.tolerance_pm =
          SetOccurrenceBounds(occurrence, scale, world_spacing);
      }
    } else if (GetVoxelizedVolume(index) != nullptr) {
      occurrence.family = GGEMSOccurrenceFamily::Voxelized;
      occurrence.record_index = voxelized_index++;

      if (prepare_bounds && HasPriorities()) {
        static_cast<void>(
          BuildVoxelizedVolumeRecord(index, 0U, 0U, &occurrence));
      }
    } else {
      occurrence.record_index = analytic_index++;

      if (prepare_bounds) {
        auto const pose = PackOccurrencePose(*this, index);
        auto const scale = std::visit(
          [&](auto const &shape) -> SurfaceScale {
            return BuildSurfaceScale(shape, pose);
          },
          GetVolume(index));
        SetOccurrenceBounds(occurrence, scale, world_spacing);
      }

      if (!std::holds_alternative<GGEMSSphere>(GetVolume(index))) {
        occurrence.auxiliary_offset =
          static_cast<std::uint32_t>(layout.byte_count);
        layout.byte_count += sizeof(GGEMSBoxPoseRecord);
      }
    }

    layout.occurrences.push_back(occurrence);
  }

  std::uint32_t first_world_child = 0U;

  for (std::size_t reverse = volumes_.size(); reverse > 0U; --reverse) {
    auto &occurrence = layout.occurrences[reverse - 1U];
    auto &first_child =
      occurrence.parent_volume_id == 0U
        ? first_world_child
        : layout.occurrences[occurrence.parent_volume_id - 1U].first_child_id;
    occurrence.next_sibling_id = first_child;
    first_child = static_cast<std::uint32_t>(reverse);
  }

  AppendPolyhedraProfiles(layout);

  ReserveSiblingBVH(layout.occurrences, first_world_child, layout.byte_count);

  for (auto const &parent : layout.occurrences) {
    ReserveSiblingBVH(layout.occurrences, parent.first_child_id,
                      layout.byte_count);
  }

  if (layout.byte_count > std::numeric_limits<std::uint32_t>::max()) {
    throw core::GGEMSRecoverable(
      "Analytical auxiliary data exceeds the 32-bit byte-offset domain.");
  }

  if (HasPriorities()) {
    AppendPriorityProfiles(layout, prepare_bounds);
  }

  return layout;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::AppendPolyhedraProfiles(AuxiliaryLayout &layout) const
  -> void {
  for (std::size_t index = 0U; index < volumes_.size(); ++index) {
    if (!std::holds_alternative<Volume>(volumes_[index].volume)) {
      continue;
    }

    auto const *shape = std::get_if<GGEMSPolyhedra>(&GetVolume(index));

    if (shape == nullptr) {
      continue;
    }

    for (auto const source : layout.profile_sources) {
      auto const &candidate = std::get<GGEMSPolyhedra>(GetVolume(source));

      if (SamePolyhedraProfile(*shape, candidate)) {
        layout.profile_offsets[index] = layout.profile_offsets[source];
        break;
      }
    }

    if (layout.profile_offsets[index] != 0U) {
      continue;
    }

    layout.profile_offsets[index] =
      static_cast<std::uint32_t>(layout.byte_count);
    layout.byte_count += (static_cast<std::size_t>(shape->GetSideCount()) *
                          sizeof(GGEMSPolyhedraSideRecord)) +
                         ((shape->GetZProfilePM().size() - 1U) *
                          sizeof(GGEMSPolyhedraSectionRecord));
    layout.profile_sources.push_back(index);
  }
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetMeshVolume(std::size_t index) const noexcept
  -> GGEMSMesh const * {
  return index < volumes_.size()
           ? std::get_if<GGEMSMesh>(&volumes_[index].volume)
           : nullptr;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetVoxelizedVolume(std::size_t index) const noexcept
  -> GGEMSVoxelizedVolume const * {
  return index < volumes_.size()
           ? std::get_if<GGEMSVoxelizedVolume>(&volumes_[index].volume)
           : nullptr;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildOccurrenceRecords() const
  -> std::vector<GGEMSAnalyticOccurrenceRecord> {
  return BuildAuxiliaryLayout(true).occurrences;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildAnalyticDeviceRecords(
  std::span<std::uint32_t const> material_ids) const
  -> std::vector<GGEMSAnalyticVolumeRecord> {
  auto const analytic_count = static_cast<std::size_t>(std::count_if(
    volumes_.begin(), volumes_.end(), [](Occurrence const &occurrence) -> bool {
      return std::holds_alternative<Volume>(occurrence.volume);
    }));

  if (material_ids.size() != analytic_count) {
    throw core::GGEMSRecoverable(
      "Analytical Material identity count is inconsistent.");
  }

  if (volumes_.empty()) {
    return {GGEMSAnalyticVolumeRecord{}};
  }

  if (analytic_count == 0U) {
    return {};
  }

  auto const layout = BuildAuxiliaryLayout(false);
  std::vector<GGEMSAnalyticVolumeRecord> records;
  records.reserve(analytic_count);

  for (std::size_t index = 0U; index < volumes_.size(); ++index) {
    if (!std::holds_alternative<Volume>(volumes_[index].volume)) {
      continue;
    }

    auto record =
      BuildAnalyticVolumeRecord(material_ids[records.size()], index);

    if (record.kind == GGEMSAnalyticKind::Polyhedra) {
      record.parameters.polyhedra.profile_offset_bytes =
        layout.profile_offsets[index] -
        layout.occurrences[index].auxiliary_offset;
    }

    records.push_back(record);
  }

  return records;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildVoxelizedVolumeRecord(
  std::size_t index, std::uint64_t label_offset, std::uint32_t palette_offset,
  GGEMSAnalyticOccurrenceRecord *bounds) const -> GGEMSVoxelizedVolumeRecord {
  auto const &volume = *GetVoxelizedVolume(index);
  auto const &dimensions = volume.GetDimensions();

  for (auto const dimension : dimensions) {
    if (dimension > std::numeric_limits<std::uint32_t>::max()) {
      throw core::GGEMSRecoverable(
        "Voxel grid dimension exceeds the 32-bit device domain.");
    }
  }

  auto const &spacing = volume.GetSpacing();
  auto const &size = volume.GetSize();

  GGEMSVoxelizedVolumeRecord record{
    .pose = PackOccurrencePose(*this, index),
    .dimension_x = static_cast<std::uint32_t>(dimensions[0]),
    .dimension_y = static_cast<std::uint32_t>(dimensions[1]),
    .dimension_z = static_cast<std::uint32_t>(dimensions[2]),
    .volume_id = static_cast<std::uint32_t>(index) + 1U,
    .spacing_x_pm = static_cast<float>(spacing[0].value),
    .spacing_y_pm = static_cast<float>(spacing[1].value),
    .spacing_z_pm = static_cast<float>(spacing[2].value),
    .half_extent_x_pm =
      static_cast<float>(0.5 * static_cast<double>(size[0].value)),
    .half_extent_y_pm =
      static_cast<float>(0.5 * static_cast<double>(size[1].value)),
    .half_extent_z_pm =
      static_cast<float>(0.5 * static_cast<double>(size[2].value)),
    .palette_offset = palette_offset,
    .material_label_offset = label_offset,
  };

  std::array<double, 3U> const half{
    record.half_extent_x_pm,
    record.half_extent_y_pm,
    record.half_extent_z_pm,
  };

  auto const &pose = record.pose;

  std::array<double, 3U> const center{
    pose.center_x_pm,
    pose.center_y_pm,
    pose.center_z_pm,
  };

  std::array const rows{
    std::array{pose.axis_x_x, pose.axis_y_x, pose.axis_z_x},
    std::array{pose.axis_x_y, pose.axis_y_y, pose.axis_z_y},
    std::array{pose.axis_x_z, pose.axis_y_z, pose.axis_z_z},
  };

  SurfaceScale scale{
    .minimum_half_extent_pm =
      0.5 * static_cast<double>(std::min(
              {record.spacing_x_pm, record.spacing_y_pm, record.spacing_z_pm})),
    .local_scale_pm = static_cast<float>(std::max({half[0], half[1], half[2]})),
  };

  for (std::size_t axis = 0U; axis < half.size(); ++axis) {
    scale.envelope_pm[axis] = std::abs(center[axis]);

    for (std::size_t column = 0U; column < half.size(); ++column) {
      scale.envelope_pm[axis] += std::abs(rows[axis][column]) * half[column];
    }

    if (bounds != nullptr) {
      auto const radius = scale.envelope_pm[axis] - std::abs(center[axis]);
      scale.minimum_pm[axis] = center[axis] - radius;
      scale.maximum_pm[axis] = center[axis] + radius;
      scale.band_projection[axis] = std::abs(rows[axis][0]) +
                                    std::abs(rows[axis][1]) +
                                    std::abs(rows[axis][2]);
    }
  }

  auto const world_spacing = WorldSpacingPM(half_extent_pm_);
  record.tolerance_pm = bounds != nullptr
                          ? SetOccurrenceBounds(*bounds, scale, world_spacing)
                          : RequiredTolerancePM(scale, world_spacing);

  RequireFeatureBands(scale, record.tolerance_pm);

  return record;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildVoxelizedDeviceData(
  std::span<std::uint32_t const> palette_material_ids) const
  -> GGEMSVoxelizedSceneData {
  auto const layout =
    voxel_layout_.empty() ? VoxelLayout{} : voxel_layout_.back();

  if (palette_material_ids.size() != layout.palette_end) {
    throw core::GGEMSRecoverable("Voxel palette Material identities do not fit "
                                 "the device palette domain.");
  }

  GGEMSVoxelizedSceneData data;
  data.records = BuildVoxelizedVolumeRecords();
  data.material_labels.reserve(layout.label_end);
  data.material_ids.assign(palette_material_ids.begin(),
                           palette_material_ids.end());

  for (auto const &grid : voxel_layout_) {
    auto const &volume = *GetVoxelizedVolume(grid.index);
    if (grid.packed) {
      auto const base = data.material_labels.size();
      data.material_labels.resize(grid.label_end);
      PackVoxelLabels(volume, std::span{data.material_labels}.subspan(base));
    } else {
      auto const labels = volume.GetMaterialLabels();
      data.material_labels.insert(data.material_labels.end(), labels.begin(),
                                  labels.end());
    }
  }

  return data;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildVoxelizedVolumeRecords() const
  -> std::vector<GGEMSVoxelizedVolumeRecord> {
  std::vector<GGEMSVoxelizedVolumeRecord> records;
  records.reserve(voxel_layout_.size());
  std::uint64_t label_offset{};
  std::uint32_t palette_offset{};

  for (auto const &grid : voxel_layout_) {
    auto const tag = grid.packed ? k_packed_grid : 0U;
    records.push_back(BuildVoxelizedVolumeRecord(grid.index, label_offset | tag,
                                                 palette_offset));
    label_offset = grid.label_end;
    palette_offset = grid.palette_end;
  }

  return records;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildAnalyticAuxiliaryBuffer(
  std::span<std::uint32_t const> mesh_material_ids) const
  -> std::vector<std::byte> {
  if (mesh_material_ids.size() !=
      static_cast<std::size_t>(
        std::ranges::count_if(volumes_, [](Occurrence const &entry) -> bool {
          return std::holds_alternative<GGEMSMesh>(entry.volume);
        }))) {
    throw core::GGEMSRecoverable(
      "Mesh Material identity count is inconsistent.");
  }

  if (volumes_.size() <= 1U && GetVoxelizedVolume(0U) == nullptr &&
      GetMeshVolume(0U) == nullptr) {

    return BuildAnalyticAuxiliaryData();
  }

  auto const layout = BuildAuxiliaryLayout(true);
  std::vector<std::byte> data(layout.byte_count);
  std::memcpy(data.data(), layout.occurrences.data(),
              layout.occurrences.size() *
                sizeof(GGEMSAnalyticOccurrenceRecord));

  if (HasPriorities()) {
    auto const records = std::as_bytes(std::span{layout.priority_records});
    auto const targets = std::as_bytes(std::span{layout.priority_targets});
    auto const offset =
      layout.occurrences.size() * sizeof(GGEMSAnalyticOccurrenceRecord);
    auto const buffer = std::span{data};
    std::ranges::copy(records, buffer.subspan(offset, records.size()).begin());
    std::ranges::copy(targets, buffer.last(targets.size()).begin());
  }

  for (std::size_t index = 0U; index < volumes_.size(); ++index) {
    if (layout.occurrences[index].sibling_bvh_offset != 0U) {
      PackSiblingBVH(layout.occurrences, static_cast<std::uint32_t>(index + 1U),
                     data);
    }

    if (auto const *mesh = GetMeshVolume(index)) {
      auto const &link = layout.occurrences[index];
      auto const [source, offset] =
        layout.mesh_assets.at(mesh->GetAssetIdentity());

      auto const &placement = layout.mesh_placements[link.record_index];
      GGEMSMeshOccurrenceRecord const record{
        .pose = PackOccurrencePose(*this, index),
        .tolerance_pm = placement.tolerance_pm,
        .material_id = mesh_material_ids[link.record_index],
        .asset_offset = static_cast<std::uint32_t>(offset),
      };

      std::memcpy(data.data() + link.auxiliary_offset, &record, sizeof(record));

      if (index == source) {
        auto const &bvh = *volumes_[index].mesh_bvh;
        auto const &mesh_data = mesh->GetData();
        PackMeshBVH(mesh_data, bvh, std::span{data}.subspan(offset),
                    placement.translated);
      }

      continue;
    }

    if (GetVoxelizedVolume(index) != nullptr) {
      continue;
    }

    if (auto const pose = BuildBoxPoseRecord(index)) {
      std::memcpy(data.data() + layout.occurrences[index].auxiliary_offset,
                  &*pose, sizeof(GGEMSBoxPoseRecord));
    }
  }

  for (auto const source : layout.profile_sources) {
    auto const profile =
      detail::BuildPolyhedraData(std::get<GGEMSPolyhedra>(GetVolume(source)));
    std::memcpy(data.data() + layout.profile_offsets[source],
                profile.data() + sizeof(GGEMSBoxPoseRecord),
                profile.size() - sizeof(GGEMSBoxPoseRecord));
  }

  return data;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetHalfExtentPM() const noexcept -> HalfExtent3PM {
  return half_extent_pm_;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetLowerCornerPM() const noexcept -> Position3PM {
  return Position3PM{
    .x = -static_cast<CoordinatePM>(half_extent_pm_.x),
    .y = -static_cast<CoordinatePM>(half_extent_pm_.y),
    .z = -static_cast<CoordinatePM>(half_extent_pm_.z),
  };
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetUpperCornerPM() const noexcept -> Position3PM {
  return Position3PM{
    .x = static_cast<CoordinatePM>(half_extent_pm_.x),
    .y = static_cast<CoordinatePM>(half_extent_pm_.y),
    .z = static_cast<CoordinatePM>(half_extent_pm_.z),
  };
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::Contains(Position3PM position) const noexcept -> bool {
  Position3PM const lower = GetLowerCornerPM();
  Position3PM const upper = GetUpperCornerPM();

  return position.x >= lower.x && position.x <= upper.x &&
         position.y >= lower.y && position.y <= upper.y &&
         position.z >= lower.z && position.z <= upper.z;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildRecord() const -> GGEMSWorldRecord {
  std::uint32_t depth = 0U;
  std::uint32_t voxelized_count = 0U;

  for (std::size_t index = 0U; index < volumes_.size(); ++index) {
    depth = std::max(
      depth, GetOccurrenceDepth(static_cast<std::uint32_t>(index) + 1U));
    voxelized_count += GetVoxelizedVolume(index) != nullptr ? 1U : 0U;
  }

  return {
    .half_extent_x_pm = static_cast<float>(half_extent_pm_.x),
    .half_extent_y_pm = static_cast<float>(half_extent_pm_.y),
    .half_extent_z_pm = static_cast<float>(half_extent_pm_.z),
    .tolerance_pm = GetNavigationTolerancePM(),
    .occurrence_count = static_cast<std::uint32_t>(volumes_.size()),
    .max_boundary_events = static_cast<std::uint32_t>(CountBoundaryEvents()),
    .hierarchy_depth = depth,
    .voxelized_count = voxelized_count,
  };
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetMaterial() const -> core::materials::GGEMSMaterial const & {
  if (!material_) {
    throw core::GGEMSRecoverable("World material is not set.");
  }

  return *material_;
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetBoxes(std::size_t index) const noexcept
  -> std::span<GGEMSBox const> {
  if (index >= volumes_.size()) {
    return {};
  }

  auto const *volume = std::get_if<Volume>(&volumes_[index].volume);
  auto const *box = volume != nullptr ? std::get_if<GGEMSBox>(volume) : nullptr;

  return box != nullptr ? std::span<GGEMSBox const>{box, 1U}
                        : std::span<GGEMSBox const>{};
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::GetVolumeMaterial(std::size_t index) const
  -> core::materials::GGEMSMaterial const * {
  if (index >= volumes_.size()) {
    return nullptr;
  }

  if (auto const *mesh = GetMeshVolume(index)) {
    return &mesh->GetMaterial();
  }

  if (std::holds_alternative<GGEMSVoxelizedVolume>(volumes_[index].volume)) {
    throw core::GGEMSRecoverable(
      "Voxelized volumes have voxel-local Materials, not a single Material.");
  }

  return std::visit(
    [](auto const &volume) -> core::materials::GGEMSMaterial const * {
      return &volume.GetMaterial();
    },
    GetVolume(index));
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildAnalyticVolumeRecord(std::uint32_t material_id,
                                           std::size_t index) const
  -> GGEMSAnalyticVolumeRecord {
  if (index >= volumes_.size()) {
    return {};
  }

  auto const pose = PackOccurrencePose(*this, index);

  auto const tolerance = std::visit(
    [&](auto const &shape) -> float {
      return RequiredTolerancePM(BuildSurfaceScale(shape, pose),
                                 WorldSpacingPM(half_extent_pm_));
    },
    GetVolume(index));

  return BuildAnalyticVolumeRecord(material_id, index, pose, tolerance);
}

// -----------------------------------------------------------------------------

auto GGEMSWorld::BuildAnalyticVolumeRecord(std::uint32_t material_id,
                                           std::size_t index,
                                           GGEMSBoxPoseRecord const &pose,
                                           float tolerance) const
  -> GGEMSAnalyticVolumeRecord {
  auto const &volume = GetVolume(index);
  auto const volume_id = static_cast<std::uint32_t>(index) + 1U;

  if (auto const *box = std::get_if<GGEMSBox>(&volume)) {
    auto const half = box->GetHalfExtentPM();
    return {
      .kind = GGEMSAnalyticKind::Box,
      .parameters =
        {
          .box =
            {
              .half_extent_x_pm = static_cast<float>(half.x),
              .half_extent_y_pm = static_cast<float>(half.y),
              .half_extent_z_pm = static_cast<float>(half.z),
              .volume_id = volume_id,
              .material_id = material_id,
              .tolerance_pm = tolerance,
            },
        },
    };
  }

  if (auto const *sphere = std::get_if<GGEMSSphere>(&volume)) {
    return {
      .kind = GGEMSAnalyticKind::Sphere,
      .parameters =
        {
          .sphere =
            {
              .center_x_pm = pose.center_x_pm,
              .center_y_pm = pose.center_y_pm,
              .center_z_pm = pose.center_z_pm,
              .radius_pm = static_cast<float>(sphere->GetRadiusPM()),
              .volume_id = volume_id,
              .material_id = material_id,
              .tolerance_pm = tolerance,
            },
        },
    };
  }

  if (auto const *tubs = std::get_if<GGEMSTubs>(&volume)) {
    return {
      .kind = GGEMSAnalyticKind::Tubs,
      .parameters =
        {
          .tubs =
            {
              .outer_radius_pm = static_cast<float>(tubs->GetOuterRadiusPM()),
              .inner_radius_pm = static_cast<float>(tubs->GetInnerRadiusPM()),
              .half_length_pm = static_cast<float>(tubs->GetHalfLengthPM()),
              .volume_id = volume_id,
              .material_id = material_id,
              .tolerance_pm = tolerance,
            },
        },
    };
  }

  if (auto const *ellipsoid = std::get_if<GGEMSEllipsoid>(&volume)) {
    auto const axes = ellipsoid->GetSemiAxesPM();
    return {
      .kind = GGEMSAnalyticKind::Ellipsoid,
      .parameters =
        {
          .ellipsoid =
            {
              .semi_axis_x_pm = static_cast<float>(axes.x),
              .semi_axis_y_pm = static_cast<float>(axes.y),
              .semi_axis_z_pm = static_cast<float>(axes.z),
              .volume_id = volume_id,
              .material_id = material_id,
              .tolerance_pm = tolerance,
            },
        },
    };
  }

  if (auto const *solid = std::get_if<GGEMSPolyhedra>(&volume)) {
    return {
      .kind = GGEMSAnalyticKind::Polyhedra,
      .parameters =
        {
          .polyhedra =
            {
              .side_count = solid->GetSideCount(),
              .section_count =
                static_cast<std::uint32_t>(solid->GetZProfilePM().size() - 1U),
              .volume_id = volume_id,
              .material_id = material_id,
              .tolerance_pm = tolerance,
            },
        },
    };
  }

  if (auto const *cons = std::get_if<GGEMSCons>(&volume)) {
    auto record = detail::BuildConsRecord(*cons);
    record.volume_id = volume_id;
    record.material_id = material_id;
    record.tolerance_pm = tolerance;
    return {.kind = GGEMSAnalyticKind::Cons, .parameters = {.cons = record}};
  }

  if (auto const *trd = std::get_if<GGEMSTrd>(&volume)) {
    auto record = detail::BuildPlanarRecord(*trd);
    record.volume_id = volume_id;
    record.material_id = material_id;
    record.tolerance_pm = tolerance;
    return {.kind = GGEMSAnalyticKind::Trd, .parameters = {.planar = record}};
  }

  if (auto const *trap = std::get_if<GGEMSTrap>(&volume)) {
    auto record = detail::BuildPlanarRecord(*trap);
    record.volume_id = volume_id;
    record.material_id = material_id;
    record.tolerance_pm = tolerance;
    return {.kind = GGEMSAnalyticKind::Trap, .parameters = {.planar = record}};
  }

  return {};
}

} // namespace ggems::geometry
