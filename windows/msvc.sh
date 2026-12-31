vswhere="$(cygpath -u "$(printenv 'ProgramFiles(x86)')")/Microsoft Visual Studio/Installer/vswhere.exe"
studio="$("$vswhere" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | tr -d '\r')"
[ -n "$studio" ] || { echo "msvc: install the Visual Studio Build Tools with the C++ workload" >&2; exit 1; }

ask="$(mktemp -d)"
printf '@call "%s\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul\r\n@set\r\n' "$studio" >"$ask/env.cmd"
while IFS= read -r line; do
  case "${line%%=*}" in
    INCLUDE | LIB | LIBPATH | VCToolsInstallDir | VCToolsRedistDir | WindowsSdkDir | WindowsSDKVersion) export "$line" ;;
    [Pp][Aa][Tt][Hh]) PATH="$(cygpath -up "${line#*=}")" ;;
  esac
done < <(MSYS2_ARG_CONV_EXCL='*' cmd.exe /d /c "$(cygpath -w "$ask/env.cmd")" | tr -d '\r')
rm -rf "$ask"
[ -n "${VCToolsInstallDir:-}" ] || { echo "msvc: vcvars64.bat did not set up the compiler" >&2; exit 1; }
