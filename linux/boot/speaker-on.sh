#!/bin/sh
# Route MultiMedia1 playback to the tablet speaker (Lenovo YT3 'skue' mixer path)
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
C="amixer -c 0 -q cset"
$C name="PRI_MI2S_RX Audio Mixer MultiMedia1" 1
$C name="MI2S_RX Channels" Two
$C name="RX1 MIX1 INP1" RX1
$C name="RX2 MIX1 INP1" RX2
$C name="RDAC2 MUX" RX2
$C name="HPHL" Switch
$C name="HPHR" Switch
$C name="HS SPK Switch" SPK
$C name="SPK DAC Switch" 1
$C name="Ext Spk Switch" On
$C name="RX1 Digital Volume" 80
$C name="RX2 Digital Volume" 80
$C name="HPHL Volume" 9
$C name="HPHR Volume" 9
