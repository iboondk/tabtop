# Sourced by the debloat tools. Uses `adb` from PATH (or $ADB); set ANDROID_SERIAL when several devices are attached.
ADB=${ADB:-adb}
die() { echo "error: $*" >&2; exit 1; }
sh_() { $ADB shell "$@" | tr -d '\r'; }
need_device() {
  command -v "$ADB" >/dev/null 2>&1 || die "adb not found. Install Android platform-tools and put adb on PATH (or set ADB=/path/to/adb)."
  [ "$($ADB get-state 2>/dev/null)" = device ] || die "no device. Enable USB debugging, plug the tablet in and accept the prompt on its screen."
}
device_id() { echo "$(sh_ getprop ro.product.model | tr ' /' '__')-$(sh_ getprop ro.serialno | tail -c 5)"; }
# list file -> package names (strips comments and blank lines)
read_list() { sed -e 's/#.*//' -e 's/[[:space:]]//g' "$1" | grep -v '^$'; }
