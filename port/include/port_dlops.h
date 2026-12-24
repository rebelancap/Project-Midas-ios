#ifndef PORT_DLOPS_H
#define PORT_DLOPS_H

/* The Apple port's own display-list opcodes: the ONE definition, included by
 * fast3d (port/fast3d/gbiex_compat.h) and by every emitter (gbi_extension.h's
 * PORT arm, chrlight.h, beanstage.c, extprobe.c). Emitted only by port/apple's
 * C, never by GoldenEye's lists, and never stored on disk.
 *
 * 0x52-0x56 since 1.1.0: upstream Project Midas 1.1.0
 * uses 0x4d-0x51, where these were, for its own HUD and spectator commands.
 * Check upstream's gbiex_compat.h and port_gbiex.h before adding one. */
#define G_SETTILEOFFSET_EXT 0x52 /* w0 low 3 bits = tile, w1 = s16 s << 16 | s16 t: 1/512 texel subtracted from the tile origin */
#define G_HDMESH_EXT        0x53 /* w1 = host pointer to a GfxHdMeshDraw (hdmesh.h) */
#define G_CHRLIGHT_EXT      0x54 /* w0 low byte 1 + w1 = host GfxChrLight: lit; 0: restore (chrlight.h) */
#define G_SETDEPTHBIAS_EXT  0x55 /* w1 = s16 push away from the eye, in depth steps (glPolygonOffset units) */
#define G_VTXPATCH_EXT      0x56 /* round 21: w1 = host block {n, n x (Vtx *, rgba)}: recolour Bean room Vtx (shot lights, beanstage.c) */

#endif
