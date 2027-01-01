"""Run a SPECT simulation using an XCAT anthropomorphic phantom
and a voxelized Lu-177 DOTATATE activity distribution.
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
    lu177 = ggems.radionuclide.load("Lu-177")

    # --------------------------------------------------------------------------
    spect_source = (
        ggems.source.GGEMSSource()
        .set_voxelized("validation/tmp/xcat_spect_dotatate_activity.mhd", "Bq/mL")
        .set_position(0.0, 0.0, 250.0, "mm")
        .set_angular_isotropic()
        .set_radionuclide(lu177)
        .set_particle_override("Aionino")
    )

    # --------------------------------------------------------------------------
    world = ggems.geometry.GGEMSWorld("SPECT/XCAT World")
    world.set_size(1200, 1200, 3000, "mm")
    world.set_material("Air")

    # --------------------------------------------------------------------------
    xcat = ggems.geometry.GGEMSVoxelizedVolume(
        "XCAT Phantom",
        "validation/tmp/xcat.mhd",
        "validation/tmp/xcat_materials.txt",
    )
    xcat.set_position(0.0, 0.0, 250.0, "mm")
    xcat.set_rotation(0.0, 0.0, 0.0, "deg")

    # --------------------------------------------------------------------------
    collimator = ggems.geometry.GGEMSMesh(
        "Collimator SPECT", "validation/tmp/collimator_MELP.stl", unit="mm"
    )
    collimator.set_position(311.32, 0.0, 0.0, "mm")
    collimator.set_rotation(90.0, 0.0, 0.0, "deg")
    collimator.set_material("Tungsten")
    collimator.set_color(ggems.colors.yellow_canary)

    # --------------------------------------------------------------------------
    crystal = ggems.geometry.GGEMSBox("SPECT Crystal")
    crystal.set_size(9.5, 533.0, 387.0, "mm")
    crystal.set_position(336.6948, 0.0, 0.0, "mm")
    crystal.set_rotation(90.0, 0.0, 0.0, "deg")
    crystal.set_material("NaI")
    crystal.set_color(ggems.colors.red_ruby)

    # --------------------------------------------------------------------------
    shield_y_pos = ggems.geometry.GGEMSBox("SPECT Shield +Y")
    shield_y_pos.set_size(60.0, 76.0, 685.0, "mm")
    shield_y_pos.set_position(311.4448, 231.5, 0.0, "mm")
    shield_y_pos.set_material("Lead")

    shield_y_neg = ggems.geometry.GGEMSBox("SPECT Shield -Y")
    shield_y_neg.set_size(60.0, 76.0, 685.0, "mm")
    shield_y_neg.set_position(311.4448, -231.5, 0.0, "mm")
    shield_y_neg.set_material("Lead")

    shield_z_pos = ggems.geometry.GGEMSBox("SPECT Shield +Z")
    shield_z_pos.set_size(60.0, 387.0, 76.0, "mm")
    shield_z_pos.set_position(311.4448, 0.0, 304.5, "mm")
    shield_z_pos.set_material("Lead")

    shield_z_neg = ggems.geometry.GGEMSBox("SPECT Shield -Z")
    shield_z_neg.set_size(60.0, 387.0, 76.0, "mm")
    shield_z_neg.set_position(311.4448, 0.0, -304.5, "mm")
    shield_z_neg.set_material("Lead")

    # --------------------------------------------------------------------------
    world.add_volume(xcat)
    world.add_volume(collimator)
    world.add_volume(crystal)
    world.add_volume(shield_y_pos)
    world.add_volume(shield_y_neg)
    world.add_volume(shield_z_pos)
    world.add_volume(shield_z_neg)

    # --------------------------------------------------------------------------
    run = ggems.run.GGEMSRun()
    run.set_world(world)
    run.set_random(random)
    run.add_source(spect_source)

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
        lu177.verbose()
        spect_source.verbose()
        xcat.verbose()
        collimator.verbose()
        # crystal.verbose()
        # shield_y_pos.verbose()
        # shield_y_neg.verbose()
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
