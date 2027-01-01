"""Run a PET simulation using an XCAT anthropomorphic phantom
and a voxelized F-18 FDG activity distribution.
"""

import ggems

args = ggems.cli.parse_args(description=__doc__)

ggems.set_detail_level(args.detail_level)
ggems.start("gui" if args.gui else "term")

try:
    # --------------------------------------------------------------------------
    opencl = ggems.opencl.GGEMSOpenCL()
    if args.workers is not None:
        opencl.set_worker_count(args.workers)
    opencl.select_devices(args.opencl)
    opencl.initialize()

    # --------------------------------------------------------------------------
    random = ggems.rndm.GGEMSRandom().set_engine("Philox").set_seed(7777777)

    # --------------------------------------------------------------------------
    f18 = ggems.radionuclide.load("F-18")

    # --------------------------------------------------------------------------
    pet_source = (
        ggems.source.GGEMSSource()
        .set_voxelized("validation/tmp/xcat_pet_fdg_activity.mhd", "Bq/mL")
        .set_position(0.0, 0.0, 400.0, "mm")
        .set_angular_isotropic()
        .set_radionuclide(f18)
        .set_particle_override("Aionino")
    )

    # --------------------------------------------------------------------------
    world = ggems.geometry.GGEMSWorld("PET/XCAT World")
    world.set_size(1200, 1200, 3000, "mm")
    world.set_material("Air")

    # --------------------------------------------------------------------------
    xcat = ggems.geometry.GGEMSVoxelizedVolume(
        "XCAT Phantom",
        "validation/tmp/xcat.mhd",
        "validation/tmp/xcat_materials.txt",
    )
    xcat.set_position(0.0, 0.0, 400.0, "mm")
    xcat.set_rotation(0.0, 0.0, 0.0, "deg")

    # --------------------------------------------------------------------------
    gantry = ggems.geometry.GGEMSTubs("PET Gantry")
    gantry.set_radii(350.0, 328.0, "mm")
    gantry.set_length(300.0, "mm")
    gantry.set_material("Air")

    block = ggems.geometry.GGEMSBox("PET Block")
    block.set_size(20, 34, 290, "mm")
    block.set_position(338.5, 0, 0, "mm")
    block.set_material("Air")

    module = ggems.geometry.GGEMSBox("PET Module")
    module.set_size(20, 33.38016, 32.5, "mm")
    module.set_material("Air")

    crystal = ggems.geometry.GGEMSBox("PET Crystal")
    crystal.set_size(19.8, 4.0, 3.9, "mm")
    crystal.set_material("LSO")
    crystal.set_color(ggems.colors.red_ruby)

    module.linear_repeater(crystal, count=(1, 8, 8), pitch=(0.0, 4.15, 4.0), unit="mm")
    block.linear_repeater(module, count=8, pitch=36.5625, unit="mm", axis="Z")
    gantry.circular_repeater(block, count=56, axis="Z")

    shield_z_pos = ggems.geometry.GGEMSTubs("PET Shield +Z")
    shield_z_pos.set_radii(350.0, 300.0, "mm")
    shield_z_pos.set_length(20.0, "mm")
    shield_z_pos.set_position(0.0, 0.0, 160.0, "mm")
    shield_z_pos.set_material("Lead")

    shield_z_neg = ggems.geometry.GGEMSTubs("PET Shield -Z")
    shield_z_neg.set_radii(350.0, 300.0, "mm")
    shield_z_neg.set_length(20.0, "mm")
    shield_z_neg.set_position(0.0, 0.0, -160.0, "mm")
    shield_z_neg.set_material("Lead")

    # --------------------------------------------------------------------------
    world.add_volume(xcat)
    world.add_volume(gantry)
    world.add_volume(shield_z_pos)
    world.add_volume(shield_z_neg)

    # --------------------------------------------------------------------------
    run = ggems.run.GGEMSRun()
    run.set_world(world)
    run.set_random(random)
    run.add_source(pet_source)

    start, stop, step = args.time
    run.set_time(start, stop, step, args.time_unit)

    if args.observer:
        observer = (
            ggems.observer.GGEMSTransportObserver()
            .enable()
            .capture_first_primaries(args.observer)
        )
        run.set_observer(observer)

    run.initialize()

    # --------------------------------------------------------------------------
    gui = ggems.gui.GGEMSGuiApplication() if args.gui else None
    if gui is not None and args.vulkan is not None:
        gui.set_vulkan_device(args.vulkan)

    # --------------------------------------------------------------------------
    if args.verbose:
        opencl.print_devices()
        opencl.print_contexts()
        random.verbose()
        f18.verbose()
        pet_source.verbose()
        xcat.verbose()
        # gantry.verbose()
        # block.verbose()
        # module.verbose()
        # crystal.verbose()
        # shield_z_pos.verbose()
        # shield_z_neg.verbose()
        # gui.verbose()
        # run.verbose()

    # --------------------------------------------------------------------------
    while run.has_next_time_step():
        run.run()

        if gui is not None:
            gui.capture_run(run)

    if gui is not None:
        gui.show()

finally:
    ggems.stop()
