/* SPDX-License-Identifier: MIT */
/* The Apps page: builds/index.json (tools/catalogue.py: apps their authors publish on GitHub, not reviewed) as a
 * list. For the chosen release of Enaga, an app it runs on can be downloaded from its author's release, or sent to
 * the unit (shared/unit.js) to try or install from the page's copy, checked against the index's size and SHA-256
 * first. Sending apps needs debug protocol 7 (Enaga after 0.4.0). Connected to an Enaga with debug protocol 9, the
 * page asks which apps are installed (APPS: each one's folder and its package's CRC) and marks each listed app as
 * installed and up to date, or as a different build from the one here (its CRC differs from the build for that
 * Enaga: which is newer, the CRC can't say, so the page doesn't either). */
(function () {
  "use strict";
  const $ = (id) => document.getElementById(id);
  let index = null, filter = "", busy = false;
  let installed = null;                        /* folder -> package CRC on the unit (null: not known) */
  const rows = [];

  function say(text) { $("message").textContent = text || ""; }
  const unit = new window.EnagaUnit({ say, lost: offline });

  const release = () => $("release").value;
  const kindName = { instrument: "Instrument", tool: "Tool", game: "Game", example: "Example" };

  /* ---- the list ---- */
  async function load() {
    try {
      const r = await fetch("builds/index.json", { cache: "no-cache" });
      if (!r.ok) throw new Error(r.status);
      index = await r.json();
    } catch (e) {
      $("list").innerHTML = "";
      const li = document.createElement("li");
      li.className = "empty";
      li.textContent = "The list of apps isn't available just now. Try again later, or get apps from the Releases page on GitHub.";
      $("list").appendChild(li);
      return;
    }
    const select = $("release");
    for (const v of index.releases.slice().reverse()) {
      const o = document.createElement("option");
      o.value = o.textContent = v;
      select.appendChild(o);
    }
    $("list").innerHTML = "";
    for (const app of index.apps) rows.push(row(app));
    if (!index.apps.length) {
      const li = document.createElement("li");
      li.className = "empty";
      li.textContent = "No apps are published for these releases of Enaga yet.";
      $("list").appendChild(li);
    }
    document.querySelectorAll(".filters button[data-kind]").forEach((b) => {   /* only the kinds there are */
      b.hidden = !!b.dataset.kind && !index.apps.some((a) => a.kind === b.dataset.kind);
    });
    update();
  }

  function row(app) {
    const li = $("row").content.firstElementChild.cloneNode(true);
    const q = (s) => li.querySelector(s);
    const shot = q(".shot");
    if (app.screen) { shot.src = "builds/" + app.screen; shot.alt = app.name + " on the unit's screen"; }
    else shot.classList.add("none");
    q(".name").textContent = app.name;
    q(".kind").textContent = kindName[app.kind] || app.kind;
    const author = q(".author");
    author.textContent = app.author;
    if (app.author_url) author.href = app.author_url; else author.removeAttribute("href");
    q(".source").href = app.source;
    if (app.documentation) { q(".docs").hidden = false; q(".docs a").href = app.documentation; }
    q(".version").textContent = app.version;
    q(".licence").textContent = app.licence ? app.licence + " licence" : "no licence given";
    q(".unreviewed").hidden = !!app.own;
    q(".summary").textContent = app.summary;
    q(".description").textContent = app.description;
    const data = app.files || [];
    if (data.length) {
      const bytes = data.reduce((n, f) => n + f.size, 0);
      q(".datafiles").hidden = false;
      q(".datafiles").textContent = "With " + data.length + (data.length === 1 ? " data file" : " data files") + " (" +
        (bytes >= 1048576 ? (bytes / 1048576).toFixed(1) + " MB" : Math.ceil(bytes / 1024) + " KB") +
        "), written to /ENAGA/DATA/" + app.folder + " on Install. Files already there are kept.";
    }
    if (app.web) {                             /* a module for the Try page (tools/web.py) */
      q(".web").hidden = false;
      q(".web").href = "../try/?app=" + encodeURIComponent(app.folder);
    }
    q(".install").onclick = () => send(app, li, true);
    q(".try").onclick = () => send(app, li, false);
    $("list").appendChild(li);
    return { app, li };
  }

  /* buttons, links and filters for the chosen release and the unit */
  function update() {
    const v = release();
    for (const { app, li } of rows) {
      const build = app.builds[v];
      li.hidden = !!filter && app.kind !== filter;
      const dl = li.querySelector(".download");
      if (build) {
        dl.href = app.download;
        dl.removeAttribute("aria-disabled");
        dl.textContent = "Download " + app.folder + ".ENA";
        dl.title = "For Enaga " + v + ": copy it to /ENAGA/APPS/" + app.folder + "/ on the card";
      } else {
        dl.removeAttribute("href");
        dl.setAttribute("aria-disabled", "true");
        dl.textContent = "Not for Enaga " + v;
        dl.title = "";
      }
      const sendable = !busy && !!build;
      li.querySelector(".install").disabled = !sendable;
      li.querySelector(".try").disabled = !sendable;
      const note = li.querySelector(".installed"), there = installed && installed[app.folder.toUpperCase()];
      const ours = there !== undefined && there !== null ? there : null, unitBuild = unit.client && app.builds[unit.version];
      note.hidden = !installed || there === undefined;
      note.classList.toggle("newer", !!(ours && unitBuild && unitBuild.crc32 && ours !== unitBuild.crc32));
      li.querySelector(".install").textContent = note.classList.contains("newer") ? "Replace" : "Install";
      if (!note.hidden) {
        if (!unitBuild) note.textContent = "Installed on the unit as " + app.folder + ".";
        else if (ours === null || !unitBuild.crc32) note.textContent = "Installed on the unit as " + app.folder + ".";
        else if (ours === unitBuild.crc32) note.textContent = "Installed on the unit, and up to date.";
        else note.textContent = "Installed on the unit, as a different build from this one (" + app.version + "). Replace installs this one.";
      }
    }
  }

  /* which apps the unit has (debug protocol 9), for the notes above */
  async function checkInstalled() {
    installed = null;
    if (!unit.client || unit.protocol < 9) { update(); return; }
    try {
      const list = await unit.client.apps();
      installed = {};
      for (const a of list) installed[a.folder.toUpperCase()] = a.crc;
    } catch (e) { installed = null; }
    if (installed && index) {
      const newer = rows.filter(({ app }) => {
        const b = app.builds[unit.version], c = installed[app.folder.toUpperCase()];
        return b && b.crc32 && c && c !== b.crc32;
      }).length;
      if (newer) say(newer === 1 ? "One app on the unit is a different build from the one here: it's marked below." :
                     newer + " apps on the unit are different builds from the ones here: they're marked below.");
    }
    update();
  }

  $("release").onchange = update;
  document.querySelectorAll(".filters button").forEach((b) => {
    b.onclick = () => {
      filter = b.dataset.kind;
      document.querySelectorAll(".filters button").forEach((x) => x.setAttribute("aria-pressed", String(x === b)));
      update();
    };
  });

  /* ---- the unit ---- */
  function online() {
    $("unitState").textContent = "Connected to Enaga " + unit.version + ".";
    $("connect").hidden = true;
    $("disconnect").hidden = false;
    if (index && index.releases.includes(unit.version)) { $("release").value = unit.version; update(); }
    if (unit.protocol < 7) say("The Enaga on this unit (" + unit.version + ") can't receive apps over USB. Download them and copy them to the card, or install a newer release of Enaga.");
    else if (index && !index.releases.includes(unit.version)) say("This page lists apps for Enaga " + index.releases.join(", ") + ", not " + unit.version + ". Install a newer release of Enaga, or get apps for yours from their authors' pages.");
    else checkInstalled();
  }
  function offline(why) {
    installed = null;
    update();
    $("unitState").textContent = "Not connected.";
    $("connect").hidden = false;
    $("disconnect").hidden = true;
    say(why);
  }
  async function connect() {
    say("");
    if (await unit.connect()) { online(); return true; }
    return false;
  }
  $("connect").onclick = connect;
  $("disconnect").onclick = () => unit.disconnect();

  async function sha256(bytes) {
    const hash = await crypto.subtle.digest("SHA-256", bytes);
    return Array.from(new Uint8Array(hash), (b) => b.toString(16).padStart(2, "0")).join("");
  }

  async function send(app, li, install) {
    if (busy) return;
    if (!unit.client && !(await connect())) return;
    if (unit.protocol < 7) return;
    const v = unit.version, build = app.builds[v];
    const state = li.querySelector(".state"), bar = li.querySelector(".progress"), fill = bar.firstElementChild;
    if (!build) { state.textContent = app.name + " doesn't run on Enaga " + v + "."; return; }
    busy = true;
    update();
    state.textContent = "Fetching…";
    try {
      const r = await fetch("builds/" + build.file);
      if (!r.ok) throw new Error("the download failed (" + r.status + ")");
      const bytes = new Uint8Array(await r.arrayBuffer());
      if (bytes.length !== build.size || (await sha256(bytes)) !== build.sha256)
        throw new Error("the download doesn't match the catalogue; reload the page and try again");
      bar.hidden = false;
      const data = install ? (app.files || []) : [];
      if (data.length && unit.protocol < 8) throw new Error("this Enaga can't receive data files: copy them to /ENAGA/DATA/" + app.folder + " yourself");
      for (let i = 0; i < data.length; i++) {  /* those not on the card yet; the user's own copies stay */
        const f = data[i], path = "/ENAGA/DATA/" + app.folder + "/" + f.path;
        state.textContent = "Checking files (" + (i + 1) + " of " + data.length + ")…";
        if ((await unit.client.fileInfo(path)).there) continue;
        state.textContent = "Fetching " + f.path + "…";
        const got = await fetch("builds/" + f.file);
        if (!got.ok) throw new Error("the download of " + f.path + " failed (" + got.status + ")");
        const fileBytes = new Uint8Array(await got.arrayBuffer());
        if (fileBytes.length !== f.size || (await sha256(fileBytes)) !== f.sha256)
          throw new Error(f.path + " doesn't match the catalogue; reload the page and try again");
        state.textContent = "Sending " + f.path + " (" + (i + 1) + " of " + data.length + ")…";
        fill.style.width = "0";
        await unit.client.sendFile(fileBytes, path,
          { progress: (sent, total) => { fill.style.width = (100 * sent / total) + "%"; } });
      }
      state.textContent = "Sending…";
      fill.style.width = "0";
      await unit.client.sendApp(bytes, { folder: install ? app.folder : "", run: true,
        progress: (sent, total) => { fill.style.width = (100 * sent / total) + "%"; } });
      state.textContent = install ? "Installed as /ENAGA/APPS/" + app.folder + ", and running." :
                                    "Running on the unit until it's switched off.";
      if (install && installed) installed[app.folder.toUpperCase()] = build.crc32 || null;
    } catch (e) {
      state.textContent = app.name + " didn't start: " + window.EnagaUnit.plain(e);
    }
    bar.hidden = true;
    busy = false;
    update();
  }

  load();
})();
