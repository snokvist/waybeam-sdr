#!/bin/bash
# Kills of the link and of its helper, transmitter off; as root in a folder with link/, mediatek/tools/ and wsdr_mtcard
cd $(dirname $0); export PYTHONPATH=NUMPY WSDR_MTCARD=$PWD/wsdr_mtcard; e=$(mktemp)
for t in "on" "dry" "" "on,fast"; do WSDR_MT_TX=$t timeout 20 python3 link/wblink.py b --cable 127.0.0.1 --card --seconds 3 2>&1 | tail -1 | cut -c1-140 | sed "s/^/refused with '$t': /"; done
export WSDR_MT_TX=dry,fast,power=80; n=0 good=0
for x in py:0.3 py:1.1 py:2.5 py:4 helper:3 helper:4.2 int:3 term:3.6; do k=${x%:*}; n=$((n+1))
 python3 link/wblink.py b --cable 127.0.0.1 --card --seconds 12 > $e 2>&1 & p=$!; (sleep 1.5; timeout 8 ping -q -i 0.02 -s 900 10.77.0.1 > /dev/null 2>&1) &
 sleep ${x#*:}; case $k in py) kill -9 $p;; helper) pkill -9 -x wsdr_mtcard;; int) kill -INT $p;; term) kill -TERM $p;; esac
 wait $p; rc=$?; for i in $(seq 100); do pgrep -x "wsdr_mtcard|mt-card-guard" > /dev/null || break; sleep 0.05; done
 left=$(pgrep -x "wsdr_mtcard|mt-card-guard" | wc -l); err=$(grep -c "\[E\]" $e); echo "$x: rc $rc, left $left, errors $err, streams $(grep -c 'tx stream started' $e) | $(grep -oE 'guard: the program using.*|tx stream stopped.*|undo: .*' $e | tail -2 | tr '\n' ' ' | cut -c1-230)"
 [ $left = 0 ] && [ $err = 0 ] && good=$((good+1)) || tail -5 $e; done
echo "in order: $good of $n"; timeout -k 5 30 python3 link/wblink.py b --cable 127.0.0.1 --card --seconds 4 2>&1 | tail -1 | cut -c1-300; rm -f $e
