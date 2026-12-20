// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
//
// The FM-1 update over Web MIDI: the protocol half of tools/fm1_install.py, ported to JavaScript. Step 1, the running
// firmware reads parts of the package and starts the update loader; step 2, the loader reads the whole package and
// writes it. In both steps the device asks (SysEx read requests on the logical image) and we answer. Then the FM-1
// restarts and the installed identity is checked.

const HS_QUERY = [0xF0, 0x00, 0x32, 0x45, 0x00, 0x00, 0x00, 0x40, 0x7F, 0xF7];
const UPGRADE = [0xF0, 0x22, 0x24, 0x35, 0x7F, 0xF7];
const FINISH_CHECK = 0xE0000000, FINISH_WRITE = 0xF0000000;
const SUCCESS = [...new TextEncoder().encode("success\0")];
const MAXDATA = 512;
// never probe other gear: the ports' names under the known firmwares and the update loaders (fm1_install.py PORT_RE)
const PORT_RE = /fm-?1|felucca|sloop|clipper|melodee|fomni|x0x|makkuro|maku|rainbow|snoop|vector|vox|ota|composite|sinco|usb-midi/i;
const OWN_LOADER_RE = /^ota-FM-1_9\d\d$/i;          // a Felucca-family update loader

// milliseconds; the tests shorten them
export const DELAY = { start: 2000, reply: 10, loader: 3000, reboot: 3000, retry: 1000, poll: 1000, hs: 1000,
  idleCheck: 8000, idleWrite: 180000, waitLoader: 30000, waitReboot: 40000 };

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

export class InstallError extends Error {
  constructor(code, msg) { super(msg); this.code = code; }
}

// ---------------------------------------------------------------- wire format

export function pack7(data) {
  const out = [];
  let acc = 0, nb = 0;
  for (const b of data) {
    acc |= b << nb;
    nb += 8;
    while (nb >= 7) { out.push(acc & 0x7F); acc >>= 7; nb -= 7; }
  }
  if (nb) out.push(acc & 0x7F);
  return out;
}

export function unpack7(s) {
  const out = [];
  let acc = 0, nb = 0;
  for (const b of s) {
    acc |= (b & 0x7F) << nb;
    nb += 7;
    while (nb >= 8) { out.push(acc & 0xFF); acc >>= 8; nb -= 8; }
  }
  return out;
}

const le32 = (v) => [v & 0xFF, (v >>> 8) & 0xFF, (v >>> 16) & 0xFF, (v >>> 24) & 0xFF];
const checksum = (bytes) => ~bytes.reduce((a, b) => a + b, 0) & 0xFF;

function response(addr, data, fl = 0) {
  const n = data.length;
  const body = [fl, ...le32(addr), n & 0xFF, (n >> 8) & 0xFF, 0, ...data];
  return [0xF0, ...pack7([0x00, 0x59, 0x30, (n + 8) & 0xFF, ((n + 8) >> 8) & 0xFF, 0, ...body, checksum(body)]), 0xF7];
}

function parseRequest(pkt) {
  if (pkt[0] !== 0xF0 || pkt[pkt.length - 1] !== 0xF7) return null;
  const u = unpack7(pkt.slice(1, -1));
  if (u.length !== 15 || u[0] !== 0 || u[1] !== 0x59 || u[2] !== 0x30 || checksum(u.slice(6, 14)) !== u[14]) return null;
  return { fl: u[6], addr: (u[7] | u[8] << 8 | u[9] << 16 | u[10] << 24) >>> 0, len: u[11] | u[12] << 8 | u[13] << 16 };
}

function parseIdentity(pkt) {
  if (pkt[0] !== 0xF0 || pkt[pkt.length - 1] !== 0xF7) return null;
  const d = unpack7(pkt.slice(1, -1));
  if (d.length !== 34 || d[0] !== 0 || d[1] !== 0x59 || d[2] !== 0x11) return null;
  const text = String.fromCharCode(...d.slice(6, 33)).split("\0")[0];
  const m = /^([^_]+)_\d+$/.exec(text);
  return m && { text, model: m[1].replace(/^ota-/i, ""), loader: /^ota-/i.test(m[1]) };
}

// ----------------------------------------------------------------------- MIDI

const live = (ports) => [...ports.values()].filter((p) => p.state !== "disconnected");

function outputFor(access, input) {
  const outs = live(access.outputs);
  const bare = (s) => (s || "").replace(/\s+\d+$/, "");     // Windows numbers each port
  const same = outs.filter((o) => bare(o.name) === bare(input.name));
  return outs.find((o) => o.name === input.name) || (same.length === 1 ? same[0] : null) || (outs.length === 1 ? outs[0] : null);
}

// one MIDI in/out pair with a SysEx queue
class Link {
  constructor(input, output) {
    this.input = input;
    this.output = output;
    this.q = [];
    this.wake = null;
    input.onmidimessage = (ev) => {
      if (ev.data[0] !== 0xF0) return;
      this.q.push([...ev.data]);
      if (this.wake) this.wake();
    };
  }
  get lost() { return this.input.state === "disconnected" || this.output.state === "disconnected"; }
  send(bytes) { try { this.output.send(bytes); return true; } catch { return false; } }
  async read(ms) {
    if (!this.q.length) {
      await new Promise((r) => { this.wake = r; setTimeout(r, ms); });
      this.wake = null;
    }
    return this.q.shift() || null;
  }
  close() { this.input.onmidimessage = null; }
}

async function handshake(link, tries) {
  for (let t = 0; t < tries; t++) {
    if (!link.send(HS_QUERY)) return null;
    const end = Date.now() + DELAY.hs;
    for (let left = DELAY.hs; left > 0; left = end - Date.now()) {
      const pkt = await link.read(left);
      if (!pkt) break;
      const id = parseIdentity(pkt);
      if (id) return id;
    }
  }
  return null;
}

// -------------------------------------------------------------------- updater

export class Updater {
  // port: the name of a port the user picked, or "" for the usual names
  constructor(access, port = "") {
    this.access = access;
    this.port = port;
    this.before = null;       // the ports when the install began
    this.silent = [];         // the ports the last find() asked that did not answer
  }

  names() { return [...new Set(live(this.access.inputs).map((i) => i.name || ""))]; }

  // the FM-1 comes back under another port name after each restart: once an install runs, a new port is asked too
  askable(name) {
    if (this.before) return name === this.port || PORT_RE.test(name) || !this.before.includes(name);
    return this.port ? name === this.port : PORT_RE.test(name);
  }

  // the first matching port that answers the handshake (and want(identity)) -> { link, id }, or null
  async find(want = () => true) {
    this.silent = [];
    for (const input of live(this.access.inputs)) {
      const output = this.askable(input.name || "") && outputFor(this.access, input);
      if (!output) continue;
      try { await input.open(); await output.open(); } catch { continue; }
      const link = new Link(input, output);
      const id = await handshake(link, 2);
      if (id && want(id)) return { link, id };
      if (!id) this.silent.push(input.name || "");
      link.close();
    }
    return null;
  }

  async waitFor(want, ms) {
    for (const end = Date.now() + ms; Date.now() < end; await sleep(DELAY.retry)) {
      const dev = await this.find(want);
      if (dev) return dev;
    }
    return null;
  }

  // answer read requests until the device asks for `finish`; -> null, or why it ended early
  async serve(link, image, finish, idle, progress = () => {}) {
    for (let last = Date.now(); ;) {
      const pkt = await link.read(DELAY.poll);
      if (!pkt) {
        if (link.lost) return "lost";
        if (Date.now() - last > idle) return "stopped";
        continue;
      }
      const r = parseRequest(pkt);
      if (!r) continue;
      last = Date.now();
      if (r.addr === FINISH_CHECK || r.addr === FINISH_WRITE) {
        link.send(response(r.addr, SUCCESS));
        if (r.addr === finish) return null;
        continue;
      }
      if (r.len > MAXDATA || r.addr + r.len > image.length)
        throw new InstallError("badreq", `The FM-1 asked for 0x${r.addr.toString(16)}+${r.len}, outside the package.`);
      await sleep(DELAY.reply);
      if (!link.send(response(r.addr, image.subarray(r.addr, r.addr + r.len), r.fl))) return "lost";
      progress(r.addr + r.len);
    }
  }

  // running firmware -> loader -> new firmware; an FM-1 already in update mode only needs the write.
  // step("check" | "loader" | "write" | "reboot", percent of the write)
  async install({ image, product }, step = () => {}) {
    const dev = await this.find();
    if (!dev && this.silent.length) throw new InstallError("silent", `No answer from ${this.silent.join(", ")}.`);
    if (!dev) throw new InstallError("notfound", "FM-1 not found. Check the USB cable and close other apps and tabs that use MIDI, then try again.");
    const refuse = (code, msg) => { dev.link.close(); throw new InstallError(code, msg); };
    if (dev.id.model !== product.split("_")[0]) refuse("model", `The connected device is ${dev.id.text}, not an FM-1.`);
    if (dev.id.loader && !OWN_LOADER_RE.test(dev.id.text))
      refuse("foreign", `The FM-1 is in the update mode of another firmware (${dev.id.text}). Finish that update with its own updater first.`);

    this.before = this.names();
    try {
      const why = { lost: "The USB connection was lost", stopped: "The FM-1 stopped answering" };
      let ota = dev;
      if (!dev.id.loader) {
        step("check");
        dev.link.send(UPGRADE);
        await sleep(DELAY.start);
        const end = await this.serve(dev.link, image, FINISH_CHECK, DELAY.idleCheck).finally(() => dev.link.close());
        if (end) throw new InstallError(end, `${why[end]}; nothing was written. Replug the USB cable and try again.`);
        step("loader");
        await sleep(DELAY.loader);
        ota = await this.waitFor((id) => id.loader, DELAY.waitLoader);
        if (!ota) throw new InstallError("noloader", "The update loader did not appear. Replug the USB cable and press Install again.");
      }

      step("write", 0);
      ota.link.send(UPGRADE);
      await sleep(DELAY.start);
      const end = await this.serve(ota.link, image, FINISH_WRITE, DELAY.idleWrite,
        (to) => step("write", Math.min(99, Math.floor(to * 100 / image.length)))).finally(() => ota.link.close());
      if (end) throw new InstallError(end, `${why[end]}. The FM-1 stays in update mode: replug the USB cable and press Install again to finish.`);

      step("reboot", 100);
      await sleep(DELAY.reboot);
      const back = await this.waitFor((id) => !id.loader, DELAY.waitReboot);
      if (!back) throw new InstallError("noreturn", "Written, but the FM-1 did not answer after its restart. Switch it off and on.");
      back.link.close();
      if (back.id.text !== product) throw new InstallError("mismatch", `Written, but the FM-1 reports ${back.id.text} instead of ${product}.`);
      return back.id.text;
    } finally {
      this.before = null;
    }
  }
}
