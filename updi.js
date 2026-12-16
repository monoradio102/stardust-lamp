// Firmware update for the Stardust lamp v2 (ATtiny3217) from the browser: SerialUPDI over Web Serial.
// The board's USB serial (CH340) reaches the UPDI pin when the PROG / RUN switch is on PROG. This is the same
// protocol as megaTinyCore's SerialUPDI upload (pymcuprog serialupdi: physical / link / readwrite / nvm), cut
// down to what a firmware update needs: enter programming mode, chip erase, write the flash page by page, read it
// back, leave. Fuses are never written (a wrong SYSCFG0 could turn the UPDI pin off for good).
// UPDI is a single wire: every byte sent comes back as an echo, which is read and dropped.
(function () {
  const SYNC = 0x55, ACK = 0x40;
  const NVMCTRL = 0x1000, SIGROW = 0x1100, SYSCFG0 = 0x1285, FLASH = 0x8000;
  const PAGE = 128, FLASH_SIZE = 32768;
  const SIGNATURE = [0x1e, 0x95, 0x22];   // ATtiny3217
  const BAUD = 115200;

  class UpdiError extends Error {}

  class Link {
    constructor(port) { this.port = port; this.buf = []; this.wake = null; }

    async open(baud = BAUD, stopBits = 2) {
      await this.port.open({ baudRate: baud, dataBits: 8, parity: "even", stopBits, bufferSize: 4096 });
      this.writer = this.port.writable.getWriter();
      this.reader = this.port.readable.getReader();
      this.buf = [];
      this.pumping = (async () => {
        try {
          while (true) {
            const { value, done } = await this.reader.read();
            if (done) break;
            for (const b of value) this.buf.push(b);
            if (this.wake) this.wake();
          }
        } catch (e) { /* closed */ }
      })();
    }

    async close() {
      try { await this.reader.cancel(); } catch (e) {}
      await this.pumping;
      try { this.reader.releaseLock(); } catch (e) {}
      try { this.writer.releaseLock(); } catch (e) {}
      try { await this.port.close(); } catch (e) {}
    }

    async read(n, ms = 1000) {
      const t0 = performance.now();
      while (this.buf.length < n) {
        const left = ms - (performance.now() - t0);
        if (left <= 0) break;
        await new Promise(r => { this.wake = r; setTimeout(r, Math.min(left, 50)); });
        this.wake = null;
      }
      return this.buf.splice(0, Math.min(n, this.buf.length));
    }

    async send(bytes) {
      await this.writer.write(new Uint8Array(bytes));
      const echo = await this.read(bytes.length, 300 + bytes.length);
      if (echo.length !== bytes.length) throw new UpdiError("no-echo");
    }

    async ack(what) {
      const r = await this.read(1);
      if (r.length !== 1 || r[0] !== ACK) throw new UpdiError("no ACK: " + what);
    }

    // A double break puts the UPDI state machine back to a known state: a 0x00 at 300 baud is a long low.
    async doubleBreak() {
      await this.close();
      await this.port.open({ baudRate: 300, dataBits: 8, parity: "even", stopBits: 1 });
      const w = this.port.writable.getWriter(), r = this.port.readable.getReader();
      await w.write(new Uint8Array([0]));
      const t = setTimeout(() => r.cancel().catch(() => {}), 1000);
      try { await r.read(); } catch (e) {}
      clearTimeout(t);
      try { await r.cancel(); } catch (e) {}
      r.releaseLock(); w.releaseLock();
      await this.port.close();
      await this.open();
    }

    // ---- UPDI instructions (16-bit addresses) ----
    stcs(addr, v) { return this.send([SYNC, 0xc0 | addr, v]); }
    async ldcs(addr) {
      await this.send([SYNC, 0x80 | addr]);
      const r = await this.read(1);
      if (r.length !== 1) throw new UpdiError("no reply to LDCS");
      return r[0];
    }
    async ld(addr) {
      await this.send([SYNC, 0x04, addr & 0xff, addr >> 8]);
      const r = await this.read(1);
      if (r.length !== 1) throw new UpdiError("no reply to LDS");
      return r[0];
    }
    async st(addr, v) {
      await this.send([SYNC, 0x44, addr & 0xff, addr >> 8]);
      await this.ack("STS address");
      await this.send([v & 0xff]);
      await this.ack("STS data");
    }
    async stPtr(addr) {
      await this.send([SYNC, 0x69, addr & 0xff, addr >> 8]);
      await this.ack("ST ptr");
    }
    async readBlock(addr, n) {   // up to 256 bytes
      await this.stPtr(addr);
      if (n > 1) await this.send([SYNC, 0xa0, (n - 1) & 0xff]);
      await this.send([SYNC, 0x24]);
      const r = await this.read(n, 1000 + n);
      if (r.length !== n) throw new UpdiError("short read");
      return r;
    }
    // Words to the page buffer with the ACKs turned off (CTRLA.RSD), then back on: one write per page.
    async writeWordsRsd(addr, data) {
      await this.stPtr(addr);
      const words = data.length >> 1;
      await this.send([SYNC, 0xc2, 0x0e, SYNC, 0xa0, (words - 1) & 0xff, SYNC, 0x65, ...data, SYNC, 0xc2, 0x06]);
    }
    async key(text) {
      await this.send([SYNC, 0xe0]);
      await this.send([...new TextEncoder().encode(text)].reverse());
    }
    async sib() {
      await this.send([SYNC, 0xe6]);
      return String.fromCharCode(...(await this.read(32, 500)));
    }
  }

  const sleep = ms => new Promise(r => setTimeout(r, ms));

  async function initLink(l) {
    await l.send([0x00]);                 // a break, as pymcuprog starts
    const init = async () => { await l.stcs(0x03, 0x08); await l.stcs(0x02, 0x06); };   // no collision detect, guard time 2
    await init();
    let ok = false;
    try { ok = (await l.ldcs(0x00)) !== 0; } catch (e) { if (e.message === "no-echo") throw e; }
    if (!ok) {
      await l.doubleBreak();
      await init();
      if ((await l.ldcs(0x00)) === 0) throw new UpdiError("UPDI did not answer");
    }
  }

  async function enterProg(l) {
    if ((await l.ldcs(0x0b)) & 0x08) return;
    await l.key("NVMProg ");
    if (!((await l.ldcs(0x07)) & 0x10)) throw new UpdiError("key not accepted");
    await l.stcs(0x08, 0x59); await l.stcs(0x08, 0x00);   // reset to take the key
    const t0 = performance.now();
    while ((await l.ldcs(0x0b)) & 0x01) {                 // locked?
      if (performance.now() - t0 > 500) throw new UpdiError("device is locked");
    }
    if (!((await l.ldcs(0x0b)) & 0x08)) throw new UpdiError("did not enter programming mode");
  }

  async function leaveProg(l) {
    await l.stcs(0x08, 0x59); await l.stcs(0x08, 0x00);
    await l.stcs(0x03, 0x0c);   // UPDI off until the next break: the lamp starts running
  }

  async function waitReady(l) {
    const t0 = performance.now();
    while (true) {
      const s = await l.ld(NVMCTRL + 2);
      if (s & 0x04) throw new UpdiError("NVM write error");
      if (!(s & 0x03)) return;
      if (performance.now() - t0 > 10000) throw new UpdiError("NVM busy too long");
    }
  }
  async function nvmCmd(l, cmd) { await waitReady(l); await l.st(NVMCTRL, cmd); await waitReady(l); }

  // Intel HEX -> flash image (0xFF padded) and the used length
  function parseHex(text) {
    const img = new Uint8Array(FLASH_SIZE).fill(0xff);
    let base = 0, top = 0;
    for (const raw of text.split(/\r?\n/)) {
      const line = raw.trim();
      if (!line) continue;
      if (line[0] !== ":") throw new UpdiError("not an Intel HEX file");
      const b = line.slice(1).match(/../g).map(h => parseInt(h, 16));
      const sum = b.reduce((a, x) => a + x, 0) & 0xff;
      if (sum !== 0) throw new UpdiError("HEX checksum error");
      const n = b[0], addr = (b[1] << 8) | b[2], type = b[3], data = b.slice(4, 4 + n);
      if (type === 0) {
        const a = base + addr;
        if (a + n > FLASH_SIZE) throw new UpdiError("HEX is larger than the flash");
        img.set(data, a); top = Math.max(top, a + n);
      } else if (type === 1) break;
      else if (type === 2) base = ((data[0] << 8) | data[1]) << 4;
      else if (type === 4) base = ((data[0] << 8) | data[1]) << 16;
    }
    if (!top) throw new UpdiError("empty HEX");
    return { img, size: top };
  }

  // port: a SerialPort the user picked (closed). hexText: the firmware. onStep(text, fraction).
  // confirmEepromLoss(): asked when the chip's fuse would erase the EEPROM (settings) with the flash; false stops.
  async function flash(port, hexText, onStep = () => {}, confirmEepromLoss = async () => true) {
    const { img, size } = parseHex(hexText);
    const pages = Math.ceil(size / PAGE);
    const l = new Link(port);
    await l.open();
    let inProg = false;
    try {
      onStep("基板とつないでいます", 0);
      // Up to programming mode, any failure means no UPDI on the line: most often the switch is still on RUN
      // (the running lamp then answers with its own text), or the USB was not replugged after switching.
      try {
        await initLink(l);
        const sib = await l.sib();
        if (!sib.startsWith("tinyAVR")) throw new UpdiError("not a tinyAVR: " + JSON.stringify(sib.slice(0, 8)));
        await enterProg(l);
      } catch (e) { throw new UpdiError("not-found: " + e.message); }
      inProg = true;
      const sig = await l.readBlock(SIGROW, 3);
      if (sig.some((v, i) => v !== SIGNATURE[i])) throw new UpdiError("not an ATtiny3217: " + sig.map(v => v.toString(16)).join(" "));
      const eesave = (await l.ld(SYSCFG0)) & 0x01;
      if (!eesave && !(await confirmEepromLoss())) throw new UpdiError("cancelled");
      onStep("消しています", 0.02);
      await nvmCmd(l, 0x05);   // chip erase (keeps EEPROM when EESAVE is set; never touches the user row)
      for (let p = 0; p < pages; p++) {
        const off = p * PAGE, data = img.subarray(off, off + PAGE);
        if (data.every(v => v === 0xff)) continue;   // erased already
        await nvmCmd(l, 0x04);  // page buffer clear
        await l.writeWordsRsd(FLASH + off, [...data]);
        await nvmCmd(l, 0x01);  // write page
        onStep("書き込んでいます", 0.05 + 0.65 * (p + 1) / pages);
      }
      for (let p = 0; p < pages; p++) {
        const off = p * PAGE;
        const got = await l.readBlock(FLASH + off, PAGE);
        for (let i = 0; i < PAGE; i++) {
          if (got[i] !== img[off + i]) throw new UpdiError(`verify failed at 0x${(off + i).toString(16)}`);
        }
        onStep("確かめています", 0.7 + 0.3 * (p + 1) / pages);
      }
      await leaveProg(l);
      inProg = false;
      onStep("書き込みました", 1);
      return { bytes: size, pages, eesave: !!eesave };
    } finally {
      if (inProg) { try { await leaveProg(l); } catch (e) {} }
      await l.close();
    }
  }

  window.StardustUpdi = { flash, parseHex, UpdiError };
})();
