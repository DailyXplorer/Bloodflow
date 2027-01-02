#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
mkdir -p "$dir/app/bin" "$dir/tools" "$dir/site/v1.0.10" "$dir/home"
export HOME="$dir/home" PATH="$dir/tools:$PATH"
unset XDG_CACHE_HOME
SITE="$dir/site/v1.0.10"
SHELF="$HOME/.cache/bloodflow/update"
DEB="Bloodflow-$(dpkg --print-architecture).deb"
HELPER="$dir/app/bin/bloodflow-update"

sed -e "s|^FEED = .*|FEED = \"file://$dir/site/latest.json\"|" -e "s|^DOWNLOADS = .*|DOWNLOADS = \"file://$dir/site\"|" \
  -e "s|^INSTALLED = .*|INSTALLED = \"$dir/app\"|" linux/bloodflow-update >"$HELPER"
printf '#!/bin/sh\necho "$1" >"%s/opened"\nexec sleep 8\n' "$dir" >"$dir/tools/xdg-open"
printf '#!/bin/sh\n[ ! -s "%s/refusal" ] || exit "$(cat "%s/refusal")"\n: >"%s/asked"\nwhile [ -e "%s/hold" ]; do sleep 0.05; done\nexec "$@"\n' "$dir" "$dir" "$dir" "$dir" >"$dir/tools/pkexec"
printf '#!/bin/sh\nfor last; do :; done\ncase "$last" in "%s"/*) exit 1 ;; esac\ncp "$last" "%s/installed"\n' "$SHELF" "$dir" >"$dir/tools/apt-get"
printf '#!/bin/sh\necho again >"%s/reopened"\n' "$dir" >"$dir/app/bin/bloodflow-gui"
chmod +x "$dir"/tools/* "$dir"/app/bin/*
echo 1.0.9 >"$dir/app/version"
printf 'a package%5000s\n' "" >"$dir/package"

make_key() {
  openssl ecparam -name prime256v1 -genkey -noout -out "$dir/$1.pem"
  openssl ec -in "$dir/$1.pem" -pubout -outform DER 2>/dev/null | tail -c 65 | od -An -v -tx1 | tr -d ' \n' >"$dir/$1.pub"
}
announce() { printf '{"tag_name":"%s","assets":[%s]}' "$1" "$2" >"$dir/site/latest.json"; }
sign_list() { UPDATE_KEY="$(cat "$dir/$1.pem")" UPDATE_PUBLIC_KEY="$dir/$1.pub" python3 scripts/sign_update.py "$2" "$SITE/$DEB" >"$SITE/Bloodflow-update.txt"; }
publish() {
  cp "$dir/package" "$SITE/$DEB"
  sign_list ours 1.0.10
  announce v1.0.10 "$all"
}
fail() { echo "$1"; exit 1; }
ask() { "$HELPER" "$@" 2>"$dir/why" || true; }
expect() {
  local got
  got="$(ask "$1" | tail -1)"
  [ "$got" = "$2" ] || fail "$3: $1 said '$got', not '$2' ($(cat "$dir/why"))"
  [ -n "$got" ] || [ "$(wc -l <"$dir/why")" = 1 ] || fail "$3: not refused in one line"
}

both='{"name":"Bloodflow-amd64.deb"},{"name":"Bloodflow-arm64.deb"}'
all="$both,{\"name\":\"Bloodflow-update.txt\"}"
make_key ours
make_key theirs

expect check "" "no feed"
announce v1.0.10 "$all"
expect check "manual 1.0.10" "an app without a key"
cp "$dir/ours.pub" "$dir/app/update-key"
expect check "offer 1.0.10" "newer version"
announce v1.0.10 "$both"
expect check "manual 1.0.10" "a release without a signed list"
announce v1.1 "$all"
expect check "offer 1.1" "shorter version"
announce v1.0.9 "$all"
expect check none "same version"
announce v1.0.3 "$all"
expect check none "older version"
announce v1.0.10 '{"name":"Bloodflow.dmg"}'
expect check none "a release without a package"
announce 'v1.0.10 x' "$all"
expect check "" "odd version"
echo '[]' >"$dir/site/latest.json"
expect check "" "odd feed"
announce v1.0.10 "$all"
mv "$dir/app/version" "$dir/version"
expect check "" "own version unknown"
mv "$dir/version" "$dir/app/version"
mv "$dir/app" "$dir/elsewhere"
[ "$("$dir/elsewhere/bin/bloodflow-update" check)" = "manual 1.0.10" ] || fail "a copy outside the package offers to update itself"
mv "$dir/elsewhere" "$dir/app"

expect fetch "" "a missing list"
publish
sign_list theirs 1.0.10
expect fetch "" "a list signed with another key"
sign_list ours 1.0.11
expect fetch "" "the list of another version"
sign_list ours 1.0.10
sed -i '1s/$/ /' "$SITE/Bloodflow-update.txt"
expect fetch "" "a changed list"
publish
echo more >>"$SITE/$DEB"
case "$(ask fetch)" in *ready*) fail "a changed download was accepted" ;; esac
expect install "" "nothing downloaded"

publish
expect fetch "ready 1.0.10" "download"
expect check "ready 1.0.10" "downloaded already"
rm "${SITE:?}/${DEB:?}"
expect fetch "ready 1.0.10" "a second download"
echo 126 >"$dir/refusal"
expect install "ready 1.0.10" "no password given"
echo 127 >"$dir/refusal"
expect install "manual 1.0.10" "nobody can ask for the password"
[ ! -e "$dir/installed" ] || fail "installed without a password"
: >"$dir/refusal"

mkdir "$dir/planted"
cp "$SHELF/Bloodflow-update.txt" "$dir/planted/"
echo "another package" >"$dir/planted/$DEB"
[ -z "$(ask put-in "$dir/planted")" ] && [ ! -e "$dir/installed" ] || fail "the administrator's half installed a package nobody signed"
ln -sf "$SHELF/$DEB" "$dir/planted/$DEB"
[ -z "$(ask put-in "$dir/planted")" ] && [ ! -e "$dir/installed" ] || fail "the administrator's half followed a link"

sed "s|^LARGEST_PACKAGE = .*|LARGEST_PACKAGE = 4000|" "$HELPER" >"$dir/app/bin/short"
chmod +x "$dir/app/bin/short"
[ -z "$("$dir/app/bin/short" put-in "$SHELF" 2>/dev/null)" ] && [ ! -e "$dir/installed" ] || fail "the administrator's half did not check its own copy"

echo 1.0.11 >"$dir/app/version"
rm -f "$dir/asked"
expect install "" "an older version"
[ ! -e "$dir/asked" ] || fail "the password was asked for an older version"
[ -z "$(ask put-in "$SHELF")" ] && [ ! -e "$dir/installed" ] || fail "the administrator's half went back to an older version"
echo 1.0.9 >"$dir/app/version"

rm -f "$dir/asked"
touch "$dir/hold"
sh -c '"$1" install >/dev/null 2>&1 & while [ ! -e "$2" ]; do sleep 0.05; done' sh "$HELPER" "$dir/asked"
rm "$dir/hold"
for _ in $(seq 80); do [ -s "$dir/installed" ] && break; sleep 0.1; done
sleep 1
[ -s "$dir/installed" ] && [ ! -e "$dir/reopened" ] || fail "the app opened again although it was closed during the installation"
: >"$dir/installed"
expect install done "install"
cmp -s "$dir/installed" "$dir/package" || fail "another package was installed"
for _ in $(seq 80); do [ -s "$dir/reopened" ] && break; sleep 0.1; done
[ -s "$dir/reopened" ] || fail "the app did not open again"
echo 1.0.10 >"$dir/app/version"
expect check none "after the update"
[ ! -e "$SHELF" ] || fail "the download was kept"

start=$SECONDS
[ -z "$("$HELPER" page)" ]
[ $((SECONDS - start)) -lt 5 ] || fail "page: waited for the browser"
for _ in $(seq 50); do [ -s "$dir/opened" ] && break; sleep 0.1; done
[ "$(cat "$dir/opened")" = https://github.com/DailyXplorer/Bloodflow/releases/latest ]
echo "checked linux updates: versions, key, tampering, download, password, reopening and the release page"
