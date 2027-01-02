/*
 * Runs one script in the background, so that the page can stop it. The page
 * puts the engine in front of this code, and starts a new worker for each run.
 * To debug, or for a script with a window, it also sets `waits` before that.
 */

const OUTPUT_LIMIT = 1 << 20; // Bytes
const UNBATCHED_WRITES = 1000;
const BATCH_TIME = 50; // Milliseconds

/*
 * These scripts have to wait for the page, which needs JavaScript
 * Promise Integration. Without that, or to just run a script, the engine gets
 * functions that do nothing instead.
 */
if (!self.waits) {
  WebAssembly.Suspending = function (fn) { return fn; };
  WebAssembly.promising = (fn) => fn;
}

const YIELD_TIME = 50; // Milliseconds

/* The connection of web/socket.c to the page */
const editor = {
  input: [],
  wake: () => {},
  lastWait: 0,

  hasInput() {
    return this.input.length > 0;
  },

  read(size) {
    return new Uint8Array(this.input.splice(0, size));
  },

  /* The header comes first, and then the JSON. The page has the output already */
  write(bytes) {
    const text = new TextDecoder().decode(bytes);
    const message = text.startsWith("{") ? JSON.parse(text) : { event: "output" };
    if (message.event !== "output") {
      flush();
      postMessage({ type: "debug", message });
    }
  },

  receive(message) {
    const body = new TextEncoder().encode(JSON.stringify(message));
    const header = new TextEncoder().encode(`Content-Length: ${body.length}\r\n\r\n`);
    this.input.push(...header, ...body);
    this.wake();
  },

  /* While a script runs, it only asks once in a while */
  hasToWait(milliseconds) {
    return !this.hasInput()
      && (milliseconds !== 0 || performance.now() - this.lastWait > YIELD_TIME);
  },

  async wait(milliseconds) {
    await new Promise((resolve) => {
      this.wake = resolve;
      if (milliseconds >= 0) {
        setTimeout(resolve, milliseconds);
      }
    });
    this.lastWait = performance.now();
  },
};

/* The window of web/raylib.cpp, which is a canvas on the page */
const screen = {
  keys: [],

  async show(pixels, width, height) {
    flush();
    postMessage({ type: "frame", pixels, width, height }, [pixels.buffer]);
    await new Promise(requestAnimationFrame);
  },
};

const engine = createJazz({ thisProgram: "/jazz", editor, screen });
engine.catch(() => {}); // Reported when a script needs it

const decoders = { out: new TextDecoder(), err: new TextDecoder() };
let queue = [];
let size = 0;
let writes = 0;
let lastFlush = 0;

function flush() {
  if (queue.length > 0) {
    postMessage({ type: "output", chunks: queue });
    queue = [];
  }
  lastFlush = performance.now();
}

/*
 * No timer can fire while a script runs. So the first writes are sent right
 * away, and only a script that prints a lot has to wait for the next write.
 */
function write(kind, bytes) {
  if (size > OUTPUT_LIMIT) {
    return;
  }

  size += bytes.length;
  const text = decoders[kind].decode(bytes, { stream: true });
  const last = queue[queue.length - 1];
  if (last && last.kind === kind) {
    last.text += text;
  } else {
    queue.push({ kind, text });
  }

  if (++writes <= UNBATCHED_WRITES
      || performance.now() - lastFlush > BATCH_TIME
      || size > OUTPUT_LIMIT) {
    flush();
  }
  if (size > OUTPUT_LIMIT) {
    postMessage({ type: "limit" });
  }
}

function redirect(FS, descriptor, kind) {
  const stream = FS.getStream(descriptor);
  stream.stream_ops = {
    ...stream.stream_ops,
    write(_, buffer, offset, length) {
      write(kind, new Uint8Array(buffer.slice(offset, offset + length)));
      return length;
    },
  };
}

/*
 * A script can't wait for the page, so its input is there from the start. Each
 * line shows up in the output when it is read, like in a terminal.
 */
function provideInput(FS, text) {
  const bytes = new TextEncoder().encode(text && !text.endsWith("\n") ? `${text}\n` : text);
  let position = 0;
  const stream = FS.getStream(0);
  stream.stream_ops = {
    ...stream.stream_ops,
    read(_, buffer, offset, length) {
      const end = bytes.indexOf(10, position) + 1;
      const line = bytes.subarray(position, Math.min(end, position + length));
      if (line.length > 0) {
        buffer.set(line, offset);
        position += line.length;
        write("out", line);
      }
      return line.length;
    },
  };
}

function save(FS, path, text) {
  FS.mkdirTree(path.slice(0, path.lastIndexOf("/")));
  FS.writeFile(path, text);
}

/* The files have absolute paths, and the script runs in the directory */
async function run({ files, directory, args, input }) {
  let start = performance.now();
  try {
    const { FS, callMain } = await engine;
    redirect(FS, 1, "out");
    redirect(FS, 2, "err");
    provideInput(FS, input);
    for (const [path, text] of Object.entries(files)) {
      save(FS, path, text);
    }
    FS.chdir(directory);

    start = performance.now();
    const code = await callMain(args);
    const time = performance.now() - start;
    flush();
    postMessage({ type: "done", ok: code === 0, time });
  } catch (error) {
    flush();
    const reason = error instanceof RangeError
      ? "The code is nested too deeply for the browser"
      : `Jazz crashed: ${error}`;
    postMessage({ type: "output", chunks: [{ kind: "err", text: `${reason}\n` }] });
    postMessage({ type: "done", ok: false, time: performance.now() - start });
  }
}

onmessage = ({ data }) => {
  if (data.debug) {
    editor.receive(data.debug);
  } else if (data.key) {
    screen.keys.push(data.key);
  } else {
    run(data);
  }
};
