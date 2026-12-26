/* Minimal stand-in for libXinerama's header: GLFW only needs this type and
   loads libXinerama.so.1 at runtime (and copes when it is absent). */
#ifndef _Xinerama_h
#define _Xinerama_h
#include <X11/Xlib.h>
typedef struct {
  int screen_number;
  short x_org, y_org;
  short width, height;
} XineramaScreenInfo;
#endif
