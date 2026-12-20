// SPDX-License-Identifier: GPL-3.0-only
// The web installer (web/fm1pkg.js, web/fm1ota.js) with the built package against a simulated FM-1 on a fake Web MIDI
// (no hardware): the JavaScript side of tests/install_test.py. Run from the repo root after ./build.sh:
//   node tests/web_install_test.mjs
import { readFileSync } from "node:fs";
import { loadPackage } from "../web/fm1pkg.js";
import { DELAY, Updater, pack7, unpack7 } from "../web/fm1ota.js";

Object.assign(DELAY, { start: 10, reply: 0, loader: 10, reboot: 10, retry: 20, poll: 50, hs: 100, idleCheck: 400,
  idleWrite: 400, waitLoader: 1000, waitReboot: 1000 });
let failed = 0;
const ok = (cond, what) => { console.log(`${what.padEnd(76)} ${cond ? "ok" : "FAIL"}`); failed += !cond; };

const FINISH_CHECK = 0xE0000000, FINISH_WRITE = 0xF0000000;

class FakeFM1 {
  constructor(image, opt = {}) {
    Object.assign(this, { image, identity: "FM-1_015", name: "FM-1", after: "FM-1_990", loader: ["ota-FM-1_900", "Felucca Update"],
      unplugAfter: 0, stallAfter: 0, badAddr: null, mute: "" }, opt);
    this.upgrades = this.served = this.bad = 0;
    this.written = new Uint8Array(image.length);
    this.inputs = new Map();
    this.outputs = new Map();
    this.boot(this.identity, this.name);
  }
  unplug() {
    for (const p of [...this.inputs.values(), ...this.outputs.values()]) p.state = "disconnected";
    this.inputs.clear();
    this.outputs.clear();
  }
  boot(identity, name) {
    this.unplug();
    this.identity = identity;
    this.waiting = null;
    this.queue = [];
    const open = async () => {};
    this.input = { name, state: "connected", open, onmidimessage: null };
    const output = { name, state: "connected", open, send: (d) => {
      if (output.state === "disconnected") throw new Error("InvalidStateError");
      this.rx([...d]);
    } };
    this.inputs.set("in", this.input);
    this.outputs.set("out", output);
  }
  tx(body) {
    const input = this.input;
    setTimeout(() => input.onmidimessage?.({ data: Uint8Array.from([0xF0, ...pack7(body), 0xF7]) }), 0);
  }
  rx(d) {
    if (this.identity === this.mute) return;                      // macOS speaks the wrong protocol: nothing arrives
    if (d.length === 10 && d[2] === 0x32) {                       // the identity query
      const t = [...new TextEncoder().encode(this.identity)];
      this.tx([0, 0x59, 0x11, 0, 0, 0, ...t, ...Array(28 - t.length).fill(0)]);
    } else if (d.length === 6 && d[1] === 0x22) {                 // the upgrade command
      this.upgrades++;
      this.queue = [];
      if (this.identity.startsWith("ota-")) {                     // the loader reads the whole image
        for (let a = this.badAddr ?? 0; a < this.image.length + (this.badAddr ? 512 : 0); a += 512)
          this.queue.push([a, this.badAddr ? 512 : Math.min(512, this.image.length - a)]);
        this.queue.push([FINISH_WRITE, 8]);
      } else this.queue = [[0, 64], [0x40, 160], [0x1000, 512], [FINISH_CHECK, 8]];
      this.next();
    } else if (this.waiting) {
      const u = unpack7(d.slice(1, -1)), [addr, n] = this.waiting, data = u.slice(14, 14 + n);
      const want = addr >= FINISH_CHECK ? [...new TextEncoder().encode("success\0")] : [...this.image.subarray(addr, addr + n)];
      const sum = u.slice(6, -1).reduce((a, b) => a + b, 0);
      if (u.length !== 15 + n || (~sum & 0xFF) !== u[14 + n] || want.some((b, i) => b !== data[i])) this.bad++;
      if (addr < FINISH_CHECK && this.identity.startsWith("ota-")) this.written.set(data, addr);
      this.waiting = null;
      this.served++;
      if (this.served === this.unplugAfter) this.unplug();
      else if (this.served === this.stallAfter) return;
      else if (addr === FINISH_CHECK) setTimeout(() => this.loader ? this.boot(...this.loader) : this.unplug(), 5);
      else if (addr === FINISH_WRITE) setTimeout(() => this.boot(this.after, "Felucca"), 5);
      else this.next();
    } else this.bad++;
  }
  next() {
    if (!this.queue.length) return;
    const [addr, n] = this.waiting = this.queue.shift();
    const body = [0, addr & 0xFF, (addr >>> 8) & 0xFF, (addr >>> 16) & 0xFF, addr >>> 24, n & 0xFF, n >> 8, 0];
    this.tx([0, 0x59, 0x30, 0, 0, 0, ...body, ~body.reduce((a, b) => a + b, 0) & 0xFF]);
  }
}

const raw = new Uint8Array(readFileSync("build/dinghy.fwsc"));
const pkg = loadPackage(raw);
const { image, product } = pkg;
ok(/^FM-1_99\d$/.test(product), `the built package loads: ${product}, ${raw.length} bytes`);
const refuses = (bytes) => { try { loadPackage(bytes); return false; } catch { return true; } };
const damaged = raw.slice();
damaged[raw.length >> 1] ^= 1;
ok(refuses(damaged) && refuses(raw.subarray(0, raw.length - 1000)) && refuses(new Uint8Array(100)),
  "a damaged package, a cut-off one and another file are refused");

async function run(opt, port) {
  const dev = new FakeFM1(image, { after: product, ...opt });
  const steps = [];
  try { return { dev, steps, id: await new Updater(dev, port).install(pkg, (s, p) => steps.push([s, p])) }; }
  catch (e) { return { dev, steps, code: e.code ?? String(e) }; }
}
const same = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);

let r = await run({});
ok(r.id === product && !r.dev.bad && r.dev.upgrades === 2 && same(r.dev.written, image),
  "install: running firmware -> loader -> new firmware, every byte served");
ok([...new Set(r.steps.map((s) => s[0]))].join() === "check,loader,write,reboot" &&
  r.steps.filter((s) => s[0] === "write").every((s, i, a) => !i || s[1] >= a[i - 1][1]), "... the steps in order, the percentage never back");
r = await run({ identity: "ota-FM-1_900", name: "Felucca Update" });
ok(r.id === product && !r.dev.bad && r.dev.upgrades === 1, "already in update mode -> finishes the write");
r = await run({ identity: "FM-1_000", name: "Felucca" });
ok(r.id === product, "the USB rescue (FM-1_000) -> installs");
r = await run({ loader: ["ota-FM-1_900", "Some Keyboard"] });
ok(r.id === product, "the loader under a name the computer made up -> found, as a port that is new");
r = await run({ name: "Some Keyboard" });
ok(r.code === "notfound" && !r.dev.upgrades && !r.dev.bad, "a port with another name is not asked");
r = await run({ name: "Some Keyboard" }, "Some Keyboard");
ok(r.id === product, "... unless the user picks it");
r = await run({ name: "Felucca MIDI 2.0", mute: "FM-1_015" });
ok(r.code === "silent" && !r.dev.upgrades, "an FM-1 port that does not answer -> silent, not notfound");
r = await run({ mute: product });
ok(r.code === "noreturn", "... and the same after the restart -> noreturn");
r = await run({ identity: "SMK-37 Pro_016" });
ok(r.code === "model" && !r.dev.upgrades, "another model -> refused, nothing sent");
r = await run({ identity: "ota-FM-1_015" });
ok(r.code === "foreign" && !r.dev.upgrades, "another firmware's update mode -> refused, nothing sent");
r = await run({ unplugAfter: 2 });
ok(r.code === "lost", "unplugged in step 1 -> lost");
r = await run({ stallAfter: 8 });
ok(r.code === "stopped", "the loader stops asking -> stopped");
r = await run({ identity: "ota-FM-1_900", badAddr: image.length });
ok(r.code === "badreq", "a read past the package -> refused");
r = await run({ loader: null });
ok(r.code === "noloader", "no loader after step 1 -> noloader");
r = await run({ after: "FM-1_015" });
ok(r.code === "mismatch", "another identity after the restart -> mismatch");

console.log(failed ? `WEB INSTALL TESTS FAILED (${failed})` : "web install tests passed");
process.exit(failed ? 1 : 0);
