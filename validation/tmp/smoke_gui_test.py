import ggems

ggems.set_detail_level(4)
ggems.start("term")
# ggems.start("gui")

try:
    # --------------------------------------------------------------------------
    opencl = ggems.opencl.GGEMSOpenCL()
    opencl.set_worker_count(2_097_152)
    opencl.select_devices("0")
    opencl.initialize()

    # --------------------------------------------------------------------------
    random = ggems.rndm.GGEMSRandom().set_engine("Philox").set_seed(7777777)

    # --------------------------------------------------------------------------
    ggems.radionuclide.available()
    f18 = ggems.radionuclide.load("F-18")
    f18.verbose()

    # --------------------------------------------------------------------------
    pet_source = (
        ggems.source.GGEMSSource()
        .set_voxelized("validation/tmp/xcat_pet_fdg_activity.mhd", "Bq/mL")
        .set_position(0.0, 0.0, 0.0, "mm")
        .set_angular_isotropic()
        .set_radionuclide(f18)
        .set_particle_override("Aionino")
    )
    pet_source.verbose()

    # --------------------------------------------------------------------------
    # observer = (
    #    ggems.observer.GGEMSTransportObserver().enable().capture_first_primaries(1_024)
    # )

    # --------------------------------------------------------------------------
    world = ggems.geometry.GGEMSWorld("PET/XCAT World")
    world.set_size(1200, 1200, 2200, "mm")
    world.set_material("Air")

    # --------------------------------------------------------------------------
    xcat = ggems.geometry.GGEMSVoxelizedVolume(
        "XCAT Phantom",
        "validation/tmp/xcat_pet_fdg.mhd",
        "validation/tmp/xcat_pet_fdg_materials.txt",
    )
    xcat.set_position(0.0, 0.0, 0.0, "mm")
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

    # --------------------------------------------------------------------------
    world.add_volume(xcat)
    world.add_volume(gantry)

    # --------------------------------------------------------------------------
    run = ggems.run.GGEMSRun()
    run.set_world(world)
    run.set_random(random)
    run.add_source(pet_source)
    # run.set_observer(observer)
    run.set_time(0.0, 60.0, 60.0, "s")
    run.initialize()

    # --------------------------------------------------------------------------
    # gui = ggems.gui.GGEMSGuiApplication()
    # gui.set_vulkan_device(1)

    for _ in range(1):
        run.run()
        # gui.capture_run(run)

    # gui.show()

finally:
    ggems.stop()
