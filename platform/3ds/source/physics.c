#include "physics.h"
#include "quickjs_points.h"

#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

enum { MAX_NATIVE_VERTICES = 96 };
enum { POLYGON_SLOTS = 512, POLYGON_POINTS = 6144 };
enum { PAIR_KEY_SLOTS = 1024 };

typedef struct { const Point *points; uint32_t length; unsigned cache_slot; } Polygon;
typedef struct { double min, max; } Projection;
typedef struct { JSValue vertices; Polygon polygon, axes; unsigned cache_slot; } ContactShape;
typedef struct {
    JSValue array;
    Polygon polygon;
    const Point *projected_axes;
    Projection *projections;
    uint32_t projected_count;
    Point lower, upper;
    bool bounds_ready;
} CachedPolygon;
typedef struct {
    const void *key;
    JSValue body;
    ContactShape shape;
    Point position;
    double id;
    bool has_position, has_id;
} CachedContact;
typedef struct { uint32_t low, high; JSAtom atom; } CachedPairKey;

static Point polygon_points[POLYGON_POINTS];
static Projection polygon_projections[POLYGON_POINTS];
static CachedPolygon polygons[POLYGON_SLOTS];
static CachedContact contact_shapes[POLYGON_SLOTS];
static CachedPairKey pair_keys[PAIR_KEY_SLOTS];
static uint16_t polygon_slots[POLYGON_SLOTS];
static uint16_t contact_slots[POLYGON_SLOTS];
static unsigned polygon_count, point_count, projection_count, contact_count;
static bool polygon_cache_enabled;

static JSAtom x_atom, y_atom, min_atom, max_atom, length_atom, axis_atom, overlap_atom;

enum SolverField {
    ACTIVE, SENSOR, COLLISION, PARENT_A, PARENT_B, POSITION, PREVIOUS, VELOCITY,
    ANGLE, PREVIOUS_ANGLE, SPIN, STATIC, SLEEPING, INVERSE_MASS, INVERSE_INERTIA,
    NORMAL, TANGENT, CONTACTS, VERTEX, NORMAL_IMPULSE, TANGENT_IMPULSE, SEPARATION,
    FRICTION, STATIC_FRICTION, RESTITUTION, BOUNDS, POSITION_IMPULSE, TOTAL_CONTACTS, PENETRATION, SLOP,
    TIME_SCALE, AIR_FRICTION, FORCE, MASS, TORQUE, INERTIA, SPEED, ANGULAR_SPEED, PARTS, VERTICES, AXES,
    COLLISION_FILTER, CATEGORY, MASK, GROUP, INDEX, BODY_A, BODY_B, POINT_A, POINT_B, ANGLE_A, ANGLE_B,
    LENGTH, STIFFNESS, DAMPING, ANGULAR_STIFFNESS, CONSTRAINT_IMPULSE, ID,
    TIME_UPDATED, DEPTH, PAIR, SUPPORTS, CONTACT_TABLE, VERTEX_BODY, NOT_HOLDABLE,
    ACCELERATION, MOB_GRAVITY, PAIR_TABLE, COLLIDED, PARENT, PAIR_LIST, CONFIRMED,
    COLLISION_START, COLLISION_ACTIVE, COLLISION_END, MOB, ALIVE, RAY_DISTANCE, RAY_BODY, RAY_V1, RAY_V2, FIELD_COUNT
};

static JSAtom solver_atoms[FIELD_COUNT];
static const char *solver_names[FIELD_COUNT] = {
    "isActive", "isSensor", "collision", "parentA", "parentB", "position", "positionPrev", "velocity",
    "angle", "anglePrev", "angularVelocity", "isStatic", "isSleeping", "inverseMass", "inverseInertia",
    "normal", "tangent", "activeContacts", "vertex", "normalImpulse", "tangentImpulse", "separation",
    "friction", "frictionStatic", "restitution", "bounds", "positionImpulse", "totalContacts", "penetration", "slop",
    "timeScale", "frictionAir", "force", "mass", "torque", "inertia", "speed", "angularSpeed", "parts", "vertices", "axes",
    "collisionFilter", "category", "mask", "group", "index", "bodyA", "bodyB", "pointA", "pointB", "angleA", "angleB",
    "length", "stiffness", "damping", "angularStiffness", "constraintImpulse", "id",
    "timeUpdated", "depth", "pair", "supports", "contacts", "body", "isNotHoldable",
    "accelMag", "g", "table", "collided", "parent", "list", "confirmedActive",
    "collisionStart", "collisionActive", "collisionEnd", "mob", "alive", "dist2", "who", "v1", "v2",
};

typedef struct {
    JSValue object, previous_vector, velocity_vector;
    Point position, previous, velocity;
    double angle, previous_angle, spin, inverse_mass, inverse_inertia;
    bool fixed;
} SolverBody;

typedef struct {
    JSValue object;
    Point offset_a, offset_b;
    double normal_impulse, tangent_impulse, effective_mass;
} SolverContact;

typedef struct {
    SolverBody *a, *b;
    Point normal, tangent;
    double separation, friction, friction_limit, restitution;
    uint32_t contact_count;
    SolverContact contacts[2];
} SolverPair;

static void *solver_workspace;
static size_t solver_workspace_size;
static bool solver_workspace_busy;

static void *acquire_solver_workspace(JSContext *ctx, size_t bytes)
{
    // An accessor can re-enter Matter while the current solver is still active.
    if (solver_workspace_busy) return js_malloc(ctx, bytes);
    if (solver_workspace_size < bytes) {
        const size_t capacity = bytes + bytes / 4;
        void *grown = js_realloc(ctx, solver_workspace, capacity);
        if (!grown) return NULL;
        solver_workspace = grown;
        solver_workspace_size = capacity;
    }
    solver_workspace_busy = true;
    return solver_workspace;
}

static void release_solver_workspace(JSContext *ctx, void *buffer)
{
    if (buffer == solver_workspace) solver_workspace_busy = false;
    else js_free(ctx, buffer);
}

static double number(JSContext *ctx, JSValueConst value)
{
    const int tag = JS_VALUE_GET_TAG(value);
    if (tag == JS_TAG_INT) return JS_VALUE_GET_INT(value);
    if (JS_TAG_IS_FLOAT64(tag)) return JS_VALUE_GET_FLOAT64(value);
    double result = NAN;
    JS_ToFloat64(ctx, &result, value);
    return result;
}

static double read_number(JSContext *ctx, JSValueConst object, JSAtom atom)
{
    double fast;
    if (ngon_quickjs_read_number(object, atom, &fast)) return fast;
    JSValue value = JS_GetProperty(ctx, object, atom);
    double result = number(ctx, value);
    JS_FreeValue(ctx, value);
    return result;
}

static Point read_point(JSContext *ctx, JSValueConst object)
{
    Point point;
    if (ngon_quickjs_read_point(object, x_atom, y_atom, &point.x, &point.y)) return point;
    return (Point){read_number(ctx, object, x_atom), read_number(ctx, object, y_atom)};
}

static void write_point(JSContext *ctx, JSValueConst object, Point point)
{
    if (ngon_quickjs_write_point(object, x_atom, y_atom, point.x, point.y)) return;
    JS_SetProperty(ctx, object, x_atom, JS_NewFloat64(ctx, point.x));
    JS_SetProperty(ctx, object, y_atom, JS_NewFloat64(ctx, point.y));
}

static uint32_t count_values(JSContext *ctx, JSValueConst array)
{
    uint32_t length = 0;
    if (ngon_quickjs_array_length(array, &length)) return length;
    JSValue value = JS_GetProperty(ctx, array, length_atom);
    JS_ToUint32(ctx, &length, value);
    JS_FreeValue(ctx, value);
    return length;
}

static Point read_at(JSContext *ctx, JSValueConst array, uint32_t index)
{
    JSValue object = ngon_quickjs_get_array_item(ctx, array, index);
    Point point = read_point(ctx, object);
    JS_FreeValue(ctx, object);
    return point;
}

static void clear_polygon_cache(JSContext *ctx)
{
    for (unsigned i = 0; i < contact_count; ++i) {
        CachedContact *contact = &contact_shapes[contact_slots[i]];
        JS_FreeValue(ctx, contact->body);
        contact->key = NULL;
    }
    for (unsigned i = 0; i < polygon_count; ++i) {
        const unsigned slot = polygon_slots[i];
        JS_FreeValue(ctx, polygons[slot].array);
        polygons[slot].polygon.points = NULL;
        polygons[slot].projected_axes = NULL;
        polygons[slot].projected_count = 0;
        polygons[slot].bounds_ready = false;
    }
    polygon_count = 0;
    point_count = 0;
    projection_count = 0;
    contact_count = 0;
}

static JSValue cache_polygons(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    clear_polygon_cache(ctx);
    polygon_cache_enabled = argc && JS_ToBool(ctx, args[0]) > 0;
    return JS_UNDEFINED;
}

static Polygon read_polygon(JSContext *ctx, JSValueConst array, Point *scratch)
{
    CachedPolygon *entry = NULL;
    unsigned slot = 0;
    if (polygon_cache_enabled && JS_IsObject(array)) {
        void *key = JS_VALUE_GET_PTR(array);
        uintptr_t address = (uintptr_t)key;
        slot = ((address >> 4) ^ (address >> 12)) & (POLYGON_SLOTS - 1);
        for (unsigned i = 0; i < POLYGON_SLOTS; ++i) {
            CachedPolygon *candidate = &polygons[slot];
            if (!candidate->polygon.points) { entry = candidate; break; }
            if (JS_VALUE_GET_PTR(candidate->array) == key) return candidate->polygon;
            slot = (slot + 1) & (POLYGON_SLOTS - 1);
        }
    }
    uint32_t length = count_values(ctx, array);
    if (!length || length > MAX_NATIVE_VERTICES) return (Polygon){.length = length};
    Polygon polygon = {.points = scratch, .length = length};
    Point *points = scratch;
    if (entry && length <= POLYGON_POINTS - point_count) {
        points = &polygon_points[point_count];
        point_count += length;
        polygon_slots[polygon_count++] = slot;
        entry->array = JS_DupValue(ctx, array);
        polygon.points = points;
        polygon.cache_slot = slot + 1;
        entry->polygon = polygon;
    }
    for (uint32_t i = ngon_quickjs_read_points(array, x_atom, y_atom, points, length); i < length; ++i) {
        points[i] = read_at(ctx, array, i);
    }
    return polygon;
}

static Point rotate(Point point, double cosine, double sine)
{
    return ngon_rotate_point(point, cosine, sine);
}

static double dot(Point point, Point axis)
{
    return point.x * axis.x + point.y * axis.y;
}

static void update_bounds(JSContext *ctx, JSValueConst bounds, Point minimum, Point maximum,
    Point velocity, bool sweep)
{
    if (sweep) {
        if (velocity.x > 0) maximum.x += velocity.x;
        else minimum.x += velocity.x;
        if (velocity.y > 0) maximum.y += velocity.y;
        else minimum.y += velocity.y;
    }
    JSValue min_value = ngon_quickjs_get_field(ctx, bounds, min_atom);
    JSValue max_value = ngon_quickjs_get_field(ctx, bounds, max_atom);
    write_point(ctx, min_value, minimum);
    write_point(ctx, max_value, maximum);
    JS_FreeValue(ctx, min_value);
    JS_FreeValue(ctx, max_value);
}

static void transform_vertices(JSContext *ctx, JSValueConst vertices, JSValueConst bounds,
    Point movement, bool move, const Point *velocity, Point origin, double cosine, double sine, bool turn)
{
    Point min = {INFINITY, INFINITY};
    Point max = {-INFINITY, -INFINITY};
    const uint32_t count = count_values(ctx, vertices);
    const uint32_t moved = move ? ngon_quickjs_move_points(vertices, x_atom, y_atom, count,
        movement, origin, cosine, sine, turn, &min, &max) : 0;
    for (uint32_t i = moved; i < count; ++i) {
        JSValue vertex = ngon_quickjs_get_array_item(ctx, vertices, i);
        Point p = read_point(ctx, vertex);
        if (move) {
            p = ngon_move_point(p, movement, origin, cosine, sine, turn);
            write_point(ctx, vertex, p);
        }
        JS_FreeValue(ctx, vertex);
        ngon_extend_point_bounds(p, &min, &max);
    }
    update_bounds(ctx, bounds, min, max, velocity ? *velocity : (Point){0, 0}, velocity != NULL);
}

static void move_shape(JSContext *ctx, JSValueConst part, Point movement, Point velocity, Point origin,
    double cosine, double sine, bool turn)
{
    JSValue vertices = ngon_quickjs_get_field(ctx, part, solver_atoms[VERTICES]);
    JSValue bounds = ngon_quickjs_get_field(ctx, part, solver_atoms[BOUNDS]);
    transform_vertices(ctx, vertices, bounds, movement, true, &velocity, origin, cosine, sine, turn);
    JS_FreeValue(ctx, vertices);
    JS_FreeValue(ctx, bounds);
    if (turn) {
        JSValue axes = ngon_quickjs_get_field(ctx, part, solver_atoms[AXES]);
        const uint32_t length = count_values(ctx, axes);
        const uint32_t rotated = ngon_quickjs_rotate_points(axes, x_atom, y_atom, length, cosine, sine);
        for (uint32_t i = rotated; i < length; ++i) {
            JSValue axis = ngon_quickjs_get_array_item(ctx, axes, i);
            write_point(ctx, axis, rotate(read_point(ctx, axis), cosine, sine));
            JS_FreeValue(ctx, axis);
        }
        JS_FreeValue(ctx, axes);
    }
}

static JSValue bounds_only(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 2) return JS_ThrowTypeError(ctx, "missing Matter.js bounds parameters");
    bool sweep = argc > 2 && JS_IsObject(args[2]);
    Point velocity = sweep ? read_point(ctx, args[2]) : (Point){0, 0};
    transform_vertices(ctx, args[1], args[0], (Point){0, 0}, false, sweep ? &velocity : NULL, (Point){0, 0}, 1, 0, false);
    return JS_UNDEFINED;
}

static void project(const Point *points, uint32_t count, Point axis, double *minimum, double *maximum)
{
    double min = dot(points[0], axis), max = min;
    for (uint32_t i = 1; i < count; ++i) {
        double projection = dot(points[i], axis);
        if (projection > max) max = projection;
        else if (projection < min) min = projection;
    }
    *minimum = min;
    *maximum = max;
}

static void project_polygon(Polygon polygon, Point axis, double *minimum, double *maximum)
{
    const CachedPolygon *cached = polygon.cache_slot ? &polygons[polygon.cache_slot - 1] : NULL;
    if (cached && cached->bounds_ready) {
        if (axis.y == 0 && (axis.x == 1 || axis.x == -1)) {
            *minimum = axis.x > 0 ? cached->lower.x : -cached->upper.x;
            *maximum = axis.x > 0 ? cached->upper.x : -cached->lower.x;
            return;
        }
        if (axis.x == 0 && (axis.y == 1 || axis.y == -1)) {
            *minimum = axis.y > 0 ? cached->lower.y : -cached->upper.y;
            *maximum = axis.y > 0 ? cached->upper.y : -cached->lower.y;
            return;
        }
    }
    project(polygon.points, polygon.length, axis, minimum, maximum);
}

typedef struct { uint32_t axis; double depth; } AxisOverlap;

static AxisOverlap polygon_overlap(JSContext *ctx, Polygon a, Polygon b, Polygon axes, JSValueConst axis_values)
{
    CachedPolygon *cached = NULL;
    if (a.cache_slot && axes.cache_slot) {
        CachedPolygon *entry = &polygons[a.cache_slot - 1];
        if (!entry->projected_axes && axes.length <= POLYGON_POINTS - projection_count) {
            entry->projected_axes = axes.points;
            entry->projections = polygon_projections + projection_count;
            projection_count += axes.length;
        }
        if (entry->projected_axes == axes.points) cached = entry;
    }
    AxisOverlap best = {0, DBL_MAX};
    for (uint32_t i = 0; i < axes.length; ++i) {
        Point axis = axes.points ? axes.points[i] : read_at(ctx, axis_values, i);
        double a_min, a_max, b_min, b_max;
        if (cached && i < cached->projected_count) {
            a_min = cached->projections[i].min;
            a_max = cached->projections[i].max;
        } else {
            project_polygon(a, axis, &a_min, &a_max);
            if (cached) cached->projections[cached->projected_count++] = (Projection){a_min, a_max};
        }
        project_polygon(b, axis, &b_min, &b_max);
        double ab = a_max - b_min, ba = b_max - a_min;
        double overlap = ab < ba ? ab : ba;
        if (overlap < best.depth) {
            best = (AxisOverlap){i, overlap};
            if (overlap <= 0) break;
        }
    }
    return best;
}

static JSValue overlap_axes(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 4) return JS_ThrowTypeError(ctx, "missing Matter.js collision parameters");
    Point scratch_a[MAX_NATIVE_VERTICES], scratch_b[MAX_NATIVE_VERTICES], scratch_axes[MAX_NATIVE_VERTICES];
    Polygon a = read_polygon(ctx, args[1], scratch_a);
    Polygon b = read_polygon(ctx, args[2], scratch_b);
    if (!a.points || !b.points) return JS_FALSE;
    Polygon axes = read_polygon(ctx, args[3], scratch_axes);
    const AxisOverlap best = polygon_overlap(ctx, a, b, axes, args[3]);
    JS_SetProperty(ctx, args[0], axis_atom, ngon_quickjs_get_array_item(ctx, args[3], best.axis));
    JS_SetProperty(ctx, args[0], overlap_atom, JS_NewFloat64(ctx, best.depth));
    return JS_TRUE;
}

static bool polygon_contains(Polygon polygon, Point point)
{
    if (!polygon.length) return true;
    Point previous = polygon.points[polygon.length - 1];
    for (uint32_t i = 0; i < polygon.length; ++i) {
        Point next = polygon.points[i];
        if ((point.x - previous.x) * (next.y - previous.y) +
            (point.y - previous.y) * (previous.x - next.x) > 0) return false;
        previous = next;
    }
    return true;
}

static JSValue contains_point(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 2) return JS_ThrowTypeError(ctx, "missing Matter.js polygon query parameters");
    Point scratch[MAX_NATIVE_VERTICES];
    Polygon polygon = read_polygon(ctx, args[0], scratch);
    if (!polygon.length) return JS_TRUE;
    if (!polygon.points) return JS_UNDEFINED;
    return JS_NewBool(ctx, polygon_contains(polygon, read_point(ctx, args[1])));
}

static Point solver_point(JSContext *ctx, JSValueConst object, enum SolverField field)
{
    Point fast;
    if (ngon_quickjs_read_point_field(object, solver_atoms[field], x_atom, y_atom, &fast.x, &fast.y)) return fast;
    JSValue value = JS_GetProperty(ctx, object, solver_atoms[field]);
    Point point = read_point(ctx, value);
    JS_FreeValue(ctx, value);
    return point;
}

static bool solver_flag(JSContext *ctx, JSValueConst object, enum SolverField field)
{
    bool fast;
    if (ngon_quickjs_read_flag(object, solver_atoms[field], &fast)) return fast;
    JSValue value = JS_GetProperty(ctx, object, solver_atoms[field]);
    bool result = JS_ToBool(ctx, value) > 0;
    JS_FreeValue(ctx, value);
    return result;
}

static bool support_indices(JSContext *ctx, JSValueConst vertices, Polygon polygon, Point origin,
    Point normal, uint32_t indices[2])
{
    double best_distance = DBL_MAX;
    uint32_t nearest = 0;
    for (uint32_t i = 0; i < polygon.length; ++i) {
        Point vertex = polygon.points[i];
        double distance = dot(normal, (Point){origin.x - vertex.x, origin.y - vertex.y});
        if (distance < best_distance) { best_distance = distance; nearest = i; }
    }
    if (best_distance == DBL_MAX) return false;
    JSValue best = ngon_quickjs_get_array_item(ctx, vertices, nearest);
    const double index = read_number(ctx, best, solver_atoms[INDEX]);
    JS_FreeValue(ctx, best);
    if (!(index >= 0 && index < polygon.length && (uint32_t)index == index)) return false;
    const uint32_t vertex = (uint32_t)index;
    const uint32_t before = vertex == 0 ? polygon.length - 1 : vertex - 1;
    const uint32_t after = vertex + 1 == polygon.length ? 0 : vertex + 1;
    Point a = polygon.points[before], b = polygon.points[after];
    double distance_a = dot(normal, (Point){origin.x - a.x, origin.y - a.y});
    double distance_b = dot(normal, (Point){origin.x - b.x, origin.y - b.y});
    indices[0] = nearest;
    indices[1] = distance_b < distance_a ? after : before;
    return true;
}

static JSValue find_supports(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 5) return JS_ThrowTypeError(ctx, "missing Matter.js support parameters");
    JSValue vertices = JS_GetProperty(ctx, args[1], solver_atoms[VERTICES]);
    Point scratch[MAX_NATIVE_VERTICES];
    Polygon polygon = read_polygon(ctx, vertices, scratch);
    Point normal = read_point(ctx, args[2]);
    const double direction = number(ctx, args[3]);
    normal.x *= direction;
    normal.y *= direction;
    uint32_t indices[2];
    const bool found = polygon.points && support_indices(ctx, vertices, polygon,
        solver_point(ctx, args[0], POSITION), normal, indices);
    if (found) {
        ngon_quickjs_set_array_item(ctx, args[4], 0, ngon_quickjs_get_array_item(ctx, vertices, indices[0]));
        ngon_quickjs_set_array_item(ctx, args[4], 1, ngon_quickjs_get_array_item(ctx, vertices, indices[1]));
    }
    JS_FreeValue(ctx, vertices);
    return JS_NewBool(ctx, found);
}

static bool read_contact_shape(JSContext *ctx, JSValueConst body, ContactShape *shape,
    Point *vertex_storage, Point *axis_storage)
{
    const void *key = JS_IsObject(body) ? JS_VALUE_GET_PTR(body) : NULL;
    CachedContact *entry = NULL;
    unsigned slot = 0;
    if (polygon_cache_enabled && key) {
        const uintptr_t address = (uintptr_t)key;
        slot = ((address >> 4) ^ (address >> 12)) & (POLYGON_SLOTS - 1);
        for (unsigned i = 0; i < POLYGON_SLOTS; ++i) {
            CachedContact *candidate = &contact_shapes[slot];
            if (!candidate->key) { entry = candidate; break; }
            if (candidate->key == key) {
                *shape = candidate->shape;
                return false;
            }
            slot = (slot + 1) & (POLYGON_SLOTS - 1);
        }
    }
    shape->cache_slot = 0;
    shape->vertices = ngon_quickjs_get_field(ctx, body, solver_atoms[VERTICES]);
    JSValue axes = ngon_quickjs_get_field(ctx, body, solver_atoms[AXES]);
    shape->polygon = read_polygon(ctx, shape->vertices, vertex_storage);
    shape->axes = read_polygon(ctx, axes, axis_storage);
    JS_FreeValue(ctx, axes);
    if (entry && shape->polygon.cache_slot && shape->axes.cache_slot) {
        // The polygon cache retains vertices and coordinates for this pass.
        shape->cache_slot = slot + 1;
        *entry = (CachedContact){.key = key, .body = JS_DupValue(ctx, body), .shape = *shape};
        contact_slots[contact_count++] = slot;
    }
    return true;
}

static Point contact_position(JSContext *ctx, JSValueConst body, const ContactShape *shape)
{
    if (shape->cache_slot) {
        CachedContact *entry = &contact_shapes[shape->cache_slot - 1];
        if (!entry->has_position) {
            entry->has_position = ngon_quickjs_read_point_field(body, solver_atoms[POSITION], x_atom, y_atom,
                &entry->position.x, &entry->position.y);
        }
        if (entry->has_position) return entry->position;
    }
    return solver_point(ctx, body, POSITION);
}

static bool contact_id(JSContext *ctx, JSValueConst body, const ContactShape *shape, double *id)
{
    if (shape->cache_slot) {
        CachedContact *entry = &contact_shapes[shape->cache_slot - 1];
        if (!entry->has_id) entry->has_id = ngon_quickjs_read_number(body, solver_atoms[ID], &entry->id);
        if (entry->has_id) { *id = entry->id; return true; }
    } else if (ngon_quickjs_read_number(body, solver_atoms[ID], id)) return true;
    *id = read_number(ctx, body, solver_atoms[ID]);
    return false;
}

typedef struct {
    double depth;
    double id_a, id_b;
    Point normal;
    bool swap, numeric_ids;
    JSValue supports[2];
} Manifold;

static const CachedPolygon *polygon_bounds(Polygon polygon)
{
    if (!polygon.cache_slot) return NULL;
    CachedPolygon *entry = &polygons[polygon.cache_slot - 1];
    if (!entry->bounds_ready) {
        Point lower = polygon.points[0], upper = lower;
        for (uint32_t i = 0; i < polygon.length; ++i) {
            const Point point = polygon.points[i];
            if (!isfinite(point.x) || !isfinite(point.y)) return NULL;
            ngon_extend_point_bounds(point, &lower, &upper);
        }
        entry->lower = lower;
        entry->upper = upper;
        entry->bounds_ready = true;
    }
    return entry;
}

static bool separated(double low, double high)
{
    // Swept bounds admit nearby fast bodies. Reject only a clear gap in the
    // current vertices, leaving touching edges to the regular SAT pass.
    return low > high && low - high > (fabs(low) + fabs(high) + 1) * 1e-12;
}

static int contact_manifold(JSContext *ctx, JSValueConst a, JSValueConst b, ContactShape *shape_a,
    ContactShape *shape_b, Manifold *result)
{
    if (!shape_a->polygon.points || !shape_b->polygon.points ||
        !shape_a->axes.points || !shape_b->axes.points) return -1;
    const CachedPolygon *bounds_a = polygon_bounds(shape_a->polygon);
    const CachedPolygon *bounds_b = polygon_bounds(shape_b->polygon);
    if (bounds_a && bounds_b && (separated(bounds_a->lower.x, bounds_b->upper.x) ||
        separated(bounds_b->lower.x, bounds_a->upper.x) || separated(bounds_a->lower.y, bounds_b->upper.y) ||
        separated(bounds_b->lower.y, bounds_a->upper.y))) return 0;
    const AxisOverlap first = polygon_overlap(ctx, shape_a->polygon, shape_b->polygon, shape_a->axes, JS_UNDEFINED);
    if (first.depth <= 0) return 0;
    const AxisOverlap second = polygon_overlap(ctx, shape_b->polygon, shape_a->polygon, shape_b->axes, JS_UNDEFINED);
    if (second.depth <= 0) return 0;
    if (first.depth == DBL_MAX || second.depth == DBL_MAX) return -1;
    const bool first_axis = first.depth < second.depth;
    Point normal = first_axis ? shape_a->axes.points[first.axis] : shape_b->axes.points[second.axis];
    Point pos_a = contact_position(ctx, a, shape_a), pos_b = contact_position(ctx, b, shape_b);
    const bool numeric_a = contact_id(ctx, a, shape_a, &result->id_a);
    const bool numeric_b = contact_id(ctx, b, shape_b, &result->id_b);
    result->numeric_ids = numeric_a && numeric_b;
    const bool swap = !(result->id_a < result->id_b);
    if (swap) {
        ContactShape *shape = shape_a;
        shape_a = shape_b;
        shape_b = shape;
        Point pos = pos_a;
        pos_a = pos_b;
        pos_b = pos;
    }
    if (!(dot(normal, (Point){pos_b.x - pos_a.x, pos_b.y - pos_a.y}) < 0)) {
        normal.x = -normal.x;
        normal.y = -normal.y;
    }
    uint32_t indices[2];
    JSValue *supports = result->supports;
    int count = 0;
    if (!support_indices(ctx, shape_b->vertices, shape_b->polygon, pos_a, normal, indices)) return -1;
    for (unsigned i = 0; i < 2; ++i) {
        if (polygon_contains(shape_a->polygon, shape_b->polygon.points[indices[i]])) {
            supports[count++] = ngon_quickjs_get_array_item(ctx, shape_b->vertices, indices[i]);
        }
    }
    if (count < 2) {
        if (!support_indices(ctx, shape_a->vertices, shape_a->polygon, pos_b,
            (Point){-normal.x, -normal.y}, indices)) {
            if (count) JS_FreeValue(ctx, supports[0]);
            return -1;
        }
        for (unsigned i = 0; i < 2 && count < 2; ++i) {
            if (polygon_contains(shape_b->polygon, shape_a->polygon.points[indices[i]])) {
                supports[count++] = ngon_quickjs_get_array_item(ctx, shape_a->vertices, indices[i]);
            }
        }
        // Matter reuses the support array. Its fallback after the second
        // search therefore takes the first vertex on body A.
        if (!count) supports[count++] = ngon_quickjs_get_array_item(ctx, shape_a->vertices, indices[0]);
    }
    result->depth = first_axis ? first.depth : second.depth;
    result->normal = normal;
    result->swap = swap;
    return count;
}

static int read_manifold(JSContext *ctx, JSValueConst a, JSValueConst b, Manifold *result)
{
    ContactShape shape_a, shape_b;
    Point vertices_a[MAX_NATIVE_VERTICES], axes_a[MAX_NATIVE_VERTICES];
    Point vertices_b[MAX_NATIVE_VERTICES], axes_b[MAX_NATIVE_VERTICES];
    const bool owns_a = read_contact_shape(ctx, a, &shape_a, vertices_a, axes_a);
    const bool owns_b = read_contact_shape(ctx, b, &shape_b, vertices_b, axes_b);
    int count = contact_manifold(ctx, a, b, &shape_a, &shape_b, result);
    if (owns_a) JS_FreeValue(ctx, shape_a.vertices);
    if (owns_b) JS_FreeValue(ctx, shape_b.vertices);
    return count;
}

static JSValue collision_contact(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 3) return JS_UNDEFINED;
    Manifold hit;
    const int count = read_manifold(ctx, args[0], args[1], &hit);
    if (count < 0) return JS_UNDEFINED;
    if (!count) return JS_FALSE;
    ngon_quickjs_set_array_item(ctx, args[2], 0, JS_NewFloat64(ctx, hit.depth));
    ngon_quickjs_set_array_item(ctx, args[2], 1, JS_NewFloat64(ctx, hit.normal.x));
    ngon_quickjs_set_array_item(ctx, args[2], 2, JS_NewFloat64(ctx, hit.normal.y));
    ngon_quickjs_set_array_item(ctx, args[2], 3, JS_NewBool(ctx, hit.swap));
    for (int i = 0; i < count; ++i) ngon_quickjs_set_array_item(ctx, args[2], 4 + i, hit.supports[i]);
    return JS_NewInt32(ctx, count);
}

static char *format_body_id(char *end, uint32_t id)
{
    do {
        *--end = '0' + id % 10;
        id /= 10;
    } while (id);
    return end;
}

static JSAtom cached_pair_key(JSContext *ctx, uint32_t low, uint32_t high)
{
    const uint32_t hash = (low * 0x9e3779b1u) ^ (high * 0x85ebca6bu);
    CachedPairKey *entry = &pair_keys[(hash ^ (hash >> 16)) & (PAIR_KEY_SLOTS - 1)];
    if (entry->atom != JS_ATOM_NULL && entry->low == low && entry->high == high) return entry->atom;

    char name[23];
    char *end = name + sizeof(name) - 1;
    *end = '\0';
    end = format_body_id(end, high);
    *--end = 'B';
    end = format_body_id(end, low);
    *--end = 'A';
    const JSAtom atom = JS_NewAtom(ctx, end);
    if (atom != JS_ATOM_NULL) {
        JS_FreeAtom(ctx, entry->atom);
        *entry = (CachedPairKey){low, high, atom};
    }
    return atom;
}

static JSValue find_pair(JSContext *ctx, JSValueConst table, JSValueConst id_function, JSValueConst *bodies,
    const Manifold *contact)
{
    if (!JS_IsObject(table)) return JS_UNDEFINED;
    const double low = contact->swap ? contact->id_b : contact->id_a;
    const double high = contact->swap ? contact->id_a : contact->id_b;
    JSAtom key;
    if (contact->numeric_ids && low >= 0 && high <= UINT32_MAX && low == (uint32_t)low && high == (uint32_t)high) {
        key = JS_DupAtom(ctx, cached_pair_key(ctx, (uint32_t)low, (uint32_t)high));
    } else {
        JSValue id = JS_Call(ctx, id_function, JS_UNDEFINED, 2, bodies);
        if (JS_IsException(id)) return id;
        key = JS_ValueToAtom(ctx, id);
        JS_FreeValue(ctx, id);
    }
    if (key == JS_ATOM_NULL) return JS_EXCEPTION;
    JSValue pair = JS_GetProperty(ctx, table, key);
    JS_FreeAtom(ctx, key);
    return pair;
}

static void set_collision_point(JSContext *ctx, JSValueConst hit, enum SolverField field, Point point)
{
    JSValue vector = ngon_quickjs_get_field(ctx, hit, solver_atoms[field]);
    write_point(ctx, vector, point);
    JS_FreeValue(ctx, vector);
}

static JSValue apply_manifold(JSContext *ctx, JSValueConst table, JSValueConst *functions, JSValueConst *bodies,
    Manifold *contact, int count)
{
    JSValue pair = find_pair(ctx, table, functions[0], bodies, contact);
    JSValue hit = pair;
    if (!JS_IsException(pair)) {
        hit = JS_IsObject(pair) ? ngon_quickjs_get_field(ctx, pair, solver_atoms[COLLISION])
            : JS_Call(ctx, functions[1], JS_UNDEFINED, 2, bodies);
        if (!JS_IsException(hit) && !JS_IsObject(pair)) {
            JSValueConst a = bodies[contact->swap], b = bodies[!contact->swap];
            JS_SetProperty(ctx, hit, solver_atoms[COLLIDED], JS_TRUE);
            JS_SetProperty(ctx, hit, solver_atoms[BODY_A], JS_DupValue(ctx, a));
            JS_SetProperty(ctx, hit, solver_atoms[BODY_B], JS_DupValue(ctx, b));
            JS_SetProperty(ctx, hit, solver_atoms[PARENT_A], JS_GetProperty(ctx, a, solver_atoms[PARENT]));
            JS_SetProperty(ctx, hit, solver_atoms[PARENT_B], JS_GetProperty(ctx, b, solver_atoms[PARENT]));
        }
        JS_FreeValue(ctx, pair);
    }
    if (JS_IsException(hit)) {
        for (int i = 0; i < count; ++i) JS_FreeValue(ctx, contact->supports[i]);
        return hit;
    }
    const Point normal = contact->normal;
    ngon_quickjs_set_field(ctx, hit, solver_atoms[DEPTH], JS_NewFloat64(ctx, contact->depth));
    set_collision_point(ctx, hit, NORMAL, normal);
    set_collision_point(ctx, hit, TANGENT, (Point){-normal.y, normal.x});
    set_collision_point(ctx, hit, PENETRATION, (Point){normal.x * contact->depth, normal.y * contact->depth});
    JSValue supports = ngon_quickjs_get_field(ctx, hit, solver_atoms[SUPPORTS]);
    for (int i = 0; i < count; ++i) ngon_quickjs_set_array_item(ctx, supports, i, contact->supports[i]);
    JS_SetProperty(ctx, supports, length_atom, JS_NewInt32(ctx, count));
    JS_FreeValue(ctx, supports);
    return hit;
}

static uint32_t part_count(JSContext *ctx, JSValueConst body)
{
    uint32_t count;
    if (ngon_quickjs_array_field_length(body, solver_atoms[PARTS], &count)) return count;
    JSValue parts = ngon_quickjs_get_field(ctx, body, solver_atoms[PARTS]);
    count = count_values(ctx, parts);
    JS_FreeValue(ctx, parts);
    return count;
}

static bool append_collision(JSContext *ctx, JSValueConst table, JSValueConst *functions, JSValueConst *values,
    uint32_t parts_a, uint32_t parts_b, uint32_t *written)
{
    if (parts_a == 1 && parts_b == 1) {
        Manifold contact;
        const int supports = read_manifold(ctx, values[0], values[1], &contact);
        if (supports == 0) return true;
        JSValue hit = supports < 0 ? JS_Call(ctx, functions[2], JS_UNDEFINED, 3, values) :
            apply_manifold(ctx, table, functions, values, &contact, supports);
        if (JS_IsException(hit)) return false;
        if (JS_IsObject(hit)) return ngon_quickjs_set_array_item(ctx, values[3], (*written)++, hit) >= 0;
        JS_FreeValue(ctx, hit);
        return true;
    }
    JSValue resolved = JS_Call(ctx, functions[3], JS_UNDEFINED, 4, values);
    if (JS_IsException(resolved)) return false;
    JS_FreeValue(ctx, resolved);
    *written = count_values(ctx, values[3]);
    return true;
}

static JSValue find_body_pair(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 4) return JS_ThrowTypeError(ctx, "missing collision event parameters");
    uint32_t index, end;
    if (JS_ToUint32(ctx, &index, args[2]) < 0 || JS_ToUint32(ctx, &end, args[3]) < 0) return JS_EXCEPTION;
    index = ngon_quickjs_scan_body_pairs(args[0], args[1], solver_atoms[BODY_A], solver_atoms[BODY_B], index, end);
    return JS_NewUint32(ctx, index);
}

enum { PAIR_MATERIAL_SLOTS = 128, PAIR_MATERIAL_PROBES = 8 };
static const enum SolverField material_fields[] = {INVERSE_MASS, FRICTION, STATIC_FRICTION, RESTITUTION, SLOP};

typedef struct {
    const void *body;
    double values[5];
} PairMaterial;

static const double *body_material(JSValueConst body, PairMaterial *cache)
{
    if (!cache || !JS_IsObject(body)) return NULL;
    const void *key = JS_VALUE_GET_PTR(body);
    const uintptr_t address = (uintptr_t)key;
    unsigned slot = ((address >> 4) ^ (address >> 12)) & (PAIR_MATERIAL_SLOTS - 1);
    for (unsigned i = 0; i < PAIR_MATERIAL_PROBES; ++i) {
        PairMaterial *entry = &cache[slot];
        if (entry->body == key) return entry->values;
        if (!entry->body) {
            for (unsigned field = 0; field < sizeof(material_fields) / sizeof(material_fields[0]); ++field) {
                if (!ngon_quickjs_read_number(body, solver_atoms[material_fields[field]], &entry->values[field])) return NULL;
            }
            entry->body = key;
            return entry->values;
        }
        slot = (slot + 1) & (PAIR_MATERIAL_SLOTS - 1);
    }
    return NULL;
}

static bool pair_materials(JSValueConst a, JSValueConst b, PairMaterial *cache, double values[5])
{
    const double *first = body_material(a, cache);
    const double *second = body_material(b, cache);
    for (unsigned i = 0; i < sizeof(material_fields) / sizeof(material_fields[0]); ++i) {
        double x, y;
        if (first && second) {
            x = first[i];
            y = second[i];
        } else if (!ngon_quickjs_read_number(a, solver_atoms[material_fields[i]], &x) ||
            !ngon_quickjs_read_number(b, solver_atoms[material_fields[i]], &y)) return false;
        if (!i) values[i] = x + y;
        else if (i == 1) values[i] = x < y ? x : y;
        else values[i] = x > y ? x : y;
    }
    return true;
}

static JSValue update_pair_contact(JSContext *ctx, JSValueConst *args, PairMaterial *cache)
{
    JSValueConst pair = args[0], collision = args[1];
    JSValue supports = ngon_quickjs_get_field(ctx, collision, solver_atoms[SUPPORTS]);
    JSValue a = ngon_quickjs_get_field(ctx, collision, solver_atoms[PARENT_A]);
    JSValue b = ngon_quickjs_get_field(ctx, collision, solver_atoms[PARENT_B]);
    const uint32_t count = count_values(ctx, supports);
    uint32_t indices[2] = {0};
    JSValue vertices[2] = {JS_UNDEFINED, JS_UNDEFINED};
    double material[5];
    JSValue result = JS_FALSE;
    if (count <= 2 && pair_materials(a, b, cache, material)) {
        uint32_t a_count;
        if (!ngon_quickjs_array_field_length(a, solver_atoms[VERTICES], &a_count)) {
            JSValue body_vertices = JS_GetProperty(ctx, a, solver_atoms[VERTICES]);
            a_count = count_values(ctx, body_vertices);
            JS_FreeValue(ctx, body_vertices);
        }
        bool valid = true;
        for (uint32_t i = 0; i < count; ++i) {
            vertices[i] = ngon_quickjs_get_array_item(ctx, supports, i);
            JSValue owner = ngon_quickjs_get_field(ctx, vertices[i], solver_atoms[VERTEX_BODY]);
            const bool belongs_to_a = JS_IsObject(owner) && JS_VALUE_GET_PTR(owner) == JS_VALUE_GET_PTR(a);
            JS_FreeValue(ctx, owner);
            const double vertex_index = read_number(ctx, vertices[i], solver_atoms[INDEX]);
            if (!(vertex_index >= 0 && vertex_index <= UINT32_MAX - a_count && (uint32_t)vertex_index == vertex_index)) {
                valid = false;
                break;
            }
            indices[i] = (uint32_t)vertex_index + (belongs_to_a ? 0 : a_count);
        }
        if (valid) {
            JSValue table = ngon_quickjs_get_field(ctx, pair, solver_atoms[CONTACT_TABLE]);
            JSValue active = ngon_quickjs_get_field(ctx, pair, solver_atoms[CONTACTS]);
            ngon_quickjs_set_field(ctx, pair, solver_atoms[ACTIVE], JS_TRUE);
            ngon_quickjs_set_field(ctx, pair, solver_atoms[TIME_UPDATED], JS_DupValue(ctx, args[2]));
            ngon_quickjs_set_field(ctx, pair, solver_atoms[COLLISION], JS_DupValue(ctx, collision));
            ngon_quickjs_set_field(ctx, pair, solver_atoms[SEPARATION], ngon_quickjs_get_field(ctx, collision, solver_atoms[DEPTH]));
            for (unsigned i = 0; i < sizeof(material_fields) / sizeof(material_fields[0]); ++i) {
                ngon_quickjs_set_field(ctx, pair, solver_atoms[material_fields[i]], JS_NewFloat64(ctx, material[i]));
            }
            ngon_quickjs_set_field(ctx, collision, solver_atoms[PAIR], JS_DupValue(ctx, pair));
            result = JS_TRUE;
            for (uint32_t i = 0; i < count; ++i) {
                JSValue contact = ngon_quickjs_get_array_item(ctx, table, indices[i]);
                if (!JS_ToBool(ctx, contact)) {
                    JS_FreeValue(ctx, contact);
                    contact = JS_Call(ctx, args[3], JS_UNDEFINED, 1, &vertices[i]);
                    if (JS_IsException(contact)) {
                        result = contact;
                        break;
                    }
                    ngon_quickjs_set_array_item(ctx, table, indices[i], JS_DupValue(ctx, contact));
                }
                if (ngon_quickjs_set_array_item(ctx, active, i, contact) < 0) {
                    result = JS_EXCEPTION;
                    break;
                }
            }
            if (!JS_IsException(result)) JS_SetProperty(ctx, active, length_atom, JS_NewUint32(ctx, count));
            JS_FreeValue(ctx, table);
            JS_FreeValue(ctx, active);
        }
    }
    JS_FreeValue(ctx, vertices[0]);
    JS_FreeValue(ctx, vertices[1]);
    JS_FreeValue(ctx, a);
    JS_FreeValue(ctx, b);
    JS_FreeValue(ctx, supports);
    return result;
}

static JSValue update_pair(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    return argc < 4 ? JS_FALSE : update_pair_contact(ctx, args, NULL);
}

static JSAtom pair_atom(JSContext *ctx, JSValueConst pair)
{
    JSValue id = ngon_quickjs_get_field(ctx, pair, solver_atoms[ID]);
    if (JS_IsException(id)) return JS_ATOM_NULL;
    const JSAtom atom = JS_ValueToAtom(ctx, id);
    JS_FreeValue(ctx, id);
    return atom;
}

static bool pair_ended(JSContext *ctx, JSValueConst pair)
{
    if (solver_flag(ctx, pair, CONFIRMED)) return false;
    JSValue collision = ngon_quickjs_get_field(ctx, pair, solver_atoms[COLLISION]);
    JSValue a = ngon_quickjs_get_field(ctx, collision, solver_atoms[BODY_A]);
    JSValue b = ngon_quickjs_get_field(ctx, collision, solver_atoms[BODY_B]);
    const bool static_a = solver_flag(ctx, a, STATIC), static_b = solver_flag(ctx, b, STATIC);
    const bool ended = (!static_a && !solver_flag(ctx, a, SLEEPING)) ||
        (!static_b && !solver_flag(ctx, b, SLEEPING)) || (static_a && static_b);
    JS_FreeValue(ctx, b);
    JS_FreeValue(ctx, a);
    JS_FreeValue(ctx, collision);
    return ended;
}

static bool update_pairs(JSContext *ctx, JSValueConst *args, JSValueConst table, JSValueConst list,
    JSValueConst started, JSValueConst active, JSValueConst ended)
{
    uint32_t list_count = count_values(ctx, list);
    const uint32_t collision_count = count_values(ctx, args[1]);
    if (JS_SetProperty(ctx, started, length_atom, JS_NewInt32(ctx, 0)) < 0 ||
        JS_SetProperty(ctx, active, length_atom, JS_NewInt32(ctx, 0)) < 0 ||
        JS_SetProperty(ctx, ended, length_atom, JS_NewInt32(ctx, 0)) < 0) return false;
    for (uint32_t i = 0; i < list_count; ++i) {
        JSValue pair = ngon_quickjs_get_array_item(ctx, list, i);
        const int result = ngon_quickjs_set_field(ctx, pair, solver_atoms[CONFIRMED], JS_FALSE);
        JS_FreeValue(ctx, pair);
        if (result < 0) return false;
    }
    uint32_t start_count = 0, active_count = 0;
    // Body materials are shared across contacts during the bundled pair pass.
    PairMaterial materials[PAIR_MATERIAL_SLOTS] = {0};
    PairMaterial *material_cache = materials;
    for (uint32_t i = 0; i < collision_count; ++i) {
        JSValue collision = ngon_quickjs_get_array_item(ctx, args[1], i);
        JSValue pair = ngon_quickjs_get_field(ctx, collision, solver_atoms[PAIR]);
        bool ok = !JS_IsException(pair);
        if (ok && JS_IsObject(pair)) {
            const bool was_active = solver_flag(ctx, pair, ACTIVE);
            ok = ngon_quickjs_set_array_item(ctx, was_active ? active : started,
                was_active ? active_count++ : start_count++, JS_DupValue(ctx, pair)) >= 0;
            if (ok) {
                JSValue values[] = {pair, collision, args[2], args[5]};
                JSValue result = update_pair_contact(ctx, values, material_cache);
                if (JS_IsBool(result) && !JS_VALUE_GET_BOOL(result)) {
                    // A JavaScript accessor may change previously read materials.
                    material_cache = NULL;
                    result = JS_Call(ctx, args[4], JS_UNDEFINED, 3, values);
                }
                ok = !JS_IsException(result);
                JS_FreeValue(ctx, result);
            }
            if (ok) ok = ngon_quickjs_set_field(ctx, pair, solver_atoms[CONFIRMED], JS_TRUE) >= 0;
        } else if (ok) {
            JS_FreeValue(ctx, pair);
            JSValue values[] = {collision, args[2]};
            pair = JS_Call(ctx, args[3], JS_UNDEFINED, 2, values);
            const JSAtom key = JS_IsException(pair) ? JS_ATOM_NULL : pair_atom(ctx, pair);
            ok = key != JS_ATOM_NULL && JS_SetProperty(ctx, table, key, JS_DupValue(ctx, pair)) >= 0;
            if (key != JS_ATOM_NULL) JS_FreeAtom(ctx, key);
            if (ok) ok = ngon_quickjs_set_array_item(ctx, started, start_count++, JS_DupValue(ctx, pair)) >= 0;
            if (ok) ok = ngon_quickjs_set_array_item(ctx, list, list_count++, JS_DupValue(ctx, pair)) >= 0;
        }
        JS_FreeValue(ctx, pair);
        JS_FreeValue(ctx, collision);
        if (!ok) return false;
    }
    uint32_t kept = 0, end_count = 0;
    for (uint32_t i = 0; i < list_count; ++i) {
        JSValue pair = ngon_quickjs_get_array_item(ctx, list, i);
        bool ok = true;
        if (pair_ended(ctx, pair)) {
            JSValue contacts = ngon_quickjs_get_field(ctx, pair, solver_atoms[CONTACTS]);
            ok = ngon_quickjs_set_field(ctx, pair, solver_atoms[ACTIVE], JS_FALSE) >= 0 &&
                JS_SetProperty(ctx, contacts, length_atom, JS_NewInt32(ctx, 0)) >= 0;
            JS_FreeValue(ctx, contacts);
            if (ok) ok = ngon_quickjs_set_array_item(ctx, ended, end_count++, JS_DupValue(ctx, pair)) >= 0;
            if (ok) {
                const JSAtom key = pair_atom(ctx, pair);
                ok = key != JS_ATOM_NULL && JS_DeleteProperty(ctx, table, key, 0) >= 0;
                if (key != JS_ATOM_NULL) JS_FreeAtom(ctx, key);
            }
        } else {
            if (kept != i) ok = ngon_quickjs_set_array_item(ctx, list, kept, JS_DupValue(ctx, pair)) >= 0;
            ++kept;
        }
        JS_FreeValue(ctx, pair);
        if (!ok) return false;
    }
    return kept == list_count || JS_SetProperty(ctx, list, length_atom, JS_NewUint32(ctx, kept)) >= 0;
}

static JSValue update_pair_list(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 6) return JS_ThrowTypeError(ctx, "missing Matter.js pair update parameters");
    JSValue table = ngon_quickjs_get_field(ctx, args[0], solver_atoms[PAIR_TABLE]);
    JSValue list = ngon_quickjs_get_field(ctx, args[0], solver_atoms[PAIR_LIST]);
    JSValue started = ngon_quickjs_get_field(ctx, args[0], solver_atoms[COLLISION_START]);
    JSValue active = ngon_quickjs_get_field(ctx, args[0], solver_atoms[COLLISION_ACTIVE]);
    JSValue ended = ngon_quickjs_get_field(ctx, args[0], solver_atoms[COLLISION_END]);
    const bool ok = !JS_IsException(table) && !JS_IsException(list) && !JS_IsException(started) &&
        !JS_IsException(active) && !JS_IsException(ended) && update_pairs(ctx, args, table, list, started, active, ended);
    JS_FreeValue(ctx, table);
    JS_FreeValue(ctx, list);
    JS_FreeValue(ctx, started);
    JS_FreeValue(ctx, active);
    JS_FreeValue(ctx, ended);
    return ok ? JS_UNDEFINED : JS_EXCEPTION;
}

static void write_number(JSContext *ctx, JSValueConst body, enum SolverField field, double value)
{
    if (ngon_quickjs_write_number(body, solver_atoms[field], value)) return;
    JS_SetProperty(ctx, body, solver_atoms[field], JS_NewFloat64(ctx, value));
}

static void move_parts(JSContext *ctx, JSValueConst body, Point movement, Point velocity,
    Point origin, double spin)
{
    const bool turn = spin != 0;
    // Below this angle, cos and sin round to 1 and to the input in binary64.
    const bool use_trig = !(fabs(spin) <= 0x1p-27);
    const double cosine = use_trig ? cos(spin) : 1;
    const double sine = use_trig ? sin(spin) : spin;
    JSValue parts = ngon_quickjs_get_field(ctx, body, solver_atoms[PARTS]);
    const uint32_t count = count_values(ctx, parts);
    for (uint32_t i = 0; i < count; ++i) {
        JSValue part = ngon_quickjs_get_array_item(ctx, parts, i);
        move_shape(ctx, part, movement, velocity, origin, cosine, sine, turn);
        if (i > 0) {
            JSValue position = ngon_quickjs_get_field(ctx, part, solver_atoms[POSITION]);
            Point center = read_point(ctx, position);
            center.x += movement.x;
            center.y += movement.y;
            if (turn) {
                center = rotate((Point){center.x - origin.x, center.y - origin.y}, cosine, sine);
                center.x += origin.x;
                center.y += origin.y;
            }
            write_point(ctx, position, center);
            JS_FreeValue(ctx, position);
        }
        JS_FreeValue(ctx, part);
    }
    JS_FreeValue(ctx, parts);
}

static void integrate_body(JSContext *ctx, JSValueConst body, double delta, double time_scale, double correction)
{
    JSValue position = ngon_quickjs_get_field(ctx, body, solver_atoms[POSITION]);
    JSValue previous = ngon_quickjs_get_field(ctx, body, solver_atoms[PREVIOUS]);
    JSValue velocity = ngon_quickjs_get_field(ctx, body, solver_atoms[VELOCITY]);
    const Point p = read_point(ctx, position);
    const Point last = read_point(ctx, previous);
    const Point force = solver_point(ctx, body, FORCE);
    const double local_time = read_number(ctx, body, solver_atoms[TIME_SCALE]);
    const double time = delta * time_scale * local_time;
    const double time_squared = time * time;
    const double air = 1 - read_number(ctx, body, solver_atoms[AIR_FRICTION]) * time_scale * local_time;
    const double mass = read_number(ctx, body, solver_atoms[MASS]);
    const Point movement = {(p.x - last.x) * air * correction + force.x / mass * time_squared,
        (p.y - last.y) * air * correction + force.y / mass * time_squared};
    const Point origin = {p.x + movement.x, p.y + movement.y};
    const double angle = read_number(ctx, body, solver_atoms[ANGLE]);
    const double old_angle = read_number(ctx, body, solver_atoms[PREVIOUS_ANGLE]);
    const double torque = read_number(ctx, body, solver_atoms[TORQUE]);
    const double inertia = read_number(ctx, body, solver_atoms[INERTIA]);
    const double spin = (angle - old_angle) * air * correction + torque / inertia * time_squared;
    write_point(ctx, velocity, movement);
    write_point(ctx, previous, p);
    write_point(ctx, position, origin);
    write_number(ctx, body, SPIN, spin);
    write_number(ctx, body, PREVIOUS_ANGLE, angle);
    write_number(ctx, body, ANGLE, angle + spin);
    write_number(ctx, body, SPEED, sqrt(dot(movement, movement)));
    write_number(ctx, body, ANGULAR_SPEED, fabs(spin));
    JS_FreeValue(ctx, position);
    JS_FreeValue(ctx, previous);
    JS_FreeValue(ctx, velocity);

    move_parts(ctx, body, movement, movement, origin, spin);
}

static JSValue body_update(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 4) return JS_ThrowTypeError(ctx, "missing Matter.js body update parameters");
    integrate_body(ctx, args[0], number(ctx, args[1]), number(ctx, args[2]), number(ctx, args[3]));
    return JS_UNDEFINED;
}

static JSValue bodies_update(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 4) return JS_ThrowTypeError(ctx, "missing Matter.js body update parameters");
    const double delta = number(ctx, args[1]);
    const double time_scale = number(ctx, args[2]);
    const double correction = number(ctx, args[3]);
    const uint32_t count = count_values(ctx, args[0]);
    for (uint32_t i = 0; i < count; ++i) {
        JSValue body = ngon_quickjs_get_array_item(ctx, args[0], i);
        if (!solver_flag(ctx, body, STATIC) && !solver_flag(ctx, body, SLEEPING)) {
            integrate_body(ctx, body, delta, time_scale, correction);
        }
        JS_FreeValue(ctx, body);
    }
    return JS_UNDEFINED;
}

static JSValue clear_forces(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (!argc) return JS_ThrowTypeError(ctx, "missing Matter.js bodies");
    const uint32_t count = count_values(ctx, args[0]);
    for (uint32_t i = 0; i < count; ++i) {
        JSValue body = ngon_quickjs_get_array_item(ctx, args[0], i);
        if (!ngon_quickjs_clear_force(body, solver_atoms[FORCE], solver_atoms[TORQUE], x_atom, y_atom)) {
            JSValue force = ngon_quickjs_get_field(ctx, body, solver_atoms[FORCE]);
            write_point(ctx, force, (Point){0, 0});
            write_number(ctx, body, TORQUE, 0);
            JS_FreeValue(ctx, force);
        }
        JS_FreeValue(ctx, body);
    }
    return JS_UNDEFINED;
}

static void apply_vertical_force(JSContext *ctx, JSValueConst body, double gravity)
{
    JSValue force = ngon_quickjs_get_field(ctx, body, solver_atoms[FORCE]);
    const double y = read_number(ctx, force, y_atom) + read_number(ctx, body, solver_atoms[MASS]) * gravity;
    if (!ngon_quickjs_write_number(force, y_atom, y)) JS_SetProperty(ctx, force, y_atom, JS_NewFloat64(ctx, y));
    JS_FreeValue(ctx, force);
}

static JSValue apply_gravity(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 4) return JS_ThrowTypeError(ctx, "missing gravity parameters");
    const double gravity = number(ctx, args[3]);
    for (int group = 0; group < 2; ++group) {
        if (JS_IsNull(args[group])) continue;
        const uint32_t count = count_values(ctx, args[group]);
        for (uint32_t i = 0; i < count; ++i) {
            JSValue body = ngon_quickjs_get_array_item(ctx, args[group], i);
            if (!solver_flag(ctx, body, STATIC)) apply_vertical_force(ctx, body, gravity);
            JS_FreeValue(ctx, body);
        }
    }
    apply_vertical_force(ctx, args[2], gravity);
    return JS_UNDEFINED;
}

static JSValue explosion_knockback(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 7) return JS_FALSE;
    const Point center = {number(ctx, args[1]), number(ctx, args[2])};
    const double radius = number(ctx, args[3]);
    const double alert = number(ctx, args[4]);
    if (!isfinite(center.x) || !isfinite(center.y) || !isfinite(alert) || !(radius >= 0 && radius <= alert)) {
        return JS_FALSE;
    }
    const double damage_root = sqrt(number(ctx, args[5]));
    const bool blocks = JS_ToBool(ctx, args[6]) > 0;
    const double near_strength = blocks ? 0.022 : 0.013;
    const double far_strength = blocks ? 0.011 : 0.007;
    // Blocks are visited back to front in the original explosion routine.
    const uint32_t count = count_values(ctx, args[0]);
    for (uint32_t i = 0; i < count; ++i) {
        JSValue body = ngon_quickjs_get_array_item(ctx, args[0], blocks ? count - i - 1 : i);
        if (!blocks || (!solver_flag(ctx, body, NOT_HOLDABLE) && !solver_flag(ctx, body, STATIC))) {
            const Point position = solver_point(ctx, body, POSITION);
            const Point offset = {center.x - position.x, center.y - position.y};
            if (fabs(offset.x) <= alert && fabs(offset.y) <= alert) {
                const double distance = sqrt(offset.x * offset.x + offset.y * offset.y);
                if (distance < alert) {
                    const double scale = -damage_root * read_number(ctx, body, solver_atoms[MASS]) *
                        (distance < radius ? near_strength : far_strength);
                    const Point direction = distance == 0 ? (Point){0, 0}
                        : (Point){offset.x / distance, offset.y / distance};
                    JSValue force = ngon_quickjs_get_field(ctx, body, solver_atoms[FORCE]);
                    const Point previous = read_point(ctx, force);
                    write_point(ctx, force, (Point){previous.x + direction.x * scale, previous.y + direction.y * scale});
                    JS_FreeValue(ctx, force);
                }
            }
        }
        JS_FreeValue(ctx, body);
    }
    return JS_TRUE;
}

static JSValue steer_mob(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 6) return JS_FALSE;
    const Point offset = {number(ctx, args[1]), number(ctx, args[2])};
    const bool repel = JS_ToBool(ctx, args[5]) > 0;
    const double distance_squared = dot(offset, offset);
    const bool ordinary = distance_squared >= 0x1p-100 && distance_squared <= 0x1p100;
    double magnitude = 0;
    if (ordinary && (repel || fabs(distance_squared - 1) >= 0x1p-45)) magnitude = sqrt(distance_squared);
    else if (!repel) magnitude = hypot(offset.x, offset.y);
    if (!repel && magnitude <= 1) return JS_TRUE;

    double acceleration, mass, gravity;
    if (!ngon_quickjs_read_number(args[0], solver_atoms[ACCELERATION], &acceleration) ||
        !ngon_quickjs_read_number(args[0], solver_atoms[MASS], &mass) ||
        (!repel && !ngon_quickjs_read_number(args[0], solver_atoms[MOB_GRAVITY], &gravity))) return JS_FALSE;

    JSValue force = ngon_quickjs_get_field(ctx, args[0], solver_atoms[FORCE]);
    const Point previous = read_point(ctx, force);
    Point next;
    if (repel) {
        Point direction;
        if (ordinary) {
            const double inverse = 1 / magnitude;
            direction = (Point){offset.x * inverse, offset.y * inverse};
        } else {
            // Retain atan2's direction for a zero vector and extreme inputs.
            const double angle = atan2(offset.y, offset.x);
            direction = (Point){cos(angle), sin(angle)};
        }
        const double strength = 2 * (acceleration * mass);
        next = (Point){previous.x - strength * direction.x, previous.y - strength * direction.y};
    } else {
        const double strength = number(ctx, args[3]) * acceleration * mass / magnitude;
        const double counter_gravity = gravity != 0 && !isnan(gravity) ? number(ctx, args[4]) * mass * gravity : 0;
        next = (Point){previous.x + offset.x * strength, previous.y + (offset.y * strength - counter_gravity)};
    }
    write_point(ctx, force, next);
    JS_FreeValue(ctx, force);
    return JS_TRUE;
}

typedef struct {
    JSValue body, anchor;
    Point offset, position;
    double angle, inverse_mass, inverse_inertia;
    bool moving;
} ConstraintEnd;

static void constraint_end(JSContext *ctx, ConstraintEnd *end, JSValueConst joint, enum SolverField joint_angle)
{
    end->offset = read_point(ctx, end->anchor);
    if (!JS_IsObject(end->body)) return;
    end->position = solver_point(ctx, end->body, POSITION);
    end->inverse_mass = read_number(ctx, end->body, solver_atoms[INVERSE_MASS]);
    end->inverse_inertia = read_number(ctx, end->body, solver_atoms[INVERSE_INERTIA]);
    end->moving = !solver_flag(ctx, end->body, STATIC);
    if (!end->moving) return;
    end->angle = read_number(ctx, end->body, solver_atoms[ANGLE]);
    double rotation = end->angle - read_number(ctx, joint, solver_atoms[joint_angle]);
    if (rotation != 0) {
        end->offset = rotate(end->offset, cos(rotation), sin(rotation));
        write_point(ctx, end->anchor, end->offset);
    }
    write_number(ctx, joint, joint_angle, end->angle);
}

static Point constraint_velocity(JSContext *ctx, const ConstraintEnd *end)
{
    if (!JS_IsObject(end->body)) return (Point){0, 0};
    Point previous = solver_point(ctx, end->body, PREVIOUS);
    return (Point){end->position.x - previous.x, end->position.y - previous.y};
}

static void apply_constraint(JSContext *ctx, const ConstraintEnd *end, Point force, double mass,
    double resistance, double torque_dampen, double angular_free, double damping, Point normal,
    double relative_speed, bool add)
{
    if (!end->moving) return;
    const double share = end->inverse_mass / mass;
    const Point movement = {force.x * share, force.y * share};
    const double torque = (end->offset.x * force.y - end->offset.y * force.x) /
        resistance * torque_dampen * end->inverse_inertia * angular_free;
    JSValue impulse = JS_GetProperty(ctx, end->body, solver_atoms[CONSTRAINT_IMPULSE]);
    JSValue position = JS_GetProperty(ctx, end->body, solver_atoms[POSITION]);
    Point drift = read_point(ctx, impulse);
    const double previous_torque = read_number(ctx, impulse, solver_atoms[ANGLE]);
    if (add) {
        write_point(ctx, impulse, (Point){drift.x + movement.x, drift.y + movement.y});
        write_point(ctx, position, (Point){end->position.x + movement.x, end->position.y + movement.y});
        write_number(ctx, impulse, ANGLE, previous_torque + torque);
        write_number(ctx, end->body, ANGLE, end->angle + torque);
    } else {
        write_point(ctx, impulse, (Point){drift.x - movement.x, drift.y - movement.y});
        write_point(ctx, position, (Point){end->position.x - movement.x, end->position.y - movement.y});
        write_number(ctx, impulse, ANGLE, previous_torque - torque);
        write_number(ctx, end->body, ANGLE, end->angle - torque);
    }
    if (damping != 0) {
        JSValue previous = JS_GetProperty(ctx, end->body, solver_atoms[PREVIOUS]);
        Point p = read_point(ctx, previous);
        Point change = {damping * normal.x * relative_speed * share, damping * normal.y * relative_speed * share};
        write_point(ctx, previous, add ? (Point){p.x + change.x, p.y + change.y} : (Point){p.x - change.x, p.y - change.y});
        JS_FreeValue(ctx, previous);
    }
    JS_FreeValue(ctx, impulse);
    JS_FreeValue(ctx, position);
}

static JSValue solve_joint(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 4) return JS_ThrowTypeError(ctx, "missing Matter.js constraint parameters");
    ConstraintEnd a = {.body = JS_GetProperty(ctx, args[0], solver_atoms[BODY_A]),
        .anchor = JS_GetProperty(ctx, args[0], solver_atoms[POINT_A])};
    ConstraintEnd b = {.body = JS_GetProperty(ctx, args[0], solver_atoms[BODY_B]),
        .anchor = JS_GetProperty(ctx, args[0], solver_atoms[POINT_B])};
    const bool has_a = JS_IsObject(a.body), has_b = JS_IsObject(b.body);
    const bool valid = JS_IsObject(a.anchor) && JS_IsObject(b.anchor) &&
        JS_VALUE_GET_PTR(a.anchor) != JS_VALUE_GET_PTR(b.anchor) &&
        !(has_a && has_b && JS_VALUE_GET_PTR(a.body) == JS_VALUE_GET_PTR(b.body));
    if (valid && (has_a || has_b)) {
        constraint_end(ctx, &a, args[0], ANGLE_A);
        constraint_end(ctx, &b, args[0], ANGLE_B);
        const Point p1 = has_a ? (Point){a.position.x + a.offset.x, a.position.y + a.offset.y} : a.offset;
        const Point p2 = has_b ? (Point){b.position.x + b.offset.x, b.position.y + b.offset.y} : b.offset;
        Point shift = {p1.x - p2.x, p1.y - p2.y};
        const double min_length = number(ctx, args[2]);
        double distance = sqrt(dot(shift, shift));
        if (distance < min_length) distance = min_length;
        const double error = (distance - read_number(ctx, args[0], solver_atoms[LENGTH])) / distance;
        const double configured_stiffness = read_number(ctx, args[0], solver_atoms[STIFFNESS]);
        const double stiffness = configured_stiffness < 1 ? configured_stiffness * number(ctx, args[1]) : configured_stiffness;
        const double multiplier = error * stiffness;
        const Point force = {shift.x * multiplier, shift.y * multiplier};
        const double mass = a.inverse_mass + b.inverse_mass;
        const double resistance = mass + (a.inverse_inertia + b.inverse_inertia);
        const double configured_damping = read_number(ctx, args[0], solver_atoms[DAMPING]);
        const double damping = isnan(configured_damping) ? 0 : configured_damping;
        const double torque_dampen = number(ctx, args[3]);
        const double angular_free = 1 - read_number(ctx, args[0], solver_atoms[ANGULAR_STIFFNESS]);
        Point normal = {0, 0};
        double speed = 0;
        if (damping != 0) {
            Point velocity_a = constraint_velocity(ctx, &a);
            Point velocity_b = constraint_velocity(ctx, &b);
            normal = (Point){shift.x / distance, shift.y / distance};
            speed = dot(normal, (Point){velocity_b.x - velocity_a.x, velocity_b.y - velocity_a.y});
        }
        apply_constraint(ctx, &a, force, mass, resistance, torque_dampen, angular_free, damping, normal, speed, false);
        apply_constraint(ctx, &b, force, mass, resistance, torque_dampen, angular_free, damping, normal, speed, true);
    }
    JS_FreeValue(ctx, a.body);
    JS_FreeValue(ctx, a.anchor);
    JS_FreeValue(ctx, b.body);
    JS_FreeValue(ctx, b.anchor);
    return JS_NewBool(ctx, valid || (!has_a && !has_b));
}

static bool body_overlaps(JSContext *ctx, JSValueConst body, Point target_min, Point target_max)
{
    Point lower, upper;
    if (ngon_quickjs_read_bounds(body, solver_atoms[BOUNDS], min_atom, max_atom, x_atom, y_atom, &lower, &upper)) {
        return lower.x <= target_max.x && upper.x >= target_min.x && upper.y >= target_min.y && lower.y <= target_max.y;
    }
    JSValue bounds = JS_GetProperty(ctx, body, solver_atoms[BOUNDS]);
    JSValue min = JS_GetProperty(ctx, bounds, min_atom);
    JSValue max = JS_GetProperty(ctx, bounds, max_atom);
    bool overlaps = read_number(ctx, min, x_atom) <= target_max.x &&
        read_number(ctx, max, x_atom) >= target_min.x &&
        read_number(ctx, max, y_atom) >= target_min.y &&
        read_number(ctx, min, y_atom) <= target_max.y;
    JS_FreeValue(ctx, min);
    JS_FreeValue(ctx, max);
    JS_FreeValue(ctx, bounds);
    return overlaps;
}

static JSValue any_in_bounds(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 5) return JS_ThrowTypeError(ctx, "missing Matter.js query bounds");
    Point min = {number(ctx, args[1]), number(ctx, args[2])};
    Point max = {number(ctx, args[3]), number(ctx, args[4])};
    const uint32_t count = count_values(ctx, args[0]);
    for (uint32_t i = 0; i < count; ++i) {
        bool matched;
        i = ngon_quickjs_scan_bounds(args[0], solver_atoms[BOUNDS], min_atom, max_atom, x_atom, y_atom,
            min, max, i, count, &matched);
        if (matched) return JS_TRUE;
        if (i == count) break;
        JSValue body = ngon_quickjs_get_array_item(ctx, args[0], i);
        bool overlaps = body_overlaps(ctx, body, min, max);
        JS_FreeValue(ctx, body);
        if (overlaps) return JS_TRUE;
    }
    return JS_FALSE;
}

static JSValue pack_body_polygons(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 2) return JS_UNDEFINED;
    size_t offset, bytes, element_size, size;
    JSValue buffer = JS_GetTypedArrayBuffer(ctx, args[1], &offset, &bytes, &element_size);
    if (JS_IsException(buffer)) return buffer;
    uint8_t *data = JS_GetArrayBuffer(ctx, &size, buffer);
    if (!data || element_size != sizeof(double) || offset > size || bytes > size - offset ||
        bytes < 6 * sizeof(double)) {
        JS_FreeValue(ctx, buffer);
        return JS_UNDEFINED;
    }
    double *commands = (double *)(data + offset);
    const size_t capacity = bytes / sizeof(double) - 6;
    const bool clip = argc >= 6;
    Point low = {0, 0}, high = {0, 0};
    if (clip) {
        low = (Point){number(ctx, args[2]), number(ctx, args[3])};
        high = (Point){number(ctx, args[4]), number(ctx, args[5])};
    }
    Point minimum = {INFINITY, INFINITY}, maximum = {-INFINITY, -INFINITY}, first = {0, 0};
    Point scratch[MAX_NATIVE_VERTICES];
    size_t used = 0;
    const uint32_t count = count_values(ctx, args[0]);
    for (uint32_t i = 0; i < count; ++i) {
        JSValue body = ngon_quickjs_get_array_item(ctx, args[0], i);
        if (clip) {
            Point lower, upper;
            bool outside = false;
            if (ngon_quickjs_read_bounds(body, solver_atoms[BOUNDS], min_atom, max_atom, x_atom, y_atom, &lower, &upper)) {
                outside = upper.x < low.x || lower.x > high.x || upper.y < low.y || lower.y > high.y;
            } else {
                JSValue bounds = JS_GetProperty(ctx, body, solver_atoms[BOUNDS]);
                if (JS_IsObject(bounds)) {
                    JSValue min = JS_GetProperty(ctx, bounds, min_atom);
                    JSValue max = JS_GetProperty(ctx, bounds, max_atom);
                    outside = read_number(ctx, max, x_atom) < low.x || read_number(ctx, min, x_atom) > high.x ||
                        read_number(ctx, max, y_atom) < low.y || read_number(ctx, min, y_atom) > high.y;
                    JS_FreeValue(ctx, min);
                    JS_FreeValue(ctx, max);
                }
                JS_FreeValue(ctx, bounds);
            }
            if (outside) {
                JS_FreeValue(ctx, body);
                continue;
            }
        }
        JSValue vertices = JS_GetProperty(ctx, body, solver_atoms[VERTICES]);
        Polygon polygon = read_polygon(ctx, vertices, scratch);
        JS_FreeValue(ctx, vertices);
        JS_FreeValue(ctx, body);
        if (!polygon.points || 3 * (polygon.length + 1) > capacity - used) {
            JS_FreeValue(ctx, buffer);
            return JS_UNDEFINED;
        }
        first = polygon.points[0];
        for (uint32_t j = 0; j < polygon.length; ++j) {
            const Point p = polygon.points[j];
            commands[used++] = j == 0 ? 0 : 1;
            commands[used++] = p.x;
            commands[used++] = p.y;
            if (p.x < minimum.x) minimum.x = p.x;
            if (p.x > maximum.x) maximum.x = p.x;
            if (p.y < minimum.y) minimum.y = p.y;
            if (p.y > maximum.y) maximum.y = p.y;
        }
        commands[used++] = 1;
        commands[used++] = first.x;
        commands[used++] = first.y;
    }
    commands[capacity] = minimum.x;
    commands[capacity + 1] = minimum.y;
    commands[capacity + 2] = maximum.x;
    commands[capacity + 3] = maximum.y;
    commands[capacity + 4] = first.x;
    commands[capacity + 5] = first.y;
    JS_FreeValue(ctx, buffer);
    return JS_NewUint32(ctx, used);
}

typedef struct {
    Point corners[4], axes[2], min, max;
    double tolerance;
} MatterRay;

static bool make_matter_ray(MatterRay *ray, Point start, Point end, double width)
{
    const Point difference = {end.x - start.x, end.y - start.y};
    const double length = sqrt(dot(difference, difference));
    // Fall back for dimensions whose Matter rectangle vertices may be
    // degenerate or parsed differently by its SVG-path parser.
    if (!(length >= 1e-6 && length <= 1e8 && width >= 1e-100 && width <= 1e8) ||
        fmax(fmax(fabs(start.x), fabs(start.y)), fmax(fabs(end.x), fabs(end.y))) > 1e8) return false;
    // The rotation is determined by the unit direction. The SAT below
    // defers boundary cases to Matter, where atan2 rounding can matter.
    const double cosine = difference.x / length, sine = difference.y / length;
    const bool turn = difference.y != 0 || difference.x < 0;
    const Point center = {(start.x + end.x) * 0.5, (start.y + end.y) * 0.5};
    const Point local[4] = {{0, 0}, {length, 0}, {length, width}, {0, width}};
    const double area = length * width;
    const Point centroid = {((length + length) * area + length * area) / (6 * area),
        (width * area + (width + width) * area) / (6 * area)};
    ray->min = (Point){INFINITY, INFINITY};
    ray->max = (Point){-INFINITY, -INFINITY};
    for (unsigned i = 0; i < 4; ++i) {
        // Body.setVertices translates to the body position prior to rotation.
        Point p = {(local[i].x - centroid.x) + center.x, (local[i].y - centroid.y) + center.y};
        if (turn) {
            p = rotate((Point){p.x - center.x, p.y - center.y}, cosine, sine);
            p.x += center.x;
            p.y += center.y;
        }
        ray->corners[i] = p;
        ray->min.x = fmin(ray->min.x, p.x);
        ray->min.y = fmin(ray->min.y, p.y);
        ray->max.x = fmax(ray->max.x, p.x);
        ray->max.y = fmax(ray->max.y, p.y);
    }
    ray->axes[0] = rotate((Point){0, 1}, cosine, sine);
    ray->axes[1] = rotate((Point){-1, 0}, cosine, sine);
    ray->tolerance = (fmax(fabs(center.x), fabs(center.y)) + length + width + 1) * 1e-12;
    return true;
}

static int ray_overlap(const MatterRay *ray, Polygon polygon, Point axis)
{
    double polygon_min, polygon_max, ray_min, ray_max;
    project(polygon.points, polygon.length, axis, &polygon_min, &polygon_max);
    project(ray->corners, 4, axis, &ray_min, &ray_max);
    if (!isfinite(polygon_min + polygon_max + ray_min + ray_max)) return -1;
    const double overlap = fmin(polygon_max - ray_min, ray_max - polygon_min);
    const double tolerance = ray->tolerance +
        (fabs(polygon_min) + fabs(polygon_max)) * 1e-12;
    if (overlap < -tolerance) return 0;
    return overlap > tolerance ? 1 : -1;
}

static int ray_hits_part(JSContext *ctx, const MatterRay *ray, JSValueConst part)
{
    JSValue vertices = ngon_quickjs_get_field(ctx, part, solver_atoms[VERTICES]);
    JSValue axes_value = ngon_quickjs_get_field(ctx, part, solver_atoms[AXES]);
    Point vertex_storage[MAX_NATIVE_VERTICES], axis_storage[MAX_NATIVE_VERTICES];
    Polygon polygon = read_polygon(ctx, vertices, vertex_storage);
    Polygon axes = read_polygon(ctx, axes_value, axis_storage);
    JS_FreeValue(ctx, vertices);
    JS_FreeValue(ctx, axes_value);
    if (!polygon.points || !polygon.length || !axes.points || !axes.length) return -1;
    int result = 1;
    for (uint32_t i = 0; i < axes.length + 2; ++i) {
        Point axis = i < axes.length ? axes.points[i] : ray->axes[i - axes.length];
        const int overlap = ray_overlap(ray, polygon, axis);
        if (!overlap) return 0;
        if (overlap < 0) result = -1;
    }
    return result;
}

static JSValue ray_any(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 4) return JS_UNDEFINED;
    MatterRay ray;
    if (!make_matter_ray(&ray, read_point(ctx, args[1]), read_point(ctx, args[2]), number(ctx, args[3]))) return JS_UNDEFINED;
    const Point low = {ray.min.x - ray.tolerance, ray.min.y - ray.tolerance};
    const Point high = {ray.max.x + ray.tolerance, ray.max.y + ray.tolerance};
    const Point inner_low = {ray.min.x + ray.tolerance, ray.min.y + ray.tolerance};
    const Point inner_high = {ray.max.x - ray.tolerance, ray.max.y - ray.tolerance};
    const uint32_t count = count_values(ctx, args[0]);
    bool uncertain = false;
    for (uint32_t i = 0; i < count; ++i) {
        bool matched;
        i = ngon_quickjs_scan_bounds(args[0], solver_atoms[BOUNDS], min_atom, max_atom, x_atom, y_atom,
            low, high, i, count, &matched);
        if (i == count) break;
        JSValue body = ngon_quickjs_get_array_item(ctx, args[0], i);
        if (matched || body_overlaps(ctx, body, low, high)) {
            JSValue parts = ngon_quickjs_get_field(ctx, body, solver_atoms[PARTS]);
            const uint32_t size = count_values(ctx, parts);
            for (uint32_t j = size == 1 ? 0 : 1; j < size; ++j) {
                JSValue part = ngon_quickjs_get_array_item(ctx, parts, j);
                int hit = size == 1 || body_overlaps(ctx, part, low, high) ? ray_hits_part(ctx, &ray, part) : 0;
                if (hit == 1 && (!body_overlaps(ctx, body, inner_low, inner_high) ||
                    (size > 1 && !body_overlaps(ctx, part, inner_low, inner_high)))) hit = -1;
                JS_FreeValue(ctx, part);
                if (hit == 1) {
                    JS_FreeValue(ctx, parts);
                    JS_FreeValue(ctx, body);
                    return JS_TRUE;
                }
                if (hit < 0) uncertain = true;
            }
            JS_FreeValue(ctx, parts);
        }
        JS_FreeValue(ctx, body);
    }
    return uncertain ? JS_UNDEFINED : JS_FALSE;
}

static JSValue query_region(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 2) return JS_ThrowTypeError(ctx, "missing Matter.js region bounds");
    JSValue low = JS_GetProperty(ctx, args[1], min_atom);
    JSValue high = JS_GetProperty(ctx, args[1], max_atom);
    Point min = read_point(ctx, low), max = read_point(ctx, high);
    JS_FreeValue(ctx, low);
    JS_FreeValue(ctx, high);
    bool outside = argc > 2 && JS_ToBool(ctx, args[2]) > 0;
    JSValue result = JS_NewArray(ctx);
    if (JS_IsException(result)) return result;
    const uint32_t count = count_values(ctx, args[0]);
    uint32_t matches = 0;
    for (uint32_t i = 0; i < count; ++i) {
        JSValue body = ngon_quickjs_get_array_item(ctx, args[0], i);
        if (body_overlaps(ctx, body, min, max) != outside) ngon_quickjs_set_array_item(ctx, result, matches++, body);
        else JS_FreeValue(ctx, body);
    }
    return result;
}

typedef struct {
    Point start, direction, low, high, hit;
    double minimum_distance, distance;
    JSValue body, first, second;
} VertexRay;

static bool trace_vertex_edges(JSContext *ctx, VertexRay *ray, JSValueConst body)
{
    JSValue vertices;
    uint32_t length;
    Point points[MAX_NATIVE_VERTICES];
    if (!ngon_quickjs_read_field(body, solver_atoms[VERTICES], &vertices) ||
        !ngon_quickjs_array_length(vertices, &length) || length > MAX_NATIVE_VERTICES ||
        ngon_quickjs_read_points(vertices, x_atom, y_atom, points, length) != length) return false;
    uint32_t best = length;
    for (uint32_t i = 0; i < length; ++i) {
        const Point first = points[i];
        const Point second = points[i + 1 < length ? i + 1 : 0];
        const Point edge = {second.x - first.x, second.y - first.y};
        const Point offset = {ray->start.x - first.x, ray->start.y - first.y};
        const double denominator = edge.y * ray->direction.x - edge.x * ray->direction.y;
        if (denominator == 0) continue;
        const double a = (edge.x * offset.y - edge.y * offset.x) / denominator;
        if (!(a > 0 && a < 1)) continue;
        const double b = (ray->direction.x * offset.y - ray->direction.y * offset.x) / denominator;
        if (!(b >= 0 && b <= 1)) continue;
        const Point hit = {ray->start.x + a * ray->direction.x, ray->start.y + a * ray->direction.y};
        const Point delta = {ray->start.x - hit.x, ray->start.y - hit.y};
        const double distance = dot(delta, delta);
        if (distance >= ray->minimum_distance && distance < ray->distance) {
            ray->hit = hit;
            ray->distance = distance;
            best = i;
        }
    }
    if (best != length) {
        JS_FreeValue(ctx, ray->body);
        JS_FreeValue(ctx, ray->first);
        JS_FreeValue(ctx, ray->second);
        ray->body = JS_DupValue(ctx, body);
        ray->first = ngon_quickjs_get_array_item(ctx, vertices, best);
        ray->second = ngon_quickjs_get_array_item(ctx, vertices, best + 1 < length ? best + 1 : 0);
    }
    return true;
}

static bool trace_vertex_domain(JSContext *ctx, VertexRay *ray, JSValueConst domain)
{
    uint32_t length;
    if (!ngon_quickjs_array_length(domain, &length)) return false;
    for (uint32_t i = 0; i < length; ++i) {
        bool matched;
        i = ngon_quickjs_scan_bounds(domain, solver_atoms[BOUNDS], min_atom, max_atom, x_atom, y_atom,
            ray->low, ray->high, i, length, &matched);
        if (i == length) break;
        // Let the original query handle sparse arrays or custom bounds.
        if (!matched) return false;
        JSValue body = ngon_quickjs_get_array_item(ctx, domain, i);
        const bool ok = (solver_flag(ctx, body, MOB) && !solver_flag(ctx, body, ALIVE)) ||
            trace_vertex_edges(ctx, ray, body);
        JS_FreeValue(ctx, body);
        if (!ok) return false;
    }
    return true;
}

static JSValue trace_vertices(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    uint32_t domains;
    Point start, end;
    if (argc < 4 || !JS_IsNumber(args[3]) || !ngon_quickjs_array_length(args[2], &domains) ||
        !ngon_quickjs_read_point(args[0], x_atom, y_atom, &start.x, &start.y) ||
        !ngon_quickjs_read_point(args[1], x_atom, y_atom, &end.x, &end.y) ||
        !isfinite(start.x) || !isfinite(start.y) || !isfinite(end.x) || !isfinite(end.y)) return JS_UNDEFINED;
    VertexRay ray = {.start = start, .direction = {end.x - start.x, end.y - start.y},
        .low = {fmin(start.x, end.x), fmin(start.y, end.y)}, .high = {fmax(start.x, end.x), fmax(start.y, end.y)},
        .minimum_distance = number(ctx, args[3]), .distance = INFINITY, .body = JS_NULL, .first = JS_NULL, .second = JS_NULL};
    bool complete = true;
    for (uint32_t i = 0; i < domains; ++i) {
        JSValue domain = ngon_quickjs_get_array_item(ctx, args[2], i);
        complete = trace_vertex_domain(ctx, &ray, domain);
        JS_FreeValue(ctx, domain);
        if (!complete) break;
    }
    JSValue result = complete ? JS_NewObject(ctx) : JS_UNDEFINED;
    if (JS_IsObject(result)) {
        const bool hit = ray.distance < INFINITY;
        JS_DefinePropertyValue(ctx, result, x_atom, hit ? JS_NewFloat64(ctx, ray.hit.x) : JS_NULL, JS_PROP_C_W_E);
        JS_DefinePropertyValue(ctx, result, y_atom, hit ? JS_NewFloat64(ctx, ray.hit.y) : JS_NULL, JS_PROP_C_W_E);
        JS_DefinePropertyValue(ctx, result, solver_atoms[RAY_DISTANCE], JS_NewFloat64(ctx, ray.distance), JS_PROP_C_W_E);
        JS_DefinePropertyValue(ctx, result, solver_atoms[RAY_BODY], ray.body, JS_PROP_C_W_E);
        JS_DefinePropertyValue(ctx, result, solver_atoms[RAY_V1], ray.first, JS_PROP_C_W_E);
        JS_DefinePropertyValue(ctx, result, solver_atoms[RAY_V2], ray.second, JS_PROP_C_W_E);
    } else {
        JS_FreeValue(ctx, ray.body);
        JS_FreeValue(ctx, ray.first);
        JS_FreeValue(ctx, ray.second);
    }
    return result;
}

typedef struct {
    void *key;
    uint32_t index;
} BodyIndex;

static uint32_t body_index_size(uint32_t pairs)
{
    uint32_t size = 4;
    while (size < pairs * 4) size *= 2;
    return size;
}

static BodyIndex *body_index_slot(BodyIndex *index, uint32_t mask, JSValueConst object)
{
    void *key = JS_VALUE_GET_PTR(object);
    const uintptr_t address = (uintptr_t)key;
    uint32_t slot = ((address >> 4) ^ (address >> 12)) & mask;
    while (index[slot].index && index[slot].key != key) slot = (slot + 1) & mask;
    index[slot].key = key;
    return &index[slot];
}

static SolverBody *solver_body(JSContext *ctx, SolverBody *bodies, uint32_t *count,
    BodyIndex *lookup, uint32_t mask, JSValue object)
{
    BodyIndex *slot = body_index_slot(lookup, mask, object);
    if (slot->index) {
        JS_FreeValue(ctx, object);
        return &bodies[slot->index - 1];
    }
    SolverBody *body = &bodies[(*count)++];
    slot->index = *count;
    body->object = object;
    body->position = solver_point(ctx, object, POSITION);
    body->previous_vector = JS_GetProperty(ctx, object, solver_atoms[PREVIOUS]);
    body->previous = read_point(ctx, body->previous_vector);
    body->velocity_vector = JS_GetProperty(ctx, object, solver_atoms[VELOCITY]);
    body->angle = read_number(ctx, object, solver_atoms[ANGLE]);
    body->previous_angle = read_number(ctx, object, solver_atoms[PREVIOUS_ANGLE]);
    body->inverse_mass = read_number(ctx, object, solver_atoms[INVERSE_MASS]);
    body->inverse_inertia = read_number(ctx, object, solver_atoms[INVERSE_INERTIA]);
    body->fixed = solver_flag(ctx, object, STATIC) || solver_flag(ctx, object, SLEEPING);
    return body;
}

static bool solver_pair(JSContext *ctx, SolverPair *pair, SolverBody *bodies, uint32_t *body_count,
    BodyIndex *lookup, uint32_t mask, JSValueConst object, double scale, double friction_multiplier)
{
    JSValue contacts = JS_GetProperty(ctx, object, solver_atoms[CONTACTS]);
    uint32_t count = count_values(ctx, contacts);
    if (!count || count > 2) { JS_FreeValue(ctx, contacts); return false; }
    JSValue collision = JS_GetProperty(ctx, object, solver_atoms[COLLISION]);
    pair->contact_count = count;
    pair->a = solver_body(ctx, bodies, body_count, lookup, mask, JS_GetProperty(ctx, collision, solver_atoms[PARENT_A]));
    pair->b = solver_body(ctx, bodies, body_count, lookup, mask, JS_GetProperty(ctx, collision, solver_atoms[PARENT_B]));
    pair->normal = solver_point(ctx, collision, NORMAL);
    pair->tangent = solver_point(ctx, collision, TANGENT);
    pair->separation = read_number(ctx, object, solver_atoms[SEPARATION]);
    pair->friction = read_number(ctx, object, solver_atoms[FRICTION]);
    pair->friction_limit = pair->friction * read_number(ctx, object, solver_atoms[STATIC_FRICTION]) * friction_multiplier * scale;
    pair->restitution = read_number(ctx, object, solver_atoms[RESTITUTION]);
    const double share = 1.0 / count;
    const double inverse_mass = pair->a->inverse_mass + pair->b->inverse_mass;
    for (uint32_t i = 0; i < count; ++i) {
        SolverContact *contact = &pair->contacts[i];
        contact->object = ngon_quickjs_get_array_item(ctx, contacts, i);
        Point vertex = solver_point(ctx, contact->object, VERTEX);
        contact->offset_a = (Point){vertex.x - pair->a->position.x, vertex.y - pair->a->position.y};
        contact->offset_b = (Point){vertex.x - pair->b->position.x, vertex.y - pair->b->position.y};
        // The contact arms and body mass stay fixed across velocity iterations.
        const double cross_a = contact->offset_a.x * pair->normal.y - contact->offset_a.y * pair->normal.x;
        const double cross_b = contact->offset_b.x * pair->normal.y - contact->offset_b.y * pair->normal.x;
        contact->effective_mass = share / (inverse_mass + pair->a->inverse_inertia * cross_a * cross_a
            + pair->b->inverse_inertia * cross_b * cross_b);
        contact->normal_impulse = read_number(ctx, contact->object, solver_atoms[NORMAL_IMPULSE]);
        contact->tangent_impulse = read_number(ctx, contact->object, solver_atoms[TANGENT_IMPULSE]);
    }
    JS_FreeValue(ctx, collision);
    JS_FreeValue(ctx, contacts);
    return true;
}

static void apply_velocity_impulse(SolverPair *pair, const SolverContact *contact, Point impulse)
{
    SolverBody *a = pair->a, *b = pair->b;
    if (!a->fixed) {
        a->previous.x += impulse.x * a->inverse_mass;
        a->previous.y += impulse.y * a->inverse_mass;
        a->previous_angle += (contact->offset_a.x * impulse.y - contact->offset_a.y * impulse.x) * a->inverse_inertia;
    }
    if (!b->fixed) {
        b->previous.x -= impulse.x * b->inverse_mass;
        b->previous.y -= impulse.y * b->inverse_mass;
        b->previous_angle -= (contact->offset_b.x * impulse.y - contact->offset_b.y * impulse.x) * b->inverse_inertia;
    }
}

static void warm_velocity(SolverPair *pair)
{
    for (uint32_t i = 0; i < pair->contact_count; ++i) {
        const SolverContact *contact = &pair->contacts[i];
        const double normal = contact->normal_impulse, tangent = contact->tangent_impulse;
        if (normal == 0 && tangent == 0) continue;
        const Point impulse = {pair->normal.x * normal + pair->tangent.x * tangent,
            pair->normal.y * normal + pair->tangent.y * tangent};
        apply_velocity_impulse(pair, contact, impulse);
    }
}

static double clamp_tangent_impulse(double value, double limit)
{
    if (isfinite(value) && isfinite(limit) && limit > 0) {
        return value < -limit ? -limit : value > limit ? limit : value;
    }
    return fmin(fmax(value, -limit), limit);
}

static void solve_pair(SolverPair *pair, double scale, double resting_normal, double resting_tangent)
{
    SolverBody *a = pair->a, *b = pair->b;
    a->velocity = (Point){a->position.x - a->previous.x, a->position.y - a->previous.y};
    b->velocity = (Point){b->position.x - b->previous.x, b->position.y - b->previous.y};
    a->spin = a->angle - a->previous_angle;
    b->spin = b->angle - b->previous_angle;
    for (uint32_t i = 0; i < pair->contact_count; ++i) {
        SolverContact *contact = &pair->contacts[i];
        Point arm_a = contact->offset_a, arm_b = contact->offset_b;
        Point relative = {(a->velocity.x - arm_a.y * a->spin) - (b->velocity.x - arm_b.y * b->spin),
            (a->velocity.y + arm_a.x * a->spin) - (b->velocity.y + arm_b.x * b->spin)};
        double normal_speed = dot(relative, pair->normal);
        double tangent_speed = dot(relative, pair->tangent);
        double separation = pair->separation + normal_speed;
        double friction = (separation < 0 ? 0 : separation < 1 ? separation : 1) * pair->friction_limit;
        double max_tangent = DBL_MAX;
        double tangent = tangent_speed;
        if (tangent_speed > friction || -tangent_speed > friction) {
            max_tangent = fabs(tangent_speed);
            tangent = pair->friction * (tangent_speed > 0 ? 1 : -1) * scale;
            tangent = clamp_tangent_impulse(tangent, max_tangent);
        }
        double normal = (1 + pair->restitution) * normal_speed * contact->effective_mass;
        tangent *= contact->effective_mass;
        if (normal_speed * normal_speed > resting_normal && normal_speed < 0) contact->normal_impulse = 0;
        else {
            double previous = contact->normal_impulse;
            const double total = previous + normal;
            contact->normal_impulse = total < 0 ? total : total > 0 ? 0 : fmin(total, 0);
            normal = contact->normal_impulse - previous;
        }
        if (tangent_speed * tangent_speed > resting_tangent) contact->tangent_impulse = 0;
        else {
            double previous = contact->tangent_impulse;
            contact->tangent_impulse = clamp_tangent_impulse(previous + tangent, max_tangent);
            tangent = contact->tangent_impulse - previous;
        }
        Point impulse = {pair->normal.x * normal + pair->tangent.x * tangent,
            pair->normal.y * normal + pair->tangent.y * tangent};
        apply_velocity_impulse(pair, contact, impulse);
    }
}

static JSValue solve_velocity(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 6) return JS_ThrowTypeError(ctx, "missing Matter.js solver parameters");
    const uint32_t count = count_values(ctx, args[0]);
    const unsigned rounds = (unsigned)number(ctx, args[2]);
    if (!count || !rounds) return JS_TRUE;
    if (count > 1024 || rounds > 16) return JS_FALSE;
    const uint32_t index_size = body_index_size(count);
    _Static_assert(_Alignof(SolverPair) >= _Alignof(SolverBody), "velocity workspace body alignment");
    _Static_assert(_Alignof(SolverBody) >= _Alignof(BodyIndex), "velocity workspace lookup alignment");
    const size_t bytes = count * (sizeof(SolverPair) + 2 * sizeof(SolverBody)) + index_size * sizeof(BodyIndex);
    SolverPair *pairs = acquire_solver_workspace(ctx, bytes);
    if (!pairs) return JS_EXCEPTION;
    SolverBody *bodies = (SolverBody *)(pairs + count);
    BodyIndex *lookup = (BodyIndex *)(bodies + count * 2);
    memset(lookup, 0, index_size * sizeof(*lookup));
    double scale = number(ctx, args[1]);
    scale *= scale;
    const double resting_normal = number(ctx, args[3]) * scale;
    const double resting_tangent = number(ctx, args[4]) * scale;
    const double friction_multiplier = number(ctx, args[5]);
    uint32_t pair_count = 0, body_count = 0;
    bool supported = true;
    for (uint32_t i = 0; i < count && supported; ++i) {
        JSValue pair = ngon_quickjs_get_array_item(ctx, args[0], i);
        if (solver_flag(ctx, pair, ACTIVE) && !solver_flag(ctx, pair, SENSOR)) {
            supported = solver_pair(ctx, &pairs[pair_count], bodies, &body_count, lookup, index_size - 1,
                pair, scale, friction_multiplier);
            if (supported) ++pair_count;
        }
        JS_FreeValue(ctx, pair);
    }
    if (supported) {
        if (argc > 6 && JS_ToBool(ctx, args[6])) {
            for (uint32_t i = 0; i < pair_count; ++i) warm_velocity(&pairs[i]);
        }
        for (unsigned round = 0; round < rounds; ++round) {
            for (uint32_t i = 0; i < pair_count; ++i) solve_pair(&pairs[i], scale, resting_normal, resting_tangent);
        }
    }
    for (uint32_t i = 0; i < pair_count; ++i) {
        for (uint32_t j = 0; j < pairs[i].contact_count; ++j) {
            SolverContact *contact = &pairs[i].contacts[j];
            if (supported) {
                JS_SetProperty(ctx, contact->object, solver_atoms[NORMAL_IMPULSE], JS_NewFloat64(ctx, contact->normal_impulse));
                JS_SetProperty(ctx, contact->object, solver_atoms[TANGENT_IMPULSE], JS_NewFloat64(ctx, contact->tangent_impulse));
            }
            JS_FreeValue(ctx, contact->object);
        }
    }
    for (uint32_t i = 0; i < body_count; ++i) {
        SolverBody *body = &bodies[i];
        if (supported) {
            write_point(ctx, body->velocity_vector, body->velocity);
            JS_SetProperty(ctx, body->object, solver_atoms[SPIN], JS_NewFloat64(ctx, body->spin));
            if (!body->fixed) {
                write_point(ctx, body->previous_vector, body->previous);
                JS_SetProperty(ctx, body->object, solver_atoms[PREVIOUS_ANGLE], JS_NewFloat64(ctx, body->previous_angle));
            }
        }
        JS_FreeValue(ctx, body->previous_vector);
        JS_FreeValue(ctx, body->velocity_vector);
        JS_FreeValue(ctx, body->object);
    }
    release_solver_workspace(ctx, pairs);
    return JS_NewBool(ctx, supported);
}

typedef struct {
    JSValue object;
    Point min, max;
    uint32_t original_index, category, mask, parts;
    double group;
    bool fixed, filter_loaded;
} SweepBody;

static uint32_t collision_bits(JSContext *ctx, JSValueConst filter, enum SolverField field)
{
    JSValue value = JS_GetProperty(ctx, filter, solver_atoms[field]);
    if (JS_VALUE_GET_TAG(value) == JS_TAG_INT) return (uint32_t)JS_VALUE_GET_INT(value);
    uint32_t bits = 0;
    JS_ToUint32(ctx, &bits, value);
    JS_FreeValue(ctx, value);
    return bits;
}

static void load_collision_filter(JSContext *ctx, SweepBody *body)
{
    if (body->filter_loaded) return;
    JSValue filter = JS_GetProperty(ctx, body->object, solver_atoms[COLLISION_FILTER]);
    body->group = read_number(ctx, filter, solver_atoms[GROUP]);
    body->category = collision_bits(ctx, filter, CATEGORY);
    body->mask = collision_bits(ctx, filter, MASK);
    body->filter_loaded = true;
    JS_FreeValue(ctx, filter);
}

static bool collision_enabled(JSContext *ctx, SweepBody *a, SweepBody *b)
{
    load_collision_filter(ctx, a);
    load_collision_filter(ctx, b);
    if (a->group == b->group && a->group != 0) return a->group > 0;
    return (a->mask & b->category) && (b->mask & a->category);
}

static JSValue broadphase(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 1) return JS_ThrowTypeError(ctx, "missing Matter.js detector bodies");
    const uint32_t count = count_values(ctx, args[0]);
    const bool filter_pairs = argc > 1 && JS_ToBool(ctx, args[1]) > 0;
    const bool resolve_contacts = argc >= 7;
    enum { max_sweep_bodies = 1024 };
    if (count > max_sweep_bodies) return JS_UNDEFINED;
    SweepBody local[128];
    SweepBody *bodies = count <= 128 ? local : acquire_solver_workspace(ctx, count * sizeof(*bodies));
    if (!bodies) return JS_EXCEPTION;
    JSValue table = JS_UNDEFINED;
    JSValue result = JS_UNDEFINED;
    if (resolve_contacts) {
        table = JS_IsObject(args[2]) ? ngon_quickjs_get_field(ctx, args[2], solver_atoms[PAIR_TABLE]) : JS_UNDEFINED;
        result = JS_IsException(table) ? JS_EXCEPTION : JS_NewArray(ctx);
        if (JS_IsException(result)) {
            JS_FreeValue(ctx, table);
            if (bodies != local) release_solver_workspace(ctx, bodies);
            return result;
        }
    }
    for (uint32_t i = 0; i < count; ++i) {
        JSValue object = ngon_quickjs_get_array_item(ctx, args[0], i);
        Point lower, upper;
        if (!ngon_quickjs_read_bounds(object, solver_atoms[BOUNDS], min_atom, max_atom, x_atom, y_atom, &lower, &upper)) {
            JSValue bounds = JS_GetProperty(ctx, object, solver_atoms[BOUNDS]);
            JSValue min = JS_GetProperty(ctx, bounds, min_atom);
            JSValue max = JS_GetProperty(ctx, bounds, max_atom);
            lower = read_point(ctx, min);
            upper = read_point(ctx, max);
            JS_FreeValue(ctx, min);
            JS_FreeValue(ctx, max);
            JS_FreeValue(ctx, bounds);
        }
        bodies[i] = (SweepBody){.object = object, .min = lower, .max = upper,
            .original_index = i, .fixed = solver_flag(ctx, object, STATIC) || solver_flag(ctx, object, SLEEPING)};
    }
    // Preserve the bundled detector's stable X order, including equal bounds.
    for (uint32_t i = 1; i < count; ++i) {
        SweepBody body = bodies[i];
        uint32_t j = i;
        for (; j > 0 && bodies[j - 1].min.x > body.min.x; --j) bodies[j] = bodies[j - 1];
        bodies[j] = body;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (bodies[i].original_index != i) ngon_quickjs_set_array_item(ctx, args[0], i, JS_DupValue(ctx, bodies[i].object));
    }
    // Fixed bodies collide only with moving ones. Skip fixed runs in X order
    // so the engine still receives every contact in the original order.
    uint16_t next_moving[max_sweep_bodies + 1];
    next_moving[count] = count;
    for (uint32_t i = count; i > 0; --i) next_moving[i - 1] = bodies[i - 1].fixed ? next_moving[i] : i - 1;
    enum { staged_capacity = 512 };
    JSValue staged[staged_capacity];
    uint32_t entries = 0;
    for (uint32_t i = 0; i < count; ++i) {
        SweepBody *a = &bodies[i];
        for (uint32_t j = a->fixed ? next_moving[i + 1] : i + 1; j < count;
            j = a->fixed ? next_moving[j + 1] : j + 1) {
            SweepBody *b = &bodies[j];
            if (b->min.x > a->max.x) break;
            if (a->max.y < b->min.y || a->min.y > b->max.y ||
                (filter_pairs && !collision_enabled(ctx, a, b))) continue;
            if (resolve_contacts) {
                if (!a->parts) a->parts = part_count(ctx, a->object);
                if (!b->parts) b->parts = part_count(ctx, b->object);
                JSValue values[] = {a->object, b->object, args[2], result};
                if (!append_collision(ctx, table, args + 3, values, a->parts, b->parts, &entries)) {
                    JS_FreeValue(ctx, result);
                    result = JS_EXCEPTION;
                    goto cleanup;
                }
            } else if (entries < staged_capacity) {
                staged[entries++] = JS_DupValue(ctx, a->object);
                staged[entries++] = JS_DupValue(ctx, b->object);
            } else {
                if (entries == staged_capacity) result = JS_NewArrayFrom(ctx, entries, staged);
                if (JS_IsException(result)) goto cleanup;
                if (ngon_quickjs_set_array_item(ctx, result, entries++, JS_DupValue(ctx, a->object)) < 0 ||
                    ngon_quickjs_set_array_item(ctx, result, entries++, JS_DupValue(ctx, b->object)) < 0) {
                    JS_FreeValue(ctx, result);
                    result = JS_EXCEPTION;
                    goto cleanup;
                }
            }
        }
    }
    if (JS_IsUndefined(result)) result = JS_NewArrayFrom(ctx, entries, staged);
cleanup:
    JS_FreeValue(ctx, table);
    for (uint32_t i = 0; i < count; ++i) JS_FreeValue(ctx, bodies[i].object);
    if (bodies != local) release_solver_workspace(ctx, bodies);
    return result;
}

typedef struct {
    JSValue object, vector;
    Point impulse;
    double share;
    bool is_static, fixed;
} PositionBody;

typedef struct {
    PositionBody *a, *b;
    JSValue object;
    Point normal, penetration;
    double separation, slop;
} PositionPair;

static JSValue count_position_contacts(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (!argc) return JS_ThrowTypeError(ctx, "missing Matter.js contact pairs");
    const uint32_t count = count_values(ctx, args[0]);
    for (uint32_t i = 0; i < count; ++i) {
        JSValue pair = ngon_quickjs_get_array_item(ctx, args[0], i);
        if (solver_flag(ctx, pair, ACTIVE)) {
            JSValue contacts = JS_GetProperty(ctx, pair, solver_atoms[CONTACTS]);
            JSValue collision = JS_GetProperty(ctx, pair, solver_atoms[COLLISION]);
            const uint32_t touching = count_values(ctx, contacts);
            JSValue a = JS_GetProperty(ctx, collision, solver_atoms[PARENT_A]);
            JSValue b = JS_GetProperty(ctx, collision, solver_atoms[PARENT_B]);
            write_number(ctx, a, TOTAL_CONTACTS, read_number(ctx, a, solver_atoms[TOTAL_CONTACTS]) + touching);
            write_number(ctx, b, TOTAL_CONTACTS, read_number(ctx, b, solver_atoms[TOTAL_CONTACTS]) + touching);
            JS_FreeValue(ctx, b);
            JS_FreeValue(ctx, a);
            JS_FreeValue(ctx, collision);
            JS_FreeValue(ctx, contacts);
        }
        JS_FreeValue(ctx, pair);
    }
    return JS_UNDEFINED;
}

static PositionBody *position_body(JSContext *ctx, PositionBody *bodies, uint32_t *count,
    BodyIndex *lookup, uint32_t mask, JSValue object, double dampen)
{
    BodyIndex *slot = body_index_slot(lookup, mask, object);
    if (slot->index) {
        JS_FreeValue(ctx, object);
        return &bodies[slot->index - 1];
    }
    PositionBody *body = &bodies[(*count)++];
    slot->index = *count;
    body->object = object;
    body->vector = JS_GetProperty(ctx, object, solver_atoms[POSITION_IMPULSE]);
    body->impulse = read_point(ctx, body->vector);
    body->share = dampen / read_number(ctx, object, solver_atoms[TOTAL_CONTACTS]);
    body->is_static = solver_flag(ctx, object, STATIC);
    body->fixed = body->is_static || solver_flag(ctx, object, SLEEPING);
    return body;
}

static JSValue solve_position(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 4) return JS_ThrowTypeError(ctx, "missing Matter.js position solver parameters");
    const uint32_t count = count_values(ctx, args[0]);
    const unsigned rounds = (unsigned)number(ctx, args[2]);
    if (!count || !rounds) return JS_TRUE;
    if (count > 1024 || rounds > 16) return JS_FALSE;
    const uint32_t index_size = body_index_size(count);
    _Static_assert(_Alignof(PositionPair) >= _Alignof(PositionBody), "position workspace body alignment");
    _Static_assert(_Alignof(PositionBody) >= _Alignof(BodyIndex), "position workspace lookup alignment");
    const size_t bytes = count * (sizeof(PositionPair) + 2 * sizeof(PositionBody)) + index_size * sizeof(BodyIndex);
    PositionPair *pairs = acquire_solver_workspace(ctx, bytes);
    if (!pairs) return JS_EXCEPTION;
    PositionBody *bodies = (PositionBody *)(pairs + count);
    BodyIndex *lookup = (BodyIndex *)(bodies + count * 2);
    memset(lookup, 0, index_size * sizeof(*lookup));
    const double time_scale = number(ctx, args[1]);
    const double dampen = number(ctx, args[3]);
    uint32_t pair_count = 0, body_count = 0;
    for (uint32_t i = 0; i < count; ++i) {
        JSValue object = ngon_quickjs_get_array_item(ctx, args[0], i);
        if (!solver_flag(ctx, object, ACTIVE) || solver_flag(ctx, object, SENSOR)) {
            JS_FreeValue(ctx, object);
            continue;
        }
        JSValue collision = JS_GetProperty(ctx, object, solver_atoms[COLLISION]);
        PositionPair *pair = &pairs[pair_count++];
        pair->object = object;
        pair->a = position_body(ctx, bodies, &body_count, lookup, index_size - 1,
            JS_GetProperty(ctx, collision, solver_atoms[PARENT_A]), dampen);
        pair->b = position_body(ctx, bodies, &body_count, lookup, index_size - 1,
            JS_GetProperty(ctx, collision, solver_atoms[PARENT_B]), dampen);
        pair->normal = solver_point(ctx, collision, NORMAL);
        pair->penetration = solver_point(ctx, collision, PENETRATION);
        pair->slop = read_number(ctx, object, solver_atoms[SLOP]);
        JS_FreeValue(ctx, collision);
    }
    // Matter.js takes a separation snapshot before applying impulses in each pass.
    for (unsigned round = 0; round < rounds; ++round) {
        for (uint32_t i = 0; i < pair_count; ++i) {
            PositionPair *p = &pairs[i];
            Point separation = {p->b->impulse.x + p->penetration.x - p->a->impulse.x,
                p->b->impulse.y + p->penetration.y - p->a->impulse.y};
            p->separation = dot(p->normal, separation);
        }
        for (uint32_t i = 0; i < pair_count; ++i) {
            PositionPair *p = &pairs[i];
            double impulse = (p->separation - p->slop) * time_scale;
            if (p->a->is_static || p->b->is_static) impulse *= 2;
            if (!p->a->fixed) {
                p->a->impulse.x += p->normal.x * impulse * p->a->share;
                p->a->impulse.y += p->normal.y * impulse * p->a->share;
            }
            if (!p->b->fixed) {
                p->b->impulse.x -= p->normal.x * impulse * p->b->share;
                p->b->impulse.y -= p->normal.y * impulse * p->b->share;
            }
        }
    }
    for (uint32_t i = 0; i < pair_count; ++i) {
        JS_SetProperty(ctx, pairs[i].object, solver_atoms[SEPARATION], JS_NewFloat64(ctx, pairs[i].separation));
        JS_FreeValue(ctx, pairs[i].object);
    }
    for (uint32_t i = 0; i < body_count; ++i) {
        if (!bodies[i].fixed) write_point(ctx, bodies[i].vector, bodies[i].impulse);
        JS_FreeValue(ctx, bodies[i].vector);
        JS_FreeValue(ctx, bodies[i].object);
    }
    release_solver_workspace(ctx, pairs);
    return JS_TRUE;
}

static void shift_point(JSContext *ctx, JSValueConst object, enum SolverField field, Point delta)
{
    JSValue vector = ngon_quickjs_get_field(ctx, object, solver_atoms[field]);
    Point position = read_point(ctx, vector);
    write_point(ctx, vector, (Point){position.x + delta.x, position.y + delta.y});
    JS_FreeValue(ctx, vector);
}

static JSValue warm_constraints(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (!argc) return JS_ThrowTypeError(ctx, "missing Matter.js constraint bodies");
    const uint32_t count = count_values(ctx, args[0]);
    const bool finish = argc >= 3;
    const double warming = finish ? number(ctx, args[1]) : 0;
    for (uint32_t i = 0; i < count; ++i) {
        JSValue body = ngon_quickjs_get_array_item(ctx, args[0], i);
        if (!solver_flag(ctx, body, STATIC) &&
            !ngon_quickjs_idle_constraint(body, solver_atoms[CONSTRAINT_IMPULSE], x_atom, y_atom, solver_atoms[ANGLE])) {
            JSValue impulse = ngon_quickjs_get_field(ctx, body, solver_atoms[CONSTRAINT_IMPULSE]);
            Point movement = read_point(ctx, impulse);
            double spin = read_number(ctx, impulse, solver_atoms[ANGLE]);
            if (movement.x != 0 || movement.y != 0 || spin != 0) {
                if (finish) {
                    // Sleeping.set owns sleep counters and sleepEnd notifications.
                    JSValue woke = JS_Call(ctx, args[2], JS_UNDEFINED, 1, &body);
                    if (JS_IsException(woke)) {
                        JS_FreeValue(ctx, impulse);
                        JS_FreeValue(ctx, body);
                        return woke;
                    }
                    JS_FreeValue(ctx, woke);
                    movement = read_point(ctx, impulse);
                    spin = read_number(ctx, impulse, solver_atoms[ANGLE]);
                    move_parts(ctx, body, movement, solver_point(ctx, body, VELOCITY),
                        solver_point(ctx, body, POSITION), spin);
                    write_number(ctx, impulse, ANGLE, spin * warming);
                    write_point(ctx, impulse, (Point){movement.x * warming, movement.y * warming});
                } else {
                    shift_point(ctx, body, POSITION, movement);
                    write_number(ctx, body, ANGLE, read_number(ctx, body, solver_atoms[ANGLE]) + spin);
                }
            }
            JS_FreeValue(ctx, impulse);
        }
        JS_FreeValue(ctx, body);
    }
    return JS_UNDEFINED;
}

static JSValue finish_positions(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 2) return JS_ThrowTypeError(ctx, "missing Matter.js position update parameters");
    const uint32_t count = count_values(ctx, args[0]);
    const double warming = number(ctx, args[1]);
    for (uint32_t i = 0; i < count; ++i) {
        JSValue body = ngon_quickjs_get_array_item(ctx, args[0], i);
        Point movement;
        if (ngon_quickjs_read_point_field(body, solver_atoms[POSITION_IMPULSE], x_atom, y_atom, &movement.x, &movement.y) &&
            movement.x == 0 && movement.y == 0) {
            write_number(ctx, body, TOTAL_CONTACTS, 0);
            JS_FreeValue(ctx, body);
            continue;
        }
        JSValue impulse = ngon_quickjs_get_field(ctx, body, solver_atoms[POSITION_IMPULSE]);
        Point delta = read_point(ctx, impulse);
        write_number(ctx, body, TOTAL_CONTACTS, 0);
        if (delta.x != 0 || delta.y != 0) {
            const Point velocity = solver_point(ctx, body, VELOCITY);
            JSValue parts = ngon_quickjs_get_field(ctx, body, solver_atoms[PARTS]);
            const uint32_t length = count_values(ctx, parts);
            for (uint32_t j = 0; j < length; ++j) {
                JSValue part = ngon_quickjs_get_array_item(ctx, parts, j);
                JSValue vertices = ngon_quickjs_get_field(ctx, part, solver_atoms[VERTICES]);
                JSValue bounds = ngon_quickjs_get_field(ctx, part, solver_atoms[BOUNDS]);
                transform_vertices(ctx, vertices, bounds, delta, true, &velocity, (Point){0, 0}, 1, 0, false);
                shift_point(ctx, part, POSITION, delta);
                JS_FreeValue(ctx, bounds);
                JS_FreeValue(ctx, vertices);
                JS_FreeValue(ctx, part);
            }
            JS_FreeValue(ctx, parts);
            shift_point(ctx, body, PREVIOUS, delta);
            const Point next = dot(delta, velocity) < 0 ? (Point){0, 0} : (Point){delta.x * warming, delta.y * warming};
            write_point(ctx, impulse, next);
        }
        JS_FreeValue(ctx, impulse);
        JS_FreeValue(ctx, body);
    }
    return JS_UNDEFINED;
}

void physics_install(JSContext *ctx, JSValueConst global)
{
    x_atom = JS_NewAtom(ctx, "x");
    y_atom = JS_NewAtom(ctx, "y");
    min_atom = JS_NewAtom(ctx, "min");
    max_atom = JS_NewAtom(ctx, "max");
    length_atom = JS_NewAtom(ctx, "length");
    axis_atom = JS_NewAtom(ctx, "axis");
    overlap_atom = JS_NewAtom(ctx, "overlap");
    for (unsigned i = 0; i < FIELD_COUNT; ++i) solver_atoms[i] = JS_NewAtom(ctx, solver_names[i]);
    JS_SetPropertyStr(ctx, global, "__integrateMatterBody", JS_NewCFunction(ctx, body_update, "__integrateMatterBody", 4));
    JS_SetPropertyStr(ctx, global, "__integrateMatterBodies", JS_NewCFunction(ctx, bodies_update, "__integrateMatterBodies", 4));
    JS_SetPropertyStr(ctx, global, "__clearMatterForces", JS_NewCFunction(ctx, clear_forces, "__clearMatterForces", 1));
    JS_SetPropertyStr(ctx, global, "__applyMatterGravity", JS_NewCFunction(ctx, apply_gravity, "__applyMatterGravity", 4));
    JS_SetPropertyStr(ctx, global, "__warmMatterConstraints", JS_NewCFunction(ctx, warm_constraints, "__warmMatterConstraints", 3));
    JS_SetPropertyStr(ctx, global, "__solveMatterJoint", JS_NewCFunction(ctx, solve_joint, "__solveMatterJoint", 4));
    JS_SetPropertyStr(ctx, global, "__updateMatterBounds", JS_NewCFunction(ctx, bounds_only, "__updateMatterBounds", 3));
    JS_SetPropertyStr(ctx, global, "__overlapMatterAxes", JS_NewCFunction(ctx, overlap_axes, "__overlapMatterAxes", 4));
    JS_SetPropertyStr(ctx, global, "__containsMatterPoint", JS_NewCFunction(ctx, contains_point, "__containsMatterPoint", 2));
    JS_SetPropertyStr(ctx, global, "__findMatterSupports", JS_NewCFunction(ctx, find_supports, "__findMatterSupports", 5));
    JS_SetPropertyStr(ctx, global, "__matterContact", JS_NewCFunction(ctx, collision_contact, "__matterContact", 3));
    JS_SetPropertyStr(ctx, global, "__findMatterBodyPair", JS_NewCFunction(ctx, find_body_pair, "__findMatterBodyPair", 4));
    JS_SetPropertyStr(ctx, global, "__updateMatterPair", JS_NewCFunction(ctx, update_pair, "__updateMatterPair", 4));
    JS_SetPropertyStr(ctx, global, "__updateMatterPairs", JS_NewCFunction(ctx, update_pair_list, "__updateMatterPairs", 6));
    JS_SetPropertyStr(ctx, global, "__cacheMatterPolygons", JS_NewCFunction(ctx, cache_polygons, "__cacheMatterPolygons", 1));
    JS_SetPropertyStr(ctx, global, "__solveMatterVelocity", JS_NewCFunction(ctx, solve_velocity, "__solveMatterVelocity", 7));
    JS_SetPropertyStr(ctx, global, "__countMatterPositionContacts", JS_NewCFunction(ctx, count_position_contacts, "__countMatterPositionContacts", 1));
    JS_SetPropertyStr(ctx, global, "__solveMatterPosition", JS_NewCFunction(ctx, solve_position, "__solveMatterPosition", 4));
    JS_SetPropertyStr(ctx, global, "__finishMatterPositions", JS_NewCFunction(ctx, finish_positions, "__finishMatterPositions", 2));
    JS_SetPropertyStr(ctx, global, "__detectMatterPairs", JS_NewCFunction(ctx, broadphase, "__detectMatterPairs", 2));
    JS_SetPropertyStr(ctx, global, "__anyMatterBounds", JS_NewCFunction(ctx, any_in_bounds, "__anyMatterBounds", 5));
    JS_SetPropertyStr(ctx, global, "__packBodyPolygons", JS_NewCFunction(ctx, pack_body_polygons, "__packBodyPolygons", 6));
    JS_SetPropertyStr(ctx, global, "__applyExplosionKnockback", JS_NewCFunction(ctx, explosion_knockback, "__applyExplosionKnockback", 7));
    JS_SetPropertyStr(ctx, global, "__steerMob", JS_NewCFunction(ctx, steer_mob, "__steerMob", 6));
    JS_SetPropertyStr(ctx, global, "__anyMatterRay", JS_NewCFunction(ctx, ray_any, "__anyMatterRay", 4));
    JS_SetPropertyStr(ctx, global, "__queryMatterRegion", JS_NewCFunction(ctx, query_region, "__queryMatterRegion", 3));
    JS_SetPropertyStr(ctx, global, "__traceMatterVertices", JS_NewCFunction(ctx, trace_vertices, "__traceMatterVertices", 4));
}

void physics_destroy(JSContext *ctx)
{
    js_free(ctx, solver_workspace);
    solver_workspace = NULL;
    solver_workspace_size = 0;
    solver_workspace_busy = false;
    clear_polygon_cache(ctx);
    polygon_cache_enabled = false;
    for (unsigned i = 0; i < PAIR_KEY_SLOTS; ++i) {
        JS_FreeAtom(ctx, pair_keys[i].atom);
        pair_keys[i].atom = JS_ATOM_NULL;
    }
    JS_FreeAtom(ctx, x_atom);
    JS_FreeAtom(ctx, y_atom);
    JS_FreeAtom(ctx, min_atom);
    JS_FreeAtom(ctx, max_atom);
    JS_FreeAtom(ctx, length_atom);
    JS_FreeAtom(ctx, axis_atom);
    JS_FreeAtom(ctx, overlap_atom);
    for (unsigned i = 0; i < FIELD_COUNT; ++i) JS_FreeAtom(ctx, solver_atoms[i]);
}
