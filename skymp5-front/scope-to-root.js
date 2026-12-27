// Thornswood #9833: this interface's styles reach this interface only.
//
// The page has two halves: this React interface inside #root, and every panel
// of Thornswood, added to <body> beside it. A stylesheet knows nothing of
// that, so .btn here made every button of the notice board, the stalls and the
// ships 50px square with 20px around it, and .frame, .checkbox, .container,
// .placeholder and .perks waited for a panel to use the same everyday word.
//
// This runs after sass on every stylesheet but main.scss, which is the page
// itself. :where() adds nothing to a rule's weight, so the rules of this
// interface keep the order they have among themselves and against Thornswood's
// own chat styles, which reach in here on purpose.
const postcss = require("postcss");

const ROOT = ":where(#root)";

function scopeToRoot(css) {
  const sheet = postcss.parse(css);
  sheet.walkRules((rule) => {
    // The steps of an animation (from, to, 50%) are not selectors.
    if (rule.parent.type === "atrule" && /keyframes$/i.test(rule.parent.name)) {
      return;
    }
    rule.selectors = rule.selectors.map((selector) => `${ROOT} ${selector}`);
  });
  return sheet.toString();
}

module.exports = function (css) {
  return scopeToRoot(css);
};
module.exports.scopeToRoot = scopeToRoot;
module.exports.ROOT = ROOT;
