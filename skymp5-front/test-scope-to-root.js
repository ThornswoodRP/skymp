// Thornswood #9833: no stylesheet of this interface may style a panel that
// stands beside it on the page. Run after `yarn install`: every stylesheet is
// compiled the way webpack.config.ts does it, and every rule left must hold to
// what is inside #root. main.scss is the page itself and is not looked at.
const fs = require("node:fs");
const path = require("node:path");
const postcss = require("postcss");
const sass = require("sass");
const { scopeToRoot, ROOT } = require("./scope-to-root");

let failed = 0;
function check(name, ok) {
  console.log((ok ? "PASS " : "FAIL ") + name);
  if (!ok) failed++;
}

function sheets(dir) {
  return fs.readdirSync(dir, { withFileTypes: true }).flatMap((entry) => {
    const file = path.join(dir, entry.name);
    if (entry.isDirectory()) return sheets(file);
    return /\.(scss|css)$/.test(entry.name) ? [file] : [];
  });
}

const src = path.join(__dirname, "src");
const files = sheets(src).filter((file) => path.relative(src, file) !== "main.scss");
check(`the stylesheets are found (${files.length})`, files.length > 5);
check("none is plain css, which would pass by the scope", files.every((file) => file.endsWith(".scss")));

const loose = [];
let rules = 0;
let steps = 0;
for (const file of files) {
  const css = scopeToRoot(sass.compile(file).css);
  postcss.parse(css).walkRules((rule) => {
    if (rule.parent.type === "atrule" && /keyframes$/i.test(rule.parent.name)) {
      steps++;
      if (rule.selector.includes(ROOT)) loose.push(`${path.relative(src, file)}: animation step ${rule.selector}`);
      return;
    }
    rules++;
    for (const one of rule.selectors) {
      if (!one.startsWith(`${ROOT} `)) loose.push(`${path.relative(src, file)}: ${one}`);
    }
  });
}
check(`every rule stays inside #root (${rules} rules, ${steps} animation steps)` + (loose.length ? ": " + loose.join(" | ") : ""), rules > 100 && !loose.length);

const config = fs.readFileSync(path.join(__dirname, "webpack.config.ts"), "utf8");
const chains = config.match(/use: \["style-loader".*\]/g) || [];
check("the build runs it on every stylesheet but the page's own",
  chains.length === 3 &&
  /include: PAGE_STYLES,\s*use: \["style-loader", "css-loader", "sass-loader"\]/.test(config) &&
  /exclude: PAGE_STYLES,\s*use: \["style-loader", "css-loader", path\.resolve\(__dirname, "scope-to-root\.js"\), "sass-loader"\]/.test(config) &&
  /PAGE_STYLES = path\.resolve\(__dirname, "src\/main\.scss"\)/.test(config));

process.exit(failed ? 1 : 0);
