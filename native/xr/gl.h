// OpenGL ES 3 everywhere. On a PC the context may also be a desktop one that takes the ES shaders (GL_ARB_ES3_compatibility);
// the few things such a context does differently ask desktopGl().
#pragma once
#include <GLES3/gl3.h>
#include <cstring>
#define OXR_GLSL_HEADER "#version 300 es\nprecision highp float;\n"

namespace oxr {
inline bool desktopGl() { const char* v = (const char*)glGetString(GL_VERSION); return v && std::strncmp(v, "OpenGL ES", 9) != 0; }
}
