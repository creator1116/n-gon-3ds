#ifndef NGON_QUICKJS_POINTS_H
#define NGON_QUICKJS_POINTS_H

#include "quickjs.h"

bool ngon_quickjs_read_point(JSValueConst object, JSAtom x, JSAtom y, double *px, double *py);
bool ngon_quickjs_write_point(JSValueConst object, JSAtom x, JSAtom y, double px, double py);
bool ngon_quickjs_read_point_field(JSValueConst object, JSAtom field, JSAtom x, JSAtom y, double *px, double *py);
bool ngon_quickjs_read_number(JSValueConst object, JSAtom field, double *value);
bool ngon_quickjs_write_number(JSValueConst object, JSAtom field, double value);
bool ngon_quickjs_read_flag(JSValueConst object, JSAtom field, bool *value);

#endif
