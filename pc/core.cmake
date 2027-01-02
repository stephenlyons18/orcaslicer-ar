# Added to the engine's own build right after its project() (tools/pc.sh): liborcacore for Linux instead of Android, with the engine's
# sources unchanged. What Android has and Linux has not is named here.
set(ORCA_PC "${CMAKE_CURRENT_LIST_DIR}")
set(SLIC3R_OPENGL_ES ON)                      # the app draws with OpenGL ES 3 everywhere, through EGL, which Linux has too
add_compile_definitions(SLIC3R_OPENGL_ES=1 EGL_NO_X11 GLAD_GLES2_USE_SYSTEM_EGL=1)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include_directories(SYSTEM "${CMAKE_CURRENT_LIST_DIR}/include" "${ORCA_PC_GL_HEADERS}")
find_package(JNI REQUIRED COMPONENTS JVM)
include_directories(SYSTEM ${JNI_INCLUDE_DIRS})
foreach (_l android log jnigraphics fontconfig)   # Android's own libraries: nothing here. The 3D library is built without fontconfig (tools/pc.sh)
    add_library(${_l} INTERFACE)
endforeach ()
find_library(ORCA_PC_EGL NAMES EGL libEGL.so.1 REQUIRED)
find_library(ORCA_PC_GLES NAMES libGLESv2.so.2 GLESv2 HINTS "${ORCA_PC_GLES_DIR}" REQUIRED)      # of every Linux with a screen (package libgles2)
add_library(GLESv3 INTERFACE)
target_link_libraries(GLESv3 INTERFACE "${ORCA_PC_GLES}")
add_library(EGL INTERFACE)
target_link_libraries(EGL INTERFACE "${ORCA_PC_EGL}")
set(DBUS_INCLUDE_DIR "${CMAKE_CURRENT_LIST_DIR}/include")
set(DBUS_ARCH_INCLUDE_DIR "${DBUS_INCLUDE_DIR}")      # asked for on every Linux, used only by the desktop's own windows
set(DBUS_LIBRARIES dl)
set(OPENGL_opengl_LIBRARY "${ORCA_PC_EGL}")                      # the same
set(OPENGL_glx_LIBRARY "${ORCA_PC_EGL}")
set(OPENGL_INCLUDE_DIR "${ORCA_PC_GL_HEADERS}")
set(glfw3_DIR "${CMAKE_CURRENT_LIST_DIR}/none")
# The engine adds the core after everything else, but only for Android: here it is added where it asks for that option.
macro(option _name _text)
    _option("${_name}" "${_text}" ${ARGN})
    if ("${_name}" STREQUAL "ORCA_MOBILE_CORE")
        add_subdirectory("${CMAKE_SOURCE_DIR}/../mobile/core" "${CMAKE_BINARY_DIR}/mobile-core")
        target_sources(orcacore PRIVATE "${ORCA_PC}/log.cpp")
        target_link_libraries(orcacore PRIVATE "${ORCA_DEPS_PREFIX}/lib/libtbb.a" "${ORCA_DEPS_PREFIX}/lib/libtbbmalloc.a")
        target_link_options(orcacore PRIVATE "-B${ORCA_PC_LLD}" -fuse-ld=lld)      # the core is linked with options of the NDK's linker, which links for Linux too
        # Android's jni.h takes a JNIEnv** where everybody else's takes a void**
        set_source_files_properties("${CMAKE_SOURCE_DIR}/../mobile/core/src/Host.cpp" TARGET_DIRECTORY orcacore PROPERTIES COMPILE_OPTIONS -fpermissive)
        set_source_files_properties("${CMAKE_SOURCE_DIR}/../mobile/core/src/EditFilament.cpp" TARGET_DIRECTORY orcacore PROPERTIES COMPILE_OPTIONS "-include;${ORCA_PC}/include/wxstring_hash.h")
    endif ()
endmacro()
