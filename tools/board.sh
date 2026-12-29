#!/bin/bash
# The project board (needs gh with the `project` scope). One small query per call: don't loop it.
#   list [column]                              show <B7>
#   new <column> <P0|P1|P2> <XS|S|M|L|XL> <title> [body-file]      (the next id is added to the title)
#   move <B7> <column>
set -euo pipefail
OWNER=stephenlyons18; NUM=4
items() { gh project item-list $NUM --owner $OWNER --limit 200 --format json; }
gh_jq() { node -e '
  const j = JSON.parse(require("fs").readFileSync(0, "utf8")), [mode, a] = process.argv.slice(1), t = i => i.title || "";
  const one = () => { const i = j.items.find(i => t(i).startsWith(a + " — ")); if (!i) { console.error("no card " + a); process.exit(1); } return i; };
  if (mode === "list") for (const i of j.items) { if (!a || (i.status || "").toLowerCase() === a.toLowerCase()) console.log([(i.status || "-").padEnd(11), i.priority || "--", (i.size || "-").padEnd(2), t(i)].join("  ")); }
  if (mode === "show") { const i = one(); console.log(t(i) + "\n" + [i.status, i.priority, i.size].join(" / ") + "\n\n" + (i.content.body || "")); }
  if (mode === "id") console.log(one().id);
  if (mode === "next") console.log("B" + (Math.max(0, ...j.items.map(i => +(/^B(\d+) /.exec(t(i)) || [0, 0])[1])) + 1));
  if (mode === "option") { const [f, o] = a.split("="); const x = j.fields.find(x => x.name === f), y = x.options.find(y => y.name.toLowerCase() === o.toLowerCase()); if (!y) { console.error("no " + a); process.exit(1); } console.log(x.id + " " + y.id); }
' "$@"; }
item() { items | gh_jq id "$1"; }
setf() {  # <item id> <Field=Option>...
  local id=$1 fields project f o; shift
  fields=$(gh project field-list $NUM --owner $OWNER --format json); project=$(gh project view $NUM --owner $OWNER --format json --jq .id)
  for a in "$@"; do read -r f o < <(gh_jq option "$a" <<<"$fields"); gh project item-edit --id "$id" --project-id "$project" --field-id "$f" --single-select-option-id "$o" >/dev/null; done
}
case ${1:-} in
  list) items | gh_jq list "${2:-}" ;;
  show) items | gh_jq show "$2" ;;
  move) setf "$(item "$2")" "Status=$3"; echo "$2 -> $3" ;;
  new)  n=$(items | gh_jq next); body=""; [ -z "${6:-}" ] || body=$(cat "$6")
        id=$(gh project item-create $NUM --owner $OWNER --title "$n — $5" --body "$body" --format json --jq .id)
        setf "$id" "Status=$2" "Priority=$3" "Size=$4"; echo "$n" ;;
  *) sed -n '2,6p' "$0"; exit 2 ;;
esac
