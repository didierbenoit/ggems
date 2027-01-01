# *****************************************************************************
# * This file is part of GGEMS.                                               *
# *                                                                           *
# * SPDX-License-Identifier: GPL-3.0-or-later                                 *
# * Copyright (C) 2017-2026 CHRU de Brest, Université de Bretagne Occidentale,*
# * Inserm.                                                                   *
# *                                                                           *
# * GGEMS is free software: you can redistribute it and/or modify             *
# * it under the terms of the GNU General Public License as published by      *
# * the Free Software Foundation, either version 3 of the License, or         *
# * (at your option) any later version.                                       *
# *                                                                           *
# * GGEMS is distributed in the hope that it will be useful,                  *
# * but WITHOUT ANY WARRANTY; without even the implied warranty of            *
# * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the              *
# * GNU General Public License for more details.                              *
# *                                                                           *
# * You should have received a copy of the GNU General Public License         *
# * along with GGEMS. If not, see <https://www.gnu.org/licenses/>.            *
# *****************************************************************************

# Authors:
# Julien BERT <julien.bert@univ-brest.fr>
# Didier BENOIT <didier.benoit@inserm.fr>

import argparse


def parse_args(description: str | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        epilog=f"Description:\n{description.strip()}" if description else None,
        formatter_class=argparse.RawTextHelpFormatter,
    )

    parser.add_argument(
        "--verbose",
        action="store_true",
        help="Display detailed information about simulation components.",
    )

    parser.add_argument(
        "--detail-level",
        type=int,
        default=1,
        metavar="X",
        help="Set the global logging detail level (default: %(default)s).",
    )

    # ===
    opencl_group = parser.add_argument_group("OpenCL")

    opencl_group.add_argument(
        "--opencl",
        metavar="SELECTOR",
        nargs="+",
        action="extend",
        default=[],
        help=(
            "Select OpenCL devices by index, range, type, or vendor.\n"
            "\n"
            "  0             Device 0\n"
            "  0 1           Devices 0 and 1\n"
            "  0-2           Devices 0 through 2\n"
            "  0 2-4         Devices 0, 2, 3 and 4\n"
            "  cpu           All CPUs\n"
            "  gpu           All GPUs\n"
            "  amd           All AMD devices\n"
            "  intel         All Intel devices\n"
            "  nvidia        All NVIDIA devices\n"
            "  gpu amd       All AMD GPUs\n"
            "  gpu intel     All Intel GPUs\n"
            "  gpu nvidia    All NVIDIA GPUs\n"
            "  cpu intel     All Intel CPUs\n"
            "  cpu amd       All AMD CPUs\n"
            "  all           All available OpenCL devices\n"
            "\n"
            "Device indices start at 0.\n"
            "Numeric and textual selectors cannot be mixed.\n"
            "The 'all' selector must be used alone.\n"
            "Default: first GPU, or first available device."
        ),
    )

    opencl_group.add_argument(
        "--workers",
        metavar="N",
        type=int,
        default=None,
        help=(
            "Set the number of workers per OpenCL context.\n"
            "The same count applies to every selected device.\n"
            "Default: 2,097,152 workers per context."
        ),
    )

    # ===
    gui_group = parser.add_argument_group("GUI")

    gui_group.add_argument(
        "--gui",
        action="store_true",
        help="Enable the GGEMS graphical user interface.",
    )

    gui_group.add_argument(
        "--vulkan",
        metavar="DEVICE",
        default=None,
        help=(
            "Select a Vulkan rendering device and enable the GUI.\n"
            "\n"
            "  auto          Automatic device selection\n"
            "  0             Device 0\n"
            "  1             Device 1\n"
            "  NVIDIA        Match a device name\n"
            '  "RTX 4060"    Match a partial device name\n'
            "\n"
            "Device indices start at 0.\n"
            "Device name matching is case-insensitive.\n"
            "The selected device must be unambiguous.\n"
            "Default: automatic device selection."
        ),
    )

    # ===
    observer_group = parser.add_argument_group("Observer")

    observer_group.add_argument(
        "--observer",
        nargs="?",
        type=int,
        const=1_024,
        default=None,
        metavar="N",
        help="Capture the first N primaries per source (default: %(const)s).",
    )

    # ===
    acquisition = parser.add_argument_group("Acquisition")

    acquisition.add_argument(
        "--time",
        type=float,
        nargs=3,
        metavar=("START", "STOP", "STEP"),
        default=(0.0, 1.0, 1.0),
        help=(
            "Set the acquisition start time, stop time and time step.\n"
            "The last time step is shortened if necessary.\n"
            "Default: 0.0 1.0 1.0."
        ),
    )

    time_units = ("ps", "ns", "us", "ms", "s", "min", "h")

    acquisition.add_argument(
        "--time-unit",
        type=str,
        choices=time_units,
        metavar="UNIT",
        default="s",
        help=(
            "Set the acquisition time unit.\n"
            f"Available units: {', '.join(time_units)}.\n"
            "Default: %(default)s."
        ),
    )

    # ===
    args = parser.parse_args()

    if args.workers is not None and args.workers <= 0:
        parser.error("--workers must be a positive integer.")

    if args.vulkan is not None:
        args.gui = True
        args.vulkan = args.vulkan.strip()

        if not args.vulkan:
            parser.error("--vulkan requires a non-empty device selector.")

        try:
            index = int(args.vulkan)
        except ValueError:
            pass
        else:
            if not 0 <= index < 2**32:
                parser.error("--vulkan requires a valid device index.")
            args.vulkan = index

    return args
