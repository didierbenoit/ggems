import ggems

ggems.set_detail_level(4)
# ggems.start("term")
ggems.start("gui")  # GUI

try:
    # --------------------------------------------------------------------------
    opencl = ggems.opencl.GGEMSOpenCL()
    opencl.set_worker_count(1048576)
    opencl.select_devices("0")
    opencl.initialize()

    # --------------------------------------------------------------------------
    random = ggems.rndm.GGEMSRandom().set_engine("Philox").set_seed(7777777)

    # --------------------------------------------------------------------------
    cb_source = (
        ggems.source.GGEMSSource()
        .set_emission_point()
        .set_position(0.0, 0.0, -150.0)
        .set_direction(0.0, 0.0, 1.0)
        .set_angular_isotropic(0.0, 2.5, 0.0, 360.0, "deg")
        # .set_position(-500.0, 0.0, 0.0, "mm")
        # .set_direction(1.0, 0.0, 0.0)
        # .set_angular_isotropic(0.0, 20.0, 0.0, 360.0, "deg")
        .set_primary_count(1_000_000)
        .set_particle("aionino")
        .set_energy(125.0, "keV")
    )
    cb_source.verbose()

    # --------------------------------------------------------------------------
    observer = (
        ggems.observer.GGEMSTransportObserver().enable().capture_first_primaries(1024)
    )

    # --------------------------------------------------------------------------
    world = ggems.geometry.GGEMSWorld("Dosimetry World")
    world.set_size(1200, 1200, 2200, "mm")
    world.set_material("Air")

    # --------------------------------------------------------------------------
    mlc = ggems.geometry.GGEMSMesh("MLC", "validation/tmp/MyMlc.obj", unit="mm")
    mlc.set_position(0.0, 0.0, 0.0, "mm")
    mlc.set_rotation(0.0, 0.0, 0.0, "deg")
    mlc.set_material("Tungsten")
    mlc.set_color(ggems.colors.red_ruby)
    mlc.verbose()

    # collimator = ggems.geometry.GGEMSMesh(
    #    "Colli_SPECT", "validation/tmp/collimator_MELP.stl", unit="mm"
    # )
    # collimator.set_position(0.0, 0.0, 0.0, "mm")
    # collimator.set_rotation(90.0, 0.0, 0.0, "deg")
    # collimator.set_material("Tungsten")
    # collimator.set_color(ggems.colors.red_ruby)
    # collimator.verbose()

    # --------------------------------------------------------------------------
    # world.add_volume(phantom)
    # world.add_volume(xcat)
    # world.add_volume(gantry)
    world.add_volume(mlc)
    # world.add_volume(collimator)

    # --------------------------------------------------------------------------
    run = ggems.run.GGEMSRun()
    run.set_world(world)
    run.set_random(random)
    run.add_source(cb_source)
    run.set_observer(observer)
    # run.set_time(0.0, 1.0, 1.0, "s")
    run.initialize()

    # --------------------------------------------------------------------------

    gui = ggems.gui.GGEMSGuiApplication()
    gui.set_vulkan_device(0)

    # Run 0
    run.run()
    gui.capture_run(run)

    # Run 1
    mlc.set_component_translation("A30", -5.0, 0.0, 0.0, "mm")
    run.update_geometry()

    run.run()
    gui.capture_run(run)

    # Run 2
    mlc.set_component_translation("A30", -10.0, 0.0, 0.0, "mm")
    run.update_geometry()

    run.run()
    gui.capture_run(run)

    # Run 3
    mlc.set_component_translation("A30", -15.0, 0.0, 0.0, "mm")
    run.update_geometry()

    run.run()
    gui.capture_run(run)

    gui.show()

finally:
    ggems.stop()
