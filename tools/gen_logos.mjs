import fs from "node:fs";
import { Resvg } from "@resvg/resvg-js";
import path from "node:path";
import { fileURLToPath } from "node:url";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const SRC = path.join(HERE, "icon-src");
const OUT = path.join(HERE, "..", "src", "ui_logos.h");
const WHITE = "#eef3fa";

// name, source file, monochrome tint (null keeps original colors), render height
const LOGOS = [
  ["win", "win.svg", null, 256],
  ["android", "android.svg", null, 256],
  ["linux", "linux.svg", null, 256],
  ["ios", "ios.svg", WHITE, 256],
  ["recovery", "recovery.png", null, 0],
  ["fastboot", "flash.svg", WHITE, 256],
  ["fastbootd", "flash.svg", "#ffb02e", 256],
  ["edl", "download.svg", WHITE, 256],
  ["restart", "restart.svg", WHITE, 256],
  ["power", "power.svg", WHITE, 256],
  ["cog", "cog.svg", WHITE, 256],
  ["back", "back.svg", WHITE, 256],
];

function renderSvg(text, height, tint) {
  let svg = text;
  if (tint) {
    if (svg.includes("currentColor")) svg = svg.split("currentColor").join(tint);
    else svg = svg.replace(/<path /g, `<path fill="${tint}" `);
  }
  const r = new Resvg(svg, { fitTo: { mode: "height", value: height }, background: "rgba(0,0,0,0)" });
  return r.render().asPng();
}

const parts = [];
const names = [];
for (const [name, file, tint, h] of LOGOS) {
  const p = `${SRC}/${file}`;
  const raw = fs.readFileSync(p);
  let png;
  if (file.endsWith(".svg")) png = renderSvg(raw.toString("utf8"), h || 512, tint);
  else png = raw;
  names.push(name);
  console.log(name, png.length);
  const bytes = [...png];
  const lines = [];
  for (let i = 0; i < bytes.length; i += 20) lines.push("    " + bytes.slice(i, i + 20).join(",") + ",");
  parts.push(`static const unsigned char px_logo_${name}_png[] = {\n${lines.join("\n")}\n};\nstatic const int px_logo_${name}_len = sizeof(px_logo_${name}_png);`);
}

const table = `enum { ${names.map((n, i) => `LOGO_${n.toUpperCase()} = ${i}`).join(", ")}, LOGO_COUNT };

static const unsigned char *const px_logo_png[LOGO_COUNT] = {
${names.map((n) => `    px_logo_${n}_png,`).join("\n")}
};
static const int px_logo_len[LOGO_COUNT] = {
${names.map((n) => `    px_logo_${n}_len,`).join("\n")}
};
`;

const head = `/* Auto-generated icon assets (see tools/gen_logos.mjs). Do not edit. */
#ifndef UI_LOGOS_H
#define UI_LOGOS_H

${parts.join("\n\n")}

${table}
#endif
`;
fs.writeFileSync(OUT, head);
console.log("wrote", OUT, head.length, "bytes");
