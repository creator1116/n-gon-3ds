#include "physics.h"

#include <float.h>
#include <math.h>
#include <stdbool.h>

typedef struct { double x, y; } Point;
enum { MAX_NATIVE_VERTICES = 96 };

static JSAtom x_atom, y_atom, min_atom, max_atom, length_atom, axis_atom, overlap_atom;

enum SolverField {
    ACTIVE, SENSOR, COLLISION, PARENT_A, PARENT_B, POSITION, PREVIOUS, VELOCITY,
    ANGLE, PREVIOUS_ANGLE, SPIN, STATIC, SLEEPING, INVERSE_MASS, INVERSE_INERTIA,
    NORMAL, TANGENT, CONTACTS, VERTEX, NORMAL_IMPULSE, TANGENT_IMPULSE, SEPARATION,
    FRICTION, STATIC_FRICTION, RESTITUTION, BOUNDS, POSITION_IMPULSE, TOTAL_CONTACTS, PENETRATION, SLOP, FIELD_COUNT
};

static JSAtom solver_atoms[FIELD_COUNT];
static const char *solver_names[FIELD_COUNT] = {
    "isActive", "isSensor", "collision", "parentA", "parentB", "position", "positionPrev", "velocity",
    "angle", "anglePrev", "angularVelocity", "isStatic", "isSleeping", "inverseMass", "inverseInertia",
    "normal", "tangent", "activeContacts", "vertex", "normalImpulse", "tangentImpulse", "separation",
    "friction", "frictionStatic", "restitution", "bounds", "positionImpulse", "totalContacts", "penetration", "slop",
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
    double normal_impulse, tangent_impulse;
} SolverContact;

typedef struct {
    SolverBody *a, *b;
    Point normal, tangent;
    double separation, friction, friction_limit, restitution;
    uint32_t contact_count;
    SolverContact contacts[2];
} SolverPair;

static double number(JSContext *ctx, JSValueConst value)
{
    double result = NAN;
    JS_ToFloat64(ctx, &result, value);
    return result;
}

static double read_number(JSContext *ctx, JSValueConst object, JSAtom atom)
{
    JSValue value = JS_GetProperty(ctx, object, atom);
    double result = number(ctx, value);
    JS_FreeValue(ctx, value);
    return result;
}

static Point read_point(JSContext *ctx, JSValueConst object)
{
    return (Point){read_number(ctx, object, x_atom), read_number(ctx, object, y_atom)};
}

static void write_point(JSContext *ctx, JSValueConst object, Point point)
{
    JS_SetProperty(ctx, object, x_atom, JS_NewFloat64(ctx, point.x));
    JS_SetProperty(ctx, object, y_atom, JS_NewFloat64(ctx, point.y));
}

static uint32_t count_values(JSContext *ctx, JSValueConst array)
{
    JSValue value = JS_GetProperty(ctx, array, length_atom);
    uint32_t length = 0;
    JS_ToUint32(ctx, &length, value);
    JS_FreeValue(ctx, value);
    return length;
}

static Point read_at(JSContext *ctx, JSValueConst array, uint32_t index)
{
    JSValue object = JS_GetPropertyUint32(ctx, array, index);
    Point point = read_point(ctx, object);
    JS_FreeValue(ctx, object);
    return point;
}

static Point rotate(Point point, double cosine, double sine)
{
    return (Point){point.x * cosine - point.y * sine, point.x * sine + point.y * cosine};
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
    JSValue min_value = JS_GetProperty(ctx, bounds, min_atom);
    JSValue max_value = JS_GetProperty(ctx, bounds, max_atom);
    write_point(ctx, min_value, minimum);
    write_point(ctx, max_value, maximum);
    JS_FreeValue(ctx, min_value);
    JS_FreeValue(ctx, max_value);
}

static void transform_vertices(JSContext *ctx, JSValueConst vertices, JSValueConst bounds,
    Point velocity, bool move, bool sweep, Point origin, double cosine, double sine, bool turn)
{
    Point min = {INFINITY, INFINITY};
    Point max = {-INFINITY, -INFINITY};
    const uint32_t count = count_values(ctx, vertices);
    for (uint32_t i = 0; i < count; ++i) {
        JSValue vertex = JS_GetPropertyUint32(ctx, vertices, i);
        Point p = read_point(ctx, vertex);
        if (move) {
            p.x += velocity.x;
            p.y += velocity.y;
            if (turn) {
                p = rotate((Point){p.x - origin.x, p.y - origin.y}, cosine, sine);
                p.x += origin.x;
                p.y += origin.y;
            }
            write_point(ctx, vertex, p);
        }
        JS_FreeValue(ctx, vertex);
        if (p.x < min.x) min.x = p.x;
        if (p.y < min.y) min.y = p.y;
        if (p.x > max.x) max.x = p.x;
        if (p.y > max.y) max.y = p.y;
    }
    update_bounds(ctx, bounds, min, max, velocity, sweep);
}

static JSValue move_shape(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 10) return JS_ThrowTypeError(ctx, "missing Matter.js shape parameters");
    Point velocity = {number(ctx, args[3]), number(ctx, args[4])};
    Point origin = {number(ctx, args[5]), number(ctx, args[6])};
    double cosine = number(ctx, args[7]);
    double sine = number(ctx, args[8]);
    bool turn = JS_ToBool(ctx, args[9]);
    transform_vertices(ctx, args[0], args[2], velocity, true, true, origin, cosine, sine, turn);
    if (turn) {
        const uint32_t length = count_values(ctx, args[1]);
        for (uint32_t i = 0; i < length; ++i) {
            JSValue axis = JS_GetPropertyUint32(ctx, args[1], i);
            write_point(ctx, axis, rotate(read_point(ctx, axis), cosine, sine));
            JS_FreeValue(ctx, axis);
        }
    }
    return JS_UNDEFINED;
}

static JSValue bounds_only(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 2) return JS_ThrowTypeError(ctx, "missing Matter.js bounds parameters");
    bool sweep = argc > 2 && JS_IsObject(args[2]);
    Point velocity = sweep ? read_point(ctx, args[2]) : (Point){0, 0};
    transform_vertices(ctx, args[1], args[0], velocity, false, sweep, (Point){0, 0}, 1, 0, false);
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

static JSValue overlap_axes(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 4) return JS_ThrowTypeError(ctx, "missing Matter.js collision parameters");
    const uint32_t count_a = count_values(ctx, args[1]);
    const uint32_t count_b = count_values(ctx, args[2]);
    const uint32_t count_axes = count_values(ctx, args[3]);
    if (count_a == 0 || count_b == 0 || count_a > MAX_NATIVE_VERTICES || count_b > MAX_NATIVE_VERTICES)
        return JS_FALSE;
    Point a[MAX_NATIVE_VERTICES], b[MAX_NATIVE_VERTICES];
    for (uint32_t i = 0; i < count_a; ++i) a[i] = read_at(ctx, args[1], i);
    for (uint32_t i = 0; i < count_b; ++i) b[i] = read_at(ctx, args[2], i);
    uint32_t best_axis = 0;
    double best_overlap = DBL_MAX;
    for (uint32_t i = 0; i < count_axes; ++i) {
        Point axis = read_at(ctx, args[3], i);
        double a_min, a_max, b_min, b_max;
        project(a, count_a, axis, &a_min, &a_max);
        project(b, count_b, axis, &b_min, &b_max);
        double ab = a_max - b_min, ba = b_max - a_min;
        double overlap = ab < ba ? ab : ba;
        if (overlap < best_overlap) {
            best_axis = i;
            best_overlap = overlap;
            if (overlap <= 0) break;
        }
    }
    JS_SetProperty(ctx, args[0], axis_atom, JS_GetPropertyUint32(ctx, args[3], best_axis));
    JS_SetProperty(ctx, args[0], overlap_atom, JS_NewFloat64(ctx, best_overlap));
    return JS_TRUE;
}

static Point solver_point(JSContext *ctx, JSValueConst object, enum SolverField field)
{
    JSValue value = JS_GetProperty(ctx, object, solver_atoms[field]);
    Point point = read_point(ctx, value);
    JS_FreeValue(ctx, value);
    return point;
}

static bool solver_flag(JSContext *ctx, JSValueConst object, enum SolverField field)
{
    JSValue value = JS_GetProperty(ctx, object, solver_atoms[field]);
    bool result = JS_ToBool(ctx, value) > 0;
    JS_FreeValue(ctx, value);
    return result;
}

static SolverBody *solver_body(JSContext *ctx, SolverBody *bodies, uint32_t *count, JSValue object)
{
    for (uint32_t i = 0; i < *count; ++i) {
        if (JS_VALUE_GET_PTR(bodies[i].object) == JS_VALUE_GET_PTR(object)) {
            JS_FreeValue(ctx, object);
            return &bodies[i];
        }
    }
    SolverBody *body = &bodies[(*count)++];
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
    JSValueConst object, double scale, double friction_multiplier)
{
    JSValue contacts = JS_GetProperty(ctx, object, solver_atoms[CONTACTS]);
    uint32_t count = count_values(ctx, contacts);
    if (!count || count > 2) { JS_FreeValue(ctx, contacts); return false; }
    JSValue collision = JS_GetProperty(ctx, object, solver_atoms[COLLISION]);
    pair->contact_count = count;
    pair->a = solver_body(ctx, bodies, body_count, JS_GetProperty(ctx, collision, solver_atoms[PARENT_A]));
    pair->b = solver_body(ctx, bodies, body_count, JS_GetProperty(ctx, collision, solver_atoms[PARENT_B]));
    pair->normal = solver_point(ctx, collision, NORMAL);
    pair->tangent = solver_point(ctx, collision, TANGENT);
    pair->separation = read_number(ctx, object, solver_atoms[SEPARATION]);
    pair->friction = read_number(ctx, object, solver_atoms[FRICTION]);
    pair->friction_limit = pair->friction * read_number(ctx, object, solver_atoms[STATIC_FRICTION]) * friction_multiplier * scale;
    pair->restitution = read_number(ctx, object, solver_atoms[RESTITUTION]);
    for (uint32_t i = 0; i < count; ++i) {
        SolverContact *contact = &pair->contacts[i];
        contact->object = JS_GetPropertyUint32(ctx, contacts, i);
        Point vertex = solver_point(ctx, contact->object, VERTEX);
        contact->offset_a = (Point){vertex.x - pair->a->position.x, vertex.y - pair->a->position.y};
        contact->offset_b = (Point){vertex.x - pair->b->position.x, vertex.y - pair->b->position.y};
        contact->normal_impulse = read_number(ctx, contact->object, solver_atoms[NORMAL_IMPULSE]);
        contact->tangent_impulse = read_number(ctx, contact->object, solver_atoms[TANGENT_IMPULSE]);
    }
    JS_FreeValue(ctx, collision);
    JS_FreeValue(ctx, contacts);
    return true;
}

static void solve_pair(SolverPair *pair, double scale, double resting_normal, double resting_tangent)
{
    SolverBody *a = pair->a, *b = pair->b;
    a->velocity = (Point){a->position.x - a->previous.x, a->position.y - a->previous.y};
    b->velocity = (Point){b->position.x - b->previous.x, b->position.y - b->previous.y};
    a->spin = a->angle - a->previous_angle;
    b->spin = b->angle - b->previous_angle;
    const double share = 1.0 / pair->contact_count;
    const double inverse_mass = a->inverse_mass + b->inverse_mass;
    for (uint32_t i = 0; i < pair->contact_count; ++i) {
        SolverContact *contact = &pair->contacts[i];
        Point arm_a = contact->offset_a, arm_b = contact->offset_b;
        Point relative = {(a->velocity.x - arm_a.y * a->spin) - (b->velocity.x - arm_b.y * b->spin),
            (a->velocity.y + arm_a.x * a->spin) - (b->velocity.y + arm_b.x * b->spin)};
        double normal_speed = dot(relative, pair->normal);
        double tangent_speed = dot(relative, pair->tangent);
        double separation = pair->separation + normal_speed;
        double friction = (separation < 0 ? 0 : fmin(separation, 1)) * pair->friction_limit;
        double max_tangent = DBL_MAX;
        double tangent = tangent_speed;
        if (tangent_speed > friction || -tangent_speed > friction) {
            max_tangent = fabs(tangent_speed);
            tangent = pair->friction * (tangent_speed > 0 ? 1 : -1) * scale;
            tangent = fmin(fmax(tangent, -max_tangent), max_tangent);
        }
        double cross_a = arm_a.x * pair->normal.y - arm_a.y * pair->normal.x;
        double cross_b = arm_b.x * pair->normal.y - arm_b.y * pair->normal.x;
        double effective_mass = share / (inverse_mass + a->inverse_inertia * cross_a * cross_a
            + b->inverse_inertia * cross_b * cross_b);
        double normal = (1 + pair->restitution) * normal_speed * effective_mass;
        tangent *= effective_mass;
        if (normal_speed * normal_speed > resting_normal && normal_speed < 0) contact->normal_impulse = 0;
        else {
            double previous = contact->normal_impulse;
            contact->normal_impulse = fmin(previous + normal, 0);
            normal = contact->normal_impulse - previous;
        }
        if (tangent_speed * tangent_speed > resting_tangent) contact->tangent_impulse = 0;
        else {
            double previous = contact->tangent_impulse;
            contact->tangent_impulse = fmin(fmax(previous + tangent, -max_tangent), max_tangent);
            tangent = contact->tangent_impulse - previous;
        }
        Point impulse = {pair->normal.x * normal + pair->tangent.x * tangent,
            pair->normal.y * normal + pair->tangent.y * tangent};
        if (!a->fixed) {
            a->previous.x += impulse.x * a->inverse_mass;
            a->previous.y += impulse.y * a->inverse_mass;
            a->previous_angle += (arm_a.x * impulse.y - arm_a.y * impulse.x) * a->inverse_inertia;
        }
        if (!b->fixed) {
            b->previous.x -= impulse.x * b->inverse_mass;
            b->previous.y -= impulse.y * b->inverse_mass;
            b->previous_angle -= (arm_b.x * impulse.y - arm_b.y * impulse.x) * b->inverse_inertia;
        }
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
    SolverPair *pairs = js_malloc(ctx, count * sizeof(*pairs));
    SolverBody *bodies = js_malloc(ctx, count * 2 * sizeof(*bodies));
    if (!pairs || !bodies) { js_free(ctx, pairs); js_free(ctx, bodies); return JS_EXCEPTION; }
    double scale = number(ctx, args[1]);
    scale *= scale;
    const double resting_normal = number(ctx, args[3]) * scale;
    const double resting_tangent = number(ctx, args[4]) * scale;
    const double friction_multiplier = number(ctx, args[5]);
    uint32_t pair_count = 0, body_count = 0;
    bool supported = true;
    for (uint32_t i = 0; i < count && supported; ++i) {
        JSValue pair = JS_GetPropertyUint32(ctx, args[0], i);
        if (solver_flag(ctx, pair, ACTIVE) && !solver_flag(ctx, pair, SENSOR)) {
            supported = solver_pair(ctx, &pairs[pair_count], bodies, &body_count, pair, scale, friction_multiplier);
            if (supported) ++pair_count;
        }
        JS_FreeValue(ctx, pair);
    }
    if (supported) {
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
    js_free(ctx, pairs);
    js_free(ctx, bodies);
    return JS_NewBool(ctx, supported);
}

typedef struct {
    JSValue object;
    Point min, max;
    uint32_t original_index;
    bool fixed;
} SweepBody;

static JSValue broadphase(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 1) return JS_ThrowTypeError(ctx, "missing Matter.js detector bodies");
    const uint32_t count = count_values(ctx, args[0]);
    if (count > 1024) return JS_UNDEFINED;
    SweepBody local[128];
    SweepBody *bodies = count <= 128 ? local : js_malloc(ctx, count * sizeof(*bodies));
    if (!bodies) return JS_EXCEPTION;
    for (uint32_t i = 0; i < count; ++i) {
        JSValue object = JS_GetPropertyUint32(ctx, args[0], i);
        JSValue bounds = JS_GetProperty(ctx, object, solver_atoms[BOUNDS]);
        JSValue min = JS_GetProperty(ctx, bounds, min_atom);
        JSValue max = JS_GetProperty(ctx, bounds, max_atom);
        bodies[i] = (SweepBody){object, read_point(ctx, min), read_point(ctx, max), i,
            solver_flag(ctx, object, STATIC) || solver_flag(ctx, object, SLEEPING)};
        JS_FreeValue(ctx, min);
        JS_FreeValue(ctx, max);
        JS_FreeValue(ctx, bounds);
    }
    // Preserve the bundled detector's stable X order, including equal bounds.
    for (uint32_t i = 1; i < count; ++i) {
        SweepBody body = bodies[i];
        uint32_t j = i;
        for (; j > 0 && bodies[j - 1].min.x > body.min.x; --j) bodies[j] = bodies[j - 1];
        bodies[j] = body;
    }
    JSValue result = JS_NewArray(ctx);
    if (!JS_IsException(result)) {
        uint32_t pairs = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const SweepBody *a = &bodies[i];
            if (a->original_index != i) JS_SetPropertyUint32(ctx, args[0], i, JS_DupValue(ctx, a->object));
            for (uint32_t j = i + 1; j < count; ++j) {
                const SweepBody *b = &bodies[j];
                if (b->min.x > a->max.x) break;
                if (a->max.y < b->min.y || a->min.y > b->max.y || (a->fixed && b->fixed)) continue;
                JS_SetPropertyUint32(ctx, result, pairs++, JS_DupValue(ctx, a->object));
                JS_SetPropertyUint32(ctx, result, pairs++, JS_DupValue(ctx, b->object));
            }
        }
    }
    for (uint32_t i = 0; i < count; ++i) JS_FreeValue(ctx, bodies[i].object);
    if (bodies != local) js_free(ctx, bodies);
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

static PositionBody *position_body(JSContext *ctx, PositionBody *bodies, uint32_t *count,
    JSValue object, double dampen)
{
    for (uint32_t i = 0; i < *count; ++i) {
        if (JS_VALUE_GET_PTR(bodies[i].object) == JS_VALUE_GET_PTR(object)) {
            JS_FreeValue(ctx, object);
            return &bodies[i];
        }
    }
    PositionBody *body = &bodies[(*count)++];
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
    PositionPair *pairs = js_malloc(ctx, count * sizeof(*pairs));
    PositionBody *bodies = js_malloc(ctx, count * 2 * sizeof(*bodies));
    if (!pairs || !bodies) { js_free(ctx, pairs); js_free(ctx, bodies); return JS_EXCEPTION; }
    const double time_scale = number(ctx, args[1]);
    const double dampen = number(ctx, args[3]);
    uint32_t pair_count = 0, body_count = 0;
    for (uint32_t i = 0; i < count; ++i) {
        JSValue object = JS_GetPropertyUint32(ctx, args[0], i);
        if (!solver_flag(ctx, object, ACTIVE) || solver_flag(ctx, object, SENSOR)) {
            JS_FreeValue(ctx, object);
            continue;
        }
        JSValue collision = JS_GetProperty(ctx, object, solver_atoms[COLLISION]);
        PositionPair *pair = &pairs[pair_count++];
        pair->object = object;
        pair->a = position_body(ctx, bodies, &body_count, JS_GetProperty(ctx, collision, solver_atoms[PARENT_A]), dampen);
        pair->b = position_body(ctx, bodies, &body_count, JS_GetProperty(ctx, collision, solver_atoms[PARENT_B]), dampen);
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
    js_free(ctx, pairs);
    js_free(ctx, bodies);
    return JS_TRUE;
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
    JS_SetPropertyStr(ctx, global, "__moveMatterShape", JS_NewCFunction(ctx, move_shape, "__moveMatterShape", 10));
    JS_SetPropertyStr(ctx, global, "__updateMatterBounds", JS_NewCFunction(ctx, bounds_only, "__updateMatterBounds", 3));
    JS_SetPropertyStr(ctx, global, "__overlapMatterAxes", JS_NewCFunction(ctx, overlap_axes, "__overlapMatterAxes", 4));
    JS_SetPropertyStr(ctx, global, "__solveMatterVelocity", JS_NewCFunction(ctx, solve_velocity, "__solveMatterVelocity", 6));
    JS_SetPropertyStr(ctx, global, "__solveMatterPosition", JS_NewCFunction(ctx, solve_position, "__solveMatterPosition", 4));
    JS_SetPropertyStr(ctx, global, "__detectMatterPairs", JS_NewCFunction(ctx, broadphase, "__detectMatterPairs", 1));
}

void physics_destroy(JSContext *ctx)
{
    JS_FreeAtom(ctx, x_atom);
    JS_FreeAtom(ctx, y_atom);
    JS_FreeAtom(ctx, min_atom);
    JS_FreeAtom(ctx, max_atom);
    JS_FreeAtom(ctx, length_atom);
    JS_FreeAtom(ctx, axis_atom);
    JS_FreeAtom(ctx, overlap_atom);
    for (unsigned i = 0; i < FIELD_COUNT; ++i) JS_FreeAtom(ctx, solver_atoms[i]);
}
