"use strict";
// Shared by the settings pages of the apps: finds the board, reads and writes its settings, keeps the buttons right.
// The other half is firmware/lib/UTimerCore/src/UTSettings.h; UUIDs, commands and the state bytes must agree.
// No libraries, nothing is sent anywhere but to the board.
//
//   settingsPage({ app, name, button, blinks, intro,        number of the app; what to call the board; what opens it
//                  unpack(DataView) -> s, pack(s) -> Uint8Array(18), fill(s), read() -> s or null,
//                  hints(s, state), does(state) -> text, texts: { saved, tested, stop(state) } })
// Optional: status(state) -> the whole status line; none, lost: texts for an empty list and a lost connection;
// changesWhileRunning: settings can be saved during a run.
// The page must contain the elements used below by id: board start connect form test save done original say sayStart
// unsupported advice, and stop where the app can be stopped.
const uuid = n => `9b6e000${n}-8a37-4e1d-a86f-d2930bc4517e`;
const TEST = 1, SAVE = 2, STOP = 3, BUILTIN = 4, CLOSE = 5;
const $ = id => document.getElementById(id);
const time = s => { const m = Math.floor(s / 60), r = s % 60; return [m ? m + "\u00a0min" : "", r || !m ? r + "\u00a0s" : ""].filter(Boolean).join(" "); };
const whole = input => input.value.trim() !== "" && Number.isInteger(+input.value) ? +input.value : NaN;
// Marks inputs as right or wrong and returns good.
const mark = (inputs, good) => { inputs.forEach(i => { i.classList.toggle("wrong", !good); i.setAttribute("aria-invalid", !good); }); return good; };
const pause = ms => new Promise(r => setTimeout(r, ms));

function settingsPage(app) {
  const RESULTS = ["", `The ${app.name} refused these settings. Reload this page and try again.`, `The ${app.name} is busy. Try again in a moment.`,
    `The battery is empty. Charge the ${app.name} first.`, "Saving failed. Try again.", `The ${app.name} does not know this command.`];
  let device, values, command, state;      // the board and its three characteristics
  let saved = null;                        // the settings on the board, as bytes in text form
  let now = null;                          // its last state
  let number = 0, working = false, waiting = null, leaving = false;
  const bytes = s => app.pack(s).join();

  function readState(b) {
    now = { app: b.getUint8(1), does: b.getUint8(2), result: b.getUint8(3), number: b.getUint8(4), mv: b.getUint16(5, true),
            usb: !!(b.getUint8(7) & 1), charging: !!(b.getUint8(7) & 2), flags: b.getUint8(7), left: b.getUint16(8, true), version: b.getUint8(10) + "." + b.getUint8(11) };
    if (waiting && now.number === waiting.number) { const w = waiting; waiting = null; w.done(now.result); }
    show();
  }

  function say(text, bad) {
    for (const id of ["say", "sayStart"]) { $(id).textContent = text; $(id).classList.toggle("bad", !!bad); }
  }

  function show() {
    const on = !!(device && device.gatt.connected && state);
    $("start").hidden = on || !bluetooth; $("form").hidden = !on; $("sayStart").hidden = on;
    if (!on) { $("board").textContent = app.intro; return; }
    const s = app.read(), changed = !s || bytes(s) !== saved, ready = now && (now.does === 0 || app.changesWhileRunning && now.does === 1);
    if (now) $("board").textContent = app.status ? app.status(now) : `Connected, ${app.does(now)}. Battery ${(now.mv / 1000).toFixed(2)} V${now.charging ? ", charging" : ""}. Program ${now.version}.`;
    app.hints(s, now);
    $("test").disabled = !s || !ready || working;
    $("save").disabled = !s || !changed || !ready || working;
    $("save").textContent = changed ? `Save to ${app.name}` : "Saved";
    $("original").disabled = !ready || working;
    if ($("stop")) { $("stop").hidden = !now || now.does === 0; $("stop").textContent = now ? app.texts.stop(now) : ""; }
  }

  // One operation at a time: browsers refuse a second one while the first is on its way.
  let chain = Promise.resolve();
  const inTurn = f => { const p = chain.then(f); chain = p.catch(() => {}); return p; };

  async function send(what, s) {
    number = number % 255 + 1;
    const mine = number, body = new Uint8Array(s ? 20 : 2);
    body[0] = what; body[1] = mine;
    if (s) body.set(app.pack(s), 2);
    let result = null;
    waiting = { number: mine, done: r => { result = r; } };
    await inTurn(() => command.writeValueWithResponse ? command.writeValueWithResponse(body) : command.writeValue(body));
    if (what === CLOSE) { waiting = null; return 0; }
    for (let t = 0; t < 100 && result === null; t++) {          // up to 10 s: the board may be busy with its light or motor
      await pause(100);
      if (!device.gatt.connected) throw new Error("Connection lost.");
      if (result === null && t % 10 === 9) readState(await inTurn(() => state.readValue()));   // in case notifications do not arrive
    }
    waiting = null;
    if (result === null) throw new Error(`The ${app.name} did not answer. Try again.`);
    return result;
  }

  async function act(what, s, doing, done) {
    if (working && what !== STOP) return false;
    const own = !working;
    working = true; say(doing); show();
    try {
      const r = await send(what, s);
      say(r ? RESULTS[r] || `The ${app.name} reported error ${r}.` : done, r);
      return r === 0;
    } catch (e) { say(e.message, true); return false; }
    finally { if (own) working = false; show(); }
  }

  async function connect() {
    $("connect").disabled = true; leaving = false; say("");
    try {
      device = await bluetooth.requestDevice({ filters: [{ services: [uuid(1)] }] });
      say("Connecting…");
      device.removeEventListener("gattserverdisconnected", lost);
      device.addEventListener("gattserverdisconnected", lost);
      const server = await device.gatt.connect(), service = await server.getPrimaryService(uuid(1));
      values = await service.getCharacteristic(uuid(2));
      command = await service.getCharacteristic(uuid(3));
      const st = await service.getCharacteristic(uuid(4)), first = await st.readValue();
      if (first.byteLength && first.getUint8(0) === 1 && first.getUint8(1) !== app.app) throw new Error("This board runs another program. Use the page that belongs to it.");
      if (!first.byteLength || first.getUint8(0) !== 1) throw new Error("This page does not fit the program on the board. Reload the page, or update the board.");
      st.addEventListener("characteristicvaluechanged", e => readState(e.target.value));
      await st.startNotifications();
      const before = saved !== null && app.read(), keep = before && bytes(before) !== saved;     // edits from before a lost connection
      const s = app.unpack(await values.readValue());
      saved = bytes(s);
      if (!keep) app.fill(s);
      state = st;
      readState(await st.readValue());
      say(keep ? "Connected again. Your changes are still here, not yet saved." : "");
    } catch (e) {
      if (device && device.gatt && device.gatt.connected) device.gatt.disconnect();
      state = null;
      say(e.name === "NotFoundError" ? app.none || `No ${app.name} chosen. If the list was empty, ${app.button} again.` : e.message, e.name !== "NotFoundError");
    }
    $("connect").disabled = false; show();
  }

  function lost() {
    if (!state) return;
    state = null; now = null; chain = Promise.resolve();
    say(leaving ? "Disconnected." : app.lost || `Connection lost. If the light no longer ${app.blinks}, ${app.button} again, then connect.`, !leaving);
    show();
  }

  $("connect").onclick = connect;
  $("form").oninput = show;
  $("form").onsubmit = async e => {
    e.preventDefault();
    const s = app.read();
    if (!$("save").disabled && s && await act(SAVE, s, "Saving…", app.texts.saved)) { saved = bytes(s); show(); }
  };
  $("test").onclick = () => { const s = app.read(); if (s) act(TEST, s, "Starting…", app.texts.tested); };
  if ($("stop")) $("stop").onclick = () => act(STOP, null, "Stopping…", "Stopped.");
  $("original").onclick = async () => {
    if (!confirm(`Replace the settings on the ${app.name} with the original ones?`)) return;
    if (await act(BUILTIN, null, "Restoring…", "Original settings restored.")) {
      try { const s = app.unpack(await inTurn(() => values.readValue())); saved = bytes(s); app.fill(s); } catch (e) { say(e.message, true); }
      show();
    }
  };
  $("done").onclick = async () => {
    const s = app.read();
    if ((!s || bytes(s) !== saved) && !confirm("Disconnect without saving your changes?")) return;
    leaving = true; saved = null;
    try { await send(CLOSE); } catch (e) { /* it has hung up already */ }
    for (let t = 0; t < 15 && device.gatt.connected; t++) await pause(100);      // the board hangs up by itself
    if (device.gatt.connected) device.gatt.disconnect();
  };

  const bluetooth = navigator.bluetooth || navigator.webble;      // webble: a Safari extension (not tried)
  if (!bluetooth) {
    const apple = /iPhone|iPad|iPod/.test(navigator.userAgent) || navigator.maxTouchPoints > 1 && /Macintosh/.test(navigator.userAgent);
    $("unsupported").hidden = false;
    if (!isSecureContext) $("advice").textContent = "Bluetooth works only on a secure address, one that starts with https.";
    else if (apple) $("advice").innerHTML = 'On an iPhone or iPad, install the free browser <a href="https://apps.apple.com/app/id1492822055">Bluefy</a> and open this page in it.';
    else $("advice").textContent = "Open this page in Chrome or Edge.";
  }
  show();
  return { show };
}
