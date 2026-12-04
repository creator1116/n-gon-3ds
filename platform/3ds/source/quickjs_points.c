#include "quickjs.c"
#include "quickjs_points.h"

/* Matter vectors begin with two ordinary numeric own properties. Keep the
   general QuickJS property APIs for every other object shape. */
static JSProperty *point_properties(JSValueConst value, JSAtom x, JSAtom y, bool writable)
{
    if (!JS_IsObject(value)) return NULL;
    JSObject *object = JS_VALUE_GET_OBJ(value);
    if (object->class_id != JS_CLASS_OBJECT || object->shape->prop_count < 2) return NULL;
    const JSShapeProperty *fields = get_shape_prop(object->shape);
    const unsigned mask = JS_PROP_TMASK | (writable ? JS_PROP_WRITABLE : 0);
    const unsigned flags = writable ? JS_PROP_WRITABLE : JS_PROP_NORMAL;
    if (fields[0].atom != x || fields[1].atom != y ||
        (fields[0].flags & mask) != flags || (fields[1].flags & mask) != flags ||
        !JS_IsNumber(object->prop[0].u.value) || !JS_IsNumber(object->prop[1].u.value)) return NULL;
    return object->prop;
}

static double point_number(JSValueConst value)
{
    return JS_VALUE_GET_TAG(value) == JS_TAG_INT ? JS_VALUE_GET_INT(value) : JS_VALUE_GET_FLOAT64(value);
}

bool ngon_quickjs_read_point(JSValueConst object, JSAtom x, JSAtom y, double *px, double *py)
{
    const JSProperty *fields = point_properties(object, x, y, false);
    if (!fields) return false;
    *px = point_number(fields[0].u.value);
    *py = point_number(fields[1].u.value);
    return true;
}

bool ngon_quickjs_write_point(JSValueConst object, JSAtom x, JSAtom y, double px, double py)
{
    JSProperty *fields = point_properties(object, x, y, true);
    if (!fields) return false;
    fields[0].u.value = __JS_NewFloat64(px);
    fields[1].u.value = __JS_NewFloat64(py);
    return true;
}
