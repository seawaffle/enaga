/* SPDX-License-Identifier: MIT */
/* The SmplTrek's panel, drawn in the page: every control where it sits on the unit, as smpltrek-re's emulator panel
 * places them (emulator/ui/stock.js, whose table this copies: the instrument 310 units wide and 351 high, each
 * control by its centre, y measured on a 365-high drawing, so TOP shifts it). Controls are real buttons; the panel
 * reports what the user does through the handlers given to EnagaPanel.build, by the key numbers of Enaga's debug
 * port (enaga_key; tools/screen/debug_port.js KEYS) and encoder indices 0-4 (A-D, VALUE). */
(function (root) {
  "use strict";

  const WIDTH = 310, HEIGHT = 351, TOP = -14;
  /* key number, x, y, face, F-key name, the SmplTrek's name for it */
  const FKEYS = [
    [19, 98, 174, "F1", "FUNC"], [26, 135, 174, "F2", "REC"], [20, 172, 174, "F3", "PROJECT"], [27, 209, 174, "F4", "HOME"],
    [22, 98, 200, "F5", "PLAY"], [29, 135, 200, "F6", "STOP"], [21, 172, 200, "F7", "MIXER"], [28, 209, 200, "F8", "EDIT"],
  ];
  const ARROWS = [[17, "▲", 50, 169, "Up"], [24, "◀", 31, 187, "Left"], [18, "▶", 69, 187, "Right"], [25, "▼", 50, 205, "Down"]];
  /* encoder index, push key, name, x, y */
  const KNOBS = [[0, 1, "A", 214, 98], [1, 0, "B", 245, 98], [2, 2, "C", 214, 137], [3, 3, "D", 245, 137], [4, 4, "VALUE", 286, 139]];

  function place(el, x, y, w, h) {
    el.style.left = (100 * x / WIDTH).toFixed(2) + "%";
    el.style.top = (100 * (y + TOP) / HEIGHT).toFixed(2) + "%";
    if (w) el.style.width = (100 * w / WIDTH).toFixed(2) + "%";
    if (h) el.style.height = (100 * h / HEIGHT).toFixed(2) + "%";
    return el;
  }

  function add(parent, tag, cls, x, y, w, h, text) {
    const el = document.createElement(tag);
    el.className = cls;
    if (text) el.textContent = text;
    parent.appendChild(place(el, x, y, w, h));
    return el;
  }

  /* panel: the element (holding the screen well); on: { key(number, down), turn(index, detents), pad(index, down),
   * and optionally volume: { level (0-1), set(level) } for a VOL knob the page's own sound follows } */
  function build(panel, on) {
    const buttons = new Map();               /* key number -> its button, for the keyboard's highlight */
    const pads = [];
    const pointers = [];                     /* encoder index -> turns its pointer by detents, sending nothing */

    function key(el, number, name) {
      el.dataset.key = number;
      el.setAttribute("aria-label", name);
      el.title = name;
      el.addEventListener("pointerdown", (e) => {
        e.preventDefault();
        el.setPointerCapture(e.pointerId);
        on.key(number, true);
      });
      for (const t of ["pointerup", "pointercancel", "lostpointercapture"]) el.addEventListener(t, () => on.key(number, false));
      el.addEventListener("keydown", (e) => { if ((e.key === " " || e.key === "Enter") && !e.repeat) { e.preventDefault(); on.key(number, true); } });
      el.addEventListener("keyup", (e) => { if (e.key === " " || e.key === "Enter") on.key(number, false); });
      buttons.set(number, el);
      return el;
    }

    /* drawn for orientation only */
    for (const [name, x] of [["IN", 27], ["SYNC", 53], ["OUT", 79]]) {
      add(panel, "span", "print", x, 41, 0, 0, name);
      add(panel, "span", "jack", x, 51, 9, 7.6);
    }
    for (const y of [72, 82, 92]) add(panel, "span", "slot", 53, y, 62, 6.5);
    for (const [name, x] of [["L", 34], ["R", 80]]) {
      add(panel, "span", "print", x, 118, 0, 0, name);
      add(panel, "span", "knob inert", x, 131, 13, 13).title = "Input gain " + name + " (on the unit only)";
    }
    add(panel, "span", "knob inert small", 262, 47, 11, 11).title = "Microphone gain (on the unit only)";
    add(panel, "span", "jack", 285, 45, 8, 6.8).title = "Microphone";
    add(panel, "span", "print", 286, 82, 0, 0, "VOL");
    if (on.volume) volume(add(panel, "button", "knob", 286, 98, 15, 15), on.volume);
    else add(panel, "span", "knob inert", 286, 98, 15, 15).title = "VOL (on the unit only)";
    add(panel, "span", "well", 50, 187, 62, 62);
    add(panel, "span", "frame", 98, 177, 36, 26);
    add(panel, "span", "frame round", 263, 185, 62, 40);
    add(panel, "span", "frame", 229.5, 115, 62, 80);

    key(add(panel, "button", "key pill", 132, 153, 22, 7), 8, "Selection left");
    key(add(panel, "button", "key pill", 166, 153, 22, 7), 9, "Selection right");
    for (const [number, face, x, y, name] of ARROWS) key(add(panel, "button", "arrow", x, y, 17, 14, face), number, name);
    for (const [number, x, y, face, unit] of FKEYS) {
      key(add(panel, "button", "key" + (unit === "HOME" ? " home" : ""), x, y, 28, 13, face), number, face + " (" + unit + " on the SmplTrek)");
      add(panel, "span", "print", x, y + 11, 0, 0, unit);
    }
    key(add(panel, "button", "key round", 248, 192, 21, 21, "CLR"), 30, "CLR");
    key(add(panel, "button", "key round", 278, 178, 21, 21, "OK"), 23, "OK");

    for (const [index, push, name, x, y] of KNOBS) {
      add(panel, "span", "print", name === "VALUE" ? x : x - 9, name === "VALUE" ? y - 15 : y - 13, 0, 0, name);
      knob(add(panel, "button", "knob" + (name === "VALUE" ? " ring" : ""), x, y, name === "VALUE" ? 15 : 13, name === "VALUE" ? 15 : 13), index, push, name);
    }

    for (let i = 0; i < 16; i++)
      key(add(panel, "button", "step", 30 + 35.6 * (i % 8), i < 8 ? 231 : 262, 23, 23, String(i + 1)), 32 + i, "STEP " + (i + 1));

    key(add(panel, "button", "octave", 17, 299, 13, 15), 16, "Octave left");
    key(add(panel, "button", "octave right", 293, 299, 13, 15), 31, "Octave right");
    for (let i = 0; i < 15; i++) {             /* seven above, eight below, staggered like a keyboard */
      const upper = i % 2 === 1;
      const el = add(panel, "button", "pad", (upper ? 46 : 28) + 35.6 * (i >> 1), upper ? 299 : 339, 27, 26);
      el.setAttribute("aria-label", "Pad " + (i + 1));
      el.title = "Pad " + (i + 1);
      el.addEventListener("pointerdown", (e) => { e.preventDefault(); el.setPointerCapture(e.pointerId); el.classList.add("down"); on.pad(i, true); });
      for (const t of ["pointerup", "pointercancel"]) el.addEventListener(t, () => { el.classList.remove("down"); on.pad(i, false); });
      el.addEventListener("keydown", (e) => { if ((e.key === " " || e.key === "Enter") && !e.repeat) { e.preventDefault(); el.classList.add("down"); on.pad(i, true); } });
      el.addEventListener("keyup", (e) => { if (e.key === " " || e.key === "Enter") { el.classList.remove("down"); on.pad(i, false); } });
      pads.push(el);
    }

    /* A knob turns by dragging up or down (a detent each 12 px) or by the wheel; a click without a drag pushes it. */
    function knob(el, index, push, name) {
      el.setAttribute("aria-label", name + ": drag up or down, or scroll, to turn; click to push");
      el.title = name;
      const pointer = document.createElement("i");
      el.appendChild(pointer);
      let angle = 0, origin = null, moved = false, wheel = 0;
      const rotate = (detents) => {
        angle += 30 * detents;
        pointer.style.transform = "rotate(" + angle + "deg)";
      };
      const step = (detents) => {
        if (!detents) return;
        rotate(detents);
        on.turn(index, detents);
      };
      pointers[index] = rotate;
      el.addEventListener("pointerdown", (e) => { e.preventDefault(); el.setPointerCapture(e.pointerId); origin = e.clientY; moved = false; });
      el.addEventListener("pointermove", (e) => {
        if (origin === null) return;
        const detents = Math.trunc((origin - e.clientY) / 12);
        if (detents) { moved = true; origin -= detents * 12; step(detents); }
      });
      el.addEventListener("pointerup", () => {
        if (origin !== null && !moved) { on.key(push, true); setTimeout(() => on.key(push, false), 120); }
        origin = null;
      });
      el.addEventListener("pointercancel", () => { origin = null; });
      el.addEventListener("wheel", (e) => {
        e.preventDefault();
        wheel += e.deltaY;
        const detents = Math.trunc(wheel / 50);
        if (detents) { wheel -= detents * 50; step(-detents); }
      }, { passive: false });
      el.addEventListener("keydown", (e) => {
        if (e.key === "ArrowUp" || e.key === "ArrowRight") { e.preventDefault(); e.stopPropagation(); step(1); }
        else if (e.key === "ArrowDown" || e.key === "ArrowLeft") { e.preventDefault(); e.stopPropagation(); step(-1); }
        else if ((e.key === " " || e.key === "Enter") && !e.repeat) { e.preventDefault(); on.key(push, true); setTimeout(() => on.key(push, false), 120); }
      });
      buttons.set(push, el);
    }

    /* The VOL knob, for a page making its own sound: from 0 to 1 in twentieths (a step each 6 px dragged or each
     * notch scrolled), the pointer from 7 to 5 o'clock. Nothing goes to the app: the unit's VOL is analogue too. */
    function volume(el, v) {
      el.setAttribute("role", "slider");
      el.setAttribute("aria-label", "Volume: drag up or down, or scroll");
      el.setAttribute("aria-valuemin", "0");
      el.setAttribute("aria-valuemax", "100");
      const pointer = document.createElement("i");
      el.appendChild(pointer);
      let level = Math.min(1, Math.max(0, v.level)), origin = null, wheel = 0;
      const show = () => {
        pointer.style.transform = "rotate(" + (270 * level - 135) + "deg)";
        el.setAttribute("aria-valuenow", String(Math.round(level * 100)));
        el.title = "Volume " + Math.round(level * 100) + "%";
      };
      const step = (steps) => {
        const next = Math.min(20, Math.max(0, Math.round(level * 20) + steps)) / 20;
        if (next === level) return;
        level = next;
        show();
        v.set(level);
      };
      el.addEventListener("pointerdown", (e) => { e.preventDefault(); el.setPointerCapture(e.pointerId); origin = e.clientY; });
      el.addEventListener("pointermove", (e) => {
        if (origin === null) return;
        const steps = Math.trunc((origin - e.clientY) / 6);
        if (steps) { origin -= steps * 6; step(steps); }
      });
      el.addEventListener("pointerup", () => { origin = null; });
      el.addEventListener("pointercancel", () => { origin = null; });
      el.addEventListener("wheel", (e) => {
        e.preventDefault();
        wheel += e.deltaY;
        const steps = Math.trunc(wheel / 50);
        if (steps) { wheel -= steps * 50; step(-steps); }
      }, { passive: false });
      el.addEventListener("keydown", (e) => {
        if (e.key === "ArrowUp" || e.key === "ArrowRight") { e.preventDefault(); e.stopPropagation(); step(1); }
        else if (e.key === "ArrowDown" || e.key === "ArrowLeft") { e.preventDefault(); e.stopPropagation(); step(-1); }
      });
      show();
    }

    let knobCounts = null;                   /* the unit's knob counts last reported */
    return {
      /* shows a key as held (the keyboard's presses too) */
      held(number, down) { const el = buttons.get(number); if (el) el.classList.toggle("down", down); },
      releaseAll() { for (const el of buttons.values()) el.classList.remove("down"); for (const el of pads) el.classList.remove("down"); },
      /* What is held on the unit itself (the debug port's INPUT): those keys and pads marked, apart from the page's
       * own presses, and each knob's pointer turned by the detents since the last report. null clears it all. */
      unit(input) {
        for (const [number, el] of buttons) el.classList.toggle("unit", !!input && input.keys.includes(number));
        pads.forEach((el, i) => el.classList.toggle("unit", !!input && input.pads.includes(i)));
        if (!input) { knobCounts = null; return; }
        if (knobCounts)
          input.knobs.forEach((count, i) => {
            const detents = ((count - knobCounts[i] + 8192) & 0x3FFF) - 8192;   /* 14 bits, wrapping */
            if (detents && pointers[i]) pointers[i](detents);
          });
        knobCounts = input.knobs;
      },
    };
  }

  /* The checkbox that doubles the screen's size (connect.css .panel.big), kept for both pages. It gives up the focus, as
   * the pages leave the keyboard to a focused input. */
  function bigScreen(panel, box) {
    const apply = () => panel.classList.toggle("big", box.checked);
    try { box.checked = localStorage.getItem("bigScreen") === "1"; } catch (e) { box.checked = false; }
    apply();
    box.addEventListener("change", () => {
      try { localStorage.setItem("bigScreen", box.checked ? "1" : "0"); } catch (e) { /* not kept: still switched */ }
      apply();
      box.blur();
    });
  }

  /* Screen only: the screen alone on black, as large as the window allows (connect.css .screen-only). The screen's
   * well moves into a layer over the page and back: the panel is a size container, which would keep a fixed child
   * inside it. Esc or the corner button ends it; the keyboard plays on meanwhile. */
  function screenOnly(panel, button) {
    const well = panel.querySelector(".screen-well");
    const layer = document.createElement("div");
    layer.className = "screen-only";
    layer.hidden = true;
    const close = document.createElement("button");
    close.type = "button";
    close.className = "screen-only-close";
    close.textContent = "\u00d7";
    close.title = "Back to the page (Esc)";
    close.setAttribute("aria-label", close.title);
    layer.appendChild(close);
    document.body.appendChild(layer);
    /* the panel's state follows the screen out, so its note ("Press Start") hides as it does on the panel */
    const follow = () => { if (panel.dataset.state) layer.dataset.state = panel.dataset.state; else delete layer.dataset.state; };
    new MutationObserver(follow).observe(panel, { attributes: true, attributeFilter: ["data-state"] });
    follow();
    let idle = 0;
    const wake = () => {                     /* the close button and the pointer show while the mouse moves */
      layer.classList.add("awake");
      clearTimeout(idle);
      idle = setTimeout(() => layer.classList.remove("awake"), 2000);
    };
    const open = () => {
      layer.insertBefore(well, close);
      layer.hidden = false;
      document.documentElement.classList.add("screen-only-on");
      button.blur();
      wake();
    };
    const shut = () => {
      if (layer.hidden) return;
      panel.insertBefore(well, panel.firstChild);
      layer.hidden = true;
      document.documentElement.classList.remove("screen-only-on");
    };
    button.addEventListener("click", open);
    close.addEventListener("click", shut);
    layer.addEventListener("pointermove", wake);
    window.addEventListener("keydown", (e) => { if (e.key === "Escape") shut(); });
  }

  root.EnagaPanel = { build, bigScreen, screenOnly, FKEYS, KNOBS };
})(typeof self !== "undefined" ? self : this);
