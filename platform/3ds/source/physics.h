#ifndef NGON_PHYSICS_H
#define NGON_PHYSICS_H

#include "quickjs.h"

void physics_install(JSContext *ctx, JSValueConst global);
void physics_destroy(JSContext *ctx);

#endif
