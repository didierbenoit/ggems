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
 * \brief Checks rendering-device selection and actionable failures.
 *
 * \author Julien BERT <julien.bert@univ-brest.fr>
 * \author Didier BENOIT <didier.benoit@inserm.fr>
 */

#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <vulkan/vulkan.hpp>

#include "GGEMS/ui/detail/GGEMSVulkanDeviceSelection.hh"

namespace {

using ggems::ui::detail::GGEMSVulkanDeviceCandidate;
using ggems::ui::detail::GGEMSVulkanDeviceSelector;
using ggems::ui::detail::SelectVulkanDevice;

// =============================================================================
// =============================================================================

[[nodiscard]] auto MakeCandidate(std::uint32_t index, std::string name,
                                 vk::PhysicalDeviceType type,
                                 bool suitable = true,
                                 std::string rejection_reason = {})
  -> GGEMSVulkanDeviceCandidate {
  GGEMSVulkanDeviceCandidate candidate{};
  candidate.enumeration_index = index;
  candidate.name = std::move(name);
  candidate.type = type;
  candidate.required_extensions_available = suitable;
  candidate.required_features_available = suitable;
  candidate.swapchain_adequate = suitable;
  candidate.suitable = suitable;
  candidate.rejection_reason = std::move(rejection_reason);
  return candidate;
}

// =============================================================================
// =============================================================================

// Each device type becomes the preferred choice when higher ranks are
// unsuitable.
TEST(GGEMSVulkanDeviceSelection, AutoRanksOnlySuitableDeviceTypes) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(0U, "Other", vk::PhysicalDeviceType::eOther),
    MakeCandidate(1U, "Discrete", vk::PhysicalDeviceType::eDiscreteGpu),
    MakeCandidate(2U, "CPU", vk::PhysicalDeviceType::eCpu),
    MakeCandidate(3U, "Integrated", vk::PhysicalDeviceType::eIntegratedGpu),
    MakeCandidate(4U, "Virtual", vk::PhysicalDeviceType::eVirtualGpu),
  };

  for (auto expected : {3U, 1U, 4U, 2U, 0U}) {
    auto result = SelectVulkanDevice(
      GGEMSVulkanDeviceSelector::FromString("AuTo"), std::span{candidates});
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->enumeration_index, expected);
    EXPECT_EQ(result->reason, "automatic device-type ranking");
    candidates[expected].suitable = false;
  }
}

// =============================================================================
// =============================================================================

// Equally ranked suitable devices retain Vulkan enumeration order.
TEST(GGEMSVulkanDeviceSelection, AutoKeepsFirstEqualRank) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(5U, "First", vk::PhysicalDeviceType::eIntegratedGpu),
    MakeCandidate(9U, "Second", vk::PhysicalDeviceType::eIntegratedGpu),
  };
  auto result = SelectVulkanDevice(
    GGEMSVulkanDeviceSelector::FromString("auto"), std::span{candidates});
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result->enumeration_index, 5U);
}

// =============================================================================
// =============================================================================

// Explicit rendering selection must use enumeration IDs rather than vector
// positions.
TEST(GGEMSVulkanDeviceSelection,
     ExplicitIndexSupportsNonContiguousEnumerationIndices) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(4U, "First", vk::PhysicalDeviceType::eIntegratedGpu),
    MakeCandidate(27U, "Second", vk::PhysicalDeviceType::eDiscreteGpu),
  };

  auto result = SelectVulkanDevice(GGEMSVulkanDeviceSelector::FromIndex(27U),
                                   std::span{candidates});

  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result->enumeration_index, 27U);
  EXPECT_EQ(result->reason, "explicit enumeration index");
}

// =============================================================================
// =============================================================================

// An unknown rendering index must report the requested value without choosing
// another device.
TEST(GGEMSVulkanDeviceSelection, InvalidExplicitIndexFails) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(11U, "Only device", vk::PhysicalDeviceType::eIntegratedGpu),
  };

  auto result = SelectVulkanDevice(GGEMSVulkanDeviceSelector::FromIndex(3U),
                                   std::span{candidates});

  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("index 3"), std::string::npos);
}

// =============================================================================
// =============================================================================

// Rendering device names must be selectable without matching vendor
// capitalization.
TEST(GGEMSVulkanDeviceSelection, NameSearchIsCaseInsensitive) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(8U, "AMD Radeon RX 7900 XTX",
                  vk::PhysicalDeviceType::eDiscreteGpu),
  };

  auto result = SelectVulkanDevice(
    GGEMSVulkanDeviceSelector::FromString("amd radeon"), std::span{candidates});

  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result->enumeration_index, 8U);
  EXPECT_EQ(result->reason, "explicit case-insensitive name match");
}

// =============================================================================
// =============================================================================

// An exact device name must resolve uniquely even when other names contain it.
TEST(GGEMSVulkanDeviceSelection,
     ExactNameMatchTakesPriorityOverPartialMatches) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(7U, "AMD Radeon", vk::PhysicalDeviceType::eIntegratedGpu),
    MakeCandidate(42U, "AMD Radeon RX 7900 XTX",
                  vk::PhysicalDeviceType::eDiscreteGpu),
    MakeCandidate(91U, "Mobile AMD Radeon",
                  vk::PhysicalDeviceType::eIntegratedGpu),
  };

  auto result = SelectVulkanDevice(
    GGEMSVulkanDeviceSelector::FromString("aMd RaDeOn"), std::span{candidates});

  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(result->enumeration_index, 7U);
}

// =============================================================================
// =============================================================================

// Ambiguous rendering selection must expose candidates instead of silently
// choosing one.
TEST(GGEMSVulkanDeviceSelection, AmbiguousNameFailsAndListsCandidates) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(2U, "AMD Radeon RX 7800 XT",
                  vk::PhysicalDeviceType::eDiscreteGpu),
    MakeCandidate(13U, "AMD Radeon RX 7900 XTX",
                  vk::PhysicalDeviceType::eDiscreteGpu),
  };

  auto result = SelectVulkanDevice(
    GGEMSVulkanDeviceSelector::FromString("radeon"), std::span{candidates});
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("[2] AMD Radeon RX 7800 XT"),
            +std::string::npos);
  EXPECT_NE(result.error().find("[13] AMD Radeon RX 7900 XTX"),
            +std::string::npos);
}

// =============================================================================
// =============================================================================

// Explicit rendering selection must report the device's missing capability.
TEST(GGEMSVulkanDeviceSelection, ExplicitlyIncompatibleDeviceFailsWithReason) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(31U, "Incompatible device",
                  vk::PhysicalDeviceType::eDiscreteGpu, false,
                  "no presentation queue"),
    MakeCandidate(42U, "Suitable alternative",
                  vk::PhysicalDeviceType::eIntegratedGpu),
  };
  for (auto const &selector :
       {GGEMSVulkanDeviceSelector::FromIndex(31U),
        GGEMSVulkanDeviceSelector::FromString("Incompatible")}) {
    auto result = SelectVulkanDevice(selector, std::span{candidates});
    ASSERT_FALSE(result.has_value());
    EXPECT_NE(result.error().find("no presentation queue"), std::string::npos);
  }
}

// =============================================================================
// =============================================================================

// An inventory with no usable rendering device must produce an actionable
// failure.
TEST(GGEMSVulkanDeviceSelection, NoCompatibleDeviceFailsClearly) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(1U, "First", vk::PhysicalDeviceType::eIntegratedGpu, false),
    MakeCandidate(23U, "Second", vk::PhysicalDeviceType::eDiscreteGpu, false),
  };
  auto result = SelectVulkanDevice(
    GGEMSVulkanDeviceSelector::FromString("auto"), std::span{candidates});
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("No Vulkan physical device satisfies"),
            std::string::npos);
}

// =============================================================================
// =============================================================================

// A failed explicit name request must report the query even with a suitable
// device.
TEST(GGEMSVulkanDeviceSelection, MissingExplicitNameFails) {
  std::vector<GGEMSVulkanDeviceCandidate> candidates{
    MakeCandidate(6U, "Available renderer",
                  vk::PhysicalDeviceType::eIntegratedGpu),
  };
  auto result = SelectVulkanDevice(
    GGEMSVulkanDeviceSelector::FromString("Absent"), std::span{candidates});
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(
    result.error().find("No Vulkan physical device name matches 'Absent'"),
    std::string::npos);
}

} // namespace
