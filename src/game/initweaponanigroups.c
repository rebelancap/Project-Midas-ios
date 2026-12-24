#include <ultra64.h>
#include "model.h"

//uncomment when actor is worked on
//#include "chr.h"
#ifdef PORT
/* D-219: the real prototype (chr.c), not an `extern s32` object whose
 * address happened to be the function's. */
struct Vertex *get_ptr_allocated_block_for_vertices(s32 numvertices);
#else
/* chr.c's function: declared as one (not a data symbol) so -flto can merge
 * the TUs; the s32 is the same truncated address as before */
extern void get_ptr_allocated_block_for_vertices(int param_1);
#endif

void init_weapon_animation_groups_maybe(void) {
#ifdef PORT
    set_vtxallocator(get_ptr_allocated_block_for_vertices);
#else
    set_vtxallocator((s32) get_ptr_allocated_block_for_vertices);
#endif
    initWeaponAnimGroups();
}
