// The warps' reduced copies and parameters. See warp.h.

#include "effects/warp.h"

#include <math.h>

const char *const ms_wrap_entries[3] = {"No", "Tile", "Reflect"};

int ms_warp_max_levels(int n) {
    int levels = 1;
    while (levels < MS_WARP_MAX_LEVELS && (n >> levels) >= 1)
        ++levels;
    return levels;
}

int ms_warp_levels_size(int length, int count) {
    int size = 0;
    for (int n = 0; n < count; ++n)
        size += length >> n;
    return size;
}

size_t ms_warp_levels_floats(int width, int height) {
    return (size_t)ms_warp_levels_size(width, ms_warp_max_levels(width)) *
           ms_warp_levels_size(height, ms_warp_max_levels(height)) * 4;
}

int ms_warp_make_levels(MsApi api, MsImage *source, MsImage *levels, double lod_x, double lod_y,
                        int width, int height, int *levels_x, int *levels_y) {
    *levels_x = (int)ceil(lod_x) + 1;
    *levels_y = (int)ceil(lod_y) + 1;
    if (*levels_x > ms_warp_max_levels(width))
        *levels_x = ms_warp_max_levels(width);
    if (*levels_y > ms_warp_max_levels(height))
        *levels_y = ms_warp_max_levels(height);
    const int w = ms_warp_levels_size(width, *levels_x), h = ms_warp_levels_size(height, *levels_y);
    levels->dim[0].extent = w;
    levels->dim[1].extent = h;
    levels->dim[1].stride = w * 4;
    const int status = ms_image_device(levels, api); // now that its size is known
    if (status != 0)
        return status;
    return MS_KERNEL(MS_K_DISTORT_LEVELS, api, MS_IMAGE("source", source),
                     MS_INT("levels_x", *levels_x), MS_INT("levels_y", *levels_y),
                     MS_IMAGE("output", levels));
}
