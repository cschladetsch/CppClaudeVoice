# Skill plugins: loadable modules speaking the C ABI in include/HeyPlugin.h.
# They are built into bin/plugins, where hey-computer looks by default.
function(hc_add_plugin name)
    add_library(${name} MODULE ${ARGN})
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/include)
    set_target_properties(${name} PROPERTIES
        PREFIX ""
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/bin/plugins
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/bin/plugins)
    foreach(cfg Debug Release RelWithDebInfo MinSizeRel)
        string(TOUPPER ${cfg} CFG)
        set_target_properties(${name} PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY_${CFG} ${CMAKE_SOURCE_DIR}/bin/plugins
            RUNTIME_OUTPUT_DIRECTORY_${CFG} ${CMAKE_SOURCE_DIR}/bin/plugins)
    endforeach()
    if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
        target_compile_options(${name} PRIVATE /W4)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra)
    endif()
    if(WIN32)
        target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
endfunction()

hc_add_plugin(dice dice/dice.c)
