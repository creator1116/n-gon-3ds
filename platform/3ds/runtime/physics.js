function installNativePhysics() {
    // These kernels implement the bundled n-gon Matter.js revision. Other
    // editions can use their original algorithms and update signatures.
    if (typeof __moveMatterShape !== "function" || Matter.version !== "0.18.0-alpha+0eeceb5") return;

    const overlapAxes = Matter.Collision._overlapAxes;
    Matter.Collision._overlapAxes = (result, verticesA, verticesB, axes) => {
        if (!__overlapMatterAxes(result, verticesA, verticesB, axes)) overlapAxes(result, verticesA, verticesB, axes);
    };
    Matter.Bounds.update = __updateMatterBounds;
    installNativeSolvers();
    installNativeQueries();
    const originalDetector = Matter.Detector.collisions;
    const bundledCollision = Matter.Collision.collides;
    Matter.Detector.collisions = detector => {
        const candidates = __detectMatterPairs(detector.bodies);
        if (!candidates) return originalDetector(detector);
        // The bundled detector never moves vertices while testing this list.
        const immutable = Matter.Collision.collides === bundledCollision;
        if (immutable) __cacheMatterPolygons(true);
        try { return resolveMatterCandidates(detector, candidates); }
        finally { if (immutable) __cacheMatterPolygons(false); }
    };

    function resolveMatterCandidates(detector, candidates) {
        const collisions = [];
        for (let i = 0; i < candidates.length; i += 2) {
            const a = candidates[i], b = candidates[i + 1];
            if (!Matter.Detector.canCollide(a.collisionFilter, b.collisionFilter)) continue;
            const partsA = a.parts, partsB = b.parts;
            if (partsA.length === 1 && partsB.length === 1) {
                const collision = Matter.Collision.collides(a, b, detector.pairs);
                if (collision) collisions.push(collision);
                continue;
            }
            for (let j = partsA.length > 1 ? 1 : 0; j < partsA.length; ++j) {
                for (let k = partsB.length > 1 ? 1 : 0; k < partsB.length; ++k) {
                    if (!Matter.Bounds.overlaps(partsA[j].bounds, partsB[k].bounds)) continue;
                    const collision = Matter.Collision.collides(partsA[j], partsB[k], detector.pairs);
                    if (collision) collisions.push(collision);
                }
            }
        }
        return collisions;
    }

    Matter.Body.update = function(body, delta, timeScale, correction) {
        const timeSquared = Math.pow(delta * timeScale * body.timeScale, 2);
        const air = 1 - body.frictionAir * timeScale * body.timeScale;
        const { position, positionPrev, velocity, force, parts } = body;
        const vx = (position.x - positionPrev.x) * air * correction + force.x / body.mass * timeSquared;
        const vy = (position.y - positionPrev.y) * air * correction + force.y / body.mass * timeSquared;
        velocity.x = vx;
        velocity.y = vy;
        positionPrev.x = position.x;
        positionPrev.y = position.y;
        position.x += vx;
        position.y += vy;
        const spin = (body.angle - body.anglePrev) * air * correction + body.torque / body.inertia * timeSquared;
        body.angularVelocity = spin;
        body.anglePrev = body.angle;
        body.angle += spin;
        body.speed = Math.sqrt(vx * vx + vy * vy);
        body.angularSpeed = Math.abs(spin);
        const turn = spin !== 0;
        const cosine = turn ? Math.cos(spin) : 1;
        const sine = turn ? Math.sin(spin) : 0;
        const x = position.x, y = position.y;
        for (let i = 0; i < parts.length; ++i) {
            const part = parts[i];
            __moveMatterShape(part.vertices, part.axes, part.bounds, vx, vy, x, y, cosine, sine, turn);
            if (i > 0) {
                const center = part.position;
                center.x += vx;
                center.y += vy;
                if (turn) {
                    const dx = center.x - x, dy = center.y - y;
                    center.x = x + (dx * cosine - dy * sine);
                    center.y = y + (dx * sine + dy * cosine);
                }
            }
        }
    };
}

function installNativeQueries() {
    const { Query, Common } = Matter;
    const ray = Query.ray;
    const rayAny = Query.rayAny;
    Query.region = __queryMatterRegion;

    function couldHit(bodies, start, end, width) {
        if (start.x === end.x && start.y === end.y) return true;
        const radius = Math.abs(width || 1e-100) / 2;
        const magnitude = Math.max(1, Math.abs(start.x), Math.abs(start.y), Math.abs(end.x), Math.abs(end.y), radius);
        if (!Number.isFinite(magnitude)) return true;
        // Outward slack accounts for the original rectangle's rotated corners.
        const padding = radius + magnitude * 1e-12;
        return __anyMatterBounds(bodies, Math.min(start.x, end.x) - padding, Math.min(start.y, end.y) - padding,
            Math.max(start.x, end.x) + padding, Math.max(start.y, end.y) + padding);
    }

    function consumeRayBody() {
        // An unused ray rectangle would still claim an ID and a paint color.
        Common.nextId();
        Common.random();
    }

    Query.ray = function(bodies, start, end, width) {
        if (couldHit(bodies, start, end, width)) return ray(bodies, start, end, width);
        consumeRayBody();
        return [];
    };
    if (rayAny) {
        Query.rayAny = function(bodies, start, end, width) {
            if (couldHit(bodies, start, end, width)) return rayAny(bodies, start, end, width);
            consumeRayBody();
            return false;
        };
    }
}

function installNativeSolvers() {
    const { Engine, Resolver } = Matter;
    const update = Engine.update;
    let active;

    Engine.update = function(engine, delta, correction) {
        const previous = active;
        active = { engine, position: false, velocity: false };
        try { return update(engine, delta, correction); }
        finally { active = previous; }
    };

    function batch(name, iterationKey, phase, solve) {
        const original = Resolver[name];
        Resolver[name] = function(pairs, timeScale) {
            const iterations = active?.engine[iterationKey];
            // Snapshot the constraints once and preserve each ordered pass.
            if (pairs === active?.engine.pairs.list && Number.isInteger(iterations) && iterations > 0) {
                if (active[phase]) return;
                active[phase] = solve(pairs, timeScale, iterations);
                if (active[phase]) return;
            }
            original(pairs, timeScale);
        };
    }
    batch("solvePosition", "positionIterations", "position", (pairs, timeScale, iterations) =>
        __solveMatterPosition(pairs, timeScale, iterations, Resolver._positionDampen));
    batch("solveVelocity", "velocityIterations", "velocity", (pairs, timeScale, iterations) =>
        __solveMatterVelocity(pairs, timeScale, iterations, Resolver._restingThresh,
            Resolver._restingThreshTangent, Resolver._frictionNormalMultiplier));
}
