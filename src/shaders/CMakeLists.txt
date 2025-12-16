	# Build GLSL shaders
add_custom_target(shaders)

set(SHADERS_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}" PARENT_SCOPE)
set(SHADER_FILES march.comp)

foreach(FILE ${SHADER_FILES})
    get_filename_component(FILE_WE ${FILE} NAME_WE)
    add_custom_command(TARGET shaders
            COMMAND glslangValidator -V ${FILE} -o ${CMAKE_CURRENT_BINARY_DIR}/${FILE_WE}.spv
            MAIN_DEPENDENCY ${FILE}
            COMMENT "GLSL ${FILE}"
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            VERBATIM
            )
endforeach(FILE)
