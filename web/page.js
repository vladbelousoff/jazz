"use strict";

const GROUPS = [
  ["The basics", ["hello", "variables", "operators", "strings", "control_flow", "functions", "closures"]],
  ["Working with data", ["collections", "structs", "builtins", "enums", "optionals", "errors"]],
  ["Reusing code", ["generics", "traits", "imports", "game", "game/math"]],
  ["Using the library", ["output", "input", "arguments", "files", "parsing"]],
  ["Talking to a host program", ["externals"]],
  ["Putting it together", ["battle", "life"]],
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
    ["More examples", Object.keys(examples).filter((path) => !listed.includes(path))],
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

$("scripts").onchange = () => open($("scripts").value);

/* An example can bring its own input, in the same comments as the tests */
function inputOf(text) {
  return Array.from(text.matchAll(/^\/\/ stdin: (.*)$/gm), ([, line]) => line).join("\n");
}

function show(path) {
  current = path;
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
  const own = Object.keys(drafts).find((path) => !isExample(path));
  open(isExample(current) ? current : own ?? "hello.jz");
  showScripts();
};

/* Editor */

const SYNTAX = new RegExp([
  /(?<comment>\/\/.*)/,
  /(?<string>"(?:\\.|[^"\\\n])*"?)/,
  /(?<number>(?<!\w)\d*\.?\d+)/,
  /(?<keyword>\b(?:let|struct|impl|return|package|import|export|enum|trait|external|if|else|match|for|in|while|break|continue|true|false|null|self)\b)/,
  /(?<type>\b(?:int|float|bool|string|[A-Z]\w*)\b)/,
  /(?<call>[A-Za-z_]\w*(?=\(|<[^<>()\n]*>\())/,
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

function paint() {
  $("paint").innerHTML = highlight(code.value);
  paintLines();
  followScroll();
  $("input").hidden = !/\b(input|prompt)\s*\(/.test(code.value);
}

function paintLines() {
  const count = code.value.split("\n").length;
  $("lines").innerHTML = Array.from({ length: count }, (_, i) =>
    `<div${marked.has(i + 1) ? ' class="bad"' : ""}>${i + 1}</div>`).join("");
}

function followScroll() {
  $("paint").style.transform = `translate(${-code.scrollLeft}px, ${-code.scrollTop}px)`;
  $("lines").style.transform = `translateY(${-code.scrollTop}px)`;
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
  }

  if (action) {
    event.preventDefault();
    action();
  }
};

code.oninput = () => {
  const wasDraft = Object.hasOwn(drafts, current);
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
  const height = parseFloat(getComputedStyle(code).lineHeight);
  code.scrollTop = index * height - code.clientHeight / 2;
}

/* Running */

const engineUrl = URL.createObjectURL(new Blob(
  [$("engine").textContent, "\n", $("worker").textContent],
  { type: "text/javascript" }));

let spare = new Worker(engineUrl); // Already loads the engine for the next run
let running = null;

function setStatus(text) {
  $("status").textContent = text;
}

function clear() {
  stop();
  output.replaceChildren();
  setStatus("");
}

function stop() {
  if (running) {
    running.terminate();
    running = null;
  }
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

/* Makes errors lead to their line, unless they are in an imported file */
function linkErrors() {
  for (const span of output.querySelectorAll(".err")) {
    const lines = span.textContent.split(/(?<=\n)/);
    span.replaceChildren(...lines.map((text) => {
      const match = text.match(/^Error at (\d+):(\d+): /)
        ?? text.match(/^(?:Runtime error|Can't compile `.*`) at line (\d+)(?! of |\d)/)
        ?? text.match(/^Unexpected token .*?(\d+):(\d+)(?!.* in \S+\.jz$)/)
        ?? text.match(/ at (\d+):(\d+) \(offset \d+\)$/m);
      if (!match) {
        return text;
      }

      const [line, column] = [Number(match[1]), Number(match[2] ?? 1)];
      marked.add(line);
      const button = document.createElement("button");
      button.textContent = text;
      button.onclick = () => goTo(line, column);
      return button;
    }));
  }
  paintLines();
}

function formatTime(time) {
  return time < 1000 ? `${Math.max(1, Math.round(time))} ms` : `${(time / 1000).toFixed(1)} s`;
}

function finish({ ok, time }) {
  stop();
  if (!ok) {
    linkErrors();
    setStatus("Stopped with an error");
  } else {
    const silent = output.childElementCount === 0;
    setStatus(`Finished in ${formatTime(time)}${silent ? ", nothing was printed" : ""}`);
  }
}

function run(view = "run") {
  clear();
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
    files[`${DIRECTORY}/${path}`] = text;
  }

  const worker = spare;
  running = worker;
  spare = new Worker(engineUrl);
  worker.onmessage = ({ data }) => {
    if (worker !== running) {
      return; // Was on its way when the script was stopped
    }
    if (data.type === "output") {
      data.chunks.forEach(({ kind, text }) => print(kind, text));
    } else if (data.type === "limit") {
      stop();
      setStatus("Stopped, because it printed too much");
    } else {
      finish(data);
    }
  };
  worker.onerror = (event) => {
    print("err", `The engine didn't start: ${event.message}\n`);
    finish({ ok: false });
  };

  const args = $("args").value.split(/\s+/).filter(Boolean);
  const options = view === "run" ? [] : [view];
  worker.postMessage({
    files,
    directory: DIRECTORY,
    args: [...options, current, ...args],
    input: $("input").value,
  });
  $("run").textContent = "Stop";
  setStatus("Running");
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

document.addEventListener("keydown", (event) => {
  if (event.key === "Enter" && (event.ctrlKey || event.metaKey)) {
    event.preventDefault();
    run();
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
