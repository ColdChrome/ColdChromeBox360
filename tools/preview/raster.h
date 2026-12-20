// Host preview rasteriser: draws the renderer's triangles the way Xenos does (1 sample per pixel at
// D3D9 pixel centres, Gouraud colour, bilinear atlas sampling, straight-alpha blending, scissor).
#ifndef CC_PREVIEW_RASTER_H
#define CC_PREVIEW_RASTER_H

#include <stdint.h>

#include "ui/renderer.h"

void raster_clear(uint32_t argb);
void raster_triangles(const cc_vertex_t *v, uint32_t count, const float clip[4]);
// Writes the frame as binary PPM (P6).
int raster_write_ppm(const char *path);

#endif
