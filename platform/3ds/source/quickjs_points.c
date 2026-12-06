#include "quickjs.c"
#include "quickjs_points.h"

size_t ngon_quickjs_heap_size(JSRuntime *runtime)
{
    return runtime->malloc_state.malloc_size;
}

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

bool ngon_quickjs_array_length(JSValueConst value, uint32_t *length)
{
    if (!JS_IsObject(value)) return false;
    const JSObject *array = JS_VALUE_GET_OBJ(value);
    if (array->class_id != JS_CLASS_ARRAY) return false;
    // QuickJS stores an ordinary array's length in its first property slot.
    const JSValue size = array->prop[0].u.value;
    if (JS_VALUE_GET_TAG(size) != JS_TAG_INT) return false;
    *length = JS_VALUE_GET_INT(size);
    return true;
}

// Dense array elements remain valid while these loops perform only direct data accesses.
// Return the prefix handled so callers can use the general property APIs from there.
static const JSValue *dense_values(JSValueConst value, uint32_t count)
{
    if (!JS_IsObject(value)) return NULL;
    const JSObject *array = JS_VALUE_GET_OBJ(value);
    if (array->class_id != JS_CLASS_ARRAY || !array->fast_array || count > array->u.array.count) return NULL;
    return array->u.array.u.values;
}

JSValue ngon_quickjs_get_array_item(JSContext *ctx, JSValueConst array, uint32_t index)
{
    const JSValue *values = index < UINT32_MAX ? dense_values(array, index + 1) : NULL;
    return values ? JS_DupValue(ctx, values[index]) : JS_GetPropertyUint32(ctx, array, index);
}

int ngon_quickjs_set_array_item(JSContext *ctx, JSValueConst array, uint32_t index, JSValue value)
{
    const JSValue *values = index < UINT32_MAX ? dense_values(array, index + 1) : NULL;
    if (!values) return JS_SetPropertyUint32(ctx, array, index, value);
    JSObject *object = JS_VALUE_GET_OBJ(array);
    set_value(ctx, &object->u.array.u.values[index], value);
    return 1;
}

int ngon_quickjs_set_array_length(JSContext *ctx, JSValueConst array, uint32_t length)
{
    if (JS_IsObject(array)) {
        JSObject *object = JS_VALUE_GET_OBJ(array);
        if (object->class_id == JS_CLASS_ARRAY) {
            return set_array_length(ctx, object, js_uint32(length), JS_PROP_THROW);
        }
    }
    return JS_SetProperty(ctx, array, JS_ATOM_length, js_uint32(length));
}

uint32_t ngon_quickjs_read_points(JSValueConst array, JSAtom x, JSAtom y, Point *points, uint32_t count)
{
    const JSValue *values = dense_values(array, count);
    if (!values) return 0;
    uint32_t i = 0;
    for (; i < count; ++i) {
        if (!ngon_quickjs_read_point(values[i], x, y, &points[i].x, &points[i].y)) break;
    }
    return i;
}

uint32_t ngon_quickjs_move_points(JSValueConst array, JSAtom x, JSAtom y, uint32_t count,
    Point movement, Point origin, double cosine, double sine, bool turn, Point *minimum, Point *maximum)
{
    const JSValue *values = dense_values(array, count);
    if (!values) return 0;
    uint32_t i = 0;
    for (; i < count; ++i) {
        JSProperty *fields = point_properties(values[i], x, y, true);
        if (!fields) break;
        Point point = {point_number(fields[0].u.value), point_number(fields[1].u.value)};
        point = ngon_move_point(point, movement, origin, cosine, sine, turn);
        fields[0].u.value = __JS_NewFloat64(point.x);
        fields[1].u.value = __JS_NewFloat64(point.y);
        ngon_extend_point_bounds(point, minimum, maximum);
    }
    return i;
}

uint32_t ngon_quickjs_rotate_points(JSValueConst array, JSAtom x, JSAtom y, uint32_t count,
    double cosine, double sine)
{
    const JSValue *values = dense_values(array, count);
    if (!values) return 0;
    uint32_t i = 0;
    for (; i < count; ++i) {
        JSProperty *fields = point_properties(values[i], x, y, true);
        if (!fields) break;
        const Point point = {point_number(fields[0].u.value), point_number(fields[1].u.value)};
        const Point rotated = ngon_rotate_point(point, cosine, sine);
        fields[0].u.value = __JS_NewFloat64(rotated.x);
        fields[1].u.value = __JS_NewFloat64(rotated.y);
    }
    return i;
}

static JSProperty *own_data_property(JSValueConst value, JSAtom field, bool writable)
{
    if (!JS_IsObject(value)) return NULL;
    JSObject *object = JS_VALUE_GET_OBJ(value);
    if (object->class_id != JS_CLASS_OBJECT) return NULL;
    const unsigned mask = JS_PROP_TMASK | (writable ? JS_PROP_WRITABLE : 0);
    const unsigned flags = writable ? JS_PROP_WRITABLE : JS_PROP_NORMAL;
    // Matter uses the same field order for many bodies and contacts. Verify
    // the atom and flags against each object's shape before using the hint.
    static uint16_t slots[512];
    const unsigned bucket = field & 511;
    const unsigned slot = slots[bucket];
    const JSShapeProperty *fields = get_shape_prop(object->shape);
    if (slot < object->shape->prop_count && fields[slot].atom == field) {
        return (fields[slot].flags & mask) == flags ? &object->prop[slot] : NULL;
    }
    JSProperty *property;
    const JSShapeProperty *shape = find_own_property(&property, object, field);
    if (shape && shape - fields <= UINT16_MAX) slots[bucket] = (uint16_t)(shape - fields);
    return shape && (shape->flags & mask) == flags ? property : NULL;
}

bool ngon_quickjs_array_field_length(JSValueConst object, JSAtom field, uint32_t *length)
{
    const JSProperty *property = own_data_property(object, field, false);
    return property && ngon_quickjs_array_length(property->u.value, length);
}

bool ngon_quickjs_read_field(JSValueConst object, JSAtom field, JSValue *value)
{
    const JSProperty *property = own_data_property(object, field, false);
    if (!property) return false;
    *value = property->u.value;
    return true;
}

JSValue ngon_quickjs_get_field(JSContext *ctx, JSValueConst object, JSAtom field)
{
    const JSProperty *property = own_data_property(object, field, false);
    return property ? JS_DupValue(ctx, property->u.value) : JS_GetProperty(ctx, object, field);
}

int ngon_quickjs_set_field(JSContext *ctx, JSValueConst object, JSAtom field, JSValue value)
{
    JSProperty *property = own_data_property(object, field, true);
    if (!property) return JS_SetProperty(ctx, object, field, value);
    set_value(ctx, &property->u.value, value);
    return 1;
}

bool ngon_quickjs_read_point_field(JSValueConst object, JSAtom field, JSAtom x, JSAtom y, double *px, double *py)
{
    const JSProperty *property = own_data_property(object, field, false);
    return property && ngon_quickjs_read_point(property->u.value, x, y, px, py);
}

bool ngon_quickjs_read_bounds(JSValueConst body, JSAtom bounds, JSAtom min, JSAtom max, JSAtom x, JSAtom y,
    Point *lower, Point *upper)
{
    const JSProperty *property = own_data_property(body, bounds, false);
    return property && ngon_quickjs_read_point_field(property->u.value, min, x, y, &lower->x, &lower->y) &&
        ngon_quickjs_read_point_field(property->u.value, max, x, y, &upper->x, &upper->y);
}

uint32_t ngon_quickjs_scan_bounds(JSValueConst bodies, JSAtom bounds, JSAtom min, JSAtom max, JSAtom x, JSAtom y,
    Point low, Point high, uint32_t index, uint32_t end, bool *matched)
{
    *matched = false;
    const JSValue *values = dense_values(bodies, end);
    if (!values) return index;
    for (; index < end; ++index) {
        Point lower, upper;
        if (!ngon_quickjs_read_bounds(values[index], bounds, min, max, x, y, &lower, &upper)) break;
        if (lower.x > high.x || upper.x < low.x || lower.y > high.y || upper.y < low.y) continue;
        *matched = lower.x <= high.x && upper.x >= low.x && lower.y <= high.y && upper.y >= low.y;
        break;
    }
    return index;
}

bool ngon_quickjs_clear_force(JSValueConst body, JSAtom force, JSAtom torque, JSAtom x, JSAtom y)
{
    const JSProperty *vector = own_data_property(body, force, false);
    if (!vector) return false;
    JSProperty *point = point_properties(vector->u.value, x, y, true);
    JSProperty *spin = own_data_property(body, torque, true);
    if (!point || !spin || !JS_IsNumber(spin->u.value)) return false;
    point[0].u.value = point[1].u.value = spin->u.value = JS_MKVAL(JS_TAG_INT, 0);
    return true;
}

bool ngon_quickjs_idle_constraint(JSValueConst body, JSAtom impulse, JSAtom x, JSAtom y, JSAtom angle)
{
    const JSProperty *vector = own_data_property(body, impulse, false);
    if (!vector) return false;
    double dx, dy, spin;
    return ngon_quickjs_read_point(vector->u.value, x, y, &dx, &dy) && dx == 0 && dy == 0 &&
        ngon_quickjs_read_number(vector->u.value, angle, &spin) && spin == 0;
}

uint32_t ngon_quickjs_scan_body_pairs(JSValueConst pairs, JSValueConst body, JSAtom a, JSAtom b,
    uint32_t index, uint32_t end)
{
    const JSValue *values = dense_values(pairs, end);
    if (!values || !JS_IsObject(body)) return index;
    const void *target = JS_VALUE_GET_PTR(body);
    for (; index < end; ++index) {
        const JSProperty *first = own_data_property(values[index], a, false);
        const JSProperty *second = own_data_property(values[index], b, false);
        // Let the event handler read accessors and other custom shapes in its
        // usual order. Only skip entries whose ordinary fields rule out a hit.
        if (!first || !second) break;
        if ((JS_IsObject(first->u.value) && JS_VALUE_GET_PTR(first->u.value) == target) ||
            (JS_IsObject(second->u.value) && JS_VALUE_GET_PTR(second->u.value) == target)) break;
    }
    return index;
}

bool ngon_quickjs_read_number(JSValueConst object, JSAtom field, double *value)
{
    const JSProperty *property = own_data_property(object, field, false);
    if (!property || !JS_IsNumber(property->u.value)) return false;
    *value = point_number(property->u.value);
    return true;
}

bool ngon_quickjs_write_number(JSValueConst object, JSAtom field, double value)
{
    JSProperty *property = own_data_property(object, field, true);
    if (!property || !JS_IsNumber(property->u.value)) return false;
    property->u.value = __JS_NewFloat64(value);
    return true;
}

bool ngon_quickjs_read_flag(JSValueConst object, JSAtom field, bool *value)
{
    const JSProperty *property = own_data_property(object, field, false);
    if (!property || !JS_IsBool(property->u.value)) return false;
    *value = JS_VALUE_GET_BOOL(property->u.value);
    return true;
}
