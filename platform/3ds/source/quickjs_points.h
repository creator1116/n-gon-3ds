#ifndef NGON_QUICKJS_POINTS_H
#define NGON_QUICKJS_POINTS_H

#include "quickjs.h"

size_t ngon_quickjs_heap_size(JSRuntime *runtime);

typedef struct { double x, y; } Point;

bool ngon_quickjs_read_point(JSValueConst object, JSAtom x, JSAtom y, double *px, double *py);
bool ngon_quickjs_write_point(JSValueConst object, JSAtom x, JSAtom y, double px, double py);
bool ngon_quickjs_array_length(JSValueConst array, uint32_t *length);
bool ngon_quickjs_array_field_length(JSValueConst object, JSAtom field, uint32_t *length);
JSValue ngon_quickjs_get_array_item(JSContext *ctx, JSValueConst array, uint32_t index);
int ngon_quickjs_set_array_item(JSContext *ctx, JSValueConst array, uint32_t index, JSValue value);
int ngon_quickjs_set_array_length(JSContext *ctx, JSValueConst array, uint32_t length);
bool ngon_quickjs_read_field(JSValueConst object, JSAtom field, JSValue *value);
JSValue ngon_quickjs_get_field(JSContext *ctx, JSValueConst object, JSAtom field);
int ngon_quickjs_set_field(JSContext *ctx, JSValueConst object, JSAtom field, JSValue value);
uint32_t ngon_quickjs_read_points(JSValueConst array, JSAtom x, JSAtom y, Point *points, uint32_t count);
uint32_t ngon_quickjs_move_points(JSValueConst array, JSAtom x, JSAtom y, uint32_t count,
    Point movement, Point origin, double cosine, double sine, bool turn, Point *minimum, Point *maximum);
uint32_t ngon_quickjs_rotate_points(JSValueConst array, JSAtom x, JSAtom y, uint32_t count,
    double cosine, double sine);

static inline Point ngon_rotate_point(Point point, double cosine, double sine)
{
    return (Point){point.x * cosine - point.y * sine, point.x * sine + point.y * cosine};
}

static inline Point ngon_move_point(Point point, Point movement, Point origin, double cosine, double sine, bool turn)
{
    point.x += movement.x;
    point.y += movement.y;
    if (turn) {
        point = ngon_rotate_point((Point){point.x - origin.x, point.y - origin.y}, cosine, sine);
        point.x += origin.x;
        point.y += origin.y;
    }
    return point;
}

static inline void ngon_extend_point_bounds(Point point, Point *minimum, Point *maximum)
{
    if (point.x < minimum->x) minimum->x = point.x;
    if (point.y < minimum->y) minimum->y = point.y;
    if (point.x > maximum->x) maximum->x = point.x;
    if (point.y > maximum->y) maximum->y = point.y;
}
bool ngon_quickjs_read_point_field(JSValueConst object, JSAtom field, JSAtom x, JSAtom y, double *px, double *py);
bool ngon_quickjs_read_bounds(JSValueConst body, JSAtom bounds, JSAtom min, JSAtom max, JSAtom x, JSAtom y,
    Point *lower, Point *upper);
uint32_t ngon_quickjs_scan_bounds(JSValueConst bodies, JSAtom bounds, JSAtom min, JSAtom max, JSAtom x, JSAtom y,
    Point low, Point high, uint32_t index, uint32_t end, bool *matched);
bool ngon_quickjs_clear_force(JSValueConst body, JSAtom force, JSAtom torque, JSAtom x, JSAtom y);
bool ngon_quickjs_idle_constraint(JSValueConst body, JSAtom impulse, JSAtom x, JSAtom y, JSAtom angle);
uint32_t ngon_quickjs_scan_body_pairs(JSValueConst pairs, JSValueConst body, JSAtom a, JSAtom b,
    uint32_t index, uint32_t end);
bool ngon_quickjs_read_number(JSValueConst object, JSAtom field, double *value);
bool ngon_quickjs_write_number(JSValueConst object, JSAtom field, double value);
bool ngon_quickjs_read_flag(JSValueConst object, JSAtom field, bool *value);

#endif
