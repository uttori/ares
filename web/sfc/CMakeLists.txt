option(ARES_SFC_DSP_CATCH_UP "Advance the DSP from the SMP to reduce browser fiber switches" ON)
# The option affects DSP layout in both the core and consumers of sfc.hpp.
if(ARES_SFC_DSP_CATCH_UP)
  target_compile_definitions(ares PUBLIC ARES_SFC_DSP_CATCH_UP)
endif()

add_custom_command(
  OUTPUT firmware.cpp firmware.hpp
  COMMAND $<TARGET_FILE:sourcery> "${CMAKE_CURRENT_SOURCE_DIR}/resource.bml" firmware.cpp firmware.hpp
  DEPENDS
    sourcery
    resource.bml
    "${CMAKE_SOURCE_DIR}/ares/System/Super Famicom/ipl.rom"
    "${CMAKE_SOURCE_DIR}/ares/System/Super Famicom/boards.bml"
  VERBATIM
)
add_executable(web-sfc host.cpp firmware.cpp firmware.hpp)
target_link_libraries(web-sfc PRIVATE ares::ares ares::nall libco)
set(public_dir "${CMAKE_BINARY_DIR}/public")
set_target_properties(web-sfc PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${public_dir}" OUTPUT_NAME ares SUFFIX ".mjs")
target_link_options(
  web-sfc
  PRIVATE
    --no-entry
    -Wl,--lto-O3
    -sASYNCIFY
    -sMODULARIZE
    -sEXPORT_ES6
    -sENVIRONMENT=worker
    -sALLOW_MEMORY_GROWTH
    -sSTACK_SIZE=1048576
    -sEXPORTED_FUNCTIONS=_malloc,_free
    -sEXPORTED_RUNTIME_METHODS=HEAPU8
)
foreach(asset IN ITEMS index.html player.js worker.js)
  configure_file(${asset} "${public_dir}/${asset}" COPYONLY)
endforeach()
