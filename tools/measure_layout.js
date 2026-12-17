// Measures every control of the approved HTML mockup (1280x866 panel) and
// writes tools/mockup-layout.json, which tools/gen_layout.py turns into
// source/ui/LayoutData.h.
//
//   node tools/measure_layout.js path/to/transmorphiq-mockup.html
//
// The mockup builds its controls in script; a few attributes are added to a
// copy of it (data-p on knobs, switches and toggles) so each can be named.
const fs = require("fs");
const path = require("path");
const os = require("os");
const { chromium } = require("playwright");

(async () => {
  const src = fs.readFileSync(process.argv[2], "utf8")
    .replace('const el = document.createElement("div"); el.className = "ctl";',
             'const el = document.createElement("div"); el.className = "ctl"; el.dataset.p = spec.p;')
    .replace('const g = document.createElement("div"); g.className = "seg " + cls; g.setAttribute("role", "group");',
             'const g = document.createElement("div"); g.className = "seg " + cls; g.setAttribute("role", "group"); g.dataset.p = p;')
    .replace('const b = document.createElement("button"); b.type = "button"; b.className = "tog " + cls; b.textContent = label;',
             'const b = document.createElement("button"); b.type = "button"; b.className = "tog " + cls; b.textContent = label; b.dataset.p = p;');
  const tmp = path.join(fs.mkdtempSync(path.join(os.tmpdir(), "tmq-")), "mockup.html");
  fs.writeFileSync(tmp, src);

  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 1400, height: 1000 } });
  await page.emulateMedia({ reducedMotion: "reduce" });
  await page.goto("file://" + tmp);
  await page.evaluate(() => document.fonts.ready);
  await page.waitForTimeout(500);

  const data = await page.evaluate(() => {
    const root = document.getElementById("plugin").getBoundingClientRect();
    const r = el => { const b = el.getBoundingClientRect(); return [b.left - root.left, b.top - root.top, b.width, b.height].map(v => Math.round(v * 10) / 10); };
    const items = [];
    const add = (kind, p, el, extra = {}) => items.push({ kind, p, r: r(el), ...extra });

    document.querySelectorAll(".ctl[data-p]").forEach(c => add("knob", c.dataset.p, c, { k: r(c.querySelector(".knob")) }));
    document.querySelectorAll(".seg[data-p]").forEach(s => add("seg", s.dataset.p, s, { n: s.children.length, b: [...s.children].map(r) }));
    document.querySelectorAll(".tog[data-p]").forEach(t => add("tog", t.dataset.p, t));
    document.querySelectorAll(".strip").forEach((s, i) => {
      const h = s.querySelector("h3");
      add("strip", String(i), s, { h: r(h) });
      const num = h.querySelector(".num"), rng = h.querySelector(".rng");
      if (num) add("stripNum", String(i), num);
      if (rng) add("stripRange", String(i), rng);
      const pl = s.querySelector(".plate"); if (pl) add("plate", String(i), pl);
      const g = s.querySelector(".grm"); if (g) add("grm", String(i), g);
      const gc = s.querySelector(".gr-cap"); if (gc) add("grcap", String(i), gc);
    });
    document.querySelectorAll(".drawer .grp").forEach((g, i) => {
      add("grp", String(i), g);
      add("grpTitle", String(i), g.querySelector("h4"));
    });
    const chain = document.querySelector(".chain"); add("chain", "chain", chain);
    add("chainLabel", "chainLabel", chain.previousElementSibling);
    document.querySelectorAll(".scope").forEach((s, i) => add("scope", String(i), s));
    document.querySelectorAll(".charnote").forEach((s, i) => add("charnote", String(i), s));
    document.querySelectorAll(".meter").forEach((m, i) => add("meter", i ? "out" : "in", m));
    for (const [k, sel] of [["screen", "#screen"], ["deck", "#deck"], ["drawer", "#drawer"], ["head", ".head"], ["brand", ".brand"],
                            ["prevPreset", "#prevPreset"], ["presetLcd", "#presetLcd"], ["nextPreset", "#nextPreset"], ["abSeg", "#abSeg"],
                            ["abCopy", "#abCopy"], ["osLabel", ".oswrap .lbl"], ["osFilter", "#osFilter"], ["bypassBtn", "#bypassBtn"],
                            ["legend", ".legend"]])
      add("named", k, document.querySelector(sel));
    // The focus switch of the Character Scope (built without a parameter).
    const scopeSeg = document.querySelectorAll(".drawer .grp")[2].querySelector(".seg");
    add("seg", "focus", scopeSeg, { n: scopeSeg.children.length, b: [...scopeSeg.children].map(r) });
    return { width: 1280, height: 866, items };
  });
  fs.writeFileSync(path.join(__dirname, "mockup-layout.json"), JSON.stringify(data, null, 1));
  console.log(`measured ${data.items.length} items`);
  await browser.close();
})();
