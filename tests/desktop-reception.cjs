const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const vm = require("node:vm");

const source = fs.readFileSync(path.join(process.env.PTT_UI_ASSETS_DIR, "desktop-reception.js"), "utf8");

function fixture() {
  const sent = [];
  const ended = [];
  const workers = [];
  const timers = new Set();
  let active = true;
  const { DesktopReception, encodePcm } = vm.runInNewContext(source + "\n({ DesktopReception, encodePcm })", {
    Float32Array, Uint8Array, btoa,
    setTimeout(callback) { timers.add(callback); return callback; },
    clearTimeout(callback) { timers.delete(callback); },
  });
  class Opus {
    constructor(options) {
      assert.equal(options.useNative, false);
      this.destroyed = 0;
      this.packets = [];
      workers.push(this);
    }
    decode(packet) { this.packets.push(packet); }
    destroy() { this.destroyed++; }
  }
  const reception = new DesktopReception(Opus, { postMessage: message => sent.push({ ...message }) },
    () => active, (...args) => ended.push(args));
  return { sent, ended, workers, timers, reception, encodePcm,
    deactivate() { active = false; },
    decoder(track, rate = 24000) { return new reception.Decoder({ sampleRate: rate, messageData: { stream_id: track } }); },
  };
}

test("encodes only the bytes in the PCM view", () => {
  const { encodePcm } = fixture();
  const audio = Float32Array.of(4, -0.25, 0.5, 7).subarray(1, 3);
  assert.deepEqual(Buffer.from(encodePcm(audio), "base64"), Buffer.from(audio.buffer, audio.byteOffset, audio.byteLength));
  assert.throws(() => encodePcm(new Float32Array(8193)), /Invalid PCM/);
});

test("drains every pending packet once and maintains distinct tracks", () => {
  const f = fixture();
  const first = f.decoder(10);
  const second = f.decoder(20, 48000);
  for (let i = 0; i < 12; i++) first.decode(i);
  second.decode(0);
  first.destroy();
  second.destroy();
  assert.equal(f.sent.length, 0);
  f.workers[1].ondata(Float32Array.of(0.75));
  for (let i = 0; i < 12; i++) f.workers[0].ondata(Float32Array.of(i / 12));
  first.destroy();
  assert.deepEqual(f.workers[0].packets, Array.from({ length: 12 }, (_, i) => i));
  assert.equal(f.sent[0].rate, 48000);
  const pcm = f.sent.filter(frame => frame.track === 10 && frame.pcmBase64);
  assert.deepEqual(pcm.map(frame => frame.pcmBase64), Array.from({ length: 12 }, (_, i) => f.encodePcm(Float32Array.of(i / 12))));
  assert.deepEqual(f.sent.at(-1), { track: 10, end: true });
  assert.deepEqual(f.ended, [[20, false], [10, false]]);
  assert(f.workers.every(worker => worker.destroyed === 1));
  assert.equal(f.timers.size, 0);
});

test("an empty stream ends and a stalled decoder releases its track", () => {
  const f = fixture();
  f.decoder(1).destroy();
  const stalled = f.decoder(2);
  stalled.decode(0);
  stalled.destroy();
  f.timers.values().next().value();
  f.workers[1].ondata(Float32Array.of(0.2));
  assert.deepEqual(f.sent, [{ track: 1, end: true }, { track: 2, end: true }]);
  assert.deepEqual(f.ended, [[1, false], [2, true]]);
  assert.equal(f.timers.size, 0);
});

test("disconnect discards queued work and rejects callbacks from the old session", () => {
  const f = fixture();
  const ending = f.decoder(1);
  ending.decode(0);
  ending.destroy();
  f.deactivate();
  f.reception.clear();
  f.workers[0].ondata(Float32Array.of(0.2));
  const late = f.decoder(2);
  late.decode(0);
  late.destroy();
  assert.deepEqual(f.sent, [{ clear: true }]);
  assert.deepEqual(f.ended, []);
  assert.deepEqual(f.workers[1].packets, []);
  assert.equal(f.timers.size, 0);
});
