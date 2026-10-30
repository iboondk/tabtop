#!/system/bin/sh
# wakelat.sh: wakeup latency of a UI-like process with 6 CPU hogs (nice 0) running, for several configs.
R=/data/alpine; K=/proc/sys/kernel; C="chroot $R /usr/bin/env PATH=/usr/sbin:/usr/bin:/sbin:/bin /bin/sh -c"
save="$(cat $K/sched_latency_ns $K/sched_min_granularity_ns $K/sched_wakeup_granularity_ns)"
hogs() { for i in 1 2 3 4 5 6; do $C 'while :; do :; done' & done; }
run() { echo "== $1"; $C "$2 /root/tune/wakelat ${N:-1500} ${BU:-300}"; }
run "idle, nice 0" ""
hogs; sleep 1
run "6 hogs, nice 0, default tunables" ""
run "6 hogs, nice -10" "nice -n -10"
echo 6000000 > $K/sched_latency_ns; echo 750000 > $K/sched_min_granularity_ns; echo 1000000 > $K/sched_wakeup_granularity_ns
run "6 hogs, nice 0, latency 6ms/mingran 0.75/wakegran 1" ""
run "6 hogs, nice -10, latency 6ms/mingran 0.75/wakegran 1" "nice -n -10"
set -- $save; echo $1 > $K/sched_latency_ns; echo $2 > $K/sched_min_granularity_ns; echo $3 > $K/sched_wakeup_granularity_ns
pkill -f 'while :; do :; done'; sleep 1; pkill -f 'while :; do :; done'
echo "restored $(cat $K/sched_latency_ns $K/sched_min_granularity_ns $K/sched_wakeup_granularity_ns)"
