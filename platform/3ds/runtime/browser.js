// Browser APIs used by the game scripts. The console host supplies file I/O,
// storage and a clock; the game continues to own its animation and timers.
const window = globalThis;
const innerWidth = 400;
const innerHeight = 240;
const devicePixelRatio = 1;
const screen = { width: innerWidth, height: innerHeight };
const navigator = { userAgent: "n-gon (New Nintendo 3DS)", maxTouchPoints: 1 };
const location = { search: "", hash: "", href: "" };
let animationTime;
const performance = { now: () => animationTime ?? __clock() };
const startedAt = Date.now();
Date.now = () => Math.floor(startedAt + performance.now());

class EventTarget {
    constructor() { this.listeners = new Map(); }

    addEventListener(type, listener, options) {
        if (!listener) return;
        const entries = this.listeners.get(type) || new Map();
        entries.set(listener, options?.once === true);
        this.listeners.set(type, entries);
    }

    removeEventListener(type, listener) { this.listeners.get(type)?.delete(listener); }

    hasEventHandler(type) {
        return typeof this[`on${type}`] === "function" || !!this.listeners.get(type)?.size;
    }

    dispatchEvent(event) {
        event.target ??= this;
        event.currentTarget = this;
        event.preventDefault ??= () => { event.defaultPrevented = true; };
        event.stopPropagation ??= () => { event.cancelBubble = true; };
        const propertyHandler = this[`on${event.type}`];
        if (typeof propertyHandler === "function") {
            if (propertyHandler.call(this, event) === false) event.preventDefault();
        } else if (propertyHandler === undefined) {
            const code = this.getAttribute?.(`on${event.type}`);
            if (code && Function("event", code).call(this, event) === false) event.preventDefault();
        }
        for (const [listener, once] of this.listeners.get(event.type) || []) {
            if (once) this.removeEventListener(event.type, listener);
            listener.call(this, event);
        }
        if (event.bubbles && !event.cancelBubble) this.parentNode?.dispatchEvent(event);
        return !event.defaultPrevented;
    }
}

const windowEvents = new EventTarget();
const addEventListener = windowEvents.addEventListener.bind(windowEvents);
const removeEventListener = windowEvents.removeEventListener.bind(windowEvents);
const dispatchEvent = windowEvents.dispatchEvent.bind(windowEvents);
Object.assign(window, { innerWidth, innerHeight, devicePixelRatio, addEventListener, removeEventListener });
window.scrollTo = () => {};

const frames = new Map();
const timers = new Map();
let nextCallbackId = 1;
function requestAnimationFrame(callback) {
    const id = nextCallbackId++;
    frames.set(id, callback);
    return id;
}
function cancelAnimationFrame(id) { frames.delete(id); }
function setTimeout(callback, delay = 0, ...args) {
    const id = nextCallbackId++;
    timers.set(id, { callback, args, time: performance.now() + Math.max(0, Number(delay) || 0) });
    return id;
}
function clearTimeout(id) { timers.delete(id); }
function setInterval(callback, delay, ...args) {
    const id = setTimeout(callback, delay, ...args);
    timers.get(id).interval = Math.max(1, Number(delay) || 1);
    return id;
}
const clearInterval = clearTimeout;

function advanceTimers(now) {
    const cutoff = nextCallbackId;
    for (const id of timers.keys()) {
        // Callbacks registered by a callback belong to the next pass.
        if (id >= cutoff) break;
        const timer = timers.get(id);
        if (timer.time > now) continue;
        if (timer.interval) timer.time = now + timer.interval;
        else timers.delete(id);
        timer.callback(...timer.args);
    }
}

function advanceFrame(now, mainCycle) {
    animationTime = now;
    let ranMainCycle = false;
    try {
        const cutoff = nextCallbackId;
        for (const id of frames.keys()) {
            if (id >= cutoff) break;
            const frame = frames.get(id);
            frames.delete(id);
            if (frame === mainCycle) {
                if (simulation.paused || ranMainCycle) continue;
                ranMainCycle = true;
                if (simulation.fpsCap === 60) {
                    // The native clock already scheduled this fixed step.
                    simulation.then = Math.min(simulation.then, Date.now() - 17);
                }
            }
            if (frame) frame(now);
        }
    } finally {
        animationTime = undefined;
    }
}

const persisted = new Map(Object.entries(JSON.parse(__readSave() || "{}")));
let saveDirty = false;
let savePending = false;
const localStorage = {
    get length() { return persisted.size; },
    key(index) { return [...persisted.keys()][index] ?? null; },
    getItem: key => persisted.get(String(key)) ?? null,
    setItem(key, value) {
        key = String(key);
        value = String(value);
        if (persisted.get(key) === value) return;
        persisted.set(key, value);
        saveDirty = true;
    },
    removeItem(key) { saveDirty = persisted.delete(String(key)) || saveDirty; },
};
window.localStorage = localStorage;
function flushSave(background = false) {
    if (savePending) {
        const result = __pollSave(!background);
        if (result === 0) return;
        saveDirty ||= result < 0;
        savePending = false;
    }
    if (!saveDirty) return;
    const snapshot = JSON.stringify(Object.fromEntries(persisted));
    if (background && typeof __queueSave === "function" && __queueSave(snapshot)) {
        savePending = true;
        saveDirty = false;
    } else if (__writeSave(snapshot)) saveDirty = false;
}

const entities = { amp: "&", lt: "<", gt: ">", quot: '"', apos: "'", nbsp: " " };
function decodeEntities(text) {
    return text.replace(/&(#x[0-9a-f]+|#\d+|\w+);/gi, (word, entity) => {
        if (entity[0] !== "#") return entities[entity] ?? word;
        const value = entity[1] === "x" ? parseInt(entity.slice(2), 16) : Number(entity.slice(1));
        return value <= 0x10FFFF ? String.fromCodePoint(value) : word;
    });
}

class Element extends EventTarget {
    constructor(tag, owner) {
        super();
        this.tagName = tag.toUpperCase();
        this.ownerDocument = owner;
        this.parentNode = null;
        this.childNodes = [];
        this.attributes = Object.create(null);
        this.style = {
            setProperty(name, value) { this[name] = String(value); },
            removeProperty(name) { delete this[name]; },
        };
        this.dataset = {};
        this.className = "";
        const classes = () => this.className.split(/\s+/).filter(Boolean);
        this.classList = {
            contains: name => classes().includes(name),
            add: (...names) => { this.className = [...new Set([...classes(), ...names])].join(" "); },
            remove: (...names) => { this.className = classes().filter(name => !names.includes(name)).join(" "); },
            toggle: (name, force = !classes().includes(name)) => {
                if (force) this.classList.add(name);
                else this.classList.remove(name);
                return force;
            },
        };
        this.value = "";
        this.checked = false;
        this.hidden = false;
        this.scrollTop = 0;
    }

    set id(value) { this.setAttribute("id", value); }
    get id() { return this.getAttribute("id") || ""; }
    get parentElement() { return this.parentNode instanceof Element ? this.parentNode : null; }
    get isConnected() {
        for (let node = this; node; node = node.parentNode) {
            if (node === this.ownerDocument || node === this.ownerDocument.documentElement) return true;
        }
        return false;
    }
    get children() { return this.childNodes.filter(node => node instanceof Element); }
    get firstElementChild() { return this.children[0] || null; }
    get firstChild() { return this.childNodes[0] || null; }
    get lastChild() { return this.childNodes[this.childNodes.length - 1] || null; }
    get childElementCount() { return this.children.length; }
    get options() { return this.querySelectorAll("option"); }
    get textContent() { return this.childNodes.map(node => node.textContent).join(""); }
    set textContent(value) { this.replaceChildren({ textContent: String(value) }); }
    get innerText() { return this.textContent; }
    set innerText(value) { this.textContent = value; }
    get innerHTML() { return this.html ?? this.textContent; }
    set innerHTML(value) {
        this.replaceChildren();
        this.html = String(value);
        if (!this.html.includes("<") && !this.html.includes("&")) {
            if (this.html) this.append(this.html);
        } else parseFragment(this, this.html);
    }

    setAttribute(name, value) {
        value = String(value);
        if (name === "id" && this.attributes.id !== value) this.ownerDocument.idsDirty = true;
        this.attributes[name] = value;
        if (name === "class") this.className = value;
        if (["value", "type", "src", "href", "title"].includes(name)) this[name] = value;
        if (["checked", "disabled", "hidden", "open"].includes(name)) this[name] = true;
        if (name.startsWith("data-")) {
            const key = name.slice(5).replace(/-([a-z])/g, (_, letter) => letter.toUpperCase());
            this.dataset[key] = value;
        }
        if (name === "style") {
            for (const declaration of value.split(";")) {
                const colon = declaration.indexOf(":");
                if (colon < 0) continue;
                const key = declaration.slice(0, colon).trim().replace(/-([a-z])/g, (_, letter) => letter.toUpperCase());
                this.style[key] = declaration.slice(colon + 1).trim();
            }
        }
    }

    getAttribute(name) { return this.attributes[name] ?? null; }
    hasAttribute(name) { return this.getAttribute(name) !== null; }
    removeAttribute(name) {
        if (name === "id" && this.hasAttribute("id")) this.ownerDocument.idsDirty = true;
        delete this.attributes[name];
        if (["checked", "disabled", "hidden", "open"].includes(name)) this[name] = false;
    }
    hasEventHandler(type) {
        return super.hasEventHandler(type) || (this[`on${type}`] === undefined && !!this.getAttribute(`on${type}`));
    }
    appendChild(node) {
        node.parentNode?.removeChild(node);
        node.parentNode = this;
        this.childNodes.push(node);
        if (node instanceof Element) this.ownerDocument.idsDirty = true;
        if (this === this.ownerDocument.head && node.tagName === "SCRIPT" && node.src) {
            try { __loadScript(node.src); }
            catch (error) {
                console.error(error);
                node.dispatchEvent({ type: "error" });
                return node;
            }
            node.dispatchEvent({ type: "load" });
        }
        return node;
    }

    append(...nodes) {
        for (const node of nodes) this.appendChild(typeof node === "string" ? { textContent: node } : node);
    }
    removeChild(node) {
        const index = this.childNodes.indexOf(node);
        if (index >= 0) {
            this.childNodes.splice(index, 1);
            node.parentNode = null;
            if (node instanceof Element) this.ownerDocument.idsDirty = true;
        }
        return node;
    }
    remove() { this.parentNode?.removeChild(this); }
    replaceChildren(...nodes) {
        for (const child of this.childNodes) {
            child.parentNode = null;
            if (child instanceof Element) this.ownerDocument.idsDirty = true;
        }
        this.childNodes = [];
        delete this.html;
        this.append(...nodes);
    }
    insertAdjacentHTML(position, value) {
        if (position === "beforeend") parseFragment(this, value);
        else if (position === "afterbegin") this.innerHTML = value + this.innerHTML;
    }

    matches(selector) {
        const parts = selector.trim().split(/(?=\[|\.|#|:)/);
        return parts.every(part => {
            if (part[0] === "#") return this.id === part.slice(1);
            if (part[0] === ".") return this.classList.contains(part.slice(1));
            if (part === ":checked") return this.checked;
            if (part === ":disabled") return this.disabled;
            if (part[0] === "[") {
                const [, name, , value] = part.match(/^\[([^=\]]+)(=(.*))?\]$/) || [];
                return name && (value === undefined ? this.hasAttribute(name) : this.getAttribute(name) === value.replace(/^['"]|['"]$/g, ""));
            }
            return part === "*" || part.toUpperCase() === this.tagName;
        });
    }

    closest(selector) {
        const selectors = selector.split(/\s*,\s*/);
        for (let node = this; node; node = node.parentElement) {
            if (selectors.some(part => node.matches(part))) return node;
        }
        return null;
    }

    querySelectorAll(selector) {
        const selectors = selector.split(/\s*,\s*/).map(value => value.trim().split(/\s+/));
        const found = [];
        const visit = node => {
            for (const child of node.children) {
                if (selectors.some(parts => {
                    if (!child.matches(parts[parts.length - 1])) return false;
                    let ancestor = child.parentElement;
                    for (let index = parts.length - 2; index >= 0; index--) {
                        ancestor = ancestor?.closest(parts[index]);
                        if (!ancestor) return false;
                        ancestor = ancestor.parentElement;
                    }
                    return true;
                })) found.push(child);
                visit(child);
            }
        };
        visit(this);
        return found;
    }
    querySelector(selector) { return this.querySelectorAll(selector)[0] || null; }
    getElementsByClassName(name) { return this.querySelectorAll(`.${name}`); }
    getBoundingClientRect() {
        return { x: 0, y: 0, left: 0, top: 0, width: 0, height: 0, right: 0, bottom: 0 };
    }
    contains(other) {
        for (let node = other; node; node = node.parentNode) if (node === this) return true;
        return false;
    }
    scroll(_x, y) { this.scrollTop = y; }
    scrollIntoView() {}
    focus() { this.ownerDocument.activeElement = this; }
    blur() { if (this.ownerDocument.activeElement === this) this.ownerDocument.activeElement = this.ownerDocument.body; }
    click() {
        if (this.disabled) return;
        const checkbox = this.tagName === "INPUT" && this.type === "checkbox";
        const wasChecked = this.checked;
        if (checkbox) this.checked = !wasChecked;
        const accepted = this.dispatchEvent({ type: "click", bubbles: true, detail: 0 });
        if (checkbox && this.checked !== wasChecked) {
            if (accepted) {
                this.dispatchEvent({ type: "input", bubbles: true });
                this.dispatchEvent({ type: "change", bubbles: true });
            } else this.checked = wasChecked;
        }
    }
}

const voidTags = new Set(["area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "param", "source", "track", "wbr"]);
function parseFragment(root, html) {
    const tags = /<!--[^]*?-->|<(\/?)([a-z][\w:-]*)((?:[^>"']|"[^"]*"|'[^']*')*)>/gi;
    const stack = [root];
    let end = 0;
    for (const match of html.matchAll(tags)) {
        const current = stack[stack.length - 1];
        if (match.index > end) current.append(decodeEntities(html.slice(end, match.index)));
        end = match.index + match[0].length;
        if (!match[2]) continue;
        const tag = match[2].toLowerCase();
        if (match[1]) {
            const index = stack.findLastIndex(node => node.tagName === tag.toUpperCase());
            if (index > 0) stack.length = index;
            continue;
        }
        const element = root.ownerDocument.createElement(tag);
        for (const [, key, doubleQuoted, singleQuoted, raw] of match[3].matchAll(/([^\s=/]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+)))?/g)) {
            element.setAttribute(key, decodeEntities(doubleQuoted ?? singleQuoted ?? raw ?? ""));
        }
        // Parser-inserted scripts are loaded separately in index.html order.
        element.parentNode = current;
        current.childNodes.push(element);
        if (!voidTags.has(tag) && !match[3].endsWith("/")) stack.push(element);
    }
    if (end < html.length) stack[stack.length - 1].append(decodeEntities(html.slice(end)));
}

class HTMLCanvasElement extends Element {
    constructor(owner) {
        super("canvas", owner);
        this.width = innerWidth;
        this.height = innerHeight;
    }
    getContext() {
        return this.context ??= new CanvasContext(this.id === "canvas");
    }
    requestPointerLock() {}
    toDataURL() { return ""; }
}
const HTMLElement = Element;
const HTMLInputElement = Element;
const HTMLTextAreaElement = Element;
class Image extends Element {
    constructor() { super("img", document); this.complete = true; }
}

const document = Object.assign(new EventTarget(), {
    createElement(tag) {
        return tag === "canvas" ? new HTMLCanvasElement(this) : new Element(tag, this);
    },
    createElementNS(_namespace, tag) { return this.createElement(tag); },
    createTextNode(text) { return { textContent: String(text) }; },
    getElementById(id) {
        if (this.idsDirty) {
            this.ids.clear();
            const queue = [this.documentElement];
            while (queue.length) {
                const node = queue.pop();
                const key = node.id;
                if (key && !this.ids.has(key)) this.ids.set(key, node);
                for (let i = node.childNodes.length - 1; i >= 0; --i) {
                    const child = node.childNodes[i];
                    if (child instanceof Element) queue.push(child);
                }
            }
            this.idsDirty = false;
        }
        return this.ids.get(String(id)) ?? null;
    },
    querySelectorAll(selector) { return this.documentElement.querySelectorAll(selector); },
    querySelector(selector) { return this.documentElement.querySelector(selector); },
    getElementsByClassName(name) { return this.documentElement.getElementsByClassName(name); },
    exitPointerLock() {},
    visibilityState: "visible",
    readyState: "complete",
    ids: new Map(),
    idsDirty: true,
});
function loadDocument(html) {
    const root = document.createElement("main");
    parseFragment(root, html);
    document.documentElement = root.querySelector("html");
    document.head = root.querySelector("head");
    document.body = root.querySelector("body");
    document.body.parentNode = document;
    document.activeElement = document.body;
    document.idsDirty = true;
    // The browser exposes this ID before index.js creates its lexical binding.
    window.canvas = document.getElementById("canvas");
    for (const select of document.querySelectorAll("select")) {
        const option = select.options.find(item => item.hasAttribute("selected")) || select.options[0];
        if (option) select.value = option.value || option.textContent;
    }
}

const getComputedStyle = node => node.style;
class ResizeObserver { observe() {} disconnect() {} }
class MutationObserver extends ResizeObserver { takeRecords() { return []; } }
class URLSearchParams { get() { return null; } has() { return false; } }
class AudioContext {
    createOscillator() {
        return { frequency: { setValueAtTime() {} }, connect() {}, start() {} };
    }
    createGain() { return { gain: {}, connect() {} }; }
    suspend() {}
    close() {}
}
