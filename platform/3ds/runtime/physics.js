function installNativePhysics() {
    // These kernels implement the bundled n-gon Matter.js revision. Other
    // editions can use their original algorithms and update signatures.
    if (typeof __integrateMatterBody !== "function" || Matter.version !== "0.18.0-alpha+0eeceb5") return;

    const overlapAxes = Matter.Collision._overlapAxes;
    Matter.Collision._overlapAxes = (result, verticesA, verticesB, axes) => {
        if (!__overlapMatterAxes(result, verticesA, verticesB, axes)) overlapAxes(result, verticesA, verticesB, axes);
    };
    const originalContains = Matter.Vertices.contains;
    Matter.Vertices.contains = (vertices, point) => __containsMatterPoint(vertices, point) ?? originalContains(vertices, point);
    const originalSupports = Matter.Collision._findSupports;
    const supports = [null, null];
    Matter.Collision._findSupports = (a, b, normal, direction) => {
        if (!__findMatterSupports(a, b, normal, direction, supports)) {
            const fallback = originalSupports(a, b, normal, direction);
            supports[0] = fallback[0];
            supports[1] = fallback[1];
        }
        return supports;
    };
    Matter.Bounds.update = __updateMatterBounds;
    installNativeSolvers();
    installNativeQueries();
    const originalPairUpdate = Matter.Pair.update;
    const originalPairCreate = Matter.Pair.create;
    const originalPairSetActive = Matter.Pair.setActive;
    const originalPairsUpdate = Matter.Pairs.update;
    const originalContactCreate = Matter.Contact.create;
    Matter.Pair.update = (pair, collision, time) => {
        if (Matter.Contact.create !== originalContactCreate ||
            !__updateMatterPair(pair, collision, time, originalContactCreate)) originalPairUpdate(pair, collision, time);
    };
    const nativePairUpdate = Matter.Pair.update;
    Matter.Pairs.update = (pairs, collisions, time) => {
        if (Matter.Pair.update === nativePairUpdate && Matter.Pair.create === originalPairCreate &&
            Matter.Pair.setActive === originalPairSetActive && Matter.Contact.create === originalContactCreate) {
            return __updateMatterPairs(pairs, collisions, time, originalPairCreate, originalPairUpdate, originalContactCreate);
        }
        return originalPairsUpdate(pairs, collisions, time);
    };
    const constraint = Matter.Constraint;
    const wakeBody = body => Matter.Sleeping.set(body, false);
    constraint.preSolveAll = bodies => __warmMatterConstraints(bodies);
    constraint.postSolveAll = bodies => __warmMatterConstraints(bodies, constraint._warming, wakeBody);
    const originalJoint = constraint.solve;
    constraint.solve = (joint, timeScale) => {
        if (!__solveMatterJoint(joint, timeScale, constraint._minLength, constraint._torqueDampen)) originalJoint(joint, timeScale);
    };
    const originalDetector = Matter.Detector.collisions;
    const collision = Matter.Collision;
    const bundledCollision = collision.collides;
    const bundledCreate = collision.create;
    const bundledPairId = Matter.Pair.id;
    const nativeOverlap = collision._overlapAxes;
    const nativeSupports = collision._findSupports;
    const nativeContains = Matter.Vertices.contains;
    const bundledFilter = Matter.Detector.canCollide;
    const bundledBoundsOverlap = Matter.Bounds.overlaps;

    Matter.Detector.collisions = detector => {
        const filtered = Matter.Detector.canCollide === bundledFilter;
        // The bundled detector never moves vertices while testing this list.
        const immutable = filtered && collision.collides === bundledCollision && collision.create === bundledCreate &&
            Matter.Pair.id === bundledPairId && collision._overlapAxes === nativeOverlap &&
            collision._findSupports === nativeSupports && Matter.Vertices.contains === nativeContains &&
            Matter.Bounds.overlaps === bundledBoundsOverlap;
        if (immutable) {
            __cacheMatterPolygons(true);
            try {
                return __detectMatterPairs(detector.bodies, true, detector.pairs,
                    bundledPairId, bundledCreate, bundledCollision, resolveParts) ?? originalDetector(detector);
            } finally {
                __cacheMatterPolygons(false);
            }
        }
        const candidates = __detectMatterPairs(detector.bodies, filtered);
        if (!candidates) return originalDetector(detector);
        return resolveMatterCandidates(detector, candidates, filtered);
    };

    function resolveMatterCandidates(detector, candidates, filtered) {
        const collisions = [];
        for (let i = 0; i < candidates.length; i += 2) {
            const a = candidates[i], b = candidates[i + 1];
            if (!filtered && !Matter.Detector.canCollide(a.collisionFilter, b.collisionFilter)) continue;
            resolveParts(a, b, detector.pairs, collisions);
        }
        return collisions;
    }

    function resolveParts(a, b, pairs, collisions) {
        const partsA = a.parts, partsB = b.parts;
        if (partsA.length === 1 && partsB.length === 1) {
            const hit = collision.collides(a, b, pairs);
            if (hit) collisions.push(hit);
            return;
        }
        for (let j = partsA.length > 1 ? 1 : 0; j < partsA.length; ++j) {
            for (let k = partsB.length > 1 ? 1 : 0; k < partsB.length; ++k) {
                if (!Matter.Bounds.overlaps(partsA[j].bounds, partsB[k].bounds)) continue;
                const hit = collision.collides(partsA[j], partsB[k], pairs);
                if (hit) collisions.push(hit);
            }
        }
    }

    const originalBodiesUpdate = Matter.Engine._bodiesUpdate;
    Matter.Engine._bodiesClearForces = __clearMatterForces;
    Matter.Body.update = __integrateMatterBody;
    Matter.Engine._bodiesUpdate = function(bodies, delta, timeScale, correction, bounds) {
        if (Matter.Body.update === __integrateMatterBody) __integrateMatterBodies(bodies, delta, timeScale, correction);
        else originalBodiesUpdate(bodies, delta, timeScale, correction, bounds);
    };
}

function installNativeQueries() {
    const { Query, Common } = Matter;
    if (typeof __traceMatterVertices === "function" && typeof vertexCollision === "function") {
        const originalVertexCollision = vertexCollision;
        vertexCollision = (start, end, domains, minDistance2 = 0) =>
            __traceMatterVertices(start, end, domains, minDistance2) ?? originalVertexCollision(start, end, domains, minDistance2);
    }
    const ray = Query.ray;
    const rayAny = Query.rayAny;
    const rectangle = Matter.Bodies.rectangle;
    const collides = Matter.Collision.collides;
    const overlapAxes = Matter.Collision._overlapAxes;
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
            if (Matter.Bodies.rectangle === rectangle && Matter.Collision.collides === collides &&
                Matter.Collision._overlapAxes === overlapAxes) {
                const hit = __anyMatterRay(bodies, start, end, width || 1e-100);
                if (hit !== undefined) {
                    consumeRayBody();
                    return hit;
                }
            }
            return rayAny(bodies, start, end, width);
        };
    }
}

function installNativeSolvers() {
    const { Engine, Resolver } = Matter;
    const update = Engine.update;
    Resolver.preSolvePosition = __countMatterPositionContacts;
    Resolver.postSolvePosition = bodies => __finishMatterPositions(bodies, Resolver._positionWarming);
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
    const originalWarmVelocity = Resolver.preSolveVelocity;
    batch("solveVelocity", "velocityIterations", "velocity", (pairs, timeScale, iterations) => {
        const warmedInBatch = active.warmVelocity === true;
        active.warmVelocity = false;
        const usedNative = __solveMatterVelocity(pairs, timeScale, iterations, Resolver._restingThresh,
            Resolver._restingThreshTangent, Resolver._frictionNormalMultiplier, warmedInBatch);
        if (warmedInBatch && !usedNative) originalWarmVelocity(pairs);
        return usedNative;
    });
    const batchedVelocity = Resolver.solveVelocity;
    Resolver.preSolveVelocity = pairs => {
        const iterations = active?.engine.velocityIterations;
        if (Resolver.solveVelocity === batchedVelocity && pairs === active?.engine.pairs.list &&
            Number.isInteger(iterations) && iterations > 0) {
            // The native solver already reads these contacts and body positions.
            active.warmVelocity = true;
        } else {
            originalWarmVelocity(pairs);
        }
    };
}
