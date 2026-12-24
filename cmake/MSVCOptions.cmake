include_guard(GLOBAL)

# GGEMS and its Python extension use the dynamic MSVC runtime.
# Debug selects /MDd. Profile and Release select /MD.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# MSVC diagnostics and language conformance
message(STATUS "Configuring Microsoft Visual C++ compiler")

target_compile_options(
  ggems_compiler_options
  INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:/W4>"
            "$<$<COMPILE_LANGUAGE:CXX>:/EHsc>"
            "$<$<COMPILE_LANGUAGE:CXX>:/permissive->"
            "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>"
            "$<$<COMPILE_LANGUAGE:CXX>:/nologo>"
            "$<$<COMPILE_LANGUAGE:CXX>:/Zc:preprocessor>"
            "$<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>")

if(GGEMS_WARNINGS_AS_ERRORS)
  target_compile_options(ggems_compiler_options
                         INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:/WX>")
endif()

# Diagnostic information
message(STATUS "MSVC compiler           : ${CMAKE_CXX_COMPILER}")
message(STATUS "MSVC compiler version   : ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "MSVC runtime            : dynamic (/MDd Debug, /MD Profile and Release)")
message(STATUS "Warnings as errors      : ${GGEMS_WARNINGS_AS_ERRORS}")
message(STATUS "Optimization policy     : Debug, Profile, and Release")
