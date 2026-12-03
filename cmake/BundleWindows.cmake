# Assemble a self-contained Windows folder from a conda-forge build.
#   cmake -DBUILD=build -DPREFIX=%CONDA_PREFIX% -DOUT=dist/TinkerFab -P cmake/BundleWindows.cmake
foreach(var BUILD PREFIX OUT)
  if(NOT ${var})
    message(FATAL_ERROR "Pass -D${var}=...")
  endif()
  file(TO_CMAKE_PATH "${${var}}" ${var})
  get_filename_component(${var} "${${var}}" ABSOLUTE)
endforeach()
set(SOURCE "${CMAKE_CURRENT_LIST_DIR}/..")

file(REMOVE_RECURSE "${OUT}")
file(COPY "${BUILD}/tinkerfab.exe" "${BUILD}/tinkerfab-mcp.exe" DESTINATION "${OUT}")

# Qt loads these at run time, so they are not visible as link dependencies.
set(plugins "${PREFIX}/Library/lib/qt6/plugins")
file(COPY "${plugins}/platforms/qwindows.dll" DESTINATION "${OUT}/platforms")
file(GLOB styles "${plugins}/styles/*.dll")
file(COPY ${styles} DESTINATION "${OUT}/styles")
file(WRITE "${OUT}/qt.conf" "[Paths]\nPrefix=.\nPlugins=.\n")

file(GLOB_RECURSE modules "${OUT}/platforms/*.dll" "${OUT}/styles/*.dll")
file(GET_RUNTIME_DEPENDENCIES
  EXECUTABLES "${OUT}/tinkerfab.exe" "${OUT}/tinkerfab-mcp.exe"
  MODULES ${modules}
  DIRECTORIES "${PREFIX}/Library/bin" "${PREFIX}"
  RESOLVED_DEPENDENCIES_VAR resolved
  UNRESOLVED_DEPENDENCIES_VAR unresolved
  CONFLICTING_DEPENDENCIES_PREFIX conflict
  PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-"
  POST_EXCLUDE_REGEXES "[Ss][Yy][Ss][Tt][Ee][Mm]32" "[Ss][Yy][Ss][Ww][Oo][Ww]64")
foreach(name IN LISTS conflict_FILENAMES)
  list(GET conflict_${name} 0 first) # the search order above decides
  list(APPEND resolved "${first}")
endforeach()
file(COPY ${resolved} DESTINATION "${OUT}")
if(unresolved)
  message(STATUS "Not bundled (expected to be part of Windows): ${unresolved}")
endif()

# The Visual C++ runtime is usually also in System32 on a build machine, but not
# necessarily on the user's.
file(GLOB runtime
  "${PREFIX}/vcruntime140*.dll" "${PREFIX}/msvcp140*.dll" "${PREFIX}/concrt140.dll"
  "${PREFIX}/Library/bin/vcruntime140*.dll" "${PREFIX}/Library/bin/msvcp140*.dll")
if(NOT runtime)
  message(FATAL_ERROR "Visual C++ runtime DLLs were not found in ${PREFIX}")
endif()
file(COPY ${runtime} DESTINATION "${OUT}")

file(COPY "${SOURCE}/packaging/licenses" "${SOURCE}/packaging/THIRD_PARTY_NOTICES.txt"
  DESTINATION "${OUT}")
# License files that conda-forge packages ship for the other bundled libraries.
file(GLOB packages "${PREFIX}/conda-meta/*.json")
foreach(meta IN LISTS packages)
  file(READ "${meta}" json)
  string(JSON name GET "${json}" name)
  string(JSON dir ERROR_VARIABLE err GET "${json}" extracted_package_dir)
  if(NOT err AND IS_DIRECTORY "${dir}/info/licenses")
    file(COPY "${dir}/info/licenses/" DESTINATION "${OUT}/licenses/packages/${name}")
  endif()
endforeach()
