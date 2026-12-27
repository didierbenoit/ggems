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
 * \brief Computes source support bounds and rejects degenerate focused
 * directions.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <algorithm>

#include "GGEMS/GGEMSException.hh"

#include "GGEMS/sources/GGEMSSourceFrame.hh"
#include "GGEMS/sources/GGEMSSourceRecord.hh"
#include "GGEMS/sources/GGEMSSourceTypes.hh"
#include "GGEMS/sources/GGEMSSourceValidation.hh"

namespace ggems::core::sources {
namespace {

// =============================================================================
// =============================================================================

/*! \brief Relative allowance for binary32 transforms of sampled positions. */
constexpr long double k_binary32_sampling_margin{1.0e-5L};

/*!
 * \brief Sign-bit bias mapping signed coordinates to ordered unsigned values.
 */
constexpr std::uint64_t k_signed_ordinal_bias{0x8000'0000'0000'0000ULL};

// =============================================================================
// =============================================================================

/*!
 * \brief Extracts the local-to-global basis from the packed record.
 *
 * \param[in] record Source record supplying the stored frame or shape.
 * \return Source frame with the stored binary32 axes.
 */
[[nodiscard]] auto BuildRecordFrame(GGEMSSourceRecord const &record) noexcept
  -> GGEMSSourceFrame {
  return {
    .axis_x =
      {
        .x = record.axis_x_x,
        .y = record.axis_x_y,
        .z = record.axis_x_z,
      },
    .axis_y =
      {
        .x = record.axis_y_x,
        .y = record.axis_y_y,
        .z = record.axis_y_z,
      },
    .axis_z =
      {
        .x = record.axis_z_x,
        .y = record.axis_z_y,
        .z = record.axis_z_z,
      },
  };
}

// =============================================================================
// =============================================================================

/*!
 * \brief Computes the largest stretch of the stored xy basis.
 *
 * \param[in] record Source record supplying the stored frame or shape.
 * \return Square root of the largest eigenvalue of the two-axis Gram matrix.
 */
[[nodiscard]] auto
ComputePlanarBasisScale(GGEMSSourceRecord const &record) noexcept
  -> long double {
  long double const axis_x_squared =
    (static_cast<long double>(record.axis_x_x) * record.axis_x_x) +
    (static_cast<long double>(record.axis_x_y) * record.axis_x_y) +
    (static_cast<long double>(record.axis_x_z) * record.axis_x_z);

  long double const axis_y_squared =
    (static_cast<long double>(record.axis_y_x) * record.axis_y_x) +
    (static_cast<long double>(record.axis_y_y) * record.axis_y_y) +
    (static_cast<long double>(record.axis_y_z) * record.axis_y_z);

  long double const axes_dot =
    (static_cast<long double>(record.axis_x_x) * record.axis_y_x) +
    (static_cast<long double>(record.axis_x_y) * record.axis_y_y) +
    (static_cast<long double>(record.axis_x_z) * record.axis_y_z);

  long double const largest_eigenvalue =
    0.5L * (axis_x_squared + axis_y_squared +
            std::hypot(axis_x_squared - axis_y_squared, 2.0L * axes_dot));

  return std::sqrt(largest_eigenvalue);
}

// =============================================================================
// =============================================================================

/*!
 * \brief Bounds a transformed vector component using basis row norms.
 *
 * \param[in] record Source record supplying the stored frame or shape.
 * \return Largest Euclidean norm of a local-to-global matrix row.
 */
[[nodiscard]] auto
ComputeSpatialComponentScale(GGEMSSourceRecord const &record) noexcept
  -> long double {
  auto const row_norm = [](float x, float y, float z) noexcept -> long double {
    return std::hypot(static_cast<long double>(x), static_cast<long double>(y),
                      static_cast<long double>(z));
  };

  return std::max({
    row_norm(record.axis_x_x, record.axis_y_x, record.axis_z_x),
    row_norm(record.axis_x_y, record.axis_y_y, record.axis_z_y),
    row_norm(record.axis_x_z, record.axis_y_z, record.axis_z_z),
  });
}

// =============================================================================
// =============================================================================

/*!
 * \brief Subtracts signed coordinates without signed-integer overflow.
 *
 * \param[in] lhs Minuend in pm.
 * \param[in] rhs Subtrahend in pm.
 * \return Difference in pm converted from an unsigned magnitude.
 */
[[nodiscard]] auto SignedDifferenceToLongDouble(std::int64_t lhs,
                                                std::int64_t rhs) noexcept
  -> long double {
  auto const lhs_ordinal =
    static_cast<std::uint64_t>(lhs) ^ k_signed_ordinal_bias;

  auto const rhs_ordinal =
    static_cast<std::uint64_t>(rhs) ^ k_signed_ordinal_bias;

  if (lhs_ordinal >= rhs_ordinal) {
    return static_cast<long double>(lhs_ordinal - rhs_ordinal);
  }

  return -static_cast<long double>(rhs_ordinal - lhs_ordinal);
}

// =============================================================================
// =============================================================================

/*!
 * \brief Projects a half-tick coordinate rounding envelope onto an axis.
 *
 * \param[in] x Axis x component.
 * \param[in] y Axis y component.
 * \param[in] z Axis z component.
 * \return Half the sum of absolute components, in pm.
 */
[[nodiscard]] auto IntegerRoundingBand(float x, float y, float z) noexcept
  -> long double {
  return 0.5L * (std::abs(static_cast<long double>(x)) +
                 std::abs(static_cast<long double>(y)) +
                 std::abs(static_cast<long double>(z)));
}

// =============================================================================
// =============================================================================

/*!
 * \brief Recognizes the supported volumetric emission shapes.
 *
 * \param[in] geometry_type Spatial-law kind.
 * \return True for Box, Sphere, or Cylinder.
 */
[[nodiscard]] auto
IsVolumeGeometry(GGEMSEmissionGeometryType geometry_type) noexcept -> bool {
  return geometry_type == GGEMSEmissionGeometryType::Box ||
         geometry_type == GGEMSEmissionGeometryType::Sphere ||
         geometry_type == GGEMSEmissionGeometryType::Cylinder;
}

// =============================================================================
// =============================================================================

/*!
 * \brief Requires the global focus to avoid reachable emission support.
 *
 * \param[in] record Record with global focus and source origin.
 * \param[in] geometry_type Validated shape kind.
 * \param[in] bounds Prepared local extents and conservative rounding radius.
 * \throws GGEMSRecoverable If a point focus coincides with its origin, a planar
 * focus lies in its emission plane band, or a volume focus lies in reachable
 * support.
 */
auto ValidateFocusedDistribution(GGEMSSourceRecord const &record,
                                 GGEMSEmissionGeometryType geometry_type,
                                 GGEMSEmissionBounds const bounds) -> void {
  bool const focus_equals_origin =
    record.focus_position_x_pm == record.position_x_pm &&
    record.focus_position_y_pm == record.position_y_pm &&
    record.focus_position_z_pm == record.position_z_pm;

  if (geometry_type == GGEMSEmissionGeometryType::Point) {
    if (focus_equals_origin) {
      throw GGEMSRecoverable(
        "A Focused Point source must not target its emission position.");
    }
    return;
  }

  long double const delta_x = SignedDifferenceToLongDouble(
    record.focus_position_x_pm, record.position_x_pm);

  long double const delta_y = SignedDifferenceToLongDouble(
    record.focus_position_y_pm, record.position_y_pm);

  long double const delta_z = SignedDifferenceToLongDouble(
    record.focus_position_z_pm, record.position_z_pm);

  if (IsVolumeGeometry(geometry_type)) {
    long double const local_x = (delta_x * record.axis_x_x) +
                                (delta_y * record.axis_x_y) +
                                (delta_z * record.axis_x_z);

    long double const local_y = (delta_x * record.axis_y_x) +
                                (delta_y * record.axis_y_y) +
                                (delta_z * record.axis_y_z);

    long double const local_z = (delta_x * record.axis_z_x) +
                                (delta_y * record.axis_z_y) +
                                (delta_z * record.axis_z_z);

    long double const transform_band =
      static_cast<long double>(bounds.component_radius_pm) *
      k_binary32_sampling_margin;

    long double const band_x =
      transform_band +
      IntegerRoundingBand(record.axis_x_x, record.axis_x_y, record.axis_x_z);

    long double const band_y =
      transform_band +
      IntegerRoundingBand(record.axis_y_x, record.axis_y_y, record.axis_y_z);

    long double const band_z =
      transform_band +
      IntegerRoundingBand(record.axis_z_x, record.axis_z_y, record.axis_z_z);

    bool focus_in_reachable_support{false};

    if (geometry_type == GGEMSEmissionGeometryType::Box) {
      focus_in_reachable_support =
        std::abs(local_x) <= bounds.half_extent_x_pm + band_x &&
        std::abs(local_y) <= bounds.half_extent_y_pm + band_y &&
        std::abs(local_z) <= bounds.half_extent_z_pm + band_z;
    } else if (geometry_type == GGEMSEmissionGeometryType::Sphere) {
      long double const radial_band = std::hypot(band_x, band_y, band_z);
      focus_in_reachable_support = std::hypot(local_x, local_y, local_z) <=
                                   bounds.half_extent_x_pm + radial_band;
    } else {
      long double const radial_band = std::hypot(band_x, band_y);
      focus_in_reachable_support =
        std::hypot(local_x, local_y) <= bounds.half_extent_x_pm + radial_band &&
        std::abs(local_z) <= bounds.half_extent_z_pm + band_z;
    }

    if (focus_in_reachable_support) {
      throw GGEMSRecoverable(
        "A Focused volume source must target a point outside its reachable "
        "emission support.");
    }
    return;
  }

  long double const normal_distance = (delta_x * record.axis_z_x) +
                                      (delta_y * record.axis_z_y) +
                                      (delta_z * record.axis_z_z);

  long double const normal_axis_x =
    (static_cast<long double>(record.axis_z_x) * record.axis_x_x) +
    (static_cast<long double>(record.axis_z_y) * record.axis_x_y) +
    (static_cast<long double>(record.axis_z_z) * record.axis_x_z);

  long double const normal_axis_y =
    (static_cast<long double>(record.axis_z_x) * record.axis_y_x) +
    (static_cast<long double>(record.axis_z_y) * record.axis_y_y) +
    (static_cast<long double>(record.axis_z_z) * record.axis_y_z);

  long double const integer_rounding_band =
    IntegerRoundingBand(record.axis_z_x, record.axis_z_y, record.axis_z_z);

  long double const plane_band =
    (bounds.half_extent_x_pm * std::abs(normal_axis_x)) +
    (bounds.half_extent_y_pm * std::abs(normal_axis_y)) +
    (static_cast<long double>(bounds.component_radius_pm) *
     k_binary32_sampling_margin) +
    integer_rounding_band;

  if (!(std::abs(normal_distance) > plane_band)) {
    throw GGEMSRecoverable(
      "A Focused Rectangle or Ellipse source must target a point outside "
      "its emission plane.");
  }
}
} // namespace

// =============================================================================
// =============================================================================

auto HasSignedPicoMeterEnvelope(std::int64_t center_pm,
                                std::uint64_t radius_pm) noexcept -> bool {
  std::uint64_t const ordinal =
    static_cast<std::uint64_t>(center_pm) ^ k_signed_ordinal_bias;

  return radius_pm <= ordinal &&
         radius_pm <= std::numeric_limits<std::uint64_t>::max() - ordinal;
}

// =============================================================================
// =============================================================================

auto BuildEmissionBounds(GGEMSSourceRecord const &record)
  -> GGEMSEmissionBounds {
  GGEMSEmissionGeometryType const geometry_type =
    FromKernelEmissionGeometryType(record.emission_geometry_type);

  if (geometry_type == GGEMSEmissionGeometryType::Point) {
    if (!(record.geometry_size_x_pm == 0ULL &&
          record.geometry_size_y_pm == 0ULL &&
          record.geometry_size_z_pm == 0ULL)) {
      throw GGEMSRecoverable(
        "Point emission geometry must have zero dimensions.");
    }
    return {};
  }

  bool const planar = geometry_type == GGEMSEmissionGeometryType::Rectangle ||
                      geometry_type == GGEMSEmissionGeometryType::Ellipse;

  bool const volume = IsVolumeGeometry(geometry_type);

  if (!(planar || volume)) {
    throw ggems::core::GGEMSRecoverable(
      "Unsupported analytic emission geometry type.");
  }

  auto const size_x_pm = static_cast<long double>(record.geometry_size_x_pm);
  auto const size_y_pm = static_cast<long double>(record.geometry_size_y_pm);
  auto const size_z_pm = static_cast<long double>(record.geometry_size_z_pm);

  long double half_x_pm{0.0L};
  long double half_y_pm{0.0L};
  long double half_z_pm{0.0L};
  long double mathematical_radius_pm{0.0L};
  long double basis_scale{1.0L};

  if (planar) {
    if (!(record.geometry_size_x_pm > 0ULL &&
          record.geometry_size_y_pm > 0ULL &&
          record.geometry_size_z_pm == 0ULL)) {
      throw GGEMSRecoverable(
        "Rectangle and Ellipse dimensions must be strictly positive in X/Y "
        "and zero in Z.");
    }

    half_x_pm = 0.5L * size_x_pm;
    half_y_pm = 0.5L * size_y_pm;
    mathematical_radius_pm = 0.5L * std::hypot(size_x_pm, size_y_pm);
    basis_scale = ComputePlanarBasisScale(record);
  } else if (geometry_type == GGEMSEmissionGeometryType::Box) {
    if (!(record.geometry_size_x_pm > 0ULL &&
          record.geometry_size_y_pm > 0ULL &&
          record.geometry_size_z_pm > 0ULL)) {
      throw GGEMSRecoverable("Box dimensions must be strictly positive.");
    }

    half_x_pm = 0.5L * size_x_pm;
    half_y_pm = 0.5L * size_y_pm;
    half_z_pm = 0.5L * size_z_pm;
    mathematical_radius_pm = 0.5L * std::hypot(size_x_pm, size_y_pm, size_z_pm);
    basis_scale = ComputeSpatialComponentScale(record);
  } else if (geometry_type == GGEMSEmissionGeometryType::Sphere) {
    if (!(record.geometry_size_x_pm > 0ULL &&
          record.geometry_size_y_pm == record.geometry_size_x_pm &&
          record.geometry_size_z_pm == record.geometry_size_x_pm)) {
      throw GGEMSRecoverable(
        "Sphere dimensions must contain one repeated strictly positive "
        "diameter.");
    }

    half_x_pm = 0.5L * size_x_pm;
    half_y_pm = half_x_pm;
    half_z_pm = half_x_pm;
    mathematical_radius_pm = half_x_pm;
    basis_scale = ComputeSpatialComponentScale(record);
  } else {
    if (!(record.geometry_size_x_pm > 0ULL &&
          record.geometry_size_y_pm == record.geometry_size_x_pm &&
          record.geometry_size_z_pm > 0ULL)) {
      throw GGEMSRecoverable(
        "Cylinder dimensions must contain a repeated positive diameter and "
        "a positive height.");
    }

    half_x_pm = 0.5L * size_x_pm;
    half_y_pm = half_x_pm;
    half_z_pm = 0.5L * size_z_pm;
    mathematical_radius_pm = 0.5L * std::hypot(size_x_pm, size_z_pm);
    basis_scale = ComputeSpatialComponentScale(record);
  }

  long double const transformed_radius_pm =
    mathematical_radius_pm * basis_scale * ComputePlanarBasisScale(record) *
    (1.0L + k_binary32_sampling_margin);

  long double const rounded_radius_pm = std::ceil(std::nextafter(
    transformed_radius_pm, std::numeric_limits<long double>::infinity()));

  if (rounded_radius_pm >= 0x1p64L) {
    throw GGEMSRecoverable("The source envelope exceeds the pm range.");
  }

  return {
    .component_radius_pm = static_cast<std::uint64_t>(rounded_radius_pm),
    .half_extent_x_pm = half_x_pm,
    .half_extent_y_pm = half_y_pm,
    .half_extent_z_pm = half_z_pm,
  };
}

// =============================================================================
// =============================================================================

auto IsDefaultFullSphereIsotropicDomain(
  GGEMSSourceRecord const &record) noexcept -> bool {
  return record.isotropic_cos_theta_lower == -1.0F &&
         record.isotropic_cos_theta_upper == 1.0F &&
         record.isotropic_phi_min_rad == 0.0F &&
         record.isotropic_phi_max_rad == 2.0F * std::numbers::pi_v<float>;
}

// =============================================================================
// =============================================================================

namespace {

/*!
 * \brief Validates the shared frame, spatial bounds and angular law.
 * \param[in] record Analytic shape or voxel envelope to check.
 * \throws GGEMSRecoverable If any of the birth laws is invalid.
 */
auto ValidateEmissionLaws(GGEMSSourceRecord const &record) -> void {
  if (!(IsValidSourceFrame(BuildRecordFrame(record)))) {
    throw GGEMSRecoverable(
      "Source record must contain a finite, orthonormal, right-handed "
      "binary32 frame.");
  }

  GGEMSEmissionBounds const bounds = BuildEmissionBounds(record);
  if (record.source_type == ToKernelSourceType(GGEMSSourceType::Voxelized) &&
      !(HasSignedPicoMeterEnvelope(record.position_x_pm,
                                   bounds.component_radius_pm) &&
        HasSignedPicoMeterEnvelope(record.position_y_pm,
                                   bounds.component_radius_pm) &&
        HasSignedPicoMeterEnvelope(record.position_z_pm,
                                   bounds.component_radius_pm))) {
    throw GGEMSRecoverable(
      "The voxel source envelope exceeds signed pm coordinates.");
  }

  GGEMSAngularDistributionType const distribution_type =
    FromKernelAngularDistributionType(record.angular_distribution_type);

  if (!(distribution_type != GGEMSAngularDistributionType::Unknown)) {
    throw GGEMSRecoverable("Unsupported source angular distribution type.");
  }

  if (distribution_type == GGEMSAngularDistributionType::Isotropic) {
    bool const finite_domain =
      std::isfinite(record.isotropic_cos_theta_lower) &&
      std::isfinite(record.isotropic_cos_theta_upper) &&
      std::isfinite(record.isotropic_phi_min_rad) &&
      std::isfinite(record.isotropic_phi_max_rad);

    long double const phi_width =
      static_cast<long double>(record.isotropic_phi_max_rad) -
      static_cast<long double>(record.isotropic_phi_min_rad);

    if (!(finite_domain && record.isotropic_cos_theta_lower >= -1.0F &&
          record.isotropic_cos_theta_lower < record.isotropic_cos_theta_upper &&
          record.isotropic_cos_theta_upper <= 1.0F &&
          record.isotropic_phi_min_rad < record.isotropic_phi_max_rad &&
          phi_width <=
            static_cast<long double>(2.0F * std::numbers::pi_v<float>))) {
      throw GGEMSRecoverable("Invalid binary32 Isotropic angular domain.");
    }
  }

  if (distribution_type == GGEMSAngularDistributionType::Focused) {
    ValidateFocusedDistribution(
      record, FromKernelEmissionGeometryType(record.emission_geometry_type),
      bounds);
  }
}
} // namespace

// =============================================================================
// =============================================================================

auto ValidateAnalyticSourceRecord(GGEMSSourceRecord const &record) -> void {
  if (record.source_type != ToKernelSourceType(GGEMSSourceType::Analytic)) {
    throw GGEMSRecoverable(
      "An analytic emission shape requires an analytic source.");
  }
  ValidateEmissionLaws(record);
}

// =============================================================================
// =============================================================================

auto ValidateSourceRecord(GGEMSSourceRecord const &record) -> void {
  if (record.source_type == ToKernelSourceType(GGEMSSourceType::Voxelized)) {
    if (record.emission_geometry_type !=
        ToKernelEmissionGeometryType(GGEMSEmissionGeometryType::Box)) {
      throw GGEMSRecoverable("A voxel source requires a box envelope.");
    }
    ValidateEmissionLaws(record);
    return;
  }
  ValidateAnalyticSourceRecord(record);
}
} // namespace ggems::core::sources
