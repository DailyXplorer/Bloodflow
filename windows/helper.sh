WEBVIEW2="$(echo out/webview2/*)"
CXX_FLAGS=(-std=c++20 -O2 -Wall -Wextra -Werror -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX
  -fms-runtime-lib=static -isystem "$WEBVIEW2")
SIGNIN_LIBS=("$WEBVIEW2/WebView2LoaderStatic.lib" -ladvapi32 -ldwmapi -lole32 -lshell32 -lshlwapi -luser32 -lversion)
UPDATE_LIBS=(-lole32 -lruntimeobject -lshell32 -lwinhttp)

build_helper() {
  local name="$1" version="$2" out="$3"
  shift 3
  MSYS2_ARG_CONV_EXCL='*' rc.exe /nologo "/dNAME=$name" "/dVERSION=$version" "/dCOMMAS=$(commas "$version")" \
    /fo "$(cygpath -w "$out/$name.res")" "$(cygpath -w windows/helper.rc)"
  clang++ "${CXX_FLAGS[@]}" "windows/$name.cpp" "$out/$name.res" -Wl,/SUBSYSTEM:WINDOWS "$@" -o "$out/bloodflow-$name.exe"
  rm "$out/$name.res"
}

commas() {
  local parts
  IFS=. read -ra parts <<<"$1.0.0.0"
  echo "${parts[0]},${parts[1]},${parts[2]},${parts[3]}"
}
