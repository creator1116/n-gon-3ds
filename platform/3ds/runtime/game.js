const buttons = {
    a: 1, b: 2, x: 4, y: 8, start: 16, select: 32, l: 64, r: 128,
    zl: 256, zr: 512, up: 1024, down: 2048, left: 4096, right: 8192,
};
let aimX = 1;
let aimY = 0;
const defaultAimRange = 64;
const minWormholeAim = 12;
const maxWormholeAim = 180;
let analogWormholeAim = defaultAimRange;
let manualWormholeAim;
let lastHud = "";
let nextSave = 0;
let menuStarted = false;
const simulationStep = 1000 / 60;
const maxStepsPerVBlank = 3;
const transientStallLimit = 150;
const renderEvery = 2;
let stepTime;
let ticksSinceDraw = renderEvery;
let nextHud = 0;
let hudMode = "";
let terrainSource;
let terrainPath;
let terrainBounds;
let timingStart;
let timingSteps = 0;
let timingFrames = 0;
let timingLabel = "60 TPS / 30 FPS target";
const rasterIncreaseThreshold = [14.5, 17.5, 21.5, 27];
const rasterDecreaseThreshold = [0, 11.5, 12, 16, 21];
const graphicsProfiles = {
    Balanced: [0, 1, 1, 2, 2],
    Sharp: [0, 0, 0, 0, 0],
    Speed: [1, 2, 3, 4, 4],
};
const graphicsModes = Object.keys(graphicsProfiles);
let graphicsMode = graphicsModes[0];
let rasterTier = 0;
let requestedRaster = 0;
let averageFrameWork = 0;
let rasterChangeSince;

function bootGame(html) {
    loadDocument(html);
    for (const script of document.querySelectorAll("script[src]")) __loadScript(script.src);
    const savedGraphics = localStorage.getItem("3ds-graphics-mode");
    if (graphicsModes.includes(savedGraphics)) graphicsMode = savedGraphics;
    installNativePhysics();
    if (typeof __applyMatterGravity === "function") {
        simulation.gravity = () => __applyMatterGravity(m.isTimeDilated ? null : powerUp, m.isTimeDilated ? null : body,
            player, simulation.g);
    }
    // The interactive web title uses SVG layout. The lower screen presents the
    // same start, tutorial and continue actions through native buttons.
    titlePage.stop();
    levelPoolMenu.thumbnail = () => "";
    localSettings.isAutoFullscreen = false;
    simulation.fpsCapDefault = 60;
    simulation.fpsCap = simulation.fpsCapDefault;
    simulation.fpsInterval = 1000 / simulation.fpsCap;
    simulation.draw.drawMapPathDefault = drawVisibleTerrain;
    simulation.draw.bodyDefault = drawVisibleBlocks;
    mobs.drawDefault = drawVisibleMobs;
    simulation.clearTimeouts = () => timers.clear();
    // The software renderer has no browser GPU shaders to warm up.
    simulation.warmShaders = () => {};
    const drawLeg = m.skin.defaultDrawLegs;
    m.skin.defaultDrawLegs = function(stroke) {
        if (ctx.rendering) drawLeg.call(this, stroke);
        else m.flipLegs = m.angle > -Math.PI / 2 && m.angle < Math.PI / 2 ? 1 : -1;
    };
    __drawing(6, "#f3f3f3");
    __drawing(7, "n-gon", 200, 120, 46, "center", "middle", [1, 0, 0, 1, 0, 0], "#222", 1, 1);
    menuStarted = true;
}

function cycleGraphicsMode() {
    graphicsMode = graphicsModes[(graphicsModes.indexOf(graphicsMode) + 1) % graphicsModes.length];
    localStorage.setItem("3ds-graphics-mode", graphicsMode);
}

function addPolygon(path, vertices) {
    path.moveTo(vertices[0].x, vertices[0].y);
    for (let i = 1; i < vertices.length; ++i) path.lineTo(vertices[i].x, vertices[i].y);
    path.closePath();
}

function drawVisibleTerrain() {
    if (!ctx.rendering) return;
    const view = ctx.worldViewport();
    if (!view) return;
    const source = simulation.draw.mapPath;
    if (!source) return;
    if (source !== terrainSource || view.left < terrainBounds.left || view.right > terrainBounds.right ||
        view.top < terrainBounds.top || view.bottom > terrainBounds.bottom) {
        const marginX = (view.right - view.left) / 4;
        const marginY = (view.bottom - view.top) / 4;
        terrainBounds = { left: view.left - marginX, right: view.right + marginX,
            top: view.top - marginY, bottom: view.bottom + marginY };
        terrainPath = new Path2D();
        for (const wall of map) {
            const { min, max } = wall.bounds;
            if (wall.isRay || max.x < terrainBounds.left || min.x > terrainBounds.right ||
                max.y < terrainBounds.top || min.y > terrainBounds.bottom) continue;
            addPolygon(terrainPath, wall.vertices);
        }
        if (terrainPath.length) terrainPath.retained = __drawing(12, terrainPath.buffer()) || null;
        terrainSource = source;
    }
    ctx.fillStyle = color.map;
    ctx.fill(terrainPath);
}

function drawVisibleBlocks() {
    if (!ctx.rendering) return;
    ctx.beginPath();
    if (body.length && !ctx.packBodyPolygons(body, ctx.worldViewport(2))) {
        for (const block of body) {
            const { min, max } = block.bounds;
            if (ctx.isVisible(min.x, min.y, max.x, max.y, 2)) addPolygon(ctx, block.vertices);
        }
    }
    ctx.fillStyle = color.block;
    ctx.fill();
}

function drawVisibleMobs() {
    if (!ctx.rendering) return;
    ctx.lineWidth = 2;
    const batchOpaque = rasterTier > 0 && ctx.globalAlpha === 1 && ctx.globalCompositeOperation === "source-over";
    let pendingFill;
    for (let i = mob.length - 1; i >= 0; --i) {
        const enemy = mob[i];
        const { min, max } = enemy.bounds;
        if (!ctx.isVisible(min.x, min.y, max.x, max.y, 3)) continue;
        // Combine adjacent opaque, unoutlined shapes of the same color. The
        // order of different colors and every state-bearing outline is kept.
        const fill = batchOpaque && (enemy.stroke === "transparent" || (enemy.stroke === "#000" && !enemy.isBoss))
            ? nativePaint(enemy.fill) : undefined;
        const canBatch = typeof fill === "number" && (fill & 255) === 255;
        if (pendingFill !== undefined && (!canBatch || fill !== pendingFill)) {
            ctx.fill();
            pendingFill = undefined;
        }
        if (canBatch) {
            if (pendingFill === undefined) ctx.beginPath();
            addPolygon(ctx, enemy.vertices);
            ctx.fillStyle = enemy.fill;
            pendingFill = fill;
            continue;
        }
        ctx.beginPath();
        addPolygon(ctx, enemy.vertices);
        ctx.fillStyle = enemy.fill;
        ctx.fill();
        if (enemy.stroke !== "transparent") {
            ctx.strokeStyle = enemy.stroke;
            ctx.stroke();
        }
    }
    if (pendingFill !== undefined) ctx.fill();
}

function updateInput(held, pressed, moveX, moveY, stickX, stickY, touchY) {
    const down = name => (held & buttons[name]) !== 0;
    const hit = name => (pressed & buttons[name]) !== 0;
    if (menuIsOpen()) {
        input.reset();
        if (pressed || touchY >= 0) updateMenuInput(activeMenu(), pressed, touchY);
        return;
    }

    if (hit("start")) {
        currentMenuKey = undefined;
        simulation.paused = true;
        input.reset();
        return;
    }
    input.left = down("left") || moveX < -25;
    input.right = down("right") || moveX > 25;
    input.down = down("b") || down("down") || moveY < -40;
    const jump = down("a") || down("up") || moveY > 50;
    if (jump && !input.up) input.upPressCycle = m.cycle;
    input.up = jump;
    input.fire = down("zr");
    input.field = down("zl");
    if (hit("r")) simulation.nextGun();
    if (hit("l")) simulation.previousGun();

    const wormhole = m.fieldMode === 9;
    const deadZone = 12;
    const stickLength = Math.hypot(stickX, stickY);
    if (stickLength > deadZone) {
        aimX = stickX / stickLength;
        aimY = -stickY / stickLength;
        if (wormhole) {
            const pressure = Math.min(1, (stickLength - deadZone) / (100 - deadZone));
            analogWormholeAim = minWormholeAim + pressure * (maxWormholeAim - minWormholeAim);
        }
    } else if (input.left !== input.right && !input.fire && !input.field && !(wormhole && m.hole.isReady)) {
        aimX = input.left ? -1 : 1;
        aimY = 0;
    }
    const viewScale = simulation.zoom / simulation.edgeZoomOutSmooth;
    const playerX = canvas.width2 + (m.pos.x + m.transX - canvas.width2) * viewScale;
    const playerY = canvas.height2 + (m.pos.y + m.transY - canvas.height2) * viewScale;
    let range = defaultAimRange;
    if (wormhole) {
        if (down("x") && down("y")) {
            manualWormholeAim = undefined;
        } else if (hit("x") || hit("y")) {
            const next = (manualWormholeAim ?? analogWormholeAim) + (hit("x") ? 12 : -12);
            manualWormholeAim = Math.max(minWormholeAim, Math.min(maxWormholeAim, next));
        }
        const margin = 6;
        const horizontal = aimX === 0 ? Infinity : ((aimX > 0 ? canvas.width - margin : margin) - playerX) / aimX;
        const vertical = aimY === 0 ? Infinity : ((aimY > 0 ? canvas.height - margin : margin) - playerY) / aimY;
        range = Math.max(2, Math.min(manualWormholeAim ?? analogWormholeAim, horizontal, vertical));
    }
    simulation.mouse.x = playerX + aimX * range;
    simulation.mouse.y = playerY + aimY * range;
}

function hudText() {
    const menu = activeMenu();
    if (menu) return menuHud(menu);

    const gun = b.guns[b.activeGun];
    const health = Math.max(0, Math.round(m.health * 100));
    const energy = Math.max(0, Math.round(m.energy * 100));
    const stage = level.levels[level.onLevel] || "";
    const log = gameplayLog().slice(simulation.isTraining ? -6 : -3);
    return [stage, `Health ${health}%   Energy ${energy}%`, gun ? gunLabel(gun) : "",
        wrapHud(`Field: ${m.fieldUpgrades[m.fieldMode]?.name || ""}   Research: ${powerUps.research.count}`)[0],
        timingLabel, "", ...log,
        ...(m.fieldMode === 9 ? ["X / Y   Longer / shorter wormhole"] : []),
        ...(simulation.isTraining ? ["START   Pause"] : ["A / B   Jump / crouch   ZR / ZL   Fire / field", "L / R   Change weapon   START   Pause"]),
        exitHint].join("\n");
}

function runSimulation(now) {
    stepTime ??= now - simulationStep;
    // Keep up to two extra ticks after a brief stall and let later frames
    // catch up. Large clock jumps still reset to one loop's worth of work.
    const backlogLimit = maxStepsPerVBlank + (now - stepTime <= transientStallLimit ? 2 : 0);
    stepTime = Math.max(stepTime, now - simulationStep * backlogLimit);
    const due = Math.min(maxStepsPerVBlank, Math.floor((now - stepTime + 0.05) / simulationStep));
    advanceTimers(now);
    if (!due) return;
    ticksSinceDraw += due;
    const draw = ticksSinceDraw >= renderEvery;
    // Recover one missed draw after a catch-up loop without accumulating
    // enough work to display a burst of old frames after a long stall.
    if (draw) ticksSinceDraw = Math.min(renderEvery, ticksSinceDraw - renderEvery);
    for (let i = 1; i <= due; ++i) {
        stepTime += simulationStep;
        ctx.rendering = draw && i === due;
        advanceFrame(stepTime, cycle);
    }
    ctx.rendering = true;
}

function updateRasterBudget(started, running) {
    if (!running) {
        averageFrameWork = 0;
        rasterChangeSince = undefined;
        if (rasterTier > 0) {
            rasterTier = 0;
            ctx.simplifyEffects = false;
        }
        return;
    }
    const work = __clock() - started;
    averageFrameWork += (Math.min(work, 50) - averageFrameWork) / 8;
    const increase = rasterTier < rasterIncreaseThreshold.length && averageFrameWork > rasterIncreaseThreshold[rasterTier];
    const decrease = rasterTier > 0 && averageFrameWork < rasterDecreaseThreshold[rasterTier];
    if (!increase && !decrease) {
        rasterChangeSince = undefined;
        return;
    }
    rasterChangeSince ??= started;
    const delay = decrease ? 1800 : rasterTier === 0 ? 150 : 300;
    if (started - rasterChangeSince >= delay) {
        rasterTier += increase ? 1 : -1;
        rasterChangeSince = undefined;
        ctx.simplifyEffects = rasterTier >= 3;
    }
}

function gameFrame(held, pressed, moveX, moveY, stickX, stickY, touchY = -1, presented = false) {
    const started = __clock();
    const wasTitle = simulation.onTitlePage;
    updateInput(held, pressed, moveX, moveY, stickX, stickY, touchY);
    const beforeCycle = simulation.cycle;
    runSimulation(started);
    if (wasTitle !== simulation.onTitlePage) resetMenus();
    if (!simulation.onTitlePage) menuStarted = false;
    if (simulation.onTitlePage && (wasTitle !== simulation.onTitlePage || !menuStarted)) {
        titlePage.stop();
        __drawing(6, "#f3f3f3");
        __drawing(7, "n-gon", 200, 120, 46, "center", "middle", [1, 0, 0, 1, 0, 0], "#222", 1, 1);
        menuStarted = true;
    }
    const mode = simulation.isChoosing ? "choose" : simulation.onTitlePage ? "title" : !m.alive ? "dead" : simulation.paused ? "paused" : "run";
    if (mode === "run") {
        timingStart ??= started;
        timingSteps += Math.max(0, simulation.cycle - beforeCycle);
        if (presented) ++timingFrames;
        const seconds = (started - timingStart) / 1000;
        if (seconds >= 2) {
            timingLabel = `${Math.round(timingSteps / seconds)} TPS / ${Math.round(timingFrames / seconds)} FPS`;
            timingStart = started;
            timingSteps = timingFrames = 0;
        }
    } else {
        timingStart = undefined;
        timingSteps = timingFrames = 0;
    }
    if (mode !== hudMode || pressed || touchY >= 0 || started >= nextHud) {
        const hud = hudText();
        if (lastHud !== hud) {
            __hud(hud);
            lastHud = hud;
        }
        hudMode = mode;
        nextHud = started + 200;
    }
    if (performance.now() >= nextSave) {
        flushSave(true);
        nextSave = performance.now() + 2000;
    }
    updateRasterBudget(started, mode === "run");
    const nextRaster = mode === "run" ? graphicsProfiles[graphicsMode][rasterTier] : 0;
    if (nextRaster !== requestedRaster) {
        requestedRaster = nextRaster;
        __drawing(14, requestedRaster);
    }
}
