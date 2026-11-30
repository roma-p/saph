// Built with MinGW-w64 only (tools/cross_windows.sh; not in src/engine/*.c). Halide's
// Windows code is MSVC's: its objects name _fltused, the marker MSVC's C runtime defines for
// code using floating point.
int _fltused = 0;
