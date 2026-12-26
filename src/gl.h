// GLES 3 on Linux, desktop GL 3.3 through glad on Windows
#pragma once
#ifdef _WIN32
#include <glad/gl.h>
#define GLSL_HEADER "#version 330 core\n"
#else
#include <GLES3/gl3.h>
#define GLSL_HEADER "#version 300 es\n"
#endif
