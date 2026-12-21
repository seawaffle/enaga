/* SPDX-License-Identifier: MIT */
/* The light/dark choice for the site's plain pages, shared with the Docusaurus pages: the same localStorage key
 * ("theme", "light" or "dark"), else the system's setting. Loaded in <head>, so the page never flashes the wrong
 * theme; the header's .theme-toggle button switches it. */
(function () {
  "use strict";
  const root = document.documentElement;
  function stored() {
    try { const t = localStorage.getItem("theme"); return t === "light" || t === "dark" ? t : null; } catch (e) { return null; }
  }
  function system() {
    return window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches ? "dark" : "light";
  }
  function apply(theme) {
    root.dataset.theme = theme;
    const b = document.querySelector(".theme-toggle");
    if (b) b.setAttribute("aria-label", theme === "dark" ? "Switch to light mode" : "Switch to dark mode");
  }
  apply(stored() || system());
  if (window.matchMedia) {
    window.matchMedia("(prefers-color-scheme: dark)").addEventListener("change", () => { if (!stored()) apply(system()); });
  }
  document.addEventListener("DOMContentLoaded", () => {
    const b = document.querySelector(".theme-toggle");
    if (!b) return;
    apply(root.dataset.theme);
    b.addEventListener("click", () => {
      const next = root.dataset.theme === "dark" ? "light" : "dark";
      try { localStorage.setItem("theme", next); } catch (e) { /* not kept: still switched */ }
      apply(next);
    });
  });

  /* The screen's colour on the Try and Connect pages: grey, or the unit's own yellow (tools/video.py --yellow, the
   * same YELLOW), kept in localStorage ("screen": "yellow" or "grey"). rgb(grey) gives a pixel of grey 0-15. */
  const YELLOW = [230, 255, 66];           /* the median of 133 photos of a lit unit (hue 68) */
  window.EnagaScreen = {
    yellow() { try { return localStorage.getItem("screen") === "yellow"; } catch (e) { return false; } },
    setYellow(on) { try { localStorage.setItem("screen", on ? "yellow" : "grey"); } catch (e) { /* not kept */ } },
    tint() { return this.yellow() ? YELLOW.map((v) => v / 255) : [1, 1, 1]; },
  };
})();
