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

function bootGame(html) {
    loadDocument(html);
    for (const script of document.querySelectorAll("script[src]")) __loadScript(script.src);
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

function addPolygon(path, vertices) {
    path.moveTo(vertices[0].x, vertices[0].y);
    for (let i = 1; i < vertices.length; ++i) path.lineTo(vertices[i].x, vertices[i].y);
    path.lineTo(vertices[0].x, vertices[0].y);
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
    ctx.beginPath();
    const outline = !localSettings.isHideHUD;
    if (outline) {
        ctx.lineWidth = 2;
        ctx.strokeStyle = color.blockS;
    }
    ctx.fillStyle = color.block;
    if (!ctx.rendering) return;
    const padding = outline ? Math.max(1, ctx.strokePadding()) : 1;
    if (body.length && !ctx.packBodyPolygons(body, ctx.worldViewport(padding))) {
        for (const block of body) {
            const { min, max } = block.bounds;
            if (ctx.isVisible(min.x, min.y, max.x, max.y, padding)) addPolygon(ctx, block.vertices);
        }
    }
    if (outline) ctx.fillStroke();
    else ctx.fill();
}

const singleMob = [null];

function drawVisibleMobs() {
    ctx.lineWidth = 2;
    if (!ctx.rendering) {
        if (mob.length) {
            ctx.beginPath();
            ctx.fillStyle = mob[0].fill;
            for (const enemy of mob) {
                if (enemy.stroke === "transparent") continue;
                ctx.strokeStyle = enemy.stroke;
                break;
            }
        }
        return;
    }
    const strokePadding = Math.max(1, ctx.strokePadding());
    for (let i = mob.length - 1; i >= 0; --i) {
        const enemy = mob[i];
        ctx.beginPath();
        ctx.fillStyle = enemy.fill;
        const outline = enemy.stroke !== "transparent";
        if (outline) ctx.strokeStyle = enemy.stroke;
        const { min, max } = enemy.bounds;
        if (!ctx.isVisible(min.x, min.y, max.x, max.y, outline ? strokePadding : 1)) continue;
        singleMob[0] = enemy;
        if (!ctx.packBodyPolygons(singleMob)) addPolygon(ctx, enemy.vertices);
        singleMob[0] = null;
        if (outline) ctx.fillStroke();
        else ctx.fill();
    }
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
}
