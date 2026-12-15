# Collect all Python binding sources
file(GLOB_RECURSE GGEMS_PYBIND_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/bindings.cc
     ${CMAKE_CURRENT_SOURCE_DIR}/ggems/bindings_*.cc)

find_package(Python REQUIRED COMPONENTS Interpreter)
find_program(PYBIND11_STUBGEN_EXECUTABLE NAMES pybind11-stubgen REQUIRED)

# Define the Python extension module
pybind11_add_module(ggems MODULE ${GGEMS_PYBIND_SOURCES})

# On macOS, use the installation RPATH directly to avoid
# unnecessary install_name_tool adjustments during installation.
if(APPLE)
  set_target_properties(
    ggems
    PROPERTIES
      BUILD_WITH_INSTALL_RPATH TRUE
  )
endif()

install(
  TARGETS ggems
  LIBRARY DESTINATION ggems
  RUNTIME DESTINATION ggems)

# Ensure the compiled module is placed in the package directory
set_target_properties(
  ggems
  PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/ggems"
             RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/ggems"
             ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/ggems")

# Link the optional static GUI library before its core dependency.
if(GGEMS_WITH_IMGUI)
  target_link_libraries(ggems PRIVATE ggems_gui)
  target_compile_definitions(ggems PRIVATE GGEMS_WITH_IMGUI)
endif()

target_link_libraries(ggems PRIVATE ggems_core GGEMS::CompilerOptions)

# Include GGEMS headers
target_include_directories(ggems PRIVATE ${PROJECT_SOURCE_DIR}/include)

# Language and Release optimization policy
target_compile_features(ggems PRIVATE cxx_std_23)

ggems_apply_release_optimizations(ggems)

add_custom_command(
  TARGET ggems
  POST_BUILD
  COMMAND
    ${CMAKE_COMMAND} -E env "PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}"
    "${PYBIND11_STUBGEN_EXECUTABLE}" ggems.ggems -o
    "${CMAKE_CURRENT_SOURCE_DIR}"
  COMMAND "${Python_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/patch_stubs.py"
          "${CMAKE_CURRENT_SOURCE_DIR}"
  COMMENT "Generating and patching GGEMS Python type stubs"
  VERBATIM)

install(
  DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/ggems/ggems/"
  DESTINATION "ggems/ggems"
  FILES_MATCHING
  PATTERN "*.pyi")
