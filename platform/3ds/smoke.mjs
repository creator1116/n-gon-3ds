import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";

const root = new URL("../../", import.meta.url);
const runtime = new URL("runtime/", import.meta.url);
let time = 0;
let hud = "";
const operations = new Map();
const sandbox = vm.createContext({
    __clock: () => time,
    __readSave: () => "{}",
    __writeSave: () => true,
    __loadScript: filename => run(readFileSync(new URL(filename, root), "utf8"), filename),
    __drawing: code => operations.set(code, (operations.get(code) || 0) + 1) && 0,
    __hud: value => { hud = value; },
    console: { log() {}, warn: console.warn, error: console.error },
});
const run = (source, filename) => vm.runInContext(source, sandbox, { filename });
const evaluate = source => run(source, "smoke-test");
for (const file of ["browser.js", "canvas.js", "physics.js", "game.js"]) run(readFileSync(new URL(file, runtime), "utf8"), file);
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
async function frame(held = 0, pressed = 0, moveX = 0) {
    time += 1000 / 60;
    evaluate(`gameFrame(${held}, ${pressed}, ${moveX}, 0, 0, 0)`);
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
const startCycle = evaluate("simulation.cycle");
const startDraws = operations.get(6);
for (let i = 0; i < 180; i++) await frame();
assert.equal(evaluate("simulation.cycle") - startCycle, 180);
assert.equal(operations.get(6) - startDraws, 90);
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
