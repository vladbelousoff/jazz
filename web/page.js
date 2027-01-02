"use strict";

const GROUPS = [
  ["The basics", [
    "hello", "variables", "blocks", "numbers", "comparisons", "strings", "formatting", "text",
    "conditions", "loops", "functions", "recursion",
  ]],
  ["Functions as values", ["callbacks", "closures"]],
  ["Working with data", [
    "arrays", "array_methods", "sorting", "dictionaries", "structs", "methods", "enums", "events",
    "optionals", "null_checks", "errors",
  ]],
  ["Reusing code", ["generics", "generic_enums", "traits", "imports", "game"]],
  ["Using the library", [
    "output", "input", "arguments", "json", "files", "directories", "math", "parsing",
  ]],
  ["Talking to C and C++", ["externals", "snake"]],
  ["Algorithms", ["life", "mandelbrot", "queens"]],
  ["Tools", ["words", "undo"]],
];

const STARTER = `import json;

struct Player {
  name: string,
  hp: int = 100,
}

enum Event {
  Hit(amount: int),
  Heal(amount: int),
  Died,
}

apply(player: Player, event: Event) -> Player {
  return match event {
    Hit(amount) => Player { ..player, hp: player.hp - amount },
    Heal(amount) => Player { ..player, hp: player.hp + amount },
    Died => Player { ..player, hp: 0 },
  };
}

let hero = Player { name: "Ada" };
let hurt = apply(hero, Event.Hit(30));

print(json.encode(hurt));
print(hero.hp); // The original didn't change
`;

const STORAGE_KEY = "jazz-playground";
const THEME_KEY = "jazz-playground-theme"; // Also in index.html
const DIRECTORY = "/scripts";

const $ = (id) => document.getElementById(id);
const code = $("code");
const output = $("output");

/* Files */

const library = {};
const examples = {};
for (const element of document.querySelectorAll("script[data-path]")) {
  const text = element.textContent.replace(/^\n/, "");
  const [, directory, path] = element.dataset.path.match(/^(\w+)\/(.*)$/);
  (directory === "lib" ? library : examples)[path] = text;
}

/* The scripts of the user, and the examples that they changed */
let drafts = { "script.jz": STARTER };
let current = "script.jz";

const isExample = (path) => Object.hasOwn(examples, path);
const textOf = (path) => drafts[path] ?? examples[path];

/* Where the engine finds the files */
const placeOf = (path) => `${DIRECTORY}/${path}`;
const pathOf = (place) => place.slice(DIRECTORY.length + 1);

function load() {
  try {
    const saved = JSON.parse(localStorage.getItem(STORAGE_KEY));
    if (saved) {
      drafts = saved.drafts;
      current = textOf(saved.current) === undefined ? "hello.jz" : saved.current;
    }
  } catch {
    // Without storage, scripts only last as long as the page
  }
}

function save() {
  try {
    localStorage.setItem(STORAGE_KEY, JSON.stringify({ drafts, current }));
  } catch {
    // The same
  }
}

function showScripts() {
  const own = Object.keys(drafts).filter((path) => !isExample(path));
  const listed = GROUPS.flatMap(([, names]) => names.map((name) => `${name}.jz`));
  const groups = [
    ["Your scripts", own],
    ...GROUPS.map(([title, names]) => [title, names.map((name) => `${name}.jz`)]),
    ["More examples", Object.keys(examples).filter((path) => path.endsWith(".jz") && !listed.includes(path))],
  ];

  $("scripts").replaceChildren(...groups.flatMap(([title, paths]) => {
    const known = paths.filter((path) => textOf(path) !== undefined);
    if (known.length === 0) {
      return [];
    }

    const group = document.createElement("optgroup");
    group.label = title;
    group.append(...known.map((path) => new Option(path, path)));
    return [group];
  }));
  showCurrent();
}

function showCurrent() {
  $("scripts").value = current;
  $("discard").textContent = isExample(current) ? "Undo changes" : "Delete";
  $("discard").hidden = isExample(current) && !Object.hasOwn(drafts, current);
}

/* While a script is debugged, you can only look at the others */
$("scripts").onchange = () => {
  const path = $("scripts").value;
  if (session) {
    look(placeOf(path));
  } else {
    open(path);
  }
};

/* An example can bring its own input, in the same comments as the tests */
function inputOf(text) {
  return Array.from(text.matchAll(/^\/\/ stdin: (.*)$/gm), ([, line]) => line).join("\n");
}

function show(path) {
  current = path;
  shown = placeOf(path);
  code.value = textOf(path);
  $("input").value ||= inputOf(code.value);
  code.scrollTo(0, 0);
  code.setSelectionRange(0, 0);
  marked = new Set();
  paint();
  save();
}

/* Examples run right away. A script of the user can do anything, so it waits */
function open(path) {
  show(path);
  showCurrent();
  if (isExample(path)) {
    run();
  } else {
    clear();
  }
}

/* The name has no other characters, so that other scripts can import it */
function create() {
  let number = 1;
  const name = () => (number === 1 ? "script.jz" : `script${number}.jz`);
  while (Object.hasOwn(drafts, name())) {
    ++number;
  }
  drafts[name()] = "";
  open(name());
  showScripts();
  code.focus();
}

$("new").onclick = create;

$("discard").onclick = () => {
  const question = isExample(current)
    ? `Go back to the original ${current}?`
    : `Delete ${current}?`;
  if (!confirm(question)) {
    return;
  }

  delete drafts[current];
  delete breakpoints[placeOf(current)];
  const own = Object.keys(drafts).find((path) => !isExample(path));
  open(isExample(current) ? current : own ?? "hello.jz");
  showScripts();
};

/* Editor */

const SYNTAX = new RegExp([
  /(?<comment>\/\/.*)/,
  /(?<string>"(?:\\.|[^"\\\n])*"?)/,
  /(?<number>(?<!\w)(?:0[xX][\da-fA-F_]+|(?:\d[\d_]*(?:\.\d[\d_]*)?|(?<!\.)\.\d+)(?:[eE][+-]?\d+)?))/,
  /(?<keyword>\b(?:let|struct|impl|return|import|export|enum|trait|external|if|else|match|for|in|while|break|continue|true|false|null|self)\b)/,
  /(?<type>\b(?:int|float|bool|string|[A-Z]\w*)\b)/,
  /(?<call>[A-Za-z_]\w*(?=\(|(?:::)?<[^<>()\n]*>\())/,
  /[A-Za-z_]\w*/,
].map((part) => part.source).join("|"), "gu");

const escapeHtml = (text) => text.replace(/[&<>]/g, (c) => `&#${c.charCodeAt(0)};`);

function highlight(text) {
  let html = "";
  let end = 0;
  for (const match of text.matchAll(SYNTAX)) {
    const kind = Object.keys(match.groups).find((name) => match.groups[name] !== undefined);
    html += escapeHtml(text.slice(end, match.index));
    html += kind ? `<span class="${kind}">${escapeHtml(match[0])}</span>` : match[0];
    end = match.index + match[0].length;
  }
  return html + escapeHtml(text.slice(end));
}

let marked = new Set(); // Lines with errors
let shown; // The place of the file in the editor
let here = null; // The place and the line where the debugger is
const breakpoints = {}; // Sets of lines for each place

function paint() {
  $("paint").innerHTML = highlight(code.value);
  paintLines();
  followScroll();
  if (!session) {
    $("input").hidden = !/\b(input|prompt)\s*\(/.test(code.value);
    $("args").hidden = !/\bargs\s*\(/.test(code.value);
  }
}

function paintLines() {
  const count = code.value.split("\n").length;
  const stops = breakpoints[shown];
  const line = here?.place === shown ? here.line : 0;
  $("lines").innerHTML = Array.from({ length: count }, (_, i) => {
    const kinds = [
      marked.has(i + 1) && shown === placeOf(current) && "bad",
      stops?.has(i + 1) && "stop",
      line === i + 1 && "here",
    ];
    return `<div class="${kinds.filter(Boolean).join(" ")}">${i + 1}</div>`;
  }).join("");
  $("here").hidden = !line;
}

function followScroll() {
  $("paint").style.transform = `translate(${-code.scrollLeft}px, ${-code.scrollTop}px)`;
  $("lines").style.transform = `translateY(${-code.scrollTop}px)`;
  $("here").style.transform = `translateY(${((here?.line ?? 1) - 1) * lineHeight() - code.scrollTop}px)`;
}

const lineHeight = () => parseFloat(getComputedStyle(code).lineHeight);

function toggleBreakpoint(line) {
  const stops = breakpoints[shown] ??= new Set();
  if (!stops.delete(line)) {
    stops.add(line);
  }
  paintLines();
  if (session) {
    sendBreakpoints(session, shown);
  }
}

$("lines").onclick = ({ target }) => {
  if (target !== $("lines")) {
    toggleBreakpoint(Number(target.textContent));
  }
};

/* Keeps the breakpoints at their code when lines come or go above it */
function moveBreakpoints(before, after) {
  const [old, now] = [before.split("\n"), after.split("\n")];
  const shorter = Math.min(old.length, now.length);
  let same = 0;
  while (same < shorter && old[same] === now[same]) {
    ++same;
  }
  let rest = 0;
  while (rest < shorter - same && old[old.length - 1 - rest] === now[now.length - 1 - rest]) {
    ++rest;
  }

  const end = old.length - rest;
  const kept = [...breakpoints[shown] ?? []].filter((line) =>
    line > end || line <= Math.max(same, now.length - rest));
  breakpoints[shown] = new Set(kept.map((line) =>
    (line > end ? line + now.length - old.length : line)));
}

/* Unlike setRangeText, the old command keeps the history for Ctrl+Z */
function replace(start, end, text) {
  code.setSelectionRange(start, end);
  const done = text
    ? document.execCommand("insertText", false, text)
    : start === end || document.execCommand("delete");
  if (!done) {
    code.setRangeText(text, start, end, "end");
    code.dispatchEvent(new Event("input"));
  }
}

/* Changes all selected lines at once, and keeps them selected */
function changeLines(change) {
  const { value, selectionStart, selectionEnd } = code;
  const start = value.lastIndexOf("\n", selectionStart - 1) + 1;
  const next = value.indexOf("\n", Math.max(selectionStart, selectionEnd - 1));
  const end = next < 0 ? value.length : next;
  const lines = value.slice(start, end).split("\n");
  const text = change(lines).join("\n");
  if (text === value.slice(start, end)) {
    return;
  }

  replace(start, end, text);
  if (lines.length > 1) {
    code.setSelectionRange(start, start + text.length);
  } else {
    const moved = selectionEnd + text.length - (end - start);
    code.setSelectionRange(Math.max(start, moved), Math.max(start, moved));
  }
}

const indent = (lines) => lines.map((line) => line && `  ${line}`);
const unindent = (lines) => lines.map((line) => line.replace(/^ {1,2}|^\t/, ""));

function toggleComments(lines) {
  const used = lines.filter((line) => line.trim());
  return used.every((line) => /^\s*\/\//.test(line))
    ? lines.map((line) => line.replace(/^(\s*)\/\/ ?/, "$1"))
    : lines.map((line) => line.trim() && line.replace(/^\s*/, "$&// "));
}

function breakLine() {
  const { value, selectionStart: start, selectionEnd: end } = code;
  const before = value.slice(value.lastIndexOf("\n", start - 1) + 1, start);
  const spaces = before.match(/^\s*/)[0];
  const opens = /[{[(]\s*$/.test(before);
  const closes = opens && /^[}\])]/.test(value.slice(end));
  const inner = `\n${spaces}${opens ? "  " : ""}`;
  replace(start, end, inner + (closes ? `\n${spaces}` : ""));
  code.setSelectionRange(start + inner.length, start + inner.length);
}

let leaving = false; // Escape gives Tab back to the browser

code.onkeydown = (event) => {
  if (event.isComposing) {
    return;
  }

  const command = event.ctrlKey || event.metaKey;
  const wasLeaving = leaving;
  leaving = event.key === "Escape" || (leaving && event.key === "Shift");
  let action;
  if (event.key === "Tab" && !command && !event.altKey && !wasLeaving) {
    const { selectionStart: start, selectionEnd: end } = code;
    action = event.shiftKey ? () => changeLines(unindent)
      : start === end ? () => replace(start, end, "  ")
      : () => changeLines(indent);
  } else if (event.key === "Enter" && !command && !event.shiftKey) {
    action = breakLine;
  } else if (event.key === "/" && command) {
    action = () => changeLines(toggleComments);
  } else if (event.key === "F9") {
    const before = code.value.slice(0, code.selectionStart);
    action = () => toggleBreakpoint(before.split("\n").length);
  }

  if (code.readOnly && event.key !== "F9") {
    return;
  }

  if (action) {
    event.preventDefault();
    action();
  }
};

code.oninput = () => {
  const wasDraft = Object.hasOwn(drafts, current);
  moveBreakpoints(textOf(current), code.value);
  if (code.value === examples[current]) {
    delete drafts[current];
  } else {
    drafts[current] = code.value;
  }
  marked.clear();
  paint();
  save();
  if (Object.hasOwn(drafts, current) !== wasDraft) {
    showCurrent();
  }
};

code.onscroll = followScroll;

/* Lines and columns start at one, and columns count characters */
function goTo(line, column) {
  const lines = code.value.split("\n");
  const index = Math.min(line, lines.length) - 1;
  const start = lines.slice(0, index).reduce((sum, text) => sum + text.length + 1, 0);
  const offset = start + [...lines[index]].slice(0, column - 1).join("").length;
  code.focus();
  code.setSelectionRange(offset, offset);
  code.scrollTop = index * lineHeight() - code.clientHeight / 2;
}

/* Running */

const engineUrl = (...start) => URL.createObjectURL(new Blob(
  [...start, $("engine").textContent, "\n", $("worker").textContent],
  { type: "text/javascript" }));
const runUrl = engineUrl();
const waitingUrl = engineUrl("self.waits = true;\n"); // See worker.js

let spare = new Worker(runUrl); // Already loads the engine for the next run
let running = null;

function setStatus(text) {
  $("status").textContent = text;
}

function clear() {
  stop();
  output.replaceChildren();
  $("screen").hidden = true;
  setStatus("");
}

function stop() {
  if (running) {
    running.terminate();
    running = null;
  }
  endSession();
  $("run").textContent = "Run";
}

function print(kind, text) {
  const last = output.lastElementChild;
  if (last && last.className === kind) {
    last.append(text);
  } else {
    const span = document.createElement("span");
    span.className = kind;
    span.append(text);
    output.append(span);
  }
}

/*
 * Makes errors lead to their line, unless they are in an imported file. Only a
 * debugger needs the name of the script, so it isn't always there.
 */
function linkErrors() {
  for (const span of output.querySelectorAll(".err")) {
    const lines = span.textContent.split(/(?<=\n)/);
    span.replaceChildren(...lines.map((text) => {
      const match = text.replace(`Error at ${current}:`, "Error at ")
        .replace(` of ${current} in `, " in ")
        .match(/^(?:Error at (\d+):(\d+): |Runtime error at line (\d+) in )/);
      if (!match) {
        return text;
      }

      const [line, column] = [Number(match[1] ?? match[3]), Number(match[2] ?? 1)];
      marked.add(line);
      const button = document.createElement("button");
      button.textContent = text;
      button.onclick = () => goTo(line, column);
      return button;
    }));
  }
  paintLines();
}

/* A window of raylib. It gets the keys right away, so that a game can start */
function showWindow({ pixels, width, height }) {
  const screen = $("screen");
  if (screen.hidden) {
    Object.assign(screen, { width, height, hidden: false });
    screen.focus();
  }
  screen.getContext("2d").putImageData(
    new ImageData(new Uint8ClampedArray(pixels.buffer), width, height), 0, 0);
}

const WINDOW_KEYS = { // With the numbers that raylib has for them
  Space: 32, Escape: 256, Enter: 257,
  ArrowRight: 262, ArrowLeft: 263, ArrowDown: 264, ArrowUp: 265,
};

function sendKey(event, sign) {
  const key = WINDOW_KEYS[event.code];
  if (key && !event.ctrlKey && !event.metaKey) {
    event.preventDefault();
    if (!event.repeat) {
      running?.postMessage({ key: key * sign });
    }
  }
}

$("screen").onkeydown = (event) => sendKey(event, 1);
$("screen").onkeyup = (event) => sendKey(event, -1);
$("screen").onblur = () => {
  for (const key of Object.values(WINDOW_KEYS)) {
    running?.postMessage({ key: -key });
  }
};

function formatTime(time) {
  return time < 1000 ? `${Math.max(1, Math.round(time))} ms` : `${(time / 1000).toFixed(1)} s`;
}

function finish({ ok, time }) {
  const wasDebugged = session !== null;
  stop();
  if (!ok) {
    linkErrors();
    setStatus("Stopped with an error");
  } else {
    const silent = output.childElementCount === 0;
    const duration = wasDebugged ? "" : ` in ${formatTime(time)}`;
    setStatus(`Finished${duration}${silent ? ", nothing was printed" : ""}`);
  }
}

function run(view = "run", debugs = false) {
  clear();
  const waits = debugs || (view === "run" && /^import raylib;/m.test(textOf(current)));
  if (waits && !("Suspending" in WebAssembly)) {
    setStatus("This browser can't pause scripts yet. A current Chrome or Edge can");
    return;
  }

  marked.clear();
  paintLines();
  for (const button of $("views").children) {
    button.setAttribute("aria-pressed", button.dataset.view === view);
  }

  const files = {};
  for (const [path, text] of Object.entries(library)) {
    files[`/lib/${path}`] = text;
  }
  for (const [path, text] of Object.entries({ ...examples, ...drafts })) {
    files[placeOf(path)] = text;
  }

  const worker = waits ? new Worker(waitingUrl) : spare;
  running = worker;
  if (!waits) {
    spare = new Worker(runUrl);
  }
  worker.onmessage = ({ data }) => {
    if (worker !== running) {
      return; // Was on its way when the script was stopped
    }
    if (data.type === "output") {
      data.chunks.forEach(({ kind, text }) => print(kind, text));
    } else if (data.type === "limit") {
      stop();
      setStatus("Stopped, because it printed too much");
    } else if (data.type === "frame") {
      showWindow(data);
    } else if (data.type === "debug") {
      receive(session, data.message);
    } else {
      finish(data);
    }
  };
  worker.onerror = (event) => {
    print("err", `The engine didn't start: ${event.message}\n`);
    finish({ ok: false });
  };

  const args = $("args").value.split(/\s+/).filter(Boolean);
  const options = debugs ? ["--debug", "25299"] : view === "run" ? [] : [view];
  worker.postMessage({
    files,
    directory: DIRECTORY,
    args: [...options, current, ...args],
    input: $("input").hidden ? "" : $("input").value, // raylib looks for keys in it
  });
  $("run").textContent = "Stop";
  setStatus("Running");
  if (debugs) {
    startSession(worker);
  }
}

$("run").onclick = () => {
  if (running) {
    stop();
    setStatus("Stopped");
  } else {
    run();
  }
};

for (const button of $("views").children) {
  button.onclick = () => run(button.dataset.view);
}

/* Debugging, with the same protocol as other editors */

let session = null;
let values = {}; // What was shown at the last stop, to mark what changed
const expanded = new Set(); // Paths of variables

const debug = () => run("run", true);

function startSession(worker) {
  const mine = { worker, main: shown, sequence: 0, answers: new Map(), stop: 0 };
  session = mine;
  values = {};
  code.readOnly = true;
  $("new").disabled = $("discard").disabled = true;
  $("variables").replaceChildren();
  $("stack").replaceChildren();
  $("debugger").hidden = false;
  showPaused(false);

  const stops = Object.keys(breakpoints).filter((place) => breakpoints[place].size > 0);
  request(mine, "initialize", { adapterID: "jazz" });
  request(mine, "attach", { stopOnEntry: stops.length === 0 });
  for (const place of stops) {
    sendBreakpoints(mine, place);
  }
  request(mine, "setExceptionBreakpoints", { filters: ["errors"] });
  request(mine, "configurationDone");
}

function endSession() {
  if (!session) {
    return;
  }

  const { main } = session;
  session = null;
  here = null;
  code.readOnly = false;
  $("new").disabled = $("discard").disabled = false;
  $("debugger").hidden = true;
  look(main);
  showScripts();
}

/* The answers of a session that has ended never come */
function request(mine, command, args) {
  const { worker, answers } = mine;
  const seq = ++mine.sequence;
  worker.postMessage({ debug: { seq, type: "request", command, arguments: args } });
  return new Promise((resolve) => answers.set(seq, resolve));
}

/* A breakpoint moves to the next line that does something */
async function sendBreakpoints(mine, place) {
  const lines = [...breakpoints[place]];
  const { breakpoints: found } = await request(mine, "setBreakpoints", {
    source: { path: place },
    breakpoints: lines.map((line) => ({ line })),
  });
  found.forEach(({ verified, line }, i) => {
    if (verified && line !== lines[i] && breakpoints[place].delete(lines[i])) {
      breakpoints[place].add(line);
    }
  });
  paintLines();
}

function receive(mine, message) {
  if (message.type === "response") {
    mine.answers.get(message.request_seq)?.(message.body ?? {});
    mine.answers.delete(message.request_seq);
  } else if (message.event === "stopped") {
    showStop(mine, message.body);
  } else if (message.event === "terminated") {
    request(mine, "disconnect");
  }
}

function showPaused(paused) {
  session.paused = paused;
  $("state").classList.toggle("stale", !paused);
  $("continue").textContent = paused ? "Continue" : "Pause";
  for (const button of document.querySelectorAll("[data-step]")) {
    button.disabled = !paused;
  }
}

async function showStop(mine, { reason, text }) {
  const stop = ++mine.stop;
  const { stackFrames } = await request(mine, "stackTrace", { threadId: 1 });
  if (mine !== session || stop !== mine.stop) {
    return;
  }

  showPaused(true);
  const [top] = stackFrames;
  setStatus(reason === "exception" ? `Error: ${text}` : `Paused at line ${top.line}`);
  $("stack").replaceChildren(...stackFrames.map((frame) => {
    const button = document.createElement("button");
    for (const text of [frame.name, `${frame.source.name}:${frame.line}`]) {
      const span = document.createElement("span");
      span.append(text);
      button.append(span);
    }
    button.onclick = () => showFrame(mine, frame, button);
    return button;
  }));
  showFrame(mine, top, $("stack").firstElementChild);
}

async function showFrame(mine, frame, button) {
  const { stop } = mine;
  for (const other of $("stack").children) {
    other.setAttribute("aria-current", other === button);
  }
  here = { place: frame.source.path, line: frame.line };
  look(here.place, here.line);

  const { scopes } = await request(mine, "scopes", { frameId: frame.id });
  const lists = await Promise.all(scopes.map(async ({ name, variablesReference }) => {
    const title = document.createElement("h2");
    title.append(name);
    const list = await listVariables(mine, variablesReference, `${frame.name}/${name}`);
    return list.length > 0 ? [title, ...list] : [];
  }));
  if (mine === session && stop === mine.stop && button.getAttribute("aria-current") === "true") {
    $("variables").replaceChildren(...lists.flat());
  }
}

async function listVariables(mine, variablesReference, parent) {
  const { variables = [] } = await request(mine, "variables", { variablesReference });
  return Promise.all(variables.map((variable) => showVariable(mine, variable, parent)));
}

/* What you have opened stays open at the next stop */
async function showVariable(mine, { name, value, type, variablesReference }, parent) {
  const path = `${parent}/${name}`;
  const row = document.createElement(variablesReference ? "summary" : "div");
  const label = document.createElement("b");
  const content = document.createElement("span");
  label.append(name);
  content.append(value);
  content.classList.toggle("changed", path in values && values[path] !== value);
  values[path] = value;
  row.title = type ? `${name}: ${type}` : name;
  row.append(label, " = ", content);
  if (!variablesReference) {
    row.className = "leaf";
    return row;
  }

  const details = document.createElement("details");
  const children = document.createElement("div");
  const fill = async () => {
    children.replaceChildren(...await listVariables(mine, variablesReference, path));
  };
  details.append(row, children);
  if (expanded.has(path)) {
    details.open = true;
    await fill();
  }
  details.ontoggle = () => {
    if (!details.open) {
      expanded.delete(path);
    } else if (!expanded.has(path)) {
      expanded.add(path);
      fill();
    }
  };
  return details;
}

/* Shows a file without making it the one that runs */
function look(place, line) {
  if (place !== shown) {
    shown = place;
    code.value = textOf(pathOf(place));
    code.scrollTo(0, 0);
    paint();
    $("scripts").value = pathOf(place);
  }
  if (line) {
    const top = (line - 1) * lineHeight();
    if (top < code.scrollTop || top > code.scrollTop + code.clientHeight - 3 * lineHeight()) {
      code.scrollTop = top - code.clientHeight / 2;
    }
  }
  paintLines();
  followScroll();
}

function step(command) {
  if (session?.paused) {
    showPaused(false);
    setStatus("Running");
    request(session, command, { threadId: 1 });
  }
}

function continueOrPause() {
  if (session?.paused) {
    step("continue");
  } else {
    request(session, "pause", { threadId: 1 });
  }
}

$("debug").onclick = debug;
$("continue").onclick = continueOrPause;
for (const button of document.querySelectorAll("[data-step]")) {
  button.onclick = () => step(button.dataset.step);
}

document.addEventListener("keydown", (event) => {
  const keys = {
    F8: continueOrPause,
    F10: () => step("next"),
    F11: () => step(event.shiftKey ? "stepOut" : "stepIn"),
  };
  if (event.key === "Enter" && (event.ctrlKey || event.metaKey)) {
    event.preventDefault();
    if (event.shiftKey) {
      debug();
    } else {
      run();
    }
  } else if (session && Object.hasOwn(keys, event.key)) {
    event.preventDefault();
    keys[event.key]();
  }
});

$("args").onkeydown = (event) => {
  if (event.key === "Enter" && !event.ctrlKey && !event.metaKey) {
    run();
  }
};

$("theme").onclick = () => {
  const root = document.documentElement;
  root.dataset.theme = root.dataset.theme === "light" ? "dark" : "light";
  try {
    localStorage.setItem(THEME_KEY, root.dataset.theme);
  } catch {
    // Then only this visit is in the other colors
  }
};

load();
show(current);
showScripts();
if (textOf(current) === (examples[current] ?? STARTER)) {
  run();
}
