import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";

const root = new URL("../../", import.meta.url);
const runtime = new URL("runtime/", import.meta.url);
let time = 0;
let hud = "";
let exportedCheckpoint = null;
let importedLevel = null;
let savedSettings = {};
const operations = new Map();
const sandbox = vm.createContext({
    __clock: () => time,
    __readSave: () => "{}",
    __writeSave: text => { savedSettings = JSON.parse(text); return true; },
    __readCheckpoint: () => exportedCheckpoint,
    __writeCheckpoint: value => { exportedCheckpoint = value; return true; },
    __readLocalLevel: () => importedLevel,
    __inputText: () => "1942",
    __loadScript: filename => run(readFileSync(new URL(filename, root), "utf8"), filename),
    __drawing: code => operations.set(code, (operations.get(code) || 0) + 1) && 0,
    __hud: value => { hud = value; },
    console: { log() {}, warn: console.warn, error: console.error },
});
const run = (source, filename) => vm.runInContext(source, sandbox, { filename });
const evaluate = source => run(source, "smoke-test");
for (const file of ["browser.js", "canvas.js", "physics.js", "menu.js", "game.js"]) run(readFileSync(new URL(file, runtime), "utf8"), file);
let queuedSave;
sandbox.__queueSave = text => { queuedSave = JSON.parse(text); return true; };
sandbox.__pollSave = wait => wait ? -1 : 0;
evaluate(`localStorage.setItem("save-order", "first"); flushSave(true);`);
assert.equal(queuedSave["save-order"], "first");
evaluate(`localStorage.setItem("save-order", "latest"); flushSave(true);`);
assert.equal(queuedSave["save-order"], "first");
evaluate("flushSave()");
assert.equal(savedSettings["save-order"], "latest");
evaluate(`localStorage.removeItem("save-order"); flushSave();`);
delete sandbox.__queueSave;
delete sandbox.__pollSave;

assert.equal(evaluate(`(() => {
    const path = new Path2D();
    path.moveTo(0, 0);
    for (let i = 1; i < 16; i++) path.lineTo(i, i * 2);
    path.closePath();
    path.addPath(path, new DOMMatrix().translate(2, 3));
    const data = path.buffer();
    return [data.length, data[48], data[49], data[50], data[51], data[97]].join(',');
})()`), "98,4,0,2,3,4");
sandbox.html = readFileSync(new URL("index.html", root), "utf8");
evaluate("bootGame(html)");
assert.equal(evaluate("localSettings.isAllowed"), true);
evaluate("document.getElementById('seed').value = '1942'");
const outlinesBefore = operations.get(14) || 0;
evaluate(`(() => {
    const savedBlocks = body;
    const savedMobs = mob;
    const savedHideHUD = localSettings.isHideHUD;
    const shape = {
        vertices: [{ x: 30, y: 30 }, { x: 60, y: 30 }, { x: 45, y: 60 }],
        bounds: { min: { x: 30, y: 30 }, max: { x: 60, y: 60 } },
        fill: "#cecece", stroke: "#000"
    };
    ctx.save();
    try {
        body = [shape];
        mob = [shape];
        localSettings.isHideHUD = false;
        drawVisibleBlocks();
        drawVisibleMobs();
    } finally {
        body = savedBlocks;
        mob = savedMobs;
        localSettings.isHideHUD = savedHideHUD;
        ctx.restore();
        ctx.beginPath();
    }
})()`);
assert.equal((operations.get(14) || 0) - outlinesBefore, 2, "Visible blocks and mobs both keep their outlines");
assert.equal(evaluate(`(() => {
    const originalMobs = mob;
    const originalRay = Matter.Query.rayAny;
    const drone = { position: { x: 0, y: 0 }, mass: 2 };
    const enemies = [
        { position: { x: 3, y: 4 } },
        { position: { x: 1, y: 1 } },
        { position: { x: -3, y: -4 } },
        { position: { x: 3, y: 3 } },
    ];
    const rays = [];
    try {
        mob = enemies;
        Matter.Query.rayAny = (obstacles, start, end) => {
            const target = enemies.findIndex(enemy => enemy.position === end);
            rays.push(target);
            return target === 1;
        };
        b.droneLockOnMob(drone);
        if (drone.lockedOn !== enemies[3] || rays.join(',') !== '0,0,1,3,3') return false;
        for (const target of [drone.position, drone.lockedOn.position, { x: -3.4, y: 12 }]) {
            const expected = Vector.mult(Vector.normalise(Vector.sub(drone.position, target)), -drone.mass * 0.0015);
            b.steerDrone(drone, target, 0.0015);
            if (!Object.is(drone.force.x, expected.x) || !Object.is(drone.force.y, expected.y)) return false;
        }
        return true;
    } finally {
        mob = originalMobs;
        Matter.Query.rayAny = originalRay;
    }
})()`), true);
assert.equal(evaluate(`(() => {
    const previous = simulation.drawList;
    const rendering = ctx.rendering;
    const dilated = m.isTimeDilated;
    const survivors = [{time: 1, color: "#f00"}, {time: 3, color: "#00f"}];
    try {
        ctx.rendering = false;
        m.isTimeDilated = false;
        simulation.drawList = [{time: 0}, survivors[0], {time: 0}, survivors[1]];
        simulation.drawCircle();
        const ordered = simulation.drawList.length === 2 &&
            simulation.drawList[0] === survivors[0] && simulation.drawList[1] === survivors[1];
        m.isTimeDilated = true;
        simulation.drawCircle();
        return ordered && simulation.drawList.length === 2 && survivors[0].time === 0 && survivors[1].time === 1;
    } finally {
        simulation.drawList = previous;
        ctx.rendering = rendering;
        m.isTimeDilated = dilated;
    }
})()`), true);
assert.equal(evaluate(`(() => {
    const previousBullets = bullet;
    let followCalls = 0;
    try {
        ctx.rendering = false;
        bullet = [{ isFollowingNeedle: true, followPlayer() { ++followCalls; } }];
        b.bulletDraw();
        return followCalls;
    } finally {
        bullet = previousBullets;
        ctx.rendering = true;
    }
})()`), 1);
assert.equal(evaluate(`(() => {
    const tree = document.createElement("div");
    tree.innerHTML = '<span id="0">first</span><span id="0">second</span>';
    document.body.appendChild(tree);
    const first = document.getElementById(0);
    first.innerHTML = "ammo - 36";
    const updated = document.getElementById("0").textContent;
    first.remove();
    const next = document.getElementById(0).textContent;
    tree.remove();
    return [updated, next, document.getElementById(0) === null].join(",");
})()`), "ammo - 36,second,true");
async function frame(held = 0, pressed = 0, moveX = 0, touchY = -1) {
    time += 1000 / 60;
    evaluate(`gameFrame(${held}, ${pressed}, ${moveX}, 0, 0, 0, ${touchY})`);
    await Promise.resolve();
}
await frame();
assert.match(hud, /New run/);
const tutorial = process.argv.includes("--tutorial");
await frame(0, tutorial ? 4 : 1);
for (let i = 0; i < 24; i++) await frame();
assert.equal(evaluate("simulation.onTitlePage"), false);
assert.equal(evaluate("simulation.isTraining"), tutorial);
assert.ok(evaluate("simulation.cycle") >= 15);
if (tutorial) assert.match(hud, /Circle Pad left and Circle Pad\s+right/);
const startCycle = evaluate("simulation.cycle");
const startDraws = operations.get(6);
for (let i = 0; i < 180; i++) await frame();
assert.equal(evaluate("simulation.cycle") - startCycle, 180);
assert.equal(operations.get(6) - startDraws, 90);
const beforeBriefStall = evaluate("simulation.cycle");
time += 4 * (1000 / 60);
await frame();
assert.equal(evaluate("simulation.cycle") - beforeBriefStall, 3);
await frame();
assert.equal(evaluate("simulation.cycle") - beforeBriefStall, 6);
const beforeStall = evaluate("simulation.cycle");
const beforeStallDraws = operations.get(6);
time += 1000;
await frame();
assert.equal(evaluate("simulation.cycle") - beforeStall, 3);
assert.equal(operations.get(6) - beforeStallDraws, 1);
const location = evaluate("player.position.x");
for (let i = 0; i < 20; i++) await frame(0, 0, 120);
assert.ok(evaluate("player.position.x") > location);
await frame(0, 16);
assert.equal(evaluate("simulation.paused"), true);
assert.match(hud, /Paused/);
await frame(0, 16);
assert.equal(evaluate("simulation.paused"), false);
console.log(`${tutorial ? "Tutorial" : "New run"} passed 180 simulation ticks and 90 draws over 3 seconds, movement and pause.`);

async function select(label) {
    const index = evaluate(`activeMenu().items.findIndex(item => item.label.includes(${JSON.stringify(label)}))`);
    assert.notEqual(index, -1, `missing menu entry: ${label} in ${hud}`);
    for (let i = 0; i < 120 && evaluate("menuFocus") !== index; ++i) {
        await frame(0, evaluate("menuFocus") > index ? 1024 : 2048);
    }
    assert.equal(evaluate("menuFocus"), index);
    await frame(0, 1);
}

async function settle(frames = 24) {
    for (let i = 0; i < frames; ++i) await frame();
}

if (!tutorial) {
    const ranges = evaluate(`(() => {
        const field = m.fieldMode;
        const transX = m.transX, transY = m.transY;
        m.fieldMode = 9;
        m.transX = canvas.width2 - m.pos.x;
        m.transY = canvas.height2 - m.pos.y;
        const target = (held, pressed, stick) => {
            updateInput(held, pressed, 0, 0, stick, 0, -1);
            return simulation.mouse.x - canvas.width2;
        };
        try {
            const near = target(0, 0, 30);
            const far = target(0, 0, 90);
            const extended = target(buttons.x, buttons.x, 45);
            const latched = target(0, 0, 80);
            const retracted = target(buttons.y, buttons.y, 80);
            const reset = target(buttons.x | buttons.y, buttons.x, 80);
            return { near, far, extended, latched, retracted, reset };
        } finally {
            m.fieldMode = field;
            m.transX = transX;
            m.transY = transY;
            analogWormholeAim = defaultAimRange;
            manualWormholeAim = undefined;
            input.reset();
        }
    })()`);
    assert.ok(ranges.far > ranges.near + 50);
    assert.equal(ranges.extended, ranges.latched);
    assert.equal(ranges.extended - ranges.retracted, 12);
    assert.ok(ranges.reset > ranges.extended);
    console.log("Wormhole aim varies with C Stick pressure and supports latched X and Y distance adjustments.");

    const initial = evaluate("simulation.difficultyOptions.isHalfDamage");
    evaluate(`(() => {
        const pickup = powerUp.find(item => item.name === "difficulty");
        if (!pickup) throw new Error("The initial level did not spawn a difficulty pickup");
        Matter.Body.setPosition(pickup, m.pos);
        pickup.cycle = 100;
        m.grabPowerUpEasy();
    })()`);
    await frame();
    assert.equal(evaluate("simulation.isChoosing && simulation.paused"), true);
    assert.match(hud, /Difficulty/);
    assert.match(hud, /0\.5x damage/);
    const pausedAt = evaluate("simulation.cycle");
    await frame(0, 1);
    assert.equal(evaluate("document.getElementById('difficulty-isHalfDamage').getAttribute('aria-checked')"), String(!initial));
    assert.equal(evaluate("simulation.difficultyOptions.isHalfDamage"), initial);
    assert.equal(evaluate("simulation.cycle"), pausedAt);
    await frame(0, 1024);
    await frame(0, 1);
    assert.equal(evaluate("simulation.difficultyOptions.isHalfDamage"), !initial);
    assert.equal(evaluate("simulation.isChoosing || simulation.paused"), false);
    for (let i = 0; i < 6; ++i) await frame();
    evaluate("flushSave()");
    assert.equal(JSON.parse(savedSettings.localSettings).difficultyOptions.isHalfDamage, !initial);
    assert.ok(evaluate("simulation.cycle") > pausedAt);
    assert.match(hud, /initial/);
    console.log("Difficulty pickup opened, accepted a changed option and confirmation, and resumed gameplay.");

    evaluate("level.constraintDescription1 = 'Low gravity'; level.constraintPopUp()");
    await frame();
    assert.match(hud, /Level constraint/);
    assert.match(hud, /Low gravity/);
    await frame(0, 0, 0, 49);
    assert.equal(evaluate("simulation.isChoosing || simulation.paused"), false);

    evaluate("powerUps.gun.effect()");
    await settle();
    const gunChoice = evaluate("activeMenu().items.find(item => b.guns.some(gun => gun.name === item.label)).label");
    await select(gunChoice);
    assert.equal(evaluate("b.inventory.length"), 1);
    assert.equal(evaluate("simulation.isChoosing"), false);

    evaluate("powerUps.field.effect()");
    await settle();
    const selectedField = evaluate("activeMenu().items.find(item => m.fieldUpgrades.some(field => field.name === item.label)).label");
    await select(selectedField);
    assert.equal(evaluate("m.fieldUpgrades[m.fieldMode].name"), selectedField);
    assert.equal(evaluate("simulation.isChoosing || simulation.paused"), false);

    evaluate("powerUps.research.count = 2; powerUps.tech.effect()");
    await settle();
    assert.ok(evaluate("activeMenu().items.length") > 1);
    evaluate(`(() => {
        const container = document.createElement("div");
        const description = Array.from({ length: 24 }, (_, i) =>
            "Wide flywheel assemblies improve rotational feedback stage " + (i + 1) + ".").join("<br>");
        container.innerHTML = powerUps.card("Test tech", description + "<br>Final calibration step.", "");
        container.firstElementChild.title = "Short tooltip";
        openMenu(() => menuPage(container, "Tech description test", [elementMenuItem(container.firstElementChild)]));
    })()`);
    await frame();
    assert.match(hud, /…/);
    assert.match(hud, /X\s+Full description/);
    await frame(0, 4);
    assert.match(hud, /Page 1 of \d+/);
    assert.match(hud, /rotational feedback\s+stage\s+1\./);
    const firstPage = hud;
    for (let i = 0; i < 12 && !hud.includes("Final calibration step."); ++i) await frame(0, 128);
    assert.match(hud, /Final calibration step\./);
    assert.notEqual(hud, firstPage);
    assert.ok(hud.split("\n").length <= 14);
    await frame(0, 2);
    assert.match(hud, /^Tech description test/);
    await frame(0, 2);
    await select("research");
    assert.equal(evaluate("powerUps.research.count"), 1);
    await settle();
    await frame(0, 2);
    assert.equal(evaluate("simulation.isChoosing"), false);

    evaluate("powerUps.warp.effect()");
    await frame();
    assert.match(hud, /cancel/);
    await frame(0, 2);
    assert.equal(evaluate("simulation.isChoosing || simulation.paused"), false);

    await frame(0, 16);
    await select("Weapons and field");
    assert.match(hud, new RegExp(gunChoice));
    await frame(0, 2);
    await select("Run log");
    assert.match(hud, /^Run log/);
    await frame(0, 2);
    evaluate("saveGame.latest = saveGame.create()");
    await select("Export SD checkpoint");
    assert.match(hud, /Checkpoint saved/);
    assert.ok(exportedCheckpoint);
    await frame(0, 2);
    await select("Return to title");
    await select("Return to title");
    await settle();
    assert.equal(evaluate("simulation.onTitlePage"), true);

    await select("Settings");
    const initialNumbers = evaluate("localSettings.showDmgNumbers");
    await select("Damage numbers");
    assert.equal(evaluate("localSettings.showDmgNumbers"), !initialNumbers);
    await select("Seed:");
    await select("Enter seed");
    assert.equal(evaluate("document.getElementById('seed').value"), "1942");
    await frame(0, 2);
    await select("Inspect seed");
    assert.match(hud, /^Seed: 1942/);
    await frame(0, 2);
    await select("Level pool");
    const levelName = evaluate("level.playableLevels[0]");
    const previous = evaluate(`levelPoolMenu.isInPool(${JSON.stringify(levelName)})`);
    await select(levelName);
    assert.equal(evaluate(`levelPoolMenu.isInPool(${JSON.stringify(levelName)})`), !previous);
    await frame(0, 2);
    await select("Import SD checkpoint");
    await settle();
    assert.equal(evaluate("simulation.onTitlePage"), false);
    evaluate("level.endRun()");
    await settle();

    await select("Community levels");
    assert.match(hud, /Community levels/);
    await select("Progression level pool");
    assert.match(hud, /Level pool/);
    await frame(0, 2);
    importedLevel = evaluate(`JSON.stringify({
        ...levelData.blank("nativeTestMap"),
        levelCode: "throw new Error('Imported code must stay inactive')"
    })`);
    await select("Import SD level");
    assert.match(hud, /Added nativeTestMap/);
    assert.equal(evaluate("levelData.store.get('nativeTestMap').levelCode"), "");
    await frame(0, 2);
    await select("walk");
    await settle();
    assert.equal(evaluate("simulation.onTitlePage || !simulation.isTraining"), false);
    evaluate("level.endRun()");
    await settle();

    await select("Experiment");
    await settle();
    assert.equal(evaluate("build.isExperimentSelection"), true);
    await select("Weapons");
    await select("nail gun");
    assert.ok(evaluate("b.inventory.length") > 0);
    await frame(0, 2);
    await select("Start experiment");
    await settle();
    assert.equal(evaluate("build.isExperimentSelection || simulation.paused"), false);
    console.log("Constraint, gun/field/tech drafts, warp, pause/loadout, settings, seed, level pool, community and experiment menus passed.");
} else {
    evaluate("level.trainingBasicsDone()");
    await frame();
    assert.match(hud, /tutorial complete/i);
    await select("training");
    await settle();
    assert.equal(evaluate("simulation.isChoosing || simulation.paused"), false);
    console.log("Tutorial instructions and its completion menu passed.");
}
