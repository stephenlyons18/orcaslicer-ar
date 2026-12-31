# Added to the engine's own build right after its project() (tools/pc.sh): liborcacore for Linux instead of Android, with the engine's
# sources unchanged. What Android has and Linux has not is named here.
set(SLIC3R_OPENGL_ES ON)                      # the app draws with OpenGL ES 3 everywhere, through EGL, which Linux has too
add_compile_definitions(SLIC3R_OPENGL_ES=1 EGL_NO_X11)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include_directories(SYSTEM "${CMAKE_CURRENT_LIST_DIR}/include" "${ORCA_PC_GL_HEADERS}")
find_package(JNI REQUIRED COMPONENTS JVM)
include_directories(SYSTEM ${JNI_INCLUDE_DIRS})
foreach (_l android log jnigraphics GLESv3)   # Android's own libraries: nothing here (GL's functions are looked up while running)
    add_library(${_l} INTERFACE)
endforeach ()
find_library(ORCA_PC_EGL NAMES EGL libEGL.so.1 REQUIRED)
add_library(EGL INTERFACE)
target_link_libraries(EGL INTERFACE "${ORCA_PC_EGL}")
cmake_language(DEFER CALL add_subdirectory "${CMAKE_CURRENT_SOURCE_DIR}/../mobile/core" "${CMAKE_BINARY_DIR}/mobile-core")
cmake_language(DEFER CALL target_sources orcacore PRIVATE "${CMAKE_CURRENT_LIST_DIR}/log.cpp")
