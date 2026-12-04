const buttons = {
    a: 1, b: 2, x: 4, y: 8, start: 16, select: 32, l: 64, r: 128,
    zl: 256, zr: 512, up: 1024, down: 2048, left: 4096, right: 8192,
};
let selectedChoice = 0;
let choiceMarkup;
let aimX = 1;
let aimY = 0;
let lastHud = "";
let nextSave = 0;
let menuStarted = false;
const simulationStep = 1000 / 60;
const maxStepsPerVBlank = 3;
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
    // The interactive web title uses SVG layout. The lower screen presents the
    // same start, tutorial and continue actions through native buttons.
    titlePage.stop();
    localSettings.isAutoFullscreen = false;
    simulation.fpsCapDefault = 60;
    simulation.fpsCap = simulation.fpsCapDefault;
    simulation.fpsInterval = 1000 / simulation.fpsCap;
    simulation.draw.drawMapPathDefault = drawVisibleTerrain;
    simulation.draw.bodyDefault = drawVisibleBlocks;
    mobs.drawDefault = drawVisibleMobs;
    simulation.clearTimeouts = () => timers.clear();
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
    for (const block of body) {
        const { min, max } = block.bounds;
        if (ctx.isVisible(min.x, min.y, max.x, max.y, 2)) addPolygon(ctx, block.vertices);
    }
    ctx.fillStyle = color.block;
    ctx.fill();
}

function drawVisibleMobs() {
    if (!ctx.rendering) return;
    ctx.lineWidth = 2;
    for (let i = mob.length - 1; i >= 0; --i) {
        const enemy = mob[i];
        const { min, max } = enemy.bounds;
        if (!ctx.isVisible(min.x, min.y, max.x, max.y, 3)) continue;
        ctx.beginPath();
        addPolygon(ctx, enemy.vertices);
        ctx.fillStyle = enemy.fill;
        ctx.fill();
        if (enemy.stroke !== "transparent") {
            ctx.strokeStyle = enemy.stroke;
            ctx.stroke();
        }
    }
}

function menuOptions() {
    const grid = document.getElementById("choose-grid");
    return grid.querySelectorAll(".choose-grid-module, .cancel-card, .research-card, button, #choose-difficulty")
        .filter(item => !item.disabled && (typeof item.onclick === "function" || item.getAttribute("onclick")));
}

function updateInput(held, pressed, moveX, moveY, stickX, stickY, touchY) {
    const down = name => (held & buttons[name]) !== 0;
    const hit = name => (pressed & buttons[name]) !== 0;
    const touchedRow = Math.floor((touchY - 6) / 16);
    if (simulation.onTitlePage) {
        if (hit("a") || touchedRow === 2) simulation.startGame();
        else if (hit("x") || touchedRow === 3) level.startTutorial();
        else if ((hit("y") || touchedRow === 4) && document.getElementById("continue-button").style.display !== "none") saveGame.continueRun();
        return;
    }

    if (simulation.isChoosing) {
        input.reset();
        const grid = document.getElementById("choose-grid");
        if (choiceMarkup !== grid.innerHTML) {
            choiceMarkup = grid.innerHTML;
            selectedChoice = 0;
        }
        const options = menuOptions();
        if (!options.length) return;
        if (touchedRow >= 2 && touchedRow <= 10) {
            options[Math.max(0, selectedChoice - 4) + touchedRow - 2]?.click();
            return;
        }
        if (hit("down") || hit("right")) selectedChoice = (selectedChoice + 1) % options.length;
        if (hit("up") || hit("left")) selectedChoice = (selectedChoice + options.length - 1) % options.length;
        if (hit("a")) options[selectedChoice]?.click();
        if (hit("b")) options.find(option => option.classList.contains("cancel-card"))?.click();
        return;
    }

    if (hit("start") && m.alive) {
        simulation.paused = !simulation.paused;
        input.reset();
        if (!simulation.paused) {
            simulation.then = Date.now();
            requestAnimationFrame(cycle);
        }
        return;
    }
    if (simulation.paused || !m.alive) return;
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

    const stickLength = Math.hypot(stickX, stickY);
    if (stickLength > 12) {
        aimX = stickX / stickLength;
        aimY = -stickY / stickLength;
    } else if (input.left !== input.right && !input.fire && !input.field) {
        aimX = input.left ? -1 : 1;
        aimY = 0;
    }
    const viewScale = simulation.zoom / simulation.edgeZoomOutSmooth;
    simulation.mouse.x = canvas.width2 + (m.pos.x + m.transX - canvas.width2) * viewScale + aimX * 64;
    simulation.mouse.y = canvas.height2 + (m.pos.y + m.transY - canvas.height2) * viewScale + aimY * 64;
}

function wrapHud(text, width = 38) {
    const lines = [];
    let line = "";
    for (const word of String(text).replace(/\s+/g, " ").trim().split(" ")) {
        if (line && line.length + word.length + 1 > width) {
            lines.push(line);
            line = "";
        }
        line += (line ? " " : "") + word;
    }
    if (line) lines.push(line);
    return lines;
}

function hudText() {
    const footer = "START + SELECT   Exit";
    if (simulation.onTitlePage) {
        const canContinue = document.getElementById("continue-button").style.display !== "none";
        return ["n-gon", "", "A   New run", "X   Tutorial", ...(canContinue ? ["Y   Continue run"] : []), "",
            "Circle Pad   Move", "C Stick      Aim", "A / B        Jump / crouch", "ZR / ZL      Fire / field", "L / R        Change weapon", "START        Pause", footer].join("\n");
    }
    if (simulation.isChoosing) {
        const options = menuOptions();
        const first = Math.max(0, selectedChoice - 4);
        const visible = options.slice(first, first + 9).map((option, offset) => {
            const title = option.querySelector(".name, strong, b")?.textContent || option.textContent;
            return `${first + offset === selectedChoice ? ">" : " "} ${wrapHud(title, 35)[0] || "Select"}`;
        });
        return ["Choose", "", ...visible, "", "D-Pad   Move   A   Select", footer].join("\n");
    }
    if (simulation.paused) return ["Paused", "", "START   Resume", footer].join("\n");

    const gun = b.guns[b.activeGun];
    const health = Math.max(0, Math.round(m.health * 100));
    const energy = Math.max(0, Math.round(m.energy * 100));
    const stage = level.levels[level.onLevel] || "";
    return [stage, "", `Health ${health}%   Energy ${energy}%`, gun ? `${gun.name}  [${gun.ammo === Infinity ? "unlimited" : gun.ammo}]` : "", timingLabel,
        "Circle Pad / C Stick   Move / aim", "A / B       Jump / crouch", "ZR / ZL     Fire / field", "L / R       Change weapon", "START       Pause", footer].join("\n");
}

function runSimulation(now) {
    stepTime ??= now - simulationStep;
    // Discard excess time after sleep, a level load, or a large stall. A busy
    // frame can catch up without trapping the game in an unbounded loop.
    stepTime = Math.max(stepTime, now - simulationStep * maxStepsPerVBlank);
    const due = Math.min(maxStepsPerVBlank, Math.floor((now - stepTime + 0.05) / simulationStep));
    advanceTimers(now);
    if (!due) return;
    ticksSinceDraw += due;
    const draw = ticksSinceDraw >= renderEvery;
    if (draw) ticksSinceDraw %= renderEvery;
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
    if (!simulation.onTitlePage) menuStarted = false;
    if (simulation.onTitlePage && (wasTitle !== simulation.onTitlePage || !menuStarted)) {
        titlePage.stop();
        __drawing(6, "#f3f3f3");
        __drawing(7, "n-gon", 200, 120, 46, "center", "middle", [1, 0, 0, 1, 0, 0], "#222", 1, 1);
        menuStarted = true;
    }
    const mode = simulation.onTitlePage ? "title" : simulation.isChoosing ? "choose" : simulation.paused ? "paused" : "run";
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
        flushSave();
        nextSave = performance.now() + 2000;
    }
}
