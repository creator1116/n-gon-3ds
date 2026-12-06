class DOMPoint {
    constructor(x = 0, y = 0) { this.x = x; this.y = y; }
    matrixTransform(matrix) { return matrix.transformPoint(this); }
}

class DOMMatrix {
    constructor(a = 1, b = 0, c = 0, d = 1, e = 0, f = 0) {
        if (typeof a !== "number") [a, b, c, d, e, f] = a;
        this.a = a; this.b = b; this.c = c; this.d = d; this.e = e; this.f = f;
    }
    get values() { return [this.a, this.b, this.c, this.d, this.e, this.f]; }
    nativeValues() { return this.packed ??= Float64Array.of(this.a, this.b, this.c, this.d, this.e, this.f); }
    multiply(other) {
        const { a, b, c, d, e, f } = this;
        return new DOMMatrix(
            a * other.a + c * other.b, b * other.a + d * other.b,
            a * other.c + c * other.d, b * other.c + d * other.d,
            a * other.e + c * other.f + e, b * other.e + d * other.f + f,
        );
    }
    translate(x, y) {
        const { a, b, c, d, e, f } = this;
        return new DOMMatrix(a, b, c, d, a * x + c * y + e, b * x + d * y + f);
    }
    scale(x, y = x) {
        return new DOMMatrix(this.a * x, this.b * x, this.c * y, this.d * y, this.e, this.f);
    }
    rotate(degrees) {
        return this.rotateRadians(degrees * Math.PI / 180);
    }
    rotateRadians(angle) {
        const { a, b, c, d, e, f } = this;
        const cosine = Math.cos(angle), sine = Math.sin(angle);
        return new DOMMatrix(a * cosine + c * sine, b * cosine + d * sine,
            -a * sine + c * cosine, -b * sine + d * cosine, e, f);
    }
    inverse() {
        const { a, b, c, d, e, f } = this;
        const det = a * d - b * c;
        return new DOMMatrix(d / det, -b / det, -c / det, a / det, (c * f - d * e) / det, (b * e - a * f) / det);
    }
    transformPoint(point) {
        return new DOMPoint(this.a * point.x + this.c * point.y + this.e, this.b * point.x + this.d * point.y + this.f);
    }
}

// Path coordinates are passed to the renderer as packed doubles to keep the
// JavaScript-to-native cost independent of individual vertices.
class Path2D {
    constructor(path) {
        this.commands = new Float64Array(48);
        this.reset();
        if (path instanceof Path2D) this.addPath(path);
    }
    reset() {
        this.length = 0;
        this.hasPoint = false;
        this.left = this.top = Infinity;
        this.right = this.bottom = -Infinity;
        this.retained = null;
    }
    reserve(count) {
        const start = this.length;
        this.length += count;
        if (this.length > this.commands.length) {
            const larger = new Float64Array(Math.max(this.length, this.commands.length * 2));
            larger.set(this.commands.subarray(0, start));
            this.commands = larger;
        }
        this.retained = null;
        return start;
    }
    point(index, x, y) {
        this.commands[index] = x;
        this.commands[index + 1] = y;
        if (x < this.left) this.left = x;
        if (x > this.right) this.right = x;
        if (y < this.top) this.top = y;
        if (y > this.bottom) this.bottom = y;
    }
    buffer() { return this.commands.subarray(0, this.length); }
    moveTo(x, y) {
        const offset = this.reserve(3);
        this.commands[offset] = 0;
        this.point(offset + 1, x, y);
        this.hasPoint = true;
        this.x = this.firstX = x;
        this.y = this.firstY = y;
    }
    lineTo(x, y) {
        if (!this.hasPoint) { this.moveTo(x, y); return; }
        const offset = this.reserve(3);
        this.commands[offset] = 1;
        this.point(offset + 1, x, y);
        this.x = x;
        this.y = y;
    }
    quadraticCurveTo(a, b, x, y) {
        if (!this.hasPoint) this.moveTo(a, b);
        const offset = this.reserve(5);
        this.commands[offset] = 2;
        this.point(offset + 1, a, b);
        this.point(offset + 3, x, y);
        this.x = x;
        this.y = y;
    }
    bezierCurveTo(a, b, c, d, x, y) {
        if (!this.hasPoint) this.moveTo(a, b);
        const offset = this.reserve(7);
        this.commands[offset] = 3;
        this.point(offset + 1, a, b);
        this.point(offset + 3, c, d);
        this.point(offset + 5, x, y);
        this.x = x;
        this.y = y;
    }
    closePath() {
        if (!this.hasPoint) return;
        const offset = this.reserve(1);
        this.commands[offset] = 4;
        this.x = this.firstX;
        this.y = this.firstY;
    }
    rect(x, y, width, height) {
        this.moveTo(x, y);
        this.lineTo(x + width, y);
        this.lineTo(x + width, y + height);
        this.lineTo(x, y + height);
        this.closePath();
    }
    arc(x, y, radius, start, end, ccw = false) { this.ellipse(x, y, radius, radius, 0, start, end, ccw); }
    arcTo(x, y, nextX, nextY, radius) {
        if (!this.hasPoint) { this.moveTo(x, y); return; }
        let ax = this.x - x, ay = this.y - y;
        let [bx, by] = [nextX - x, nextY - y];
        const a = Math.hypot(ax, ay), b = Math.hypot(bx, by);
        if (!a || !b || radius <= 0) { this.lineTo(x, y); return; }
        ax /= a; ay /= a; bx /= b; by /= b;
        const cross = ax * by - ay * bx;
        if (Math.abs(cross) < 1e-8) { this.lineTo(x, y); return; }
        const halfAngle = Math.acos(Math.max(-1, Math.min(1, ax * bx + ay * by))) / 2;
        const tangent = radius / Math.tan(halfAngle);
        const centerScale = radius / (Math.sin(halfAngle) * Math.hypot(ax + bx, ay + by));
        const cx = (ax + bx) * centerScale, cy = (ay + by) * centerScale;
        this.arc(x + cx, y + cy, radius, Math.atan2(ay * tangent - cy, ax * tangent - cx),
            Math.atan2(by * tangent - cy, bx * tangent - cx), cross > 0);
    }
    ellipse(x, y, rx, ry, rotation, start, end, ccw = false) {
        if (rx < 0 || ry < 0 || ![x, y, rx, ry, rotation, start, end].every(Number.isFinite)) return;
        const turn = 2 * Math.PI;
        let swing = end - start;
        if (!ccw && rotation === 0 && start === 0 && swing >= turn) {
            const u = rx * 0.5522847498307936, v = ry * 0.5522847498307936;
            const left = x - rx, right = x + rx, top = y - ry, bottom = y + ry;
            this.lineTo(right, y);
            const offset = this.reserve(28);
            const commands = this.commands;
            commands[offset] = commands[offset + 7] = commands[offset + 14] = commands[offset + 21] = 3;
            commands[offset + 1] = right;
            commands[offset + 2] = y + v;
            commands[offset + 3] = x + u;
            commands[offset + 4] = bottom;
            commands[offset + 5] = x;
            commands[offset + 6] = bottom;
            commands[offset + 8] = x - u;
            commands[offset + 9] = bottom;
            commands[offset + 10] = left;
            commands[offset + 11] = y + v;
            commands[offset + 12] = left;
            commands[offset + 13] = y;
            commands[offset + 15] = left;
            commands[offset + 16] = y - v;
            commands[offset + 17] = x - u;
            commands[offset + 18] = top;
            commands[offset + 19] = x;
            commands[offset + 20] = top;
            commands[offset + 22] = x + u;
            commands[offset + 23] = top;
            commands[offset + 24] = right;
            commands[offset + 25] = y - v;
            commands[offset + 26] = right;
            commands[offset + 27] = y;
            this.left = Math.min(this.left, left);
            this.right = Math.max(this.right, right);
            this.top = Math.min(this.top, top);
            this.bottom = Math.max(this.bottom, bottom);
            return;
        }
        if (ccw) swing = swing <= -turn ? -turn : -(((-swing % turn) + turn) % turn);
        else swing = swing >= turn ? turn : ((swing % turn) + turn) % turn;
        const c = Math.cos(rotation), s = Math.sin(rotation);
        const point = (a, tangent = 0) => {
            const px = rx * (Math.cos(a) - tangent * Math.sin(a));
            const py = ry * (Math.sin(a) + tangent * Math.cos(a));
            return [x + c * px - s * py, y + s * px + c * py];
        };
        this.lineTo(...point(start));
        const segments = Math.ceil(Math.abs(swing) / (Math.PI / 2));
        const delta = swing / segments;
        const tangent = 4 / 3 * Math.tan(delta / 4);
        for (let i = 0; i < segments; i++) {
            const angle = start + i * delta;
            this.bezierCurveTo(...point(angle, tangent), ...point(angle + delta, -tangent), ...point(angle + delta));
        }
    }
    addPath(path, matrix = new DOMMatrix()) {
        if (!path.hasPoint) return;
        const { a, b, c, d, e, f } = matrix;
        const commands = path.commands, count = path.length;
        const offset = this.reserve(count);
        const coordinates = [2, 2, 4, 6, 0];
        for (let i = 0; i < count;) {
            const code = commands[i];
            this.commands[offset + i++] = code;
            for (let j = 0; j < coordinates[code]; j += 2, i += 2) {
                const x = commands[i], y = commands[i + 1];
                this.point(offset + i, a * x + c * y + e, b * x + d * y + f);
            }
        }
        const { x, y, firstX, firstY } = path;
        this.hasPoint = true;
        this.x = a * x + c * y + e;
        this.y = b * x + d * y + f;
        this.firstX = a * firstX + c * firstY + e;
        this.firstY = b * firstX + d * firstY + f;
    }
}

class CanvasGradient {
    constructor(type, points) { this.type = type; this.points = points; this.stops = []; }
    addColorStop(offset, color) {
        this.stops.push([offset, color]);
        this.stops.sort((a, b) => a[0] - b[0]);
        this.native = undefined;
        this.used = false;
    }
}

const canvasDefaults = {
    fillStyle: "#000", strokeStyle: "#000", lineWidth: 1, lineJoin: "miter", lineCap: "butt",
    globalAlpha: 1, globalCompositeOperation: "source-over", miterLimit: 10,
    font: "10px sans-serif", textAlign: "start", textBaseline: "alphabetic", lineDashOffset: 0,
};
const canvasStateKeys = Object.keys(canvasDefaults);

class CanvasContext {
    constructor(visible) {
        this.visible = visible;
        this.rendering = visible;
        this.reset();
    }
    reset() {
        Object.assign(this, canvasDefaults);
        this.stack = [];
        this.stackDepth = 0;
        this.matrix = new DOMMatrix();
        this.dashes = [];
        this.path = new Path2D();
        if (this.visible) __drawing(4);
    }
    save() {
        const state = this.stack[this.stackDepth++] ??= {};
        state.matrix = this.matrix;
        state.dashes = this.dashes;
        state.nativeClip = false;
        for (const key of canvasStateKeys) state[key] = this[key];
    }
    restore() {
        if (!this.stackDepth) return;
        const state = this.stack[--this.stackDepth];
        if (state.nativeClip) __drawing(3);
        this.matrix = state.matrix;
        this.dashes = state.dashes;
        for (const key of canvasStateKeys) this[key] = state[key];
    }
    beginPath() { this.path.reset(); }
    moveTo(x, y) { if (this.rendering) this.path.moveTo(x, y); }
    lineTo(x, y) { if (this.rendering) this.path.lineTo(x, y); }
    quadraticCurveTo(a, b, x, y) { if (this.rendering) this.path.quadraticCurveTo(a, b, x, y); }
    bezierCurveTo(a, b, c, d, x, y) { if (this.rendering) this.path.bezierCurveTo(a, b, c, d, x, y); }
    closePath() { if (this.rendering) this.path.closePath(); }
    rect(x, y, width, height) { if (this.rendering) this.path.rect(x, y, width, height); }
    arc(x, y, radius, start, end, ccw) { if (this.rendering) this.path.arc(x, y, radius, start, end, ccw); }
    arcTo(x, y, nextX, nextY, radius) { if (this.rendering) this.path.arcTo(x, y, nextX, nextY, radius); }
    ellipse(x, y, rx, ry, rotation, start, end, ccw) {
        if (this.rendering) this.path.ellipse(x, y, rx, ry, rotation, start, end, ccw);
    }
    translate(x, y) { this.matrix = this.matrix.translate(x, y); }
    scale(x, y) { this.matrix = this.matrix.scale(x, y); }
    rotate(angle) { this.matrix = this.matrix.rotateRadians(angle); }
    transform(a, b, c, d, e, f) { this.matrix = this.matrix.multiply(new DOMMatrix(a, b, c, d, e, f)); }
    setTransform(a, b, c, d, e, f) { this.matrix = arguments.length === 1 ? a : new DOMMatrix(a, b, c, d, e, f); }
    resetTransform() { this.matrix = new DOMMatrix(); }
    getTransform() {
        const { a, b, c, d, e, f } = this.matrix;
        return new DOMMatrix(a, b, c, d, e, f);
    }
    isVisible(left, top, right, bottom, padding = 1) {
        const { a, b, c, d, e, f } = this.matrix;
        const x = (left + right) / 2, y = (top + bottom) / 2;
        const px = a * x + c * y + e, py = b * x + d * y + f;
        const hw = (right - left) / 2, hh = (bottom - top) / 2;
        const rx = Math.abs(a) * hw + Math.abs(c) * hh + padding;
        const ry = Math.abs(b) * hw + Math.abs(d) * hh + padding;
        return px + rx >= 0 && px - rx <= innerWidth && py + ry >= 0 && py - ry <= innerHeight;
    }
    worldViewport(padding = 0) {
        const { a, b, c, d, e, f } = this.matrix.inverse();
        const hw = innerWidth / 2, hh = innerHeight / 2;
        const x = a * hw + c * hh + e, y = b * hw + d * hh + f;
        const rx = Math.abs(a) * (hw + padding) + Math.abs(c) * (hh + padding);
        const ry = Math.abs(b) * (hw + padding) + Math.abs(d) * (hh + padding);
        if (!Number.isFinite(x + y + rx + ry)) return null;
        return { left: x - rx, right: x + rx, top: y - ry, bottom: y + ry };
    }
    packBodyPolygons(bodies, view) {
        if (typeof __packBodyPolygons !== "function" || !bodies.length || this.path.length) return false;
        const path = this.path;
        const capacity = bodies.length * 48 + 6;
        if (path.commands.length < capacity) path.commands = new Float64Array(Math.max(capacity, path.commands.length * 2));
        const commands = path.commands;
        const used = view ? __packBodyPolygons(bodies, commands, view.left, view.top, view.right, view.bottom)
            : __packBodyPolygons(bodies, commands);
        if (used === undefined) return false;
        const metadata = commands.length - 6;
        path.length = used;
        path.hasPoint = used > 0;
        path.left = commands[metadata];
        path.top = commands[metadata + 1];
        path.right = commands[metadata + 2];
        path.bottom = commands[metadata + 3];
        path.x = path.firstX = commands[metadata + 4];
        path.y = path.firstY = commands[metadata + 5];
        return true;
    }
    fill(path, rule) {
        this.paint(0, path instanceof Path2D ? path : this.path, typeof path === "string" ? path : rule);
    }
    stroke(path = this.path) { this.paint(1, path); }
    fillStroke() { this.paint(14, this.path); }
    strokePadding() {
        const { a, b, c, d } = this.matrix;
        return this.lineWidth * (Math.abs(a) + Math.abs(b) + Math.abs(c) + Math.abs(d)) *
            (this.lineJoin === "miter" ? Math.max(1, this.miterLimit) : 1) + 1;
    }
    clip(path, rule) {
        if (!this.rendering) return;
        const saved = this.stack[this.stackDepth - 1];
        if (saved && !saved.nativeClip) {
            __drawing(2);
            saved.nativeClip = true;
        }
        this.paint(5, path instanceof Path2D ? path : this.path, typeof path === "string" ? path : rule);
    }
    paint(operation, path, rule = "nonzero") {
        if (!this.rendering || !path?.length) return;
        const stroke = operation === 1 || operation === 14;
        if (operation !== 5) {
            const padding = stroke ? Math.max(1, this.strokePadding()) : 1;
            if (!this.isVisible(path.left, path.top, path.right, path.bottom, padding)) return;
        }
        const operator = this.globalCompositeOperation === "destination-out" ? 2 : 0;
        const winding = rule === "evenodd" ? 1 : 0;
        const packed = path.retained ?? path.commands;
        const matrix = this.matrix.nativeValues();
        if (operation === 5) { __drawing(5, packed, matrix, 0, 1, winding, path.length); return; }
        if (stroke) {
            const join = this.lineJoin === "round" ? 1 : this.lineJoin === "bevel" ? 2 : 0;
            const cap = this.lineCap === "round" ? 1 : this.lineCap === "square" ? 2 : 0;
            const fill = operation === 14 ? nativePaint(this.fillStyle) : undefined;
            __drawing(operation, packed, matrix, nativePaint(this.strokeStyle), this.globalAlpha,
                operator | (join << 2) | (cap << 4), this.lineWidth, this.miterLimit,
                this.dashes, this.lineDashOffset, path.length, fill);
        } else __drawing(operation, packed, matrix, nativePaint(this.fillStyle), this.globalAlpha, operator | winding, path.length);
    }
    fillRect(x, y, width, height) {
        if (this.rendering) this.paintRect(x, y, width, height, this.fillStyle);
    }
    strokeRect(x, y, width, height) {
        if (!this.rendering) return;
        const path = new Path2D();
        path.rect(x, y, width, height);
        this.paint(1, path);
    }
    clearRect(x, y, width, height) {
        if (!this.rendering) return;
        const background = document.body.style.backgroundColor || "#fff";
        if (x === 0 && y === 0 && width === innerWidth && height === innerHeight) {
            __drawing(6, nativePaint(background));
            return;
        }
        this.paintRect(x, y, width, height, background);
    }
    paintRect(x, y, width, height, color) {
        if (!width || !height) return;
        const right = x + width, bottom = y + height;
        if (!this.isVisible(Math.min(x, right), Math.min(y, bottom), Math.max(x, right), Math.max(y, bottom))) return;
        __drawing(10, x, y, width, height, this.matrix.nativeValues(), nativePaint(color), this.globalAlpha,
            this.globalCompositeOperation === "destination-out" ? 2 : 0);
    }
    setLineDash(values) { this.dashes = values.length % 2 ? [...values, ...values] : [...values]; }
    getLineDash() { return this.dashes.slice(); }
    createLinearGradient(...points) { return new CanvasGradient(0, points); }
    createRadialGradient(...points) { return new CanvasGradient(1, points); }
    fillText(text, x, y) { this.drawText(7, text, x, y, this.fillStyle); }
    strokeText(text, x, y) { this.drawText(8, text, x, y, this.strokeStyle); }
    drawText(operation, text, x, y, style) {
        if (this.rendering) __drawing(operation, String(text), x, y, this.fontSize(), this.textAlign,
            this.textBaseline, this.matrix.nativeValues(), nativePaint(style), this.globalAlpha, this.lineWidth);
    }
    fontSize() { return Number(this.font.match(/([\d.]+)px/)?.[1] || 10); }
    measureText(text) {
        const size = this.fontSize();
        return { width: __drawing(9, String(text), size) || String(text).length * size * 0.5,
            actualBoundingBoxAscent: size * 0.8, actualBoundingBoxDescent: size * 0.2 };
    }
    drawImage() {}
}

const paintCache = new Map();
function nativePaint(style) {
    if (style instanceof CanvasGradient) {
        if (style.native) return style.native;
        if (style.used) return (style.native = __drawing(13, style)) || style;
        style.used = true;
        return style;
    }
    if (typeof style !== "string") return style;
    const cached = paintCache.get(style);
    if (cached !== undefined) return cached;
    const packed = __drawing(11, style);
    if (paintCache.size >= 512) paintCache.clear();
    paintCache.set(style, packed);
    return packed;
}
