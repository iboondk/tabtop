# shared helpers for quick-settings hooks: state persisted in /root/ui/state/<name>
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
S=/root/ui/state; mkdir -p $S
st_get() { cat $S/$1 2>/dev/null || echo "${2:-0}"; }
st_set() { echo "$2" > $S/$1; }
# If <hook>.local exists (owned by the system/main agent) it does the real work.
run_local() { [ -x /root/ui/hooks/$1.local ] && /root/ui/hooks/$1.local "$2" "$3"; }
