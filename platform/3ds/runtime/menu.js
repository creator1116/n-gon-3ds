const menuRows = 8;
const exitHint = "START + SELECT   Exit";
let currentMenuKey;
let menuFocus = 0;
let menuFirst = 0;
const menuPages = [];
const detailRows = 10;
const detailWidth = 294;
const hudWidths = new Map();

const controlLines = [
    "Circle Pad / D-Pad   Move", "C Stick   Aim", "A / B   Jump / crouch",
    "ZR / ZL   Fire / field", "L / R   Change weapon", "START   Pause",
    "D-Pad / A / B   Move / select / back", "Touch screen   Select a row",
];

function plainMenuText(node, excluded = null) {
    if (node === excluded) return "";
    if (!(node instanceof Element)) return node.textContent || "";
    if (node.hidden || node.style.display === "none" || ["SVG", "IMG", "TITLE"].includes(node.tagName)) return "";
    if (node.tagName === "BR") return " ";
    const text = node.childNodes.map(child => plainMenuText(child, excluded)).join("");
    return ["DIV", "P", "LI"].includes(node.tagName) ? ` ${text} ` : text;
}

function gameplayLog(includeHidden = false) {
    const log = document.getElementById("text-log");
    if (!includeHidden && log.style.display === "none") return [];
    const controls = { left: "Circle Pad left", right: "Circle Pad right", up: "A", down: "B",
        fire: "ZR", field: "ZL", previousGun: "L", nextGun: "R", pause: "START" };
    const names = Object.fromEntries(Object.entries(controls)
        .filter(([action]) => input.key[action]).map(([action, label]) => [input.key[action].replace(/^(Key|Digit)/, ""), label]));
    const lines = [];
    function read(node) {
        if (!(node instanceof Element)) return node.textContent || "";
        if (node.tagName === "S") return "";
        if (node.tagName === "BR") return "\n";
        if (node.classList.contains("key-input-train")) return names[node.textContent.trim()] || node.textContent;
        for (const name of ["gun", "heal", "ammo", "field", "tech", "research"]) {
            if (node.classList.contains(`${name}-circle`) && !node.textContent.trim()) return ` ${name} `;
        }
        return node.childNodes.map(read).join("");
    }
    for (const line of log.childNodes.map(read).join("").split("\n")) {
        if (!line.trim().startsWith("supervised.learning(")) lines.push(...wrapHud(line));
    }
    return lines;
}

function plainMarkup(markup) {
    const content = document.createElement("div");
    content.innerHTML = markup || "";
    return plainMenuText(content);
}

function wrapHud(text, width = 43) {
    const clean = String(text).replace(/\s+/g, " ").trim();
    const lines = [];
    let line = "";
    for (const word of clean.split(" ")) {
        if (!word) continue;
        if (line && line.length + word.length + 1 > width) {
            lines.push(line);
            line = "";
        }
        line += (line ? " " : "") + word;
    }
    if (line) lines.push(line);
    return lines;
}

function hudWidth(text) {
    let width = hudWidths.get(text);
    if (width !== undefined) return width;
    width = __drawing(9, text, 14) || Array.from(text).length * 7;
    if (hudWidths.size >= 512) hudWidths.clear();
    hudWidths.set(text, width);
    return width;
}

function wrapDescription(text, width = detailWidth) {
    const lines = [];
    for (const paragraph of String(text).split("\n")) {
        let line = "";
        for (const word of paragraph.trim().split(/\s+/)) {
            if (!word) continue;
            const attempt = line ? `${line} ${word}` : word;
            if (hudWidth(attempt) <= width) {
                line = attempt;
                continue;
            }
            if (line) lines.push(line);
            line = "";
            if (hudWidth(word) <= width) {
                line = word;
                continue;
            }
            for (const character of word) {
                if (line && hudWidth(line + character) > width) {
                    lines.push(line);
                    line = "";
                }
                line += character;
            }
        }
        if (line) lines.push(line);
    }
    return lines;
}

function descriptionPreview(lines) {
    if (lines.length <= 2) return lines.slice();
    let last = lines[1];
    while (last && hudWidth(`${last}…`) > detailWidth) last = last.slice(0, -1);
    return [lines[0], `${last.trimEnd()}…`];
}

function menuItem(label, activate, detail = "", disabled = false) {
    return { label, activate, detail, disabled };
}

function menuPage(key, title, items, extra = {}) {
    return { key, title, items, ...extra };
}

function openMenu(factory) {
    menuPages.push({ factory, focus: menuFocus, first: menuFirst });
    currentMenuKey = undefined;
}

function backMenu() {
    const previous = menuPages.pop();
    if (!previous) return;
    currentMenuKey = activeMenu()?.key;
    menuFocus = previous.focus;
    menuFirst = previous.first;
}

function resetMenus() {
    menuPages.length = 0;
    currentMenuKey = undefined;
}

function textPage(title, lines) {
    return () => menuPage(lines, title, lines.map(line => menuItem(line)));
}

function descriptionPage(title, lines) {
    let page = 0;
    const pages = Math.ceil(lines.length / detailRows);
    const move = delta => () => { page = Math.max(0, Math.min(pages - 1, page + delta)); };
    return () => menuPage(lines, title, [], {
        status: pages > 1 ? `Page ${page + 1} of ${pages}` : "Full description",
        description: lines.slice(page * detailRows, (page + 1) * detailRows),
        hint: pages > 1 ? "D-Pad left / right or L / R   Page" : "",
        shortcuts: { up: move(-1), down: move(1), left: move(-1), right: move(1), l: move(-1), r: move(1) },
    });
}

function alert(message) {
    const shouldResume = !simulation.onTitlePage && !simulation.paused && m.alive;
    if (shouldResume) simulation.paused = true;
    const close = () => {
        backMenu();
        if (shouldResume) resumeGame();
    };
    openMenu(() => menuPage(close, "n-gon", [menuItem("OK", close)], { notice: message, back: close }));
}

function prompt(message, initial = "") {
    if (typeof __inputText !== "function") return null;
    lastHud = "";
    return __inputText(String(message), String(initial));
}

function setting(label, option, callback) {
    return menuItem(`[${localSettings[option] ? "x" : " "}] ${label}`, callback);
}

function settingsMenu() {
    const seed = document.getElementById("seed");
    return menuPage("settings", "Settings", [
        menuItem(`Graphics: ${graphicsMode}`, cycleGraphicsMode,
            "A cycles Balanced, Sharp, and Speed. Sharp draws at 400×240. Speed lowers the resolution further during combat."),
        setting("Hide gameplay overlays", "isHideHUD", build.hideHUD),
        setting("Damage numbers", "showDmgNumbers", build.showDmgNumbers),
        setting("Line of sight", "isLineOfSight", build.lineOfSight),
        ...(simulation.onTitlePage ? [
            menuItem("Level pool", () => openMenu(levelPoolPage)),
            menuItem(`Seed: ${seed.value || "random"}`, editSeed),
            menuItem("Inspect seed", () => {
                const report = seedRng.inspect(seedRng.resolveInputSeed());
                openMenu(textPage(`Seed: ${report.seed}`, seedRng.formatInspect(report).split("\n").flatMap(line => wrapHud(line))));
            }),
            menuItem("Import SD checkpoint", importCheckpoint,
                "Reads /3ds/n-gon/checkpoint.json from the SD card."),
        ] : []),
        menuItem("Controls", () => openMenu(textPage("Controls", controlLines))),
    ], { status: typeof __cpuStatus === "function" ? __cpuStatus() : "" });
}

function editSeed() {
    const seed = document.getElementById("seed");
    openMenu(() => menuPage("seed", "Run seed", [
        menuItem(`Seed: ${seed.value || "random"}`),
        ...(typeof __inputText === "function" ? [menuItem("Enter seed", () => {
            const value = prompt("Enter a run seed", seed.value);
            if (value !== null) seed.value = value.trim();
        })] : []),
        menuItem("Generate seed", () => { seed.value = seedRng.generateSeed(); }),
        menuItem("Clear seed", () => { seed.value = ""; }),
    ]));
}

const checkpointPath = "/3ds/n-gon/checkpoint.json";

function importCheckpoint() {
    let save;
    try { save = JSON.parse(__readCheckpoint()); }
    catch { save = null; }
    if (save?.v > saveGame.version) {
        openMenu(textPage("Import checkpoint", ["This checkpoint requires a newer version of n-gon."]));
        return;
    }
    if (!saveGame.isValid(save)) {
        openMenu(textPage("Import checkpoint", ["No valid checkpoint found at", checkpointPath]));
        return;
    }
    resetMenus();
    saveGame.load(save);
}

function importLocalLevel() {
    try {
        const raw = JSON.parse(__readLocalLevel());
        if (!raw || !Array.isArray(raw.elements)) throw new Error("Expected level data in /3ds/n-gon/level.json.");
        const data = levelData.withoutCode(raw);
        data.name = levelData.freeName(data.name);
        if (!levelData.store.save(data, false)) throw new Error(`Added ${data.name} for this session. The SD save failed.`);
        if (simulation.onTitlePage) {
            level.closeTrainingMenu();
            level.chooseCommunityTraining();
        } else {
            level.chooseCommunityTraining(level.exit);
        }
        openMenu(textPage("Import level", [`Added ${data.name}.`,
            data.isTraining ? "Play it under Community levels." : "Enable it in the progression level pool."]));
    } catch (error) {
        openMenu(textPage("Import level", wrapHud(error.message)));
    }
}

function exportCheckpoint() {
    const exported = __writeCheckpoint(JSON.stringify(saveGame.latest));
    openMenu(textPage("Export checkpoint", exported ?
        ["Checkpoint saved to", checkpointPath] : ["Could not write the checkpoint to the SD card."]));
}

function levelPoolPage() {
    const included = level.randomLevelPool();
    const names = [...new Set([...level.playableLevels, ...level.poolableLevels(level.communityLevels),
        ...level.poolableLevels(level.localLevels())])];
    return menuPage("level-pool", "Level pool", [
        menuItem("Reset to default", () => {
            localSettings.levelPool = { banned: [], added: [] };
            levelPoolMenu.update();
        }),
        ...names.map(name => {
            const inPool = levelPoolMenu.isInPool(name);
            return menuItem(`[${inPool ? "x" : " "}] ${name}`,
                () => levelPoolMenu.move(name, !inPool),
                inPool && included.length === 1 ? "Keep at least one level in the pool." : "",
                inPool && included.length === 1);
        }),
    ], { status: `${included.length} levels in the pool` });
}

function titleMenu() {
    const canContinue = document.getElementById("continue-button").style.display !== "none";
    return menuPage("title", "n-gon", [
        menuItem("New run", () => simulation.startGame()),
        menuItem("Tutorial", () => level.startTutorial()),
        ...(canContinue ? [menuItem("Continue run", () => saveGame.continueRun())] : []),
        menuItem("Community levels", () => level.chooseCommunityTraining()),
        menuItem("Experiment", () => openExperimentMenu()),
        menuItem("Settings", () => openMenu(settingsMenu)),
        menuItem("Controls", () => openMenu(textPage("Controls", controlLines))),
    ], { hint: "D-Pad   Move   A   Select", shortcuts: {
        x: () => level.startTutorial(), y: canContinue ? () => saveGame.continueRun() : null,
    } });
}

function gunLabel(gun, active = false) {
    return `${active ? "* " : ""}${gun.name}  [${gun.ammo === Infinity ? "unlimited" : gun.ammo}]`;
}

function pauseMenu() {
    return menuPage("pause", "Paused", [
        menuItem("Resume", resumeGame),
        menuItem("Weapons and field", () => openMenu(() => menuPage("loadout", "Weapons and field", [
            menuItem(`Field: ${m.fieldUpgrades[m.fieldMode]?.name || ""}`),
            ...b.inventory.map((gun, index) => menuItem(gunLabel(b.guns[gun], b.activeGun === gun),
                () => simulation.switchToGunInInventory(index), plainMarkup(b.guns[gun].descriptionFunction()))),
        ]))),
        menuItem("Tech", () => openMenu(() => menuPage("tech", "Tech", tech.tech.filter(item => item.count > 0)
            .map(item => menuItem(`${item.name}  [${item.count}]`, null,
                plainMarkup(item.descriptionFunction?.() ?? item.description)))))),
        menuItem("Difficulty", () => openMenu(() => menuPage("run-difficulty", "Difficulty", powerUps.difficulty.options
            .map(option => menuItem(`[${simulation.difficultyOptions[option.key] ? "x" : " "}] ${plainMarkup(option.text).trim()}`))))),
        menuItem("Run log", () => openMenu(textPage("Run log", gameplayLog(true)))),
        menuItem("Export SD checkpoint", exportCheckpoint,
            saveGame.latest ? checkpointPath : "Available after the first level.", !saveGame.latest),
        menuItem("Settings", () => openMenu(settingsMenu)),
        menuItem("Return to title", () => openMenu(() => menuPage("quit-run", "Return to title?", [
            menuItem("Keep playing", backMenu),
            menuItem("Return to title", () => level.endRun()),
        ]))),
    ]);
}

function experimentMenu() {
    return menuPage("experiment", "Experiment", [
        menuItem("Start experiment", () => build.startExperiment()),
        menuItem("Weapons", () => openMenu(() => experimentChoices("gun", "Weapons"))),
        menuItem("Field", () => openMenu(() => experimentChoices("field", "Field"))),
        menuItem("Tech", () => openMenu(() => experimentChoices("tech", "Tech"))),
        menuItem("Reset build", () => build.reset()),
        menuItem("Return to title", () => { resetMenus(); level.endRun(); }),
    ]);
}

function experimentChoices(type, title) {
    const root = document.getElementById("experiment-grid");
    const modules = root.querySelectorAll(".experiment-grid-module").filter(element =>
        element.id.startsWith(`${type}-`) && element.hasEventHandler("click"));
    return menuPage(`experiment-${type}`, title, modules.map(element => {
        const item = elementMenuItem(element);
        const selected = ["build-field-selected", "build-gun-selected", "build-tech-selected"]
            .some(name => element.classList.contains(name));
        item.label = `[${selected ? "x" : " "}] ${item.label}`;
        return item;
    }));
}

function resumeGame() {
    resetMenus();
    simulation.paused = false;
    simulation.then = Date.now();
    requestAnimationFrame(cycle);
}

function isMenuElementHidden(element, root) {
    for (let node = element; node && node !== root; node = node.parentElement) {
        if (node.hidden || node.style.display === "none" || node.style.visibility === "hidden") return true;
    }
    return false;
}

function elementMenuItem(element) {
    const heading = element.querySelector(".grid-title, .level-chip-name, h2, h3, .name");
    let label = element.getAttribute("aria-label") || plainMenuText(heading || element).trim();
    const blurred = element.classList.contains("blurry-text");
    if (blurred) label = "Obscured choice";
    const shown = element.getAttribute("aria-checked");
    if (shown !== null) label = `[${shown === "true" ? "x" : " "}] ${label}`;
    const cardText = element.querySelector(".card-text");
    const cardDescription = heading && cardText ? plainMenuText(cardText, heading).trim() : "";
    const detail = blurred ? "" : cardDescription || element.title || "";
    return menuItem(label, () => element.click(), detail, element.disabled);
}

function choiceMenu(grid) {
    const difficulty = grid.querySelector(".difficulty-options-grid");
    const confirm = grid.querySelector("#choose-difficulty");
    const constraint = grid.querySelector(".constraint-module");
    const training = grid.querySelector(".training-picker");
    const root = difficulty || grid;
    const elements = root.querySelectorAll("*").filter(element =>
        element.hasEventHandler("click") && !isMenuElementHidden(element, grid) &&
        !element.parentElement?.closest(".choose-grid-module, .research-card, .cancel-card"));
    const cancel = elements.find(element => element.classList.contains("cancel-card") ||
        element.classList.contains("training-picker-exit") || element.id === "exit");
    const notice = constraint || (elements.length ? null : grid.querySelector(".card-text"));
    const heading = grid.querySelector("h2");
    const count = grid.querySelector("#difficulty-readout")?.getAttribute("aria-valuenow");
    const items = elements.map(element => element.classList.contains("training-picker-import") ?
        menuItem("Import SD level", importLocalLevel, "Reads /3ds/n-gon/level.json.") : elementMenuItem(element));
    if (training) items.unshift(menuItem("Progression level pool", () => openMenu(levelPoolPage)));
    return menuPage(grid.firstElementChild || grid,
        difficulty ? "Difficulty" : training ? "Community levels" : constraint ? "Level constraint" :
            heading ? plainMenuText(heading).trim() : "Choose",
        items, {
            status: difficulty ? `${count} difficulty options selected` : "",
            notice: notice ? plainMenuText(notice) : "",
            back: cancel ? () => cancel.click() : simulation.onTitlePage ? () => level.closeTrainingMenu() : null,
            shortcuts: { start: confirm ? () => confirm.click() : null },
            hint: confirm ? "A   Toggle   START   Confirm" : undefined,
        });
}

function activeMenu() {
    if (menuPages.length) return menuPages[menuPages.length - 1].factory();
    if (build.isExperimentSelection) return experimentMenu();
    if (simulation.isChoosing || (simulation.onTitlePage && level.isTrainingMenuOpen())) {
        return choiceMenu(document.getElementById("choose-grid"));
    }
    if (simulation.onTitlePage) return titleMenu();
    if (!m.alive) return menuPage("dead", "Run ended", [], { notice: "Returning to the title screen..." });
    if (simulation.paused) return pauseMenu();
    return null;
}

function menuIsOpen() {
    return simulation.onTitlePage || simulation.isChoosing || simulation.paused || !m.alive ||
        build.isExperimentSelection || menuPages.length > 0;
}

function syncMenu(menu) {
    if (!menu) {
        currentMenuKey = undefined;
        return;
    }
    if (currentMenuKey !== menu.key) {
        currentMenuKey = menu.key;
        menuFocus = 0;
        menuFirst = 0;
    }
    menuFocus = Math.max(0, Math.min(menu.items.length - 1, menuFocus));
    menuFirst = Math.max(Math.min(menuFirst, menuFocus), menuFocus - menuRows + 1);
}

function updateMenuInput(menu, pressed, touchY) {
    syncMenu(menu);
    const hit = name => (pressed & buttons[name]) !== 0;
    if (hit("b")) {
        if (menu.back) menu.back();
        else if (menuPages.length) backMenu();
        return;
    }
    for (const [button, action] of Object.entries(menu.shortcuts || {})) {
        if (action && hit(button)) {
            action();
            return;
        }
    }
    if (hit("start") && simulation.paused && !simulation.isChoosing && !simulation.onTitlePage &&
        !build.isExperimentSelection && m.alive) {
        resumeGame();
        return;
    }
    const count = menu.items.length;
    if (!count) return;
    if (hit("up")) menuFocus = (menuFocus + count - 1) % count;
    if (hit("down")) menuFocus = (menuFocus + 1) % count;
    if (hit("left") || hit("l")) menuFocus = Math.max(0, menuFocus - menuRows);
    if (hit("right") || hit("r")) menuFocus = Math.min(count - 1, menuFocus + menuRows);
    syncMenu(menu);
    const touched = Math.floor((touchY - 6) / 16) - 2;
    if (touched >= 0 && touched < menuRows && menu.items[menuFirst + touched]) menuFocus = menuFirst + touched;
    const item = menu.items[menuFocus];
    const tapped = touched >= 0 && touched < menuRows && menu.items[menuFirst + touched];
    const detail = item.detail || menu.notice;
    if (detail && (hit("x") || ((hit("a") || tapped) && !item.activate))) {
        openMenu(descriptionPage(item.label, wrapDescription(detail)));
        return;
    }
    if ((hit("a") || tapped) && !item.disabled) item.activate?.();
}

function menuHud(menu) {
    syncMenu(menu);
    if (menu.description) {
        const rows = menu.description.slice();
        while (rows.length < detailRows) rows.push("");
        return [wrapHud(menu.title)[0], menu.status, ...rows, menu.hint, "B   Back"].join("\n");
    }
    const count = menu.items.length;
    const rows = menu.items.slice(menuFirst, menuFirst + menuRows).map((item, offset) => {
        const prefix = menuFirst + offset === menuFocus ? ">" : " ";
        return `${prefix}${item.disabled ? "-" : " "} ${wrapHud(item.label, 41)[0] || "Select"}`;
    });
    const status = menu.status || (count > menuRows ? `${menuFocus + 1} of ${count}   L/R   Page` : "");
    const detail = count ? menu.items[menuFocus]?.detail || menu.notice : menu.notice;
    const detailLines = wrapDescription(detail || "");
    if (!count && detail) rows.push(...detailLines.slice(0, menuRows));
    while (rows.length < menuRows) rows.push("");
    const description = count ? descriptionPreview(detailLines) : [];
    while (description.length < 2) description.push("");
    const back = menuPages.length || menu.back ? "B   Back" : exitHint;
    const footer = count && detail ? `${back}   X   Full description` : back;
    const hint = menu.hint || (count ? "D-Pad   Move   A   Select" : "");
    return [wrapHud(menu.title)[0], status, ...rows, ...description,
        hint, footer].join("\n");
}
