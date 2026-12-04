class DOMPoint {
    constructor(x = 0, y = 0) { this.x = x; this.y = y; }
    matrixTransform(matrix) { return matrix.transformPoint(this); }
}

class DOMMatrix {
    constructor(values = [1, 0, 0, 1, 0, 0]) {
        [this.a, this.b, this.c, this.d, this.e, this.f] = values;
    }
    get values() { return [this.a, this.b, this.c, this.d, this.e, this.f]; }
    multiply(other) {
        const { a, b, c, d, e, f } = this;
        return new DOMMatrix([
            a * other.a + c * other.b, b * other.a + d * other.b,
            a * other.c + c * other.d, b * other.c + d * other.d,
            a * other.e + c * other.f + e, b * other.e + d * other.f + f,
        ]);
    }
    translate(x, y) { return this.multiply(new DOMMatrix([1, 0, 0, 1, x, y])); }
    scale(x, y = x) { return this.multiply(new DOMMatrix([x, 0, 0, y, 0, 0])); }
    rotate(degrees) {
        const angle = degrees * Math.PI / 180;
        const c = Math.cos(angle), s = Math.sin(angle);
        return this.multiply(new DOMMatrix([c, s, -s, c, 0, 0]));
    }
    inverse() {
        const { a, b, c, d, e, f } = this;
        const det = a * d - b * c;
        return new DOMMatrix([d / det, -b / det, -c / det, a / det, (c * f - d * e) / det, (b * e - a * f) / det]);
    }
    transformPoint(point) {
        return new DOMPoint(this.a * point.x + this.c * point.y + this.e, this.b * point.x + this.d * point.y + this.f);
    }
}

// Path coordinates are passed to the renderer as packed doubles to keep the
// JavaScript-to-native cost independent of individual vertices.
class Path2D {
    constructor(path) {
        this.commands = [];
        this.reset();
        if (path instanceof Path2D) this.addPath(path);
    }
    reset() {
        this.commands.length = 0;
        this.hasPoint = false;
        this.current = this.first = null;
        this.left = this.top = Infinity;
        this.right = this.bottom = -Infinity;
        this.packed = this.retained = null;
    }
    record(op, ...coords) {
        this.packed = this.retained = null;
        this.commands.push(op, ...coords);
        for (let i = 0; i < coords.length; i += 2) {
            const x = coords[i], y = coords[i + 1];
            if (x < this.left) this.left = x;
            if (x > this.right) this.right = x;
            if (y < this.top) this.top = y;
            if (y > this.bottom) this.bottom = y;
        }
    }
    buffer() { return this.packed ??= new Float64Array(this.commands); }
    moveTo(x, y) { this.record(0, x, y); this.hasPoint = true; this.current = this.first = [x, y]; }
    lineTo(x, y) {
        if (this.hasPoint) this.record(1, x, y);
        else this.moveTo(x, y);
        this.current = [x, y];
    }
    quadraticCurveTo(a, b, x, y) {
        if (!this.hasPoint) this.moveTo(a, b);
        this.record(2, a, b, x, y);
        this.current = [x, y];
    }
    bezierCurveTo(a, b, c, d, x, y) {
        if (!this.hasPoint) this.moveTo(a, b);
        this.record(3, a, b, c, d, x, y);
        this.current = [x, y];
    }
    closePath() {
        if (this.hasPoint) this.record(4);
        this.current = this.first;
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
        if (!this.current) { this.moveTo(x, y); return; }
        let [ax, ay] = [this.current[0] - x, this.current[1] - y];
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
        const copy = path === this ? path.commands.slice() : path.commands;
        const lengths = [2, 2, 4, 6, 0];
        for (let i = 0; i < copy.length;) {
            const code = copy[i++];
            const command = [code];
            for (let j = 0; j < lengths[code]; j += 2) {
                const p = matrix.transformPoint(new DOMPoint(copy[i++], copy[i++]));
                command.push(p.x, p.y);
            }
            this.record(...command);
        }
        this.hasPoint ||= path.hasPoint;
        if (path.current) {
            const current = matrix.transformPoint(new DOMPoint(...path.current));
            this.current = [current.x, current.y];
        }
        if (path.first) {
            const first = matrix.transformPoint(new DOMPoint(...path.first));
            this.first = [first.x, first.y];
        }
    }
}

class CanvasGradient {
    constructor(type, points) { this.type = type; this.points = points; this.stops = []; }
    addColorStop(offset, color) {
        this.stops.push([offset, color]);
        this.stops.sort((a, b) => a[0] - b[0]);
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
        this.matrix = new DOMMatrix();
        this.dashes = [];
        this.path = new Path2D();
        if (this.visible) __drawing(4);
    }
    save() {
        const state = { matrix: this.matrix, dashes: this.dashes, nativeClip: false };
        for (const key of canvasStateKeys) state[key] = this[key];
        this.stack.push(state);
    }
    restore() {
        if (!this.stack.length) return;
        const state = this.stack.pop();
        if (state.nativeClip) __drawing(3);
        Object.assign(this, state);
    }
    beginPath() { this.path.reset(); }
    moveTo(x, y) { if (this.rendering) this.path.moveTo(x, y); }
    lineTo(x, y) { if (this.rendering) this.path.lineTo(x, y); }
    quadraticCurveTo(...args) { if (this.rendering) this.path.quadraticCurveTo(...args); }
    bezierCurveTo(...args) { if (this.rendering) this.path.bezierCurveTo(...args); }
    closePath() { if (this.rendering) this.path.closePath(); }
    rect(...args) { if (this.rendering) this.path.rect(...args); }
    arc(...args) { if (this.rendering) this.path.arc(...args); }
    arcTo(...args) { if (this.rendering) this.path.arcTo(...args); }
    ellipse(...args) { if (this.rendering) this.path.ellipse(...args); }
    translate(x, y) { this.matrix = this.matrix.translate(x, y); }
    scale(x, y) { this.matrix = this.matrix.scale(x, y); }
    rotate(angle) { this.matrix = this.matrix.rotate(angle * 180 / Math.PI); }
    transform(...values) { this.matrix = this.matrix.multiply(new DOMMatrix(values)); }
    setTransform(...values) { this.matrix = values.length === 1 ? values[0] : new DOMMatrix(values); }
    resetTransform() { this.matrix = new DOMMatrix(); }
    getTransform() { return new DOMMatrix(this.matrix.values); }
    isVisible(left, top, right, bottom, padding = 1) {
        const { a, b, c, d, e, f } = this.matrix;
        const x = (left + right) / 2, y = (top + bottom) / 2;
        const px = a * x + c * y + e, py = b * x + d * y + f;
        const hw = (right - left) / 2, hh = (bottom - top) / 2;
        const rx = Math.abs(a) * hw + Math.abs(c) * hh + padding;
        const ry = Math.abs(b) * hw + Math.abs(d) * hh + padding;
        return px + rx >= 0 && px - rx <= innerWidth && py + ry >= 0 && py - ry <= innerHeight;
    }
    worldViewport() {
        const { a, b, c, d, e, f } = this.matrix.inverse();
        const hw = innerWidth / 2, hh = innerHeight / 2;
        const x = a * hw + c * hh + e, y = b * hw + d * hh + f;
        const rx = Math.abs(a) * hw + Math.abs(c) * hh;
        const ry = Math.abs(b) * hw + Math.abs(d) * hh;
        if (!Number.isFinite(x + y + rx + ry)) return null;
        return { left: x - rx, right: x + rx, top: y - ry, bottom: y + ry };
    }
    fill(path, rule) {
        this.paint(0, path instanceof Path2D ? path : this.path, typeof path === "string" ? path : rule);
    }
    stroke(path = this.path) { this.paint(1, path); }
    clip(path, rule) {
        if (!this.rendering) return;
        const saved = this.stack[this.stack.length - 1];
        if (saved && !saved.nativeClip) {
            __drawing(2);
            saved.nativeClip = true;
        }
        this.paint(5, path instanceof Path2D ? path : this.path, typeof path === "string" ? path : rule);
    }
    paint(operation, path, rule = "nonzero", style = operation === 1 ? this.strokeStyle : this.fillStyle) {
        if (!this.rendering || !path?.commands.length) return;
        if (operation !== 5) {
            const { a, b, c, d } = this.matrix;
            const padding = operation === 1
                ? this.lineWidth * (Math.abs(a) + Math.abs(b) + Math.abs(c) + Math.abs(d)) *
                    (this.lineJoin === "miter" ? Math.max(1, this.miterLimit) : 1) + 1
                : 1;
            if (!this.isVisible(path.left, path.top, path.right, path.bottom, padding)) return;
        }
        const operator = this.globalCompositeOperation === "destination-out" ? 2 : 0;
        const winding = rule === "evenodd" ? 1 : 0;
        const packed = path.retained ?? path.buffer();
        const fill = nativePaint(style);
        const matrix = this.matrix.values;
        if (operation === 1) {
            const join = this.lineJoin === "round" ? 1 : this.lineJoin === "bevel" ? 2 : 0;
            const cap = this.lineCap === "round" ? 1 : this.lineCap === "square" ? 2 : 0;
            __drawing(1, packed, matrix, fill, this.globalAlpha, operator | (join << 2) | (cap << 4),
                this.lineWidth, this.miterLimit, this.dashes, this.lineDashOffset);
        } else __drawing(operation, packed, matrix, fill, this.globalAlpha, operator | winding);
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
        __drawing(10, x, y, width, height, this.matrix.values, nativePaint(color), this.globalAlpha,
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
            this.textBaseline, this.matrix.values, nativePaint(style), this.globalAlpha, this.lineWidth);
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
    if (typeof style !== "string") return style;
    const cached = paintCache.get(style);
    if (cached !== undefined) return cached;
    const packed = __drawing(11, style);
    if (paintCache.size >= 512) paintCache.clear();
    paintCache.set(style, packed);
    return packed;
}
