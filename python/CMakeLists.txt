# Collect all Python binding sources
file(GLOB_RECURSE GGEMS_PYBIND_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/bindings.cc
     ${CMAKE_CURRENT_SOURCE_DIR}/ggems/bindings_*.cc)

find_package(Python REQUIRED COMPONENTS Interpreter)
find_program(PYBIND11_STUBGEN_EXECUTABLE NAMES pybind11-stubgen REQUIRED)

# GGEMS controls IPO for every configuration. Avoid pybind11's implicit LTO
# and stripping, which also affect custom optimized configurations.
pybind11_add_module(ggems MODULE NO_EXTRAS ${GGEMS_PYBIND_SOURCES})
if(MSVC)
  target_link_libraries(ggems PRIVATE pybind11::windows_extras)
elseif(NOT CMAKE_CONFIGURATION_TYPES AND CMAKE_BUILD_TYPE STREQUAL "Release")
  pybind11_strip(ggems)
endif()

# On macOS, use the installation RPATH directly to avoid
# unnecessary install_name_tool adjustments during installation.
if(APPLE)
  set_target_properties(
    ggems
    PROPERTIES
      BUILD_WITH_INSTALL_RPATH TRUE
  )

  # Preserve the linked module's DWARF independently of the object files.
  add_custom_command(
    TARGET ggems
    POST_BUILD
    COMMAND "$<$<CONFIG:Profile>:xcrun;dsymutil;$<TARGET_FILE:ggems>>"
    COMMAND_EXPAND_LISTS
    VERBATIM)
endif()

install(
  TARGETS ggems
  LIBRARY DESTINATION ggems
  RUNTIME DESTINATION ggems)

# Give each multi-config build its own importable package. A stub generator
# must import the module just linked, even if a single-config build also exists.
set(GGEMS_PYTHON_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
if(CMAKE_CONFIGURATION_TYPES)
  set(GGEMS_PYTHON_ROOT "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
  foreach(file IN ITEMS __init__.py materials.py cli.py)
    file(GENERATE OUTPUT "${GGEMS_PYTHON_ROOT}/ggems/${file}"
         INPUT "${CMAKE_CURRENT_SOURCE_DIR}/ggems/${file}")
  endforeach()
endif()

set_target_properties(
  ggems
  PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${GGEMS_PYTHON_ROOT}/ggems"
             RUNTIME_OUTPUT_DIRECTORY "${GGEMS_PYTHON_ROOT}/ggems"
             ARCHIVE_OUTPUT_DIRECTORY "${GGEMS_PYTHON_ROOT}/ggems")

# Link the optional static GUI library before its core dependency.
if(GGEMS_WITH_IMGUI)
  target_link_libraries(ggems PRIVATE ggems_gui)
  target_compile_definitions(ggems PRIVATE GGEMS_WITH_IMGUI)
endif()

target_link_libraries(ggems PRIVATE ggems_core GGEMS::CompilerOptions)

# Include GGEMS headers
target_include_directories(ggems PRIVATE ${PROJECT_SOURCE_DIR}/include)

# Language and optimization policy
target_compile_features(ggems PRIVATE cxx_std_23)

ggems_apply_release_optimizations(ggems)

add_custom_command(
  TARGET ggems
  POST_BUILD
  COMMAND
    ${CMAKE_COMMAND} -E env "PYTHONPATH=${GGEMS_PYTHON_ROOT}"
    "${PYBIND11_STUBGEN_EXECUTABLE}" ggems.ggems -o
    "${GGEMS_PYTHON_ROOT}"
  COMMAND "${Python_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/patch_stubs.py"
          "${GGEMS_PYTHON_ROOT}"
  COMMENT "Generating and patching GGEMS Python type stubs"
  VERBATIM)

install(
  DIRECTORY "${GGEMS_PYTHON_ROOT}/ggems/ggems/"
  DESTINATION "ggems/ggems"
  FILES_MATCHING
  PATTERN "*.pyi")
