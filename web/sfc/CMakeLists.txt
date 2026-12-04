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
    -sMODULARIZE
    -sEXPORT_ES6
    -sENVIRONMENT=worker
    -sALLOW_MEMORY_GROWTH
    -sSTACK_SIZE=1048576
    -sEXPORTED_FUNCTIONS=_malloc,_free
    -sEXPORTED_RUNTIME_METHODS=HEAPU8
)
if(ARES_WASM_STACK_SWITCHING)
  find_program(WASM_TOOLS wasm-tools REQUIRED)
  find_program(WASM_MERGE wasm-merge REQUIRED)
  set(fibers "${CMAKE_SOURCE_DIR}/libco/wasmfx.wat")
  # Preserve the Wasm import/export names until the two modules have been linked.
  target_link_options(web-sfc PRIVATE -lexports.js -Wl,--export=__stack_pointer)
  set_property(TARGET web-sfc APPEND PROPERTY LINK_DEPENDS "${fibers}")
  add_custom_command(TARGET web-sfc POST_BUILD
    COMMAND "${WASM_TOOLS}" parse "${fibers}" -o wasmfx.wasm
    COMMAND "${WASM_MERGE}" "${public_dir}/ares.wasm" core wasmfx.wasm env
            --enable-stack-switching --enable-reference-types --enable-gc --enable-exception-handling
            --enable-bulk-memory --enable-sign-ext --enable-nontrapping-float-to-int
            -o ares-linked.wasm
    COMMAND "${WASM_TOOLS}" validate --features stack-switching ares-linked.wasm
    COMMAND "${CMAKE_COMMAND}" -E rename ares-linked.wasm "${public_dir}/ares.wasm"
    VERBATIM)
else()
  target_link_options(web-sfc PRIVATE -sASYNCIFY)
endif()
foreach(asset IN ITEMS index.html player.js worker.js)
  configure_file(${asset} "${public_dir}/${asset}" COPYONLY)
endforeach()
