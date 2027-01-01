WEBVIEW2="$(echo out/webview2/*)"
CXX=(cl.exe -nologo -std:c++20 -O2 -MT -EHsc -utf-8 -W4 -WX -external:anglebrackets -external:W0 -external:I "$WEBVIEW2"
  -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX)
SIGNIN_LIBS=("$WEBVIEW2/WebView2LoaderStatic.lib" {advapi32,dwmapi,gdi32,ole32,shell32,shlwapi,user32,uuid,version}.lib)
UPDATE_LIBS=({bcrypt,ole32,runtimeobject,shell32,uuid,winhttp}.lib)

build_helper() {
  local name="$1" version="$2" out="$3"
  shift 3
  MSYS2_ARG_CONV_EXCL='*' rc.exe /nologo "/dNAME=$name" "/dVERSION=$version" "/dCOMMAS=$(commas "$version")" \
    /fo "$(cygpath -w "$out/$name.res")" "$(cygpath -w windows/helper.rc)"
  "${CXX[@]}" "windows/$name.cpp" "$out/$name.res" "$@" "-Fo:$out/$name.obj" "-Fe:$out/bloodflow-$name.exe" -link -SUBSYSTEM:WINDOWS
  rm "$out/$name.res" "$out/$name.obj"
}

trusting() { printf -- '-DUPDATE_KEY="%s"' "$(cat "$1" 2>/dev/null)"; }

commas() {
  local parts
  IFS=. read -ra parts <<<"$1.0.0.0"
  echo "${parts[0]},${parts[1]},${parts[2]},${parts[3]}"
}
